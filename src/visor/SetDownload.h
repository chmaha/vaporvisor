// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <map>
#include "SetFiles.h"

namespace visor
{
struct OnlineSet
{
    const char* id;
    const char* name;
    const char* about;
    const char* path;
    juce::int64 bytes;
    int programs;
};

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

    static const std::vector<OnlineSet>& sets();
    static juce::File target (const OnlineSet& set) { return SetFiles::userFolder().getChildFile (juce::String (set.name) + ".irpack"); }
    static juce::File unfinished (const OnlineSet& set) { return target (set).getSiblingFile (target (set).getFileName() + ".download"); }

    void start (int index);
    void stop (int index);
    bool isBusy() const { return busy.load(); }
    State getState (int index) const;

private:
    enum class Result { Complete, Interrupted, Refused, NoSpace, CannotWrite };
    void run() override;
    void bring (int index);
    Result fetch (int index, const juce::File& part);
    bool stopped() const { return threadShouldExit() || leave.load(); }
    void show (int index, Phase phase, const juce::String& message = {});

    SetFiles& files;
    juce::CriticalSection lock, streamLock;
    std::map<int, State> states;
    juce::Array<int> waiting;
    int current = -1;
    std::atomic<bool> busy { false }, leave { false };
    juce::WebInputStream* active = nullptr;
};
}
