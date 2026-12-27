// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "VaporSource.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include "vapor/setinfo.h"

using namespace juce;

namespace visor
{
namespace
{
constexpr double kSetRate = 48000.0;
constexpr int64 kLargestFile = 256 << 20;
}

// ---- data file and pack

std::shared_ptr<VaporBank> VaporBank::open (const File& data, const File& packFile, String& error)
{
    auto bank = std::make_shared<VaporBank>();
    if (data != File())
    {
        MemoryBlock content;
        if (data.getSize() > kLargestFile || ! data.loadFileAsData (content))
        {
            error = "Cannot read " + data.getFileName() + ".";
            return nullptr;
        }
        const auto found = vapor::SetInfo::find (static_cast<const uint8_t*> (content.getData()), content.getSize());
        bool ok = false;
        try { ok = ! found.damaged && bank->generator.loadFile (content.getData(), found.soundBytes) && bank->generator.size() > 0; }
        catch (const std::exception&) {}
        if (! ok)
        {
            error = data.getFileName() + (found.damaged ? " is damaged or incomplete." : " is damaged or made for another version of VaporVisor.");
            return nullptr;
        }
        bank->dataSum = crc32 (content.getData(), found.soundBytes);
        bank->info = SetInfo::fromJson (found.json);
        if (bank->info == nullptr) bank->info = SetInfo::ofData (bank->dataSum);
        bank->file = data;
    }
    if (packFile != File())
    {
        String problem;
        if (const auto found = VaporPack::open (packFile, problem))
        {
            if (bank->canGenerate()) bank->outdated = ! bank->usePack (found);
            else
            {
                bank->pack = found;
                bank->info = found->getInfo();
                if (bank->info == nullptr) bank->info = SetInfo::ofPack (found->getHeader().dataSum);
                bank->file = packFile;
            }
        }
        else if (! bank->canGenerate()) error = problem;
    }
    return bank->canGenerate() || bank->getPack() != nullptr ? bank : nullptr;
}

String VaporBank::nameOf (const File& file) { return file.getFileNameWithoutExtension(); }

String VaporBank::idOf (const File& file)
{
    return "file-" + nameOf (file).toLowerCase().replaceCharacters ("/\\#", "___");
}

String VaporBank::setId() const { return info != nullptr ? info->id : idOf (file); }
String VaporBank::setName() const { return info != nullptr ? info->name : nameOf (file); }

int VaporBank::size() const { return canGenerate() ? generator.size() : getPack()->programNames().size(); }

StringArray VaporBank::programNames() const
{
    if (! canGenerate()) return getPack()->programNames();
    StringArray names;
    for (int i = 0; i < generator.size(); ++i) names.add (String::fromUTF8 (generator.program (i).name.c_str()));
    return names;
}

std::shared_ptr<VaporPack> VaporBank::getPack() const
{
    std::lock_guard<std::mutex> lk (packLock);
    return pack;
}

bool VaporBank::usePack (std::shared_ptr<VaporPack> finished)
{
    if (finished == nullptr || ! canGenerate() || finished->getHeader().dataSum != packSum (generator.size())) return false;
    std::lock_guard<std::mutex> lk (packLock);
    pack = std::move (finished);
    outdated = false;
    return true;
}

PackHeader VaporBank::packHeader (int programs) const
{
    PackHeader header;
    header.programs = programs;
    header.takes = vapor::kTakes;
    header.dataSum = packSum (programs);
    return header;
}

uint32 VaporBank::packSum (int programs) const
{
    if (! canGenerate()) return getPack()->getHeader().dataSum;
    auto sum = dataSum;
    for (int i = 0; i < programs; ++i)
    {
        const auto& name = generator.program (i).name;
        sum = crc32 (name.data(), name.size(), sum);
    }
    return sum;
}

double VaporBank::programSeconds (int index) const
{
    const auto& p = generator.program (index);
    return vapor::Generator::headFrames (p, (int) kSetRate) / kSetRate + (double) p.tail.frames / p.tail.fs;
}

std::array<float, 3> VaporBank::levelsOf (int index) const
{
    if (! canGenerate()) return getPack()->levelsOf (index);
    const auto& p = generator.program (index);
    return { p.earlyDb, p.lateDb, p.masterDb };
}

int VaporBank::earlyFrames (int index) const
{
    return canGenerate() ? vapor::Generator::headFrames (generator.program (index), (int) kSetRate) : getPack()->headFrames (index);
}

// ---- one take

int VaporBank::takesAtOnce()
{
    return jlimit (1, 4, (int) std::thread::hardware_concurrency() / 2);
}

bool VaporBank::generate (int index, int take, int rate, int threads, Order order, const StopCheck& stop, vapor::Pair& made)
{
    auto& active = order == Order::Pack ? packing : running;
    auto free = [&] {
        if (order == Order::First) return ! urgentRunning;
        if (urgent > 0 || running + packing >= takesAtOnce()) return false;
        if (order == Order::Others) return true;
        const bool playing = Time::getMillisecondCounter() - playedAt.load() < 2000;
        return waiting == 0 && packing < (playing ? std::max (1, takesAtOnce() / 2) : takesAtOnce());
    };
    auto enter = [&] (int change) {
        if (order == Order::First) urgent += change;
        if (order == Order::Others) waiting += change;
    };
    {
        std::unique_lock<std::mutex> lk (gate);
        enter (1);
        while (! free())
        {
            if (stop && stop())
            {
                enter (-1);
                lk.unlock();
                freed.notify_all();
                return false;
            }
            freed.wait_for (lk, std::chrono::milliseconds (10));
        }
        if (order == Order::First) urgentRunning = true;
        else ++active;
        if (order == Order::Others) --waiting;
    }
    made = generator.render (index, take, rate, threads, -1, stop);
    {
        std::lock_guard<std::mutex> lk (gate);
        if (order == Order::First) { urgentRunning = false; --urgent; }
        else --active;
    }
    freed.notify_all();
    return made.head.frames > 0 && made.tail.frames > 0;
}

bool VaporBank::renderForPack (int index, int take, int rate, const StopCheck& stop, Channels& head, Channels& tail)
{
    vapor::Pair made;
    if (! generate (index, take, rate, 1, Order::Pack, stop, made)) return false;
    head = std::move (made.head.path);
    tail = std::move (made.tail.path);
    return true;
}

bool VaporBank::render (int index, int take, double hostRate, double referenceRate, const std::array<float, 3>& levels, const StopCheck& stop,
                        Channels& head, Channels& tail, double& rate, String& error)
{
    float unit = 1.0f;
    bool loaded = false;
    if (const auto from = getPack(); from != nullptr && (! canGenerate() || std::min (hostRate, kSetRate) <= from->getHeader().rate))
    {
        float gainDb = 0.0f;
        const int at = canGenerate() ? from->programNames().indexOf (String::fromUTF8 (generator.program (index).name.c_str())) : index;
        String problem;
        if (at >= 0 && from->read (at, (take - 1) % from->getHeader().takes + 1, head, tail, gainDb, problem))
        {
            unit = Decibels::decibelsToGain (gainDb, -200.0f);
            rate = from->getHeader().rate;
            loaded = true;
        }
        else if (! canGenerate())
        {
            error = problem.isNotEmpty() ? problem : from->getFile().getFileName() + " cannot be read.";
            return false;
        }
    }
    if (! loaded)
    {
        vapor::Pair made;
        const bool first = take == 1;
        if (! generate (index, take, roundToInt (std::min (hostRate, kSetRate)),
                        first ? jlimit (1, vapor::kPaths, (int) std::thread::hardware_concurrency()) : 1,
                        first ? Order::First : Order::Others, stop, made))
        {
            if (! (stop && stop())) error = "Could not generate " + String::fromUTF8 (generator.program (index).name.c_str()) + ".";
            return false;
        }
        head = std::move (made.head.path);
        tail = std::move (made.tail.path);
        rate = std::min (hostRate, kSetRate);
        unit = (float) (referenceRate / rate);
    }
    const auto longest = (size_t) (concert7::kMaxIRSeconds * rate);
    auto finish = [&] (Channels& part, float partDb) {
        const bool off = partDb <= -100.0f || partDb == -20.0f;
        const float gain = off ? 0.0f : unit * Decibels::decibelsToGain (levels[2] + partDb, -200.0f);
        for (auto& c : part)
        {
            c.resize (std::min (c.size(), longest));
            for (auto& v : c) v *= gain;
        }
    };
    finish (head, levels[0]);
    finish (tail, levels[1]);
    return true;
}

// ---- the other takes, in the background

void VaporTakes::start (std::shared_ptr<VaporBank> bank, int index, double referenceRate, std::array<float, 3> levels, std::shared_ptr<const concert7::SourceIR> source)
{
    cancel();
    static constexpr int count = vapor::kTakes - 1;
    first = std::move (source);
    early.assign ((size_t) count, {});
    late.assign ((size_t) count, {});
    next = 0;
    remaining = count;
    stopping = false;
    for (int w = 0; w < VaporBank::takesAtOnce(); ++w)
        workers.emplace_back ([this, bank, index, referenceRate, levels] {
            for (int i; (i = next++) < count;)
            {
                double rate = 0.0;
                auto& head = early[(size_t) i];
                auto& tail = late[(size_t) i];
                String error;
                const StopCheck stop = [this] { return stopping.load(); };
                if (bank->render (index, i + 2, first->sampleRate, referenceRate, levels, stop, head, tail, rate, error)
                    && std::abs (rate - first->blockFileRate) < 0.5)
                {
                    if (! concert7::prepareSourceTake (head, *first, stop) || ! concert7::prepareSourceTake (tail, *first, stop)) return;
                }
                else if (stopping) return;
                else head[0].clear();
                remaining.fetch_sub (1, std::memory_order_release);
            }
        });
}

void VaporTakes::join()
{
    for (auto& w : workers) w.join();
    workers.clear();
}

void VaporTakes::cancel()
{
    stopping = true;
    join();
    first.reset();
    early.clear();
    late.clear();
}

std::shared_ptr<concert7::SourceIR> VaporTakes::result()
{
    if (! finished()) return nullptr;
    join();
    auto full = std::make_shared<concert7::SourceIR> (*first);
    for (size_t i = 0; i < early.size(); ++i)
        if (! early[i][0].empty())
        {
            full->earlyTakes.push_back (std::move (early[i]));
            full->lateTakes.push_back (std::move (late[i]));
        }
    full->takesLoaded = true;
    cancel();
    return full;
}
}
