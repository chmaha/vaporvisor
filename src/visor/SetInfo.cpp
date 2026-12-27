// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "SetInfo.h"
#include "vapor/setinfo.h"

using namespace juce;

namespace visor
{
namespace
{
#include "sets_Vapor7.inc"
#include "sets_Vapor480.inc"
#include "sets_Vapor960.inc"

float number (const var& from, const char* key, float otherwise)
{
    const auto v = from.getProperty (key, {});
    return v.isInt() || v.isInt64() || v.isDouble() ? (float) (double) v : otherwise;
}

template <size_t N> bool numbers (const var& from, float (&to)[N])
{
    const auto* list = from.getArray();
    if (list == nullptr || list->size() != (int) N) return false;
    for (size_t i = 0; i < N; ++i) to[i] = (float) (double) list->getReference ((int) i);
    return true;
}

bool course (const var& from, concert7::VlfCourse& to)
{
    float v[4] {};
    if (! numbers (from, v) || v[2] <= 0.0f) return false;
    to = { v[0], v[1], v[2], v[3] };
    return true;
}

uint32 colour (const var& from, const char* key, uint32 otherwise)
{
    const auto text = from.getProperty (key, {}).toString();
    return text.length() == 7 && text.startsWithChar ('#') && text.substring (1).containsOnly ("0123456789abcdefABCDEF")
               ? (uint32) text.substring (1).getHexValue32() : otherwise;
}

PresetInfo preset (const var& from)
{
    PresetInfo p;
    p.id = from.getProperty ("id", {}).toString();
    p.name = from.getProperty ("name", {}).toString();
    p.section = (int) from.getProperty ("section", 0);
    p.number = (int) from.getProperty ("number", 0);
    p.decay = jlimit (0.0f, 60.0f, number (from, "decay", 0.0f));
    p.level = jlimit (-60.0f, 60.0f, number (from, "level", 0.0f));
    p.pattern = (int) from.getProperty ("pattern", -1);
    p.secondBank = (bool) from.getProperty ("secondBank", false);

    const auto start = from.getProperty ("start", {});
    p.predelayMs = number (start, "predelay", p.predelayMs);
    p.vlfDb = number (start, "veryLowFreq", p.vlfDb);
    p.lowMult = number (start, "lowMultiplier", p.lowMult);
    p.lowFreq = number (start, "lowFreq", p.lowFreq);
    p.highMult = number (start, "highMultiplier", p.highMult);
    p.highFreq = number (start, "highFreq", p.highFreq);
    p.erRolloffHz = number (start, "earlyRollOff", p.erRolloffHz);
    p.lateRolloffHz = number (start, "lateRollOff", p.lateRolloffHz);
    p.delayDb = number (start, "delayLevel", p.delayDb);
    p.delayMs = number (start, "delayTime", p.delayMs);

    if (const auto band = from.getProperty ("lowBand", {}); band.isObject())
    {
        p.vlfFloorDb = number (band, "floor", 0.0f);
        p.vlfLayerDb = number (band, "layer", 0.0f);
        p.vlfSlope = number (band, "slope", 1.0f);
        p.hasLowBand = course (band.getProperty ("cut", {}), p.vlfCut) && course (band.getProperty ("boost", {}), p.vlfBoost);
    }
    if (const auto shape = from.getProperty ("nonlinear", {}); shape.isObject())
    {
        auto n = std::make_shared<NonlinearShape>();
        n->plateauMax = number (shape, "plateauMax", 0.0f);
        if (numbers (shape.getProperty ("plateau", {}), n->plateau) && numbers (shape.getProperty ("tail", {}), n->tail)
            && numbers (shape.getProperty ("level", {}), n->level))
            p.nonlinear = std::move (n);
    }
    return p;
}

const std::vector<std::shared_ptr<const SetInfo>>& published()
{
    static const std::vector<std::shared_ptr<const SetInfo>> sets {
        SetInfo::unpack (kSetVapor7, kSetVapor7Size), SetInfo::unpack (kSetVapor480, kSetVapor480Size), SetInfo::unpack (kSetVapor960, kSetVapor960Size) };
    return sets;
}
}

std::shared_ptr<const SetInfo> SetInfo::fromJson (const std::string& json)
{
    if (json.empty()) return nullptr;
    const auto all = JSON::parse (String::fromUTF8 (json.data(), (int) json.size()));
    const auto set = all.getProperty ("set", {});
    const auto* presets = all.getProperty ("presets", {}).getArray();
    if ((int) all.getProperty ("format", 0) != 1 || ! set.isObject() || presets == nullptr) return nullptr;
    auto info = std::make_shared<SetInfo>();
    info->id = set.getProperty ("id", {}).toString();
    info->name = set.getProperty ("name", {}).toString();
    if (info->name.isEmpty() || info->id.isEmpty() || ! info->id.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789-_.")) return nullptr;
    info->version = set.getProperty ("version", {}).toString();
    info->dataSum = (uint32) (int64) set.getProperty ("dataSum", 0);
    info->packSum = (uint32) (int64) set.getProperty ("packSum", 0);
    info->packBytes = jlimit ((int64) 0, (int64) 1 << 40, (int64) set.getProperty ("packBytes", 0));
    info->level = jlimit (-90.0f, 60.0f, number (set, "level", 0.0f));
    info->referenceRate = jlimit (8000.0, 384000.0, (double) set.getProperty ("referenceRate", 48000.0));
    info->defaultPreset = set.getProperty ("defaultPreset", {}).toString();
    if (float range[2] {}; numbers (set.getProperty ("decayRange", {}), range) && range[0] > 0.0f && range[1] > range[0])
    {
        info->minDecay = range[0];
        info->maxDecay = range[1];
    }
    if (const auto* sections = set.getProperty ("sections", {}).getArray())
        for (const auto& s : *sections)
        {
            const auto c = s.getProperty ("colour", {});
            info->sections.push_back ({ s.getProperty ("name", {}).toString(), colour (c, "dark", 0), colour (c, "light", 0) });
        }
    const auto patterns = set.getProperty ("earlyPatterns", {});
    info->patternsKeepPresetLevel = patterns.getProperty ("level", {}).toString() == "preset";
    if (const auto* donors = patterns.getProperty ("presets", {}).getArray())
        for (const auto& d : *donors) info->patterns.add (d.isString() ? d.toString() : String());
    const auto start = set.getProperty ("start", {});
    info->motionSpin = number (start, "motionSpin", -1.0f);
    info->motionWander = number (start, "motionWander", -1.0f);
    info->motionDepth = number (start, "motionDepth", -1.0f);
    for (const auto& from : *presets)
    {
        auto p = preset (from);
        if (p.id.isEmpty() || ! isPositiveAndBelow (p.section, (int) info->sections.size())) return nullptr;
        info->presets[from.getProperty ("key", {}).toString()] = std::move (p);
    }
    MemoryOutputStream block;
    block.writeInt ((int) json.size());
    {
        GZIPCompressorOutputStream zip (block, 9);
        zip.write (json.data(), json.size());
    }
    info->packed = block.getMemoryBlock();
    return info;
}

std::shared_ptr<const SetInfo> SetInfo::unpack (const void* packed, size_t size)
{
    if (size <= 4) return nullptr;
    const auto* p = static_cast<const uint8_t*> (packed);
    std::string json;
    if (! vapor::SetInfo::unpack (p + 4, size - 4, vapor::SetInfo::number (p), json)) return nullptr;
    return fromJson (json);
}

std::shared_ptr<const SetInfo> SetInfo::ofData (uint32 sum)
{
    for (const auto& s : published()) if (s != nullptr && s->dataSum == sum) return s;
    return nullptr;
}

std::shared_ptr<const SetInfo> SetInfo::ofPack (uint32 sum)
{
    for (const auto& s : published()) if (s != nullptr && s->packSum == sum) return s;
    return nullptr;
}
}
