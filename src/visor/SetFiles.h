// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include "Library.h"

namespace visor
{
struct SetEntry
{
    juce::String id, name, place;
    juce::File data, pack;
    bool ownData = false, ownPack = false;
    int programs = 0;
    juce::uint32 packSum = 0;
    juce::int64 dataSize = 0, dataTime = 0;

    bool own() const { return ownData || ownPack; }
    bool sameData (const SetEntry& o) const { return data == o.data && packSum == o.packSum && dataSize == o.dataSize && dataTime == o.dataTime; }
    bool sameFiles (const SetEntry& o) const { return sameData (o) && pack == o.pack; }
};

class SetFiles : private juce::Thread
{
public:
    SetFiles() : Thread ("VaporVisor sets") {}
    ~SetFiles() override { stopThread (20000); }

    static juce::File userFolder();
    static bool isSetFile (const juce::File& file) { return file.hasFileExtension ("irdata;irpack"); }

    void rescan();
    std::vector<SetEntry> list() const;
    bool find (const juce::String& id, SetEntry& entry) const;
    std::shared_ptr<const Library> open (const juce::String& id, juce::String& error);
    void openAll();
    juce::String remove (const juce::String& id);
    int revision() const { return changes.load(); }

private:
    struct Found
    {
        bool ok = false, isPack = false;
        juce::String id, name;
        int programs = 0;
        juce::uint32 packSum = 0;
    };
    struct Place { juce::File folder; juce::String name; };
    struct Seen { juce::int64 size = 0; juce::Time changed; Found found; };
    struct Opened { SetEntry entry; std::mutex lock; std::shared_ptr<const Library> library; };

    void run() override;

    static std::vector<Place> places();
    static Found look (const juce::File& file);
    Found lookOnce (const juce::File& file);

    mutable std::mutex lock;
    std::mutex openLock;
    std::vector<SetEntry> sets;
    std::map<juce::String, Seen> seen;
    std::map<juce::String, std::shared_ptr<Opened>> opened;
    std::atomic<int> changes { 0 };
};

class SetImporter : private juce::Thread
{
public:
    explicit SetImporter (SetFiles& f) : Thread ("VaporVisor import"), files (f) {}
    ~SetImporter() override { stopThread (20000); }

    void add (const juce::Array<juce::File>& list);
    void cancel();
    bool isBusy() const { return busy.load(); }

    struct State
    {
        bool busy = false, checking = false;
        double progress = 0.0;
        juce::String file;
    };
    State getState() const;

    struct Result { juce::StringArray problems, setIds; int serial = 0; };
    Result getResult() const;

private:
    void run() override;
    juce::String bring (const juce::File& from, juce::String& setId);
    void show (const juce::String& file, bool checking, double progress);

    SetFiles& files;
    mutable juce::CriticalSection lock;
    juce::Array<juce::File> waiting;
    State state;
    Result result;
    std::atomic<bool> busy { false };
};
}
