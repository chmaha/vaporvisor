// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_data_structures/juce_data_structures.h>
#include <memory>
#include <mutex>
#include "Parameters.h"
#include "visor/PackBuilder.h"
#include "visor/SetFiles.h"

namespace visor
{
class Shared
{
public:
    Shared();

    SetFiles& getSets() { return sets; }
    SetImporter& getImporter() { return importer; }
    PackBuilder& getPackBuilder() { return packBuilder; }

    static juce::File packTarget (const VaporBank& bank);
    juce::String buildPack (const std::shared_ptr<VaporBank>& bank);
    bool canCarryOnPack (const VaporBank& bank) const;

    juce::String getFirstSetId() const;
    void setLastSetId (const juce::String& id);
    const Program* startProgram (const Library& library) const;

    concert7::GroupMask getKeptGroups() const;
    void setKeptGroups (concert7::GroupMask mask);
    bool isKept (concert7::ParamGroup g) const { return (getKeptGroups() & concert7::groupBit (g)) != 0; }
    bool isLightTheme() const { std::lock_guard<std::mutex> lk (lock); return lightTheme; }
    void setLightTheme (bool on);
    int getColour() const { std::lock_guard<std::mutex> lk (lock); return colour; }
    void setColour (int c);
    juce::String getStartProgramId() const;
    void setStartProgramId (const juce::String& id);
    bool isWetByDefault() const { std::lock_guard<std::mutex> lk (lock); return wetByDefault; }
    void setWetByDefault (bool on);
    bool areSetsFolded() const { std::lock_guard<std::mutex> lk (lock); return setsFolded; }
    void setSetsFolded (bool on);

private:
    void store (const char* key, const juce::var& value);

    mutable std::mutex lock;
    std::unique_ptr<juce::PropertiesFile> settings;
    bool lightTheme = false, wetByDefault = false, setsFolded = false;
    int colour = 0;
    SetFiles sets;
    SetImporter importer { sets };
    PackBuilder packBuilder;
};
}
