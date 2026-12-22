// SynthyBoy - engine: the voice.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "voice.h"
#include "synthyboy/mixer_routing.h"
#include "classic_filter_drive.h"
#include "classic_filter_gain.h"
#include "filter_setup.h"
#include "osc_options.h"
#include "../env_lfo/lfo_eval.h"
#include "../dsp/simd.h"
#include "../dsp/section_timing.h"

#include <cstring>

namespace synthyboy
{
namespace synth
{
namespace
{

// Imported wavetable gain measured on a constant cycle before the unity-DC output filter.
constexpr float classicWavetableGain = 1.00667108f;

/** Whole octaves of an octave modulation: the sum rounded at steps of 1.1 (thresholds at 0.55, 1.65, 2.75 ..., symmetric below zero; a depth of 10 % over a span of 10 octaves is 1, 25 % is 2, 38 % is 3). */
inline float octaveSteps (float v) noexcept { return std::round (v * (1.0f / 1.1f)); }

/** The unison voices of a wavetable oscillator under the cap of the tier. An imported (classic law) oscillator with an even count keeps an even count under an odd cap: the
    pairs carry the stereo width, and the centre voice of the odd layout has none of it (low tier, even count over cap 3: side / mid -14.2 dB with three voices, -0.8 dB with two
    against -1.4 dB uncapped). */
inline int cappedUnisonVoices (int raw, int maxUnison, bool classicLaw) noexcept
{
    int v = std::clamp (raw, 1, std::max (1, maxUnison));
    if (classicLaw && v < raw && v > 2 && (raw & 1) == 0 && (v & 1) == 1)
        --v;
    return v;
}

/** The groups of keys whose derived settings the voice keeps (bit k of Voice::touchedGroups () = group k): the envelopes, the LFOs, the random LFOs, the oscillators, the
    noise and the filters; 0 = every other key. */
enum ParamGroup : int { kGroupOther = 0, kGroupEnv = 1, kGroupLfo = 7, kGroupRlfo = 17, kGroupOsc = 21, kGroupNoise = 25, kGroupFilter = 26, kNumGroups = 28 };
static_assert (kNumGroups <= 32, "the groups are bits of a 32 bit mask");

/** The group of every parameter index, built once (Voice::prepare: never on the audio thread). The index structs of param_index.h hold only `int` fields. */
const uint8_t* paramGroups() noexcept
{
    static const std::vector<uint8_t> table = []
    {
        std::vector<uint8_t> t (paramCount(), static_cast<uint8_t> (kGroupOther));
        auto mark = [&t] (const void* idxStruct, size_t bytes, int group)
        {
            const int* f = static_cast<const int*> (idxStruct);
            for (size_t i = 0; i < bytes / sizeof (int); ++i)
                if (f[i] >= 0 && static_cast<size_t> (f[i]) < t.size())
                    t[static_cast<size_t> (f[i])] = static_cast<uint8_t> (group);
        };
        static_assert (sizeof (EnvIdx) % sizeof (int) == 0 && sizeof (LfoIdx) % sizeof (int) == 0 && sizeof (RlfoIdx) % sizeof (int) == 0 && sizeof (OscIdx) % sizeof (int) == 0
                       && sizeof (NoiseIdx) % sizeof (int) == 0 && sizeof (FilterIdx) % sizeof (int) == 0, "int fields only");
        const ParamIndex& pi = paramIndex();
        for (int e = 0; e < 6; ++e)
            mark (&pi.env[e], sizeof (EnvIdx), kGroupEnv + e);
        for (int l = 0; l < 10; ++l)
            mark (&pi.lfo[l], sizeof (LfoIdx), kGroupLfo + l);
        for (int r = 0; r < 4; ++r)
            mark (&pi.rlfo[r], sizeof (RlfoIdx), kGroupRlfo + r);
        for (int o = 0; o < 4; ++o)
        {
            mark (&pi.osc[o], sizeof (OscIdx), kGroupOsc + o);
            mark (libKeys (o).idx, sizeof (LibKeys::idx), kGroupOsc + o);
        }
        mark (&pi.noise, sizeof (NoiseIdx), kGroupNoise);
        const int noiseFilter = findParamIndex (hashKey ("noise.filter"));
        mark (&noiseFilter, sizeof (int), kGroupNoise);
        for (int f = 0; f < 2; ++f)
            mark (&pi.filter[f], sizeof (FilterIdx), kGroupFilter + f);
        return t;
    }();
    return table.data();
}

} // namespace

/** Per parameter index, the OscField groups its value reaches. 0 for a key of an oscillator that fillOscPart () does not read (the period reads it itself); kOfAll for a key of an
    oscillator that no group claims, so that a key added later without a group refreshes everything instead of nothing. Built once (Voice::prepare: never on the audio thread). */
const uint16_t* oscFieldMasks() noexcept
{
    static const std::vector<uint16_t> table = []
    {
        const ParamIndex& pi = paramIndex();
        std::vector<uint16_t> assigned (paramCount(), 0), t (paramCount(), 0);
        auto add = [&assigned] (int idx, uint32_t m)
        {
            if (idx >= 0 && static_cast<size_t> (idx) < assigned.size())
                assigned[static_cast<size_t> (idx)] = static_cast<uint16_t> (assigned[static_cast<size_t> (idx)] | m);
        };
        std::vector<int> ignored;
        for (int o = 0; o < 4; ++o)
        {
            const OscIdx& oi = pi.osc[o];
            const LibKeys& lk = libKeys (o);
            for (int idx : { oi.destination, oi.filterBlend, oi.bus1Send, oi.bus2Send, oi.env })
                add (idx, kOfRoute);
            add (oi.wavetable, kOfWt);
            for (int idx : { oi.pitchTrack, oi.bendTrack, oi.fixedPitch, oi.pitchCoarse, oi.octaveMod, oi.transposeSnap, oi.transpose, oi.tune, lk.idx[lk_pitchMode], lk.idx[lk_ratioSrc] })
                add (idx, kOfPitch);
            for (int idx : { oi.frame, oi.frameSpread })
                add (idx, kOfFrame);
            for (int idx : { oi.level, oi.pan })
                add (idx, kOfLevel);
            for (int idx : { oi.uniVoices, oi.uniDetune, oi.uniRange, oi.uniCurve, oi.uniBlendShape, oi.uniStack, oi.uniStackRepeat, oi.uniMode, oi.uniSpread, oi.uniBlend, oi.uniLaw })
                add (idx, kOfUni);
            for (int idx : { oi.warpType, oi.warpAmount, oi.warpPhase, oi.warpSpread, oi.warp2Type, oi.warp2Amount, oi.warp2Phase, oi.warp2Spread })
                add (idx, kOfWarp);
            for (int k : { lk_morphType, lk_morphAmount, lk_morphSpread, lk_smooth, lk_remapOn, lk_remapSlot, lk_remapRise, lk_remapFall })
                add (lk.idx[k], kOfMorph);
            for (int i = 0; i < kLibKeyCount; ++i)
                add (lk.idx[i], kOfLib);
            // the keys the part does not read (the period reads them itself, with the delta of the period)
            for (int idx : { oi.on, oi.type, oi.phase, oi.randomPhase, oi.keyLow, oi.keyHigh, oi.velLow, oi.velHigh, oi.keyFold, oi.keyWarp, oi.phaseLegato, oi.phaseMemory, oi.lowestOnly })
                ignored.push_back (idx);
            // every other key of the oscillator: the whole part
            const int* f = reinterpret_cast<const int*> (&oi);
            for (size_t i = 0; i < sizeof (OscIdx) / sizeof (int); ++i)
                if (f[i] >= 0 && static_cast<size_t> (f[i]) < t.size())
                    t[static_cast<size_t> (f[i])] = static_cast<uint16_t> (kOfAll);
            for (int i = 0; i < kLibKeyCount; ++i)
                if (lk.idx[i] >= 0 && static_cast<size_t> (lk.idx[i]) < t.size())
                    t[static_cast<size_t> (lk.idx[i])] = static_cast<uint16_t> (kOfAll);
        }
        for (int idx : ignored)
            if (idx >= 0 && static_cast<size_t> (idx) < t.size())
                t[static_cast<size_t> (idx)] = 0;
        for (size_t i = 0; i < t.size(); ++i)
            if (assigned[i] != 0)
                t[i] = assigned[i];
        return t;
    }();
    return table.data();
}

/** Bit k: some slot of the last evaluation touched a key of group k (the list of touched keys, and the pad pressure layer on the Filter 1 cutoff). A full list (it cannot be: one entry
    per slot) counts as every group. */
uint32_t Voice::touchedGroups() const noexcept
{
    if (numTouched >= kNumModSlots)
        return ~0u;
    uint32_t m = padCutTouched ? (1u << kGroupFilter) : 0u;
    for (int i = 0; i < numTouched; ++i)
        m |= 1u << groupOf[touched[i]];
    return m;
}

void Voice::prepare (double sampleRate, int maxUnison, MorphScratch* sharedMorph, bool deferPoolAllocs)
{
    sr = sampleRate;
    noiseColourK = makeNoiseColour (sampleRate); // the constants of the noise colours for this rate (dsp/noise_coeff.h)
    groupOf = paramGroups();
    oscFieldMask = oscFieldMasks();   // built here, never on the audio thread
    pidx = &paramIndex();
    for (int o = 0; o < 4; ++o)
        libk[o] = &libKeys (o);
    laws = &destLawOf (0);
    infos = paramTable();
    noiseFilterKey = findParamIndex (hashKey ("noise.filter"));
    mod.assign (paramCount(), 0.0f);
    modR.assign (paramCount(), 0.0f);
    modP = mod.data();
    modRP = modR.data();
    filt[0].prepare (sampleRate, !deferPoolAllocs, !deferPoolAllocs, !deferPoolAllocs);
    filt[1].prepare (sampleRate, !deferPoolAllocs, !deferPoolAllocs, !deferPoolAllocs);
    if (sharedMorph != nullptr)
        voiceMorphScratch.reset();
    else if (!voiceMorphScratch)
        voiceMorphScratch = std::make_unique<MorphScratch>();
    MorphScratch* const morphScratch = sharedMorph != nullptr ? sharedMorph : voiceMorphScratch.get();
    for (int o = 0; o < 4; ++o)
    {
        osc[o].prepareMorph (morphScratch, maxUnison, !deferPoolAllocs);
        if (lib[o])
            lib[o]->prepare (sampleRate, maxUnison, deferPoolAllocs ? 0 : LibOsc::kAllTypesMask);
        else if (!deferPoolAllocs)
        {
            lib[o] = std::make_unique<LibOsc>();
            lib[o]->prepare (sampleRate, maxUnison, LibOsc::kAllTypesMask);
        }
    }
    noiseSv.prepare (sampleRate, 64);
}

void Voice::ensureLibType (int oscIdx, int type, double sampleRate, int maxUnison)
{
    const uint8_t bit = LibOsc::typeBit (type);
    if (bit == 0)
        return;
    if (!lib[oscIdx])
    {
        lib[oscIdx] = std::make_unique<LibOsc>();
        lib[oscIdx]->prepare (sampleRate, maxUnison, bit);
    }
    else if (!lib[oscIdx]->hasType (type))
    {
        lib[oscIdx]->prepareTypes (bit);
    }
}

void Voice::adoptLib (int oscIdx, std::unique_ptr<LibOsc>&& slot) noexcept
{
    if (!lib[oscIdx] && slot)
        lib[oscIdx] = std::move (slot);
}

void Voice::adoptLibPayload (int oscIdx, LibOsc::TypePayload&& p) noexcept
{
    if (lib[oscIdx])
        lib[oscIdx]->adoptTypePayload (std::move (p));
}

void Voice::ensureFilterResources (int f, bool needComb, bool needExtra, bool needExtraDelays)
{
    if (needComb && !filt[f].hasClassicComb())
        filt[f].ensureClassicComb();
    if (needExtra && !filt[f].hasExtra())
        filt[f].ensureExtra (sr, needExtraDelays);
    else if (needExtraDelays && filt[f].hasExtra() && !filt[f].hasExtraDelays())
        filt[f].ensureExtra (sr, true);
}

void Voice::reset() noexcept
{
    setActive (false);
    released = false;
    classicAmpFiltered = false;
    voiceZeroOutput = false;
    for (auto& e : env)
        e.kill();
    filt[0].reset();
    filt[1].reset();
    clearMod();
    outL = outR = 0.0f;
    for (int tg = 0; tg < 4; ++tg)
    {
        lastBusL[tg] = 0.0f;
        lastBusR[tg] = 0.0f;
        declickL[tg] = 0.0f;
        declickR[tg] = 0.0f;
    }
    declickPos = 0;
    killFading = false;
    killElapsed = 0.0f;
    lastLevel = 0.0f;
}

void Voice::clearMod() noexcept
{
    for (int i = 0; i < numTouched; ++i)
    {
        mod[static_cast<size_t> (touched[i])] = 0.0f;
        modR[static_cast<size_t> (touched[i])] = 0.0f;
    }
    numTouched = 0;
    if (padCutTouched) // the pad pressure layer is kept out of `touched`: the envelope cache reads that list as "the patch is modulated"
    {
        mod[static_cast<size_t> (padCutIdx)] = 0.0f;
        modR[static_cast<size_t> (padCutIdx)] = 0.0f;
        padCutTouched = false;
    }
}

float Voice::modulatedSlow (int idx, float b, float d) const noexcept
{
    const auto& filters = pidx->filter;
    if (gl->base[pidx->classicMatrixTransfer] >= 0.5f)
    {
        // Imported presets sum the modulation in the knob domain of a level and stop at the knob end: the oscillator and noise levels are an amplitude
        // squared knob, a bus send is a cubed knob (both 0 .. 1).
        bool squareKnob = idx == pidx->noise.level, cubeKnob = idx == pidx->noise.bus1Send || idx == pidx->noise.bus2Send;
        for (int o = 0; o < 4 && !squareKnob && !cubeKnob; ++o)
        {
            squareKnob = idx == pidx->osc[o].level;
            cubeKnob = idx == pidx->osc[o].bus1Send || idx == pidx->osc[o].bus2Send;
        }
        for (int f = 0; f < 2 && !cubeKnob; ++f)
            cubeKnob = idx == filters[f].bus1Send || idx == filters[f].bus2Send;
        if (squareKnob || cubeKnob)
        {
            const float v = std::max (b * 0.01f, 0.0f);
            const float knob = squareKnob ? std::sqrt (v) : std::cbrt (v);
            const float moved = std::max (0.0f, std::min (knob + d, std::max (knob, 1.0f)));
            return 100.0f * (squareKnob ? moved * moved : moved * moved * moved);
        }
        // the portamento time is the fifth root of its fraction of the 8 s range (measured: a slot at 1 .. 40 percent on a base of 0.7 s gives 0.76 .. 8 s); the sum of the knob and its modulation stops at the knob ends
        if (idx == pidx->master.portTime)
        {
            const float top = infos[idx].max;
            const float knob = std::pow (std::clamp (b / top, 0.0f, 1.0f), 0.2f);
            return top * std::pow (clamp01 (knob + d), 5.0f);
        }
        // the Fine knob of an oscillator is a +-100 cent knob: the sum of the knob and its modulation stops at the knob end (unipolar 100 percent of a half scale source reaches +100 cents)
        for (int o = 0; o < 4; ++o)
            if (idx == pidx->osc[o].tune)
                return std::clamp (modMemo.value (idx, infos[idx], laws[idx], b, d, (gl->economy & kEconomyMath) != 0), infos[idx].min, infos[idx].max);
        // Classic unison detune sums modulation in sqrt(d_knob) space before applying the 1.25 curve: detune_pct = 100 * clamp01((base_pct / 100)^0.4 + mod)^2.5.
        for (int o = 0; o < 4; ++o)
            if (idx == pidx->osc[o].uniDetune)
            {
                const float c = std::clamp (std::pow (std::max (b * 0.01f, 0.0f), 0.4f) + d * 0.1f, 0.0f, 1.0f);
                return 100.0f * std::pow (c, 2.5f);
            }
    }
    if (idx == filters[0].drive || idx == filters[1].drive)
    {
        const float initial = gl->base[filters[idx == filters[0].drive ? 0 : 1].sourceDrive];
        if (initial >= 0.0f)
        {
            const double shift = classicFilterDrive (initial + d).driveDb - classicFilterDrive (initial).driveDb;
            return std::clamp (b + static_cast<float> (shift), infos[idx].min, infos[idx].max);
        }
    }
    if (idx == filters[0].level || idx == filters[1].level)
    {
        const auto& fi = filters[idx == filters[0].level ? 0 : 1];
        if (gl->base[fi.sourceDrive] >= 0.0f)
        {
            // The wet makeup is independent of the knob. Both the wet and dry paths read this level.
            const float trim = gl->base[fi.sourceWetTrim];
            const float baseDb = b - trim;
            const auto& info = infos[idx];
            const float knob = baseDb <= info.min ? 0.0f : 0.5f * std::pow (10.0f, baseDb / 40.0f);
            const float moved = clamp01 (knob + d);
            const float db = moved > 0.0f ? 40.0f * std::log10 (2.0f * moved) : info.min;
            return std::clamp (db, info.min, info.max) + trim;
        }
    }
    return modMemo.value (idx, infos[idx], laws[idx], b, d, (gl->economy & kEconomyMath) != 0);
}

/** A source through its curve; with `glide` (curve.velocity.legato / curve.note.legato) a change of the target after a legato note-on moves to it with the one pole time constant
    master.portamento.time (coefficient 1 - exp (-dt / time)); a new note starts at the target. */
float Voice::curvedSource (float x, const CompiledModCurve* curve, float& state, bool glide, float dt, float portSeconds) noexcept
{
    float target = x;
    if (curve != nullptr && curve->present)
        target = std::clamp (shapes::ShapeData::evaluateTable (curve->table.data(), curve->table.size(), clamp01 (x)), 0.0f, 1.0f);
    if (!glide || curveFresh || portSeconds <= 1.0e-4f)
        state = target;
    else
    {
        if (curveCoefDt != dt || curveCoefPort != portSeconds)
        {
            curveCoefDt = dt;
            curveCoefPort = portSeconds;
            curveCoef = 1.0f - std::exp (-dt / portSeconds);
        }
        state += (target - state) * curveCoef;
    }
    return state;
}

void Voice::captureNoisePlayback (NoisePlayback& playback) const noexcept
{
    if (!noiseUseSample || !classicNoisePlayback)
        return;
    playback.loop = noiseSv.loopPlayback();
    if (playback.loop.sample != nullptr)
        std::memcpy (playback.history, noiseOutputHistory, sizeof noiseOutputHistory);
}

void Voice::continueNoisePlayback (const NoisePlayback& playback) noexcept
{
    if (noiseUseSample && classicNoisePlayback && noiseSv.continueLoop (playback.loop))
        std::memcpy (noiseOutputHistory, playback.history, sizeof noiseOutputHistory);
}

void Voice::start (const NoteStart& n, float lastOutL, float lastOutR) noexcept
{
    float carriedEnv[6] = {};
    if (n.envFromCurrent && active)
        for (int i = 0; i < 6; ++i)
            carriedEnv[i] = env[i].current();
    setActive (true);
    released = false;
    classicAmpFiltered = false;
    killFading = false;
    killElapsed = 0.0f;
    keyNum = n.key;
    played = n.playedKey >= 0 ? n.playedKey : n.key;
    tunedKey = tuneTrack = n.tunedNote;
    chan = n.channel;
    id = n.noteId;
    noteSerial = n.serial;
    classicOpening = n.classicOpening;
    classicPrngProfile = n.classicPrngProfile;
    classicHistory = n.classicHistory;
    vel = n.velocity;
    curveFresh = true;
    releaseVel = 0.0f;
    tuneExpr = 0.0f;
    polyPressure = 0.0f;
    smoothedPressure = 0.0f;
    slide = 0.0f;
    exprX = 0.0f;
    rng.seed (n.serial * 31u + static_cast<uint32_t> (n.key) * 7u + 1u);
    noiseRng.seed (n.serial * 17u + 5u);
    sequence = n.sequence;
    {
        Rng vr;
        for (int i = 0; i < 4; ++i)
        {
            vr.seed (n.sequence * 2654435761u + static_cast<uint32_t> (i) * 40503u + 17u);
            vcRand[i] = vr.bi();
        }
    }
    randomPerNote = rng.uni();
    rand2 = rng.uni();
    randDiscrete = static_cast<float> (rng.next() % 8u) / 7.0f;
    altParity = static_cast<int> (n.serial & 1u);
    glideOffset = n.glide ? n.glideFromSemis - n.tunedNote : 0.0f;
    glideTime = -1.0f; // set at the first tick from the portamento parameters
    glideElapsed = 0.0f;
    lastSemis = n.tunedNote;
    for (int i = 0; i < 4; ++i)
    {
        rlfo[i].seed (n.serial * 101u + static_cast<uint32_t> (i) * 13u + 3u);
        rlfoR[i].seed (n.serial * 211u + static_cast<uint32_t> (i) * 29u + 7u);
        rlfoOut[i] = 0.0f;
    }
    for (int l = 0; l < 10; ++l)
    {
        lfoCore[l].restart();
        lfoAge[l] = 0.0f;
        lfoReadPos[l] = 0.0f;
        lfoSmoothL[l] = lfoSmoothR[l] = 0.0f;
    }
    for (auto& g : noiseState)
        for (auto& x : g)
            x = 0.0f;
    for (auto& g : noiseFilt)
        for (auto& x : g)
            x = 0.0f;
    for (auto& g : noiseLp)
        for (auto& x : g)
            x = 0.0f;
    for (auto& e : env)
        e.noteOn (0.0f);
    if (n.envFromCurrent)
        for (int i = 0; i < 6; ++i)
            env[i].noteOn (carriedEnv[i]);
    clearMod();
    for (auto& st : slotState)
        st = SlotState();
    voiceAge = 0.0f;
    syncedDelayTime = 0.0;
    tickCount = 0;
    envCacheValid = false;
    vcCacheValid = false;
    for (bool& ok : envSetOk)
        ok = false;
    for (auto& ls : lfoSet)
        ls.ok = false;
    lfoSkipped = 0;
    for (auto& rs : rlfoSet)
        rs.ok = false;
    for (auto& op : oscPart)
        op.ok = false;
    ampPrev = ampCur = 0.0f;
    velGainPrev = velGain = 0.0f;
    std::fill (std::begin (srcLevel), std::end (srcLevel), 0.0f);
    declickL[0] = lastOutL;
    declickR[0] = lastOutR;
    for (int tg = 1; tg < 4; ++tg)
    {
        declickL[tg] = lastBusL[tg];
        declickR[tg] = lastBusR[tg];
    }
    bool anyDeclick = false;
    for (int tg = 0; tg < 4; ++tg)
        if (declickL[tg] != 0.0f || declickR[tg] != 0.0f)
            anyDeclick = true;
    declickPos = anyDeclick ? 64 : 0;
    for (int o = 0; o < 4; ++o)
    {
        oscOutScalePrev[o] = oscOutScale[o] = 1.0f;
        std::fill (std::begin (oscMono[o]), std::end (oscMono[o]), 0.0f);
    }
    for (auto& mono : extMono)
        std::fill (std::begin (mono), std::end (mono), 0.0f);
    filt[0].reset();
    filt[1].reset();
    for (auto& o : osc)
        o.clearState();
    for (auto& l : lib)
        if (l)
            l->resetForNote();
    noiseBound = nullptr;
    for (int i = 0; i < 4; ++i)
        pitchTapOn[i] = false;
    voiceZeroOutput = false;
    fresh = true;
}

void Voice::legatoTo (const NoteStart& n) noexcept
{
    sequence = n.sequence;
    vcCacheValid = false;
    // the step of the voice control (vc.envFactor) follows `sequence`, which the all envelope cache key (epoch, tempo, nothing touched) does not hold: the next tick must
    // derive the settings again (the per envelope cache is keyed on the factor itself). The same for the code of the reference switch, which uses the same test.
    envCacheValid = false;
    glideOffset = (lastSemis - n.tunedNote);
    glideElapsed = 0.0f;
    glideTime = -1.0f;
    keyNum = n.key;
    played = n.playedKey >= 0 ? n.playedKey : n.key;
    tunedKey = tuneTrack = n.tunedNote;
    // envelopes marked "legato inverted" listen to every note: they restart from their current value
    for (int i = 0; i < 6; ++i)
        if (legatoInv[i])
            env[i].noteOn (env[i].current());
    chan = n.channel;
    id = n.noteId;
    noteSerial = n.serial;
    vel = n.velocity;
    released = false;
}

void Voice::setAmpRampEnd (float stageLength) noexcept
{
    const double samplesLeft = std::max (0.0, stageLength - env[0].stageSeconds()) * gl->sampleRate;
    ampRampEnd = spanEnd;
    if (samplesLeft < spanEnd - ampRampStart)
        ampRampEnd = static_cast<uint8_t> (ampRampStart + static_cast<int> (std::lround (samplesLeft)));
}

void Voice::release (float velocity) noexcept
{
    if (!active || released)
        return;
    released = true;
    releaseVel = velocity;
    polyPressure = 0.0f;
    // tick() has calculated the envelope at the end of the period. On a
    // timed imported note-off, release from the level actually reached at
    // this sample and replace only the unrendered part of the amplitude ramp.
    if (gl != nullptr && gl->base[pidx->classicMatrixTransfer] >= 0.5f && !killFading
        && env[0].held() && nextControlSample < spanEnd)
    {
        if (nextControlSample >= ampRampEnd)
            ampPrev = ampCur;
        else
        {
            const float fraction = static_cast<float> (nextControlSample - ampRampStart) / static_cast<float> (ampRampEnd - ampRampStart);
            ampPrev = lerp (ampPrev, ampCur, fraction);
        }
        ampRampStart = nextControlSample;
        env[0].noteOff (ampPrev);
        setAmpRampEnd (envCache[0].release);
        ampCur = env[0].advance (envCache[0], (spanEnd - ampRampStart) / gl->sampleRate);
    }
    else
        env[0].noteOff();
    for (int i = 1; i < 6; ++i)
        env[i].noteOff();
    if (gl != nullptr)
        for (int o = 0; o < 4; ++o)
        {
            const int loopExitIdx = libk[o]->idx[lk_sLoopExit];
            if (lib[o])
                lib[o]->noteOff (loopExitIdx >= 0 && P (loopExitIdx) >= 0.5f);
        }
}

void Voice::kill() noexcept
{
    setActive (false);
    released = true;
    voiceZeroOutput = false;
    for (auto& e : env)
        e.kill();
    clearMod();
    outL = outR = 0.0f;
    lastLevel = 0.0f;
}

namespace
{
inline float evalLfoShapeFallback (int shape, float u, bool wrap, float swing, int dir, const CompiledShape* custom, const float* src, uint32_t seed) noexcept
{
    shapes::ShapeData local;
    return lfoShapeAt (shape, u, wrap, swing, dir, custom, src, local, seed);
}
} // namespace

float Voice::customShape (const CompiledShape& cs, float u) noexcept
{
    if (gl != nullptr && gl->shapeScratch != nullptr)
        return evaluateCustomShape (cs, src, *gl->shapeScratch, u);
    shapes::ShapeData local;
    return evaluateCustomShape (cs, src, local, u);
}

float Voice::lfoValue (int l, const TickGlobals& g, float& valueRight, int steps, bool advanceOnly) noexcept
{
    // V3: the code of lfoValueReference () with the settings of the LFO kept while their inputs are the same (the same expressions of the same values)
    const bool classic = g.base[pidx->classicMatrixTransfer] >= 0.5f;
    LfoSettings& st = lfoSet[l];
    uint32_t factorBits, concertABits;
    std::memcpy (&factorBits, &vc.lfoFactor, 4);
    std::memcpy (&concertABits, &g.concertA, 4);
    if (!(st.ok && g.baseEpoch != 0 && st.epoch == g.baseEpoch && (lastTouchedGroups & (1u << (kGroupLfo + l))) == 0 && st.bpm == g.bpm && st.factorBits == factorBits
          && st.concertABits == concertABits && st.sampleRate == g.sampleRate && st.content == g.lfoContent && st.monoCore == g.monoCore))
    {
        const LfoIdx& li = pidx->lfo[l];
        st.shape = static_cast<int> (P (li.shape) + 0.5f);
        st.sync = static_cast<int> (P (li.sync) + 0.5f);
        st.syncType = std::clamp (static_cast<int> (P (li.syncType) + 0.5f), 0, 5);
        st.rateKnob = P (li.rate);
        st.division = static_cast<int> (P (li.division) + 0.5f);
        st.keyTranspose = P (li.keyTranspose);
        st.keyTune = P (li.keyTune);
        const float rateModNorm = (classic && li.rate >= 0 && modP[li.rate] != 0.0f && laws[li.rate].width > 0.0f) ? modP[li.rate] / laws[li.rate].width : 0.0f;
        st.rate = vc.lfoFactor * (classic
                    ? lfoRateHzClassic (st.sync, st.rateKnob, st.division, g.base[li.rate], rateModNorm, g.bpm, g.concertA, lastSemis, st.keyTranspose, st.keyTune)
                    : lfoRateHz (st.sync, st.rateKnob, st.division, g.bpm, g.concertA, lastSemis, st.keyTranspose, st.keyTune));
        st.knob = P (li.phase) * (1.0f / 360.0f);
        st.delay = P (li.delay) * 0.001f;
        st.fade = P (li.fadeIn) * 0.001f;
        st.stereo = P (li.stereo) * (1.0f / 720.0f);
        st.mono = st.syncType >= 2 && li.mono >= 0 && g.base[li.mono] >= 0.5f && g.monoCore != nullptr;
        st.host = li.host >= 0 && g.base[li.host] >= 0.5f;
        st.smooth = P (li.smooth) >= 0.5f;
        st.swing = li.swing >= 0 ? clamp01 (P (li.swing) * 0.01f) : 0.0f;
        st.dir = static_cast<int> (P (li.direction) + 0.5f);
        st.custom = (st.shape == 12 && g.lfoContent != nullptr && g.lfoContent->lfo[static_cast<size_t> (l)].present) ? &g.lfoContent->lfo[static_cast<size_t> (l)] : nullptr;
        const float rawSmoothMs = P (li.smoothTime);
        const float effSmoothMs = (classic && rawSmoothMs > 800.0f) ? 800.0f * std::exp2 (3.20f * clamp01 ((rawSmoothMs - 800.0f) * 0.005f)) : rawSmoothMs;
        st.half = st.smooth ? 0.2f * effSmoothMs * 0.001f : 0.0f; // half life of the one pole
        st.dt = static_cast<float> (kControlPeriod / g.sampleRate);
        for (int k = 0; k < 2; ++k)
        {
            const float dt = (k == 0 ? 1 : 4) * st.dt;
            st.coef[k] = st.smooth && st.half >= 0.0002f ? 1.0f - std::exp2 (-dt / st.half) : 0.0f;
        }
        st.ok = !g.referenceControl && (lastTouchedGroups & (1u << (kGroupLfo + l))) == 0;
        st.epoch = g.baseEpoch;
        st.bpm = g.bpm;
        st.factorBits = factorBits;
        st.concertABits = concertABits;
        st.sampleRate = g.sampleRate;
        st.content = g.lfoContent;
        st.monoCore = g.monoCore;
    }
    const int ki = steps == 4 ? 1 : 0;
    const int frames = steps * (spanEnd - spanStart);
    const bool cached = frames == steps * kControlPeriod;
    const float dt = cached ? steps * st.dt : static_cast<float> (frames / g.sampleRate);
    const int shape = st.shape;
    const int sync = st.sync;
    const int syncType = st.syncType;
    const float rate = sync == 4 ? vc.lfoFactor * lfoRateHz (sync, st.rateKnob, st.division, g.bpm, g.concertA, lastSemis, st.keyTranspose, st.keyTune) : st.rate;
    const float knob = st.knob;
    const float delay = st.delay, fade = st.fade;
    const float delayScale = lfoDelayClockScale (classic, sync, g.bpm);
    const float stereo = st.stereo;
    const bool mono = st.mono;
    const bool host = st.host;

    float pos, pos0;
    if (syncType == 1)
    {
        // free-run: every voice reads the same clock (the engine's, or the host song position with the HOST lock)
        float clock;
        if (host && g.playing && sync != 4)
        {
            const double c = static_cast<double> (rate) * g.songSeconds;
            clock = static_cast<float> (c - std::floor (c));
        }
        else if (sync == 4)
        {
            lfoCore[l].advance (0, 0.0f, rate, 0.0f, dt, true);
            clock = lfoCore[l].offset;
        }
        else if (g.lfoPhase != nullptr)
        {
            // imported mode: the free LFO of a voice starts ahead of the global clock by the rest of the block of its note on
            if (g.freeLfoAhead > 0.0f && lfoAge[l] == 0.0f)
                lfoCore[l].offset = g.freeLfoAhead * rate;
            clock = g.lfoPhase[l] + lfoCore[l].offset;
        }
        else
            clock = lfoCore[l].offset;
        pos = clock + knob;
        pos -= ffloor (pos);
        pos0 = g.base[pidx->classicMatrixTransfer] >= 0.5f ? knob - ffloor (knob) : pos;
        lfoReadPos[l] = clock; // display only: the free-running clock (the offset of the core does not move for it)
    }
    else
    {
        if (mono)
        {
            pos = g.monoCore[l].position (syncType, knob);
        }
        else
        {
            lfoCore[l].advance (syncType, knob, rate, delay, dt, !released, delayScale);
            pos = lfoCore[l].position (syncType, knob);
        }
        pos0 = syncType == 0 ? knob - ffloor (knob) : (syncType == 2 ? std::min (knob, 1.0f) : 0.0f);
        lfoReadPos[l] = mono ? g.monoCore[l].offset : lfoCore[l].offset; // display only
    }
    const bool firstEval = (lfoAge[l] == 0.0f);
    const float gateAge = lfoGateAge (lfoAge[l], delay, delayScale, dt);
    if (advanceOnly)
    {
        lfoSkipped = static_cast<uint16_t> (lfoSkipped | (1u << l));
        return 0.0f;
    }
    const bool seedSmooth = ((lfoSkipped >> l) & 1u) != 0 || (firstEval && classic); // first evaluation starts smoothing at v in imported mode (instead of midpoint 0)
    lfoSkipped = static_cast<uint16_t> (lfoSkipped & ~(1u << l));
    const bool smooth = st.smooth;
    float fadeAmount = 1.0f;
    if ((!smooth || delayScale > 0.0f) && gateAge < delay)
        fadeAmount = 0.0f;
    else if (!smooth && fade > 0.0f)
        fadeAmount = clamp01 ((gateAge - delay) / fade);
    const float swing = st.swing;
    const int dir = st.dir;
    const CompiledShape* custom = st.custom;
    pos = lfoEnvelopeHoldPosition (pos, syncType, custom);
    pos0 = lfoEnvelopeHoldPosition (pos0, syncType, custom);
    auto shapeAt = [&] (float u, bool wrap) -> float // 0 .. 1
    {
        if (g.shapeScratch != nullptr)
            return lfoShapeAt (shape, u, wrap, swing, dir, custom, src, *g.shapeScratch, noteSerial + static_cast<uint32_t> (l));
        return evalLfoShapeFallback (shape, u, wrap, swing, dir, custom, src, noteSerial + static_cast<uint32_t> (l));
    };
    const bool holdPoint0 = g.base[pidx->classicMatrixTransfer] >= 0.5f && custom != nullptr && dir == 0;
    const bool wrap = syncType <= 1;
    const bool smoothStep = smooth && st.half >= 0.0002f;
    const float coef = cached ? st.coef[ki] : (smoothStep ? 1.0f - std::exp2 (-dt / st.half) : 0.0f);
    auto lane = [&] (float sign, float& smoothed) -> float
    {
        const float s = shapeAt (pos + sign * stereo, wrap);
        float out = s;
        if (fadeAmount < 1.0f)
        {
            const float u0Raw = pos0 + sign * stereo;
            const float u0Phase = lfoShapePhase (wrap ? u0Raw - ffloor (u0Raw) : clamp01 (u0Raw), swing, dir);
            const float s0 = (holdPoint0 && u0Phase <= 0.0f) ? evaluateCustomStartY (*custom, src) : shapeAt (u0Raw, wrap);
            out = lerp (s0, s, fadeAmount);
        }
        float v = 2.0f * out - 1.0f;
        if (smooth)
        {
            if (smoothStep && !seedSmooth)
                smoothed += (v - smoothed) * coef;
            else
                smoothed = v;
            v = smoothed;
        }
        else
            smoothed = v;
        return v;
    };
    const float left = lane (1.0f, lfoSmoothL[l]);
    valueRight = stereo != 0.0f ? lane (-1.0f, lfoSmoothR[l]) : left;
    if (stereo == 0.0f)
        lfoSmoothR[l] = lfoSmoothL[l];
    return left;
}

float Voice::lfoValueReference (int l, const TickGlobals& g, float& valueRight, int steps) noexcept
{
    const LfoIdx& li = paramIndex().lfo[l];
    const bool classic = g.base[pidx->classicMatrixTransfer] >= 0.5f;
    const float dt = static_cast<float> (steps * (spanEnd - spanStart) / g.sampleRate);
    const int shape = static_cast<int> (P (li.shape) + 0.5f);
    const int sync = static_cast<int> (P (li.sync) + 0.5f);
    const int syncType = std::clamp (static_cast<int> (P (li.syncType) + 0.5f), 0, 5);
    const int division = static_cast<int> (P (li.division) + 0.5f);
    const float rateModNorm = (classic && li.rate >= 0 && modP[li.rate] != 0.0f && laws[li.rate].width > 0.0f) ? modP[li.rate] / laws[li.rate].width : 0.0f;
    const float rate = vc.lfoFactor * (classic
                ? lfoRateHzClassic (sync, P (li.rate), division, g.base[li.rate], rateModNorm, g.bpm, g.concertA, lastSemis, P (li.keyTranspose), P (li.keyTune))
                : lfoRateHz (sync, P (li.rate), division, g.bpm, g.concertA, lastSemis, P (li.keyTranspose), P (li.keyTune)));
    const float knob = P (li.phase) * (1.0f / 360.0f);
    const float delay = P (li.delay) * 0.001f, fade = P (li.fadeIn) * 0.001f;
    const float delayScale = lfoDelayClockScale (classic, sync, g.bpm);
    const float stereo = P (li.stereo) * (1.0f / 720.0f);
    const bool mono = syncType >= 2 && li.mono >= 0 && g.base[li.mono] >= 0.5f && g.monoCore != nullptr;
    const bool host = li.host >= 0 && g.base[li.host] >= 0.5f;

    float pos, pos0;
    if (syncType == 1)
    {
        // free-run: every voice reads the same clock (the engine's, or the host song position with the HOST lock)
        float clock;
        if (host && g.playing && sync != 4)
        {
            const double c = static_cast<double> (rate) * g.songSeconds;
            clock = static_cast<float> (c - std::floor (c));
        }
        else if (sync == 4)
        {
            lfoCore[l].advance (0, 0.0f, rate, 0.0f, dt, true);
            clock = lfoCore[l].offset;
        }
        else if (g.lfoPhase != nullptr)
        {
            // imported mode: the free LFO of a voice starts ahead of the global clock by the rest of the block of its note on
            if (g.freeLfoAhead > 0.0f && lfoAge[l] == 0.0f)
                lfoCore[l].offset = g.freeLfoAhead * rate;
            clock = g.lfoPhase[l] + lfoCore[l].offset;
        }
        else
            clock = lfoCore[l].offset;
        pos = clock + knob;
        pos -= ffloor (pos);
        pos0 = classic ? knob - ffloor (knob) : pos;
        lfoReadPos[l] = clock; // display only: the free-running clock (the offset of the core does not move for it)
    }
    else
    {
        if (mono)
        {
            pos = g.monoCore[l].position (syncType, knob);
        }
        else
        {
            lfoCore[l].advance (syncType, knob, rate, delay, dt, !released, delayScale);
            pos = lfoCore[l].position (syncType, knob);
        }
        pos0 = syncType == 0 ? knob - ffloor (knob) : (syncType == 2 ? std::min (knob, 1.0f) : 0.0f);
        lfoReadPos[l] = mono ? g.monoCore[l].offset : lfoCore[l].offset; // display only
    }
    const bool firstEval = (lfoAge[l] == 0.0f);
    const float gateAge = lfoGateAge (lfoAge[l], delay, delayScale, dt);
    const bool seedSmooth = firstEval && classic;
    const bool smooth = P (li.smooth) >= 0.5f;
    float fadeAmount = 1.0f;
    if ((!smooth || delayScale > 0.0f) && gateAge < delay)
        fadeAmount = 0.0f;
    else if (!smooth && fade > 0.0f)
        fadeAmount = clamp01 ((gateAge - delay) / fade);
    const float swing = li.swing >= 0 ? clamp01 (P (li.swing) * 0.01f) : 0.0f;
    const int dir = static_cast<int> (P (li.direction) + 0.5f);
    const CompiledShape* custom = (shape == 12 && g.lfoContent != nullptr && g.lfoContent->lfo[static_cast<size_t> (l)].present) ? &g.lfoContent->lfo[static_cast<size_t> (l)] : nullptr;
    pos = lfoEnvelopeHoldPosition (pos, syncType, custom);
    pos0 = lfoEnvelopeHoldPosition (pos0, syncType, custom);
    auto shapeAt = [&] (float u, bool wrap) -> float // 0 .. 1
    {
        if (g.shapeScratch != nullptr)
            return lfoShapeAt (shape, u, wrap, swing, dir, custom, src, *g.shapeScratch, noteSerial + static_cast<uint32_t> (l));
        return evalLfoShapeFallback (shape, u, wrap, swing, dir, custom, src, noteSerial + static_cast<uint32_t> (l));
    };
    const bool holdPoint0 = g.base[pidx->classicMatrixTransfer] >= 0.5f && custom != nullptr && dir == 0;
    const bool wrap = syncType <= 1;
    auto lane = [&] (float sign, float& smoothed) -> float
    {
        const float s = shapeAt (pos + sign * stereo, wrap);
        float out = s;
        if (fadeAmount < 1.0f)
        {
            const float u0Raw = pos0 + sign * stereo;
            const float u0Phase = lfoShapePhase (wrap ? u0Raw - ffloor (u0Raw) : clamp01 (u0Raw), swing, dir);
            const float s0 = (holdPoint0 && u0Phase <= 0.0f) ? evaluateCustomStartY (*custom, src) : shapeAt (u0Raw, wrap);
            out = lerp (s0, s, fadeAmount);
        }
        float v = 2.0f * out - 1.0f;
        if (smooth)
        {
            const float rawSmoothMs = P (li.smoothTime);
            const float effSmoothMs = (classic && rawSmoothMs > 800.0f) ? 800.0f * std::exp2 (3.20f * clamp01 ((rawSmoothMs - 800.0f) * 0.005f)) : rawSmoothMs;
            const float half = 0.2f * effSmoothMs * 0.001f; // half life of the one pole
            if (half >= 0.0002f && !seedSmooth)
                smoothed += (v - smoothed) * (1.0f - std::exp2 (-dt / half));
            else
                smoothed = v;
            v = smoothed;
        }
        else
            smoothed = v;
        return v;
    };
    const float left = lane (1.0f, lfoSmoothL[l]);
    valueRight = stereo != 0.0f ? lane (-1.0f, lfoSmoothR[l]) : left;
    if (stereo == 0.0f)
        lfoSmoothR[l] = lfoSmoothL[l];
    return left;
}

void Voice::fillOscPart (int o, OscPart& op, uint32_t fields) noexcept
{
    // the expressions of Voice::tick as they were, on the keys of oscillator o (and the stereo spread of the master, a plain value), one block per OscField group: a field reads only the keys
    // of its own group (the table of oscFieldMasks () lists them; test_voice_opt.cpp touches every key alone and compares with the whole part)
    const OscIdx& oi = pidx->osc[o];
    const LibKeys& lk = *libk[o];
    if ((fields & kOfRoute) != 0)
    {
        op.dest = static_cast<int> (P (oi.destination) + 0.5f);
        op.blend = oi.filterBlend >= 0 ? clamp01 (P (oi.filterBlend) * 0.01f) : 0.0f;
        op.blendCos = op.dest == 5 ? std::cos (op.blend * 1.5707963f) : 1.0f;
        op.blendSin = op.dest == 5 ? std::sin (op.blend * 1.5707963f) : 0.0f;
        op.send[0] = oi.bus1Send >= 0 ? std::max (0.0f, P (oi.bus1Send) * 0.01f) : 0.0f;
        op.send[1] = oi.bus2Send >= 0 ? std::max (0.0f, P (oi.bus2Send) * 0.01f) : 0.0f;
        op.envSel = std::clamp (static_cast<int> (P (oi.env) + 0.5f), 0, 4);
    }
    if ((fields & kOfWt) != 0)
        op.wtChoice = std::clamp (static_cast<int> (P (oi.wavetable) + 0.5f), 0, kNumWavetableChoices - 1);
    if ((fields & kOfPitch) != 0)
    {
        op.track = P (oi.pitchTrack) >= 0.5f;
        op.bendTrack = P (oi.bendTrack) >= 0.5f;
        op.fixedNote = P (oi.fixedPitch);
        op.pmode = static_cast<int> (P (lk.idx[lk_pitchMode]) + 0.5f);
        const float coarse = P (oi.pitchCoarse);
        op.rawCoarseSemis = coarse;
        float coarseSemis = coarse;
        if (op.pmode == 1)
            coarseSemis = 12.0f * std::log2 (std::max (1.0f, 1.0f + ffloor (coarse)));
        else if (op.pmode == 2 && gl->base[pidx->classicMatrixTransfer] >= 0.5f)
        {
            // imported Ratio mode: the coarse is the ratio r minus 1 in the knob domain of the source (a modulation adds to r): r >= 1 plays r times the note, r < 1 plays 2^(r - 1), r floored at -1
            const float r = std::max (coarse + 1.0f, -1.0f);
            coarseSemis = r >= 1.0f ? 12.0f * std::log2 (r) : 12.0f * (r - 1.0f);
        }
        else if (op.pmode == 2)
            coarseSemis = coarse >= 0.0f ? 12.0f * std::log2 (1.0f + coarse) : 12.0f * std::log2 (1.0f / (1.0f - coarse));
        op.coarseSemis = coarseSemis;
        op.ratioSrc = op.pmode == 2 ? static_cast<int> (P (lk.idx[lk_ratioSrc]) + 0.5f) - 1 : -1;
        op.transposeSnap = static_cast<int> (P (oi.transposeSnap) + 0.5f);
        op.transpose = P (oi.transpose) + 12.0f * octaveSteps (P (oi.octaveMod)); // the imported Octave knob modulation moves whole octaves, rounded at steps of 1.1
        op.tune001 = P (oi.tune) * 0.01f;
    }
    if ((fields & kOfFrame) != 0)
    {
        op.frame = clamp01 (P (oi.frame) * 0.01f);
        op.frameSpread = std::clamp (P (oi.frameSpread) * 0.01f, -1.0f, 1.0f);
    }
    if ((fields & kOfLevel) != 0)
    {
        op.level = std::max (0.0f, P (oi.level) * 0.01f);
        if (gl->base[pidx->classicMatrixTransfer] >= 0.5f)
            op.level = std::min (op.level, 1.0f);
        op.pan = P (oi.pan) * 0.01f;
        op.panRight = PR (oi.pan) * 0.01f;
    }
    if ((fields & kOfUni) != 0)
    {
        op.voicesRaw = static_cast<int> (P (oi.uniVoices) + 0.5f);
        const float detune = clamp01 (P (oi.uniDetune) * 0.01f);
        op.detuneSemis = detune * std::max (P (oi.uniRange), 0.0f);
        op.curve = P (oi.uniCurve);
        op.blendShape = std::clamp (P (oi.uniBlendShape) * 0.01f, -1.0f, 1.0f);
        op.stack = static_cast<int> (P (oi.uniStack) + 0.5f);
        op.stackRepeat = static_cast<int> (P (oi.uniStackRepeat) + 0.5f);
        op.mode = static_cast<int> (P (oi.uniMode) + 0.5f);
        op.spread = clamp01 (P (oi.uniSpread) * 0.01f) * clamp01 (gl->base[pidx->master.stereoSpread] * 0.01f);
        op.uniBlend = clamp01 (P (oi.uniBlend) * 0.01f);
        op.law = oi.uniLaw >= 0 ? static_cast<int> (gl->base[oi.uniLaw] + 0.5f) : 0;
    }
    if ((fields & kOfWarp) != 0)
    {
        op.warp[0] = static_cast<int> (P (oi.warpType) + 0.5f);
        op.warpAmount[0] = clamp01 (P (oi.warpAmount) * 0.01f);
        op.warpPhase[0] = P (oi.warpPhase) * (1.0f / 360.0f);
        op.warpSpread[0] = std::clamp (P (oi.warpSpread) * 0.01f, -1.0f, 1.0f);
        op.warp[1] = static_cast<int> (P (oi.warp2Type) + 0.5f);
        op.warpAmount[1] = clamp01 (P (oi.warp2Amount) * 0.01f);
        op.warpPhase[1] = P (oi.warp2Phase) * (1.0f / 360.0f);
        op.warpSpread[1] = std::clamp (P (oi.warp2Spread) * 0.01f, -1.0f, 1.0f);
    }
    if ((fields & kOfMorph) != 0)
    {
        op.morphType = static_cast<int> (P (lk.idx[lk_morphType]) + 0.5f);
        op.morphAmount = clamp01 (P (lk.idx[lk_morphAmount]) * 0.01f);
        op.morphSpread = std::clamp (P (lk.idx[lk_morphSpread]) * 0.01f, -1.0f, 1.0f);
        op.smooth = P (lk.idx[lk_smooth]) >= 0.5f;
        op.remapOn = P (lk.idx[lk_remapOn]) >= 0.5f;
        op.remapSlot = std::clamp (static_cast<int> (P (lk.idx[lk_remapSlot]) + 0.5f), 0, kNumRemapSlots - 1);
        op.remapRise = P (lk.idx[lk_remapRise]);
        op.remapFall = P (lk.idx[lk_remapFall]);
    }
    if ((fields & kOfLib) != 0)
        op.libValid = false;
}

void Voice::evaluateVoiceControl (const TickGlobals& g) noexcept
{
    const VoiceCtlIdx& v = pidx->vctl;
    if (v.length < 0)
        return;
    if (! v.enabled (g.base))
    {
        vc = VoiceCtl {};
        vcStep = -1;
        src[kSrcVoiceIndex] = src[kSrcVoiceMod1] = src[kSrcVoiceMod2] = 0.0f;
        return;
    }
    const int length = std::clamp (static_cast<int> (g.base[v.length] + 0.5f), 1, 8);
    const int step = static_cast<int> ((sequence - 1u) % static_cast<uint32_t> (length));
    vcStep = step;
    auto val = [&] (int k) { return g.base[v.step[step][k]]; };
    const float rp = g.base[v.randPan] * 0.01f, rc = g.base[v.randCutoff] * 0.01f, re = g.base[v.randEnv] * 0.01f;
    const float rd = g.base[v.randDetune] * (g.base[v.rand10x] >= 0.5f ? 10.0f : 1.0f);
    vc.pan = val (0) * 0.01f + vcRand[0] * rp;
    vc.detuneSemis = (val (1) + vcRand[3] * rd) * 0.01f;
    vc.cutoffSemis = (val (2) * 0.01f + vcRand[1] * rc) * 36.0f;
    vc.envFactor = std::pow (4.0f, val (3) * 0.01f + vcRand[2] * re);
    vc.mod1 = val (4) * 0.01f;
    vc.mod2 = val (5) * 0.01f;
    vc.index = length > 1 ? static_cast<float> (step) / static_cast<float> (length - 1) : 0.0f;
    for (int k = 0; k < 5; ++k)
        vc.mask[k] = g.base[v.osc[k]] >= 0.5f;
    // the scalings (25 .. 400 %): the envelope times follow the percentage, the LFO rate is the inverse of it in Percent mode and the percentage in Rate mode
    vc.envFactor *= g.base[v.scaleEnv] * 0.01f;
    vc.lfoFactor = v.lfoFactor (g.base);
}

// A routed BeatSync LFO can leave its initial hold between two matrix ticks.
// Split only this voice, at the nearest audio frame. Track time from the actual
// note-on, in musical units, so host block boundaries and tempo changes do not
// move the deadline. Several gates in one period are visited in order.
void Voice::planLfoSpan (const TickGlobals& g, int periodPos) noexcept
{
    spanStart = periodPos == spanEnd ? static_cast<uint8_t> (periodPos) : 0;
    spanEnd = kControlPeriod;
    if (g.base[pidx->classicMatrixTransfer] < 0.5f)
        return;

    const double scale = g.bpm / 120.0;
    if (scale <= 0.0)
        return;
    unsigned lanes = 0;
    for (int l = 0; l < 10; ++l)
        if (g.usedSources.test (srcLfo (l)))
            lanes |= 1u << l;
    while (lanes != 0)
    {
        const int l = __builtin_ctz (lanes);
        lanes &= lanes - 1;
        const LfoIdx& li = pidx->lfo[l];
        const float delayMs = P (li.delay);
        const int sync = static_cast<int> (P (li.sync) + 0.5f);
        if (delayMs <= 0.0f || sync < 1 || sync > 3)
            continue;
        spanStart = static_cast<uint8_t> (periodPos);
        const float delay = delayMs * 0.001f;
        const double left = (delayMs * 0.001 - syncedDelayTime) * g.sampleRate / scale;
        if (left < 0.5)
        {
            // The chosen sample may round to just before the floating-point deadline.
            lfoAge[l] = std::max (lfoAge[l], delay);
            lfoCore[l].age = std::max (lfoCore[l].age, delay);
        }
        else
        {
            // Derive the waiting clock from the note, including a partial first
            // tick. Repeated float additions can drift by a sample on long waits.
            lfoCore[l].age = lfoAge[l] = static_cast<float> (syncedDelayTime);
            if (left < spanEnd - periodPos)
                spanEnd = static_cast<uint8_t> (periodPos + std::lround (left));
        }
    }
    syncedDelayTime += (spanEnd - periodPos) * scale / g.sampleRate;
}

void Voice::tick (const TickGlobals& g, int voiceIndex, int periodPos) noexcept
{
    SB_SECTION (sections::tickOther);
    nextControlSample = static_cast<uint8_t> (periodPos);
    gl = &g;
    index = voiceIndex;
    auto* const readout = g.voiceReadout != nullptr ? &g.voiceReadout[index] : nullptr;
    const ParamIndex& pi = *pidx;
    planLfoSpan (g, periodPos);
    ampRampStart = fresh && g.base[pi.classicMatrixTransfer] >= 0.5f ? nextControlSample : spanStart;
    ampRampEnd = spanEnd;
    const double dt = (spanEnd - spanStart) / g.sampleRate;
    const float fdt = static_cast<float> (dt);
    // the parameter reads of this function with the snapshot and the delta arrays in locals: a call between two reads (modulatedSlow, an oscillator
    // update) no longer forces this->modP and gl->base to be loaded again. These hide the members P () and PR () inside tick (); the same values.
    const float* const pBase = g.base;
    const float* const pMod = modP;
    const float* const pModR = modRP;
    const auto P = [this, pBase, pMod] (int idx) noexcept { return readParam (pBase, pMod, idx); };
    const auto PR = [this, pBase, pModR] (int idx) noexcept { return readParam (pBase, pModR, idx); };
    // the Fade In of a random LFO (an imported Rise): its output grows linearly from the bottom of its range (the unipolar value is scaled by the fade) over the fade time, counted from the start of the note
    const auto rlfoFade = [this, &pi, &P] (int r) noexcept -> float
    {
        const int fi = pi.rlfo[r].fadeIn;
        const float t = fi >= 0 ? P (fi) * 0.001f : 0.0f;
        return t > 0.0f ? std::clamp (voiceAge / t, 0.0f, 1.0f) : 1.0f;
    };

    // ---- pitch of the note
    const MasterIdx& mi = pi.master;
    bool glideStarted = false;
    if (glideTime < 0.0f)
    {
        float t = P (mi.portTime) * 0.001f; // the modulated time (the first period of a note reads it once more after its matrix, below)
        if (g.base[mi.portScaled] >= 0.5f)
            t *= std::min(std::fabs (glideOffset) / 12.0f, 4.0f);
        glideTime = t;
        glideSlope = g.base[mi.portSlope];
        glideElapsed = 0.0f;
        if (!(t > 0.0f))
            glideOffset = 0.0f;
        else
        {
            glideStart = glideOffset;
            glideStarted = glideOffset != 0.0f;
        }
    }
    if (glideOffset != 0.0f && glideTime > 0.0f)
    {
        glideElapsed += fdt;
        const float x = clamp01 (glideElapsed / glideTime);
        glideOffset = glideStart * (1.0f - powerShape (x, -glideSlope * 0.5f));
        if (x >= 1.0f)
            glideOffset = 0.0f;
    }
    const float bend = g.channelBendSemis != nullptr ? g.channelBendSemis[chan & 15] : 0.0f;
    // the tuned note follows the tuning (A4, scale, MTS-ESP) with a 20 ms one pole: a retuned note glides, a new note starts on its value
    if (g.tunedNotes != nullptr && !g.tuningNoteOnOnly)
    {
        const float target = g.tunedNotes[keyNum & 127];
        if (target == target)
            {
                if (tuneCoefDt != fdt)
                {
                    tuneCoefDt = fdt;
                    tuneCoef = 1.0f - std::exp (-fdt / 0.02f); // the same value every period
                }
                tuneTrack += (target - tuneTrack) * tuneCoef;
            }
    }
    // the master transpose and tune are added after the matrix of this period (noteSemis below): a slot on master.tune moves the pitch like one on an oscillator tune
    float noteSemisKnobless = tuneTrack + glideOffset + bend + tuneExpr;
    lastSemis = tuneTrack + glideOffset;

    if (g.baseEpoch == 0 || !vcCacheValid || vcCacheEpoch != g.baseEpoch || vcCacheSequence != sequence) // epoch 0: the caller gives no epoch, nothing is kept
    {
        evaluateVoiceControl (g);
        vcCacheValid = true;
        vcCacheEpoch = g.baseEpoch;
        vcCacheSequence = sequence;
    }
    auto envSettings = [&] (int e, EnvSettings& s, bool finalise)
    {
        const EnvIdx& ei = pi.env[e];
        legatoInv[e] = ei.legatoInverted >= 0 && g.base[ei.legatoInverted] >= 0.5f;
        if (ei.units >= 0 && g.base[ei.units] >= 0.5f) // beat units: the times follow the host tempo
        {
            const float spb = 60.0f / static_cast<float> (std::max (g.bpm, 1.0));
            s.delay = P (ei.delayBeats) * spb;
            s.attack = P (ei.attackBeats) * spb;
            s.hold = P (ei.holdBeats) * spb;
            s.decay = P (ei.decayBeats) * spb;
            s.release = P (ei.releaseBeats) * spb;
        }
        else
        {
            s.delay = P (ei.delay) * 0.001f;
            s.attack = P (ei.attack) * 0.001f;
            s.hold = P (ei.hold) * 0.001f;
            s.decay = P (ei.decay) * 0.001f;
            s.release = P (ei.release) * 0.001f;
        }
        s.sustain = clamp01 (P (ei.sustain) * 0.01f);
        if (g.base[pi.classicMatrixTransfer] >= 0.5f)
            s.sustain *= s.sustain;
        s.attackCurve = -P (ei.attackCurve);
        s.decayCurve = P (ei.decayCurve);
        s.releaseCurve = P (ei.releaseCurve);
        if (finalise)
            envLen[e][0] = s.attack + s.delay, envLen[e][1] = s.hold, envLen[e][2] = s.decay, envLen[e][3] = s.release, envLen[e][4] = s.attack, envLen[e][5] = s.delay;
        s.delay *= vc.envFactor;
        s.attack *= vc.envFactor;
        s.hold *= vc.envFactor;
        s.decay *= vc.envFactor;
        s.release *= vc.envFactor;
        if (e == 0 && g.base[pi.classicMatrixTransfer] >= 0.5f)
        {
            // The imported amplitude segments count whole samples. The named
            // 1 ms attack spans 44, 47 and 95 samples at 44.1, 48 and 96 kHz.
            const auto wholeSamples = [&g] (float seconds)
            {
                return static_cast<float> (std::floor (std::nextafter (seconds, 0.0f) * g.sampleRate) / g.sampleRate);
            };
            s.attack = wholeSamples (s.attack);
            s.release = wholeSamples (s.release);
        }
    };
    // the velocity and note sources read through their curves (content.curves); with curve.velocity.legato / curve.note.legato a legato transition glides with master.portamento.time
    const CompiledModCurve* velCurve = g.lfoContent != nullptr ? &g.lfoContent->velocityCurve : nullptr;
    const bool classicVelocitySource = g.base[pi.classicMatrixTransfer] >= 0.5f;
    const float velocityTarget = classicVelocitySource ? classicVelocity (vel, velCurve) : vel;
    const CompiledModCurve* noteCurve = g.lfoContent != nullptr ? &g.lfoContent->noteCurve : nullptr;
    const bool velGlide = mi.curveVelLegato >= 0 && g.base[mi.curveVelLegato] >= 0.5f, noteGlide = mi.curveNoteLegato >= 0 && g.base[mi.curveNoteLegato] >= 0.5f;
    const float portSeconds = g.base[mi.portTime] * 0.001f;
    // ---- a note starts with its constant sources already in the matrix (the interpolation of a voice is reset to the new value at a note
    //      start), so an envelope time that a macro or the velocity modulates is read modulated at the very first period
    if (fresh)
    {
        clearMod();
        std::fill (std::begin (src), std::end (src), 0.0f);
        for (int m = 0; m < kNumMacros; ++m)
            src[srcMacro (m)] = g.macro[m];
        src[kSrcVelocity] = curvedSource (velocityTarget, classicVelocitySource ? nullptr : velCurve, velCurved, velGlide, fdt, portSeconds);
        src[kSrcNote] = curvedSource (std::clamp ((lastSemis + bend) * (1.0f / 127.0f), 0.0f, 1.0f), noteCurve, noteCurved, noteGlide, fdt, portSeconds);
        src[kSrcAftertouch] = g.channelAftertouch != nullptr ? g.channelAftertouch[chan & 15] : 0.0f;
        src[kSrcModWheel] = g.channelModWheel != nullptr ? g.channelModWheel[chan & 15] : 0.0f;
        src[kSrcRandom] = randomPerNote;
        src[kSrcSlide] = slide;
        src[kSrcVoiceIndex] = vc.index;
        src[kSrcVoiceMod1] = vcStep >= 0 ? 0.5f + 0.5f * vc.mod1 : 0.0f;
        src[kSrcVoiceMod2] = vcStep >= 0 ? 0.5f + 0.5f * vc.mod2 : 0.0f;
        src[kSrcNoteOnAlt1] = altParity ? 1.0f : 0.0f;
        src[kSrcNoteOnAlt2] = altParity ? 0.0f : 1.0f;
        src[kSrcNoteOnRand2] = rand2;
        src[kSrcNoteOnRandDiscrete] = randDiscrete;
        src[kSrcFixed] = 1.0f;
        std::copy (std::begin (src), std::end (src), std::begin (srcR));
        EvalContext ctx;
        ctx.src = src;
        ctx.srcR = srcR;
        ctx.global = false;
        if (vcStep < 0) ctx.sourceMask = voiceControlBypassMask();
        ctx.delta = mod.data();
        ctx.deltaRight = modR.data();
        ctx.touched = touched;
        ctx.numTouched = &numTouched;
        ctx.maxTouched = kNumModSlots;
        ctx.state = slotState;
        ctx.dt = 0.0f;
        ctx.bpm = g.bpm;
        ctx.voiceAge = voiceAge;
        ctx.reference = g.referenceControl;
        { SB_SECTION (sections::tickMatrix); g.matrix->evaluate (ctx); }
        // the control rate envelopes are evaluated for the same chunk as the note start: as sources they already have their value at the end of the first step
        for (int e = 0; e < 6; ++e)
        {
            Envelope tmp = env[e];
            EnvSettings es;
            envSettings (e, es, false);
            const float v = tmp.advance (es, dt);
            src[srcEnv (e)] = v * v;
        }
        std::copy (std::begin (src), std::end (src), std::begin (srcR));
        clearMod();
        { SB_SECTION (sections::tickMatrix); g.matrix->evaluate (ctx); }
        if (glideStarted && glideStart != 0.0f) // the portamento time of a new note is read modulated (a slot on master.portamento.time: velocity, a macro, the wheel)
        {
            float t = P (mi.portTime) * 0.001f;
            if (g.base[mi.portScaled] >= 0.5f)
                t *= std::min (std::fabs (glideStart) / 12.0f, 4.0f);
            if (t != glideTime)
            {
                const float before = glideOffset;
                glideTime = t;
                glideOffset = t > 0.0f ? glideStart * (1.0f - powerShape (clamp01 (glideElapsed / t), -glideSlope * 0.5f)) : 0.0f;
                noteSemisKnobless += glideOffset - before; // the pitch of this first period follows the modulated time too
                lastSemis += glideOffset - before;
            }
        }
    }
    // ---- envelopes (times read with last period's modulation)
    {
    SB_SECTION (sections::tickEnvLfo);
    const bool envFromCache = g.baseEpoch != 0 && envCacheValid && envCacheEpoch == g.baseEpoch && envCacheBpm == g.bpm && numTouched == 0 && !fresh;
    // V1: an envelope none of whose keys a slot touched keeps the settings it derived from the parameters alone (the keys of the other groups may be modulated). A legato note
    // (Voice::legatoTo) clears envCacheValid, because the key of envFromCache has no note sequence (test_voice_legato_env.cpp); the per envelope cache below is used only
    // where envFromCache is not, and is keyed on the factor itself.
    lastTouchedGroups = g.referenceControl ? ~0u : touchedGroups();
    const uint32_t envTouched = lastTouchedGroups;
    uint32_t envFactorBits;
    std::memcpy (&envFactorBits, &vc.envFactor, 4);
    const uint32_t envTick = periodPos != 0 && !fresh ? tickCount - 1 : tickCount;
    // the amplitude envelope of every powered source: bit s = Env s; Env 2 .. Env 4 that gate a source run every period
    int gateMask = 0;
    {
        const auto gate = [&] (int on, int env) noexcept
        {
            if (P (on) >= 0.5f)
                gateMask |= 1 << std::clamp (static_cast<int> (P (env) + 0.5f), 0, 4);
        };
        for (int o = 0; o < 4; ++o)
            gate (pi.osc[o].on, pi.osc[o].env);
        gate (pi.noise.on, pi.noise.env);
        gateMask &= ~3;
    }
    gateEnvMask = gateMask;
    for (int e = 0; e < 6; ++e)
    {
        // tier low: an envelope (not the amplitude envelope) that no slot reads is advanced every fourth period (staggered) by four periods
        const bool decimated = (g.economy & kEconomyControl) != 0 && !fresh && e > 0 && (gateMask & (2 << e)) == 0 && !g.usedSources.test (srcEnv (e));
        const bool skipped = decimated && ((envTick + static_cast<uint32_t> (e)) & 3u) != 0u; // envOut keeps its last value
        EnvSettings s;
        if (envFromCache)
        {
            if (skipped)
                continue;
            s = envCache[e];
        }
        else
        {
            const bool envUntouched = (envTouched & (1u << (kGroupEnv + e))) == 0;
            uint32_t setFactorBits;
            std::memcpy (&setFactorBits, &envSetFactor[e], 4);
            if (!fresh && envUntouched && envSetOk[e] && g.baseEpoch != 0 && envSetEpoch[e] == g.baseEpoch && envSetBpm[e] == g.bpm && setFactorBits == envFactorBits)
            {
                // envCache[e], envLen[e] and legatoInv[e] hold what envSettings () gives now (the same keys, epoch, tempo and factor)
                if (skipped)
                    continue;
                s = envCache[e];
            }
            else
            {
                envSettings (e, s, true);
                envSetOk[e] = !fresh && envUntouched;
                if (envSetOk[e])
                    s.fillDens(); // V13: settings that are kept get the denominators of their curves once
                envCache[e] = s;
                envSetEpoch[e] = g.baseEpoch;
                envSetBpm[e] = g.bpm;
                envSetFactor[e] = vc.envFactor;
                if (skipped)
                    continue;
            }
        }
        const bool linearAmpEnv = (g.base[pi.classicMatrixTransfer] >= 0.5f);
        if (fresh && e == 0)
        {
            const float v0 = env[0].advance (s, 0.0); // the level at the note's first sample
            envStart = linearAmpEnv ? v0 : v0 * v0;
        }
        const double stepDt = e == 0 && ampRampStart > 0 ? (spanEnd - ampRampStart) / g.sampleRate
            : (decimated ? 4.0 * dt : dt);
        if (e == 0 && linearAmpEnv && !killFading)
        {
            if (env[e].fineStage() == Envelope::release)
                setAmpRampEnd (s.release);
            else if (env[e].fineStage() == Envelope::attack && s.sustain == 1.0f)
                setAmpRampEnd (s.attack);
        }
        const float v = env[e].advance (s, stepDt);
        envOut[e] = linearAmpEnv ? v : v * v;
    }
    if (!envFromCache)
    {
        envCacheValid = numTouched == 0 && !fresh; // settings read with modulation are not the ones of the parameters alone
        envCacheEpoch = g.baseEpoch;
        envCacheBpm = g.bpm;
    }
    // ---- LFOs
    // Economy group Control (tier low): an LFO that no slot reads only feeds the display, so it is evaluated every fourth period (staggered) over four periods' time
    // instead of every period: the phase and the fade keep their pace, the display gets a value 1.4 ms old at most.
    if (periodPos == 0 || fresh)
        ++tickCount;
    // An LFO no slot reads feeds only the display, which reads the newest voice: the other voices advance its clock and its age (the audio of an LFO that is used later starts from the
    // right phase) and skip the shape and the smoothing; the first evaluation after that starts the smoothing at the value. A voice that starts evaluates everything.
    const bool displayOnlyNewest = g.lfoDisplaySkip && !g.referenceControl && !fresh && noteSerial != g.newestSerial;
    for (int l = 0; l < 10; ++l)
    {
        if ((g.economy & kEconomyControl) != 0 && !fresh && !g.usedSources.test (srcLfo (l)))
        {
            if (((tickCount + static_cast<uint32_t> (l)) & 3u) != 0u)
                continue; // lfoOut / lfoOutR keep their last values
            if (displayOnlyNewest)
                lfoValue (l, g, lfoOutR[l], 4, true);
            else
                lfoOut[l] = g.referenceControl ? lfoValueReference (l, g, lfoOutR[l], 4) : lfoValue (l, g, lfoOutR[l], 4);
            continue;
        }
        if (displayOnlyNewest && !g.usedSources.test (srcLfo (l)))
        {
            lfoValue (l, g, lfoOutR[l], 1, true);
            continue;
        }
        lfoOut[l] = g.referenceControl ? lfoValueReference (l, g, lfoOutR[l]) : lfoValue (l, g, lfoOutR[l]);
    }
    for (int r = 0; r < 4; ++r)
    {
        // tier low: a random LFO that no slot reads is stepped every fourth period (staggered) by four periods' worth of cycles
        int steps = 1;
        if ((g.economy & kEconomyControl) != 0 && !fresh && !g.usedSources.test (srcRlfo (r)) && !g.usedSources.test (srcRlfoY (r)))
        {
            if (((tickCount + static_cast<uint32_t> (r)) & 3u) != 0u)
                continue; // rlfoOut / rlfoOutR keep their last values
            steps = 4;
        }
        const float fdtS = fdt * static_cast<float> (steps);
        const RlfoIdx& ri = pi.rlfo[r];
        const bool classicLfo = g.base[pi.classicMatrixTransfer] >= 0.5f; // the attractors of the imported mode run its laws
        if (g.referenceControl)
        {
            const int syncType = static_cast<int> (P (ri.syncType) + 0.5f);
            if (syncType == 1 && g.rlfoValue != nullptr && !(classicLfo && (static_cast<int> (P (ri.style) + 0.5f) == 3 || static_cast<int> (P (ri.style) + 0.5f) == 4)))
            {
                rlfoOut[r] = rlfoOutR[r] = g.rlfoValue[r];
                rlfoOutY[r] = rlfoOutYR[r] = g.rlfoValueY != nullptr ? g.rlfoValueY[r] : -1.0f;
            }
            else
            {
                const int sync = static_cast<int> (P (ri.sync) + 0.5f);
                const float rate = vc.lfoFactor * lfoRateHz (sync, P (ri.rate), static_cast<int> (P (ri.division) + 0.5f), g.bpm, g.concertA, lastSemis, P (ri.keyTranspose), P (ri.keyTune));
                const int style = static_cast<int> (P (ri.style) + 0.5f);
                if (syncType == 1 && classicLfo && (style == 3 || style == 4)) { rlfo[r].classicClock (freeAttractorStartAt (style, g.rlfoUnits, r), 0.0f); rlfoR[r].classicClock (freeAttractorStartAt (style, g.rlfoUnits, r), 0.0f); }
                const float smoothFraction = ri.smooth >= 0 ? 0.01f * P (ri.smooth) : 0.0f;
                rlfo[r].setSmooth (smoothFraction);
                rlfoR[r].setSmooth (smoothFraction);
                rlfoOut[r] = rlfo[r].advance (style, rate * fdtS, classicLfo);
                rlfoOutY[r] = rlfo[r].yOutput();
                // stereo: the right lane has random numbers of its own
                const bool stereoLfo = ri.stereo >= 0 && g.base[ri.stereo] >= 0.5f;
                rlfoOutR[r] = stereoLfo ? rlfoR[r].advance (style, rate * fdtS, classicLfo) : rlfoOut[r];
                rlfoOutYR[r] = stereoLfo ? rlfoR[r].yOutput() : rlfoOutY[r];
            }
            continue;
        }
        // V3: the same with the keys and the rate of the random LFO kept while their inputs are the same and no slot touched its keys
        RlfoSettings& rs = rlfoSet[r];
        uint32_t factorBits, concertABits;
        std::memcpy (&factorBits, &vc.lfoFactor, 4);
        std::memcpy (&concertABits, &g.concertA, 4);
        const bool untouched = (lastTouchedGroups & (1u << (kGroupRlfo + r))) == 0;
        if (!(rs.ok && untouched && g.baseEpoch != 0 && rs.epoch == g.baseEpoch && rs.bpm == g.bpm && rs.factorBits == factorBits && rs.concertABits == concertABits))
        {
            rs.syncType = static_cast<int> (P (ri.syncType) + 0.5f);
            rs.sync = static_cast<int> (P (ri.sync) + 0.5f);
            rs.rateKnob = P (ri.rate);
            rs.division = static_cast<int> (P (ri.division) + 0.5f);
            rs.keyTranspose = P (ri.keyTranspose);
            rs.keyTune = P (ri.keyTune);
            rs.rate = vc.lfoFactor * lfoRateHz (rs.sync, rs.rateKnob, rs.division, g.bpm, g.concertA, lastSemis, rs.keyTranspose, rs.keyTune);
            rs.style = static_cast<int> (P (ri.style) + 0.5f);
            rs.stereo = ri.stereo >= 0 && g.base[ri.stereo] >= 0.5f;
            rs.ok = untouched;
            rs.epoch = g.baseEpoch;
            rs.bpm = g.bpm;
            rs.factorBits = factorBits;
            rs.concertABits = concertABits;
        }
        if (rs.syncType == 1 && g.rlfoValue != nullptr && !(classicLfo && (rs.style == 3 || rs.style == 4)))
        {
            rlfoOut[r] = rlfoOutR[r] = g.rlfoValue[r];
            rlfoOutY[r] = rlfoOutYR[r] = g.rlfoValueY != nullptr ? g.rlfoValueY[r] : -1.0f;
        }
        else
        {
            const float rate = rs.sync == 4 ? vc.lfoFactor * lfoRateHz (rs.sync, rs.rateKnob, rs.division, g.bpm, g.concertA, lastSemis, rs.keyTranspose, rs.keyTune) : rs.rate;
            if (rs.syncType == 1 && classicLfo && (rs.style == 3 || rs.style == 4)) { rlfo[r].classicClock (freeAttractorStartAt (rs.style, g.rlfoUnits, r), 0.0f); rlfoR[r].classicClock (freeAttractorStartAt (rs.style, g.rlfoUnits, r), 0.0f); }
            const float smoothFraction = ri.smooth >= 0 ? 0.01f * P (ri.smooth) : 0.0f;
            rlfo[r].setSmooth (smoothFraction);
            rlfoR[r].setSmooth (smoothFraction);
            rlfoOut[r] = rlfo[r].advance (rs.style, rate * fdtS, classicLfo);
            rlfoOutY[r] = rlfo[r].yOutput();
            // stereo: the right lane has random numbers of its own
            rlfoOutR[r] = rs.stereo ? rlfoR[r].advance (rs.style, rate * fdtS, classicLfo) : rlfoOut[r];
            rlfoOutYR[r] = rs.stereo ? rlfoR[r].yOutput() : rlfoOutY[r];
        }
    }

    }
    // ---- sources
    {
    SB_SECTION (sections::tickSources);
    std::fill (std::begin (src), std::end (src), 0.0f);
    for (int e = 0; e < 6; ++e)
        src[srcEnv (e)] = envOut[e];
    for (int l = 0; l < 10; ++l)
        src[srcLfo (l)] = 0.5f + 0.5f * lfoOut[l];
    for (int r = 0; r < 4; ++r)
        src[srcRlfo (r)] = (0.5f + 0.5f * rlfoOut[r]) * rlfoFade (r);
    for (int r = 0; r < 4; ++r)
        src[srcRlfoY (r)] = (0.5f + 0.5f * rlfoOutY[r]) * rlfoFade (r);
    for (int m = 0; m < kNumMacros; ++m)
        src[srcMacro (m)] = g.macro[m];
    src[kSrcVelocity] = curvedSource (velocityTarget, classicVelocitySource ? nullptr : velCurve, velCurved, velGlide, fdt, portSeconds);
    src[kSrcNote] = curvedSource (std::clamp ((lastSemis + bend) * (1.0f / 127.0f), 0.0f, 1.0f), noteCurve, noteCurved, noteGlide, fdt, portSeconds);
    curveFresh = false;
    src[kSrcAftertouch] = g.channelAftertouch != nullptr ? g.channelAftertouch[chan & 15] : 0.0f;
    src[kSrcPitchWheel] = 0.5f + 0.5f * (mi.bendRange >= 0 && g.base[mi.bendRange] > 0.0f && g.channelBendSemis != nullptr ? std::clamp (bend / g.base[mi.bendRange], -1.0f, 1.0f) : 0.0f);
    src[kSrcModWheel] = g.channelModWheel != nullptr ? g.channelModWheel[chan & 15] : 0.0f;
    src[kSrcRandom] = randomPerNote;
    src[kSrcLift] = released ? releaseVel : 0.5f;
    src[kSrcReleaseVelocity] = released ? releaseVel : 0.5f;
    src[kSrcSlide] = slide;
    { const float n12 = (lastSemis + bend) * (1.0f / 12.0f); src[kSrcOctNote] = n12 - ffloor (n12); }
    src[kSrcPolyAftertouch] = polyPressure;
    src[kSrcVoiceIndex] = vc.index;
    src[kSrcVoiceMod1] = vcStep >= 0 ? 0.5f + 0.5f * vc.mod1 : 0.0f;
    src[kSrcVoiceMod2] = vcStep >= 0 ? 0.5f + 0.5f * vc.mod2 : 0.0f;
    src[kSrcOscA] = srcLevel[0];
    src[kSrcOscB] = srcLevel[1];
    src[kSrcOscC] = srcLevel[2];
    src[kSrcOscD] = srcLevel[3];
    src[kSrcNoise] = srcLevel[4];
    src[kSrcFilter1] = srcLevel[5];
    src[kSrcFilter2] = srcLevel[6];
    src[kSrcStereo] = 1.0f;
    src[kSrcActiveVoices] = static_cast<float> (g.activeVoices) * (1.0f / 32.0f);
    src[kSrcNoteOnAlt1] = altParity ? 1.0f : 0.0f;
    src[kSrcNoteOnAlt2] = altParity ? 0.0f : 1.0f;
    src[kSrcNoteOnRand2] = rand2;
    src[kSrcNoteOnRandDiscrete] = randDiscrete;
    src[kSrcExpressionX] = 0.5f + 0.5f * exprX;
    src[kSrcFixed] = 1.0f;
    }

    // ---- matrix
    clearMod();
    {
        std::copy (std::begin (src), std::end (src), std::begin (srcR));
        for (int l = 0; l < 10; ++l)
            srcR[srcLfo (l)] = 0.5f + 0.5f * lfoOutR[l];
        for (int r = 0; r < 4; ++r)
            srcR[srcRlfo (r)] = (0.5f + 0.5f * rlfoOutR[r]) * rlfoFade (r);
        for (int r = 0; r < 4; ++r)
            srcR[srcRlfoY (r)] = (0.5f + 0.5f * rlfoOutYR[r]) * rlfoFade (r);
        srcR[kSrcStereo] = 0.0f;
        voiceAge += fdt;
        EvalContext ctx;
        ctx.src = src;
        ctx.srcR = srcR;
        ctx.global = false;
        if (vcStep < 0) ctx.sourceMask = voiceControlBypassMask();
        ctx.delta = mod.data();
        ctx.deltaRight = modR.data();
        ctx.touched = touched;
        ctx.numTouched = &numTouched;
        ctx.maxTouched = kNumModSlots;
        ctx.state = slotState;
        AudioCutoffState* const audioCut = audioCutState();
        if (audioCut != nullptr)
            audioCut->count = 0;
        if (readout != nullptr)
        {
            readout->modSlots = 0;
            readout->audioModSlots[0] = readout->audioModSlots[1] = 0;
            ctx.activeSlots = &readout->modSlots;
        }
        ctx.audioCut = audioCut != nullptr && g.matrix->hasAudioToFilterCutoff() ? audioCut : nullptr;
        ctx.dt = fdt;
        ctx.bpm = g.bpm;
        ctx.voiceAge = voiceAge;
        ctx.reference = g.referenceControl;
        { SB_SECTION (sections::tickMatrix); g.matrix->evaluate (ctx); }
        // MPC shell: the poly aftertouch of a pad goes to the Filter 1 cutoff (a layer over the patch: the knob and the matrix slots are not touched). One pole smoothing
        // (time constant kPadPressureSeconds) of the ~170 / s stream; the delta is in semitones, the control domain of the cutoff. Off: nothing is computed.
        // If the preset's modulation matrix already has a Poly Aftertouch -> Filter 1 Cutoff route, the layer does not add to that voice (no doubling).
        if (g.padPressureToCutoff > 0.0f)
        {
            if (fresh)
                smoothedPressure = polyPressure;
            else
            {
                if (padCoefDt != fdt)
                {
                    padCoefDt = fdt;
                    padCoef = 1.0f - std::exp (-fdt / kPadPressureSeconds);
                }
                smoothedPressure += (polyPressure - smoothedPressure) * padCoef;
            }
            const bool matrixHandlesCutoff = g.matrix != nullptr && g.matrix->hasPolyAftertouchToFilter1Cutoff();
            const float deltaCutoff = matrixHandlesCutoff ? 0.0f : g.padPressureToCutoff * smoothedPressure * kPadPressureSemitones;
            padCutIdx = pi.filter[0].cutoff;
            if (deltaCutoff != 0.0f && padCutIdx >= 0)
            {
                mod[static_cast<size_t> (padCutIdx)] += deltaCutoff;
                modR[static_cast<size_t> (padCutIdx)] += deltaCutoff;
                padCutTouched = true;
            }
        }
        else
            smoothedPressure = polyPressure;
    }
    // the pitch of the note with the modulated master transpose and tune; the readers of the pitch are all below this line
    const float noteSemis = noteSemisKnobless + P (mi.transpose) + P (mi.tune) * 0.01f;

    // ---- amplitude: envelope 1, velocity
    const bool outputTail = classicAmpFiltered && env[0].finished() && std::any_of (std::begin (osc), std::end (osc),
        [] (const WtOsc& wt) { return wt.hasClassicAmpTail(); });
    // A multisample routed around Env 1 keeps its own SFZ release after the voice envelope ends.
    bool layerTail = false;
    if (released && env[0].finished())
        for (int o = 0; o < 3 && !layerTail; ++o)
            layerTail = lib[o] && P (pi.osc[o].on) >= 0.5f && static_cast<int> (P (pi.osc[o].env) + 0.5f) != 1 && lib[o]->hasClassicLayerTail();
    float voiceAmp = 1.0f;
    {
    SB_SECTION (sections::tickAmp);
    float killGain = 1.0f;
    if (killFading)
    {
        killElapsed += fdt;
        killGain = std::max (0.0f, 1.0f - killElapsed * (1.0f / g.killSeconds)); // linear fade of the envelope value in 50 ms (tier low: shorter)
    }
    ampPrev = ampCur;
    ampCur = envOut[0] * killGain * killGain;
    noiseEnvSel = P (pi.noise.on) >= 0.5f ? std::clamp (static_cast<int> (P (pi.noise.env) + 0.5f), 0, 4) : 0;
    for (int k = 2; k <= 4; ++k)
    {
        envGatePrev[k] = envGateCur[k];
        envGateCur[k] = (gateEnvMask >> k & 1) != 0 ? envOut[k - 1] * killGain * killGain : 0.0f;
    }
    velGainPrev = velGain;
    {
        const float track = g.base[mi.velocityTrack] * 0.01f;
        const float v2 = vel * vel;
        velGain = track >= 0.0f ? lerp (1.0f, v2, track) : lerp (1.0f, 1.0f - v2, -track);
        const bool classicMatrix = g.base[pi.classicMatrixTransfer] >= 0.5f;
        if (classicMatrix && mi.volume >= 0)
            voiceAmp = std::clamp (1.0f + mod[static_cast<size_t> (mi.volume)], -1.0f, 3.0f); // measured: a unipolar source at 100 % reaches gain 3, a negative sum inverts the voice
    }
    if (fresh)
    {
        // a note starts at its sample at the level of its envelope: no ramp from zero across the first period (an attack of 0 ms is instant)
        ampPrev = envStart;
        for (int k = 2; k <= 4; ++k)
            envGatePrev[k] = envGateCur[k];
        velGainPrev = velGain;
    }
    if (env[0].finished() || killFading)
    {
        // the voice ends when the amplitude envelope is done (the last period still fades to zero); an imported voice also waits for the releases of envelopes 2 and 3, which keep
        // the source voice alive and gate what the amplitude envelope does not reach (a Sample oscillator, an envelope driven level)
        const bool otherEnvelopesDone = g.base[pi.classicMatrixTransfer] < 0.5f || (env[1].finished() && env[2].finished());
        bool noiseEnvDone = true;   // a source gated by Env 2 .. Env 4 keeps the voice until that envelope is done
        for (int k = 2; k <= 4; ++k)
            if ((gateEnvMask >> k & 1) != 0 && !(env[k - 1].finished() && envGateCur[k] <= 0.0f && envGatePrev[k] <= 0.0f))
                noiseEnvDone = false;
        if ((ampCur <= 0.0f && ampPrev <= 0.0f && otherEnvelopesDone && noiseEnvDone && !outputTail && !layerTail) || (killFading && killGain <= 0.0f && ampPrev <= 0.0f))
        {
            setActive (false);
            voiceZeroOutput = false;
            outL = outR = 0.0f;
            lastLevel = 0.0f;
            return;
        }
    }

    }

    // ---- zero-volume voice skip: skip DSP render when output is guaranteed zero while keeping envelopes/LFOs/phases exact
    constexpr uint64_t kAudioSrcMask = ((uint64_t (1) << 7) - 1u) << kSrcOscA;
    const bool wasZeroOutput = voiceZeroOutput;
    const bool ampZero = ampCur <= 0.0f && ampPrev <= 0.0f;
    const bool velZero = velGain <= 0.0f && velGainPrev <= 0.0f;
    bool canSkipVoice = !outputTail && !layerTail && g.zeroVoiceSkip && !g.referenceControl && !fresh && !g.needSourceMeters
                        && declickPos == 0 && (g.usedSources & SourceMask (kAudioSrcMask)).none() && (velZero || ampZero);
    if (canSkipVoice && !velZero)
    {
        const bool f0Env1 = P (pi.filter[0].env1) >= 0.5f;
        const bool f1Env1 = P (pi.filter[1].env1) >= 0.5f;
        const int r = static_cast<int> (g.base[pi.filterRouting] + 0.5f);
        const bool f0Through = f0Env1 && (r != 1 || f1Env1);
        const bool f1Through = f1Env1 && (r != 2 || f0Env1);
        auto srcGated = [&] (int destIdx, bool env1, int bus1Idx, int bus2Idx) noexcept
        {
            const int dest = static_cast<int> (P (destIdx) + 0.5f);
            if (!env1)
            {
                if (dest == 3 || dest == 4)
                    return false;
                if (bus1Idx >= 0 && P (bus1Idx) > 0.0f)
                    return false;
                if (bus2Idx >= 0 && P (bus2Idx) > 0.0f)
                    return false;
            }
            if ((dest == 0 || dest == 2 || dest == 5) && !f0Through)
                return false;
            if ((dest == 1 || dest == 2 || dest == 5) && !f1Through)
                return false;
            return true;
        };
        bool allEnv1 = true;
        for (int o = 0; o < 4 && allEnv1; ++o)
            if (P (pi.osc[o].on) >= 0.5f)
                allEnv1 = srcGated (pi.osc[o].destination, static_cast<int> (P (pi.osc[o].env) + 0.5f) == 1, pi.osc[o].bus1Send, pi.osc[o].bus2Send);
        if (allEnv1 && (noiseCh.on || noiseGain > 0.0f || noiseGainPrev > 0.0f || P (pi.noise.on) >= 0.5f))
            allEnv1 = srcGated (pi.noise.destination, noiseEnvSel == 1, pi.noise.bus1Send, pi.noise.bus2Send);
        canSkipVoice = allEnv1;
    }
    voiceZeroOutput = canSkipVoice;
    const bool wakingFromZero = wasZeroOutput && !voiceZeroOutput;
    if (voiceZeroOutput && !wasZeroOutput)
    {
        filt[0].reset();
        filt[1].reset();
        filtStale[0] = true;
        filtStale[1] = true;
        if (classicNoisePlayback)
            for (auto& ch : noiseOutputHistory)
                std::fill_n (ch, classicwt::kPlainHistory, 0.0f);
        for (int o = 0; o < 4; ++o)
        {
            osc[o].resetDspState();
            oscPart[o].ok = false;
        }
    }
    // ---- oscillators
    // the groups of keys this period's matrix touched (V7; the pad pressure layer on the Filter 1 cutoff among them): what the oscillators, the sub and the filters read now
    const uint32_t nowTouched = g.referenceControl ? ~0u : touchedGroups();
    if (fresh)
    {
        // the lane draws one start takes from the shared stream (the unison voices beyond the first of every enabled drawing oscillator): the context of the voice-level draw rows
        int drawLanes = 0;
        for (int o = 0; o < 3; ++o)
        {
            const OscIdx& oi = pi.osc[o];
            if (P (oi.on) >= 0.5f && static_cast<int> (P (oi.type) + 0.5f) == kOscTypeWavetable && g.base[oi.uniLaw] >= 0.5f && clamp01 (P (oi.randomPhase) * 0.01f) > 0.0f)
                drawLanes += std::clamp (static_cast<int> (P (oi.uniVoices) + 0.5f), 1, WtOsc::kMaxVoices) - 1;
        }
        const bool isolatedA = P (pi.osc[0].on) >= 0.5f && P (pi.osc[1].on) < 0.5f && P (pi.osc[2].on) < 0.5f
            && P (pi.osc[3].on) < 0.5f && P (pi.noise.on) < 0.5f;
        for (int o = 0; o < 4; ++o)
        {
            const OscIdx& oi = pi.osc[o];
            const int type = static_cast<int> (P (oi.type) + 0.5f);
            // The measured Sub sine (frame 0) has inverted polarity (-sin) relative to kWavetableSine (+sin).
            const int subWf = (type == kOscTypeSub && o == 3 && oi.frame >= 0 && pi.classicSub >= 0 && g.base[pi.classicSub] >= 0.5f)
                ? std::clamp (static_cast<int> (std::round (clamp01 (g.base[static_cast<size_t> (oi.frame)] * 0.01f) * 5.0f)), 0, 5)
                : -1;
            const float startPhase = P (oi.phase) * (1.0f / 360.0f) + (subWf == 0 ? 0.5f : 0.0f);
            const float randomPhase = type == kOscTypeSub ? 0.0f : clamp01 (P (oi.randomPhase) * 0.01f);
            if (type == kOscTypeWavetable && g.base[oi.uniLaw] >= 0.5f && randomPhase > 0.0f)
            {
                const int voices = cappedUnisonVoices (static_cast<int> (P (oi.uniVoices) + 0.5f), g.maxUnison, true);
                osc[o].startClassicPhase (startPhase, randomPhase, rng, noteSerial, o, voices, classicOpening, classicPrngProfile, classicHistory, g.forcedStartDraw, drawLanes, g.startLfos, isolatedA ? g.startHeldKeys : -1);
            }
            else
                osc[o].start (startPhase, randomPhase, rng);
            osc[o].setMorphStagger (WtOsc::morphStaggerSeed (noteSerial, o)); // the morph rebuilds of a chord's voices fall in different periods (WtOsc::setMorphStagger)
        }
    }
    // the field groups of each oscillator part that a slot touched in this period (V7, refresh by group); the reference reads the whole part and needs none
    uint32_t oscFieldsNow[4] = {};
    if (!g.referenceControl && (nowTouched & (15u << kGroupOsc)) != 0)
    {
        if (numTouched >= kNumModSlots) // a full list counts as every key
            oscFieldsNow[0] = oscFieldsNow[1] = oscFieldsNow[2] = oscFieldsNow[3] = kOfAll;
        else
        {
            const uint16_t* masks = oscFieldMask;
            for (int i = 0; i < numTouched; ++i)
            {
                const int gi = static_cast<int> (groupOf[touched[i]]) - kGroupOsc;
                if (gi >= 0 && gi < 4)
                    oscFieldsNow[gi] |= masks[touched[i]];
            }
        }
    }
    linearFilterBlend = g.base[pi.filterLinearBlend] >= 0.5f;
    const bool classicWarpTransfer = g.base[pi.classicWarpTransfer] >= 0.5f;
    std::fill_n (oscCrossPreFader, 4, false);
    if (g.base[pi.classicMatrixTransfer] >= 0.5f)
    {
        const SourceMask mSrc = g.matrix != nullptr ? g.matrix->sourceMask() : SourceMask{};
        for (int srcOsc = 0; srcOsc < 4; ++srcOsc)
        {
            const OscIdx& soi = pi.osc[srcOsc];
            if (P (soi.on) < 0.5f)
                continue;
            if (mSrc.test (kSrcOscA + srcOsc))
                oscCrossPreFader[srcOsc] = true;
            const int w[2] = { soi.warpType >= 0 ? static_cast<int> (P (soi.warpType) + 0.5f) : 0,
                               soi.warp2Type >= 0 ? static_cast<int> (P (soi.warp2Type) + 0.5f) : 0 };
            for (int k = 0; k < 2; ++k)
            {
                const int cs = warpCrossSource (w[k]);
                if (cs == 0 || cs == 1)
                {
                    int c = 0;
                    for (int j = 0; j < 4; ++j)
                        if (j != srcOsc && c++ == cs)
                        {
                            oscCrossPreFader[j] = true;
                            break;
                        }
                }
                else if (cs == 3)
                {
                    oscCrossPreFader[srcOsc == 3 ? 2 : 3] = true;
                }
            }
        }
    }
    // a content set that replaced the one a sample-type player reads stops that player
    for (int o = 0; o < 4; ++o)
    {
        SB_SECTION (sections::tickOscParams);
        const OscIdx& oi = pi.osc[o];
        const LibKeys& lk = *libk[o];
        const int declaredType = std::clamp (static_cast<int> (P (oi.type) + 0.5f), 0, kOscTypeSub);
        // docs/ARCHITECTURE.md section 5: the plugin tolerates absence of content (built-in tables) and flags it. A Sample, Granular, Spectral or Multisample oscillator whose file is
        // not there plays its built-in wavetable (oscN.wavetable) instead of silence; missingMask () tells the instance view (bit 0..2/8: oscillator 1..4 has no file). Content present: the type as set.
        const bool fileMissing = declaredType >= kOscTypeSample && declaredType <= kOscTypeMultisample
                                 && (g.content == nullptr || (declaredType == kOscTypeMultisample ? g.content->instrument[o] == nullptr : !g.content->sample[o].valid));
        const int type = fileMissing ? kOscTypeWavetable : declaredType;
        const uint32_t missBit = o < 3 ? (1u << o) : (1u << 8);
        if (fileMissing && P (oi.on) >= 0.5f)
            missingBits |= missBit;
        else
            missingBits &= ~missBit;
        const bool isSub = (type == kOscTypeSub);
        const bool classicSub = isSub && o == 3 && g.base[pi.classicSub] >= 0.5f;
        if (o == 3)
            classicSubPulseCross = false;
        const int targetLibType = isSub ? kOscTypeWavetable : type;
        if (lib[o])
            lib[o]->setType (targetLibType, fresh);
        const bool fadingFromWt = lib[o] ? lib[o]->fadingFromWavetable() : false;
        oscOn[o] = P (oi.on) >= 0.5f;
        oscWarpOnly[o] = false;
        float foldSemis = 0.0f;   // Key Fold: the notes outside the key range are played as the note an octave (or more) away that is inside
        if (oscOn[o] && (! isSub || classicSub))
        {
            const int kl = static_cast<int> (g.base[oi.keyLow] + 0.5f), kh = static_cast<int> (g.base[oi.keyHigh] + 0.5f);
            const int vl = static_cast<int> (g.base[oi.velLow] + 0.5f), vh = static_cast<int> (g.base[oi.velHigh] + 0.5f);
            const int v127 = static_cast<int> (vel * 127.0f + 0.5f);
            int key = keyNum;
            if ((key < kl || key > kh) && g.base[oi.keyFold] >= 0.5f)
            {
                key = foldKey (key, kl, kh);
                foldSemis = static_cast<float> (key - keyNum);
            }
            if (key < kl || key > kh || v127 < vl || v127 > vh)
            {
                // outside the ranges: silent; with Key Warp the oscillator keeps running as the source of the warps of the others (it is not routed, see the sources below)
                if (g.base[oi.keyWarp] >= 0.5f)
                    oscWarpOnly[o] = true;
                else
                    oscOn[o] = false;
            }
        }
        OscTick& t = oscTick[o];
        t.jump = g.noSmoothing;
        t.active = oscOn[o];
        const int tapIdx = o;
        if (!oscOn[o])
        {
            // an oscillator that is off: no routing parameters are read (nothing routes it), and no update beyond the minimum
            t.level = 0.0f;
            {
                SB_SECTION (sections::tickOscUpdate);
                // (a silent tick is applied with the next one that is not: WtOsc::deferSilent)
                if (!osc[o].deferSilent (t, g.sampleRate, false, false))
                    osc[o].update (t, g.sampleRate, rng);
                pitchTapOn[tapIdx] = false;
                if (lib[o])
                    lib[o]->updateOff (g.content);
            }
            continue;
        }
        // V7: the part of the oscillator that depends on its keys alone, kept while the epoch is the same. A period in which a slot touched keys of the oscillator reads only the field
        // groups of those keys, and of the keys touched in the period before (they fall back to their knob); the reference (referenceControl) reads the whole part every period.
        OscPart& op = oscPart[o];
        {
            uint32_t fields = kOfAll;
            if (!g.referenceControl && op.ok && g.baseEpoch != 0 && op.epoch == g.baseEpoch)
                fields = oscFieldsNow[o] | op.modFields;
            if (fields != 0)
                fillOscPart (o, op, fields);
            op.modFields = oscFieldsNow[o];
            op.ok = !g.referenceControl;
            op.epoch = g.baseEpoch;
        }
        oscDest[o] = static_cast<int8_t> (op.dest);
        oscBlend[o] = op.blend;
        oscBlendCos[o] = op.blendCos;
        oscBlendSin[o] = op.blendSin;
        oscSend[o][0] = op.send[0];
        oscSend[o][1] = op.send[1];
        oscEnvSel[o] = static_cast<int8_t> (op.envSel);
        const ContentSet* cs = g.content;
        const bool vcApplies = vc.mask[o];
        const float vcPan = vcApplies ? vc.pan : 0.0f;
        if (isSub)
        {
            t.wt = builtinWavetableIfReady (kWavetableSub);
            if (t.wt == nullptr)
                t.wt = builtinWavetableIfReady (kWavetableSaw);
            const float octSemis = static_cast<float> ((static_cast<int> (std::round (op.transpose)) / 12) * 12);
            // the imported sub oscillator without key tracking plays the fixed note (the oscillator's own C3) at every key, as the other oscillators do
            const float subNote = (classicSub && ! op.track) ? (op.fixedNote >= 0.5f ? op.fixedNote : 60.0f) : noteSemis + foldSemis;
            t.semis = subNote + octSemis + op.rawCoarseSemis + (vcApplies ? vc.detuneSemis : 0.0f);
            pitchTap[tapIdx] = t.semis;
            pitchTapOn[tapIdx] = true;
            const int subWf = oi.frame >= 0 ? std::clamp (static_cast<int> (std::round (clamp01 (g.base[static_cast<size_t> (oi.frame)] * 0.01f) * 5.0f)), 0, 5) : 0;
            if (o == 3)
                classicSubPulseCross = classicSub && oscCrossPreFader[3] && subWf == 5;
            t.frame = static_cast<float> (subWf) * 0.2f;
            t.frameSpread = 0.0f;
            const float lowestGate = (oi.lowestOnly >= 0 && g.base[static_cast<size_t> (oi.lowestOnly)] >= 0.5f && tunedKey > g.lowestNote + 0.5f) ? 0.0f : 1.0f;
            // Source RMS per shape relative to the six native frames at equal level.
            // Two level/pitch pairs establish the gains; the center of the range is held out.
            constexpr float sourceShapeGain[] = { 0.71228f, 0.57082f, 0.86731f, 0.96017f, 0.57187f, 0.91712f };
            t.level = op.level * lowestGate * (classicSub ? sourceShapeGain[subWf] : 1.0f);
            t.pan = std::clamp (op.pan + vcPan, -1.0f, 1.0f);
            t.panRight = std::clamp (op.panRight + vcPan, -1.0f, 1.0f);
            t.voices = 1;
            t.detuneSemis = 0.0f;
            t.curve = 0.0f;
            t.blendShape = 0.0f;
            t.stack = 0;
            t.stackRepeat = 0;
            t.mode = 0;
            t.spread = 0.0f;
            t.blend = 1.0f;
            t.law = 0;
            t.warp[0] = t.warp[1] = 0;
            t.warpAmount[0] = t.warpAmount[1] = 0.0f;
            t.warpPhase[0] = t.warpPhase[1] = 0.0f;
            t.warpSpread[0] = t.warpSpread[1] = 0.0f;
            t.morphType = kMorphNone;
            t.morphAmount = 0.0f;
            t.morphSpread = 0.0f;
            t.smooth = false;
            t.exactBand = false;
            remapInit[o] = false;
            t.oversample = g.oversample;
            t.lowWarp = (g.economy & kEconomyWarp) != 0;
            t.lowMorph = (g.economy & kEconomyMorph) != 0;
            t.fastMath = (g.economy & kEconomyMath) != 0;
            t.scalarWarp = g.scalarWarp;
            t.blendLevels = g.quality >= 2 && (synthyboy::measure::off() & synthyboy::measure::kLevelBlend) == 0; // tier high: the band limit levels of the plain table read are cross-faded (WtOsc::mipBlend)
            t.shareMorph = g.lowShareMorph;
            t.remap = nullptr;
        }
        else
        {
            const int wtChoice = op.wtChoice;
            // audio thread: the engine resolved the table of this block (a built-in choice: the chosen one when built, else the one the oscillator had, never a substitute; the preset table: the
            // user table of the content) and hands over one table switch at a time (SynthEngine::tableSwitchHold); without an engine the voice looks the choice up itself
            if (g.wtResolved != nullptr)
                t.wt = g.wtResolved[o];
            else
                t.wt = wtChoice == kWavetablePresetTable ? (cs != nullptr ? cs->userTable[o].get() : nullptr) : builtinWavetableIfReady (wtChoice);
            if (t.wt == nullptr)
                t.wt = builtinWavetableIfReady (kWavetableSaw); // the preset table needs its content (a missing file: the saw): the original meaning of the fallback
            // ---- pitch: the coarse term of the pitch mode and the Ratio source
            const bool track = op.track;
            const bool bendTrack = op.bendTrack;
            const float fixedNote = op.fixedNote;   // Fixed Pitch: the note an oscillator without pitch tracking plays; 0 (the default) is the oscillator's own C3
            // imported mode: the wavetable oscillator without pitch tracking and without a fixed note plays from MIDI note 0 (8.18 Hz) plus octave, pitch and coarse
            float base = track ? noteSemis + foldSemis - (bendTrack ? 0.0f : bend) : (fixedNote >= 0.5f ? fixedNote : (op.law == 1 ? 0.0f : 60.0f));
            const int pmode = op.pmode;
            const float coarseSemis = op.coarseSemis;
            if (pmode == 2)
            {
                // Ratio SRC: the pitch of another source (as of the last period) replaces the note; a loop, itself or a source that is off is the note
                const int srcIdx = op.ratioSrc; // 0 .. 3 oscillators 1 .. 4
                bool ok = srcIdx >= 0 && srcIdx != tapIdx && srcIdx < 4 && pitchTapOn[srcIdx];
                for (int s = srcIdx, hops = 0; ok && s < 4; ++hops)
                {
                    if (hops >= 4)
                        ok = false;
                    else if (g.base[libk[s]->idx[lk_pitchMode]] < 1.5f)
                        break; // the chain ends at a source that plays its own note
                    else
                    {
                        const int next = static_cast<int> (g.base[libk[s]->idx[lk_ratioSrc]] + 0.5f) - 1;
                        if (next < 0 || next >= 4)
                            break;
                        if (next == tapIdx)
                            ok = false;
                        s = next;
                    }
                }
                if (ok)
                    base = pitchTap[srcIdx];
            }
            t.semis = base + snapTranspose (op.transposeSnap, base, op.transpose) + op.tune001 + coarseSemis + (vcApplies && track ? vc.detuneSemis : 0.0f);
            pitchTap[tapIdx] = t.semis;
            pitchTapOn[tapIdx] = true;
            if (pmode == 2 && oi.hzOffset >= 0)
            {
                // imported Ratio mode: f = ratio * f(note) + Hz offset (offset within +-1000 Hz; a negative sum plays its magnitude)
                const float hz = std::clamp (P (oi.hzOffset), -1000.0f, 1000.0f);
                if (hz != 0.0f)
                {
                    const double a4 = op.law == 1 ? classicwt::kReferenceA4 : 440.0;
                    const double f = a4 * std::exp2 ((static_cast<double> (t.semis) - 69.0) / 12.0) + static_cast<double> (hz);
                    t.semis = static_cast<float> (69.0 + 12.0 * std::log2 (std::max (std::fabs (f), 0.01) / a4));
                }
            }
            t.frame = op.frame;
            t.frameSpread = op.frameSpread;
            t.level = op.law == 1 ? op.level * classicWavetableGain : op.level;
            t.startPhase = op.law == 1 ? P (oi.phase) * (1.0f / 360.0f) : 0.0f;
            t.pan = std::clamp (op.pan + vcPan, -1.0f, 1.0f);
            t.panRight = std::clamp (op.panRight + vcPan, -1.0f, 1.0f);
            t.voices = cappedUnisonVoices (op.voicesRaw, g.maxUnison, op.law == 1);
            t.detuneSemis = op.detuneSemis;
            t.curve = op.curve;
            t.blendShape = op.blendShape;
            t.stack = op.stack;
            t.stackRepeat = op.stackRepeat;
            t.mode = op.mode;
            t.spread = op.spread;
            t.blend = op.uniBlend;
            t.law = op.law;
            // A tier cap below the voice count of the preset: the capped oscillator takes the gain of the uncapped law (the power ratio of its voice gains)
            if (op.law == 1 && op.voicesRaw > t.voices)
                t.level *= classicunison::capGain (op.voicesRaw, t.voices, op.uniBlend, op.spread);
            t.warp[0] = op.warp[0];
            t.warpAmount[0] = op.warpAmount[0];
            t.warpPhase[0] = op.warpPhase[0];
            t.warpSpread[0] = op.warpSpread[0];
            t.warp[1] = op.warp[1];
            t.warpAmount[1] = op.warpAmount[1];
            t.warpPhase[1] = op.warpPhase[1];
            t.warpSpread[1] = op.warpSpread[1];
            t.morphType = op.morphType;
            t.morphAmount = op.morphAmount;
            t.morphSpread = op.morphSpread;
            if (t.morphType != kMorphNone && t.wt != nullptr && ! t.wt->spectrumReady() && g.lazySpectra)
            {
                if (wtChoice == kWavetablePresetTable && cs != nullptr && cs->userTable[o] != nullptr)
                {
                    if (g.userSpecSlot != nullptr)
                        requestUserWavetableSpectrum (g.userSpecSlot[o]);
                }
                else
                    requestBuiltinWavetableSpectrum (wtChoice == kWavetablePresetTable ? kWavetableSaw : wtChoice);
            }
            t.smooth = op.smooth;
            if (op.remapOn)
            {
                // frame position remap (02 6.7): the drawn curve of the slot, then a one pole slew with RISE (up) / FALL (down)
                const int rslot = op.remapSlot;
                float target = t.frame;
                if (cs != nullptr && cs->remap[o][rslot].size() == 257)
                {
                    const float xx = clamp01 (t.frame) * 256.0f;
                    const int ci = std::min (static_cast<int> (xx), 255);
                    target = lerp (cs->remap[o][rslot][static_cast<size_t> (ci)], cs->remap[o][rslot][static_cast<size_t> (ci) + 1], xx - static_cast<float> (ci));
                }
                const float ms = target > remapCur[o] ? op.remapRise : op.remapFall;
                if (fresh || !remapInit[o] || ms <= 0.0f)
                    remapCur[o] = target;
                else
                {
                    if (remapCoefMs[o] != ms || remapCoefDt[o] != fdt)
                    {
                        remapCoefMs[o] = ms;
                        remapCoefDt[o] = fdt;
                        remapCoef[o] = 1.0f - std::exp (-fdt * 1000.0f / ms);
                    }
                    remapCur[o] += (target - remapCur[o]) * remapCoef[o];
                }
                remapInit[o] = true;
                t.frame = clamp01 (remapCur[o]);
            }
            else
                remapInit[o] = false;
            t.oversample = g.oversample;
            t.lowWarp = (g.economy & kEconomyWarp) != 0;
            t.lowMorph = (g.economy & kEconomyMorph) != 0;
            t.fastMath = (g.economy & kEconomyMath) != 0;
            t.scalarWarp = g.scalarWarp;
            t.blendLevels = g.quality >= 2 && (synthyboy::measure::off() & synthyboy::measure::kLevelBlend) == 0; // tier high: the band limit levels of the plain table read are cross-faded (WtOsc::mipBlend)
            t.shareMorph = g.lowShareMorph;
            // A single-voice plain table uses the same band limit at every tier. The resource mask
            // already reserves its cycle buffer; multiple unison lanes use the tier policy.
            t.exactBand = (t.blendLevels || op.voicesRaw == 1) && t.law == 1 && t.morphType == kMorphNone && t.frameSpread == 0.0f && !t.oversample && t.warp[0] == 0 && t.warp[1] == 0
                && (synthyboy::measure::off() & synthyboy::measure::kExactBand) == 0;
            t.remap = nullptr;
            if (cs != nullptr)
            {
                const int slot = op.remapSlot;
                if (cs->remap[o][slot].size() == 257)
                    t.remap = cs->remap[o][slot].data();
            }
        }
        oscOutScalePrev[o] = oscOutScale[o];
        if (oscCrossPreFader[o])
        {
            // Sub (law == 0, U == 1, spread == 0) has WtOsc gain sa + sb = sqrt(2); scale by 1/sqrt(2) so oscMono carries unit peak.
            const float crossUnity = (isSub && op.law == 0) ? 0.7071067811865475f : 1.0f;
            oscOutScale[o] = t.level / crossUnity;
            t.level = crossUnity;
        }
        else
        {
            oscOutScale[o] = 1.0f;
        }
        oscOutScale[o] *= voiceAmp;
        if (fresh)
            oscOutScalePrev[o] = oscOutScale[o];
        const bool wtRuns = type == kOscTypeWavetable || isSub || fadingFromWt;
        if (wtRuns)
        {
            const int warp0 = t.warp[0], warp1 = t.warp[1];
            if (classicWarpTransfer)
            {
                t.warp[0] = classicWavetableWarp (warp0);
                t.warp[1] = classicWavetableWarp (warp1);
            }
            // the cross modulation entries of the list name the other two oscillators in order
            SB_SECTION (sections::tickOscUpdate);
            osc[o].setSimpleFast (g.simpleOsc);
            const bool deferred = voiceZeroOutput
                ? (t.level > 0.0f && t.wt != nullptr ? osc[o].deferSilentVoice (t, g.sampleRate, true) : osc[o].deferSilent (t, g.sampleRate, true, fresh))
                : osc[o].deferSilent (t, g.sampleRate, true, fresh);
            if (!deferred) // level 0 of this period: the render is exactly zero, the update waits for the next period that is not
            {
                osc[o].update (t, g.sampleRate, rng);
                if (t.morphType != kMorphNone || t.exactBand || osc[o].isMorphActive())
                    osc[o].updateMorph (g.sampleRate, fresh, g.morphCache);
                else
                    osc[o].clearMorphInactive();
            }
            t.warp[0] = warp0;
            t.warp[1] = warp1;
        }
        else
        {
            t.active = false;
        }
        if (lib[o] && ((type != kOscTypeWavetable && ! isSub) || lib[o]->libraryRunning()))
        {
            LibParams lp;
            if (!op.libValid)
            {
                for (int i = 0; i < kLibKeyCount; ++i)
                    op.libV[i] = lk.idx[i] >= 0 ? P (lk.idx[i]) : 0.0f;
                op.libValid = op.ok;
            }
            std::copy (std::begin (op.libV), std::end (op.libV), std::begin (lp.v));
            lp.type = type;
            lp.noteSemis = noteSemis;
            lp.noteRaw = static_cast<float> (keyNum);
            lp.transposeTune = op.transpose + op.tune001;
            lp.zoneTranspose = g.base[oi.transpose] + (t.law == 1 && mi.transpose >= 0 ? g.base[mi.transpose] : 0.0f); // imported: the source shifts the key by the master transpose before the zone lookup
            lp.pitchTrack = op.track;
            lp.bendTrack = op.bendTrack;
            lp.velocity = t.law == 1 ? (classicVelocitySource ? velocityTarget : classicVelocity (vel, velCurve)) : vel;
            lp.bpm = static_cast<float> (g.bpm);
            lp.hostRate = g.sampleRate;
            lp.quality = g.quality;
            lp.key = keyNum;
            lp.serial = noteSerial;
            lp.switchKey = g.switchKey != nullptr ? g.switchKey[o] : -1;
            lp.scratch = g.spectralScratch;
            lp.referenceKernels = g.scalarContent;
            lp.chokeLatest = g.chokeLatest != nullptr ? g.chokeLatest + o * 256 : nullptr;
            lp.chokeCounter = g.chokeCounter != nullptr ? g.chokeCounter + o : nullptr;
            SB_SECTION (sections::tickOscUpdate);
            lib[o]->update (t, lp, cs, o);
        }
    }

    // ---- noise
    if (!noiseCh.on && noiseGain == 0.0f && noiseGainPrev == 0.0f && P (pi.noise.on) < 0.5f)
    {
        // off and settled: the rest of the block only prepares what an active noise source needs, and it does all of it again in the period in which the source is switched on
    }
    else
    {
        const NoiseIdx& ni = pi.noise;
        // the key zone of the noise source (imported presets; the native range is the whole keyboard)
        const bool noiseInZone = ni.keyLow < 0 || (keyNum >= static_cast<int> (P (ni.keyLow) + 0.5f) && keyNum <= static_cast<int> (P (ni.keyHigh) + 0.5f));
        noiseCh.on = P (ni.on) >= 0.5f && noiseInZone;
        noiseCh.dest = static_cast<int> (P (ni.destination) + 0.5f);
        noiseBlend = ni.filterBlend >= 0 ? clamp01 (P (ni.filterBlend) * 0.01f) : 0.0f;
        if (noiseCh.dest == 5)
        {
            uint32_t nbBits;
            std::memcpy (&nbBits, &noiseBlend, sizeof nbBits);
            if (nbBits != noiseBlendKey)
            {
                noiseBlendCos = std::cos (noiseBlend * 1.5707963f);
                noiseBlendSin = std::sin (noiseBlend * 1.5707963f);
                noiseBlendKey = nbBits;
            }
        }
        noiseSend[0] = ni.bus1Send >= 0 ? std::max (0.0f, P (ni.bus1Send) * 0.01f) : 0.0f;
        noiseSend[1] = ni.bus2Send >= 0 ? std::max (0.0f, P (ni.bus2Send) * 0.01f) : 0.0f;
        noiseCh.env1 = noiseEnvSel == 1;
        noiseGainPrev = noiseGain;
        noiseGain = (noiseCh.on ? std::max (0.0f, P (ni.level) * 0.01f) : 0.0f) * voiceAmp;
        noisePan = std::clamp (P (ni.pan) * 0.01f + (vc.mask[4] ? vc.pan : 0.0f), -1.0f, 1.0f);
        {
            uint32_t npBits;
            std::memcpy (&npBits, &noisePan, sizeof npBits);
            if (npBits != noisePanKey)
            {
                panGains (noisePan, noisePanL, noisePanR);
                noisePanKey = npBits;
            }
        }
        noiseStereo = clamp01 (P (ni.stereo) * 0.01f);
        noiseColour = std::clamp (static_cast<int> (P (ni.sample) + 0.5f), 0, 8);
        const float nf = noiseFilterKey >= 0 ? P (noiseFilterKey) : 0.0f;
        noiseFilterAmount = noiseFilterKey >= 0 ? clamp01 (std::fabs (nf * 0.01f)) * (nf < 0.0f ? -1.0f : 1.0f) : 0.0f;
        // Voice DETUNE is an added tuning offset, independent of keyboard tracking.
        noisePitchSemis = P (ni.pitch) + P (ni.fine) * 0.01f + (P (ni.keytrack) >= 0.5f ? noteSemis - 60.0f : 0.0f)
                          + (vc.mask[4] ? vc.detuneSemis : 0.0f);
        // noise.type = Sample: a content sample is the source (a missing file plays the generator)
        const ContentSet* ncs = g.content;
        noiseUseSample = noiseCh.on && ni.type >= 0 && P (ni.type) >= 0.5f && ncs != nullptr && ncs->sample[4].valid;
        const bool classicNoise = ni.classicPlayback >= 0 && g.base[ni.classicPlayback] >= 0.5f;
        const bool nextClassicPlayback = noiseUseSample && classicNoise;
        classicNoiseGenerator = !noiseUseSample && classicNoise;
        // The source plays one noise buffer from its start at every note on (without random phase), so notes that start together carry the same noise: every voice
        // starts its generator from the same seed.
        if (fresh && classicNoiseGenerator && P (ni.randomPhase) < 0.5f)
            noiseRng.seed (5u);
        if (nextClassicPlayback && (!classicNoisePlayback || fresh || noiseBound != ncs))
            for (auto& channel : noiseOutputHistory)
                std::fill_n (channel, classicwt::kPlainHistory, 0.0f);
        classicNoisePlayback = nextClassicPlayback;
        if (noiseUseSample)
        {
            sampleosc::SampleOscParams sp;
            sp.loopMode = P (ni.bounce) >= 0.5f ? sampleosc::LoopMode::pingPong : (P (ni.loop) >= 0.5f ? sampleosc::LoopMode::forward : sampleosc::LoopMode::none);
            sp.startOffset = clamp01 (P (ni.phase) * 0.01f);
            sp.endOffset = 1.0f;
            sp.loopStart = 0.0f;
            sp.loopEnd = 1.0f;
            sp.fullFileLoop = classicNoisePlayback;
            sp.quality = sampleosc::QualityTier::high;
            if (fresh || noiseBound != ncs)
            {
                noiseBound = ncs;
                noiseSv.reset();
                if (P (ni.randomPhase) >= 0.5f)
                    sp.startOffset = noiseRng.uni();
                noiseSv.noteOn (60, 1.0f, &ncs->sample[4].view, sp);
            }
            noiseSv.setParams (sp);
            const float samplePitchSemis = noisePitchSemis + (classicNoisePlayback && ni.classicPitchOffset >= 0 ? g.base[ni.classicPitchOffset] : 0.0f);
            noiseSv.setSemitoneOffset (samplePitchSemis, classicNoisePlayback);
        }
        else
            noiseBound = nullptr;
    }
    if (wakingFromZero)
        noiseGainPrev = noiseGain;
    // ---- filters
    routing = static_cast<int8_t> (g.base[pi.filterRouting] + 0.5f);
    for (int f = 0; f < 2; ++f)
    {
        if (voiceZeroOutput)
        {
            filtStale[f] = true;
            continue;
        }
        SB_SECTION (sections::tickFilterParams);
        const FilterIdx& fi = pi.filter[f];
        filtOn[f] = P (fi.on) >= 0.5f;
        filtEnv1[f] = P (fi.env1) >= 0.5f;
        filtDest[f] = static_cast<int8_t> (P (fi.destination) + 0.5f);
        filtSend[f][0] = fi.bus1Send >= 0 ? std::max (0.0f, P (fi.bus1Send) * 0.01f) : 0.0f;
        filtSend[f][1] = fi.bus2Send >= 0 ? std::max (0.0f, P (fi.bus2Send) * 0.01f) : 0.0f;
        const float initialDrive = pBase[fi.sourceDrive];
        const bool importedMix = filtOn[f] && initialDrive >= 0.0f;
        const float outputDb = linearFilterBlend && !filtOn[f] ? 0.0f : P (fi.level);
        filtDryPrev[f] = filtDry[f];
        filtDry[f] = {};
        bool importedMgLow12 = false;
        // a filter that is off (and was not just started with the note) is not configured: nothing reads its settings, and when it is switched on the settings
        // of that period are taken twice (the smoothing starts at them, as at a note start)
        if (!filtOn[f] && !fresh)
            filtStale[f] = true;
        else
        {
            FilterSettings& s = filtSet[f];
            fillFilterSettings (s, fi, P, PR, fi.cleanMode >= 0 && g.base[fi.cleanMode] >= 0.5f,
                                keyNum, vc.cutoffSemis, (g.economy & kEconomyMath) != 0, g.referenceControl ? nullptr : &filtMemo[f]);
            s.inputHeadroomDb = 0.0f;
            s.inputDriveScale = 1.0f;
            s.inputDriveKnee = 0.0f;
            s.phaserLoopSat = false;
            s.classicImported = initialDrive >= 0.0f;
            importedMgLow12 = filtOn[f] && usesClassicMgLow12 (s, initialDrive, pBase[fi.sourceGainLaw]);
            const bool importedMgLow24 = filtOn[f] && usesClassicMgLow24 (s, initialDrive, pBase[fi.sourceGainLaw]);
            const bool importedEmsLadder = filtOn[f] && usesClassicEmsLadder (s, initialDrive);
            const bool importedMgLadder = filtOn[f] && usesClassicMgLadder (s, initialDrive);
            const bool importedDirtyMg = filtOn[f] && usesClassicDirtyMg (s, initialDrive);
            if (importedMgLow24 || (filtOn[f] && usesClassicMgLow18 (s, initialDrive, pBase[fi.sourceGainLaw])))
            {
                s.cutoffHz = classicMgLow12CutoffHz (s.cutoffHz);
                s.cutoffHzR = classicMgLow12CutoffHz (s.cutoffHzR);
            }
            if (importedMix)
            {
                const float sourceDrive = initialDrive + pMod[fi.drive];
                const auto drive = classicFilterDryDrive (sourceDrive);
                if (importedMgLow12)
                    applyClassicMgLow12 (s, drive);
                else if (importedMgLadder)
                    applyClassicMgLadder (s, drive);
                else if (importedEmsLadder)
                    s.inputDriveScale = drive.gain;
                else if (importedDirtyMg)
                {
                    s.drive = 0.0f;
                    s.inputDriveScale = drive.gain;
                }
                else if (usesClassicPhaser (s, initialDrive))
                {
                    s.drive = 0.0f;
                    s.inputDriveScale = drive.gain;
                    s.inputDriveKnee = drive.knee;
                    s.phaserLoopSat = true;
                }
                const float dryAmount = 1.0f - clamp01 (s.mix);
                s.mix = 1.0f; // Blend after applying the two different drive and trim laws.
                if (dryAmount > 0.0f)
                {
                    float level = dbToGain (outputDb - pBase[fi.sourceWetTrim]);
                    // The source phaser divides its whole output, the dry branch of the Mix included, by 1 + k (k the resonance): the dry branch of the imported phaser is attenuated the same way
                    if (s.phaserStages > 0)
                    {
                        const int phaserType = filters::extraFilterTypeOf (s.model, s.style);
                        if (phaserType == static_cast<int> (filters::FilterType::PhsL) || phaserType == static_cast<int> (filters::FilterType::PhsH) || phaserType == static_cast<int> (filters::FilterType::PhsHL))
                            level /= 1.0f + std::clamp (s.resonance, 0.0f, 0.99f);
                    }
                    if (usesClassicFilterDryDrive (s))
                        filtDry[f] = { dryAmount, level * drive.gain / drive.knee, drive.knee };
                    else
                        filtDry[f] = { dryAmount, level, 0.0f };
                }
            }
            s.scalarOnly = g.scalarFilters;
            s.noSmoothing = g.noSmoothing;
            if (g.content != nullptr)
            {
                const auto& fc = g.content->filterCurve[f];
                filt[f].setPZCurve (fc.empty() ? nullptr : fc.data(), static_cast<int> (fc.size()));
            }
            else
                filt[f].setPZCurve (nullptr, 0);
            if (readout != nullptr)
                readout->filterCutoff[f] = s.cutoffHz;
            filt[f].set (s, importedMgLow12);
            if (g.noSmoothing)
                filt[f].set (s, importedMgLow12); // the same settings twice: the coefficients do not ramp
            if (fresh)
                filt[f].reset(); // the smoothers start at the targets of this note, not at the ones of the note this voice played before
            if (filtStale[f])
            {
                filt[f].set (s, importedMgLow12);
                filtStale[f] = false;
            }
        }
        filtLevelPrev[f] = filtLevel[f];
        {
            // Linear routing bypasses the filter trim together with the filter. Cache the gain for the resulting level.
            float levelDb = outputDb;
            const bool importedMgLow24 = filtOn[f] && usesClassicMgLow24 (filtSet[f], initialDrive, pBase[fi.sourceGainLaw]);
            if (importedMgLow12)
            {
                const float resonanceGain = classicMgLow12ResonanceGain (filtSet[f].resonance, filtSet[f].var);
                levelDb += 20.0f * std::log10 (resonanceGain) - pBase[fi.sourceWetTrim];
            }
            else if (importedMgLow24)
            {
                const float resonanceGain = classicMgLow12ResonanceGain (filtSet[f].resonance, filtSet[f].var);
                levelDb += 20.0f * std::log10 (resonanceGain);
                if (importedMix && pMod[fi.drive] != 0.0f)
                {
                    const double shift = classicFilterDrive (initialDrive + pMod[fi.drive]).makeupDb - classicFilterDrive (initialDrive).makeupDb;
                    levelDb += static_cast<float> (shift);
                }
            }
            else if (importedMix && ! usesClassicEmsLadder (filtSet[f], initialDrive) && ! usesClassicMgLadder (filtSet[f], initialDrive) && ! usesClassicDirtyMg (filtSet[f], initialDrive) && pMod[fi.drive] != 0.0f)
            {
                const double shift = classicFilterDrive (initialDrive + pMod[fi.drive]).makeupDb - classicFilterDrive (initialDrive).makeupDb;
                levelDb += static_cast<float> (shift);
            }
            const int gainLaw = static_cast<int> (pBase[fi.sourceGainLaw] + 0.5f);
            if (filtOn[f] && ! importedMgLow12 && ! importedMgLow24 && ! usesClassicMgLadder (filtSet[f], initialDrive) && gainLaw > 0 && (pMod[fi.cutoff] != 0.0f || pMod[fi.resonance] != 0.0f))
            {
                const double baseCutoff = (12.0 * std::log2 (pBase[fi.cutoff] / 440.0) + 67.0) / kClassicFilterCutoffSpan;
                const double cutoff = baseCutoff + pMod[fi.cutoff] / kClassicFilterCutoffSpan;
                const double oldLevel = classicFilterGainDb (gainLaw, baseCutoff, pBase[fi.resonance]);
                const double newLevel = classicFilterGainDb (gainLaw, cutoff, P (fi.resonance));
                levelDb += static_cast<float> (newLevel - oldLevel);
            }
            if (fi.sourceExtraGain >= 0)
                levelDb += pBase[fi.sourceExtraGain];   // the imported filter gain beyond the +12 dB end of the level knob
            uint32_t levelBits;
            std::memcpy (&levelBits, &levelDb, sizeof levelBits);
            if (g.referenceControl)
                filtLevel[f] = dbToGain (levelDb);
            else
            {
                if (levelBits != lvlKey[f])
                {
                    lvlGain[f] = dbToGain (levelDb);
                    lvlKey[f] = levelBits;
                }
                filtLevel[f] = lvlGain[f];
            }
        }
        if (fresh || g.noSmoothing || wakingFromZero || !filtOn[f])
            filtDryPrev[f] = filtDry[f];
        if (fresh || g.noSmoothing || wakingFromZero)
            filtLevelPrev[f] = filtLevel[f];
    }
    fresh = false;
}

namespace
{
/** The first write into a routing buffer: d[k] = 0.0f + a[k] * g, lane by lane the operations of simd::addScaled on a buffer of +0 (the same +0 + product, so a
    product of -0 gives +0 as before; NEON: the same vmulq / vaddq). */
inline void firstScaled (float* d, const float* a, float g, int n) noexcept
{
    int k = 0;
#if SB_NEON
    const float32x4_t vg = vdupq_n_f32 (g), zero = vdupq_n_f32 (0.0f);
    for (; k + 4 <= n; k += 4)
        vst1q_f32 (d + k, vaddq_f32 (zero, vmulq_f32 (vld1q_f32 (a + k), vg)));
#endif
    for (; k < n; ++k)
        d[k] = 0.0f + a[k] * g;
}
/** The same for simd::addTo: d[k] = 0.0f + b[k]. */
inline void firstAdd (float* d, const float* b, int n) noexcept
{
    int k = 0;
#if SB_NEON
    const float32x4_t zero = vdupq_n_f32 (0.0f);
    for (; k + 4 <= n; k += 4)
        vst1q_f32 (d + k, vaddq_f32 (zero, vld1q_f32 (b + k)));
#endif
    for (; k < n; ++k)
        d[k] = 0.0f + b[k];
}
} // namespace

void Voice::render (const MixOut& out, int n, int t0) noexcept
{
    if (t0 + n <= spanEnd)
    {
        renderSpan (out, n, t0, 0);
        return;
    }
    int done = 0;
    while (done < n && active)
    {
        const int pos = t0 + done;
        if (pos == spanEnd)
            tick (*gl, index, pos);
        const int count = std::min (n - done, spanEnd - pos);
        renderSpan (out, count, pos, done);
        done += count;
    }
}

// The matrix supplies the end-of-span level. For a direct custom LFO route
// the carrier needs the knob at each host frame, including a corner or wrap
// inside the span. The two carrier phases smooth the same frame's target.
const float* Voice::lfoLevelTargets (int o, int pos, int n, float* targets) const noexcept
{
    if (!oscTick[o].exactBand || oscPart[o].voicesRaw != 1 || oscCrossPreFader[o] || !gl->matrix || !gl->lfoContent)
        return nullptr;
    const auto& route = gl->matrix->lfoLevelRoute (o);
    if (route.lfo < 0)
        return nullptr;
    const LfoIdx& li = pidx->lfo[route.lfo];
    const auto& shape = gl->lfoContent->lfo[route.lfo];
    const float* base = gl->base;
    const int sync = static_cast<int> (base[li.sync] + 0.5f);
    if (!shape.present || shape.anyMod || base[li.shape] != 12 || base[li.syncType] != 0 || sync < 1 || sync > 3
        || base[li.smooth] >= 0.5f || base[li.fadeIn] > 0 || base[li.direction] != 0 || (li.swing >= 0 && base[li.swing] > 0) || base[li.stereo] != 0)
        return nullptr;
    const double beatStep = gl->bpm / (120.0 * gl->sampleRate);
    if (base[li.delay] > 0 && syncedDelayTime <= base[li.delay] * 0.001 + 0.5 * beatStep)
        return nullptr; // the existing gate holds the first point, even when followed by a vertical jump
    const int frames = spanEnd - spanStart;
    const float rate = lfoRateHz (sync, 0, static_cast<int> (base[li.division] + 0.5f), gl->bpm, 0, 0, 0, 0);
    const double step = vc.lfoFactor * rate / gl->sampleRate;
    const double end = lfoCore[route.lfo].offset + static_cast<double> (base[li.phase]) / 360.0;
    const double start = end - step * frames;
    const auto& fixed = shape.fixed;
    // A flat segment spanning the whole tick already has the correct scalar target.
    const double cycle = std::floor (end);
    if (start >= cycle)
    {
        const auto first = fixed.points.begin();
        const auto last = first + fixed.numPoints;
        const auto next = std::upper_bound (first, last, start - cycle,
            [] (double phase, const shapes::Point& point) { return phase < point.x; });
        if (next != first && next != last && end - cycle < next->x && (next[-1].step || next[-1].y == next->y))
            return nullptr;
    }
    const float baseKnob = std::sqrt (std::max (0.0f, base[pidx->osc[o].level] * 0.01f));
    for (int k = 0; k < n; ++k)
    {
        const double phase = end - (frames - pos - k - 1) * step;
        const float value = clamp01 (fixed.evaluate (static_cast<float> (phase - std::floor (phase))));
        const float knob = clamp01 (baseKnob + (route.offset + value * route.scale));
        targets[k] = (knob * knob) * classicWavetableGain;
    }
    return targets;
}

void Voice::renderSpan (const MixOut& out, int n, int t0, int outOffset) noexcept
{
    const int rampPos = t0 - spanStart;
    const int frames = spanEnd - spanStart;
    nextControlSample = static_cast<uint8_t> (t0 + n);
    const auto meterSource = [&] (int strip, const float* left, const float* right)
    {
        if (out.meterL == nullptr || out.meterR == nullptr) return;
        simd::addTo (out.meterL[strip] + outOffset, left, n);
        simd::addTo (out.meterR[strip] + outOffset, right, n);
    };

    if (!active || n <= 0)
        return;
    if (voiceZeroOutput)
    {
        const bool ref = gl->referenceControl;
        for (int o = 0; o < 4; ++o)
        {
            if (oscOn[o])
                osc[o].advanceSilentPhases (rampPos, n, frames);
            if (!ref)
                std::fill (oscMono[o] + t0, oscMono[o] + t0 + n, 0.0f);
            srcLevel[o] = 0.0f;
        }
        if (!ref)
            for (auto& mono : extMono)
                std::fill (mono + t0, mono + t0 + n, 0.0f);
        srcLevel[4] = srcLevel[5] = srcLevel[6] = 0.0f;
        for (int tg = 0; tg < 4; ++tg)
            lastBusL[tg] = lastBusR[tg] = 0.0f;
        outL = outR = 0.0f;
        lastLevel = 0.0f;
        return;
    }
    SB_SECTION (sections::renderOther);
    const float invP = frames == kControlPeriod ? 1.0f / kControlPeriod : 1.0f / static_cast<float> (frames);
    // A single wavetable with both voice filters bypassed has a common
    // amplitude gate for all its outputs. Its measured output filter follows ENV1.
    const bool plainAmpRoute = gl->base[pidx->classicMatrixTransfer] >= 0.5f
        && !filtOn[0] && !filtOn[1] && filtEnv1[0] && filtEnv1[1]
        && !noiseCh.on && std::count (std::begin (oscOn), std::end (oscOn), true) == 1
        && (gl->usedSources & SourceMask (((uint64_t (1) << 7) - 1) << kSrcOscA)).none();
    classicAmpFiltered = false;
    float ampK[kControlPeriod];
    if (ampRampStart == 0 && ampRampEnd == kControlPeriod)
        simd::rampLerp (ampK, ampPrev, ampCur, t0, n, invP);
    else
    {
        const int rampSamples = std::clamp (ampRampEnd - t0, 0, n);
        if (rampSamples > 0)
            simd::rampLerp (ampK, ampPrev, ampCur, t0 - ampRampStart, rampSamples, 1.0f / static_cast<float> (ampRampEnd - ampRampStart));
        std::fill (ampK + rampSamples, ampK + n, ampCur);
    }
    // Interpolate the exponential release itself between its control endpoints.
    // The sample increments form a geometric series; one exponent per span
    // gives the multiplier for the whole audio-rate ramp.
    if (plainAmpRoute && released && !killFading && ampPrev != ampCur && envCache[0].release > 0.0f)
    {
        const int length = ampRampEnd - ampRampStart;
        const int count = std::clamp (ampRampEnd - t0, 0, n);
        const double slope = envCache[0].releaseCurve / (envCache[0].release * gl->sampleRate);
        if (count > 0 && std::fabs (slope * length) > 1.0e-5)
        {
            const double scale = (ampCur - ampPrev) / std::expm1 (slope * length);
            const double multiplier = std::exp (slope);
            double power = std::exp (slope * (t0 - ampRampStart + 1));
            for (int k = 0; k < count; ++k)
            {
                ampK[k] = static_cast<float> (ampPrev + scale * (power - 1.0));
                power *= multiplier;
            }
        }
    }
    float oscL[4][kControlPeriod], oscR[4][kControlPeriod];
    // the targets: 0 Main, 1 Bus 1, 2 Bus 2, 3 Direct; "E" = through the amplitude envelope (env 1 on), "N" = past it
    // only the targets and filter inputs that something is added to are cleared (usedT / usedFin); the rest is never read
    // [0] = N, [1 .. 4] = through Env 1 .. 4 (a Noise gated by Env 2 .. Env 4 adds into [2] .. [4])
    float tX_L[5][4][kControlPeriod], tX_R[5][4][kControlPeriod];
    float fin_L[2][kControlPeriod], fin_R[2][kControlPeriod];
    float fout_L[2][kControlPeriod], fout_R[2][kControlPeriod];
    // the mono outputs of Noise, Filter 1 and Filter 2 of this chunk (the modulators of the warps in the next one). V6: written straight into extMono (nothing reads extMono after the
    // oscillators of this chunk), and only the samples of a source that is off are zeroed; the reference (TickGlobals::referenceControl) fills a zeroed local array and copies it.
    const bool ref = gl->referenceControl;
    float extNextRef[3][kControlPeriod];
    if (ref)
        std::memset (extNextRef, 0, sizeof extNextRef);
    float (*const extNext)[kControlPeriod] = ref ? extNextRef : extMono;
    bool extNoiseWritten = false;
    bool usedT[5][4] = {}; // [0 none, 1 .. 4 through Env 1 .. 4][target]
    bool usedFin[2] = {};
    // V6: the first write into a buffer is 0 + a * g (firstScaled), no fill with zeros before it; a buffer read with nothing written into it (a filter input) is zeroed then
    auto touchFin = [&] (int f)
    {
        if (!usedFin[f])
        {
            std::fill (fin_L[f], fin_L[f] + kControlPeriod, 0.0f);
            std::fill (fin_R[f], fin_R[f] + kControlPeriod, 0.0f);
            usedFin[f] = true;
        }
    };

    auto addScaled = [&] (float* dl, float* dr, const float* a, const float* b, float g)
    {
        simd::addScaled (dl, a, g, n);
        simd::addScaled (dr, b, g, n);
    };
    auto toFin = [&] (int f, const float* a, const float* b, float g)
    {
        if (!usedFin[f] && !ref)
        {
            firstScaled (fin_L[f], a, g, n);
            firstScaled (fin_R[f], b, g, n);
            usedFin[f] = true;
            return;
        }
        touchFin (f);
        addScaled (fin_L[f], fin_R[f], a, b, g);
    };
    auto toTarget = [&] (int target, int env1, const float* a, const float* b, float g)
    {
        float* zl = tX_L[env1][target];
        float* zr = tX_R[env1][target];
        if (!usedT[env1][target])
        {
            usedT[env1][target] = true;
            if (!ref)
            {
                firstScaled (zl, a, g, n);
                firstScaled (zr, b, g, n);
                return;
            }
            std::fill (zl, zl + kControlPeriod, 0.0f);
            std::fill (zr, zr + kControlPeriod, 0.0f);
        }
        addScaled (zl, zr, a, b, g);
    };
    const uint32_t effectiveSolo = gl != nullptr ? gl->mixerSoloMask : 0u;
    const uint32_t muteMask = gl != nullptr ? gl->mixerMuteMask : 0u;
    const bool anySolo = (effectiveSolo != 0);

    // Mute flags
    const bool f0Muted = (muteMask & (1u << 5)) != 0;
    const bool f1Muted = (muteMask & (1u << 6)) != 0;

    bool b1LeadsToSolo = false, b2LeadsToSolo = false;
    bool f1LeadsToSolo = false, f2LeadsToSolo = false;
    bool f1Reached = false, f2Reached = false;
    auto isSrcSolo = [effectiveSolo] (int srcId) noexcept { return (effectiveSolo & (1u << srcId)) != 0; };
    if (anySolo)
    {
        uint32_t edges = 0;
        for (int o = 0; o < 4; ++o)
            if (oscOn[o] && !oscWarpOnly[o])
            {
                edges |= mixerFilterBits (o, oscDest[o], oscBlend[o]);
                for (int b = 0; b < 2; ++b)
                    if (oscSend[o][b] > 0.0f) edges |= mixerSendBit (o, b);
            }
        if (noiseCh.on && (noiseGain > 0.0f || noiseGainPrev > 0.0f))
        {
            edges |= mixerFilterBits (4, noiseCh.dest, noiseBlend);
            for (int b = 0; b < 2; ++b)
                if (noiseSend[b] > 0.0f) edges |= mixerSendBit (4, b);
        }
        for (int f = 0; f < 2; ++f)
            for (int b = 0; b < 2; ++b)
                if (filtSend[f][b] > 0.0f) edges |= mixerSendBit (5 + f, b);
        const auto closure = computeMixerRouteState (effectiveSolo, muteMask, [&] (int index) noexcept {
            return gl->base[index];
        }, edges);
        b1LeadsToSolo = closure.busLeads[0];
        b2LeadsToSolo = closure.busLeads[1];
        f1LeadsToSolo = closure.filterLeads[0];
        f2LeadsToSolo = closure.filterLeads[1];
        f1Reached = closure.filterReached[0];
        f2Reached = closure.filterReached[1];
        if (out.mixerRoutes != nullptr)
            *out.mixerRoutes |= closure.activeMask();
    }

    // a source: its destination (0 Filter 1, 1 Filter 2, 2 both, 3 Effects, 4 Direct Out, 5 Filter blend, 6 None) and its taps to the buses
    auto route = [&] (int srcId, int dest, int env1, const float* a, const float* b, float blend, float blendCos, float blendSin, float send1, float send2)
    {
        const bool srcMuted = srcId >= 0 && (muteMask & (1u << srcId)) != 0;
        if (srcMuted)
            return;

        float gFin1 = 1.0f;
        float gFin2 = 1.0f;
        float gMain = 1.0f;
        float gDirect = 1.0f;
        float gSend1 = 1.0f;
        float gSend2 = 1.0f;

        if (anySolo)
        {
            const bool srcSolo = srcId >= 0 && isSrcSolo (srcId);

            gFin1 = (srcSolo || f1LeadsToSolo) ? 1.0f : 0.0f;
            gFin2 = (srcSolo || f2LeadsToSolo) ? 1.0f : 0.0f;
            gMain = srcSolo ? 1.0f : 0.0f;
            gDirect = srcSolo ? 1.0f : 0.0f;
            gSend1 = (srcSolo || b1LeadsToSolo) ? 1.0f : 0.0f;
            gSend2 = (srcSolo || b2LeadsToSolo) ? 1.0f : 0.0f;
        }

        switch (dest)
        {
            case 0: if (gFin1 > 0.0f) toFin (0, a, b, gFin1); break;
            case 1: if (gFin2 > 0.0f) toFin (1, a, b, gFin2); break;
            case 2:
                if (gFin1 > 0.0f) toFin (0, a, b, gFin1);
                if (gFin2 > 0.0f) toFin (1, a, b, gFin2);
                break;
            case 3: if (gMain > 0.0f) toTarget (0, env1, a, b, gMain); break;
            case 4: if (gDirect > 0.0f) toTarget (3, env1, a, b, gDirect); break;
            case 5: // filter blend (0 = Filter 1 only)
                if (linearFilterBlend)
                {
                    blendCos = 1.0f - blend;
                    blendSin = blend;
                }
                if (gFin1 > 0.0f) toFin (0, a, b, blendCos * gFin1);
                if (gFin2 > 0.0f) toFin (1, a, b, blendSin * gFin2);
                break;
            default: break;
        }
        // an imported phaser delays what passes it by the round trip of its double rate chain, the source phaser does not: the sends of a source that feeds the filters go through
        // the same round trip
        const bool filterDest = dest <= 2 || dest == 5;
        if (filterDest && srcId >= 0 && ((send1 > 0.0f && gSend1 > 0.0f) || (send2 > 0.0f && gSend2 > 0.0f)))
        {
            int owner = -1;
            for (int f = 0; f < 2; ++f)
                if (filtOn[f] && filt[f].hasPhaserLatency())
                    owner = f;
            if (owner >= 0)
            {
                float sendL[kControlPeriod], sendR[kControlPeriod];
                filt[owner].matchPhaserLatency (a, b, sendL, sendR, n, 2 + srcId);
                if (send1 > 0.0f && gSend1 > 0.0f)
                    toTarget (1, env1, sendL, sendR, send1 * gSend1);
                if (send2 > 0.0f && gSend2 > 0.0f)
                    toTarget (2, env1, sendL, sendR, send2 * gSend2);
                return;
            }
        }
        if (send1 > 0.0f && gSend1 > 0.0f)
            toTarget (1, env1, a, b, send1 * gSend1);
        if (send2 > 0.0f && gSend2 > 0.0f)
            toTarget (2, env1, a, b, send2 * gSend2);
    };

    // ---- sources
    // Under classicMatrixTransfer, render an unwarped Sub (osc 4) before oscillators 1..3 so kPD_SUB/kFM_SUB read zero-lag oscMono[3].
    const bool subFirst = gl != nullptr && gl->base != nullptr && pidx != nullptr
                          && gl->base[pidx->classicMatrixTransfer] >= 0.5f
                          && oscOn[3] && oscPart[3].warp[0] == 0 && oscPart[3].warp[1] == 0;
    // Imported mode: an oscillator that another one reads as its warp modulator (the _OSC, _OSC2 and Sub entries) is rendered before the reader, so the reader sees the modulator's
    // current samples as the reference does; the index order stays where there is no such dependency or where two oscillators read each other.
    int order[4] = { 0, 1, 2, 3 };
    unsigned reads[4] = {}, gainReads[4] = {}; // the oscillators each oscillator reads as a warp modulator (imported mode); the ones read by PD, AM and RM entries (they carry the source gain)
    float crossScaled[2][kControlPeriod];
    if (subFirst)
        order[0] = 3, order[1] = 0, order[2] = 1, order[3] = 2;
    if (gl != nullptr && gl->base != nullptr && pidx != nullptr && gl->base[pidx->classicMatrixTransfer] >= 0.5f)
    {
        bool any = false;
        for (int o = 0; o < 4; ++o)
            for (int k = 0; oscOn[o] && k < 2; ++k)
            {
                const int cs = warpCrossSource (oscPart[o].warp[k]);
                int src = -1;
                if (cs == 0 || cs == 1)
                {
                    int c = 0;
                    for (int j = 0; j < 4 && src < 0; ++j)
                        if (j != o && c++ == cs)
                            src = j;
                }
                else if (cs == 3)
                    src = o == 3 ? 2 : 3;
                if (src >= 0 && oscOn[src])
                {
                    reads[o] |= 1u << src, any = true;
                    const int w = oscPart[o].warp[k];
                    if (w == kWarpPdAClassic || w == kWarpPdBClassic || w == kWarpPdA || w == kWarpPdB || w == kWarpAmA || w == kWarpAmB || w == kWarpRmA || w == kWarpRmB)
                        gainReads[o] |= 1u << src;
                }
            }
        if (any)
        {
            int sorted[4], done = 0;
            unsigned placed = 0;
            for (int pass = 0; pass < 4 && done < 4; ++pass)
            {
                bool progress = false;
                for (int i = 0; i < 4; ++i)
                {
                    const int o = order[i];
                    if ((placed >> o & 1u) == 0u && (reads[o] & ~placed) == 0u)
                    {
                        sorted[done++] = o, placed |= 1u << o, progress = true;
                        break;
                    }
                }
                if (!progress) // a cycle: place the first one left in the index order
                    for (int i = 0; i < 4; ++i)
                        if ((placed >> order[i] & 1u) == 0u)
                        {
                            sorted[done++] = order[i], placed |= 1u << order[i];
                            break;
                        }
            }
            for (int i = 0; i < 4; ++i)
                order[i] = sorted[i];
        }
    }
    for (int step = 0; step < 4; ++step)
    {
        const int o = order[step];
        if (!oscOn[o])
            continue; // nothing reads oscL / oscR of an oscillator that is off (route () is not reached)
        SB_OSC_SECTION(o);
        const float* cross[6];
        int c = 0;
        for (int j = 0; j < 4; ++j)
            if (j != o && c < 2)
            {
                const float* srcMono = oscMono[j] + t0;
                // an oscillator read as a PD, AM or RM modulator carries the measured source gain of the imported mode
                if (j < 3 && (gainReads[o] >> j & 1u) != 0u)
                {
                    for (int k = 0; k < n; ++k)
                        crossScaled[c][k] = srcMono[k] * classicOscCrossGain;
                    srcMono = crossScaled[c];
                }
                cross[c++] = srcMono;
            }
        cross[2] = extMono[0] + t0;                        // Noise
        cross[3] = oscMono[o == 3 ? 2 : 3] + t0;           // Z: Osc 4 for Osc 1..3, Osc 3 for Osc 4
        cross[4] = extMono[1] + t0;                        // Filter 1
        cross[5] = extMono[2] + t0;                        // Filter 2
        float w0 = 1.0f, w1 = 1.0f;
        if (lib[o] && (lib[o]->type() != kOscTypeWavetable || lib[o]->libraryRunning()))
            lib[o]->wavetableWeights (t0, n, w0, w1);
        float rawL[kControlPeriod], rawR[kControlPeriod];
        const bool meterRaw = out.meterL != nullptr && out.meterR != nullptr;
        bool filtered = false;
        if (w0 > 0.0f || w1 > 0.0f)
        {
            const bool gate = plainAmpRoute && oscEnvSel[o] == 1 && w0 == 1.0f && w1 == 1.0f
                && (!lib[o] || !lib[o]->libraryRunning());
            float levelTargets[kControlPeriod];
            const float* levels = lfoLevelTargets (o, rampPos, n, levelTargets);
            filtered = osc[o].render (rampPos, n, oscL[o], oscR[o], cross, gl->sampleRate, gate ? ampK : nullptr,
                                      gate && meterRaw ? rawL : nullptr, gate && meterRaw ? rawR : nullptr, frames, levels);
            classicAmpFiltered |= filtered;
            if (w0 != 1.0f || w1 != 1.0f)
            {
                // (k + 1) / n = (k + 1) * (1 / n) exactly when n is a power of two (see WtOsc::render)
                const bool nPow2 = (n & (n - 1)) == 0;
                const float invN = 1.0f / static_cast<float> (n);
                for (int k = 0; k < n; ++k)
                {
                    const float g = lerp (w0, w1, nPow2 ? static_cast<float> (k + 1) * invN : static_cast<float> (k + 1) / static_cast<float> (n));
                    oscL[o][k] *= g;
                    oscR[o][k] *= g;
                }
            }
        }
        else
        {
            std::fill (oscL[o], oscL[o] + n, 0.0f);
            std::fill (oscR[o], oscR[o] + n, 0.0f);
        }
        if (lib[o] && lib[o]->libraryRunning())
        {
            float tl[kControlPeriod], tr[kControlPeriod];
            { SB_SECTION (sections::oscLib); lib[o]->render (rampPos, n, tl, tr, cross, invP); }
            simd::addTo (oscL[o], tl, n);
            simd::addTo (oscR[o], tr, n);
        }
        // The optional ungated carrier belongs only to the meter; control/voice state must not depend on display requests.
        simd::halfSum (oscMono[o] + t0, oscL[o], oscR[o], n);
        if (o == 3 && classicSubPulseCross)
        {
            // The measured Sub pulse has inverted polarity (+0.745 for 73-75% / -0.745 for 25-27% with DC mean) vs zero-mean 25% kWavetableSub frame 5 (+1.0 / -0.333).
            for (int k = 0; k < n; ++k)
                oscMono[3][t0 + k] = 0.3725f - 1.1175f * oscMono[3][t0 + k];
        }
        srcLevel[o] = oscMono[o][t0 + n - 1];
        if (oscOutScale[o] != 1.0f || oscOutScalePrev[o] != 1.0f)
        {
            const bool nPow2 = (n & (n - 1)) == 0;
            const float invN = 1.0f / static_cast<float> (n);
            for (int k = 0; k < n; ++k)
            {
                const float gScale = lerp (oscOutScalePrev[o], oscOutScale[o], nPow2 ? static_cast<float> (k + 1) * invN : static_cast<float> (k + 1) / static_cast<float> (n));
                oscL[o][k] *= gScale;
                oscR[o][k] *= gScale;
            }
        }
        if (oscWarpOnly[o])
            continue;   // Key Warp: out of its key range the oscillator only warps the others (its signal is in oscMono), it is not routed and not in the mixer strips
        meterSource (o, filtered && meterRaw ? rawL : oscL[o], filtered && meterRaw ? rawR : oscR[o]);
        route (o, oscDest[o], oscEnvSel[o], oscL[o], oscR[o], oscBlend[o], oscBlendCos[o], oscBlendSin[o], oscSend[o][0], oscSend[o][1]);
    }
    if (noiseCh.on && (noiseGain > 0.0f || noiseGainPrev > 0.0f))
    {
        SB_SECTION (sections::noise);
        // noise.pitch: the generator played at another rate (down: the band shrinks, up: white but quieter) and noise.filter
        const NoiseCoeffs& nc = noiseCoeffs.get (noisePitchSemis, noiseFilterAmount, gl->sampleRate, classicNoiseGenerator);
        const float pitchGain = nc.pitchGain, lpC = nc.lpC, fC = nc.fC;
        const float fa = noiseFilterAmount;
        const bool classicBq = classicNoiseGenerator;
        const float nb0 = nc.b0, nb1 = nc.b1, nb2 = nc.b2, na1 = nc.a1, na2 = nc.a2;
        auto shapeNoiseCh = [&] (int ch, float x) noexcept
        {
            float* lp = noiseLp[ch];
            if (lpC < 1.0f)
                for (int i = 0; i < 4; ++i)
                    x = (lp[i] += lpC * (x - lp[i]));
            x *= pitchGain;
            float* f = noiseFilt[ch];
            if (classicBq)
            {
                if (std::fabs (fa) <= 1.0e-4f)
                    return x;
                const float y = nb0 * x + f[0];
                f[0] = flushDenormal (nb1 * x - na1 * y + f[1]);
                f[1] = flushDenormal (nb2 * x - na2 * y);
                return y;
            }
            f[0] += fC * (x - f[0]);
            f[1] += fC * (f[0] - f[1]);
            if (fa < -1.0e-4f)
                return f[1];
            if (fa > 1.0e-4f)
                return x - f[1];
            return x;
        };
        auto shapeNoise = [&] (float& l, float& r) noexcept
        {
            l = shapeNoiseCh (0, l);
            r = shapeNoiseCh (1, r);
        };
        float nl[kControlPeriod], nr[kControlPeriod];
        const float gl2 = noisePanL, gr2 = noisePanR;
        if (noiseUseSample)
        {
            noiseSv.process (nl, nr, n);
            if (classicNoisePlayback)
            {
                classicwt::filterPlain (nl, n, noiseOutputHistory[0]);
                classicwt::filterPlain (nr, n, noiseOutputHistory[1]);
            }
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (rampPos + k + 1) * invP;
                const float g = lerp (noiseGainPrev, noiseGain, t);
                nl[k] *= g * 2.0f * gl2; // the sample voice's own centre pan law (-3 dB) is undone
                nr[k] *= g * 2.0f * gr2;
            }
        }
        else
        {
            const bool fastNoise = (gl->economy & kEconomyMath) != 0;
            const float genTrim = classicNoiseGenerator ? 0.47643f : 1.0f; // -6.44 dB generator trim for the classic noise profile
            const float lScale = 1.41421356f * gl2 * genTrim;
            const float rScale = 1.41421356f * gr2 * genTrim;
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (rampPos + k + 1) * invP;
                const float g = lerp (noiseGainPrev, noiseGain, t);
                float a = noiseSample (noiseColour, noiseState[0], noiseRng, noiseColourK, fastNoise);
                float b = noiseStereo > 0.0f ? lerp (a, noiseSample (noiseColour, noiseState[1], noiseRng, noiseColourK, fastNoise), noiseStereo) : a;
                if (noiseColour <= 3)
                    shapeNoise (a, b);
                nl[k] = a * g * lScale;
                nr[k] = b * g * rScale;
            }
        }
        simd::halfSum (extNext[0] + t0, nl, nr, n);
        extNoiseWritten = true;
        srcLevel[4] = 0.5f * (nl[n - 1] + nr[n - 1]);
        meterSource (4, nl, nr);
        route (4, noiseCh.dest, noiseEnvSel, nl, nr, noiseBlend, noiseBlendCos, noiseBlendSin, noiseSend[0], noiseSend[1]);
    }

    // ---- filters (series routing feeds one into the other)
    auto runFilter = [&] (int f)
    {
        if (!filtOn[f] && !usedFin[f])
        {
            std::fill (extNext[1 + f] + t0, extNext[1 + f] + t0 + n, 0.0f);
            srcLevel[5 + f] = 0.0f;
            return;
        }
        touchFin (f);
        if (filtOn[f])
        {
            SB_SECTION (f == 0 ? sections::filter1 : sections::filter2);
            bool hasAudioCut = false;
            const AudioCutoffState* const audioCut = audioCutState();
            if (audioCut != nullptr && audioCut->count > 0 && gl != nullptr && gl->matrix != nullptr)
            {
                for (int m = 0; m < audioCut->count; ++m)
                    if (audioCut->mods[m].filter == f) { hasAudioCut = true; break; }
            }
            if (hasAudioCut)
            {
                float cutL[kControlPeriod], cutR[kControlPeriod];
                const float baseL = filtSet[f].cutoffHz;
                const float baseR = filtSet[f].cutoffHzR > 0.0f ? filtSet[f].cutoffHzR : baseL;
                auto* const readout = gl->voiceReadout != nullptr ? &gl->voiceReadout[index] : nullptr;
                if (readout != nullptr)
                    readout->audioModSlots[f] = 0;
                const auto filterCutoffSample = [&] (int k, uint64_t* activity)
                {
                    float dL = 0.0f, dR = 0.0f;
                    for (int m = 0; m < audioCut->count; ++m)
                    {
                        const AudioCutoffMod& am = audioCut->mods[m];
                        if (am.filter != f) continue;
                        const int s = gl->matrix->slotSource (am.slot);
                        float raw = 0.0f;
                        if (s >= kSrcOscA && s <= kSrcOscD)
                            raw = oscMono[s - kSrcOscA][t0 + k];
                        else if (s == kSrcNoise)
                            raw = extNoiseWritten ? extNext[0][t0 + k] : 0.0f;
                        else if (s == kSrcFilter1)
                            raw = extNext[1][t0 + k];
                        else if (s == kSrcFilter2)
                            raw = extNext[2][t0 + k];
                        const float shaped = gl->matrix->evalAudioSource (am.slot, raw);
                        const float dl = shaped * am.scaleL, dr = shaped * am.scaleR;
                        dL += dl;
                        dR += dr;
                        if (activity != nullptr && (dl != 0.0f || dr != 0.0f))
                            *activity |= uint64_t (1) << gl->matrix->slotIndex (am.slot);
                    }
                    cutL[k] = std::clamp (baseL * std::exp2 (dL * (1.0f / 12.0f)), 4.0f, 20000.0f);
                    cutR[k] = std::clamp (baseR * std::exp2 (dR * (1.0f / 12.0f)), 4.0f, 20000.0f);
                };
                for (int k = 0; k < n - 1; ++k)
                    filterCutoffSample (k, nullptr);
                filterCutoffSample (n - 1, readout != nullptr && noteSerial == gl->newestSerial ? &readout->audioModSlots[f] : nullptr);
                if (readout != nullptr)
                    readout->filterCutoff[f] = cutL[n - 1];
                filt[f].processWithCutoffs (fin_L[f], fin_R[f], fout_L[f], fout_R[f], cutL, cutR, n, rampPos);
            }
            else
                filt[f].process (fin_L[f], fin_R[f], fout_L[f], fout_R[f], n, rampPos);
        }
        else
        {
            std::copy (fin_L[f], fin_L[f] + n, fout_L[f]);
            std::copy (fin_R[f], fin_R[f] + n, fout_R[f]);
        }
        if (filtDryPrev[f].amount > 0.0f || filtDry[f].amount > 0.0f)
        {
            const auto& previous = filtDryPrev[f].amount > 0.0f ? filtDryPrev[f] : filtDry[f];
            const auto& next = filtDry[f].amount > 0.0f ? filtDry[f] : previous;
            // the imported phaser delays its signal by its double rate round trip, the source phaser does not: the dry branch goes through the same round trip
            float dryEqL[kControlPeriod], dryEqR[kControlPeriod];
            const float* dryInL = fin_L[f];
            const float* dryInR = fin_R[f];
            if (filt[f].hasPhaserLatency())
            {
                filt[f].matchPhaserLatency (fin_L[f], fin_R[f], dryEqL, dryEqR, n, 0);
                dryInL = dryEqL;
                dryInR = dryEqR;
            }
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (rampPos + k + 1) * invP;
                const float mix = lerp (filtDryPrev[f].amount, filtDry[f].amount, t);
                const float wet = (1.0f - mix) * lerp (filtLevelPrev[f], filtLevel[f], t);
                const float dry = mix * lerp (previous.scale, next.scale, t);
                const float knee = lerp (previous.knee, next.knee, t);
                if (knee > 0.0f)
                {
                    fout_L[f][k] = wet * fout_L[f][k] + dry * classicFilterDriveSample (dryInL[k], knee);
                    fout_R[f][k] = wet * fout_R[f][k] + dry * classicFilterDriveSample (dryInR[k], knee);
                }
                else
                {
                    fout_L[f][k] = wet * fout_L[f][k] + dry * dryInL[k];
                    fout_R[f][k] = wet * fout_R[f][k] + dry * dryInR[k];
                }
            }
        }
        // a level of exactly 1 in both periods: the ramp a + (b - a) * t is 1 + 0 * t = 1 for every sample and x * 1 is x (only a denormal x would differ, and every reader below
        // takes a denormal as 0 where the multiply would have: flush-to-zero on the device and in the flush-to-zero tests). The reference multiplies.
        else if (ref || filtLevelPrev[f] != 1.0f || filtLevel[f] != 1.0f)
        {
            float gk[kControlPeriod];
            simd::rampLerp (gk, filtLevelPrev[f], filtLevel[f], rampPos, n, invP);
            simd::mulBy (fout_L[f], gk, n);
            simd::mulBy (fout_R[f], gk, n);
        }
        simd::halfSum (extNext[1 + f] + t0, fout_L[f], fout_R[f], n);
        srcLevel[5 + f] = 0.5f * (fout_L[f][n - 1] + fout_R[f][n - 1]);
        meterSource (5 + f, fout_L[f], fout_R[f]);
    };
    auto toMain = [&] (int f, bool suppress)
    {
        if (!usedFin[f])
            return;
        const int filtId = 5 + f;
        const bool filtMuted = (muteMask & (1u << filtId)) != 0;
        if (filtMuted)
            return;

        float fGainMain = 1.0f;
        float fGainSend1 = 1.0f;
        float fGainSend2 = 1.0f;

        if (anySolo)
        {
            const bool filtReached = (f == 0 ? f1Reached : f2Reached);

            fGainMain = filtReached ? 1.0f : 0.0f;
            fGainSend1 = (filtReached || b1LeadsToSolo) ? 1.0f : 0.0f;
            fGainSend2 = (filtReached || b2LeadsToSolo) ? 1.0f : 0.0f;
        }

        // the output of a filter: Effects only (Main), Direct out or None; the taps to the buses stay whatever the destination is
        if (!suppress && filtDest[f] != 2 && fGainMain > 0.0f)
            toTarget (filtDest[f] == 1 ? 3 : 0, filtEnv1[f], fout_L[f], fout_R[f], fGainMain);
        if (filtSend[f][0] > 0.0f && fGainSend1 > 0.0f)
            toTarget (1, filtEnv1[f], fout_L[f], fout_R[f], filtSend[f][0] * fGainSend1);
        if (filtSend[f][1] > 0.0f && fGainSend2 > 0.0f)
            toTarget (2, filtEnv1[f], fout_L[f], fout_R[f], filtSend[f][1] * fGainSend2);
    };
    // series: the output of the first filter is added to the input of the second (the first write into an empty input: 0 + x, V6)
    auto addFin = [&] (int f, const float* l, const float* r)
    {
        if (!usedFin[f] && !ref)
        {
            firstAdd (fin_L[f], l, n);
            firstAdd (fin_R[f], r, n);
            usedFin[f] = true;
            return;
        }
        touchFin (f);
        simd::addTo (fin_L[f], l, n);
        simd::addTo (fin_R[f], r, n);
    };
    // The serial edge itself must lie on a solo path. Separate solos may
    // authorize the first filter's send and the second filter's dry output.
    if (routing == 2) // series 2 -> 1
    {
        runFilter (1);
        if (usedFin[1] && !f1Muted && (!anySolo || f2Reached || f1LeadsToSolo))
            addFin (0, fout_L[1], fout_R[1]);
        runFilter (0);
        toMain (0, false);
        toMain (1, true); // the output of the first filter went on into the second: only its taps stay
    }
    else if (routing == 1) // series 1 -> 2
    {
        runFilter (0);
        if (usedFin[0] && !f0Muted && (!anySolo || f1Reached || f2LeadsToSolo))
            addFin (1, fout_L[0], fout_R[0]);
        runFilter (1);
        toMain (1, false);
        toMain (0, true);
    }
    else
    {
        runFilter (0);
        runFilter (1);
        // parallel: an imported phaser delays its output by the round trip of its double rate chain, the source phaser does not: the filter beside it goes through the same round trip
        // (the sends of the sources that feed the filters do too, see route ())
        if (usedFin[0] && usedFin[1])
            for (int f = 0; f < 2; ++f)
                if (filtOn[f] && filt[f].hasPhaserLatency() && !(filtOn[1 - f] && filt[1 - f].hasPhaserLatency()))
                    filt[f].matchPhaserLatency (fout_L[1 - f], fout_R[1 - f], fout_L[1 - f], fout_R[1 - f], n, 1);
        toMain (0, false);
        toMain (1, false);
    }

    if (ref)
        for (int j = 0; j < 3; ++j)
            std::copy (extNext[j] + t0, extNext[j] + t0 + n, extMono[j] + t0);
    else
        if (!extNoiseWritten)
            std::fill (extMono[0] + t0, extMono[0] + t0 + n, 0.0f); // runFilter writes both filter signals in every routing
    // ---- amplitude, velocity, declick, fade (only the targets that received something are mixed: the others would add exact zeros)
    SB_SECTION (sections::renderFinal);
    float lastL = 0.0f, lastR = 0.0f;
    float vgK[kControlPeriod];
    if (classicAmpFiltered)
        std::fill_n (ampK, n, 1.0f);
    simd::rampLerp (vgK, velGainPrev, velGain, rampPos, n, invP);
    float xK[5][kControlPeriod]; // [2 .. 4]: the gain of Env 2 .. Env 4 that gates a source
    for (int k = 2; k <= 4; ++k)
        if ((gateEnvMask >> k & 1) != 0)
            simd::rampLerp (xK[k], envGatePrev[k], envGateCur[k], rampPos, n, invP);
    for (int tg = 0; tg < 4; ++tg)
    {
        const bool ue = usedT[1][tg], un = usedT[0][tg], ux = usedT[2][tg] || usedT[3][tg] || usedT[4][tg];
        const bool hasDeclick = declickPos > 0 && (declickL[tg] != 0.0f || declickR[tg] != 0.0f);
        if ((!ref || tg != 0) && !ue && !un && !ux && !hasDeclick)
        {
            lastBusL[tg] = lastBusR[tg] = 0.0f;
            continue;
        }
        // the sound of this target for the period: ((E * amp) + N) * velocity gain, left and right
        float ml[kControlPeriod], mr[kControlPeriod];
        auto mixLane = [&] (float* m, const float* e, const float* nn)
        {
            int k = 0;
#if SB_NEON
            const float32x4_t zero = vdupq_n_f32 (0.0f);
            for (; k + 4 <= n; k += 4)
            {
                const float32x4_t ea = ue ? vmulq_f32 (vld1q_f32 (e + k), vld1q_f32 (ampK + k)) : zero;
                const float32x4_t sum = vaddq_f32 (ea, un ? vld1q_f32 (nn + k) : zero);
                vst1q_f32 (m + k, vmulq_f32 (sum, vld1q_f32 (vgK + k)));
            }
#endif
            for (; k < n; ++k)
                m[k] = ((ue ? e[k] * ampK[k] : 0.0f) + (un ? nn[k] : 0.0f)) * vgK[k];
        };
        mixLane (ml, tX_L[1][tg], tX_L[0][tg]);
        mixLane (mr, tX_R[1][tg], tX_R[0][tg]);
        for (int k = 2; k <= 4; ++k)   // the sources gated by Env 2 .. Env 4: the gain ramp of that envelope, then the velocity gain
            if (usedT[k][tg])
                for (int i = 0; i < n; ++i)
                {
                    const float gk = xK[k][i] * vgK[i];
                    ml[i] += tX_L[k][tg][i] * gk;
                    mr[i] += tX_R[k][tg][i] * gk;
                }
        if (hasDeclick)
        {
            const int dcN = std::min (n, static_cast<int> (declickPos));
            for (int k = 0; k < dcN; ++k)
            {
                const float w = static_cast<float> (declickPos - k) * (1.0f / 64.0f);
                ml[k] += declickL[tg] * w;
                mr[k] += declickR[tg] * w;
            }
        }
        lastBusL[tg] = ml[n - 1];
        lastBusR[tg] = mr[n - 1];
        if (tg == 0)
        {
            lastL = ml[n - 1];
            lastR = mr[n - 1];
        }
        if (ref)
        {
            simd::addScaled (out.l[tg] + outOffset, ml, 1.0f, n);
            simd::addScaled (out.r[tg] + outOffset, mr, 1.0f, n);
        }
        else
        {
            simd::addTo (out.l[tg] + outOffset, ml, n); // d += m * 1.0f is d += m exactly
            simd::addTo (out.r[tg] + outOffset, mr, n);
        }
    }
    declickPos = static_cast<int16_t> (std::max (0, static_cast<int> (declickPos) - n));
    outL = lastL;
    outR = lastR;
    lastLevel = std::max (std::fabs (lastL), std::fabs (lastR));
}
} // namespace synth
} // namespace synthyboy
