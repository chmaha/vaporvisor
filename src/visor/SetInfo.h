// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "dsp/IRDesigner.h"

namespace visor
{
struct NonlinearShape { float plateauMax = 0.0f, plateau[4] {}, tail[5] {}, level[5] {}; };

struct PresetInfo
{
    juce::String id, name;
    int section = 0, number = 0;
    float decay = 0.0f, level = 0.0f;
    int pattern = -1;
    bool secondBank = false;

    float predelayMs = -1.0f, vlfDb = 1.0f;
    float lowMult = 0.0f, lowFreq = 0.0f, highMult = 0.0f, highFreq = 0.0f;
    float erRolloffHz = 0.0f, lateRolloffHz = 0.0f;
    float delayDb = -21.0f, delayMs = 0.0f;

    bool hasLowBand = false;
    float vlfFloorDb = 0.0f, vlfLayerDb = 0.0f, vlfSlope = 1.0f;
    concert7::VlfCourse vlfCut, vlfBoost;
    std::shared_ptr<const NonlinearShape> nonlinear;
};

struct SetSection
{
    juce::String name;
    juce::uint32 dark = 0, light = 0;
};

struct SetInfo
{
    juce::String id, name, version, defaultPreset;
    juce::uint32 dataSum = 0, packSum = 0;
    juce::int64 packBytes = 0;
    float level = 0.0f, minDecay = 0.02f, maxDecay = 60.0f;
    double referenceRate = 48000.0;
    std::vector<SetSection> sections;
    bool patternsKeepPresetLevel = false;
    juce::StringArray patterns;
    float motionSpin = -1.0f, motionWander = -1.0f, motionDepth = -1.0f;
    std::map<juce::String, PresetInfo> presets;
    juce::MemoryBlock packed;

    static std::shared_ptr<const SetInfo> fromJson (const std::string& json);
    static std::shared_ptr<const SetInfo> unpack (const void* packed, size_t size);
    static std::shared_ptr<const SetInfo> ofData (juce::uint32 dataSum);
    static std::shared_ptr<const SetInfo> ofPack (juce::uint32 packSum);
};
}
