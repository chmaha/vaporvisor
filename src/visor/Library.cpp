// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "Library.h"
#include "Limits.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>

using namespace juce;

namespace visor
{
namespace
{
constexpr double kPinkTargetDb = -1.9, kLeastWhiteDb = -12.0;
constexpr uint32 kSectionColours[][2] = { { 0x70b8ff, 0x0d74ce }, { 0x3dd68c, 0x218358 }, { 0xffa057, 0xcc4e00 }, { 0xd19dff, 0x8145b5 },
                                          { 0x0bd8b6, 0x008573 }, { 0xff9592, 0xce2c31 }, { 0xffca16, 0xab6400 }, { 0xb0b4ba, 0x60646c } };
}

Library::Library (std::shared_ptr<VaporBank> from) : bank (std::move (from))
{
    if (bank == nullptr)
    {
        info = std::make_shared<SetInfo>();
        return;
    }
    info = bank->getInfo();
    const bool described = info != nullptr;
    if (! described) info = std::make_shared<SetInfo>();
    id = bank->setId();
    name = bank->setName();
    sections = info->sections;
    const auto names = bank->programNames();
    const auto sum = String::toHexString ((int) bank->packSum (names.size()));
    std::map<String, int> numbers;
    for (int i = 0; i < names.size(); ++i)
    {
        Program p;
        p.index = i;
        p.bank = bank;
        p.levels = bank->levelsOf (i);
        const auto known = info->presets.find (names[i]);
        if (known != info->presets.end())
        {
            p.info = known->second;
            p.section = p.info.section;
            p.number = p.info.number;
            p.name = p.info.name;
        }
        else
        {
            const bool grouped = names[i].containsChar ('/');
            const auto title = grouped ? names[i].fromFirstOccurrenceOf ("/", false, false) : names[i];
            const auto group = grouped ? names[i].upToFirstOccurrenceOf ("/", false, false) : String ("Programs");
            const auto at = std::find_if (sections.begin(), sections.end(), [&] (const SetSection& s) { return s.name == group; });
            p.section = (int) (at - sections.begin());
            if (at == sections.end())
            {
                const auto& c = kSectionColours[sections.size() % std::size (kSectionColours)];
                sections.push_back ({ group, c[0], c[1] });
            }
            const auto first = title.upToFirstOccurrenceOf (" ", false, false);
            const bool numbered = first != title && first.isNotEmpty() && first.containsOnly ("0123456789");
            p.number = numbered ? first.getIntValue() : ++numbers[group];
            p.name = numbered ? title.fromFirstOccurrenceOf (" ", false, false).trim() : title;
            p.info.id = bank->seedOf (i) != 0 ? String::toHexString ((int) bank->seedOf (i)).paddedLeft ('0', 8) : names[i];
        }
        p.category = sections[(size_t) p.section].name;
        p.id = id + "/" + p.info.id;
        p.sourceId = p.id + "#" + sum;
        p.decay = std::make_shared<std::atomic<float>> (p.info.decay);
        p.level = std::make_shared<std::atomic<float>> (known != info->presets.end() ? info->level + p.info.level : std::numeric_limits<float>::quiet_NaN());
        programs.push_back (std::move (p));
    }
    std::stable_sort (programs.begin(), programs.end(), [] (const Program& a, const Program& b) {
        return a.section != b.section ? a.section < b.section : a.number < b.number;
    });
    donors = info->patterns;
    if (! described) choosePatterns();
}

void Library::choosePatterns()
{
    std::vector<std::pair<int, String>> byLength;
    for (const auto& p : programs) byLength.push_back ({ bank->earlyFrames (p.index), p.info.id });
    std::stable_sort (byLength.begin(), byLength.end());
    if (byLength.size() < 2) return;
    for (int i = 0; i < kNumEarlyPatterns; ++i)
        donors.add (byLength[(size_t) std::lround ((double) i * (double) (byLength.size() - 1) / (kNumEarlyPatterns - 1))].second);
}

const Program* Library::find (const String& programId) const
{
    const int i = indexOf (programId);
    return i >= 0 ? &programs[(size_t) i] : nullptr;
}

int Library::indexOf (const String& programId) const
{
    for (int i = 0; i < (int) programs.size(); ++i)
        if (programs[(size_t) i].id == programId) return i;
    return -1;
}

const Program* Library::defaultProgram() const
{
    if (const auto* chosen = find (id + "/" + info->defaultPreset)) return chosen;
    return programs.empty() ? nullptr : &programs.front();
}

const Program* Library::patternDonor (int pattern) const
{
    return isPositiveAndBelow (pattern, donors.size()) && donors[pattern].isNotEmpty() ? find (id + "/" + donors[pattern]) : nullptr;
}

float matchedLevelDb (const Channels& head, const Channels& tail)
{
    static constexpr double pole[6] = { 0.99886, 0.99332, 0.969, 0.8665, 0.55, -0.7616 };
    static constexpr double part[6] = { 0.0555179, 0.0750759, 0.153852, 0.3104856, 0.5329522, -0.016898 };
    static constexpr double pinkGain = 0.380625;
    double pink = 0.0, white = 0.0;
    for (size_t out = 0; out < 2; ++out)
    {
        double z[4] = {}, s[6] = {}, last = 0.0;
        for (size_t k = 0; k < std::max (head[0].size(), tail[0].size()); ++k)
        {
            double x = 0.0;
            for (size_t c : { out, out + 2 })
            {
                if (k < head[c].size()) x += head[c][k];
                if (k < tail[c].size()) x += tail[c][k];
            }
            const double y = 1.53512485958697 * x + z[0];
            z[0] = -2.69169618940638 * x + 1.69065929318241 * y + z[1];
            z[1] = 1.19839281085285 * x - 0.73248077421585 * y;
            const double w = y + z[2];
            z[2] = -2.0 * y + 1.99004745483398 * w + z[3];
            z[3] = y - 0.99007225036621 * w;
            double v = 0.5362 * w + 0.115926 * last;
            for (int i = 0; i < 6; ++i) v += s[i] = pole[i] * s[i] + part[i] * w;
            last = w;
            white += w * w;
            pink += v * v;
        }
    }
    return (float) std::max (kPinkTargetDb - 10.0 * std::log10 (pinkGain * pinkGain * pink + 1e-30), kLeastWhiteDb - 10.0 * std::log10 (white + 1e-30));
}

void noteDecay (const Program& program, const concert7::SourceIR& source)
{
    if (program.decay->load() <= 0.0f) *program.decay = jlimit (kMinDecay, kMaxDecay, std::round (source.nativeRT * 100.0f) / 100.0f);
}

std::shared_ptr<concert7::SourceIR> loadProgram (const Library& library, const Program& program, double hostRate, String& error,
                                                 bool allTakes, const StopCheck& stop, const Program* levelsFrom)
{
    Channels head, tail;
    double rate = 0.0;
    const auto& leveled = levelsFrom != nullptr ? *levelsFrom : program;
    const auto levels = leveled.levels;
    if (! program.bank->render (program.index, 1, hostRate, library.set().referenceRate, levels, stop, head, tail, rate, error))
    {
        if (error.isEmpty()) error = "Could not generate " + program.name;
        return nullptr;
    }
    if (std::isnan (program.level->load())) *program.level = matchedLevelDb (head, tail);
    auto src = concert7::makeSourceIR (std::move (head), std::move (tail), {}, true, rate, hostRate, program.name, leveled.level->load(), 1.0f, false);
    src->presetId = program.sourceId;
    noteDecay (program, *src);
    if (! allTakes) return src;
    VaporTakes takes;
    takes.start (program.bank, program.index, library.set().referenceRate, levels, src);
    while (! takes.finished())
    {
        if (stop && stop()) return nullptr;
        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }
    return takes.result();
}
}
