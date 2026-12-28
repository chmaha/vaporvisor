// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>
#include "dsp/IRDesigner.h"
#include "SetInfo.h"
#include "VaporSource.h"

namespace visor
{
struct Program
{
    juce::String id, sourceId, name, category;
    int section = 0, number = 0, index = -1;
    std::array<float, 3> levels {};
    PresetInfo info;
    std::shared_ptr<VaporBank> bank;
    std::shared_ptr<std::atomic<float>> decay, level;
};

class Library
{
public:
    explicit Library (std::shared_ptr<VaporBank> bank = {});

    const juce::String& setId() const { return id; }
    const juce::String& setName() const { return name; }
    const SetInfo& set() const { return *info; }
    const std::shared_ptr<VaporBank>& getBank() const { return bank; }
    bool empty() const { return programs.empty(); }

    const std::vector<Program>& getPrograms() const { return programs; }
    const Program* find (const juce::String& programId) const;
    int indexOf (const juce::String& programId) const;
    const std::vector<SetSection>& getSections() const { return sections; }
    const Program* defaultProgram() const;
    const Program* patternDonor (int pattern) const;

    static juce::String setOf (const juce::String& programId) { return programId.upToFirstOccurrenceOf ("/", false, false); }

private:
    void choosePatterns();

    std::shared_ptr<VaporBank> bank;
    std::shared_ptr<const SetInfo> info;
    juce::String id, name;
    std::vector<SetSection> sections;
    std::vector<Program> programs;
    juce::StringArray donors;
};

std::shared_ptr<concert7::SourceIR> loadProgram (const Library& library, const Program& program, double hostRate, juce::String& error,
                                                 bool allTakes = true, const StopCheck& stop = {}, const Program* levelsFrom = nullptr);

void noteDecay (const Program& program, const concert7::SourceIR& source);
float matchedLevelDb (const Channels& head, const Channels& tail);
}
