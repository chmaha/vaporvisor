// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "SetDownload.h"
#include "VaporPack.h"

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

const std::vector<OnlineSet>& SetDownload::sets()
{
    static const std::vector<OnlineSet> all {
        { "vapor7", "Vapor7", "Halls, plates, rooms, chambers, ambiences and spaces, modelled on the Bricasti M7", "vapor7-1.0/Vapor7.irpack", 1351758281, 221 },
        { "vapor480", "Vapor480", "Halls, plates, rooms, ambiences and wild spaces, modelled on the Lexicon 480L", "vapor480-1.0/Vapor480.irpack", 682700437, 94 },
        { "vapor960", "Vapor960", "Halls, chambers, plates, real places and effects, from measurements of 960L impulses", "vapor960-1.0/Vapor960.irpack", 519029186, 115 } };
    return all;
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

void SetDownload::start (int index)
{
    if (! isPositiveAndBelow (index, (int) sets().size())) return;
    {
        const ScopedLock sl (lock);
        if (index == current || waiting.contains (index)) return;
        waiting.add (index);
        const auto& set = sets()[(size_t) index];
        states[index] = { Phase::Waiting, unfinished (set).getSize(), set.bytes, -1, {} };
        if (busy.exchange (true)) return;
    }
    stopThread (20000);
    startThread (Priority::low);
}

void SetDownload::stop (int index)
{
    {
        const ScopedLock sl (lock);
        if (waiting.contains (index))
        {
            waiting.removeFirstMatchingValue (index);
            states[index].phase = Phase::Stopped;
            return;
        }
        if (index != current) return;
        leave = true;
    }
    const ScopedLock sl (streamLock);
    if (active != nullptr) active->cancel();
}

SetDownload::State SetDownload::getState (int index) const
{
    const ScopedLock sl (lock);
    const auto it = states.find (index);
    return it != states.end() ? it->second : State();
}

void SetDownload::show (int index, Phase phase, const String& message)
{
    const ScopedLock sl (lock);
    auto& s = states[index];
    s.phase = phase;
    s.message = message;
    s.secondsLeft = -1;
}

SetDownload::Result SetDownload::fetch (int index, const File& part)
{
    const auto have = part.getSize();
    WebInputStream web (URL (address (sets()[(size_t) index])), false);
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
    const auto total = length > 0 ? from + length : sets()[(size_t) index].bytes;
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
        auto& s = states[index];
        s.done = done;
        s.total = total;
        if (seconds > 2.0) s.secondsLeft = (int) jmin (1.0e6, seconds * (double) (total - done) / (double) (done - from));
    }
    out.flush();
    if (out.getStatus().failed()) return Result::CannotWrite;
    return length > 0 && done == total ? Result::Complete : Result::Interrupted;
}

void SetDownload::bring (int index)
{
    const auto& set = sets()[(size_t) index];
    const auto file = target (set), part = unfinished (set), folder = file.getParentDirectory();
    show (index, Phase::Downloading);
    InterProcessLock single ("VaporVisor download");
    if (! single.enter (0)) return show (index, Phase::Failed, "Another program is already downloading sets. Try again when it has finished.");
    if (! folder.createDirectory()) return show (index, Phase::Failed, "Cannot write to " + folder.getFullPathName() + ".");

    auto result = Result::Interrupted;
    for (int tries = 0; tries < kTries && result == Result::Interrupted && ! stopped(); ++tries)
    {
        for (int i = 0; i < 10 * tries && ! stopped(); ++i) wait (100);
        if (stopped()) break;
        const auto before = part.getSize();
        result = fetch (index, part);
        if (part.getSize() > before) tries = 0;
    }
    if (stopped() && result != Result::Complete) return show (index, Phase::Stopped);
    switch (result)
    {
        case Result::Complete: break;
        case Result::Interrupted: return show (index, Phase::Failed, "The connection failed. What has arrived is kept.");
        case Result::Refused: return show (index, Phase::Failed, "The file is not where VaporVisor expects it. Please use your browser.");
        case Result::NoSpace: return show (index, Phase::Failed, "There is not enough free space in " + folder.getFullPathName() + ".");
        case Result::CannotWrite: return show (index, Phase::Failed, "Cannot write to " + folder.getFullPathName() + ". Is the disk full?");
    }

    show (index, Phase::Checking);
    if (const auto problem = VaporPack::check (part, [this] (double) { return ! threadShouldExit(); }); problem.isNotEmpty())
    {
        if (threadShouldExit()) return;
        part.deleteFile();
        return show (index, Phase::Failed, "The file was damaged on its way. Please download it again.");
    }
    if (! part.moveFileTo (file)) return show (index, Phase::Failed, "Cannot write " + file.getFullPathName() + ".");
    files.rescan();
    show (index, Phase::Done);
}

void SetDownload::run()
{
    for (;;)
    {
        int next;
        {
            const ScopedLock sl (lock);
            leave = false;
            if (waiting.isEmpty() || threadShouldExit())
            {
                current = -1;
                busy = false;
                return;
            }
            next = current = waiting.removeAndReturn (0);
        }
        bring (next);
    }
}
}
