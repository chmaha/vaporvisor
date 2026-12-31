// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include <set>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <thread>
#include "dsp/ConvolutionEngine.h"
#include "dsp/IRDesigner.h"
#include "visor/Library.h"
#include "Processor.h"
#include "Editor.h"
#include "vapor/setinfo.h"
#include "visor/PackBuilder.h"
#include <random>
#if defined (__GLIBC__)
 #include <malloc.h>
#endif

using namespace juce;
using namespace concert7;
using visor::Library;
using visor::Program;

namespace
{
double seconds (std::chrono::steady_clock::time_point a)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - a).count();
}

double db (double x) { return x > 0.0 ? 20.0 * std::log10 (x) : -400.0; }

const char* const kLargeHall = "vapor960/062ccee9";

String presetAt (const visor::VisorProcessor& proc, const String& category, int place = 0)
{
    for (const auto& p : proc.library()->getPrograms())
        if (p.category == category && place-- == 0) return p.id;
    return {};
}

std::vector<float> wholeResponse (const concert7::BuiltIR& ir, int c, bool asConvolved = false)
{
    constexpr float kConvolverFloor = 1.0e-6f;
    auto out = ir.ch[(size_t) c];
    auto late = ir.late[(size_t) c];
    if (asConvolved)
        for (auto* part : { &out, &late })
            while (! part->empty() && std::abs (part->back()) < kConvolverFloor) part->pop_back();
    out.resize (std::max (out.size(), late.size()), 0.0f);
    for (size_t i = 0; i < late.size(); ++i) out[i] += late[i];
    return out;
}

}

namespace
{
struct Rendered
{
    std::vector<float> l, r;
};

Rendered renderImpulse (visor::VisorProcessor& proc, int block, double rate, double seconds, int side)
{
    const int total = (int) (seconds * rate) / block * block;
    AudioBuffer<float> buf (2, block);
    MidiBuffer midi;
    Rendered out;
    out.l.resize ((size_t) total);
    out.r.resize ((size_t) total);
    for (int pos = 0; pos < total; pos += block)
    {
        buf.clear();
        for (int c = 0; pos == 0 && c < 2; ++c) if (side < 0 || side == c) buf.setSample (c, 0, 1.0f);
        proc.processBlock (buf, midi);
        std::copy (buf.getReadPointer (0), buf.getReadPointer (0) + block, out.l.begin() + pos);
        std::copy (buf.getReadPointer (1), buf.getReadPointer (1) + block, out.r.begin() + pos);
    }
    return out;
}

void settle (visor::VisorProcessor& proc, int block, double rate)
{
    proc.waitUntilIdle (20000);
    AudioBuffer<float> buf (std::max (proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    for (int i = 0; i < (int) (0.3 * rate) / block; ++i)
    {
        buf.clear();
        proc.processBlock (buf, midi);
    }
    proc.waitUntilIdle (20000);
    for (int i = 0; i < (int) (0.3 * rate) / block; ++i)
    {
        buf.clear();
        proc.processBlock (buf, midi);
    }
}

void quiet (visor::VisorProcessor& proc, int block, double rate)
{
    const auto ir = proc.getCurrentIR();
    const double seconds = (ir != nullptr ? ir->length() / std::max (1.0, ir->sampleRate) : 4.0) + 0.5;
    AudioBuffer<float> buf (std::max (proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    for (int i = 0; i < (int) (seconds * rate) / block + 1; ++i)
    {
        buf.clear();
        proc.processBlock (buf, midi);
    }
}

void setParam (visor::VisorProcessor& proc, const char* id, float value)
{
    auto* p = proc.getAPVTS().getParameter (id);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}

double energyDb (const std::vector<float>& x, size_t from, size_t to)
{
    double e = 0.0;
    for (size_t i = from; i < std::min (to, x.size()); ++i) e += (double) x[i] * x[i];
    return 10.0 * std::log10 (std::max (e, 1e-30));
}

size_t lastAbove (const std::vector<float>& x, float thr)
{
    for (size_t i = x.size(); i-- > 0;)
        if (std::abs (x[i]) > thr) return i;
    return 0;
}

double residualDb (const std::vector<float>& a, const std::vector<float>& b)
{
    double e = 0, s = 0;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
    {
        e += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
        s += (double) b[i] * b[i];
    }
    return 10.0 * std::log10 (std::max (e, 1e-300) / std::max (s, 1e-300));
}

int cmdPlugin (double rate, int block)
{
    MessageManager::getInstance();
    int failures = 0;
    auto fail = [&] (const String& m) { ++failures; std::cout << "FAIL " << m << std::endl; };

    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, rate, block);
    proc.prepareToPlay (rate, block);
    std::cout << proc.library()->getPrograms().size() << " programs, section " << proc.library()->getSections().size() << std::endl;
    settle (proc, block, rate);
    const auto st = proc.getStatus();
    std::cout << "default: " << st.category << " " << st.number << " " << st.presetName << ", decay param "
              << proc.getAPVTS().getParameter (ParamID::decay)->getCurrentValueAsText() << " (native " << st.nativeRT << ")" << std::endl;
    std::cout << "Weave off here: these checks compare with the static response" << std::endl;
    proc.setWeaveForChecks (false);
    settle (proc, block, rate);

    {
        setParam (proc, ParamID::mix, 100.0f);
        settle (proc, block, rate);
        auto ir = proc.getCurrentIR();
        for (int side = 0; side < 2; ++side)
        {
            auto out = renderImpulse (proc, block, rate, ir->length() / rate + 0.5, side);
            const auto refL = wholeResponse (*ir, side == 0 ? 0 : 2, true), refR = wholeResponse (*ir, side == 0 ? 1 : 3, true);
            double e = 0, s = 0;
            for (size_t i = 0; i < out.l.size(); ++i)
            {
                const double a = i < refL.size() ? refL[i] : 0.0, b = i < refR.size() ? refR[i] : 0.0;
                e += (out.l[i] - a) * (out.l[i] - a) + (out.r[i] - b) * (out.r[i] - b);
                s += a * a + b * b;
            }
            const double resid = 10.0 * std::log10 (std::max (e, 1e-300) / s);
            std::cout << "mix 100 %, impulse " << (side == 0 ? "L" : "R") << ": plugin output vs designed response "
                      << String (resid, 1) << " dB" << std::endl;
            if (resid > -75.0) fail ("plugin output differs from the response");
        }
        setParam (proc, ParamID::mix, 35.0f);
    }

    {
        const auto& programs = proc.library()->getPrograms();
        double minDb = 1e9, maxDb = -1e9;
        String minName, maxName;
        int silent = 0, nonFinite = 0;
        for (int i = 0; i < (int) programs.size(); ++i)
        {
            proc.selectProgramIndex (i);
            settle (proc, block, rate);
            setParam (proc, ParamID::mix, 100.0f);
            settle (proc, block, rate);
            auto out = renderImpulse (proc, block, rate, 1.0, 0);
            bool finite = true;
            for (size_t k = 0; k < out.l.size(); ++k) finite = finite && std::isfinite (out.l[k]) && std::isfinite (out.r[k]);
            const double db = 10.0 * std::log10 (std::pow (10.0, energyDb (out.l, 0, out.l.size()) / 10.0)
                                                 + std::pow (10.0, energyDb (out.r, 0, out.r.size()) / 10.0));
            const auto s = proc.getStatus();
            const String name = s.category + "/" + s.presetName;
            if (! finite) { ++nonFinite; fail (name + " not finite"); }
            if (db < -60.0) { ++silent; fail (name + " silent"); }
            if (s.category != programs[(size_t) i].category || s.presetName != programs[(size_t) i].name) fail (name + " wrong program loaded");
            if (db < minDb) { minDb = db; minName = name; }
            if (db > maxDb) { maxDb = db; maxName = name; }
        }
        std::cout << "all " << programs.size() << " programs sound: first second of wet energy " << String (minDb, 1) << " dB ("
                  << minName << ") .. " << String (maxDb, 1) << " dB (" << maxName << "), " << silent << " silent, "
                  << nonFinite << " non-finite" << std::endl;
    }

    {
        proc.selectPreset (kLargeHall, true);
        settle (proc, block, rate);
        setParam (proc, ParamID::mix, 100.0f);
        const float native = proc.getStatus().nativeRT;
        for (float factor : { 0.5f, 1.0f, 2.0f })
        {
            setParam (proc, ParamID::decay, native * factor);
            settle (proc, block, rate);
            auto ir = proc.getCurrentIR();
            auto out = renderImpulse (proc, block, rate, 20.0, 0);
            const double peak = std::max (*std::max_element (out.l.begin(), out.l.end()), -*std::min_element (out.l.begin(), out.l.end()));
            const double t60 = lastAbove (out.l, (float) (peak * 1e-3)) / rate;
            std::cout << "Large Hall decay x" << factor << ": param " << proc.getAPVTS().getParameter (ParamID::decay)->getCurrentValueAsText()
                      << ", built response " << String (ir->length() / rate, 2) << " s, -60 dB of peak reached at " << String (t60, 2) << " s" << std::endl;
        }
        setParam (proc, ParamID::decay, native);

        auto ir = proc.getCurrentIR();
        const size_t split = (size_t) (ir->splitSeconds * rate);
        auto windows = [&] (const Rendered& o) {
            return std::pair<double, double> { energyDb (o.l, 0, split), energyDb (o.l, split, split + (size_t) (0.4 * rate)) };
        };
        settle (proc, block, rate);
        quiet (proc, block, rate);
        const auto unducked = renderImpulse (proc, block, rate, 2.0, 0);
        const auto off = windows (unducked);
        setParam (proc, ParamID::duckThreshold, 0.0f);
        setParam (proc, visor::SkyID::duckRatio, 1.0f);
        setParam (proc, visor::SkyID::duckOn, 1.0f);
        settle (proc, block, rate);
        quiet (proc, block, rate);
        {
            const double idle = residualDb (renderImpulse (proc, block, rate, 2.0, 0).l, unducked.l);
            std::cout << "Late ducker on, nothing to duck: difference from off " << String (idle, 1) << " dB, split "
                      << (int) proc.getCurrentIR()->hasLate() << std::endl;
            if (! proc.getCurrentIR()->hasLate()) fail ("Late duck did not split the response");
            if (idle > -60.0) fail ("an idle ducker changes the reverb");
        }
        double earlyOnly = 0;
        {
            const auto parts = proc.getCurrentIR();
            const auto whole = wholeResponse (*parts, 0);
            earlyOnly = energyDb (parts->ch[0], 0, split) - energyDb (whole, 0, split);
        }
        setParam (proc, ParamID::duckThreshold, -60.0f);
        setParam (proc, ParamID::duckRelease, 1000.0f);
        setParam (proc, visor::SkyID::duckRatio, 4.0f);
        std::pair<double, double> modes[2];
        for (int m = 0; m < 2; ++m)
        {
            setParam (proc, visor::SkyID::duckMode, (float) m);
            settle (proc, block, rate);
            modes[m] = windows (renderImpulse (proc, block, rate, 2.0, 0));
        }
        std::cout << "duck 4:1 from -60 dB, split at " << String (1000.0 * ir->splitSeconds, 1) << " ms: early / late window change, Late mode "
                  << String (modes[0].first - off.first, 2) << " / " << String (modes[0].second - off.second, 2) << " dB, Wet mode "
                  << String (modes[1].first - off.first, 2) << " / " << String (modes[1].second - off.second, 2) << " dB" << std::endl;
        std::cout << "  the early part alone is " << String (earlyOnly, 2) << " dB of the early window" << std::endl;
        if (modes[0].first - off.first < std::min (0.0, earlyOnly) - 0.5 || modes[0].first - off.first > 1.0) fail ("Late duck touched the early reflections");
        if (modes[0].second - off.second > -6.0) fail ("Late duck did not duck the tail");
        if (modes[1].first - off.first > -3.0) fail ("Wet duck did not duck the early reflections");
        {
            setParam (proc, visor::SkyID::duckMode, 0.0f);
            setParam (proc, visor::SkyID::duckOn, 0.0f);
            setParam (proc, visor::SkyID::vlfLevel, 6.0f);
            settle (proc, block, rate);
            const auto vlfOff = renderImpulse (proc, block, rate, 2.0, 0);
            setParam (proc, visor::SkyID::duckOn, 1.0f);
            settle (proc, block, rate);
            const auto vlfDucked = renderImpulse (proc, block, rate, 2.0, 0);
            std::vector<float> dl (vlfOff.l.size());
            for (size_t i = 0; i < dl.size(); ++i) dl[i] = vlfOff.l[i] - vlfDucked.l[i];
            const double removed = energyDb (dl, 0, split) - energyDb (vlfOff.l, 0, split);
            std::cout << "Late duck with VLF +6 dB: early window " << String (energyDb (vlfDucked.l, 0, split) - energyDb (vlfOff.l, 0, split), 2)
                      << " dB (the VLF layer ducks; removed part " << String (removed, 1) << " dB of the window)" << std::endl;
        }
        setParam (proc, visor::SkyID::duckOn, 0.0f);
        setParam (proc, visor::SkyID::duckMode, 0.0f);
        setParam (proc, visor::SkyID::vlfLevel, 0.0f);

        setParam (proc, ParamID::mix, 35.0f);
        settle (proc, block, rate);
        const auto plain = renderImpulse (proc, block, rate, 2.0, 0);
        std::cout << "mix 35 %: dry " << String (plain.l[0], 4) << " (Smooth law)" << std::endl;
        if (std::abs (plain.l[0] - 1.0f) > 0.01f) fail ("Smooth law dry gain at 35 % is not unity");
    }

    {
        std::mt19937 rng (7);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        auto& params = proc.getParameters();
        AudioBuffer<float> buf (2, block);
        MidiBuffer midi;
        std::normal_distribution<float> noise (0.0f, 0.1f);
        double peak = 0.0;
        bool finite = true;
        for (int round = 0; round < 40; ++round)
        {
            for (int k = 0; k < 6; ++k)
            {
                auto* prm = params[(int) (u (rng) * params.size()) % params.size()];
                prm->setValueNotifyingHost (u (rng));
            }
            for (int b = 0; b < (int) (0.25 * rate) / block; ++b)
            {
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i) buf.setSample (c, i, noise (rng));
                proc.processBlock (buf, midi);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i)
                    {
                        const float v = buf.getSample (c, i);
                        finite = finite && std::isfinite (v);
                        peak = std::max (peak, (double) std::abs (v));
                    }
            }
        }
        proc.waitUntilIdle (20000);
        std::cout << "random parameter changes with noise in, 40 rounds: output " << (finite ? "finite" : "NOT FINITE")
                  << ", peak " << String (Decibels::gainToDecibels (peak), 1) << " dBFS" << std::endl;
        if (! finite) fail ("non-finite output under parameter changes");
    }

    {
        for (auto* prm : proc.getParameters()) prm->setValueNotifyingHost (prm->getDefaultValue());
        proc.selectPreset (kLargeHall, true);
        settle (proc, block, rate);
        MemoryBlock state;
        proc.getStateInformation (state);
        visor::VisorProcessor other;
        other.setPlayConfigDetails (2, 2, rate, block);
        other.prepareToPlay (rate, block);
        setParam (proc, ParamID::decay, 5.0f);
        setParam (proc, visor::SkyID::eqOn, 1.0f);
        proc.selectPreset (presetAt (proc, "Plates 1"), false);
        settle (proc, block, rate);
        proc.getStateInformation (state);
        other.setStateInformation (state.getData(), (int) state.getSize());
        settle (other, block, rate);
        const bool same = other.getPresetId() == proc.getPresetId()
                       && std::abs (other.getAPVTS().getRawParameterValue (ParamID::decay)->load() - 5.0f) < 1e-3f
                       && other.getAPVTS().getRawParameterValue (visor::SkyID::eqOn)->load() > 0.5f;
        std::cout << "state round trip: " << (same ? "ok" : "MISMATCH") << " (" << other.getPresetId() << ", decay "
                  << other.getAPVTS().getParameter (ParamID::decay)->getCurrentValueAsText() << ")" << std::endl;
        if (! same) fail ("state round trip");
    }

    {
        for (auto* prm : proc.getParameters()) prm->setValueNotifyingHost (prm->getDefaultValue());
        proc.selectPreset (kLargeHall, true);
        settle (proc, block, rate);
        AudioBuffer<float> buf (2, block);
        MidiBuffer midi;
        std::mt19937 rng (3);
        std::normal_distribution<float> noise (0.0f, 0.1f);
        const int blocks = (int) (10.0 * rate) / block;
        double busy = 0.0;
        for (int b = 0; b < blocks; ++b)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < block; ++i) buf.setSample (c, i, noise (rng));
            const auto t0 = std::chrono::steady_clock::now();
            proc.processBlock (buf, midi);
            busy += seconds (t0);
        }
        std::cout << "CPU, Large Hall true stereo, block " << block << ": " << String (100.0 * busy / 10.0, 2)
                  << " % of real time on the audio thread (convolver tail threads not counted)" << std::endl;
    }

    std::cout << (failures == 0 ? "plugin checks passed" : String (failures) + " failures") << std::endl;
    return failures == 0 ? 0 : 1;
}
}

namespace
{
double waitForReverb (AudioProcessor& proc, double rate, int block, double limitSeconds)
{
    AudioBuffer<float> b (std::max (proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    const double start = Time::getMillisecondCounterHiRes();
    const int round = (int) (0.3 * rate) / block;
    bool heard = false;
    while (! heard && Time::getMillisecondCounterHiRes() - start < limitSeconds * 1000.0)
    {
        for (int k = 0; k < round; ++k)
        {
            b.clear();
            if (k == 0) b.setSample (0, 0, 1.0f);
            proc.processBlock (b, midi);
            if (k > round / 4 && b.getMagnitude (0, 0, block) > 1e-6f) heard = true;
        }
        Thread::sleep (50);
    }
    const double taken = (Time::getMillisecondCounterHiRes() - start) / 1000.0;
    for (int pos = 0; pos < (int) (8.0 * rate); pos += block) { b.clear(); proc.processBlock (b, midi); }
    return heard ? taken : -1.0;
}

int cmdVst3 (const String& path, double rate, int block)
{
    int failures = 0;
    AudioPluginFormatManager fm;
    fm.addFormat (std::make_unique<VST3PluginFormat>());
    OwnedArray<PluginDescription> found;
    VST3PluginFormat vst3;
    vst3.findAllTypesForFile (found, path);
    if (found.isEmpty()) { std::cout << "no VST3 plugin in " << path << std::endl; return 1; }
    String err;
    auto inst = fm.createPluginInstance (*found[0], rate, block, err);
    if (inst == nullptr) { std::cout << "cannot load: " << err << std::endl; return 1; }
    std::cout << "loaded " << inst->getName() << ", " << inst->getParameters().size() << " parameters, " << inst->getNumPrograms()
              << " programs, program 0 = " << inst->getProgramName (0) << std::endl;
    inst->setPlayConfigDetails (2, 2, rate, block);
    inst->prepareToPlay (rate, block);
    Thread::sleep (1500);
    const double first = waitForReverb (*inst, rate, block, 40.0);
    std::cout << (first < 0.0 ? "FAIL no reverb" : "reverb heard") << ", waited " << String (first, 1) << " s more" << std::endl;
    if (first < 0.0) ++failures;
    AudioBuffer<float> buf (2, block);
    MidiBuffer midi;
    std::vector<float> l;
    for (int pos = 0; pos < (int) (4.0 * rate); pos += block)
    {
        buf.clear();
        if (pos == 0) buf.setSample (0, 0, 1.0f);
        inst->processBlock (buf, midi);
        l.insert (l.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
    }
    bool finite = true;
    for (float v : l) finite = finite && std::isfinite (v);
    for (double t : { 0.1, 0.5, 1.0, 2.0, 3.0 })
    {
        const size_t a = (size_t) (t * rate);
        std::cout << "  " << t << " s: " << String (energyDb (l, a, a + 4800) - 10.0 * std::log10 (4800.0), 1) << " dB rms" << std::endl;
    }
    std::cout << "output " << (finite ? "finite" : "NOT FINITE") << std::endl;
    for (const auto& set : { AudioChannelSet::quadraphonic(), AudioChannelSet::create5point1(), AudioChannelSet::create7point1(),
                             AudioChannelSet::create7point1point2(), AudioChannelSet::create7point1point4() })
    {
        auto sur = fm.createPluginInstance (*found[0], rate, block, err);
        AudioProcessor::BusesLayout layout = sur->getBusesLayout();
        layout.getChannelSet (true, 0) = set;
        layout.getChannelSet (false, 0) = set;
        if (layout.inputBuses.size() > 1) layout.getChannelSet (true, 1) = set;
        const bool ok = sur->setBusesLayout (layout);
        std::cout << "  sidechain " << sur->getBusesLayout().getChannelSet (true, 1).getDescription() << std::endl;
        const int n = set.size();
        String levels;
        int silent = 0;
        if (ok)
        {
            sur->prepareToPlay (rate, block);
            Thread::sleep (2500);
            if (waitForReverb (*sur, rate, block, 40.0) < 0.0) { ++failures; std::cout << "FAIL no reverb" << std::endl; }
            AudioBuffer<float> b (std::max (sur->getTotalNumInputChannels(), sur->getTotalNumOutputChannels()), block);
            std::vector<double> e ((size_t) n, 0.0);
            for (int pos = 0; pos < (int) (2.0 * rate); pos += block)
            {
                b.clear();
                if (pos == 0) b.setSample (0, 0, 1.0f);
                sur->processBlock (b, midi);
                for (int c = 0; c < n; ++c)
                    for (int i = 0; i < block; ++i) e[(size_t) c] += (double) b.getSample (c, i) * b.getSample (c, i);
            }
            const int lfe = set.getChannelIndexForType (AudioChannelSet::ChannelType::LFE);
            for (int c = 0; c < n; ++c)
            {
                levels << String (10.0 * std::log10 (e[(size_t) c] + 1e-30), 0) << " ";
                if (c != lfe && e[(size_t) c] < 1e-6) ++silent;
            }
        }
        std::cout << "surround " << set.getDescription() << ": " << (ok ? "accepted" : "REFUSED") << ", " << levels << "dB, "
                  << silent << " silent" << std::endl;
    }
    MemoryBlock state;
    if (std::unique_ptr<AudioProcessorEditor> ed { inst->createEditorIfNeeded() })
    {
        for (int i = 0; i < 10; ++i) MessageManager::getInstance()->runDispatchLoopUntil (30);
        std::cout << "editor opened, " << ed->getWidth() << "x" << ed->getHeight() << std::endl;
        inst->editorBeingDeleted (ed.get());
    }
    else std::cout << "no editor" << std::endl;
    inst->getStateInformation (state);
    std::cout << "state " << state.getSize() << " bytes" << std::endl;
    inst->releaseResources();
    return finite && failures == 0 ? 0 : 1;
}
}

namespace
{
int cmdGui (const File& outDir, double rate, int block, float shotScale, bool light, int colour)
{
    MessageManager::getInstance();
    int failures = 0;
    auto fail = [&] (const String& m) { ++failures; std::cout << "FAIL " << m << std::endl; };
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, rate, block);
    proc.prepareToPlay (rate, block);
    settle (proc, block, rate);
    MessageManager::getInstance()->runDispatchLoopUntil (100);
    settle (proc, block, rate);
    auto value = [&] (const char* id) { auto* p = proc.getAPVTS().getParameter (id); return p->convertFrom0to1 (p->getValue()); };
    auto noise = [&] (int blocks) {
        AudioBuffer<float> b (2, block);
        MidiBuffer m;
        Random r (1);
        for (int i = 0; i < blocks; ++i)
        {
            for (int c = 0; c < 2; ++c)
                for (int s = 0; s < block; ++s) b.setSample (c, s, 0.3f * (r.nextFloat() * 2.0f - 1.0f));
            proc.processBlock (b, m);
        }
    };
    noise (40);
    std::unique_ptr<visor::VisorEditor> ed (dynamic_cast<visor::VisorEditor*> (proc.createEditor()));
    if (ed == nullptr) { std::cout << "FAIL no editor" << std::endl; return 1; }
    ed->tick();
    outDir.createDirectory();
    auto& gui = ed->getGui();
    auto shot = [&] (const String& name) {
        noise (4);
        ed->tick();
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, shotScale);
        auto file = outDir.getChildFile (name + ".png");
        file.deleteFile();
        FileOutputStream os (file);
        PNGImageFormat().writeImageToStream (img, os);
        std::cout << "wrote " << file.getFullPathName() << " " << img.getWidth() << "x" << img.getHeight() << std::endl;
    };
    double clock = 100.0;
    auto click = [&] (double x, double y, int times = 1) {
        for (int i = 0; i < times; ++i)
        {
            ambience::GuiInput in;
            in.mouseX = (x + gui.side()) * shotScale; in.mouseY = y * shotScale; in.now = clock;
            gui.update (in);
            in.left = true; clock += 0.05; in.now = clock;
            gui.update (in);
            in.left = false; clock += 0.05; in.now = clock;
            gui.update (in);
        }
        clock += 1.0;
        ed->tick();
    };
    {
        namespace O = ambience::GuiOptions;
        const bool saved = ed->option (O::kLight);
        Colour corner[2];
        for (int i = 0; i < 2; ++i)
        {
            ed->setOption (O::kLight, i == 1);
            ed->tick();
            corner[i] = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f).getPixelAt (4, 100);
        }
        ed->setOption (O::kLight, light);
        if (corner[0].getBrightness() > 0.3f || corner[1].getBrightness() < 0.7f) fail ("light theme");
        if (! light) ed->setOption (O::kLight, saved);
    }
    if (colour >= 0) ed->setOption (ambience::GuiOptions::kColour0 + colour, true);
    else
    {
        namespace O = ambience::GuiOptions;
        const int start = proc.getProgramIndex(), saved = proc.getShared().getColour();
        const auto& programs = proc.library()->getPrograms();
        StringArray seen, tones;
        ed->setOption (O::kColour0, true);
        for (int i = 0; i < (int) programs.size(); ++i)
        {
            const String section = programs[(size_t) i].category.retainCharacters ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
            if (seen.contains (section)) continue;
            proc.selectProgramIndex (i);
            settle (proc, block, rate);
            shot ("colour-" + section.toLowerCase());
            seen.add (section);
            tones.addIfNotAlreadyThere (String::toHexString ((int) gui.accentValue()));
            if (gui.accent() != 0 || gui.accentValue() == 0) fail ("colour of " + section + " on Auto");
        }
        std::cout << seen.size() << " sections, " << tones.size() << " colours" << std::endl;
        if (seen.size() > 2 && tones.size() < 2) fail ("one colour for every section");
        for (int c = 1; c <= ambience::AmbienceGui::kNumAccents; ++c)
        {
            ed->setOption (O::kColour0 + c, true);
            ed->tick();
            ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
            if (gui.accent() != c || ! ed->option (O::kColour0 + c) || ed->option (O::kColour0)) fail ("fixed colour " + String (c));
        }
        ed->setOption (O::kColour0 + saved, true);
        proc.selectProgramIndex (start);
    }
    settle (proc, block, rate);
    shot ("collapsed");
    gui.openSetup();
    shot ("setup");
    click (-100, 5);
    gui.openAbout();
    shot ("about");
    click (814 - gui.side() / 2.0, 364);
    if (gui.aboutShown()) fail ("close did not close the about panel");
    gui.openAbout();
    click (-100, 5);
    if (gui.aboutShown()) fail ("a click outside did not close the about panel");
    {
        namespace M = ambience::GuiMeters;
        std::cout << "meters: early " << ed->param (M::kBase + M::kEarly) << ", late " << ed->param (M::kBase + M::kLate) << std::endl;
        if (ed->param (M::kBase + M::kEarly) <= 0.0f || ed->param (M::kBase + M::kLate) <= 0.0f) fail ("early / late meters");
    }
    gui.devShow (true, 0);
    shot ("advanced");
    gui.devShow (true, 0, 3);
    setParam (proc, visor::SkyID::motionDepth, 40.0f);
    shot ("motion");
    setParam (proc, visor::SkyID::motionDepth, 0.0f);
    gui.devShow (true, 0, 1);
    setParam (proc, visor::SkyID::duckOn, 1.0f);
    setParam (proc, ParamID::duckThreshold, -36.0f);
    setParam (proc, ParamID::predelaySync, 1.0f);
    setParam (proc, ParamID::delaySync, 1.0f);
    settle (proc, block, rate);
    shot ("ducker");
    {
        namespace M = ambience::GuiMeters;
        std::cout << "meters: gain reduction " << String (30.0f * ed->param (M::kBase + M::kGr), 1) << " dB" << std::endl;
        if (ed->param (M::kBase + M::kGr) <= 0.0f) fail ("gain reduction meter");
    }
    {
        const auto file = File::createTempFile (visor::VisorProcessor::kPresetExtension);
        const auto program = proc.getPresetId();
        setParam (proc, visor::SkyID::duckTrim, 3.0f);
        const auto saved = proc.savePreset (file);
        proc.selectPresetByOffset (3);
        settle (proc, block, rate);
        const auto loaded = proc.loadPreset (file);
        settle (proc, block, rate);
        const float trim = proc.getAPVTS().getRawParameterValue (visor::SkyID::duckTrim)->load();
        std::cout << "preset file: program " << proc.getPresetId() << ", trim " << trim << " dB" << std::endl;
        if (saved.isNotEmpty() || loaded.isNotEmpty() || proc.getPresetId() != program || std::abs (trim - 3.0f) > 0.01f) fail ("preset round trip " + saved + loaded);
        file.replaceWithText ("<Other/>");
        if (proc.loadPreset (file).isEmpty() || proc.getPresetId() != program) fail ("a foreign file loaded as a preset");
        file.deleteFile();
        proc.selectPreset (program, true);
        setParam (proc, visor::SkyID::duckOn, 0.0f);
        settle (proc, block, rate);
    }
    setParam (proc, ParamID::predelaySync, 0.0f);
    setParam (proc, ParamID::delaySync, 0.0f);
    gui.devShow (true, 1);
    shot ("eq");
    gui.devShow (false, 0);
    ed->setSize (gui.designWidth(), gui.designHeight());

    for (const auto& sset : { AudioChannelSet::create7point1point4(), AudioChannelSet::create5point1() })
    {
        const String tag = sset.size() == 12 ? "" : "-51";
        visor::VisorProcessor sp;
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (sset);
        layout.inputBuses.add (AudioChannelSet::disabled());
        layout.outputBuses.add (sset);
        sp.setBusesLayout (layout);
        sp.setRateAndBufferSizeDetails (rate, block);
        sp.prepareToPlay (rate, block);
        settle (sp, block, rate);
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        settle (sp, block, rate);
        auto feed = [&] (int blocks) {
            AudioBuffer<float> b (sset.size(), block);
            MidiBuffer m;
            Random r (2);
            for (int i = 0; i < blocks; ++i)
            {
                for (int c = 0; c < sset.size(); ++c)
                    for (int s = 0; s < block; ++s) b.setSample (c, s, (c == 3 ? 0.0f : 0.3f / (1 + c)) * (r.nextFloat() * 2.0f - 1.0f));
                sp.processBlock (b, m);
            }
        };
        feed (40);
        std::unique_ptr<visor::VisorEditor> se (dynamic_cast<visor::VisorEditor*> (sp.createEditor()));
        auto& sg = se->getGui();
        se->tick();
        settle (sp, block, rate);
        feed (40);
        auto sshot = [&] (const String& name) {
            feed (4);
            se->tick();
            se->setSize (sg.designWidth(), sg.designHeight());
            auto img = se->createComponentSnapshot (se->getLocalBounds(), true, shotScale);
            auto file = outDir.getChildFile (name + ".png");
            file.deleteFile();
            FileOutputStream os (file);
            PNGImageFormat().writeImageToStream (img, os);
            std::cout << "wrote " << file.getFullPathName() << std::endl;
        };
        se->tick();
        for (int v = 0; v < 5; ++v)
        {
            sg.devMeterView (v);
            sshot ("surround-view" + String (v) + tag);
        }
        sg.devShow (true, 0, 2);
        sshot ("surround-tab" + tag);
        sg.devShow (false, 0);
        sg.devMeterView (2);
        se->tick();
        std::cout << "surround view: rows " << sp.rowMask.load() << ", channels " << sp.outputChannels.load() << std::endl;
        if (sset.size() == 12 && sp.rowMask.load() != 0b111011) fail ("7.1.4 row mask");
    }

    {
        const double x0 = 542.5 + 18, x1 = 777.75 - 18;
        click (x0 + 0.75 * (x1 - x0), 322);
        const float outDb = value (ParamID::gain);
        click (x0 + 0.75 * (x1 - x0), 322, 2);
        std::cout << "output slider at 75 %: " << outDb << " dB, double-click -> " << value (ParamID::gain) << " dB" << std::endl;
        if (std::abs (outDb - 3.0f) > 0.3f) fail ("output slider mapping");
        if (std::abs (value (ParamID::gain)) > 0.01f) fail ("output slider double-click reset");
        const double sx0 = 24 + 18, sx1 = 259.25 - 18;
        click (sx0 + 0.25 * (sx1 - sx0), 322);
        std::cout << "early/late slider at 25 %: early " << value (ParamID::early) << " dB, late " << value (ParamID::late) << " dB, text "
                  << ed->valueText (37, ed->param (37)) << std::endl;
        if (std::abs (value (ParamID::late) + 10.0f) > 0.2f || std::abs (value (ParamID::early)) > 0.01f) fail ("early/late slider mapping");
        click (sx0 + 0.5 * (sx1 - sx0), 322, 2);
        {
            const float fe = proc.factoryValue (ParamID::early), fl = proc.factoryValue (ParamID::late);
            const float wantBalance = std::isnan (fe) || std::isnan (fl) ? 0.0f : std::min (0.0f, fl) - std::min (0.0f, fe);
            const float balance = std::min (0.0f, value (ParamID::late)) - std::min (0.0f, value (ParamID::early));
            std::cout << "early/late double-click: early " << value (ParamID::early) << " dB, late " << value (ParamID::late)
                      << " dB (factory " << fe << " / " << fl << ")" << std::endl;
            if (std::abs (balance - wantBalance) > 0.2f) fail ("early/late double-click reset");
        }
        const bool kept = proc.getShared().isKept (ParamGroup::Output);
        click (704, 266);
        if (proc.getShared().isKept (ParamGroup::Output) == kept) fail ("lock did not toggle the kept Output group");
        click (704, 266);
        std::cout << "lock toggles Output group, now kept = " << (int) proc.getShared().isKept (ParamGroup::Output) << std::endl;
        const int before = proc.getProgramIndex();
        click (930, 30);
        const int after = proc.getProgramIndex();
        std::cout << "next program: " << before << " -> " << after << " (" << proc.getProgramName (after) << ")" << std::endl;
        if (after == before) fail ("next program arrow");
        settle (proc, block, rate);
        setParam (proc, ParamID::decay, 5.0f);
        const double dcx = (283.25 + 518.5) / 2;
        click (dcx, 196, 2);
        {
            const float factory = proc.factoryValue (ParamID::decay);
            const float want = std::isnan (factory) ? proc.getStatus().nativeRT : factory;
            std::cout << "decay double-click: " << value (ParamID::decay) << " s, factory " << factory << " s, native "
                      << proc.getStatus().nativeRT << " s" << std::endl;
            if (std::abs (value (ParamID::decay) - want) > 0.05f) fail ("decay double-click to the program's decay");
        }
        {
            auto wheel = [&] (double x, double y, double w) {
                ambience::GuiInput in;
                in.mouseX = (x + gui.side()) * shotScale; in.mouseY = y * shotScale; in.now = clock;
                gui.update (in);
                in.wheel = w;
                gui.update (in);
                clock += 1.0;
                ed->tick();
            };
            const double pcx = (24 + 259.25) / 2;
            click (pcx + 44, 266);
            const float note = value (ParamID::predelayNote), ms = value (ParamID::predelay);
            wheel (pcx, 196, 1.0);
            std::cout << "pre-delay metronome: sync " << value (ParamID::predelaySync) << ", wheel note " << note << " -> " << value (ParamID::predelayNote) << std::endl;
            if (value (ParamID::predelaySync) < 0.5f) fail ("pre-delay metronome");
            if (value (ParamID::predelayNote) != note + 1.0f || value (ParamID::predelay) != ms) fail ("synced pre-delay wheel");
            wheel (pcx, 196, -1.0);
            click (pcx + 44, 266);
            if (value (ParamID::predelaySync) > 0.5f) fail ("pre-delay metronome off");
            gui.devShow (true, 0);
            ed->setSize (gui.designWidth(), gui.designHeight());
            ed->tick();
            shot ("group-decay");
            const float mult = value (ParamID::lowMult), ratio = value (visor::SkyID::duckRatio);
            const double px = 806;
            wheel (777, 510, 1.0);
            click (777, 443);
            click (px, 443);
            if (value (visor::SkyID::duckOn) < 0.5f) fail ("ducker power button");
            click (px, 443);
            if (value (visor::SkyID::duckOn) > 0.5f) fail ("ducker power button off");
            shot ("group-ducker");
            wheel (741, 510, 1.0);
            std::cout << "group tabs: Low Mult " << mult << " -> " << value (ParamID::lowMult) << ", Duck Ratio " << ratio << " -> " << value (visor::SkyID::duckRatio) << std::endl;
            if (value (ParamID::lowMult) == mult) fail ("decay multiplier in the group");
            if (value (visor::SkyID::duckRatio) == ratio) fail ("ducker tab");
            setParam (proc, ParamID::lowMult, mult);
            setParam (proc, visor::SkyID::duckRatio, ratio);
        }
        setParam (proc, ParamID::decay, 2.6f);
        setParam (proc, visor::SkyID::eqOn, 1.0f);
        setParam (proc, visor::SkyID::eqLoCutOn, 1.0f);
        setParam (proc, visor::SkyID::eqLoCutFreq, 80.0f);
        setParam (proc, visor::SkyID::eqLowOn, 1.0f);
        setParam (proc, visor::SkyID::eqLowShelf, 1.0f);
        setParam (proc, visor::SkyID::eqLowGain, -3.0f);
        setParam (proc, visor::SkyID::eqHighOn, 1.0f);
        setParam (proc, visor::SkyID::eqHighShelf, 1.0f);
        setParam (proc, visor::SkyID::eqHighGain, -4.5f);
        setParam (proc, visor::SkyID::eqHighFreq, 6000.0f);
        setParam (proc, visor::SkyID::eqMidOn, 1.0f);
        setParam (proc, visor::SkyID::eqMidFreq, 2500.0f);
        setParam (proc, visor::SkyID::eqMidGain, -2.0f);
        setParam (proc, visor::SkyID::eqMidQ, 1.2f);
        setParam (proc, visor::SkyID::eqHiCutOn, 1.0f);
        setParam (proc, visor::SkyID::eqHiCutFreq, 14000.0f);
        settle (proc, block, rate);
        gui.devShow (true, 1);
        ed->setSize (gui.designWidth(), gui.designHeight());
        shot ("readme");
    }
    {
        auto on = [&] (const char* id) { return proc.getAPVTS().getRawParameterValue (id)->load() > 0.5f; };
        setParam (proc, visor::SkyID::eqOn, 0.0f);
        setParam (proc, visor::SkyID::eqMidOn, 0.0f);
        setParam (proc, visor::SkyID::eqMidGain, 3.0f);
        const bool byAutomation = on (visor::SkyID::eqOn) || on (visor::SkyID::eqMidOn);
        ed->beginEdit (57); ed->setParam (57, 0.6f); ed->endEdit (57);
        std::cout << "EQ mid gain moved: Master EQ " << (on (visor::SkyID::eqOn) ? "on" : "off") << ", mid band "
                  << (on (visor::SkyID::eqMidOn) ? "on" : "off") << std::endl;
        if (byAutomation) fail ("automation switched the Master EQ on");
        if (! on (visor::SkyID::eqOn) || ! on (visor::SkyID::eqMidOn)) fail ("moving an EQ control did not switch it on");
        setParam (proc, visor::SkyID::eqOn, 0.0f);
        setParam (proc, visor::SkyID::eqMidOn, 0.0f);
        setParam (proc, visor::SkyID::eqMidGain, 0.0f);
    }
    {
        const auto all = proc.getShared().getSets().list();
        for (int i = 0; i < (int) all.size(); ++i)
        {
            click (-120, 150 + i * 42);
            settle (proc, block, rate);
            MessageManager::getInstance()->runDispatchLoopUntil (50);
            std::cout << "set row " << i << ": " << proc.getSetId() << std::endl;
            if (proc.getSetId() != all[(size_t) i].id) fail ("set row " + String (i));
        }
        const int wide = gui.designWidth();
        click (-18, 100);
        if (! gui.isFolded() || gui.designWidth() >= wide) fail ("folding the set list");
        ed->setSize (gui.designWidth(), gui.designHeight());
        shot ("folded");
        click (-14, 100);
        if (gui.isFolded() || gui.designWidth() != wide) fail ("unfolding the set list");
    }
    std::cout << (failures == 0 ? "gui checks passed" : "gui checks FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
}

int cmdSurround (double rate, int block)
{
    MessageManager::getInstance();
    int failures = 0;
    auto fail = [&] (const String& m) { ++failures; std::cout << "FAIL " << m << std::endl; };
    using Set = AudioChannelSet;

    {
        visor::VisorProcessor proc;
        proc.setPlayConfigDetails (2, 2, rate, block);
        proc.prepareToPlay (rate, block);
        settle (proc, block, rate);
        auto ir = proc.getCurrentIR();
        auto d = concert7::decorrelateIR (*ir, 0x5eed0000LL + 7919LL);
        double worstLevel = 0, worstCorr = 0;
        for (int c = 0; c < 4; ++c)
        {
            const auto& a = ir->ch[(size_t) c];
            const auto& b = d->ch[(size_t) c];
            double ea = 0, eb = 0, ab = 0;
            for (size_t i = 0; i < a.size(); ++i) { ea += (double) a[i] * a[i]; eb += (double) b[i] * b[i]; ab += (double) a[i] * b[i]; }
            worstLevel = std::max (worstLevel, std::abs (10.0 * std::log10 (eb / ea)));
            worstCorr = std::max (worstCorr, std::abs (ab / std::sqrt (ea * eb)));
            const size_t split = (size_t) (ir->splitSeconds * ir->sampleRate);
            std::vector<float> va (a.begin(), a.end()), vb (b.begin(), b.end());
            if (c == 0)
                std::cout << "decorrelated path 0: early " << String (energyDb (vb, 0, split) - energyDb (va, 0, split), 2) << " dB, late "
                          << String (energyDb (vb, split, vb.size()) - energyDb (va, split, va.size()), 2) << " dB vs original" << std::endl;
        }
        std::cout << "decorrelated response: level within " << String (worstLevel, 2) << " dB, correlation with original at most "
                  << String (worstCorr, 3) << std::endl;
        if (worstLevel > 1.0) fail ("decorrelated level");
        if (worstCorr > 0.1) fail ("decorrelated correlation");
    }

    for (const auto& named : { Set::quadraphonic(), Set::create7point1(), Set::create5point1point4(), Set::create7point1point4(),
                               Set::create7point1point6(), Set::create9point1point6() })
    {
        Set plain;
        for (int c = 0; c < named.size(); ++c) plain.addChannel ((Set::ChannelType) ((int) Set::left + c));
        const auto a = visor::makeSurroundLayout (Set::stereo(), named), b = visor::makeSurroundLayout (plain, plain);
        auto rowsA = a.outRow, rowsB = b.outRow;
        std::sort (rowsA.begin(), rowsA.end());
        std::sort (rowsB.begin(), rowsB.end());
        bool same = visor::channelCountOnly (plain) && ! visor::channelCountOnly (named) && a.planes.size() == b.planes.size()
                    && a.lfeOut == b.lfeOut && a.centreOut == b.centreOut && rowsA == rowsB;
        for (int c = 0; c < b.numOut; ++c) same = same && b.dryFrom[(size_t) c] == c;
        std::cout << named.size() << " plain channels as " << named.getDescription() << (same ? " ok" : " WRONG") << std::endl;
        if (! same) fail ("plain channel count layout");
    }
    struct Case { const char* name; Set in, out; };
    const std::vector<Case> cases { { "stereo -> 5.1", Set::stereo(), Set::create5point1() },
                                    { "5.1 -> 5.1", Set::create5point1(), Set::create5point1() },
                                    { "mono -> 5.1", Set::mono(), Set::create5point1() },
                                    { "7.1.4 -> 7.1.4", Set::create7point1point4(), Set::create7point1point4() } };
    for (const auto& cs : cases)
    {
        visor::VisorProcessor proc;
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (cs.in);
        layout.inputBuses.add (Set::disabled());
        layout.outputBuses.add (cs.out);
        if (! proc.setBusesLayout (layout)) { fail (String (cs.name) + " layout refused"); continue; }
        const int nIn = cs.in.size(), nOut = cs.out.size();
        proc.setRateAndBufferSizeDetails (rate, block);
        std::cout << cs.name << ": bus " << proc.getBus (true, 0)->getCurrentLayout().getDescription() << " -> "
                  << proc.getBus (false, 0)->getCurrentLayout().getDescription() << std::endl;
        proc.prepareToPlay (rate, block);
        std::cout << "  planes " << proc.numPlanes() << std::endl;
        settle (proc, block, rate);
        setParam (proc, ParamID::mix, 100.0f);
        settle (proc, block, rate);
        const int lfe = cs.out.getChannelIndexForType (Set::ChannelType::LFE);
        auto render = [&] (int inCh, double seconds) {
            const int total = (int) (seconds * rate) / block * block;
            std::vector<std::vector<float>> out ((size_t) nOut, std::vector<float> ((size_t) total));
            AudioBuffer<float> buf (std::max (nIn, nOut), block);
            MidiBuffer midi;
            for (int pos = 0; pos < total; pos += block)
            {
                buf.clear();
                if (pos == 0 && inCh >= 0) buf.setSample (inCh, 0, 1.0f);
                proc.processBlock (buf, midi);
                for (int c = 0; c < nOut; ++c)
                    std::copy (buf.getReadPointer (c), buf.getReadPointer (c) + block, out[(size_t) c].begin() + pos);
            }
            return out;
        };
        const int src = 0;
        auto out = render (src, 3.0);
        String levels;
        double eFront = 0;
        for (int c = 0; c < nOut; ++c)
        {
            const double e = energyDb (out[(size_t) c], 0, out[(size_t) c].size());
            if (c == src) eFront = e;
            levels << Set::getAbbreviatedChannelTypeName (cs.out.getTypeOfChannel (c)) << " " << String (e, 1) << "  ";
            if (c != lfe && e < -60.0) fail (String (cs.name) + " channel " + String (c) + " silent");
            if (c == lfe && e > -200.0) fail (String (cs.name) + " LFE got reverb");
        }
        std::cout << cs.name << ", impulse into ch 0 (mode Full): " << levels << std::endl;
        double worst = 0;
        String worstPair;
        std::vector<double> sum (out[0].size(), 0.0);
        double powerSum = 0;
        for (int a = 0; a < nOut; ++a)
        {
            if (a == lfe) continue;
            for (size_t i = 0; i < sum.size(); ++i) sum[i] += out[(size_t) a][i];
            for (size_t i = 0; i < sum.size(); ++i) powerSum += (double) out[(size_t) a][i] * out[(size_t) a][i];
            for (int b = a + 1; b < nOut; ++b)
            {
                if (b == lfe) continue;
                double ea = 0, eb = 0, ab = 0;
                const size_t from = (size_t) (0.1 * rate);
                for (size_t i = from; i < out[0].size(); ++i)
                {
                    ea += (double) out[(size_t) a][i] * out[(size_t) a][i];
                    eb += (double) out[(size_t) b][i] * out[(size_t) b][i];
                    ab += (double) out[(size_t) a][i] * out[(size_t) b][i];
                }
                const double r = std::abs (ab / std::sqrt (std::max (1e-30, ea * eb)));
                if (r > worst) { worst = r; worstPair = String (a) + "/" + String (b); }
            }
        }
        double sumE = 0;
        for (double v : sum) sumE += v * v;
        const double fold = 10.0 * std::log10 (sumE / powerSum);
        std::cout << "  tail correlation between channels at most " << String (worst, 3) << " (" << worstPair << "), fold-down to mono "
                  << String (fold, 2) << " dB vs power sum" << std::endl;
        if (worst > 0.35) fail (String (cs.name) + " channels correlated");
        if (std::abs (fold) > 2.0) fail (String (cs.name) + " fold-down gain");

        setParam (proc, visor::SurID::mode, (float) visor::kSurPlanes);
        settle (proc, block, rate);
        quiet (proc, block, rate);
        out = render (src, 2.0);
        String planesLevels;
        int leaked = 0;
        for (int c = 0; c < nOut; ++c)
        {
            const double e = energyDb (out[(size_t) c], 0, out[(size_t) c].size());
            planesLevels << String (e, 0) << " ";
            const int partner = cs.out.getChannelIndexForType (Set::ChannelType::right);
            if (c != src && c != partner && e > -120.0) ++leaked;
        }
        std::cout << "  mode Planes: " << planesLevels << "(" << leaked << " channels outside the front pair)" << std::endl;
        if (leaked > 0 && cs.in.size() > 1) fail (String (cs.name) + " Planes mode leaked");
        setParam (proc, visor::SurID::mode, 0.0f);

        if (lfe >= 0 && cs.in.getChannelIndexForType (Set::ChannelType::LFE) >= 0)
        {
            const int lfeIn = cs.in.getChannelIndexForType (Set::ChannelType::LFE);
            proc.prepareToPlay (rate, block);
            settle (proc, block, rate);
            out = render (lfeIn, 0.5);
            double other = -400;
            for (int c = 0; c < nOut; ++c)
                if (c != lfe) other = std::max (other, energyDb (out[(size_t) c], 0, out[(size_t) c].size()));
            std::cout << "  LFE impulse: LFE out " << String (out[(size_t) lfe][0], 4) << ", loudest other channel " << String (other, 1) << " dB" << std::endl;
            if (std::abs (out[(size_t) lfe][0] - 1.0f) > 1e-6f || other > -200.0) fail (String (cs.name) + " LFE not passed through");
        }

        {
            AudioBuffer<float> buf (std::max (nIn, nOut), block);
            MidiBuffer midi;
            Random rng (5);
            const int blocks = (int) (10.0 * rate) / block;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b)
            {
                for (int c = 0; c < nIn; ++c)
                    for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.1f * (rng.nextFloat() - 0.5f));
                for (int c = nIn; c < buf.getNumChannels(); ++c) buf.clear (c, 0, block);
                proc.processBlock (buf, midi);
            }
            std::cout << "  CPU " << String (100.0 * seconds (t0) / 10.0, 2) << " % of real time on the audio thread, "
                      << proc.numPlanes() << " planes" << std::endl;
        }
    }
    std::cout << (failures == 0 ? "surround checks passed" : String (failures) + " failures") << std::endl;
    return failures == 0 ? 0 : 1;
}

int cmdSurAll (double rate, int block, bool quick)
{
    MessageManager::getInstance();
    int failures = 0;
    auto fail = [&] (const String& m) { ++failures; std::cout << "FAIL " << m << std::endl; };
    using Set = AudioChannelSet;
    auto make = [&] (std::unique_ptr<visor::VisorProcessor>& proc, const Set& in, const Set& out, double sr) {
        proc = std::make_unique<visor::VisorProcessor>();
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (in);
        layout.inputBuses.add (Set::disabled());
        layout.outputBuses.add (out);
        if (! proc->setBusesLayout (layout)) return false;
        proc->setRateAndBufferSizeDetails (sr, block);
        proc->prepareToPlay (sr, block);
        settle (*proc, block, sr);
        return true;
    };
    auto render = [&] (visor::VisorProcessor& proc, int nCh, double sr, double seconds, int inCh) {
        const int total = (int) (seconds * sr) / block * block;
        std::vector<std::vector<float>> out ((size_t) nCh, std::vector<float> ((size_t) total));
        AudioBuffer<float> buf (nCh, block);
        MidiBuffer midi;
        for (int pos = 0; pos < total; pos += block)
        {
            buf.clear();
            if (pos == 0) buf.setSample (inCh, 0, 1.0f);
            proc.processBlock (buf, midi);
            for (int c = 0; c < nCh; ++c)
                std::copy (buf.getReadPointer (c), buf.getReadPointer (c) + block, out[(size_t) c].begin() + pos);
        }
        return out;
    };
    struct Stat { double minDb = 1e9, spread = 0; String minName, spreadName; int bad = 0; };
    auto judge = [&] (const std::vector<std::vector<float>>& out, int lfe, const String& name, Stat& st) {
        double lo = 1e9, hi = -1e9;
        for (int c = 0; c < (int) out.size(); ++c)
        {
            bool finite = true;
            for (float v : out[(size_t) c]) finite = finite && std::isfinite (v);
            if (! finite) { ++st.bad; fail (name + " channel " + String (c) + " not finite"); continue; }
            if (c == lfe) continue;
            const double e = energyDb (out[(size_t) c], 0, out[(size_t) c].size());
            lo = std::min (lo, e);
            hi = std::max (hi, e);
        }
        if (lo < -60.0) { ++st.bad; fail (name + " a speaker is silent (" + String (lo, 1) + " dB)"); }
        if (lo < st.minDb) { st.minDb = lo; st.minName = name; }
        if (hi - lo > st.spread) { st.spread = hi - lo; st.spreadName = name; }
    };

    {
        std::unique_ptr<visor::VisorProcessor> proc;
        const auto set = Set::create5point1();
        if (! make (proc, set, set, rate)) { fail ("5.1 refused"); return 1; }
        setParam (*proc, ParamID::mix, 100.0f);
        const int lfe = set.getChannelIndexForType (Set::ChannelType::LFE);
        const auto& programs = proc->library()->getPrograms();
        Stat st;
        double worstBuild = 0, sumBuild = 0;
        String slowName;
        int n = 0;
        for (int i = 0; i < (int) programs.size(); i += quick ? 9 : 1)
        {
            const auto t0 = std::chrono::steady_clock::now();
            proc->setCurrentProgram (i);
            proc->waitUntilIdle (60000);
            const double bt = seconds (t0);
            settle (*proc, block, rate);
            setParam (*proc, ParamID::mix, 100.0f);
            settle (*proc, block, rate);
            const String name = programs[(size_t) i].id;
            if (bt > worstBuild) { worstBuild = bt; slowName = name; }
            sumBuild += bt;
            ++n;
            judge (render (*proc, set.size(), rate, 1.0, 0), lfe, name, st);
        }
        std::cout << "5.1, " << n << " programs, impulse into L: quietest speaker " << String (st.minDb, 1) << " dB (" << st.minName
                  << "), widest speaker spread " << String (st.spread, 1) << " dB (" << st.spreadName << "), " << st.bad << " bad" << std::endl;
        std::cout << "  program change incl. 2 decorrelated responses: mean " << String (sumBuild / std::max (1, n), 2) << " s, slowest "
                  << String (worstBuild, 2) << " s (" << slowName << ")" << std::endl;
        if (worstBuild > 10.0) fail ("5.1 program change too slow");

        proc->selectPreset (kLargeHall, true);
        settle (*proc, block, rate);
        setParam (*proc, ParamID::mix, 100.0f);
        const auto names = visor::surroundModeNames();
        for (int m = 0; m < visor::kNumSurroundModes; ++m)
        {
            setParam (*proc, visor::SurID::mode, (float) m);
            settle (*proc, block, rate);
            auto out = render (*proc, set.size(), rate, 1.5, 0);
            String levels;
            bool finite = true;
            for (int c = 0; c < set.size(); ++c)
            {
                for (float v : out[(size_t) c]) finite = finite && std::isfinite (v);
                levels << String (energyDb (out[(size_t) c], 0, out[(size_t) c].size()), 0) << " ";
            }
            std::cout << "  " << names[m].paddedRight (' ', 26) << levels << std::endl;
            if (! finite) fail (names[m] + " not finite");
        }
        setParam (*proc, visor::SurID::mode, 0.0f);
        for (bool flip : { false, true })
            for (bool toCentre : { false, true })
            {
                setParam (*proc, visor::SurID::flip, flip ? 1.0f : 0.0f);
                setParam (*proc, visor::SurID::toCentre, toCentre ? 1.0f : 0.0f);
                settle (*proc, block, rate);
                auto out = render (*proc, set.size(), rate, 1.5, set.getChannelIndexForType (Set::ChannelType::leftSurround));
                const int c = set.getChannelIndexForType (Set::ChannelType::centre);
                std::cout << "  impulse into Ls, flip " << (int) flip << ", feed centre " << (int) toCentre << ": L "
                          << String (energyDb (out[0], 0, out[0].size()), 1) << ", C " << String (energyDb (out[(size_t) c], 0, out[(size_t) c].size()), 1)
                          << ", Ls " << String (energyDb (out[4], 0, out[4].size()), 1) << " dB" << std::endl;
            }
        setParam (*proc, visor::SurID::flip, 0.0f);
        setParam (*proc, visor::SurID::toCentre, 1.0f);

        const auto sl = visor::makeSurroundLayout (set, set);
        for (int ch : { 0, 4 })
        {
            const int r = visor::outputRow (sl, ch, false);
            setParam (*proc, visor::SurID::trim[r], -24.0f);
            settle (*proc, block, rate);
            auto out = render (*proc, set.size(), rate, 1.0, 0);
            const double e = energyDb (out[(size_t) ch], 0, out[(size_t) ch].size());
            std::cout << "  trim " << visor::surroundRowName (r) << " Off: that speaker " << String (e, 1) << " dB" << std::endl;
            if (e > -30.0) fail ("trim Off leaves reverb");
            setParam (*proc, visor::SurID::trim[r], 0.0f);
        }
    }

    struct Mode { const char* name; double sr; bool lowCpu, half; Set set; int large = 0; };
    const std::vector<Mode> modes { { "5.1 44.1 k", 44100, false, false, Set::create5point1() },
                                    { "5.1 96 k", 96000, false, false, Set::create5point1() },
                                    { "5.1 96 k half rate", 96000, false, true, Set::create5point1() },
                                    { "5.1 low cpu", rate, true, false, Set::create5point1() },
                                    { "5.1 large blocks", rate, false, false, Set::create5point1(), visor::VisorProcessor::kLargeBlock },
                                    { "5.1 96 k half large", 96000, false, true, Set::create5point1(), visor::VisorProcessor::kLargeBlock },
                                    { "7.1.4 low cpu", rate, true, false, Set::create7point1point4() },
                                    { "7.1.4 96 k half rate", 96000, false, true, Set::create7point1point4() },
                                    { "quad", rate, false, false, Set::quadraphonic() },
                                    { "LCR", rate, false, false, Set::createLCR() },
                                    { "9.1.6", rate, false, false, Set::create9point1point6() } };
    for (const auto& md : modes)
    {
        std::unique_ptr<visor::VisorProcessor> proc;
        if (! make (proc, Set::stereo(), md.set, md.sr)) { fail (String (md.name) + " refused"); continue; }
        proc->setLowCpu (md.lowCpu);
        proc->setLargeBlock (md.large);
        proc->setUnderSampling (md.half);
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        proc->prepareToPlay (md.sr, block);
        settle (*proc, block, md.sr);
        setParam (*proc, ParamID::mix, 100.0f);
        settle (*proc, block, md.sr);
        Stat st;
        const int lfe = md.set.getChannelIndexForType (Set::ChannelType::LFE);
        judge (render (*proc, md.set.size(), md.sr, 1.5, 0), lfe, md.name, st);
        AudioBuffer<float> buf (md.set.size(), block);
        MidiBuffer midi;
        Random rng (3);
        const int blocks = (int) (10.0 * md.sr) / block;
        const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < blocks; ++b)
        {
            buf.clear();
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.1f * (rng.nextFloat() - 0.5f));
            proc->processBlock (buf, midi);
        }
        std::cout << String (md.name).paddedRight (' ', 22) << proc->numPlanes() << " planes, quietest speaker " << String (st.minDb, 1)
                  << " dB, spread " << String (st.spread, 1) << " dB, latency " << proc->getLatencySamples() << ", CPU "
                  << String (100.0 * seconds (t0) / 10.0, 2) << " %" << std::endl;
    }
    std::cout << (failures == 0 ? "surround sweep passed" : String (failures) + " failures") << std::endl;
    return failures == 0 ? 0 : 1;
}

namespace weavecheck
{
using visor::WeaveConvolver;

std::vector<double> fftConvolve (const std::vector<float>& a, const std::vector<float>& b)
{
    size_t n = 1;
    while (n < a.size() + b.size()) n <<= 1;
    audiofft::AudioFFT fft;
    fft.init (n);
    const size_t bins = audiofft::AudioFFT::ComplexSize (n);
    std::vector<float> x (n, 0.0f), y (n, 0.0f), ar (bins), ai (bins), br (bins), bi (bins);
    std::copy (a.begin(), a.end(), x.begin());
    std::copy (b.begin(), b.end(), y.begin());
    fft.fft (x.data(), ar.data(), ai.data());
    fft.fft (y.data(), br.data(), bi.data());
    for (size_t i = 0; i < bins; ++i)
    {
        const float r = ar[i] * br[i] - ai[i] * bi[i], m = ar[i] * bi[i] + ai[i] * br[i];
        ar[i] = r; ai[i] = m;
    }
    fft.ifft (x.data(), ar.data(), ai.data());
    return std::vector<double> (x.begin(), x.begin() + (long) (a.size() + b.size() - 1));
}

double residualDb (const std::vector<float>& outL, const std::vector<float>& outR, const std::vector<double>& refL,
                   const std::vector<double>& refR, size_t len)
{
    double e = 0.0, s = 0.0;
    for (size_t i = 0; i < len; ++i)
    {
        const double a = i < refL.size() ? refL[i] : 0.0, b = i < refR.size() ? refR[i] : 0.0;
        e += (outL[i] - a) * (outL[i] - a) + (outR[i] - b) * (outR[i] - b);
        s += a * a + b * b;
    }
    return 10.0 * std::log10 (std::max (e, 1e-300) / s);
}

int convolverExactness()
{
    const double sr = 48000.0;
    const int K = WeaveClock::kTails, L = (int) (1.5 * sr), N = (int) (3.0 * sr);
    std::mt19937 rng (7);
    std::normal_distribution<float> gauss;
    std::vector<WeaveConvolver::Response> tails ((size_t) K);
    for (auto& t : tails)
        for (auto& c : t)
        {
            c.resize ((size_t) L);
            for (int i = 0; i < L; ++i) c[(size_t) i] = 0.1f * gauss (rng) * std::exp (-3.0f * (float) i / (float) L);
        }
    std::vector<float> x[2];
    for (auto& v : x)
    {
        v.resize ((size_t) N);
        for (int i = 0; i < N; ++i) v[(size_t) i] = (i > N / 3 && i < N / 2) ? 0.0f : gauss (rng);
    }
    std::vector<std::vector<float>> g ((size_t) K, std::vector<float> ((size_t) N, 0.0f));
    WeaveClock clock;
    const double inc = 3.0 / sr;
    for (int i = 0; i < N; ++i)
    {
        const float d = std::min (1.0f, (float) i / (float) (N / 4));
        const float angle = MathConstants<float>::halfPi * (float) clock.phase;
        g[0][(size_t) i] += 1.0f - d;
        g[(size_t) clock.current][(size_t) i] += d * std::cos (angle);
        g[(size_t) clock.next][(size_t) i] += d * std::sin (angle);
        clock.advance (inc);
    }

    int failures = 0;
    for (bool crossfeed : { true, false })
    {
        std::vector<double> refL ((size_t) (N + L), 0.0), refR ((size_t) (N + L), 0.0);
        for (int k = 0; k < K; ++k)
        {
            std::vector<float> gl ((size_t) N), gr ((size_t) N);
            for (int i = 0; i < N; ++i)
            {
                gl[(size_t) i] = x[0][(size_t) i] * g[(size_t) k][(size_t) i];
                gr[(size_t) i] = x[1][(size_t) i] * g[(size_t) k][(size_t) i];
            }
            const auto& t = tails[(size_t) k];
            auto add = [] (std::vector<double>& dst, const std::vector<double>& v) {
                for (size_t i = 0; i < std::min (dst.size(), v.size()); ++i) dst[i] += v[i];
            };
            add (refL, fftConvolve (gl, t[0]));
            add (refR, fftConvolve (gr, t[3]));
            if (crossfeed)
            {
                add (refR, fftConvolve (gl, t[1]));
                add (refL, fftConvolve (gr, t[2]));
            }
        }
        for (size_t headBlock : { (size_t) 64, (size_t) 256, (size_t) 1024 })
        {
            WeaveConvolver wc;
            std::vector<const WeaveConvolver::Response*> list;
            for (auto& t : tails) list.push_back (&t);
            wc.init (headBlock, std::max<size_t> (8192, 4 * headBlock), list, true);
            std::vector<float> outL ((size_t) (N + L), 0.0f), outR ((size_t) (N + L), 0.0f);
            std::uniform_int_distribution<int> blockLen (1, 700);
            const std::vector<float> zero ((size_t) (N + L), 0.0f);
            for (int pos = 0; pos < N + L;)
            {
                const int n = std::min (blockLen (rng), N + L - pos);
                std::array<const float*, WeaveClock::kTails> gp {};
                for (int k = 0; k < K; ++k)
                {
                    bool any = false;
                    for (int i = pos; i < std::min (N, pos + n) && ! any; ++i) any = g[(size_t) k][(size_t) i] != 0.0f;
                    gp[(size_t) k] = any ? g[(size_t) k].data() + pos : nullptr;
                }
                const float* l = pos < N ? x[0].data() + pos : zero.data();
                const float* r = pos < N ? x[1].data() + pos : zero.data();
                if (pos < N && pos + n > N)
                {
                    const int head = N - pos;
                    wc.process (l, r, gp.data(), outL.data() + pos, outR.data() + pos, (size_t) head, crossfeed);
                    for (auto& p : gp) p = nullptr;
                    wc.process (zero.data(), zero.data(), gp.data(), outL.data() + pos + head, outR.data() + pos + head,
                                (size_t) (n - head), crossfeed);
                }
                else
                {
                    if (pos >= N) for (auto& p : gp) p = nullptr;
                    wc.process (l, r, gp.data(), outL.data() + pos, outR.data() + pos, (size_t) n, crossfeed);
                }
                pos += n;
            }
            const double res = residualDb (outL, outR, refL, refR, (size_t) (N + L));
            const bool ok = res < -100.0;
            failures += ok ? 0 : 1;
            std::cout << "convolver vs direct, crossfeed " << (crossfeed ? "on " : "off") << ", head block " << headBlock
                      << ": " << String (res, 1) << " dB " << (ok ? "ok" : "FAIL") << std::endl;
        }
    }
    return failures;
}

struct Run
{
    std::vector<float> l, r;
    double seconds = 0.0;
};

Run runEngine (std::shared_ptr<const BuiltIR> ir, double sr, int block, const std::vector<float>& inL,
               const std::vector<float>& inR)
{
    ConvolutionEngine eng;
    eng.prepare (sr, block);
    eng.loadIR (ir, {});
    const int total = (int) inL.size() / block * block;
    std::vector<float> out ((size_t) block * 2 * WetStreams::kNumStreams);
    WetStreams ws;
    for (size_t i = 0; i < ws.ch.size(); ++i) ws.ch[i] = out.data() + i * (size_t) block;
    Run r;
    r.l.assign ((size_t) total, 0.0f);
    r.r.assign ((size_t) total, 0.0f);
    const auto t0 = std::chrono::steady_clock::now();
    for (int pos = 0; pos < total; pos += block)
    {
        eng.process (inL.data() + pos, inR.data() + pos, ws, block, true);
        for (int s = 0; s < WetStreams::kNumStreams; ++s)
            for (int i = 0; i < block; ++i)
            {
                r.l[(size_t) (pos + i)] += ws.l (s)[i];
                r.r[(size_t) (pos + i)] += ws.r (s)[i];
            }
    }
    r.seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    return r;
}

int onsetOf (const BuiltIR& ir)
{
    std::vector<double> power ((size_t) ir.length(), 0.0);
    for (const auto* part : { &ir.ch, &ir.late })
        for (const auto& x : *part)
            for (size_t n = 0; n < x.size(); ++n) power[n] += (double) x[n] * x[n];
    const double peak = *std::max_element (power.begin(), power.end());
    for (size_t n = 0; n < power.size(); ++n)
        if (power[n] > 0.01 * peak) return (int) n;
    return 0;
}

double residentMb()
{
   #if defined (__GLIBC__)
    const auto m = mallinfo2();
    return (double) (m.uordblks + m.hblkhd) / 1048576.0;
   #else
    return 0.0;
   #endif
}

int processorLoad()
{
    using Set = AudioChannelSet;
    const double rate = 48000.0;
    const int block = 512;
    int failures = 0;
    for (auto [name, set] : { std::pair<const char*, Set> { "stereo", Set::stereo() }, { "7.1.4", Set::create7point1point4() } })
    {
        const double base = residentMb();
        visor::VisorProcessor proc;
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (set);
        layout.inputBuses.add (Set::disabled());
        layout.outputBuses.add (set);
        proc.setBusesLayout (layout);
        proc.setRateAndBufferSizeDetails (rate, block);
        proc.prepareToPlay (rate, block);
        proc.setWeaveForChecks (false);
        settle (proc, block, rate);
        const int nCh = set.size();
        auto run = [&] (double seconds) {
            AudioBuffer<float> buf (nCh, block);
            MidiBuffer midi;
            Random rng (5);
            const int blocks = (int) (seconds * rate) / block;
            double busy = 0.0, peak = 0.0;
            bool finite = true;
            for (int b = 0; b < blocks; ++b)
            {
                for (int c = 0; c < nCh; ++c)
                    for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.05f * (rng.nextFloat() - 0.5f));
                const auto t0 = std::chrono::steady_clock::now();
                proc.processBlock (buf, midi);
                busy += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
                for (int c = 0; c < nCh; ++c)
                    for (int i = 0; i < block; ++i)
                    {
                        const float v = buf.getSample (c, i);
                        finite = finite && std::isfinite (v);
                        peak = std::max (peak, (double) std::abs (v));
                    }
            }
            return std::make_tuple (100.0 * busy / seconds, peak, finite);
        };
        auto [cpuOff, peakOff, okOff] = run (6.0);
        const double memOff = residentMb() - base;
        proc.setWeaveForChecks (true);
        settle (proc, block, rate);
        auto [cpuOn, peakOn, okOn] = run (6.0);
        const double memOn = residentMb() - base;
        setParam (proc, ParamID::early, -1.0f);
        settle (proc, block, rate);
        auto [cpu2, peak2, ok2] = run (6.0);
        Thread::sleep (300);
        const double memAfter = residentMb() - base;
        std::cout << name << " (" << proc.numPlanes() << " planes): Weave off " << String (cpuOff, 2) << " % CPU, "
                  << String (memOff, 0) << " MB; on " << String (cpuOn, 2) << " % CPU, " << String (memOn, 0)
                  << " MB; after a rebuild " << String (cpu2, 2) << " % CPU, " << String (memAfter, 0) << " MB" << std::endl;
        if (! (okOff && okOn && ok2) || peakOn > 4.0 * std::max (peakOff, 1e-6)) { ++failures; std::cout << "FAIL output" << std::endl; }
    }
    return failures;
}

int processorTones()
{
    const double rate = 48000.0;
    const int block = 512;
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, rate, block);
    proc.prepareToPlay (rate, block);
    settle (proc, block, rate);
    setParam (proc, ParamID::mix, 100.0f);
    std::cout << "plugin output, mix 100 %, held tones (16 from 200 Hz to 5 kHz), level at the tone in 50 ms windows, " << proc.getStatus().presetName << ":" << std::endl;
    for (bool on : { false, true })
    {
        proc.setWeaveForChecks (on);
        settle (proc, block, rate);
        double sumSd = 0.0, sumRange = 0.0;
        for (int t = 0; t < 16; ++t)
        {
            const double f = 200.0 * std::pow (25.0, t / 15.0);
            const int total = (int) (12 * rate) / block, from = (int) (6 * rate), win = (int) (0.05 * rate);
            std::vector<float> out ((size_t) (total * block));
            AudioBuffer<float> buf (2, block);
            MidiBuffer midi;
            for (int b = 0; b < total; ++b)
            {
                for (int i = 0; i < block; ++i)
                {
                    const float v = 0.1f * (float) std::sin (2.0 * MathConstants<double>::pi * f * (double) (b * block + i) / rate);
                    buf.setSample (0, i, v);
                    buf.setSample (1, i, v);
                }
                proc.processBlock (buf, midi);
                std::copy (buf.getReadPointer (0), buf.getReadPointer (0) + block, out.begin() + b * block);
            }
            std::vector<double> db;
            for (int a0 = from; a0 + win <= (int) out.size(); a0 += win)
            {
                double re = 0.0, im = 0.0;
                for (int i = a0; i < a0 + win; ++i)
                {
                    const double ph = 2.0 * MathConstants<double>::pi * f * (double) i / rate;
                    re += out[(size_t) i] * std::cos (ph);
                    im += out[(size_t) i] * std::sin (ph);
                }
                db.push_back (10.0 * std::log10 (re * re + im * im + 1e-30));
            }
            double m = 0.0, q = 0.0, lo = 1e9, hi = -1e9;
            for (double v : db) { m += v; lo = std::min (lo, v); hi = std::max (hi, v); }
            m /= (double) db.size();
            for (double v : db) q += (v - m) * (v - m);
            sumSd += std::sqrt (q / (double) db.size());
            sumRange += hi - lo;
        }
        std::cout << "  Weave " << (on ? "on " : "off") << ": spread " << String (sumSd / 16, 2) << " dB, range " << String (sumRange / 16, 1) << " dB" << std::endl;
    }
    return 0;
}
}

int cmdCursor (const String& hostWindow)
{
    MessageManager::getInstance();
    visor::VisorProcessor proc;
    std::unique_ptr<AudioProcessorEditor> ed (proc.createEditor());
    ed->setTopLeftPosition (50, 100);
    ed->addToDesktop (0, reinterpret_cast<void*> ((pointer_sized_int) hostWindow.getLargeIntValue()));
    ed->setVisible (true);
    MessageManager::getInstance()->runDispatchLoopUntil (30000);
    return 0;
}

int cmdWeave()
{
    MessageManager::getInstance();
    int failures = weavecheck::convolverExactness();
    failures += weavecheck::processorLoad();
    failures += weavecheck::processorTones();
    std::cout << (failures == 0 ? "weave: all ok" : "weave: FAILURES " + String (failures)) << std::endl;
    return failures == 0 ? 0 : 1;
}

int cmdLive (double rate, int block)
{
    MessageManager::getInstance();
    auto start = std::chrono::steady_clock::now();
    auto now = [&] { return std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count(); };
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, rate, block);
    proc.prepareToPlay (rate, block);
    AudioBuffer<float> buf (2, block);
    MidiBuffer midi;
    std::mt19937 rng (5);
    std::normal_distribution<float> g;
    const double blockSec = block / rate;
    int64 blocks = 0, late = 0;
    double busy = 0.0, worstBlock = 0.0, clockStart = now();
    auto tick = [&] {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.05f * g (rng));
        const auto p0 = std::chrono::steady_clock::now();
        proc.processBlock (buf, midi);
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - p0).count();
        busy += took;
        worstBlock = std::max (worstBlock, took);
        if (took > blockSec) ++late;
        ++blocks;
        std::this_thread::sleep_until (start + std::chrono::duration<double> (clockStart + blocks * blockSec));
    };
    auto waitFor = [&] (std::function<bool (const BuiltIR&)> ok, double from) {
        while (now() - from < 30.0)
        {
            tick();
            if (auto ir = proc.getCurrentIR(); ir != nullptr && ok (*ir)) return now() - from;
        }
        return -1.0;
    };
    auto woven = [] (const BuiltIR& ir) { return ! ir.chStrands.empty(); };
    const double tFirst = waitFor ([] (const BuiltIR&) { return true; }, 0.0);
    const double tWoven = waitFor (woven, 0.0);
    std::cout << proc.getStatus().category << " " << proc.getStatus().presetName << ": open to first sound " << String (tFirst, 3)
              << " s, to Weave " << String (tWoven, 3) << " s" << std::endl;
    for (int i = 0; i < (int) (2.0 / blockSec); ++i) tick();
    for (float target : { 4.0f, 6.0f, 3.0f })
    {
        const double t0 = now();
        setParam (proc, ParamID::decay, target);
        auto at = [target] (const BuiltIR& ir) { return std::abs (ir.targetRT - target) < 0.01f; };
        const double a = waitFor (at, t0);
        const double b = waitFor ([&] (const BuiltIR& ir) { return at (ir) && woven (ir); }, t0);
        std::cout << "decay -> " << target << " s: heard after " << String (a, 3) << " s, with Weave after " << String (b, 3) << " s" << std::endl;
        for (int i = 0; i < (int) (2.0 / blockSec); ++i) tick();
    }
    {
        float v = 2.0f;
        double worstLag = 0.0;
        for (int k = 0; k < 30; ++k)
        {
            v += 0.1f;
            setParam (proc, ParamID::decay, v);
            const double t0 = now();
            for (int i = 0; i < (int) (0.033 / blockSec) + 1; ++i) tick();
            ignoreUnused (t0);
        }
        const double dragEnd = now();
        auto at = [v] (const BuiltIR& ir) { return std::abs (ir.targetRT - v) < 0.01f; };
        const double a = waitFor (at, dragEnd);
        const double b = waitFor ([&] (const BuiltIR& ir) { return at (ir) && woven (ir); }, dragEnd);
        ignoreUnused (worstLag);
        std::cout << "1 s drag to " << v << " s: final value heard " << String (a, 3) << " s after the drag ended, with Weave "
                  << String (b, 3) << " s" << std::endl;
    }
    std::cout << "audio thread: " << String (100.0 * busy / (blocks * blockSec), 1) << " % of real time on average, worst block "
              << String (1000.0 * worstBlock, 2) << " ms (budget " << String (1000.0 * blockSec, 2) << " ms), " << late << " of "
              << blocks << " blocks over budget" << std::endl;
    return 0;
}

int cmdBlocks (double rate, int block, double seconds)
{
    MessageManager::getInstance();
    struct Variant { String name; int large; bool lowCpu; };
    std::vector<Variant> variants { { "normal", 0, false } };
    for (int b : { 512, 1024, 2048, 4096, 8192 }) variants.push_back ({ "large " + String (b), b, false });
    variants.push_back ({ "low cpu 4096", 0, true });

    auto noise = [&] (int total) {
        std::vector<float> x ((size_t) total * 2);
        std::mt19937 rng (11);
        std::normal_distribution<float> g;
        for (auto& v : x) v = 0.05f * g (rng);
        return x;
    };
    const int total = (int) (seconds * rate) / block * block;
    const auto in = noise (total);
    Rendered refImpulse, refNoise;
    double refAvg = 0.0;
    for (const auto& v : variants)
    {
        visor::VisorProcessor proc;
        proc.setPlayConfigDetails (2, 2, rate, block);
        proc.setLargeBlock (v.large);
        proc.setLowCpu (v.lowCpu);
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        proc.prepareToPlay (rate, block);
        setParam (proc, ParamID::mix, 100.0f);
        settle (proc, block, rate);
        const int lat = proc.getLatencySamples();
        auto imp = renderImpulse (proc, block, rate, 4.0 + 8192.0 / rate, 0);
        imp.l.erase (imp.l.begin(), imp.l.begin() + lat);
        imp.r.erase (imp.r.begin(), imp.r.begin() + lat);
        settle (proc, block, rate);
        AudioBuffer<float> buf (2, block);
        MidiBuffer midi;
        Rendered out;
        out.l.resize ((size_t) total);
        out.r.resize ((size_t) total);
        std::vector<double> took;
        for (int pos = 0; pos < total; pos += block)
        {
            for (int i = 0; i < block; ++i)
            {
                buf.setSample (0, i, in[(size_t) (pos + i) * 2]);
                buf.setSample (1, i, in[(size_t) (pos + i) * 2 + 1]);
            }
            const auto t0 = std::chrono::steady_clock::now();
            proc.processBlock (buf, midi);
            took.push_back (std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count());
            std::copy (buf.getReadPointer (0), buf.getReadPointer (0) + block, out.l.begin() + pos);
            std::copy (buf.getReadPointer (1), buf.getReadPointer (1) + block, out.r.begin() + pos);
        }
        out.l.erase (out.l.begin(), out.l.begin() + lat);
        out.r.erase (out.r.begin(), out.r.begin() + lat);
        const double blockSec = block / rate;
        double sum = 0.0;
        for (double t : took) sum += t;
        auto sorted = took;
        std::sort (sorted.begin(), sorted.end());
        const double avg = 100.0 * sum / (took.size() * blockSec);
        const double p99 = 100.0 * sorted[(size_t) (0.99 * (sorted.size() - 1))] / blockSec;
        const double worst = 100.0 * sorted.back() / blockSec;
        int over = 0;
        for (double t : took) over += t > blockSec ? 1 : 0;
        String nullText = "reference";
        if (v.large == 0 && ! v.lowCpu) { refImpulse = imp; refNoise = out; refAvg = avg; }
        else
        {
            const auto cut = [] (std::vector<float> a, size_t n) { a.resize (std::min (a.size(), n)); return a; };
            const size_t ni = std::min (imp.l.size(), refImpulse.l.size()), nn = std::min (out.l.size(), refNoise.l.size());
            const double ri = std::max (residualDb (cut (imp.l, ni), cut (refImpulse.l, ni)), residualDb (cut (imp.r, ni), cut (refImpulse.r, ni)));
            const double rn = std::max (residualDb (cut (out.l, nn), cut (refNoise.l, nn)), residualDb (cut (out.r, nn), cut (refNoise.r, nn)));
            nullText = "null impulse " + String (ri, 1) + " dB, noise " + String (rn, 1) + " dB";
        }
        std::cout << v.name.paddedRight (' ', 14) << "latency " << String (lat).paddedLeft (' ', 5) << "  CPU avg "
                  << String (avg, 2) << " % (" << (refAvg > 0.0 ? String (100.0 * avg / refAvg, 0) : String ("100")) << " % of normal), p99 "
                  << String (p99, 1) << " %, worst " << String (worst, 1) << " %, " << over << " blocks over budget  " << nullText << std::endl;
    }
    return 0;
}

int cmdSite (const File& outDir, double rate, int block, float shotScale)
{
    namespace O = ambience::GuiOptions;
    namespace Sky = visor::SkyID;
    MessageManager::getInstance();
    auto feed = [&] (visor::VisorProcessor& p, int channels, int blocks) {
        AudioBuffer<float> b (channels, block);
        MidiBuffer m;
        Random r (1);
        for (int i = 0; i < blocks; ++i)
        {
            b.clear();
            for (int c = 0; c < channels; ++c)
                for (int s = 0; s < block; ++s) b.setSample (c, s, (channels > 2 && c == 3 ? 0.0f : 0.3f / (channels > 2 ? 1 + c : 1)) * (r.nextFloat() * 2.0f - 1.0f));
            p.processBlock (b, m);
        }
    };
    visor::VisorProcessor stereo, wide;
    stereo.setPlayConfigDetails (2, 2, rate, block);
    AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (AudioChannelSet::create7point1point4());
    layout.inputBuses.add (AudioChannelSet::disabled());
    layout.outputBuses.add (AudioChannelSet::create7point1point4());
    wide.setBusesLayout (layout);
    wide.setRateAndBufferSizeDetails (rate, block);
    std::array<std::unique_ptr<visor::VisorEditor>, 2> eds;
    std::array<visor::VisorProcessor*, 2> procs { &stereo, &wide };
    std::array<int, 2> channels { 2, 12 };
    for (size_t i = 0; i < 2; ++i)
    {
        procs[i]->prepareToPlay (rate, block);
        settle (*procs[i], block, rate);
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        settle (*procs[i], block, rate);
        eds[i].reset (dynamic_cast<visor::VisorEditor*> (procs[i]->createEditor()));
        eds[i]->tick();
        settle (*procs[i], block, rate);
        feed (*procs[i], channels[i], 60);
    }
    int written = 0;
    auto shot = [&] (size_t which, const String& colour, const String& name) {
        auto& ed = *eds[which];
        feed (*procs[which], channels[which], 4);
        ed.tick();
        ed.setSize (ed.getGui().designWidth(), ed.getGui().designHeight());
        auto file = outDir.getChildFile (colour).getChildFile (name + ".png");
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        FileOutputStream os (file);
        PNGImageFormat().writeImageToStream (ed.createComponentSnapshot (ed.getLocalBounds(), true, shotScale), os);
        ++written;
    };
    auto& gui = eds[0]->getGui();
    auto& sur = eds[1]->getGui();
    const int saved = stereo.getShared().getColour();
    const bool savedLight = eds[0]->option (O::kLight);
    auto everyColour = [&] (std::function<void (const String&)> f) {
        for (int c = 1; c <= ambience::AmbienceGui::kNumAccents; ++c)
        {
            if (! StringArray { "Cyan", "Blue", "Violet", "Pink", "Red", "Orange", "Amber", "Green", "Teal" }.contains (ambience::AmbienceGui::accentName (c))) continue;
            eds[0]->setOption (O::kColour0 + c, true);
            f (String (ambience::AmbienceGui::accentName (c)).toLowerCase());
        }
    };
    eds[0]->setOption (O::kLight, false);
    everyColour ([&] (const String& c) {
        gui.setFolded (false);
        gui.devShow (false, 0);
        shot (0, c, "main");
        gui.setFolded (true);
        gui.devShow (true, 0);
        shot (0, c, "panel-advanced");
        gui.devShow (true, 0, 3);
        setParam (stereo, Sky::motionDepth, 25.0f);
        shot (0, c, "panel-motion");
        setParam (stereo, Sky::motionDepth, 0.0f);
        sur.devShow (false, 0);
        sur.setFolded (true);
        sur.devMeterView (1);
        shot (1, c, "main-surround");
        sur.devMeterView (2);
        shot (1, c, "main-surround-wet");
        sur.devShow (true, 0, 2);
        sur.setFolded (true);
        shot (1, c, "panel-surround");
    });
    setParam (stereo, Sky::duckOn, 1.0f);
    setParam (stereo, ParamID::duckThreshold, -36.0f);
    settle (stereo, block, rate);
    feed (stereo, 2, 60);
    gui.devShow (true, 0, 1);
    everyColour ([&] (const String& c) { shot (0, c, "panel-ducker"); });
    setParam (stereo, Sky::duckOn, 0.0f);
    for (const auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
             { ParamID::decay, 2.6f }, { Sky::eqOn, 1.0f }, { Sky::eqLoCutOn, 1.0f }, { Sky::eqLoCutFreq, 80.0f }, { Sky::eqLowOn, 1.0f }, { Sky::eqLowGain, -3.0f },
             { Sky::eqHighOn, 1.0f }, { Sky::eqHighGain, -4.5f }, { Sky::eqHighFreq, 6000.0f }, { Sky::eqMidOn, 1.0f }, { Sky::eqMidFreq, 2500.0f },
             { Sky::eqMidGain, -2.0f }, { Sky::eqMidQ, 1.2f }, { Sky::eqHiCutOn, 1.0f }, { Sky::eqHiCutFreq, 14000.0f } })
        setParam (stereo, id, v);
    settle (stereo, block, rate);
    feed (stereo, 2, 60);
    gui.devShow (true, 1);
    everyColour ([&] (const String& c) { gui.setFolded (true); shot (0, c, "panel-eq"); gui.setFolded (false); shot (0, c, "hero"); });
    eds[0]->setOption (O::kLight, true);
    everyColour ([&] (const String& c) { shot (0, c, "light"); });
    eds[0]->setOption (O::kLight, savedLight);
    eds[0]->setOption (O::kColour0 + saved, true);
    eds[0]->setOption (O::kColour0, true);
    gui.setFolded (false);
    gui.devShow (false, 0);
    for (const auto& e : stereo.getShared().getSets().list())
    {
        stereo.selectSet (e.id);
        settle (stereo, block, rate);
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        settle (stereo, block, rate);
        feed (stereo, 2, 60);
        shot (0, "sets", e.id);
    }
    std::cout << "wrote " << written << " pictures to " << outDir.getFullPathName() << std::endl;
    return 0;
}

int cmdMotion (int block)
{
    int fails = 0;
    auto fail = [&] (const String& what) { std::cout << "FAIL " << what << std::endl; ++fails; };
    for (const auto& which : { std::pair { 48000.0, 1.0 }, { 96000.0, 1.0 }, { 48000.0, 0.4 } })
    {
        const double fs = which.first, length = which.second;
        const int n = (int) (6.0 * fs) / block * block;
        const int lead = (int) (0.5 * fs);
        Random rng (7);
        std::vector<float> noiseL ((size_t) n), noiseR ((size_t) n);
        for (size_t i = 0; i < noiseL.size(); ++i)
        {
            const float decay = (float) std::exp (-6.9078 * std::max (0, (int) i - lead) / (length * fs));
            noiseL[i] = decay * (rng.nextFloat() * 2.0f - 1.0f);
            noiseR[i] = decay * (rng.nextFloat() * 2.0f - 1.0f);
        }
        auto run = [&] (std::vector<float> l, std::vector<float> r, visor::MotionSettings s, bool linked) {
            visor::TailMotion m;
            m.prepare (fs, 0, linked);
            for (int at = 0; at < n; at += block) m.process (l.data() + at, r.data() + at, block, s);
            return Rendered { l, r };
        };
        auto bands = [&] (const std::vector<float>& x, size_t from, size_t to) {
            const int order = 15, size = 1 << order;
            juce::dsp::FFT fft (order);
            std::vector<double> e (10, 0.0);
            for (size_t at = from; at + (size_t) size <= to; at += (size_t) size / 2)
            {
                std::vector<float> d ((size_t) size * 2, 0.0f);
                for (int i = 0; i < size; ++i) d[(size_t) i] = x[at + (size_t) i] * (0.5f - 0.5f * (float) std::cos (2.0 * MathConstants<double>::pi * i / size));
                fft.performFrequencyOnlyForwardTransform (d.data(), true);
                for (int b = 0; b < 10; ++b)
                {
                    const double lo = 31.25 * std::pow (2.0, b) / std::sqrt (2.0);
                    for (int k = (int) (lo * size / fs); k < std::min (size / 2, (int) (2.0 * lo * size / fs)); ++k) e[(size_t) b] += (double) d[(size_t) k] * d[(size_t) k];
                }
            }
            return e;
        };
        const auto still = run (noiseL, noiseR, { 0.6f, 1.5f, 0.0f }, false);
        if (still.l != noiseL || still.r != noiseR) fail ("Depth off changes the sound");
        std::vector<float> flatL ((size_t) n), flatR ((size_t) n), sineL ((size_t) n);
        for (size_t i = 0; i < flatL.size(); ++i)
        {
            flatL[i] = rng.nextFloat() - 0.5f;
            flatR[i] = rng.nextFloat() - 0.5f;
            sineL[i] = (float) std::sin (2.0 * MathConstants<double>::pi * 1000.0 * (double) i / fs);
        }
        for (const auto s : { visor::MotionSettings { 0.5f, 1.0f, 0.25f }, { 0.6f, 1.5f, 0.02f }, { 0.6f, 1.5f, 0.3f }, { 0.6f, 1.5f, 1.0f }, { 2.0f, 0.0f, 1.0f }, { 8.0f, 5.0f, 1.0f } })
        {
            const auto flat = run (flatL, flatR, s, false);
            const auto a = bands (flatL, (size_t) fs, (size_t) n), b = bands (flat.l, (size_t) fs, (size_t) n);
            double worst = 0.0, top = 0.0;
            for (size_t k = 0; k < 10; ++k)
            {
                const double d = 10.0 * std::log10 (b[k] / a[k]);
                if (k < 9) { if (std::abs (d) > std::abs (worst)) worst = d; }
                else top = d;
            }
            const auto tail = run (noiseL, noiseR, s, false);
            auto rt = [&] (const std::vector<float>& x) {
                auto at = [&] (double t) { return energyDb (x, (size_t) (lead + t * length * fs), (size_t) (lead + (t + 0.1) * length * fs)); };
                return 30.0 * length / (at (0.1) - at (0.6));
            };
            const double r0 = rt (noiseL), r1 = rt (tail.l);
            const auto tone = run (sineL, sineL, s, true);
            double level = 0.0;
            for (size_t i = 0; i < tone.l.size(); ++i) level = std::max (level, (double) std::abs (tone.l[i] - tone.r[i]));
            std::cout << (int) fs << " Hz, Spin " << s.spinHz << ", Wander " << s.wanderMs << ", Depth " << s.depth << ": bands within " << String (worst, 2) << " dB, 16 kHz band "
                      << String (top, 2) << " dB, decay " << String (r0, 3) << " -> " << String (r1, 3) << " s, energy "
                      << String (energyDb (tail.l, (size_t) lead, tail.l.size()) - energyDb (noiseL, (size_t) lead, noiseL.size()), 2) << " dB" << std::endl;
            if (std::abs (worst) > 0.5) fail ("tone changes");
            if (std::abs (top) > 1.5) fail ("top octave changes");
            if (std::abs (r1 / r0 - 1.0) > 0.05) fail ("decay changes");
            if (level != 0.0) fail ("a linked pair drifts apart");
        }
        {
            visor::TailMotion m;
            m.prepare (fs, 0, false);
            std::vector<float> l = sineL, r = sineL;
            int k = 0;
            for (int at = 0; at < n; at += block, ++k) m.process (l.data() + at, r.data() + at, block, { 0.6f, 1.5f, (k / 40) % 2 == 0 ? 0.0f : 1.0f });
            double step = 0.0;
            for (size_t i = 1; i < l.size(); ++i) step = std::max (step, (double) std::abs (l[i] - l[i - 1]));
            const double own = 2.0 * std::sin (MathConstants<double>::pi * 1000.0 / fs);
            std::cout << (int) fs << " Hz, switching: largest step " << String (step / own, 2) << " of the tone's own" << std::endl;
            if (step > 1.6 * own) fail ("switching clicks");
        }
    }
    {
        const double fs = 48000.0;
        visor::VisorProcessor proc;
        proc.setPlayConfigDetails (2, 2, fs, block);
        proc.prepareToPlay (fs, block);
        proc.setWeaveForChecks (false);
        setParam (proc, ParamID::mix, 100.0f);
        settle (proc, block, fs);
        const float loaded = proc.getAPVTS().getRawParameterValue (visor::SkyID::motionDepth)->load();
        proc.selectPresetByOffset (3);
        settle (proc, block, fs);
        if (loaded != 25.0f || proc.getAPVTS().getRawParameterValue (visor::SkyID::motionDepth)->load() != 25.0f) fail ("Depth does not start at 25 %");
        setParam (proc, ParamID::mix, 100.0f);
        setParam (proc, visor::SkyID::motionDepth, 0.0f);
        settle (proc, block, fs);
        quiet (proc, block, fs);
        const auto before = renderImpulse (proc, block, fs, 3.0, 0);
        setParam (proc, visor::SkyID::motionWander, 1.5f);
        setParam (proc, visor::SkyID::motionDepth, 50.0f);
        settle (proc, block, fs);
        quiet (proc, block, fs);
        const auto ir = proc.getCurrentIR();
        if (! ir->hasLate()) fail ("the late reverb is not split");
        const auto moving = renderImpulse (proc, block, fs, 3.0, 0);
        const double change = residualDb (moving.l, before.l), energy = energyDb (moving.l, 0, moving.l.size()) - energyDb (before.l, 0, before.l.size());
        setParam (proc, visor::SkyID::motionDepth, 0.0f);
        settle (proc, block, fs);
        quiet (proc, block, fs);
        const auto after = renderImpulse (proc, block, fs, 3.0, 0);
        const double back = residualDb (after.l, before.l);
        std::cout << "plugin: Depth 50 % changes the response by " << String (change, 1) << " dB, energy " << String (energy, 2) << " dB; off again " << String (back, 1) << " dB" << std::endl;
        if (change < -20.0 || std::abs (energy) > 1.0) fail ("motion in the plugin");
        if (back > -60.0) fail ("switching off does not restore the program");
    }
    {
        const double fs = 48000.0;
        visor::VisorProcessor proc;
        proc.setPlayConfigDetails (2, 2, fs, block);
        proc.prepareToPlay (fs, block);
        setParam (proc, ParamID::mix, 100.0f);
        auto level = [&] (float depth, bool weave) {
            proc.setWeaveForChecks (weave);
            setParam (proc, visor::SkyID::motionDepth, depth);
            settle (proc, block, fs);
            quiet (proc, block, fs);
            Random rng (11);
            AudioBuffer<float> buf (proc.getTotalNumInputChannels(), block);
            MidiBuffer midi;
            std::vector<double> parts;
            double peak = 0.0, spent = 0.0;
            const int warm = (int) (4.0 * fs) / block, total = (int) (16.0 * fs) / block;
            for (int b = 0; b < total; ++b)
            {
                buf.clear();
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.2f * (rng.nextFloat() - 0.5f));
                const auto t0 = std::chrono::steady_clock::now();
                proc.processBlock (buf, midi);
                if (b < warm) continue;
                spent += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
                if ((b - warm) % (int) (fs / block) == 0) parts.push_back (0.0);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i)
                    {
                        const double v = buf.getSample (c, i);
                        parts.back() += v * v;
                        peak = std::max (peak, std::abs (v));
                    }
            }
            parts.pop_back();
            double sum = 0.0;
            for (double p : parts) sum += p;
            const double low = *std::min_element (parts.begin(), parts.end()), high = *std::max_element (parts.begin(), parts.end());
            std::cout << "noise, Weave " << (weave ? "on" : "off") << ", Depth " << depth << ": " << String (10.0 * std::log10 (sum), 2) << " dB, seconds spread over "
                      << String (10.0 * std::log10 (high / low), 2) << " dB, peak " << String (20.0 * std::log10 (peak), 1) << " dBFS, audio thread "
                      << String (100.0 * spent / ((total - warm) * block / fs), 2) << " % of real time" << std::endl;
            return std::pair { 10.0 * std::log10 (sum), 10.0 * std::log10 (high / low) };
        };
        const auto weave = level (0.0f, true), usual = level (25.0f, true), both = level (100.0f, true);
        level (100.0f, false);
        if (std::abs (usual.first - weave.first) > 0.3) fail ("the default motion changes the level");
        if (std::abs (both.first - weave.first) > 0.75) fail ("Weave and motion together change the level");
        if (both.second > weave.second + 1.0) fail ("Weave and motion together pump");
    }
    std::cout << (fails ? "motion checks FAILED" : "motion checks passed") << std::endl;
    return fails ? 1 : 0;
}

int cmdEq()
{
    using namespace visor;
    const char* const names[] = { "lo cut", "hi cut", "bell", "low shelf", "high shelf" };
    struct Case { int type; double hz, q, db; };
    const Case cases[] = { { kFiltHighpass, 80, 0.5, 0 }, { kFiltLowShelf, 200, 0.7071, 9 }, { kFiltLowShelf, 200, 0.7071, -12 }, { kFiltPeak, 1000, 1, 12 },
                           { kFiltPeak, 10000, 1, 9 }, { kFiltPeak, 16000, 2, 9 }, { kFiltPeak, 12000, 0.7, -12 }, { kFiltHighShelf, 8000, 0.7071, 9 },
                           { kFiltHighShelf, 8000, 0.7071, -12 }, { kFiltLowpass, 6000, 0.7071, 0 }, { kFiltLowpass, 16000, 0.7071, 0 } };
    int failures = 0;
    auto db = [] (double power) { return 10.0 * std::log10 (std::max (1e-30, power)); };
    std::cout << "largest error against the analogue curve, 20 Hz to 20 kHz at 48 kHz, where the curve is above -30 dB" << std::endl;
    for (const auto& e : cases)
    {
        double ours[5], cookbook[5], errOurs = 0, errCookbook = 0;
        matchedDesign (e.type, e.hz, e.q, e.db, 48000, ours);
        rbjDesign (e.type, e.hz, e.q, e.db, 48000, cookbook);
        for (double f = 20; f < 20000; f *= 1.01)
        {
            const double ref = db (analogPower (e.type, e.hz, e.q, e.db, f));
            if (ref < -30) continue;
            errOurs = std::max (errOurs, std::abs (db (filterPower (ours, f, 48000)) - ref));
            errCookbook = std::max (errCookbook, std::abs (db (filterPower (cookbook, f, 48000)) - ref));
        }
        std::cout << names[e.type] << " " << e.hz << " Hz " << e.db << " dB: " << String (errOurs, 2) << " dB, cookbook " << String (errCookbook, 2) << " dB" << std::endl;
        if (errOurs > 1.2 || errOurs > errCookbook + 0.1) { ++failures; std::cout << "FAIL curve" << std::endl; }
    }
    double worst = 0;
    for (double rate : { 44100.0, 48000.0, 96000.0 })
        for (int type = 0; type < 5; ++type)
            for (double hz = 20; hz <= 20000; hz *= 1.12)
                for (double q : { 0.1, 0.5, 0.7071, 1.0, 2.0, 4.0 })
                    for (double gain : { -18.0, -6.0, 6.0, 18.0 })
                    {
                        const bool cut = type == kFiltHighpass || type == kFiltLowpass;
                        if (cut && (q < 0.5 || q > 0.8 || gain > -18.0)) continue;
                        double ours[5], cookbook[5], errOurs = 0, errCookbook = 0;
                        matchedDesign (type, hz, q, gain, rate, ours);
                        rbjDesign (type, hz, q, gain, rate, cookbook);
                        for (double f = 20; f < 20000; f *= 1.03)
                        {
                            const double ref = db (analogPower (type, hz, q, gain, f));
                            if (ref < -30) continue;
                            errOurs = std::max (errOurs, std::abs (db (filterPower (ours, f, rate)) - ref));
                            errCookbook = std::max (errCookbook, std::abs (db (filterPower (cookbook, f, rate)) - ref));
                        }
                        worst = std::max (worst, errOurs);
                        if (errOurs > errCookbook + 1.6)
                        {
                            ++failures;
                            std::cout << "FAIL curve " << names[type] << " " << hz << " Hz q " << q << " " << gain << " dB at " << rate << ": " << errOurs << " dB, cookbook " << errCookbook << " dB" << std::endl;
                        }
                    }
    std::cout << "largest error of all settings: " << String (worst, 2) << " dB" << std::endl;
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        for (int type = 0; type < 5; ++type)
            for (double hz = 20; hz <= 22000; hz *= 1.07)
                for (double q : { 0.05, 0.3, 0.5, 0.7071, 2.0, 8.0, 20.0 })
                    for (double gain : { -24.0, -3.0, 0.0, 6.0, 24.0 })
                    {
                        double c[5];
                        matchedDesign (type, hz, q, gain, rate, c);
                        if (! std::isfinite (c[0] + c[1] + c[2] + c[3] + c[4]) || std::abs (c[4]) >= 1 || std::abs (c[3]) >= 1 + c[4])
                        {
                            ++failures;
                            std::cout << "FAIL unstable " << names[type] << " " << hz << " Hz q " << q << " " << gain << " dB at " << rate << std::endl;
                        }
                    }
    std::cout << (failures == 0 ? "eq checks passed" : "eq checks failed") << std::endl;
    return failures == 0 ? 0 : 1;
}

int cmdMenu (const File& outDir, double rate, int block)
{
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, rate, block);
    proc.prepareToPlay (rate, block);
    settle (proc, block, rate);
    std::unique_ptr<AudioProcessorEditor> ed (proc.createEditor());
    auto* gui = dynamic_cast<visor::VisorEditor*> (ed.get());
    if (gui == nullptr) return 1;
    outDir.deleteRecursively();
    outDir.createDirectory();
    ed->addToDesktop (0);
    ed->setTopLeftPosition (20, 20);
    ed->setVisible (true);
    auto wait = [] (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); };
    wait (400);
    auto& desk = Desktop::getInstance();
    auto shots = [&] (const String& name) {
        for (int i = 0; i < desk.getNumComponents(); ++i)
        {
            auto* c = desk.getComponent (i);
            std::cout << name << " window " << i << ": " << c->getWidth() << " x " << c->getHeight() << std::endl;
            FileOutputStream os (outDir.getChildFile (name + "-" + String (i) + ".png"));
            PNGImageFormat().writeImageToStream (c->createComponentSnapshot (c->getLocalBounds()), os);
        }
    };
    gui->getGui().openOptionsMenu();
    wait (400);
    shots ("menu");
    for (int sub = 0; sub < 5; ++sub)
    {
        auto press = [&] (int key) { if (auto* m = Component::getCurrentlyModalComponent()) m->keyPressed (KeyPress (key)); wait (250); };
        if (sub > 0) press (KeyPress::leftKey);
        press (KeyPress::downKey);
        if (sub == 0) press (KeyPress::downKey);
        press (KeyPress::rightKey);
        shots ("sub" + String (sub));
    }
    PopupMenu::dismissAllActiveMenus();
    wait (100);
    return 0;
}


// ---- Sets

namespace setcheck
{
std::shared_ptr<const Library> openFile (const File& file, String& error)
{
    const bool pack = file.hasFileExtension ("irpack");
    auto bank = visor::VaporBank::open (pack ? File() : file, pack ? file : File(), error);
    return bank != nullptr ? std::make_shared<const Library> (bank) : nullptr;
}

int measure (const File& file, int part, int parts)
{
    String error;
    const auto lib = openFile (file, error);
    if (lib == nullptr) { std::cerr << error << std::endl; return 1; }
    for (const auto& p : lib->getPrograms())
    {
        if (p.index % parts != part) continue;
        visor::Channels head, tail;
        double rate = 0.0;
        if (! p.bank->render (p.index, 1, 48000.0, 48000.0, p.levels, {}, head, tail, rate, error)) { std::cerr << error << std::endl; return 1; }
        const float gain = visor::matchedLevelDb (head, tail);
        const auto s = concert7::makeSourceIR (std::move (head), std::move (tail), {}, true, rate, 48000.0, p.name, gain, 1.0f, false);
        std::cout << p.bank->programNames()[p.index] << "\t" << String (jlimit (visor::kMinDecay, visor::kMaxDecay, s->nativeRT), 4) << "\t" << String (gain, 2) << std::endl;
    }
    return 0;
}

int files (const File& data, const File& pack, const File& work)
{
    int failures = 0, checks = 0;
    auto check = [&] (bool ok, const String& m) { ++checks; if (! ok) { ++failures; std::cout << "FAIL " << m << std::endl; } };
    MessageManager::getInstance();
    if (work.isDirectory() && ! work.getChildFile ("vaporvisor-check").existsAsFile()) { std::cout << "FAIL " << work.getFullPathName() << " is not a check folder" << std::endl; return 1; }
    const auto own = visor::SetFiles::userFolder();
    if (! own.isAChildOf (work)) { std::cout << "FAIL set XDG_DATA_HOME inside " << work.getFullPathName() << std::endl; return 1; }
    auto pump = [] (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); };

    visor::VisorProcessor proc;
    AudioBuffer<float> buf (2, 512);
    MidiBuffer midi;
    auto energy = [&] {
        double e = 0.0;
        for (int b = 0; b < 200; ++b)
        {
            buf.clear();
            if (b == 0) buf.setSample (0, 0, 1.0f);
            proc.processBlock (buf, midi);
            e += buf.getRMSLevel (0, 0, 512) + buf.getRMSLevel (1, 0, 512);
        }
        return e;
    };
    auto settled = [&] {
        for (int i = 0; i < 5; ++i) { proc.waitUntilIdle (30000); pump (80); energy(); }
    };
    auto& sets = proc.getShared().getSets();
    auto& importer = proc.getShared().getImporter();
    auto bring = [&] (const Array<File>& list) {
        importer.add (list);
        while (importer.isBusy()) Thread::sleep (5);
        pump (150);
        return importer.getResult();
    };
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    proc.setWeaveForChecks (false);
    setParam (proc, ParamID::mix, 100.0f);
    settled();
    check (sets.list().empty() && proc.library()->empty(), "starts empty");
    check (energy() < 1e-6, "silent reverb without a set");

    MemoryBlock good;
    data.loadFileAsData (good);
    const auto spoilt = work.getChildFile ("spoilt");
    spoilt.createDirectory();
    auto refused = [&] (const String& name, const MemoryBlock& bytes) {
        const auto f = spoilt.getChildFile (name);
        f.replaceWithData (bytes.getData(), bytes.getSize());
        const auto r = bring ({ f });
        check (r.problems.size() == 1 && r.setIds.isEmpty(), name + " refused");
        std::cout << "  " << name << ": " << r.problems.joinIntoString (" ") << std::endl;
        check (own.findChildFiles (File::findFiles, false).isEmpty(), name + " leaves nothing behind");
        f.deleteFile();
    };
    for (auto [name, at] : { std::pair { "header.irdata", (size_t) 12 }, std::pair { "sound.irdata", good.getSize() / 2 },
                             std::pair { "late.irdata", good.getSize() - 1000 }, std::pair { "ending.irdata", good.getSize() - 14 } })
    {
        if (at < 14 && vapor::SetInfo::packedBytes (static_cast<const uint8_t*> (good.getData()) + good.getSize() - vapor::SetInfo::kTail) == 0) continue;
        auto bad = good;
        static_cast<char*> (bad.getData())[at] ^= 1;
        refused (name, bad);
    }
    auto cutShort = good;
    cutShort.setSize (good.getSize() * 9 / 10);
    refused ("short.irdata", cutShort);
    MemoryBlock text ("not a set at all, only text", 27);
    refused ("text.irdata", text);
    refused ("text.irpack", text);
    refused ("empty.irdata", {});

    const auto first = bring ({ data });
    settled();
    check (first.problems.isEmpty() && first.setIds.size() == 1, "import: " + first.problems.joinIntoString (" "));
    check (data.existsAsFile(), "the original stays");
    if (first.setIds.isEmpty()) return failures;
    const auto id = first.setIds[0];
    check (proc.getSetId() == id && ! proc.library()->empty(), "an empty instance takes the first set");
    visor::SetEntry entry;
    check (sets.find (id, entry) && entry.own() && entry.data.isAChildOf (own) && entry.data.getFileName() == proc.library()->setName() + ".irdata", "the copy in the own folder");
    check (own.getNumberOfChildFiles (File::findFiles) == 1, "one file in the own folder");
    check (entry.programs == (int) proc.library()->getPrograms().size(), "the list shows the number of programs: " + String (entry.programs));
    check (energy() > 1e-3, "it sounds");
    check (bring ({ data }).problems.isEmpty() && sets.list().size() == 1, "the same file again");

    const auto lib = proc.library();
    const auto& programs = lib->getPrograms();
    const auto chosen = programs[programs.size() / 2].id;
    proc.selectPreset (chosen, true);
    setParam (proc, ParamID::decay, 1.23f);
    settled();
    MemoryBlock state;
    proc.getStateInformation (state);
    const double before = energy();
    settled();

    auto* section = proc.getAPVTS().getParameter (visor::ProgID::bank);
    auto* number = proc.getAPVTS().getParameter (visor::ProgID::number);
    section->setValueNotifyingHost (section->convertTo0to1 ((float) programs.front().section + 1));
    number->setValueNotifyingHost (number->convertTo0to1 ((float) programs.front().number));
    settled();
    check (proc.getPresetId() == programs.front().id, "automation picks a program");
    proc.setStateInformation (state.getData(), (int) state.getSize());
    settled();
    check (proc.getPresetId() == chosen, "a session brings its program back");
    check (std::abs (energy() - before) < 0.01 * before, "and its sound");

    check (sets.remove (id).isEmpty() && sets.list().empty(), "remove");
    settled();
    check (proc.library()->empty() && proc.getPresetId() == chosen && proc.getStatus().message.contains ("not installed"), "a missing set is named: " + proc.getStatus().message);
    settled();
    check (energy() < 1e-6, "silent reverb without its set");
    MemoryBlock kept;
    proc.getStateInformation (kept);
    {
        visor::VisorProcessor other;
        other.setStateInformation (kept.getData(), (int) kept.getSize());
        check (other.getPresetId() == chosen && other.getStatus().message.contains (lib->setName()), "a session without its set keeps the program: " + other.getStatus().message);
    }

    if (pack != File())
    {
        const auto r = bring ({ pack });
        settled();
        check (r.problems.isEmpty() && r.setIds.size() == 1 && r.setIds[0] == id, "the pack belongs to the same set: " + r.problems.joinIntoString (" "));
        check (! proc.library()->empty() && ! proc.library()->getBank()->canGenerate(), "the pack plays alone");
        check (proc.getPresetId() == chosen, "the program returns with its set");
        const double fromPack = energy();
        std::cout << "  pack " << fromPack << ", data " << before << std::endl;
        check (std::abs (fromPack - before) < 0.02 * before, "pack and data sound alike");
        const auto* again = proc.library()->find (chosen);
        check (again != nullptr && again->decay->load() > 0.0f, "the program knows its decay after the set returns");
        check ((int) proc.library()->getPrograms().size() == (int) programs.size(), "the pack has the same programs");
        settled();
    }
    check (bring ({ data }).problems.isEmpty(), "data beside the pack");
    settled();
    check (sets.list().size() == 1 && proc.library()->getBank()->canGenerate(), "one entry for data and pack");
    check (std::abs (energy() - before) < 0.02 * before, "the same sound again");
    if (pack != File()) check (sets.find (id, entry) && entry.pack != File() && proc.library()->getBank()->getPack() != nullptr, "the pack is in use");

    importer.add ({ pack != File() ? pack : data });
    importer.cancel();
    while (importer.isBusy()) Thread::sleep (5);
    check (own.findChildFiles (File::findFiles, false, "*.new").isEmpty(), "a stopped import leaves nothing");

    std::cout << checks << " checks, " << failures << " failures" << std::endl;
    return failures;
}

int plain (const File& data)
{
    int failures = 0;
    auto check = [&] (bool ok, const String& m) { if (! ok) { ++failures; std::cout << "FAIL " << m << std::endl; } };
    String error;
    const auto lib = openFile (data, error);
    if (lib == nullptr) { std::cout << "FAIL " << error << std::endl; return 1; }
    check (lib->getBank()->getInfo() == nullptr, "this file has no description");
    StringArray ids;
    for (const auto& p : lib->getPrograms()) ids.addIfNotAlreadyThere (p.id);
    check (ids.size() == (int) lib->getPrograms().size(), "ids are unique");
    for (int i = 0; i < visor::kNumEarlyPatterns; i += 8) check (lib->patternDonor (i) != nullptr, "pattern " + String (i));
    for (size_t i = 0; i < lib->getPrograms().size(); i += lib->getPrograms().size() / 4)
    {
        const auto& p = lib->getPrograms()[i];
        const auto s = visor::loadProgram (*lib, p, 48000.0, error, false);
        check (s != nullptr && p.decay->load() > 0.0f && std::isfinite (p.level->load()), p.name);
        std::cout << lib->setName() << " | " << p.category << " " << p.number << " " << p.name << " | decay " << p.decay->load() << " s, level " << p.level->load() << " dB" << std::endl;
    }
    return failures;
}

int decays (const File& data, const File& work)
{
    int failures = 0, checks = 0;
    auto check = [&] (bool ok, const String& m) { ++checks; if (! ok) { ++failures; std::cout << "FAIL " << m << std::endl; } };
    MessageManager::getInstance();
    if (! visor::SetFiles::userFolder().isAChildOf (work)) { std::cout << "FAIL set XDG_DATA_HOME inside " << work.getFullPathName() << std::endl; return 1; }
    auto pump = [] (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); };
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    auto& importer = proc.getShared().getImporter();
    importer.add ({ data });
    while (importer.isBusy()) Thread::sleep (5);
    pump (150);
    AudioBuffer<float> buf (2, 512);
    MidiBuffer midi;
    auto shown = [&] { return proc.getAPVTS().getRawParameterValue (ParamID::decay)->load(); };
    const auto lib = proc.library();
    const auto& programs = lib->getPrograms();
    check (programs.size() > 1, "the set is open");
    std::set<int> seen;
    for (size_t i = 0; i < programs.size(); i += std::max<size_t> (1, programs.size() / 8))
    {
        proc.selectPreset (programs[i].id, true);
        const auto start = Time::getMillisecondCounter();
        int known = -1, displayed = -1;
        for (int k = 0; k < 3000 && (k < 20 || displayed < 0 || proc.getStatus().loading); ++k)
        {
            pump (10);
            buf.clear();
            proc.processBlock (buf, midi);
            const float own = programs[i].decay->load();
            if (known < 0 && own > 0.0f) known = (int) (Time::getMillisecondCounter() - start);
            if (displayed < 0 && own > 0.0f && std::abs (shown() - own) < 0.02f + 0.01f * own) displayed = (int) (Time::getMillisecondCounter() - start);
        }
        const float own = programs[i].decay->load();
        std::cout << programs[i].category << " " << programs[i].name << " | own " << own << " s, shown " << shown() << " s, known after " << known << " ms, shown after " << displayed << " ms" << std::endl;
        check (own > 0.0f && std::abs (shown() - own) < 0.02f + 0.01f * own, programs[i].name + " shows its own decay time");
        seen.insert (roundToInt (shown() * 100.0f));
    }
    check (seen.size() > 3, "decay times differ");

    std::vector<const visor::Program*> brief;
    for (const auto& p : programs) if (lib->getBank()->earlyFrames (p.index) > 0) brief.push_back (&p);
    std::stable_sort (brief.begin(), brief.end(), [&] (auto* x, auto* y) { return lib->getBank()->earlyFrames (x->index) < lib->getBank()->earlyFrames (y->index); });
    brief.resize (std::min<size_t> (brief.size(), 24));
    Random random (1);
    for (const bool playing : { true, false })
    {
        int wrong = 0, hops = 0;
        auto idle = [&] (int ms) { pump (ms); if (playing) for (int k = 0; k < 4; ++k) { buf.clear(); proc.processBlock (buf, midi); } };
        const auto until = Time::getMillisecondCounter() + 14000;
        for (; Time::getMillisecondCounter() < until; ++hops)
        {
            if (hops % 12 == 0) for (auto* p : brief) if (p->info.decay <= 0.0f) *p->decay = 0.0f;
            proc.selectPreset (brief[(size_t) random.nextInt ((int) brief.size())]->id, true);
            const auto pause = Time::getMillisecondCounterHiRes() + random.nextInt (260);
            while (Time::getMillisecondCounterHiRes() < pause) idle (1);
            if (! playing) { buf.clear(); proc.processBlock (buf, midi); }
            const auto* last = brief[(size_t) random.nextInt ((int) brief.size())];
            proc.selectPreset (last->id, true);
            const auto given = Time::getMillisecondCounter() + 4000;
            for (int k = 0; Time::getMillisecondCounter() < given && (k < 12 || last->decay->load() <= 0.0f); ++k) idle (5);
            idle (40);
            const float own = last->decay->load();
            if (own > 0.0f && std::abs (shown() - own) < 0.02f + 0.01f * own) continue;
            if (++wrong <= 3) std::cout << "  " << last->name << ": own " << own << " s, shown " << shown() << " s" << std::endl;
        }
        check (wrong == 0, String (wrong) + " of " + String (hops) + " quick changes left a wrong decay time, audio " + (playing ? "playing" : "stopped"));
        std::cout << hops << " quick changes, audio " << (playing ? "playing" : "stopped") << std::endl;
    }
    std::cout << checks << " checks, " << failures << " failures" << std::endl;
    return failures;
}

int switching (const File& work)
{
    int failures = 0;
    if (! visor::SetFiles::userFolder().isAChildOf (work)) { std::cout << "FAIL set XDG_DATA_HOME inside " << work.getFullPathName() << std::endl; return 1; }
    auto pump = [] (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); };
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    settle (proc, 512, 48000.0);
    auto memory = [] { return File ("/proc/self/status").loadFileAsString().fromFirstOccurrenceOf ("VmRSS:", false, false).upToFirstOccurrenceOf ("\n", false, false).trim(); };
    std::cout << "memory before the window opens " << memory() << std::endl;
    const auto list = proc.getShared().getSets().list();
    std::unique_ptr<visor::VisorEditor> ed (dynamic_cast<visor::VisorEditor*> (proc.createEditor()));
    pump (3000);
    std::cout << "memory with every set open " << memory() << std::endl;
    for (int round = 0; round < 2; ++round)
        for (const auto& e : list)
        {
            if (proc.getSetId() == e.id) continue;
            const auto t0 = Time::getMillisecondCounterHiRes();
            const auto problem = proc.selectSet (e.id);
            const auto t1 = Time::getMillisecondCounterHiRes();
            ed->tick();
            const auto t2 = Time::getMillisecondCounterHiRes();
            AudioBuffer<float> buf (2, 512);
            MidiBuffer midi;
            for (int k = 0; k < 1500 && (k < 5 || proc.getStatus().loading); ++k) { pump (4); buf.clear(); proc.processBlock (buf, midi); }
            std::cout << e.name << ": opened in " << String (t1 - t0, 1) << " ms, window " << String (t2 - t1, 1) << " ms, reverb after " << String (Time::getMillisecondCounterHiRes() - t0, 0) << " ms" << std::endl;
            if (problem.isNotEmpty() || t1 - t0 > 40.0) { ++failures; std::cout << "FAIL " << (problem.isNotEmpty() ? problem : String ("slow switch")) << std::endl; }
        }
    std::cout << failures << " failures" << std::endl;
    return failures;
}

int empty (const File& work)
{
    int failures = 0, checks = 0;
    auto check = [&] (bool ok, const String& m) { ++checks; if (! ok) { ++failures; std::cout << "FAIL " << m << std::endl; } };
    MessageManager::getInstance();
    if (! visor::SetFiles::userFolder().isAChildOf (work)) { std::cout << "FAIL set XDG_DATA_HOME inside " << work.getFullPathName() << std::endl; return 1; }
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    settle (proc, 512, 48000.0);
    check (proc.getShared().getSets().list().empty() && proc.library()->empty(), "no sets");
    std::unique_ptr<visor::VisorEditor> ed (dynamic_cast<visor::VisorEditor*> (proc.createEditor()));
    check (ed != nullptr, "window");
    if (ed == nullptr) return 1;
    ed->tick();
    const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
    check (img.getWidth() == ed->getGui().designWidth() && img.getHeight() == ed->getGui().designHeight(), "picture of the window");
    setParam (proc, ParamID::mix, 0.0f);
    AudioBuffer<float> b (2, 512);
    MidiBuffer m;
    float worst = 0.0f;
    for (int i = 0; i < 100; ++i)
    {
        for (int c = 0; c < 2; ++c) for (int k = 0; k < 512; ++k) b.setSample (c, k, 0.25f);
        proc.processBlock (b, m);
        if (i > 60) for (int c = 0; c < 2; ++c) for (int k = 0; k < 512; ++k) worst = std::max (worst, std::abs (b.getSample (c, k) - 0.25f));
    }
    check (worst < 1e-4f, "the dry signal passes: " + String (worst));
    MemoryBlock state;
    proc.getStateInformation (state);
    proc.setStateInformation (state.getData(), (int) state.getSize());
    settle (proc, 512, 48000.0);
    check (std::abs (proc.getAPVTS().getRawParameterValue (ParamID::mix)->load()) < 0.01f, "the session keeps its settings");
    const auto bad = work.getChildFile ("wrong.irdata");
    bad.replaceWithText ("not a set");
    auto& importer = proc.getShared().getImporter();
    importer.add ({ bad });
    while (importer.isBusy()) Thread::sleep (5);
    check (importer.getResult().problems.size() == 1 && proc.getShared().getSets().list().empty(), "a wrong file is refused");
    bad.deleteFile();
    std::cout << checks << " checks, " << failures << " failures" << std::endl;
    return failures;
}

int catalog (const File& work)
{
    int failures = 0;
    auto check = [&] (bool ok, const String& m) { std::cout << (ok ? "ok   " : "FAIL ") << m << std::endl; if (! ok) ++failures; };
    const auto good = [] (const String& id, const String& name, const String& path, const String& more = {}) {
        return "{\"id\":\"" + id + "\",\"name\":\"" + name + "\",\"about\":\"x\",\"path\":\"" + path + "\",\"bytes\":5,\"sha256\":\"" + String::repeatedString ("ab", 32) + "\",\"programs\":3" + more + "}";
    };
    const auto list = [] (const StringArray& rows, int format = 1) { return "{\"format\":" + String (format) + ",\"sets\":[" + rows.joinIntoString (",") + "]}"; };
    using visor::SetCatalog;
    const auto fine = good ("a-1", "SetA", "a-1.0/A.irpack");
    check (SetCatalog::read (list ({ fine })).size() == 1, "a good entry");
    for (const auto& bad : { good ("a", "../A", "a/A.irpack"), good ("a", "A/B", "a/A.irpack"), good ("a", "A", "../A.irpack"), good ("a", "A", "a/b/A.irpack"), good ("a", "A", "https://example.org/A.irpack"),
                             good ("a", "A", "a/A.exe"), good ("a", "", "a/A.irpack"), good ("", "A", "a/A.irpack"), good ("a", ".A", "a/A.irpack"), good ("a", "A", "a%2f/A.irpack"), good ("a", "A", "a/A.irpack", ",\"bytes\":-1"),
                             good ("a", "A", "a/A.irpack", ",\"sha256\":\"12\""), good ("a", "A", "a/A.irpack", ",\"needs\":\"soon\""), String ("7"), String ("null"), String ("[]"), String ("{}") })
        check (SetCatalog::read (list ({ bad, fine })).size() == 1, "left out: " + bad.substring (0, 70));
    check (SetCatalog::read (list ({ fine, fine })).size() == 1, "no set twice");
    check (SetCatalog::read (list ({ fine }, 2)).empty() && SetCatalog::read ("").empty() && SetCatalog::read ("<html>").empty() && SetCatalog::read ("{\"format\":1,\"sets\":7}").empty(), "other files are refused");
    auto needs = [&] (const String& v) { return SetCatalog::read (list ({ good ("a", "A", "a/A.irpack", ",\"needs\":\"" + v + "\"") })).front().playable(); };
    check (needs ("1.2.0") && needs ("1.1.9") && needs ("1") && ! needs ("1.10.0") && ! needs ("99"), "versions compare by number");
    StringArray many;
    for (int i = 0; i < 500; ++i) many.add (good ("s" + String (i), "S" + String (i), "a/A.irpack"));
    check (SetCatalog::read (list (many)).size() == 64, "at most 64 sets");
    const auto kept = work.getChildFile ("catalog-kept.json");
    kept.deleteFile();
    auto settled = [] (SetCatalog& c) { c.refresh(); for (int i = 0; i < 1000 && c.isBusy(); ++i) Thread::sleep (20); return c.list()->size(); };
    { SetCatalog c (kept); check (c.list()->size() == 8, "built-in list"); check (settled (c) == 9 && kept.existsAsFile(), "refreshed and kept"); }
    { SetCatalog c (kept); check (c.list()->size() == 9, "the kept copy is used"); }
    const auto url = SystemStats::getEnvironmentVariable ("VAPORVISOR_LIST_URL", {});
    for (const char* bad : { "missing", "page", "newer", "huge", "nobody" })
    {
        setenv ("VAPORVISOR_LIST_URL", (String (bad) == "nobody" ? String ("http://127.0.0.1:9/") : url + "." + bad).toRawUTF8(), 1);
        SetCatalog c (kept);
        check (settled (c) == 9 && SetCatalog::read (kept.loadFileAsString()).size() == 9, String ("the kept copy stays: ") + bad);
    }
    setenv ("VAPORVISOR_LIST_URL", (url + ".slow").toRawUTF8(), 1);
    const auto t = Time::getMillisecondCounter();
    { SetCatalog c (kept); c.refresh(); Thread::sleep (300); }
    check (Time::getMillisecondCounter() - t < 3000, "closing does not wait for a slow server: " + String (Time::getMillisecondCounter() - t) + " ms");
    kept.replaceWithText ("broken");
    { SetCatalog c (kept); check (c.list()->size() == 8, "a broken copy is ignored"); }
    kept.deleteFile();
    return failures;
}

int download (const File& outDir)
{
    int failures = 0;
    auto check = [&] (bool ok, const String& m) { std::cout << (ok ? "ok   " : "FAIL ") << m << std::endl; if (! ok) ++failures; };
    if (! SystemStats::getEnvironmentVariable ("VAPORVISOR_SETS_URL", {}).startsWith ("http://127.0.0.1")) { std::cout << "FAIL run tools/download_check.py" << std::endl; return 1; }
    using Phase = visor::SetDownload::Phase;
    MessageManager::getInstance();
    visor::VisorProcessor proc, second;
    for (auto* p : { &proc, &second }) { p->setPlayConfigDetails (2, 2, 48000.0, 512); p->prepareToPlay (48000.0, 512); }
    std::unique_ptr<visor::VisorEditor> ed (dynamic_cast<visor::VisorEditor*> (proc.createEditor()));
    auto& gui = ed->getGui();
    auto& d = proc.getShared().getDownload();
    auto& sets = proc.getShared().getSets();
    auto& catalog = proc.getShared().getCatalog();
    outDir.createDirectory();
    auto pump = [&] (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); ed->tick(); };
    auto shot = [&] (const String& name) {
        gui.update ({});
        ed->tick();
        auto file = outDir.getChildFile (name + ".png");
        file.deleteFile();
        FileOutputStream os (file);
        PNGImageFormat().writeImageToStream (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.5f), os);
    };
    double clock = 100.0;
    auto click = [&] (double x, double y) {
        const double k = 1.5 * ed->getWidth() / (double) gui.designWidth();
        for (int i = 0; i < 3; ++i)
        {
            ambience::GuiInput in;
            in.mouseX = (x + gui.side()) * k; in.mouseY = y * k; in.now = clock += 0.05; in.left = i == 1;
            gui.update (in);
        }
        clock += 1.0;
        pump (20);
    };
    auto until = [&] (const String& what, std::function<bool()> ok) {
        const auto end = Time::getMillisecondCounter() + 40000;
        while (! ok() && Time::getMillisecondCounter() < end) pump (20);
        check (ok(), what);
        if (! ok())
            for (const auto& s : *catalog.list())
                if (const auto now = d.getState (s.id); now.phase != Phase::Idle) std::cout << "     " << s.id << " phase " << (int) now.phase << ", " << now.done << " of " << now.total << " " << now.message << std::endl;
    };
    const double bx = 170 - gui.side() / 2.0 + 721 - 80;
    auto row = [] (int i) { return 112.0 + 46 * i + 18; };
    const String ids[] = { "vapor7", "vapor480", "vapor960" };
    auto set = [&] (int i) { return (*catalog.list())[(size_t) i]; };
    check (catalog.list()->size() == 8, "the built-in list has eight sets");
    pump (50);
    check (gui.setupShown() && sets.list().empty(), "the list opens when there is no set");
    until ("the list from the server is used", [&] { return catalog.list()->size() == 9 && ! catalog.isBusy(); });
    pump (50);
    check (set (8).name == "VaporLater" && ! set (8).playable(), "a set for a newer version is listed");
    check (ed->onlineSets()[8].button.empty() && String (ed->onlineSets()[8].status).contains ("99.0"), "without a button, with the version it needs");
    auto wheel = [&] (double w) {
        ambience::GuiInput in;
        in.mouseX = 100; in.mouseY = 100; in.now = clock += 0.05; in.wheel = w;
        gui.update (in);
        pump (20);
    };
    shot ("sets-idle");
    for (int i = 0; i < 12; ++i) wheel (-1);
    shot ("sets-end");
    click (bx, row (2));
    check (d.getState (set (7).id).phase == Phase::Downloading || d.getState (set (7).id).phase == Phase::Waiting || d.getState (set (7).id).phase == Phase::Failed, "a click after scrolling reaches the set that shows");
    check (d.getState ("vapor960").phase == Phase::Idle, "and no other");
    until ("its missing file is reported", [&] { return d.getState (set (7).id).phase == Phase::Failed; });
    click (170 - gui.side() / 2.0 + 721 - 17, 114);
    check (gui.setupShown(), "the bar scrolls to the top");
    click (bx, row (1));
    until ("Vapor480 arrives", [&] { return d.getState (ids[1]).phase == Phase::Downloading && d.getState (ids[1]).done > 0; });
    click (bx, row (2));
    check (d.getState (ids[2]).phase == Phase::Waiting, "Vapor960 waits for its turn");
    pump (2300);
    shot ("sets-downloading");
    click (bx, row (1));
    until ("Vapor480 stops, Vapor960 goes on", [&] { return d.getState (ids[1]).phase == Phase::Stopped && d.getState (ids[2]).phase == Phase::Downloading; });
    const auto kept = visor::SetDownload::unfinished (set (1)).getSize();
    check (kept > 0, "what arrived is kept: " + String (kept));
    shot ("sets-stopped");
    until ("Vapor960 is there", [&] { return d.getState (ids[2]).phase == Phase::Done; });
    until ("both instances play it", [&] { return proc.getSetId() == "vapor960" && second.getSetId() == "vapor960" && ! gui.setupShown(); });
    gui.openSetup();
    click (bx, row (1));
    gui.closeSetup();
    until ("Vapor480 carries on", [&] { return d.getState (ids[1]).phase == Phase::Downloading && d.getState (ids[1]).done > kept; });
    shot ("window-downloading");
    until ("Vapor480 is there", [&] { return d.getState (ids[1]).phase == Phase::Done; });
    pump (300);
    check (proc.getSetId() == "vapor960" && sets.list().size() == 2, "the set that plays stays");
    gui.openSetup();
    pump (50);
    shot ("sets-installed");
    click (170 - gui.side() / 2.0 + 456, 396 - 32);
    const auto answer = [&] (int button) {
        click (bx, row (1));
        auto* box = Component::getCurrentlyModalComponent();
        check (box != nullptr, "removing asks first");
        if (box == nullptr) std::cout << "     phase " << (int) d.getState (ids[1]).phase << ", row " << ed->onlineSets()[1].button << " / " << ed->onlineSets()[1].status << ", list " << (gui.setupShown() ? "open" : "closed") << std::endl;
        if (box != nullptr) box->exitModalState (button);
        pump (200);
    };
    const auto pack480 = visor::SetDownload::target (set (1));
    answer (0);
    check (pack480.existsAsFile() && sets.list().size() == 2, "Keep leaves the set alone");
    answer (1);
    check (! pack480.existsAsFile() && sets.list().size() == 1 && proc.getSetId() == "vapor960", "Remove takes it away, and the other set plays on");
    const auto rows = ed->onlineSets();
    check (rows[1].button == "DOWNLOAD" && rows[2].button == "REMOVE", "and it can be downloaded again");
    shot ("sets-removed");
    click (bx, row (0));
    until ("a damaged file is refused", [&] { return d.getState (ids[0]).phase == Phase::Failed; });
    check (! visor::SetDownload::target (set (0)).existsAsFile() && ! visor::SetDownload::unfinished (set (0)).existsAsFile(), "and removed");
    shot ("sets-failed");
    click (bx, row (0));
    until ("a missing file is reported", [&] { return d.getState (ids[0]).phase == Phase::Failed && d.getState (ids[0]).message.contains ("browser"); });
    settle (proc, 512, 48000.0);
    AudioBuffer<float> b (2, 512);
    MidiBuffer m;
    float loudest = 0;
    for (int i = 0; i < 100; ++i)
    {
        b.clear();
        if (i == 0) b.setSample (0, 0, 1.0f);
        proc.processBlock (b, m);
        if (i > 5) loudest = std::max (loudest, b.getMagnitude (0, 512));
    }
    check (loudest > 1e-5f, "the reverb sounds: " + String (loudest));
    return failures;
}

int online (const File& work, const String& id)
{
    int failures = 0;
    auto check = [&] (bool ok, const String& m) { std::cout << (ok ? "ok   " : "FAIL ") << m << std::endl; if (! ok) ++failures; };
    if (! visor::SetFiles::userFolder().isAChildOf (work)) { std::cout << "FAIL set XDG_DATA_HOME inside " << work.getFullPathName() << std::endl; return 1; }
    const auto kept = work.getChildFile ("online.json");
    kept.deleteFile();
    visor::SetCatalog catalog (kept);
    catalog.refresh();
    while (catalog.isBusy()) Thread::sleep (20);
    check (kept.existsAsFile(), "the public list is there");
    visor::SetFiles files;
    visor::SetDownload download (files);
    for (const auto& s : *catalog.list())
    {
        std::cout << "     " << s.name << ", " << s.programs << " programs, " << s.bytes << " bytes" << std::endl;
        if (s.id == id) download.start (s);
    }
    while (download.isBusy()) Thread::sleep (50);
    if (id.isEmpty()) return failures;
    const auto state = download.getState (id);
    visor::SetEntry entry;
    check (state.phase == visor::SetDownload::Phase::Done, id + " arrives and is whole " + state.message);
    check (files.find (id, entry) && entry.pack != File(), "and is in the set list");
    return failures;
}

int build (const File& data, const File& target)
{
    int failures = 0;
    auto check = [&] (bool ok, const String& m) { if (! ok) { ++failures; std::cout << "FAIL " << m << std::endl; } };
    String error;
    const auto lib = openFile (data, error);
    if (lib == nullptr) { std::cout << "FAIL " << error << std::endl; return 1; }
    const auto bank = std::const_pointer_cast<visor::VaporBank> (std::shared_ptr<const visor::VaporBank> (lib->getBank()));
    std::cout << lib->setName() << ": estimate " << visor::PackBuilder::bytesFor (*bank) << " bytes" << std::endl;
    if (target == File()) return 0;
    visor::PackBuilder builder;
    builder.start (bank, target);
    while (builder.isBusy()) Thread::sleep (100);
    check (builder.getPhase() == visor::PackBuilder::Phase::Done, "build: " + builder.getMessage());
    check (visor::VaporPack::check (target).isEmpty(), "the finished pack is intact");
    const auto alone = openFile (target, error);
    check (alone != nullptr, "the pack opens alone: " + error);
    if (alone == nullptr) return failures;
    std::cout << "pack " << target.getSize() << " bytes, " << alone->getPrograms().size() << " programs" << std::endl;
    check (alone->setId() == lib->setId() && alone->setName() == lib->setName(), "same set");
    check ((alone->getBank()->getInfo() != nullptr) == (lib->getBank()->getInfo() != nullptr), "description kept");
    for (const auto& p : alone->getPrograms())
    {
        if (p.index % 9 != 0) continue;
        const auto* q = lib->find (p.id);
        check (q != nullptr && p.name == q->name && p.category == q->category && p.number == q->number, "program " + p.id);
        if (q == nullptr) continue;
        const auto a = visor::loadProgram (*alone, p, 48000.0, error, false), b = visor::loadProgram (*lib, *q, 48000.0, error, false);
        check (a != nullptr && b != nullptr && std::abs (a->nativeRT - b->nativeRT) < 0.002f * b->nativeRT, "decay of " + p.name);
        check (std::abs (p.level->load() - q->level->load()) < 0.02f, "level of " + p.name);
    }
    return failures;
}

int pictures (const File& outDir, float scale)
{
    MessageManager::getInstance();
    visor::VisorProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    outDir.createDirectory();
    settle (proc, 512, 48000.0);
    std::unique_ptr<visor::VisorEditor> ed (dynamic_cast<visor::VisorEditor*> (proc.createEditor()));
    AudioBuffer<float> b (2, 512);
    MidiBuffer m;
    Random r (1);
    auto noise = [&] {
        for (int i = 0; i < 30; ++i)
        {
            for (int c = 0; c < 2; ++c) for (int s = 0; s < 512; ++s) b.setSample (c, s, 0.3f * (r.nextFloat() * 2.0f - 1.0f));
            proc.processBlock (b, m);
        }
    };
    auto shot = [&] (const String& name) {
        for (int i = 0; i < 3; ++i) { noise(); ed->tick(); }
        const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, scale);
        const auto file = outDir.getChildFile (name + ".png");
        file.deleteFile();
        FileOutputStream os (file);
        PNGImageFormat().writeImageToStream (img, os);
        std::cout << file.getFullPathName() << " " << img.getWidth() << "x" << img.getHeight() << std::endl;
    };
    auto click = [&] (double x, double y) {
        ambience::GuiInput in;
        const double k = scale * ed->getWidth() / (double) ed->getGui().designWidth();
        in.mouseX = (x + ed->getGui().side()) * k; in.mouseY = y * k;
        for (int i = 0; i < 3; ++i) { in.now = 100.0 + i * 0.05; in.left = i == 1; ed->getGui().update (in); }
        ed->tick();
    };
    auto choose = [&] (const String& id) { proc.selectSet (id); settle (proc, 512, 48000.0); MessageManager::getInstance()->runDispatchLoopUntil (50); settle (proc, 512, 48000.0); };
    shot ("first");
    if (proc.library()->empty()) { click (795, 364); shot ("empty"); return 0; }
    for (const auto& e : proc.getShared().getSets().list()) { choose (e.id); shot ("set-" + e.id); }
    choose ("vapor7");
    ed->setOption (ambience::GuiOptions::kLight, true);
    shot ("light");
    ed->setOption (ambience::GuiOptions::kLight, false);
    click (106, 390); shot ("advanced");
    click (930, 390); shot ("equaliser");
    click (530, 390);
    ed->fileDragEnter ({}, 0, 0); ed->getGui().update ({}); shot ("drop"); ed->fileDragExit ({}); ed->getGui().update ({});
    ed->getGui().openAbout(); shot ("about"); click (-100, 5);
    ed->getGui().openSetup(); shot ("setup"); click (-100, 5);
    click (-18, 100); shot ("folded"); std::cout << "folded: " << (int) ed->getGui().isFolded() << std::endl;
    click (-14, 100); shot ("unfolded");
    return 0;
}
}

int main (int argc, char* argv[])
{
    ScopedJuceInitialiser_GUI juce;
    StringArray args;
    for (int i = 1; i < argc; ++i) args.add (argv[i]);
    auto opt = [&] (const String& name, const String& def) {
        const int i = args.indexOf (name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : def;
    };
    const double rate = opt ("--rate", "48000").getDoubleValue();
    const String cmd = args.isEmpty() ? String ("help") : args[0];

    if (! StringArray { "motion", "gui", "site", "live", "pictures" }.contains (cmd)) visor::VisorProcessor::motionForChecks = false;
    if (cmd == "measure") return setcheck::measure (File (args[1]), opt ("--part", "0").getIntValue(), std::max (1, opt ("--parts", "1").getIntValue()));
    if (cmd == "files") return setcheck::files (File (args[1]), opt ("--pack", "").isNotEmpty() ? File (opt ("--pack", "")) : File(), File (opt ("--work", "")));
    if (cmd == "plain") return setcheck::plain (File (args[1]));
    if (cmd == "decays") return setcheck::decays (File (args[1]), File (opt ("--work", "")));
    if (cmd == "switching") return setcheck::switching (File (opt ("--work", "")));
    if (cmd == "cursor" && args.size() > 1) return cmdCursor (args[1]);
    if (cmd == "catalog") return setcheck::catalog (File (opt ("--work", "")));
    if (cmd == "online") return setcheck::online (File (opt ("--work", "")), opt ("--set", ""));
    if (cmd == "download") return setcheck::download (File (opt ("--out", "")));
    if (cmd == "empty") return setcheck::empty (File (opt ("--work", "")));
    if (cmd == "build") return setcheck::build (File (args[1]), opt ("--out", "").isNotEmpty() ? File (opt ("--out", "")) : File());
    if (cmd == "pictures") return setcheck::pictures (File::getCurrentWorkingDirectory().getChildFile (opt ("--out", "build/pictures")), opt ("--scale", "1").getFloatValue());
    if (cmd == "vst3") return cmdVst3 (opt ("--path", ""), rate, opt ("--block", "512").getIntValue());
    if (cmd == "surround") return cmdSurround (rate, opt ("--block", "512").getIntValue());
    if (cmd == "sursweep") return cmdSurAll (rate, opt ("--block", "512").getIntValue(), args.contains ("--quick"));
    if (cmd == "menu") return cmdMenu (File::getCurrentWorkingDirectory().getChildFile (opt ("--out", "build/menu")), rate, opt ("--block", "512").getIntValue());
    if (cmd == "weave") return cmdWeave();
    if (cmd == "eq") return cmdEq();
    if (cmd == "site") return cmdSite (File::getCurrentWorkingDirectory().getChildFile (opt ("--out", "build/site")), rate, opt ("--block", "512").getIntValue(), opt ("--scale", "1.5").getFloatValue());
    if (cmd == "motion") return cmdMotion (opt ("--block", "512").getIntValue());
    if (cmd == "live") return cmdLive (rate, opt ("--block", "512").getIntValue());
    if (cmd == "plugin") return cmdPlugin (rate, opt ("--block", "512").getIntValue());
    if (cmd == "blocks") return cmdBlocks (rate, opt ("--block", "512").getIntValue(), opt ("--seconds", "20").getDoubleValue());
    if (cmd == "gui") return cmdGui (File::getCurrentWorkingDirectory().getChildFile (opt ("--out", "build/gui")), rate, opt ("--block", "512").getIntValue(), opt ("--scale", "1").getFloatValue(), opt ("--theme", "violet") == "light", opt ("--colour", "-1").getIntValue());

    std::cout << "vaporvisor-dev empty --work folder | catalog, download (tools/download_check.py) | cursor window (tools/cursor_check.c) | files data --work folder [--pack file] | build data [--out pack] | plain data | measure data | pictures | plugin | gui | surround | sursweep | weave | eq | motion | blocks | vst3 --path file  [--block n] [--rate hz]"
              << std::endl;
    return cmd == "help" ? 0 : 1;
}
