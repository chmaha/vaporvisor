// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>

namespace visor
{
struct OnlineSet
{
    juce::String id, name, about, path, sha256, needs;
    juce::int64 bytes = 0;
    int programs = 0;

    bool playable() const;
};

using OnlineList = std::shared_ptr<const std::vector<OnlineSet>>;

class SetCatalog : private juce::Thread
{
public:
    explicit SetCatalog (const juce::File& keptCopy);
    ~SetCatalog() override;

    OnlineList list() const;
    void refresh();
    bool isBusy() const { return isThreadRunning(); }

    static std::vector<OnlineSet> read (const juce::String& json);

private:
    void run() override;
    void use (std::vector<OnlineSet> sets);

    const juce::File kept;
    juce::CriticalSection lock, streamLock;
    OnlineList current;
    std::atomic<juce::uint32> lastGood { 0 };
    juce::WebInputStream* active = nullptr;
};
}
