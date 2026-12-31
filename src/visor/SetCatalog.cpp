// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "SetCatalog.h"
#include "sets_list.inc"

using namespace juce;

namespace visor
{
namespace
{
constexpr int kFormat = 1, kMaxSets = 64, kMaxBytes = 1 << 18;
constexpr uint32 kFreshMs = 10 * 60 * 1000;
constexpr int64 kMaxPack = (int64) 1 << 36;

String address()
{
    const auto env = SystemStats::getEnvironmentVariable ("VAPORVISOR_LIST_URL", {});
    return env.isNotEmpty() ? env : String ("https://chmaha.github.io/vapor/sets.json");
}

const char* const kLetters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

bool plain (const String& s, const char* others, int most)
{
    return s.isNotEmpty() && s.length() <= most && s.containsOnly (String (kLetters) + others) && ! s.startsWithChar ('.') && ! s.contains ("..");
}

bool isPath (const String& s)
{
    const auto parts = StringArray::fromTokens (s, "/", {});
    return parts.size() == 2 && plain (parts[0], "-_.", 80) && plain (parts[1], "-_.", 80) && s.endsWith (".irpack");
}

String line (const var& v, int most)
{
    String out;
    for (auto p = v.toString().getCharPointer(); ! p.isEmpty();)
        if (const auto c = p.getAndAdvance(); c >= 32 && c != 127) out << String::charToString (c);
    return out.trim().substring (0, most);
}
}

bool OnlineSet::playable() const
{
    const auto want = StringArray::fromTokens (needs, ".", {}), have = StringArray::fromTokens (VAPORVISOR_VERSION, ".", {});
    for (int i = 0; i < want.size(); ++i)
        if (const int a = want[i].getIntValue(), b = have[i].getIntValue(); a != b) return a < b;
    return true;
}

std::vector<OnlineSet> SetCatalog::read (const String& json)
{
    std::vector<OnlineSet> out;
    const auto all = JSON::parse (json);
    if ((int) all.getProperty ("format", 0) != kFormat) return out;
    const auto* rows = all.getProperty ("sets", {}).getArray();
    if (rows == nullptr) return out;
    StringArray seen;
    for (const auto& row : *rows)
    {
        OnlineSet s;
        s.id = row.getProperty ("id", {}).toString();
        s.name = row.getProperty ("name", {}).toString();
        s.path = row.getProperty ("path", {}).toString();
        s.sha256 = row.getProperty ("sha256", {}).toString().toLowerCase();
        s.needs = row.getProperty ("needs", {}).toString();
        s.about = line (row.getProperty ("about", {}), 160);
        s.bytes = (int64) row.getProperty ("bytes", 0);
        s.programs = (int) row.getProperty ("programs", 0);
        const bool good = plain (s.id, "-", 40) && plain (s.name, "-_", 24) && isPath (s.path)
                          && s.sha256.length() == 64 && s.sha256.containsOnly ("0123456789abcdef") && s.needs.containsOnly ("0123456789.")
                          && s.bytes > 0 && s.bytes < kMaxPack && s.programs > 0 && s.programs < 100000;
        if (! good || seen.contains (s.id, true) || seen.contains (s.name, true)) continue;
        seen.add (s.id);
        seen.addIfNotAlreadyThere (s.name);
        out.push_back (std::move (s));
        if (out.size() == kMaxSets) break;
    }
    return out;
}

SetCatalog::SetCatalog (const File& keptCopy) : Thread ("VaporVisor set list"), kept (keptCopy)
{
    auto sets = kept.getSize() < kMaxBytes ? read (kept.loadFileAsString()) : std::vector<OnlineSet>();
    use (! sets.empty() ? std::move (sets) : read (String::fromUTF8 (reinterpret_cast<const char*> (kSetList), (int) kSetListSize)));
}

SetCatalog::~SetCatalog()
{
    signalThreadShouldExit();
    {
        const ScopedLock sl (streamLock);
        if (active != nullptr) active->cancel();
    }
    stopThread (20000);
}

OnlineList SetCatalog::list() const
{
    const ScopedLock sl (lock);
    return current;
}

void SetCatalog::use (std::vector<OnlineSet> sets)
{
    auto next = std::make_shared<const std::vector<OnlineSet>> (std::move (sets));
    const ScopedLock sl (lock);
    current = std::move (next);
}

void SetCatalog::refresh()
{
    const auto last = lastGood.load();
    if (isThreadRunning() || (last != 0 && Time::getMillisecondCounter() - last < kFreshMs)) return;
    startThread (Priority::low);
}

void SetCatalog::run()
{
    WebInputStream web (URL (address()), false);
    web.withConnectionTimeout (15000).withNumRedirectsToFollow (4);
    struct Active
    {
        SetCatalog& owner;
        Active (SetCatalog& o, WebInputStream& w) : owner (o) { const ScopedLock sl (owner.streamLock); owner.active = &w; }
        ~Active() { const ScopedLock sl (owner.streamLock); owner.active = nullptr; }
    } registered { *this, web };
    if (threadShouldExit() || ! web.connect (nullptr) || web.getStatusCode() != 200) return;
    MemoryBlock content;
    HeapBlock<char> chunk (1 << 14);
    while (! threadShouldExit() && content.getSize() < (size_t) kMaxBytes)
    {
        const int n = web.read (chunk, 1 << 14);
        if (n <= 0) break;
        content.append (chunk, (size_t) n);
    }
    if (threadShouldExit() || content.getSize() >= (size_t) kMaxBytes) return;
    auto sets = read (content.toString());
    if (sets.empty()) return;
    use (std::move (sets));
    lastGood = std::max<uint32> (1, Time::getMillisecondCounter());
    if (kept.getParentDirectory().createDirectory()) kept.replaceWithData (content.getData(), content.getSize());
}
}
