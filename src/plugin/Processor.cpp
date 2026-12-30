// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later
// Processor adapted from Concert7 (pschopen, GPL-3.0-or-later)

#include "Processor.h"
#include "Editor.h"
#include <thread>

namespace visor
{
using namespace juce;
using namespace concert7;

namespace
{
// ---- controls against the preset's own settings

float polynomial (const float* c, int n, float x)
{
    float y = 0.0f;
    for (int i = n; --i >= 0;) y = y * x + c[i];
    return y;
}

bool hasVlfLayer (const PresetInfo& f) { return f.hasLowBand && f.vlfLayerDb > -90.0f; }

float vlfMeterShare (float shown, const PresetInfo& f)
{
    if (shown <= kVlfOffDb + 0.01f) return 0.0f;
    if (! hasVlfLayer (f)) return 1.0f;
    const double floorP = std::pow (10.0, f.vlfFloorDb / 10.0);
    const double layerP = std::pow (10.0, f.vlfLayerDb / 10.0) * std::pow (10.0, f.vlfSlope * shown / 10.0);
    return (float) std::sqrt (layerP / std::max (1e-12, floorP + layerP));
}

void applyNonlinLength (DesignParams& dp, const NonlinearShape& n, float shown, float factory, float nativeRT)
{
    const auto step = [] (float v) { return (float) (v < 1.0f ? 0 : jlimit (1, 10, (int) std::floor (v + 1e-3f))); };
    const float a = step (shown), b = step (factory);
    const auto plateau = [&n] (float x) { return std::min (polynomial (n.plateau, 4, x), n.plateauMax); };
    const auto tail = [&n] (float x) { return polynomial (n.tail, 5, x); };
    const auto level = [&n] (float x) { return x * polynomial (n.level, 5, x); };
    dp.nonlinPlateau = plateau (a); dp.nonlinTail = tail (a);
    dp.nonlinPlateauRef = plateau (b); dp.nonlinTailRef = tail (b);
    dp.nonlinLevelDb = level (a) - level (b);
    dp.decay = nativeRT;
    dp.lowMult = dp.highMult = 1.0f;
}

void applyRolloffLift (DesignParams& dp, float shownEr, float shownLate, const PresetInfo& f)
{
    if (f.erRolloffHz > 0.0f && shownEr > f.erRolloffHz * 1.001f)
    {
        dp.erLiftFromHz = f.erRolloffHz;
        dp.erLiftToHz = shownEr;
    }
    if (f.lateRolloffHz > 0.0f && shownLate > f.lateRolloffHz * 1.001f)
    {
        dp.lateLiftFromHz = f.lateRolloffHz;
        dp.lateLiftToHz = shownLate;
    }
}

float balanceDb (float level) { return level <= -20.0f ? kLevelOffDb : level; }

void toPresetRelative (DesignParams& dp, const Program& program, const SetInfo& set, float nativeRT)
{
    const auto& f = program.info;
    const float shown = dp.vlfDb, factory = f.vlfDb <= 0.0f ? f.vlfDb : 0.0f;
    const bool shownOff = shown <= kVlfOffDb + 0.01f, factoryOff = factory <= kVlfOffDb + 0.01f;
    if (hasVlfLayer (f))
    {
        const double floorP = std::pow (10.0, f.vlfFloorDb / 10.0), layerP = std::pow (10.0, f.vlfLayerDb / 10.0);
        const auto power = [&] (float v, bool off) { return floorP + (off ? 0.0 : layerP * std::pow (10.0, f.vlfSlope * v / 10.0)); };
        const double ratio = power (shown, shownOff) / std::max (1e-9, power (factory, factoryOff));
        dp.vlfTimed = true;
        dp.vlfCourse = ratio < 1.0 ? f.vlfCut : f.vlfBoost;
        dp.vlfDb = ratio < 1e-6 ? concert7::kVlfOffDb : jlimit (concert7::kVlfOffDb + 0.1f, 20.0f, (float) (10.0 * std::log10 (ratio)));
    }
    else
        dp.vlfDb = shownOff ? (factoryOff ? 0.0f : concert7::kVlfOffDb)
                            : jlimit (concert7::kVlfOffDb + 0.1f, 20.0f, shown - std::max (factory, kVlfOffDb));

    if (const float own = program.decay->load(); own > 0.0f && nativeRT > 0.0f)
    {
        dp.decay = jlimit (set.minDecay, set.maxDecay, dp.decay * nativeRT / own);
        dp.decayReference = own;
    }

    const auto level = [] (float at, float from) {
        if (at <= kLevelOffDb + 0.01f) return kLevelOffDb;
        return from <= -20.0f ? 0.0f : jlimit (kLevelOffDb + 0.1f, 24.0f, at - from);
    };
    dp.earlyDb = level (dp.earlyDb, program.levels[0]);
    dp.lateDb = level (dp.lateDb, program.levels[1]);

    if (f.predelayMs >= 0.0f)
    {
        const float d = dp.predelayMs - f.predelayMs;
        dp.predelayMs = std::max (0.0f, d);
        dp.lateOffsetMs = std::min (0.0f, d);
    }
    if (f.lowMult > 0.0f) dp.lowMult = jlimit (0.2f, 4.0f, dp.lowMult / f.lowMult);
    if (f.highMult > 0.0f) dp.highMult = jlimit (0.2f, 4.0f, dp.highMult / f.highMult);

    const auto rolloff = [] (float& at, float& from, float own) {
        if (own <= 0.0f) return;
        if (at >= own * 0.999f) { at = kRolloffBypassHz + 2000.0f; return; }
        from = own;
    };
    rolloff (dp.erRolloffHz, dp.erRolloffFromHz, f.erRolloffHz);
    rolloff (dp.lateRolloffHz, dp.lateRolloffFromHz, f.lateRolloffHz);
    dp.secondBank = f.secondBank;

    if (f.delayDb > concert7::kDelayOffDb + 0.01f && f.delayMs > 0.0f && dp.delayDb > concert7::kDelayOffDb + 0.01f
        && std::abs (dp.delayMs - f.delayMs) < 0.5f)
    {
        const double extra = std::pow (10.0, dp.delayDb / 10.0) - std::pow (10.0, f.delayDb / 10.0);
        dp.delayDb = extra > 1e-4 ? (float) (10.0 * std::log10 (extra)) : concert7::kDelayOffDb;
        if (dp.delayDb < concert7::kDelayOffDb + 0.1f) dp.delayDb = concert7::kDelayOffDb;
    }
}

std::vector<std::pair<const char*, float>> factoryValues (const Program& program, const SetInfo& set)
{
    const auto& f = program.info;
    std::vector<std::pair<const char*, float>> v {
        { ParamID::early, balanceDb (program.levels[0]) }, { ParamID::late, balanceDb (program.levels[1]) },
        { ParamID::delayLevel, f.delayDb > concert7::kDelayOffDb ? f.delayDb : concert7::kDelayOffDb } };
    if (const float own = program.decay->load(); own > 0.0f) v.push_back ({ ParamID::decay, own });
    if (f.pattern >= 0) v.push_back ({ ParamID::erPattern, (float) (f.pattern + 1) });
    if (f.predelayMs >= 0.0f) v.push_back ({ ParamID::predelay, f.predelayMs });
    if (f.vlfDb <= 0.0f) v.push_back ({ SkyID::vlfLevel, std::max (f.vlfDb, kVlfOffDb) });
    for (auto [id, value] : { std::pair { ParamID::lowMult, f.lowMult }, std::pair { ParamID::lowFreq, f.lowFreq },
                              std::pair { ParamID::highMult, f.highMult }, std::pair { ParamID::highFreq, f.highFreq },
                              std::pair { ParamID::erRolloff, f.erRolloffHz }, std::pair { ParamID::lateRolloff, f.lateRolloffHz },
                              std::pair { ParamID::delayTime, f.delayMs } })
        if (value > 0.0f) v.push_back ({ id, value });
    for (auto [id, value] : { std::pair { SkyID::motionSpin, set.motionSpin }, std::pair { SkyID::motionWander, set.motionWander },
                              std::pair { SkyID::motionDepth, set.motionDepth } })
        if (value >= 0.0f) v.push_back ({ id, value });
    return v;
}

void matchEarlyLevel (SourceIR& pattern, const SourceIR& own)
{
    auto energy = [] (const SourceIR& s) {
        double e = 0.0;
        for (const auto& c : s.earlyBlock) for (float v : c) e += (double) v * v;
        return e;
    };
    const double from = energy (pattern), to = energy (own);
    if (from <= 1e-30 || to <= 1e-30) return;
    const float gain = (float) std::sqrt (to / from);
    for (auto& c : pattern.earlyBlock) for (auto& v : c) v *= gain;
}
}


class VisorProcessor::Builder : public Thread
{
public:
    explicit Builder (VisorProcessor& p) : Thread ("VaporVisor IR builder"), owner (p), seen (p.shared->getSets().revision()) {}

    void run() override
    {
        while (! threadShouldExit())
        {
            wake.wait (40);
            if (threadShouldExit()) break;
            if (const int now = owner.shared->getSets().revision(); now != seen)
            {
                seen = now;
                owner.setsChanged = true;
                owner.triggerAsyncUpdate();
            }
            if (! owner.rebuildRequested.load() && owner.upgradePending.load()
                && Time::getMillisecondCounterHiRes() - owner.lastRequestMs.load() >= kSettleMs && owner.otherTakesReady())
                owner.rebuildRequested = true;
            if (owner.rebuildRequested.load())
            {
                owner.building = true;
                owner.rebuildRequested = false;
                owner.buildNow();
            }
            else if (std::unique_lock<std::mutex> lk (owner.buildMutex, std::try_to_lock); lk.owns_lock())
                for (auto& pl : owner.planes)
                    pl->engine.releaseRetired();
        }
    }

    void trigger() { wake.signal(); }

private:
    VisorProcessor& owner;
    int seen;
    WaitableEvent wake;
};

VisorProcessor::VisorProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", AudioChannelSet::stereo(), true)
                          .withOutput ("Output", AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "VaporVisor", createParameterLayout())
{
    for (auto* p : getParameters())
        if (auto* withId = dynamic_cast<AudioProcessorParameterWithID*> (p))
            apvts.addParameterListener (withId->paramID, this);

    if (const auto first = shared->getFirstSetId(); first.isNotEmpty())
        if (String error; const auto opened = shared->getSets().open (first, error))
            if (const auto* program = shared->startProgram (*opened))
            {
                held = opened;
                presetId = program->id;
                applyFactorySettings (*program, 0);
                syncProgramParameters();
            }
    if (shared->isWetByDefault())
        if (auto* mix = apvts.getParameter (ParamID::mix))
            mix->setValueNotifyingHost (1.0f);

    builder = std::make_unique<Builder> (*this);
    builder->startThread (Thread::Priority::normal);
}

VisorProcessor::~VisorProcessor()
{
    cancelPendingUpdate();
    abortBuild = true;
    builder->signalThreadShouldExit();
    builder->trigger();
    builder->stopThread (5000);
    vaporTakes.cancel();
    for (auto* p : getParameters())
        if (auto* withId = dynamic_cast<AudioProcessorParameterWithID*> (p))
            apvts.removeParameterListener (withId->paramID, this);
}

bool VisorProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    const auto in = layouts.getMainInputChannelSet();
    if (out == AudioChannelSet::stereo())
    {
        if (in != AudioChannelSet::stereo() && in != AudioChannelSet::mono()) return false;
    }
    else if (wrapperType == wrapperType_VST3 && channelCountOnly (out))
        return in == out || in == AudioChannelSet::mono() || in == AudioChannelSet::stereo();
    else if (! surroundOutputSupported (out) || ! surroundInputFits (in, out))
        return false;
    return true;
}

WetStreams VisorProcessor::Plane::streams()
{
    WetStreams s;
    s.ch = { wet.getWritePointer (0), wet.getWritePointer (1), wetLate.getWritePointer (0), wetLate.getWritePointer (1),
             wetLate.getWritePointer (2), wetLate.getWritePointer (3) };
    return s;
}

void VisorProcessor::configurePlanes (int block, int convBlock, int chunk, bool half)
{
    const auto in = getBus (true, 0) != nullptr && getBus (true, 0)->isEnabled() ? getBus (true, 0)->getCurrentLayout() : AudioChannelSet::stereo();
    const auto out = getBus (false, 0) != nullptr ? getBus (false, 0)->getCurrentLayout() : AudioChannelSet::stereo();
    lay = makeSurroundLayout (in.size() > 0 ? in : AudioChannelSet::stereo(), out.size() >= 2 ? out : AudioChannelSet::stereo());
    const int np = (int) lay.planes.size();
    if ((int) planes.size() != np)
    {
        planes.clear();
        for (int p = 0; p < np; ++p) planes.push_back (std::make_unique<Plane>());
    }
    const auto settings = readPostSettings();
    const double fs = currentSampleRate.load();
    const int delaySize = (int) std::ceil (0.05 * fs) + 2;
    for (int p = 0; p < np; ++p)
    {
        auto& pl = *planes[(size_t) p];
        pl.engine.prepare (convolutionRate.load(), convBlock, chunk > 0 ? (half ? chunk / 2 : chunk) : 0);
        pl.post.prepare (fs, p);
        pl.post.reset (settings);
        pl.motion.prepare (fs, p, lay.planes[(size_t) p].mono());
        pl.wet.setSize (2, block);
        pl.wetLate.setSize (4, block);
        pl.send.setSize (2, block);
        pl.delayed.setSize (2, lay.surround ? delaySize : 1);
        pl.delayed.clear();
        pl.delayPos = 0;
        pl.halfSend.setSize (2, convBlock);
        pl.halfWet.setSize (2 * WetStreams::kNumStreams, convBlock);
        for (auto& d : pl.decimators) d.reset();
        for (auto& i : pl.interpolators) i.reset();
        pl.chunkIn.setSize (2, std::max (1, chunk));
        pl.chunkOut.setSize (2 * WetStreams::kNumStreams, std::max (1, chunk));
        pl.chunkIn.clear();
        pl.chunkOut.clear();
        pl.silentSamples = 0;
        pl.derivedFrom.reset();
        pl.derived.reset();
        const int row = planeRow (lay, p, param (SurID::flip) > 0.5f);
        const float t = param (SurID::trim[row]);
        pl.trim = t <= kTrimOffDb + 0.01f ? 0.0 : Decibels::decibelsToGain ((double) t);
        pl.width = param (SurID::width[row]) * 0.01;
    }
    int size = 1;
    while (size < (int) std::ceil (0.1 * fs) + 2) size <<= 1;
    histMask = size - 1;
    hist.assign (lay.surround ? (size_t) np * 2 : 0, std::vector<float> ((size_t) size, 0.0f));
    histPos = 0;
    edgeMode = edgeFlags = -1;
    inBuf.setSize (std::max (1, lay.numIn), block);
    dryOut.setSize (lay.numOut, block);
    wetSum.setSize (lay.numOut, block);
    keyBuf.setSize (1, block);
    duckGain.setSize (1, block);
    delayLine.setSize (std::max (1, lay.numIn) + lay.numOut + 2 + 2 * np, std::max (1, chunk));
    delayLine.clear();
    capacity = block;
    outputChannels = lay.numOut;
    unsigned mask = 0;
    if (lay.surround)
        for (int p = 0; p < np; ++p) mask |= 1u << planeRow (lay, p, param (SurID::flip) > 0.5f);
    rowMask = (int) mask;
}

void VisorProcessor::ensureCapacity (int n)
{
    if (n <= capacity) return;
    for (auto& pl : planes)
    {
        pl->wet.setSize (2, n, false, false, true);
        pl->wetLate.setSize (4, n, false, false, true);
        pl->send.setSize (2, n, false, false, true);
        if (! lowCpuActive.load())
        {
            pl->halfSend.setSize (2, n / 2 + 2, false, false, true);
            pl->halfWet.setSize (2 * WetStreams::kNumStreams, n / 2 + 2, false, false, true);
        }
    }
    inBuf.setSize (inBuf.getNumChannels(), n, false, false, true);
    dryOut.setSize (dryOut.getNumChannels(), n, false, false, true);
    wetSum.setSize (wetSum.getNumChannels(), n, false, false, true);
    keyBuf.setSize (1, n, false, false, true);
    duckGain.setSize (1, n, false, false, true);
    capacity = n;
}

void VisorProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    abortBuild = true;
    const int chunk = lowCpu.load() ? kLowCpuBlock : largeBlock.load();
    const bool chunked = chunk > 0;
    const bool half = underSampling.load() && sampleRate >= 88200.0;
    {
        std::lock_guard<std::mutex> lk (buildMutex);
        abortBuild = false;
        prepared = false;

        hostBlockSize = std::max (16, samplesPerBlock);
        const int block = hostBlockSize;
        const int convolved = chunked ? chunk : block;
        const int convBlock = half ? convolved / 2 + 2 : convolved;
        currentSampleRate = sampleRate;
        convolutionRate = half ? sampleRate * 0.5 : sampleRate;
        lowCpuActive = chunked;
        chunkSize = chunk;
        underSamplingActive = half;
        ducker.prepare (sampleRate);
        configurePlanes (block, convBlock, chunk, half);
        chunkPos = 0;
        convolutionPaused = false;
        dryGainSmooth.reset (sampleRate, 0.03);
        wetGainSmooth.reset (sampleRate, 0.03);
        gainSmooth.reset (sampleRate, 0.03);
        const double m = param (ParamID::mix) * 0.01;
        dryGainSmooth.setCurrentAndTargetValue ((float) mixDry (m));
        wetGainSmooth.setCurrentAndTargetValue ((float) mixWet (m));
        gainSmooth.setCurrentAndTargetValue (Decibels::decibelsToGain (param (ParamID::gain)));
        lastBuiltRate = 0.0;
        recentBuilds.clear();
        prepared = true;
    }

    lastRequestMs = Time::getMillisecondCounterHiRes();
    rebuildRequested = true;
    builder->trigger();
    setLatencySamples (chunk);
}

void VisorProcessor::setLowCpu (bool on)
{
    if (lowCpu.exchange (on) == on) return;
    modesChanged = true;
    triggerAsyncUpdate();
    requestRebuild();
}

void VisorProcessor::setLargeBlock (int samples)
{
    samples = std::max (0, samples);
    if (largeBlock.exchange (samples) == samples) return;
    modesChanged = true;
    triggerAsyncUpdate();
}

void VisorProcessor::setWeaveForChecks (bool on)
{
    if (weaveAllowed.exchange (on) != on)
        requestRebuild();
}

void VisorProcessor::setUnderSampling (bool on)
{
    if (underSampling.exchange (on) == on) return;
    modesChanged = true;
    triggerAsyncUpdate();
}

double VisorProcessor::getTailLengthSeconds() const
{
    double extra = 0.0;
    if (lay.surround) extra += 0.15;
    if (motionDepth() > 0.0f) extra += 0.3;
    const double latency = chunkSize.load() / std::max (1.0, currentSampleRate.load());
    if (auto ir = getCurrentIR())
        return ir->length() / std::max (1.0, ir->sampleRate) + extra + latency;
    return 2.0 + extra + latency;
}

void VisorProcessor::convolve (Plane& pl, const float* inL, const float* inR, const WetStreams& out, int n, bool crossfeed)
{
    const auto range = FloatVectorOperations::findMinAndMax (inL, n).getUnionWith (FloatVectorOperations::findMinAndMax (inR, n));
    pl.silentSamples = std::max (-range.getStart(), range.getEnd()) < kSilence ? pl.silentSamples + n : 0;

    WetStreams target = out;
    const float* l = inL;
    const float* r = inR;
    int len = n;
    if (underSamplingActive.load())
    {
        float* halfL = pl.halfSend.getWritePointer (0);
        float* halfR = pl.halfSend.getWritePointer (1);
        len = pl.decimators[0].process (inL, halfL, n);
        pl.decimators[1].process (inR, halfR, n);
        for (size_t i = 0; i < target.ch.size(); ++i)
            target.ch[i] = pl.halfWet.getWritePointer ((int) i);
        l = halfL;
        r = halfR;
    }

    if (pl.silentSamples > silenceLimit.load (std::memory_order_relaxed) && pl.engine.skipSilence (len))
    {
        for (auto* ch : target.ch)
            FloatVectorOperations::clear (ch, len);
        if (&pl == planes.front().get()) convolutionPaused = true;
    }
    else
    {
        if (&pl == planes.front().get()) convolutionPaused = false;
        const bool fast = weaveFast.load (std::memory_order_relaxed);
        pl.engine.process (l, r, target, len, crossfeed, 0.0,
                           WeaveControl { fast ? WeaveControl::fastRate (getSampleRate()) : 1.0, fast });
    }

    if (underSamplingActive.load())
        for (size_t i = 0; i < target.ch.size(); ++i)
            pl.interpolators[i].process (target.ch[i], out.ch[i], n);
}

void VisorProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer&)
{
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n == 0) return;

    auto mainIn = getBusBuffer (buffer, true, 0);
    auto mainOut = getBusBuffer (buffer, false, 0);
    if (! prepared || buffer.getNumChannels() < std::max (getTotalNumInputChannels(), getTotalNumOutputChannels())
        || mainOut.getNumChannels() < 2 || planes.empty())
        return;
    if (mainOut.getNumChannels() != lay.numOut)
    {
        mainOut.clear();
        return;
    }

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (pos->getIsPlaying())
                shared->getPackBuilder().setPlaying();
            if (auto hostBpm = pos->getBpm())
                if (*hostBpm > 1.0 && std::abs (*hostBpm - bpm.load()) > 0.01)
                {
                    bpm = *hostBpm;
                    if (param (ParamID::predelaySync) > 0.5f || param (ParamID::delaySync) > 0.5f)
                        rebuildRequested = true;
                }
        }

    if (isNonRealtime())
    {
        auto handedOver = [this] {
            for (auto& pl : planes)
                if (! pl->engine.hasHandover()) return false;
            return true;
        };
        for (int guard = 0; guard < 5000 && (rebuildRequested.load() || building.load()) && ! handedOver(); ++guard)
        {
            builder->trigger();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        auto fading = [this] {
            for (auto& pl : planes)
                if (pl->engine.isFading()) return true;
            return false;
        };
        for (int guard = 0; guard < 300000 && interimBuild.load() && ! fading(); ++guard)
        {
            builder->trigger();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    }

    ensureCapacity (n);
    const int np = (int) planes.size();
    const int numIn = mainIn.getNumChannels();
    const int inCh = inBuf.getNumChannels();
    for (int c = 0; c < inCh; ++c)
    {
        if (c < numIn) FloatVectorOperations::copy (inBuf.getWritePointer (c), mainIn.getReadPointer (c), n);
        else if (c > 0 && numIn == 1 && ! lay.surround) FloatVectorOperations::copy (inBuf.getWritePointer (c), mainIn.getReadPointer (0), n);
        else FloatVectorOperations::clear (inBuf.getWritePointer (c), n);
    }
    const bool flip = param (SurID::flip) > 0.5f;
    const bool hard = param (SurID::hardCentre) > 0.5f;
    const bool hasCentre = lay.centreOut >= 0;
    const float phantom = lay.surround ? 0.70710678f : 1.0f;

    for (int c = 0; c < lay.numOut; ++c)
    {
        float* d = dryOut.getWritePointer (c);
        const int from = lay.dryFrom[(size_t) c];
        if (lay.surround && lay.monoIn && (c == lay.centreOut || c == lay.leftOut || c == lay.rightOut))
        {
            const float g = c == lay.centreOut ? (hard ? 1.0f : 0.0f) : ((hasCentre && hard) ? 0.0f : phantom);
            FloatVectorOperations::copyWithMultiply (d, inBuf.getReadPointer (0), g, n);
        }
        else if (from >= 0 && from < inCh) FloatVectorOperations::copy (d, inBuf.getReadPointer (from), n);
        else FloatVectorOperations::clear (d, n);
    }
    if (lay.surround)
    {
        for (int c = 0; c < numIn; ++c)
        {
            inMeterL.push (inBuf.getReadPointer (c), n);
            const int r = inputRow (lay, c, flip);
            if (r >= 0) inRowMeter[(size_t) r].push (inBuf.getReadPointer (c), n);
        }
    }
    else
    {
        inMeterL.push (dryOut.getReadPointer (0), n);
        inMeterR.push (dryOut.getReadPointer (1), n);
    }

    for (int p = 0; p < np; ++p)
    {
        const auto& P = lay.planes[(size_t) p];
        auto& pl = *planes[(size_t) p];
        float* a = pl.send.getWritePointer (0);
        float* b = pl.send.getWritePointer (1);
        if (lay.surround && lay.monoIn)
        {
            const float g = P.centre ? ((hasCentre && hard) ? 1.0f : 0.0f) : (P.front ? ((hasCentre && hard) ? 0.0f : phantom) : 0.0f);
            FloatVectorOperations::copyWithMultiply (a, inBuf.getReadPointer (0), g, n);
            FloatVectorOperations::copy (b, a, n);
            continue;
        }
        if (P.inA >= 0 && P.inA < inCh) FloatVectorOperations::copy (a, inBuf.getReadPointer (P.inA), n);
        else FloatVectorOperations::clear (a, n);
        if (P.mono()) FloatVectorOperations::copy (b, a, n);
        else if (P.inB >= 0 && P.inB < inCh) FloatVectorOperations::copy (b, inBuf.getReadPointer (P.inB), n);
        else FloatVectorOperations::copy (b, a, n);
    }

    const int mode = jlimit (0, kNumSurroundModes - 1, roundToInt (param (SurID::mode)));
    if (lay.surround)
    {
        const bool toCentre = param (SurID::toCentre) > 0.5f;
        const int flags = (toCentre ? 1 : 0) | (flip ? 2 : 0);
        if (mode != edgeMode || flags != edgeFlags)
        {
            edges = surroundEdges (lay, mode, toCentre, flip);
            edgeMode = mode;
            edgeFlags = flags;
        }
        const float xdb = param (SurID::xfeed);
        const float xg = xdb <= kXfeedOffDb + 0.05f ? 0.0f : Decibels::decibelsToGain (xdb);
        const int xd = std::min (histMask - 1, (int) std::lround (param (SurID::xdelay) * 0.001 * currentSampleRate.load()));
        const int slots = np * 2;
        float sum[64];
        for (int k = 0; k < n; ++k)
        {
            for (int p = 0; p < np; ++p)
            {
                hist[(size_t) p * 2][(size_t) histPos] = planes[(size_t) p]->send.getSample (0, k);
                hist[(size_t) p * 2 + 1][(size_t) histPos] = planes[(size_t) p]->send.getSample (1, k);
            }
            if (xg > 0.0f && ! edges.empty())
            {
                for (int s2 = 0; s2 < slots && s2 < 64; ++s2) sum[s2] = 0.0f;
                const int at = (histPos - xd) & histMask;
                for (const auto& e : edges)
                    sum[e.dst] += (float) e.gain * hist[(size_t) e.src][(size_t) at];
                for (int p = 0; p < np; ++p)
                {
                    auto& snd = planes[(size_t) p]->send;
                    if (lay.planes[(size_t) p].mono())
                    {
                        const float v = snd.getSample (0, k) + xg * sum[p * 2];
                        snd.setSample (0, k, v);
                        snd.setSample (1, k, v);
                    }
                    else
                    {
                        snd.setSample (0, k, snd.getSample (0, k) + xg * sum[p * 2]);
                        snd.setSample (1, k, snd.getSample (1, k) + xg * sum[p * 2 + 1]);
                    }
                }
            }
            histPos = (histPos + 1) & histMask;
        }
    }

    const bool crossfeed = ! lay.surround || surroundPlaneCrossfeed (mode);
    auto sidechain = getBusCount (true) > 1 ? getBusBuffer (buffer, true, 1) : AudioBuffer<float>();
    if (lowCpuActive.load())
    {
        const int chunk = chunkSize.load();
        std::vector<float*> delayed;
        for (int c = 0; c < inCh; ++c) delayed.push_back (inBuf.getWritePointer (c));
        for (int c = 0; c < lay.numOut; ++c) delayed.push_back (dryOut.getWritePointer (c));
        delayed.push_back (sidechain.getNumChannels() > 0 ? sidechain.getWritePointer (0) : nullptr);
        delayed.push_back (sidechain.getNumChannels() > 1 ? sidechain.getWritePointer (1) : nullptr);
        for (auto& pl : planes)
        {
            delayed.push_back (pl->send.getWritePointer (0));
            delayed.push_back (pl->send.getWritePointer (1));
        }
        for (int done = 0; done < n;)
        {
            const int len = std::min (n - done, chunk - chunkPos);
            for (auto& pl : planes)
            {
                pl->chunkIn.copyFrom (0, chunkPos, pl->send.getReadPointer (0) + done, len);
                pl->chunkIn.copyFrom (1, chunkPos, pl->send.getReadPointer (1) + done, len);
                const auto streams = pl->streams();
                for (size_t i = 0; i < streams.ch.size(); ++i)
                    FloatVectorOperations::copy (streams.ch[i] + done, pl->chunkOut.getReadPointer ((int) i, chunkPos), len);
            }
            for (size_t ch = 0; ch < delayed.size(); ++ch)
                if (delayed[ch] != nullptr)
                    std::swap_ranges (delayed[ch] + done, delayed[ch] + done + len, delayLine.getWritePointer ((int) ch, chunkPos));
            chunkPos += len;
            done += len;
            if (chunkPos == chunk)
            {
                for (auto& pl : planes)
                {
                    WetStreams out;
                    for (size_t i = 0; i < out.ch.size(); ++i)
                        out.ch[i] = pl->chunkOut.getWritePointer ((int) i);
                    convolve (*pl, pl->chunkIn.getReadPointer (0), pl->chunkIn.getReadPointer (1), out, chunk, crossfeed);
                }
                chunkPos = 0;
            }
        }
    }
    else
    {
        for (auto& pl : planes)
            convolve (*pl, pl->send.getReadPointer (0), pl->send.getReadPointer (1), pl->streams(), n, crossfeed);
    }

    const float* keyL = inBuf.getReadPointer (0);
    const float* keyR = inBuf.getReadPointer (std::min (1, inCh - 1));
    if (lay.surround && inCh > 1)
    {
        float* key = keyBuf.getWritePointer (0);
        for (int k = 0; k < n; ++k)
        {
            float m = 0.0f;
            for (int c = 0; c < inCh; ++c) m += inBuf.getSample (c, k);
            key[k] = m / (float) std::max (1, inCh);
        }
        keyL = keyR = key;
    }
    if (param (ParamID::duckSidechain) > 0.5f && sidechain.getNumChannels() > 0)
    {
        keyL = sidechain.getReadPointer (0);
        keyR = sidechain.getReadPointer (std::min (1, sidechain.getNumChannels() - 1));
    }
    const bool duckLate = (DuckMode) roundToInt (param (SkyID::duckMode)) == DuckMode::Late;
    float* g = duckGain.getWritePointer (0);
    const bool ducking = ducker.gains (keyL, keyR, g, n, readDuckSettings());

    const auto settings = readPostSettings();
    const auto motion = readMotionSettings();
    float vlfPeak = 0.0f;
    for (int p = 0; p < np; ++p)
    {
        auto& pl = *planes[(size_t) p];
        const auto streams = pl.streams();
        float* wetL = streams.l (0);
        float* wetR = streams.r (0);
        pl.motion.process (streams.l (1), streams.r (1), n, motion);
        if (ducking)
            for (int s = duckLate ? 1 : 0; s < WetStreams::kNumStreams; ++s)
            {
                FloatVectorOperations::multiply (streams.l (s), g, n);
                FloatVectorOperations::multiply (streams.r (s), g, n);
            }
        earlyMeter.push (wetL, n);
        earlyMeter.push (wetR, n);
        lateMeter.push (streams.l (1), n);
        lateMeter.push (streams.r (1), n);
        for (int s = 1; s < WetStreams::kNumStreams; ++s)
        {
            FloatVectorOperations::add (wetL, streams.l (s), n);
            FloatVectorOperations::add (wetR, streams.r (s), n);
        }
        pl.post.process (wetL, wetR, pl.send.getReadPointer (0), pl.send.getReadPointer (1), n, settings, ducking ? g : nullptr);
        vlfPeak = std::max (vlfPeak, pl.post.takeVlfPeak());
    }
    vlfPeak *= vlfShare.load (std::memory_order_relaxed);
    vlfMeter.push (&vlfPeak, 1);

    const double mixPos = param (ParamID::mix) * 0.01;
    dryGainSmooth.setTargetValue ((float) mixDry (mixPos));
    wetGainSmooth.setTargetValue (silenced.load() ? 0.0f : (float) mixWet (mixPos));
    gainSmooth.setTargetValue (Decibels::decibelsToGain (param (ParamID::gain)));

    const int numOut = lay.numOut;
    const float* wetCh[64] = {};
    if (lay.surround)
    {
        wetSum.clear (0, n);
        const double fs = currentSampleRate.load();
        const double alpha = 1.0 - std::exp (-1.0 / (0.01 * fs));
        for (int p = 0; p < np; ++p)
        {
            const auto& P = lay.planes[(size_t) p];
            auto& pl = *planes[(size_t) p];
            const int row = planeRow (lay, p, flip);
            const float t = param (SurID::trim[row]);
            const double trimT = t <= kTrimOffDb + 0.01f ? 0.0 : Decibels::decibelsToGain ((double) t);
            const double widthT = param (SurID::width[row]) * 0.01;
            const int dsz = pl.delayed.getNumSamples();
            const int ds = std::min (dsz - 1, (int) std::lround (param (SurID::delay[row]) * 0.001 * fs));
            const float* l = pl.wet.getReadPointer (0);
            const float* r = pl.wet.getReadPointer (1);
            float* oa = wetSum.getWritePointer (P.outA);
            float* ob = P.mono() ? nullptr : wetSum.getWritePointer (P.outB);
            float* da = pl.delayed.getWritePointer (0);
            float* db = pl.delayed.getWritePointer (1);
            for (int k = 0; k < n; ++k)
            {
                pl.trim += alpha * (trimT - pl.trim);
                pl.width += alpha * (widthT - pl.width);
                double x, y;
                if (ob != nullptr)
                {
                    const double m = 0.5 * (l[k] + r[k]), sd = 0.5 * (l[k] - r[k]) * pl.width;
                    x = pl.trim * (m + sd);
                    y = pl.trim * (m - sd);
                }
                else
                {
                    x = pl.trim * 0.5 * (l[k] + r[k]);
                    y = 0.0;
                }
                da[pl.delayPos] = (float) x;
                db[pl.delayPos] = (float) y;
                int rp = pl.delayPos - ds;
                if (rp < 0) rp += dsz;
                oa[k] += da[rp];
                if (ob != nullptr) ob[k] += db[rp];
                pl.delayPos = pl.delayPos + 1 == dsz ? 0 : pl.delayPos + 1;
            }
        }
        for (int c = 0; c < numOut && c < 64; ++c) wetCh[c] = wetSum.getReadPointer (c);
    }
    else
    {
        wetCh[0] = planes.front()->wet.getReadPointer (0);
        wetCh[1] = planes.front()->wet.getReadPointer (1);
    }

    float* outCh[64] = {};
    const float* dryCh[64] = {};
    for (int c = 0; c < numOut && c < 64; ++c)
    {
        outCh[c] = mainOut.getWritePointer (c);
        dryCh[c] = dryOut.getReadPointer (c);
    }
    const int lfe = lay.lfeOut;
    for (int i = 0; i < n; ++i)
    {
        const float a = dryGainSmooth.getNextValue();
        const float b = wetGainSmooth.getNextValue();
        const float gg = gainSmooth.getNextValue();
        for (int c = 0; c < numOut && c < 64; ++c)
            outCh[c][i] = c == lfe ? dryCh[c][i] : (dryCh[c][i] * a + wetCh[c][i] * b) * gg;
    }
    if (lay.surround)
    {
        for (int c = 0; c < numOut; ++c)
        {
            outMeterL.push (outCh[c], n);
            const int r = outputRow (lay, c, flip);
            if (r >= 0) outRowMeter[(size_t) r].push (outCh[c], n);
        }
        unsigned mask = 0;
        for (int p = 0; p < np; ++p) mask |= 1u << planeRow (lay, p, flip);
        rowMask = (int) mask;
    }
    else
    {
        outMeterL.push (outCh[0], n);
        outMeterR.push (outCh[1], n);
    }
}

PostSettings VisorProcessor::readPostSettings() const
{
    PostSettings s;
    s.vlfOn = false;
    s.vlfTime = getVlfTime();
    s.predelayMs = getEffectivePredelayMs();
    s.eqOn = param (SkyID::eqOn) > 0.5f;
    s.stageOn = { param (SkyID::eqLoCutOn) > 0.5f, param (SkyID::eqLowOn) > 0.5f, param (SkyID::eqMidOn) > 0.5f,
                  param (SkyID::eqHighOn) > 0.5f, param (SkyID::eqHiCutOn) > 0.5f };
    s.stageType = { kFiltHighpass, param (SkyID::eqLowShelf) > 0.5f ? kFiltLowShelf : kFiltPeak, kFiltPeak,
                    param (SkyID::eqHighShelf) > 0.5f ? kFiltHighShelf : kFiltPeak, kFiltLowpass };
    s.stageHz = { param (SkyID::eqLoCutFreq), param (SkyID::eqLowFreq), param (SkyID::eqMidFreq),
                  param (SkyID::eqHighFreq), param (SkyID::eqHiCutFreq) };
    s.stageQ = { 0.5, param (SkyID::eqLowQ), param (SkyID::eqMidQ), param (SkyID::eqHighQ), 0.7071067811865476 };
    s.stageDb = { 0.0, param (SkyID::eqLowGain), param (SkyID::eqMidGain), param (SkyID::eqHighGain), 0.0 };
    return s;
}

float VisorProcessor::getEffectivePredelayMs() const
{
    if (param (ParamID::predelaySync) > 0.5f)
    {
        const int note = jlimit (0, kNumNoteValues - 1, roundToInt (param (ParamID::predelayNote)));
        return (float) jlimit (0.0, 2000.0, kNoteValues[note].quarters * 60000.0 / std::max (20.0, bpm.load()));
    }
    return param (ParamID::predelay);
}

float VisorProcessor::getEffectiveDelayMs() const
{
    if (param (ParamID::delaySync) > 0.5f)
    {
        const int note = jlimit (0, kNumNoteValues - 1, roundToInt (param (ParamID::delayNote)));
        return (float) jlimit (20.0, 2000.0, kNoteValues[note].quarters * 60000.0 / std::max (20.0, bpm.load()));
    }
    return param (ParamID::delayTime);
}

float VisorProcessor::getVlfTime() const
{
    return 3.0f * std::sqrt (param (ParamID::decay) * 0.5f);
}

DesignParams VisorProcessor::readDesignParams() const
{
    DesignParams d;
    d.decay = param (ParamID::decay);
    d.predelayMs = getEffectivePredelayMs();
    d.earlyDb = param (ParamID::early);
    d.lateDb = param (ParamID::late);
    d.vlfDb = param (SkyID::vlfLevel);
    d.erRolloffHz = param (ParamID::erRolloff);
    d.lateRolloffHz = param (ParamID::lateRolloff);
    d.delayMs = getEffectiveDelayMs();
    d.delayDb = param (ParamID::delayLevel);
    d.lowFreq = param (ParamID::lowFreq);
    d.lowMult = param (ParamID::lowMult);
    d.highFreq = param (ParamID::highFreq);
    d.highMult = param (ParamID::highMult);
    d.splitLate = lateSplitWanted();
    d.strandCount = weaveAllowed.load() && ! lowCpu.load() ? WeaveClock::kTails - 1 : 0;
    return d;
}

bool VisorProcessor::lateDuckActive() const
{
    return (DuckMode) roundToInt (param (SkyID::duckMode)) == DuckMode::Late && param (SkyID::duckOn) > 0.5f;
}

bool VisorProcessor::lateSplitWanted() const
{
    return lateDuckActive() || motionDepth() > 0.0f || metersShown.load() > 0;
}

void VisorProcessor::updateLateLayout()
{
    const int split = lateSplitWanted() ? 1 : 0;
    if (requestedLateSplit.exchange (split) == split) return;
    rebuildRequested = true;
    if (builder != nullptr)
        builder->trigger();
}

void VisorProcessor::setMetersShown (bool shown)
{
    metersShown += shown ? 1 : -1;
    updateLateLayout();
}

MotionSettings VisorProcessor::readMotionSettings() const
{
    MotionSettings m;
    m.spinHz = param (SkyID::motionSpin);
    m.wanderMs = param (SkyID::motionWander);
    m.depth = motionDepth();
    return m;
}

DuckSettings VisorProcessor::readDuckSettings() const
{
    DuckSettings d;
    d.on = param (SkyID::duckOn) > 0.5f;
    d.thresholdDb = param (ParamID::duckThreshold);
    d.ratio = param (SkyID::duckRatio);
    d.attackMs = kDuckAttackMs[jlimit (0, (int) std::size (kDuckAttackMs) - 1, roundToInt (param (SkyID::duckAttack)))];
    d.releaseMs = param (ParamID::duckRelease);
    d.trimDb = param (SkyID::duckTrim);
    return d;
}

void VisorProcessor::requestRebuild()
{
    lastRequestMs = Time::getMillisecondCounterHiRes();
    rebuildRequested = true;
    if (builder != nullptr)
        builder->trigger();
}

bool VisorProcessor::loadPlanes (const std::shared_ptr<const BuiltIR>& built)
{
    const double start = Time::getMillisecondCounterHiRes();
    auto abort = [this, start] {
        return abortBuild.load() || builder->threadShouldExit()
            || (rebuildRequested.load() && Time::getMillisecondCounterHiRes() - start > kStalledMs);
    };
    const int np = (int) planes.size();
    if (np == 1)
        return planes.front()->engine.loadIR (built, abort);
    std::vector<std::thread> jobs;
    std::atomic<bool> ok { true };
    for (int p = 0; p < np; ++p)
        jobs.emplace_back ([this, p, &built, &abort, &ok] {
            auto& pl = *planes[(size_t) p];
            const auto& P = lay.planes[(size_t) p];
            std::shared_ptr<const BuiltIR> ir = built;
            if (p > 0)
            {
                if (pl.derivedFrom != built || pl.derived == nullptr)
                {
                    auto d = decorrelateIR (*built, 0x5eed0000LL + 7919LL * p);
                    pl.derived = P.mono() ? monoIR (*d) : std::shared_ptr<const BuiltIR> (d);
                    pl.derivedFrom = built;
                }
                ir = pl.derived;
            }
            else if (P.mono())
                ir = monoIR (*built);
            if (! pl.engine.loadIR (ir, abort)) ok = false;
        });
    for (auto& j : jobs) j.join();
    return ok.load();
}

void VisorProcessor::startTakes (const Library& from, const Program& program)
{
    vaporTakes.start (program.bank, program.index, from.set().referenceRate, program.levels, source);
}

bool VisorProcessor::otherTakesReady()
{
    std::unique_lock<std::mutex> lk (buildMutex, std::try_to_lock);
    if (! lk.owns_lock()) return false;
    if (sourceProgram == nullptr || source == nullptr || source->takesLoaded) return true;
    if (! vaporTakes.isFor (source.get()))
        startTakes (*sourceLibrary, *sourceProgram);
    return vaporTakes.finished();
}

void VisorProcessor::buildNow()
{
    std::lock_guard<std::mutex> lk (buildMutex);
    if (! prepared) return;

    building = true;
    struct Reset { std::atomic<bool>& b; ~Reset() { b = false; } } reset { building };

    const double sr = convolutionRate.load();
    auto setStatusMessage = [this] (const String& m, bool loading) {
        { const ScopedLock sl (statusLock); status.message = m; status.loading = loading; }
        triggerAsyncUpdate();
    };

    String id;
    std::shared_ptr<const Library> lib;
    {
        const ScopedLock sl (statusLock);
        id = presetId;
        lib = held;
    }
    const auto* program = lib != nullptr ? lib->find (id) : nullptr;
    silenced = program == nullptr;
    if (program == nullptr)
    {
        interimBuild = false;
        upgradePending = false;
        loadingIRs = false;
        setStatusMessage ({}, false);
        return;
    }
    const String sourceId = program->sourceId;
    const StopCheck stop = [&] {
        return abortBuild.load() || builder->threadShouldExit() || getPresetId() != id;
    };

    auto dp = readDesignParams();
    const bool weaving = dp.strandCount > 0;
    auto matches = [&] (const std::shared_ptr<SourceIR>& s) {
        return s != nullptr && s->presetId == sourceId && std::abs (s->sampleRate - sr) < 0.5;
    };
    if (vaporTakes.isFor (source.get()) && ! (weaving && matches (source)))
        vaporTakes.cancel();
    bool takesMissing = false;
    if (weaving)
    {
        auto full = [&] (const std::shared_ptr<SourceIR>& s) { return matches (s) && s->takesLoaded; };
        takesMissing = ! full (source) && std::none_of (recentSources.begin(), recentSources.end(), full)
                       && ! (matches (source) && vaporTakes.isFor (source.get()) && vaporTakes.finished());
    }
    const bool quick = weaving && ! isNonRealtime()
                       && (takesMissing || Time::getMillisecondCounterHiRes() - lastRequestMs.load() < kSettleMs + 40.0);
    if (quick || takesMissing || ! matches (source)) interimBuild = true;
    upgradePending = quick;
    if (takesMissing || ! matches (source)) loadingIRs = true;
    if (quick)
        dp.strandCount = 0;
    auto usable = [&] (const std::shared_ptr<SourceIR>& s) {
        return matches (s) && (quick || ! weaving || s->takesLoaded);
    };

    if (! usable (source))
    {
        std::shared_ptr<SourceIR> loaded;
        for (auto& recent : recentSources)
            if (usable (recent))
                loaded = recent;
        if (loaded == nullptr)
        {
            if (matches (source))
            {
                if (! vaporTakes.isFor (source.get()))
                    startTakes (*lib, *program);
                while (! vaporTakes.finished())
                {
                    if (stop()) return;
                    Thread::sleep (2);
                }
                loaded = vaporTakes.result();
            }
            String error;
            if (loaded == nullptr)
            {
                setStatusMessage ("Loading...", true);
                loaded = loadProgram (*lib, *program, sr, error, weaving && ! quick, stop);
            }
            if (loaded == nullptr)
            {
                if (stop()) return;
                interimBuild = false;
                loadingIRs = false;
                setStatusMessage (error, false);
                return;
            }
        }
        if (matches (source))
            recentSources.erase (std::remove (recentSources.begin(), recentSources.end(), loaded), recentSources.end());
        else if (source != nullptr)
        {
            recentSources.erase (std::remove (recentSources.begin(), recentSources.end(), loaded), recentSources.end());
            recentSources.erase (std::remove (recentSources.begin(), recentSources.end(), source), recentSources.end());
            recentSources.insert (recentSources.begin(), source);
            if (recentSources.size() > kRecentSources) recentSources.resize (kRecentSources);
        }
        source = loaded;
        sourceProgram = program;
        sourceLibrary = lib;
        const ScopedLock sl (statusLock);
        status.presetName = program->name;
        status.category = program->category;
        status.number = program->number;
        status.nativeRT = loaded->nativeRT;
        status.fileRate = loaded->fileRate;
    }
    noteDecay (*program, *source);

    const int pattern = roundToInt (param (ParamID::erPattern));
    const auto* donor = pattern > 0 && pattern - 1 != program->info.pattern ? lib->patternDonor (pattern - 1) : nullptr;
    if (donor == program) donor = nullptr;
    const bool keepsLevel = lib->set().patternsKeepPresetLevel;
    const String patternId = donor == nullptr ? String() : donor->sourceId + "@" + sourceId;
    if (donor == nullptr)
        patternSource.reset();
    else if (patternSource == nullptr || patternSource->presetId != patternId || std::abs (patternSource->sampleRate - sr) > 0.5)
    {
        String error;
        patternSource = loadProgram (*lib, *donor, sr, error, false, stop, keepsLevel ? program : nullptr);
        if (patternSource == nullptr && stop()) return;
        if (patternSource != nullptr)
        {
            if (! keepsLevel) matchEarlyLevel (*patternSource, *source);
            patternSource->presetId = patternId;
        }
    }

    if (const float own = program->decay->load(); own > 0.0f)
    {
        const ScopedLock sl (statusLock);
        if (decayWantedFor == id)
        {
            auto* decay = apvts.getParameter (ParamID::decay);
            dp.decay = decay->convertFrom0to1 (decay->convertTo0to1 (own));
            measuredDecay = dp.decay;
            decayMeasuredFor = id;
            decayWantedFor = {};
            triggerAsyncUpdate();
        }
    }
    const float shownDecay = dp.decay, shownEr = dp.erRolloffHz, shownLate = dp.lateRolloffHz;
    vlfShare = vlfMeterShare (dp.vlfDb, program->info);
    toPresetRelative (dp, *program, lib->set(), source->nativeRT);
    if (patternSource != nullptr && donor != nullptr && donor->info.erRolloffHz > 0.0f && program->info.erRolloffHz > 0.0f)
    {
        dp.patternRolloffFromHz = donor->info.erRolloffHz;
        dp.patternRolloffToHz = program->info.erRolloffHz;
    }
    if (program->info.nonlinear != nullptr) applyNonlinLength (dp, *program->info.nonlinear, shownDecay, program->decay->load(), source->nativeRT);
    applyRolloffLift (dp, shownEr, shownLate, program->info);

    if (getCurrentIR() != nullptr && dp == lastBuiltParams && sourceId == lastBuiltSource
        && patternId == lastBuiltPattern && std::abs (lastBuiltRate - sr) < 0.5)
    {
        if (! quick) interimBuild = false;
        if (! quick || ! takesMissing) loadingIRs = false;
        setStatusMessage ({}, false);
        return;
    }

    std::shared_ptr<const BuiltIR> built;
    for (auto& recent : recentBuilds)
        if (recent.sourceId == sourceId && recent.patternId == patternId && std::abs (recent.rate - sr) < 0.5 && recent.params == dp)
            built = recent.ir;
    if (built == nullptr)
    {
        built = designIR (*source, patternSource.get(), dp, stop);
        if (built == nullptr) return;
        if (underSamplingActive.load())
        {
            auto trimmed = std::make_shared<BuiltIR> (*built);
            constexpr int cut = HalfbandFilter::kDelay / 2;
            std::vector<std::array<std::vector<float>, 4>*> sets { &trimmed->ch, &trimmed->late, &trimmed->variant };
            for (auto* group : { &trimmed->chStrands, &trimmed->lateStrands })
                for (auto& w : *group) sets.push_back (&w);
            for (auto* set : sets)
                for (auto& c : *set)
                    if (! c.empty())
                        c.erase (c.begin(), c.begin() + std::min ((int) c.size() - 1, cut));
            built = trimmed;
        }
    }
    if (! loadPlanes (built))
        return;
    if (auto previous = std::find_if (recentBuilds.begin(), recentBuilds.end(), [&] (auto& r) { return r.ir == built; });
        previous != recentBuilds.end())
        recentBuilds.erase (previous);
    recentBuilds.insert (recentBuilds.begin(), { sourceId, patternId, sr, dp, built });
    if (recentBuilds.size() > kRecentBuilds) recentBuilds.resize (kRecentBuilds);

    silenceLimit = (int64) ((built->length() / built->sampleRate + 2.0 * ConvolutionEngine::kCrossfadeSeconds)
                            * currentSampleRate.load());
    lastBuiltParams = dp;
    lastBuiltSource = sourceId;
    lastBuiltPattern = patternId;
    lastBuiltRate = sr;
    if (! quick) interimBuild = false;
    if (! quick || ! takesMissing) loadingIRs = false;
    {
        const ScopedLock sl (statusLock);
        status.hasIR = true;
        status.message = {};
        status.loading = false;
    }
    triggerAsyncUpdate();
}

bool VisorProcessor::waitUntilIdle (int timeoutMs)
{
    const auto end = Time::getMillisecondCounter() + (uint32) timeoutMs;
    while (Time::getMillisecondCounter() < end)
    {
        if (! rebuildRequested.load() && ! building.load() && ! upgradePending.load())
            return true;
        builder->trigger();
        Thread::sleep (2);
    }
    return false;
}

void VisorProcessor::handleAsyncUpdate()
{
    if (modesChanged.exchange (false) && prepared.load() && currentSampleRate.load() > 0.0)
    {
        suspendProcessing (true);
        prepareToPlay (currentSampleRate.load(), hostBlockSize);
        suspendProcessing (false);
    }

    if (setsChanged.exchange (false)) followSets();

    float decay = 0.0f;
    {
        const ScopedLock sl (statusLock);
        if (decayMeasuredFor.isNotEmpty() && decayMeasuredFor == presetId) decay = measuredDecay;
        decayMeasuredFor = {};
    }
    if (decay > 0.0f)
        if (auto* p = apvts.getParameter (ParamID::decay)) p->setValueNotifyingHost (p->convertTo0to1 (decay));

    if (programAutomationPending.exchange (false))
        applyProgramParameters();

    sendChangeMessage();
}

void VisorProcessor::syncProgramParameters()
{
    const auto lib = library();
    const auto* program = lib->find (getPresetId());
    if (program == nullptr || program->section >= kMaxSection || ! isPositiveAndNotGreaterThan (program->number, kMaxProgramNumber)) return;
    ++syncingProgram;
    auto write = [] (RangedAudioParameter* p, float plain) {
        const float v = p->convertTo0to1 (plain);
        if (std::abs (p->getValue() - v) < 1.0e-6f) return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (v);
        p->endChangeGesture();
    };
    write (apvts.getParameter (ProgID::bank), (float) (program->section + 1));
    write (apvts.getParameter (ProgID::number), (float) program->number);
    --syncingProgram;
}

void VisorProcessor::applyProgramParameters()
{
    const int section = roundToInt (param (ProgID::bank)) - 1;
    const int number = roundToInt (param (ProgID::number));
    const auto lib = library();
    for (const auto& p : lib->getPrograms())
        if (p.section == section && p.number == number)
        {
            if (p.id != getPresetId())
            {
                selectPreset (p.id, false);
                updateHostDisplay (ChangeDetails().withProgramChanged (true));
            }
            return;
        }
}

void VisorProcessor::parameterChanged (const String& id, float)
{
    if (isProgramParameter (id))
    {
        if (syncingProgram.load() == 0)
        {
            programAutomationPending = true;
            triggerAsyncUpdate();
        }
        return;
    }
    if (isIRParameter (id))
        requestRebuild();
    if (id == SkyID::duckOn || id == SkyID::duckMode || id == SkyID::motionDepth)
        updateLateLayout();
}

float VisorProcessor::factoryValue (const String& paramID) const
{
    const auto lib = library();
    if (const auto* program = lib->find (getPresetId()))
        for (const auto& [id, value] : factoryValues (*program, lib->set()))
            if (paramID == id) return value;
    return std::numeric_limits<float>::quiet_NaN();
}

void VisorProcessor::applyFactorySettings (const Program& program, GroupMask keep)
{
    const bool measured = program.decay->load() > 0.0f;
    for (const auto& [id, value] : factoryValues (program, held->set()))
        if (auto* p = apvts.getParameter (id); (keep & groupBit (groupOf (id))) == 0)
            if (const float v = p->convertTo0to1 (value); p->getValue() != v) p->setValueNotifyingHost (v);
    const ScopedLock sl (statusLock);
    decayWantedFor = ! measured && (keep & groupBit (ParamGroup::Decay)) == 0 ? program.id : String();
    decayMeasuredFor = {};
}

void VisorProcessor::selectPreset (const String& id, bool userAction)
{
    const auto lib = library();
    const auto* program = lib->find (id);
    if (program == nullptr) return;
    {
        const ScopedLock sl (statusLock);
        presetId = id;
        notice = {};
    }
    if (userAction)
    {
        resetParameters();
        applyFactorySettings (*program, shared->getKeptGroups());
    }
    syncProgramParameters();
    requestRebuild();
    sendChangeMessage();
}

// ---- sets

std::shared_ptr<const Library> VisorProcessor::library() const
{
    static const auto none = std::make_shared<const Library>();
    const ScopedLock sl (statusLock);
    return held != nullptr ? held : none;
}

String VisorProcessor::getSetId() const { return Library::setOf (getPresetId()); }

String VisorProcessor::selectSet (const String& setId)
{
    String error;
    const auto opened = shared->getSets().open (setId, error);
    if (opened == nullptr) return error.isNotEmpty() ? error : "This set is not there any more.";
    if (opened == library()) return {};
    const auto* program = shared->startProgram (*opened);
    if (program == nullptr) return opened->setName() + " holds no programs.";
    {
        const ScopedLock sl (statusLock);
        held = opened;
        presetId = program->id;
    }
    shared->setLastSetId (setId);
    selectPreset (program->id, true);
    updateHostDisplay (ChangeDetails().withProgramChanged (true));
    return {};
}

void VisorProcessor::holdPreset (const String& id, const String& setName, const String& presetName)
{
    String error;
    auto opened = shared->getSets().open (Library::setOf (id), error);
    String now = id, message;
    const Program* fallback = nullptr;
    if (opened == nullptr)
        message = error.isNotEmpty() ? error : (setName.isNotEmpty() ? setName : Library::setOf (id)) + " is not installed. Add its file to hear this preset.";
    else if (opened->find (id) == nullptr)
    {
        fallback = opened->defaultProgram();
        message = opened->setName() + " does not have " + (presetName.isNotEmpty() ? presetName : id.fromFirstOccurrenceOf ("/", false, false))
                + ". Its default program plays instead.";
        now = fallback != nullptr ? fallback->id : id;
    }
    {
        const ScopedLock sl (statusLock);
        held = opened;
        presetId = now;
        missingSet = opened == nullptr ? setName : String();
        missingPreset = opened == nullptr ? presetName : String();
        notice = message;
    }
    if (fallback != nullptr) applyFactorySettings (*fallback, 0);
}

void VisorProcessor::followSets()
{
    const auto id = getPresetId();
    if (id.isEmpty())
    {
        if (const auto first = shared->getFirstSetId(); first.isNotEmpty()) selectSet (first);
        sendChangeMessage();
        return;
    }
    const auto before = library();
    String setName, presetName;
    {
        const ScopedLock sl (statusLock);
        setName = held != nullptr ? held->setName() : missingSet;
        presetName = missingPreset;
        if (held != nullptr)
            if (const auto* p = held->find (id)) presetName = p->name;
    }
    SetEntry entry;
    if (String error; shared->getSets().find (Library::setOf (id), entry) && shared->getSets().open (entry.id, error) == before) return;
    if (before->empty() && ! shared->getSets().find (Library::setOf (id), entry)) return;
    holdPreset (id, setName, presetName);
    syncProgramParameters();
    requestRebuild();
    updateHostDisplay (ChangeDetails().withProgramChanged (true));
}

void VisorProcessor::resetParameters()
{
    applyParameters (ValueTree (apvts.state.getType()), shared->getKeptGroups(), true);
}

void VisorProcessor::applyParameters (const ValueTree& tree, GroupMask keep, bool skipDecay)
{
    auto setTo = [] (RangedAudioParameter& rp, float value) {
        if (rp.getValue() != value) rp.setValueNotifyingHost (value);
    };
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<RangedAudioParameter*> (prm))
        {
            if (isProgramParameter (rp->paramID)) continue;
            if ((keep & groupBit (groupOf (rp->paramID))) != 0) continue;
            if (skipDecay && (rp->paramID == ParamID::decay || isSurroundParameter (rp->paramID))) continue;
            const auto child = tree.getChildWithProperty ("id", rp->paramID);
            const bool wet = rp->paramID == ParamID::mix && shared->isWetByDefault();
            const float value = child.isValid() ? rp->convertTo0to1 ((float) child.getProperty ("value"))
                                                : (wet ? 1.0f : rp->getDefaultValue());
            setTo (*rp, value);
        }
}

void VisorProcessor::selectPresetByOffset (int delta)
{
    const auto lib = library();
    const auto& programs = lib->getPrograms();
    const int num = (int) programs.size();
    if (num == 0) return;
    int idx = lib->indexOf (getPresetId());
    idx = ((idx < 0 ? 0 : idx + delta) % num + num) % num;
    selectPreset (programs[(size_t) idx].id, true);
}

int VisorProcessor::getProgramIndex() const { return std::max (0, library()->indexOf (getPresetId())); }

void VisorProcessor::selectProgramIndex (int index)
{
    const auto lib = library();
    const auto& programs = lib->getPrograms();
    if (isPositiveAndBelow (index, (int) programs.size()) && programs[(size_t) index].id != getPresetId())
        selectPreset (programs[(size_t) index].id, true);
}

String VisorProcessor::getPresetId() const
{
    const ScopedLock sl (statusLock);
    return presetId;
}

VisorProcessor::Status VisorProcessor::getStatus() const
{
    const ScopedLock sl (statusLock);
    auto s = status;
    if (notice.isNotEmpty() && s.message.isEmpty()) s.message = notice;
    s.loading = s.loading || rebuildRequested.load() || building.load();
    s.lowCpu = lowCpuActive.load() && lowCpu.load();
    s.halfRate = underSamplingActive.load();
    return s;
}

const String VisorProcessor::getProgramName (int)
{
    const auto lib = library();
    const auto* p = lib->find (getPresetId());
    return p != nullptr ? p->category + " " + String (p->number).paddedLeft ('0', 2) + " " + p->name : String ("Default");
}

void VisorProcessor::applyStateTree (ValueTree tree)
{
    const auto id = tree.getProperty ("presetId").toString();
    applyParameters (tree, 0, false);
    {
        const ScopedLock sl (statusLock);
        decayWantedFor = {};
        decayMeasuredFor = {};
    }
    if (id.isNotEmpty()) holdPreset (id, tree.getProperty ("setName").toString(), tree.getProperty ("presetName").toString());
    syncProgramParameters();
    requestRebuild();
    sendChangeMessage();
}

ValueTree VisorProcessor::currentState()
{
    auto state = apvts.copyState();
    const auto id = getPresetId();
    state.setProperty ("presetId", id, nullptr);
    const auto lib = library();
    const auto* program = lib->find (id);
    const ScopedLock sl (statusLock);
    state.setProperty ("setName", program != nullptr ? lib->setName() : missingSet, nullptr);
    state.setProperty ("presetName", program != nullptr ? program->name : missingPreset, nullptr);
    state.setProperty ("version", JucePlugin_VersionString, nullptr);
    return state;
}

void VisorProcessor::getStateInformation (MemoryBlock& destData)
{
    auto state = currentState();
    state.setProperty ("lowCpu", lowCpu.load(), nullptr);
    state.setProperty ("underSampling", underSampling.load(), nullptr);
    state.setProperty ("largeBlock", largeBlock.load(), nullptr);
    state.setProperty ("weaveFast", weaveFast.load(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void VisorProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = ValueTree::fromXml (*xml);
            setLowCpu ((bool) tree.getProperty ("lowCpu", false));
            setUnderSampling ((bool) tree.getProperty ("underSampling", false));
            setLargeBlock ((int) tree.getProperty ("largeBlock", 0));
            setWeaveFast ((bool) tree.getProperty ("weaveFast", false));
            applyStateTree (tree);
        }
}

File VisorProcessor::presetFolder()
{
    return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("VaporVisor Presets");
}

String VisorProcessor::savePreset (const File& file)
{
    auto state = currentState();
    for (const char* name : { "lowCpu", "underSampling", "largeBlock", "weaveFast" }) state.removeProperty (name, nullptr);
    const auto xml = state.createXml();
    if (xml == nullptr || ! file.getParentDirectory().createDirectory() || ! xml->writeTo (file))
        return "The preset could not be saved to " + file.getFullPathName();
    return {};
}

String VisorProcessor::loadPreset (const File& file)
{
    const auto xml = parseXML (file);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return file.getFileName() + " is not a VaporVisor preset.";
    const auto tree = ValueTree::fromXml (*xml);
    const auto id = tree.getProperty ("presetId").toString();
    const auto setName = tree.getProperty ("setName", Library::setOf (id)).toString();
    SetEntry entry;
    if (id.isEmpty() || ! shared->getSets().find (Library::setOf (id), entry))
        return "This preset uses the set " + setName + ", which is not installed here. Add its .irdata or .irpack file, then load the preset again.";
    applyStateTree (tree);
    const ScopedLock sl (statusLock);
    return notice;
}

AudioProcessorEditor* VisorProcessor::createEditor()
{
    return new VisorEditor (*this);
}
}

#if ! VAPORVISOR_DEVTOOL
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new visor::VisorProcessor();
}
#endif
