// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "SetDownload.h"
#include "VaporPack.h"
#include <juce_cryptography/juce_cryptography.h>

using namespace juce;

namespace visor
{
namespace
{
constexpr int kChunk = 1 << 18, kTries = 4;

String address (const OnlineSet& set)
{
    const auto env = SystemStats::getEnvironmentVariable ("VAPORVISOR_SETS_URL", {});
    return (env.isNotEmpty() ? env : String ("https://github.com/chmaha/vapor/releases/download/")) + set.path;
}
}

SetDownload::~SetDownload()
{
    signalThreadShouldExit();
    {
        const ScopedLock sl (streamLock);
        if (active != nullptr) active->cancel();
    }
    stopThread (20000);
}

void SetDownload::start (const OnlineSet& set)
{
    {
        const ScopedLock sl (lock);
        if (set.id == current || std::any_of (waiting.begin(), waiting.end(), [&] (const OnlineSet& w) { return w.id == set.id; })) return;
        waiting.push_back (set);
        states[set.id] = { Phase::Waiting, unfinished (set).getSize(), set.bytes, -1, {} };
        if (busy.exchange (true)) return;
    }
    stopThread (20000);
    startThread (Priority::low);
}

void SetDownload::stop (const String& id)
{
    {
        const ScopedLock sl (lock);
        if (const auto it = std::find_if (waiting.begin(), waiting.end(), [&] (const OnlineSet& w) { return w.id == id; }); it != waiting.end())
        {
            waiting.erase (it);
            states[id].phase = Phase::Stopped;
            return;
        }
        if (id != current) return;
        leave = true;
    }
    const ScopedLock sl (streamLock);
    if (active != nullptr) active->cancel();
}

SetDownload::State SetDownload::getState (const String& id) const
{
    const ScopedLock sl (lock);
    const auto it = states.find (id);
    return it != states.end() ? it->second : State();
}

void SetDownload::show (const String& id, Phase phase, const String& message)
{
    const ScopedLock sl (lock);
    auto& s = states[id];
    s.phase = phase;
    s.message = message;
    s.secondsLeft = -1;
}

SetDownload::Result SetDownload::fetch (const OnlineSet& set, const File& part)
{
    const auto have = part.getSize();
    WebInputStream web (URL (address (set)), false);
    web.withConnectionTimeout (15000).withNumRedirectsToFollow (8);
    if (have > 0) web.withExtraHeaders ("Range: bytes=" + String (have) + "-");
    struct Active
    {
        SetDownload& owner;
        Active (SetDownload& o, WebInputStream& w) : owner (o) { const ScopedLock sl (owner.streamLock); owner.active = &w; }
        ~Active() { const ScopedLock sl (owner.streamLock); owner.active = nullptr; }
    } registered { *this, web };
    if (stopped() || ! web.connect (nullptr)) return Result::Interrupted;

    const int status = web.getStatusCode();
    if (status == 416)
    {
        part.deleteFile();
        return Result::Interrupted;
    }
    if (status != 200 && status != 206) return status >= 500 ? Result::Interrupted : Result::Refused;
    const auto from = status == 206 ? have : (int64) 0;
    const auto length = web.getTotalLength();
    const auto total = length > 0 ? from + length : set.bytes;
    if (part.getParentDirectory().getBytesFreeOnVolume() < total - from) return Result::NoSpace;

    FileOutputStream out (part);
    if (out.failedToOpen() || ! out.setPosition (from) || out.truncate().failed()) return Result::CannotWrite;
    auto done = from;
    HeapBlock<char> chunk (kChunk);
    const double began = Time::getMillisecondCounterHiRes();
    while (! stopped())
    {
        const int n = web.read (chunk, kChunk);
        if (n <= 0) break;
        if (! out.write (chunk, (size_t) n)) return Result::CannotWrite;
        done += n;
        const double seconds = (Time::getMillisecondCounterHiRes() - began) * 0.001;
        const ScopedLock sl (lock);
        auto& s = states[set.id];
        s.done = done;
        s.total = total;
        if (seconds > 2.0) s.secondsLeft = (int) jmin (1.0e6, seconds * (double) (total - done) / (double) (done - from));
    }
    out.flush();
    if (out.getStatus().failed()) return Result::CannotWrite;
    return length > 0 && done == total ? Result::Complete : Result::Interrupted;
}

bool SetDownload::isWhole (const OnlineSet& set, const File& file) const
{
    struct Watched : FileInputStream
    {
        Watched (const File& f, const SetDownload& o) : FileInputStream (f), owner (o) {}
        int read (void* to, int most) override { return owner.threadShouldExit() ? 0 : FileInputStream::read (to, most); }
        const SetDownload& owner;
    } in { file, *this };
    return file.getSize() == set.bytes && in.openedOk() && SHA256 (in).toHexString() == set.sha256;
}

void SetDownload::bring (const OnlineSet& set)
{
    const auto file = target (set), part = unfinished (set), folder = file.getParentDirectory();
    show (set.id, Phase::Downloading);
    InterProcessLock single ("VaporVisor download");
    if (! single.enter (0)) return show (set.id, Phase::Failed, "Another program is already downloading sets. Try again when it has finished.");
    if (! folder.createDirectory()) return show (set.id, Phase::Failed, "Cannot write to " + folder.getFullPathName() + ".");

    auto result = Result::Interrupted;
    for (int tries = 0; tries < kTries && result == Result::Interrupted && ! stopped(); ++tries)
    {
        for (int i = 0; i < 10 * tries && ! stopped(); ++i) wait (100);
        if (stopped()) break;
        const auto before = part.getSize();
        result = fetch (set, part);
        if (part.getSize() > before) tries = 0;
    }
    if (stopped() && result != Result::Complete) return show (set.id, Phase::Stopped);
    switch (result)
    {
        case Result::Complete: break;
        case Result::Interrupted: return show (set.id, Phase::Failed, "The connection failed. What has arrived is kept.");
        case Result::Refused: return show (set.id, Phase::Failed, "The file is not where VaporVisor expects it. Please use your browser.");
        case Result::NoSpace: return show (set.id, Phase::Failed, "There is not enough free space in " + folder.getFullPathName() + ".");
        case Result::CannotWrite: return show (set.id, Phase::Failed, "Cannot write to " + folder.getFullPathName() + ". Is the disk full?");
    }

    show (set.id, Phase::Checking);
    if (const auto problem = VaporPack::check (part, [this] (double) { return ! threadShouldExit(); }); problem.isNotEmpty() || ! isWhole (set, part))
    {
        if (threadShouldExit()) return;
        part.deleteFile();
        return show (set.id, Phase::Failed, "The file was damaged on its way. Please download it again.");
    }
    if (! part.moveFileTo (file)) return show (set.id, Phase::Failed, "Cannot write " + file.getFullPathName() + ".");
    files.rescan();
    show (set.id, Phase::Done);
}

void SetDownload::run()
{
    for (;;)
    {
        OnlineSet next;
        {
            const ScopedLock sl (lock);
            leave = false;
            if (waiting.empty() || threadShouldExit())
            {
                current = {};
                busy = false;
                return;
            }
            next = waiting.front();
            waiting.erase (waiting.begin());
            current = next.id;
        }
        bring (next);
    }
}
}
