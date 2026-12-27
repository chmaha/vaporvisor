// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "PackBuilder.h"
#if JUCE_LINUX
 #include <sys/resource.h>
#endif

using namespace juce;

namespace visor
{
namespace
{
void yieldToOthers()
{
   #if JUCE_LINUX
    setpriority (PRIO_PROCESS, 0, 10);
   #endif
}
}

void PackBuilder::start (std::shared_ptr<VaporBank> from, const File& to)
{
    if (isThreadRunning() || from == nullptr) return;
    {
        const ScopedLock sl (lock);
        bank = std::move (from);
    }
    active = bank.get();
    target = to;
    done = 0;
    total = 0;
    size = 0;
    secondsLeft = -1;
    finish (Phase::Building, {});
    startThread (Priority::low);
}

namespace
{
constexpr double kUsualBytesPerSecond = 1.6e6, kMostBytesPerSecond = 2.1e6;

double secondsOf (const VaporBank& bank)
{
    double seconds = 0.0;
    for (int i = 0; bank.canGenerate() && i < bank.size(); ++i) seconds += bank.programSeconds (i);
    return seconds;
}
}

int64 PackBuilder::bytesFor (const VaporBank& of)
{
    if (const auto info = of.getInfo(); info != nullptr && info->packBytes > 0) return info->packBytes;
    return (int64) (kUsualBytesPerSecond * secondsOf (of));
}

String PackBuilder::getMessage() const
{
    const ScopedLock sl (lock);
    return message;
}

void PackBuilder::finish (Phase to, const String& text)
{
    {
        const ScopedLock sl (lock);
        message = text;
    }
    phase = to;
}

void PackBuilder::run()
{
    yieldToOthers();
    InterProcessLock single ("VaporVisor IR pack");
    if (! single.enter (0)) { finish (Phase::Failed, "Another program is building the IR pack."); return; }

    const auto names = bank->programNames();
    const int count = names.size();
    const auto header = bank->packHeader (count);

    PackWriter writer;
    if (const auto problem = writer.open (target, header); problem.isNotEmpty()) { finish (Phase::Failed, problem); return; }
    size = writer.size();
    total = count;
    done = writer.numPrograms();
    double workLeft = 0.0, workDone = 0.0;
    for (int i = 0; i < count; ++i)
        if (! writer.has (names[i])) workLeft += bank->programSeconds (i);
    const auto info = bank->getInfo();
    const double perSecond = info != nullptr && info->packBytes > 0 ? 1.1 * (double) info->packBytes / std::max (1.0, secondsOf (*bank)) : kMostBytesPerSecond;
    const auto needed = (int64) (perSecond * workLeft);
    if (target.getParentDirectory().getBytesFreeOnVolume() < needed)
    {
        finish (Phase::Failed, "There is not enough free space: the IR pack needs " + File::descriptionOfSizeInBytes (needed) + " in "
                                   + target.getParentDirectory().getFullPathName() + ".");
        return;
    }

    const double started = Time::getMillisecondCounterHiRes();
    for (int i = 0; i < count; ++i)
    {
        if (writer.has (names[i])) continue;
        std::vector<Channels> heads ((size_t) header.takes), tails ((size_t) header.takes);
        std::atomic<int> next { 0 };
        std::atomic<bool> complete { true };
        std::vector<std::thread> pool;
        for (int w = 0; w < VaporBank::takesAtOnce(); ++w)
            pool.emplace_back ([&] {
                yieldToOthers();
                for (int k; (k = next++) < header.takes;)
                    if (! bank->renderForPack (i, k + 1, header.rate, [this] { return threadShouldExit(); }, heads[(size_t) k], tails[(size_t) k]))
                    {
                        complete = false;
                        return;
                    }
            });
        for (auto& t : pool) t.join();
        if (threadShouldExit()) { finish (Phase::Stopped, {}); return; }
        if (! complete || ! writer.add (names[i], bank->levelsOf (i), heads, tails, VaporBank::takesAtOnce()))
        {
            finish (Phase::Failed, "Writing the IR pack failed. Is the disk full? Finished programs are kept.");
            return;
        }
        size = writer.size();
        ++done;
        workDone += bank->programSeconds (i);
        workLeft -= bank->programSeconds (i);
        secondsLeft = roundToInt ((Time::getMillisecondCounterHiRes() - started) * 0.001 * workLeft / workDone);
    }
    phase = Phase::Checking;
    if (const auto problem = writer.finish (bank->getInfo()); problem.isNotEmpty()) { finish (Phase::Failed, problem); return; }
    String error;
    const auto pack = VaporPack::open (target, error);
    if (pack == nullptr) { finish (Phase::Failed, error); return; }
    bank->usePack (pack);
    finish (Phase::Done, {});
    if (onDone) onDone();
}
}
