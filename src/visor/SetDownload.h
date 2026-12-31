// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <map>
#include "SetCatalog.h"
#include "SetFiles.h"

namespace visor
{
class SetDownload : private juce::Thread
{
public:
    enum class Phase { Idle, Waiting, Downloading, Checking, Stopped, Done, Failed };
    struct State
    {
        Phase phase = Phase::Idle;
        juce::int64 done = 0, total = 0;
        int secondsLeft = -1;
        juce::String message;
    };

    explicit SetDownload (SetFiles& f) : Thread ("VaporVisor download"), files (f) {}
    ~SetDownload() override;

    static juce::File target (const OnlineSet& set) { return SetFiles::userFolder().getChildFile (set.name + ".irpack"); }
    static juce::File unfinished (const OnlineSet& set) { return target (set).getSiblingFile (target (set).getFileName() + ".download"); }

    void start (const OnlineSet& set);
    void stop (const juce::String& id);
    bool isBusy() const { return busy.load(); }
    State getState (const juce::String& id) const;

private:
    enum class Result { Complete, Interrupted, Refused, NoSpace, CannotWrite };
    void run() override;
    void bring (const OnlineSet& set);
    Result fetch (const OnlineSet& set, const juce::File& part);
    bool isWhole (const OnlineSet& set, const juce::File& file) const;
    bool stopped() const { return threadShouldExit() || leave.load(); }
    void show (const juce::String& id, Phase phase, const juce::String& message = {});

    SetFiles& files;
    juce::CriticalSection lock, streamLock;
    std::map<juce::String, State> states;
    std::vector<OnlineSet> waiting;
    juce::String current;
    std::atomic<bool> busy { false }, leave { false };
    juce::WebInputStream* active = nullptr;
};
}
