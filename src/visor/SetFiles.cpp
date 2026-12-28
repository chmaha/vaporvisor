// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "SetFiles.h"
#include "vapor/setinfo.h"

using namespace juce;

namespace visor
{
namespace
{
constexpr int64 kLargestData = 256 << 20;

File ownBase()
{
   #if JUCE_WINDOWS
    const auto local = SystemStats::getEnvironmentVariable ("LOCALAPPDATA", {});
    return local.isNotEmpty() ? File (local) : File::getSpecialLocation (File::userApplicationDataDirectory);
   #elif JUCE_MAC
    return File ("~/Library/Application Support");
   #else
    const auto xdg = SystemStats::getEnvironmentVariable ("XDG_DATA_HOME", {});
    return xdg.isNotEmpty() ? File (xdg) : File ("~/.local/share");
   #endif
}

Array<File> bases()
{
    Array<File> all { ownBase() };
   #if JUCE_WINDOWS
    all.addIfNotAlreadyThere (File::getSpecialLocation (File::userApplicationDataDirectory));
    all.addIfNotAlreadyThere (File::getSpecialLocation (File::commonApplicationDataDirectory));
   #elif JUCE_MAC
    all.add (File ("/Library/Application Support"));
   #else
    all.add (File ("/usr/local/share"));
    all.add (File ("/usr/share"));
   #endif
    return all;
}
}

// ---- finding the sets

File SetFiles::userFolder() { return ownBase().getChildFile ("VaporVisor"); }

std::vector<SetFiles::Place> SetFiles::places()
{
    std::vector<Place> all;
    for (const char* name : { "VaporVisor", "Sublime7", "Fabled480", "Numinous960" })
        for (const auto& base : bases()) all.push_back ({ base.getChildFile (name), name });
    return all;
}

SetFiles::Found SetFiles::look (const File& file)
{
    Found f;
    f.isPack = file.hasFileExtension ("irpack");
    f.id = VaporBank::idOf (file);
    f.name = VaporBank::nameOf (file);
    std::shared_ptr<const SetInfo> info;
    if (f.isPack)
    {
        String error;
        const auto pack = VaporPack::open (file, error);
        if (pack == nullptr) return f;
        f.packSum = pack->getHeader().dataSum;
        f.programs = pack->programNames().size();
        info = pack->getInfo() != nullptr ? pack->getInfo() : SetInfo::ofPack (f.packSum);
    }
    else
    {
        MemoryBlock content;
        if (file.getSize() > kLargestData || ! file.loadFileAsData (content)) return f;
        const auto* bytes = static_cast<const uint8_t*> (content.getData());
        if (content.getSize() < 14 || std::memcmp (bytes, "VAPR", 4) != 0) return f;
        const auto about = vapor::SetInfo::find (bytes, content.getSize());
        if (about.damaged) return f;
        info = SetInfo::fromJson (about.json);
        if (info == nullptr) info = SetInfo::ofData (crc32 (bytes, about.soundBytes));
        if (info == nullptr)
        {
            String error;
            const auto bank = VaporBank::open (file, {}, error);
            if (bank == nullptr) return f;
            f.programs = bank->size();
        }
    }
    if (info != nullptr)
    {
        f.id = info->id;
        f.name = info->name;
        f.packSum = info->packSum;
        f.programs = (int) info->presets.size();
    }
    f.ok = true;
    return f;
}

SetFiles::Found SetFiles::lookOnce (const File& file)
{
    const auto path = file.getFullPathName();
    const auto size = file.getSize();
    const auto changed = file.getLastModificationTime();
    if (const auto it = seen.find (path); it != seen.end() && it->second.size == size && it->second.changed == changed) return it->second.found;
    const auto found = look (file);
    seen[path] = { size, changed, found };
    return found;
}

void SetFiles::rescan()
{
    std::unique_lock<std::mutex> lk (lock);
    std::vector<SetEntry> next;
    struct Item { File file; Found found; bool own; String place; };
    std::vector<Item> packs;
    const auto own = userFolder();
    for (const auto& place : places())
        for (const auto& file : place.folder.findChildFiles (File::findFiles, false, "*.irdata;*.irpack"))
        {
            const auto f = lookOnce (file);
            if (! f.ok) continue;
            const bool mine = place.folder == own;
            if (f.isPack) { packs.push_back ({ file, f, mine, place.name }); continue; }
            if (std::any_of (next.begin(), next.end(), [&] (const SetEntry& e) { return e.id == f.id; })) continue;
            SetEntry e;
            e.id = f.id; e.name = f.name; e.place = place.name;
            e.data = file;
            e.dataSize = file.getSize();
            e.dataTime = file.getLastModificationTime().toMilliseconds();
            e.ownData = mine;
            e.programs = f.programs;
            e.packSum = f.packSum;
            next.push_back (std::move (e));
        }
    for (const auto& p : packs)
    {
        const auto at = std::find_if (next.begin(), next.end(), [&] (const SetEntry& e) { return e.id == p.found.id; });
        if (at != next.end())
        {
            if (at->pack == File() && (at->packSum == 0 || at->packSum == p.found.packSum))
            {
                at->pack = p.file;
                at->ownPack = p.own;
            }
            continue;
        }
        SetEntry e;
        e.id = p.found.id; e.name = p.found.name; e.place = p.place;
        e.pack = p.file;
        e.ownPack = p.own;
        e.programs = p.found.programs;
        e.packSum = p.found.packSum;
        next.push_back (std::move (e));
    }
    std::sort (next.begin(), next.end(), [] (const SetEntry& a, const SetEntry& b) { return a.name.compareNatural (b.name) < 0; });
    sets = std::move (next);
    StringArray ids;
    for (const auto& e : sets) ids.add (e.id);
    lk.unlock();
    {
        std::lock_guard<std::mutex> open (openLock);
        for (auto it = opened.begin(); it != opened.end();) it = ids.contains (it->first) ? std::next (it) : opened.erase (it);
    }
    ++changes;
}

std::vector<SetEntry> SetFiles::list() const
{
    std::lock_guard<std::mutex> lk (lock);
    return sets;
}

bool SetFiles::find (const String& id, SetEntry& entry) const
{
    std::lock_guard<std::mutex> lk (lock);
    for (const auto& e : sets)
        if (e.id == id)
        {
            entry = e;
            return true;
        }
    return false;
}

std::shared_ptr<const Library> SetFiles::open (const String& id, String& error)
{
    SetEntry entry;
    if (! find (id, entry)) return nullptr;
    std::shared_ptr<Opened> from;
    {
        std::lock_guard<std::mutex> lk (openLock);
        auto& now = opened[id];
        if (now != nullptr && ! now->entry.sameFiles (entry))
        {
            std::lock_guard<std::mutex> busy (now->lock);
            String problem;
            if (now->library != nullptr && entry.data != File() && entry.pack != File() && now->entry.sameData (entry)
                && now->library->getBank()->usePack (VaporPack::open (entry.pack, problem)))
                now->entry = entry;
            else
                now = nullptr;
        }
        if (now == nullptr)
        {
            now = std::make_shared<Opened>();
            now->entry = entry;
        }
        from = now;
    }
    std::lock_guard<std::mutex> lk (from->lock);
    if (from->library == nullptr)
        if (auto bank = VaporBank::open (entry.data, entry.pack, error); bank != nullptr)
            from->library = std::make_shared<const Library> (std::move (bank));
    return from->library;
}

void SetFiles::openAll()
{
    if (! isThreadRunning()) startThread (Priority::low);
}

void SetFiles::run()
{
    for (int seenChanges = -1; seenChanges != revision() && ! threadShouldExit();)
    {
        seenChanges = revision();
        for (const auto& e : list())
        {
            if (threadShouldExit()) return;
            String error;
            open (e.id, error);
        }
    }
}

String SetFiles::remove (const String& id)
{
    SetEntry entry;
    if (! find (id, entry)) return {};
    const auto own = userFolder();
    StringArray failed;
    for (const auto& file : { entry.data, entry.pack })
        if (file != File() && file.isAChildOf (own) && ! file.moveToTrash() && ! file.deleteFile()) failed.add (file.getFullPathName());
    rescan();
    return failed.isEmpty() ? String() : "Could not remove " + failed.joinIntoString (", ") + ".";
}

// ---- bringing files in

void SetImporter::add (const Array<File>& list)
{
    {
        const ScopedLock sl (lock);
        for (const auto& f : list) if (SetFiles::isSetFile (f)) waiting.addIfNotAlreadyThere (f);
        if (waiting.isEmpty()) return;
        if (! busy.exchange (true)) result = { {}, {}, result.serial };
        else return;
    }
    stopThread (20000);
    startThread();
}

void SetImporter::cancel()
{
    {
        const ScopedLock sl (lock);
        waiting.clear();
    }
    signalThreadShouldExit();
}

SetImporter::State SetImporter::getState() const
{
    const ScopedLock sl (lock);
    auto s = state;
    s.busy = busy.load();
    return s;
}

SetImporter::Result SetImporter::getResult() const
{
    const ScopedLock sl (lock);
    return result;
}

void SetImporter::show (const String& file, bool checking, double progress)
{
    const ScopedLock sl (lock);
    state = { true, checking, progress, file };
}

void SetImporter::run()
{
    for (;;)
    {
        File next;
        {
            const ScopedLock sl (lock);
            if (waiting.isEmpty() || threadShouldExit())
            {
                waiting.clear();
                ++result.serial;
                state = {};
                busy = false;
                return;
            }
            next = waiting.removeAndReturn (0);
        }
        String setId;
        const auto problem = bring (next, setId);
        if (problem.isEmpty()) files.rescan();
        const ScopedLock sl (lock);
        if (problem.isNotEmpty() && ! threadShouldExit()) result.problems.add (problem);
        else if (setId.isNotEmpty()) result.setIds.add (setId);
    }
}

String SetImporter::bring (const File& from, String& setId)
{
    const auto name = from.getFileName();
    const bool isPack = from.hasFileExtension ("irpack");
    const auto folder = SetFiles::userFolder();
    show (name, false, 0.0);

    const auto size = from.getSize();
    FileInputStream in (from);
    if (in.failedToOpen() || size <= 0) return "Cannot read " + name + ".";
    {
        char magic[8] {};
        in.read (magic, 8);
        if (std::memcmp (magic, isPack ? "IRPACK01" : "VAPR", isPack ? 8 : 4) != 0) return name + (isPack ? " is not a Vapor IR pack." : " is not a Vapor data file.");
        in.setPosition (0);
    }

    const bool here = from.getParentDirectory() == folder;
    if (! here && ! folder.createDirectory()) return "Cannot write to " + folder.getFullPathName() + ".";
    if (! here && folder.getBytesFreeOnVolume() < size + (16 << 20))
        return "There is not enough free space for " + name + ": it needs " + File::descriptionOfSizeInBytes (size) + " in " + folder.getFullPathName() + ".";

    const auto part = here ? from : folder.getChildFile (name + ".new");
    const auto giveUp = [&] (const String& why) { if (! here) part.deleteFile(); return why; };
    if (! here)
    {
        part.deleteFile();
        FileOutputStream out (part);
        if (out.failedToOpen()) return "Cannot write to " + folder.getFullPathName() + ".";
        HeapBlock<char> buffer (1 << 20);
        for (int64 at = 0; at < size;)
        {
            if (threadShouldExit()) { out.flush(); break; }
            const int n = in.read (buffer, (int) jmin ((int64) (1 << 20), size - at));
            if (n <= 0 || ! out.write (buffer, (size_t) n)) return giveUp ("Copying " + name + " failed. Is the disk full?");
            at += n;
            show (name, false, (double) at / (double) size * (isPack ? 0.5 : 0.9));
        }
        out.flush();
        if (out.getStatus().failed()) return giveUp ("Copying " + name + " failed. Is the disk full?");
    }
    if (threadShouldExit()) return giveUp ("Stopped.");

    show (name, true, isPack ? 0.5 : 0.9);
    String error;
    if (isPack)
        if (error = VaporPack::check (part, [&] (double done) { show (name, true, 0.5 + 0.5 * done); return ! threadShouldExit(); }); error.isNotEmpty())
            return giveUp (error.replace (part.getFileName(), name));
    const auto bank = VaporBank::open (isPack ? File() : part, isPack ? part : File(), error);
    if (bank == nullptr) return giveUp (error.replace (part.getFileName(), name));

    const bool named = bank->getInfo() != nullptr;
    const auto target = here ? from : folder.getChildFile (File::createLegalFileName (named ? bank->setName() : VaporBank::nameOf (from)) + (isPack ? ".irpack" : ".irdata"));
    setId = named ? bank->setId() : VaporBank::idOf (target);
    if (here) return {};
    if (! part.moveFileTo (target)) return giveUp ("Cannot write " + target.getFullPathName() + ".");
    return {};
}
}
