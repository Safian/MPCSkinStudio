// SynthyBoy - engine: the table positions of the keys the engine reads, resolved once (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>

#include "synthyboy/modulation.h"
#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
struct OscIdx
{
    int on, level, pan, transpose, tune, wavetable, frame, frameSpread, phase, randomPhase, destination, env, pitchCoarse, pitchTrack, bendTrack;
    int uniVoices, uniDetune, uniCurve, uniSpread, uniBlend, uniMode, uniRange, uniLaw, uniBlendShape, uniStack, uniStackRepeat;
    int warpType, warpAmount, warpPhase, warpSpread, warp2Type, warp2Amount, warp2Phase, warp2Spread;
    int keyLow, keyHigh, velLow, velHigh, type;
    int fixedPitch, transposeSnap, phaseLegato, phaseMemory, keyFold, keyWarp;   // the options of the oscillator options page
    int octaveMod;                                                                // the destination of an imported Octave modulation (whole octaves added to the transpose)
    int hzOffset;                                                                 // imported Ratio pitch mode: a fixed offset in Hz added to the frequency of the ratio
    int pitchMode;                                                                // the pitch mode choice of the oscillator (2: Ratio)
    int filterBlend, bus1Send, bus2Send;
    int lowestOnly;
};

struct NoiseIdx
{
    int on, level, pan, destination, env, sample, stereo, keytrack, pitch, fine;
    int filterBlend, bus1Send, bus2Send;
    int type, phase, randomPhase, loop, bounce;
    int classicPlayback, classicPitchOffset;
    int keyLow, keyHigh;
};

struct FilterIdx
{
    int on, model, style, cutoff, resonance, drive, sourceDrive, sourceGainLaw, sourceWetTrim, blend, mix, keytrack, var, pan, level, env1, destination, combOffset, formantX, formantY, formantRes, formantSpread, formantTranspose, cleanMode, bus1Send, bus2Send, phaserStages, phaserNegative, phaserVar, sourceExtraGain;
};

struct EnvIdx
{
    int delay, attack, hold, decay, sustain, release, attackCurve, decayCurve, releaseCurve;
    int units, legatoInverted, delayBeats, attackBeats, holdBeats, decayBeats, releaseBeats;
};

struct LfoIdx
{
    int shape, rate, sync, division, syncType, phase, fadeIn, delay, smooth, smoothTime, stereo, keyTranspose, keyTune, mono, direction, host, swing;
};

struct RlfoIdx
{
    int style, rate, sync, division, syncType, stereo, keyTranspose, keyTune, fadeIn, sourceLfo, smooth;
};

struct MasterIdx
{
    int volume, polyphony, bendRange, velocityTrack, transpose, tune, legato, portTime, portSlope, portAlways, portScaled, bendDownRange, bendDownLink,
        stereoSpread, sameNote, stealPriority, voiceOverride, polyLegato,
        scaleKey, scaleType, scaleMode, tuningA4, tuningScale, tuningMts, mpeOn, mpeBendRange, mpeXyz, mpeYModwheel, mpeBendToX, mpeYBipolar, stereoRouting,
        curveVelLegato, curveNoteLegato, voicePhaseLegato, tuningMtsNoteOnOnly;
};

/** The per voice panel. */
struct VoiceCtlIdx
{
    int on, length;
    int step[8][6];  // pan, detune, cutoff, env, mod1, mod2
    int randPan, randCutoff, randEnv, randDetune, rand10x, scaleEnv, scaleLfo, scaleLfoMode;
    int osc[5];      // A, B, C, D (voicectl.osc.sub), noise
    bool enabled (const float* base) const noexcept { return base[on] >= 0.5f; }
    float lfoFactor (const float* base) const noexcept
    {
        if (! enabled (base)) return 1.0f;
        const float scale = base[scaleLfo] * 0.01f;
        return base[scaleLfoMode] >= 0.5f ? scale : 1.0f / std::max (scale, 0.01f);
    }
};

/** Positions in paramTable() of every key the engine reads (-1 when a key does not exist). Built once, immutable. */
/** The key clip player: a note on plays the notes of one clip, transposed to the key. */
struct ClipIdx
{
    int on, root, count, quantize, quantizePhase;
    int note[16], velocity[16];
};

struct ParamIndex
{
    OscIdx osc[4];
    NoiseIdx noise;
    FilterIdx filter[2];
    EnvIdx env[6];
    LfoIdx lfo[10];
    RlfoIdx rlfo[4];
    int macro[kNumMacros];
    int classicSub, filterRouting, filterLinearBlend, classicWarpTransfer, classicCutoffDepth, classicMatrixTransfer;
    ClipIdx clip;
    MasterIdx master;
    int bus1Level, bus2Level, directLevel, bus1Dest, bus2Dest, bus1Bypass, bus2Bypass, mainBypass;
    VoiceCtlIdx vctl;
    ModSlotParams slot[kNumModSlots];
    int count = 0; // paramCount ()
};

const ParamIndex& paramIndex() noexcept;
} // namespace synth
} // namespace synthyboy
