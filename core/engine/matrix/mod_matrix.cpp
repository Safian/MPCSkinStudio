// SynthyBoy - engine: the modulation matrix.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include "mod_matrix.h"
#include "../dsp/fastmath.h"

#include <cstring>
#include <vector>

#include "../dsp/util.h"
#include "synthyboy/shapes/shape.h"
#include "synthyboy/filters/filter_types.h"

namespace synthyboy
{
namespace synth
{
namespace
{
bool startsWith (const char* s, const char* prefix) noexcept
{
    return std::strncmp (s, prefix, std::strlen (prefix)) == 0;
}

/** Per voice parameters: everything the voice reads; the rest (master, effects) is modulated by the global sources only. The master tune and transpose are the exception: the pitch of
    the note is the voice's, so the voice matrix modulates them. */
bool isVoiceParam (const ParamInfo& info) noexcept
{
    static const char* const prefixes[] = { "osc", "noise.", "filter1.", "filter2.", "env", "lfo", "rlfo", "mod", "master.tune", "master.transpose", "master.portamento.time" };
    for (const char* p : prefixes)
        if (startsWith (info.key, p))
            return true;
    return false;
}
} // namespace

namespace
{
bool endsWith (const char* s, const char* suffix) noexcept
{
    const size_t n = std::strlen (s), m = std::strlen (suffix);
    return n >= m && std::strcmp (s + n - m, suffix) == 0;
}

// Exponents fitted to the source modulation knob at its integer-percent steps.
// Both input curves use this transfer. Compile it once whenever the slot changes.
float classicMatrixExponent (float knob) noexcept
{
    static constexpr float exponents[] = {
        -53.530f, -30.363f, -23.822f, -22.107f, -20.776f, -19.688f, -17.970f, -17.267f, -16.637f, -15.547f,
        -15.068f, -14.625f, -14.212f, -13.463f, -13.120f, -12.796f, -12.489f, -11.917f, -11.650f, -11.394f,
        -10.913f, -10.686f, -10.467f, -10.256f, -9.854f, -9.662f, -9.476f, -9.120f, -8.950f, -8.783f,
        -8.621f, -8.310f, -8.159f, -8.012f, -7.728f, -7.590f, -7.455f, -7.323f, -7.066f, -6.941f,
        -6.819f, -6.698f, -6.464f, -6.349f, -6.236f, -6.016f, -5.908f, -5.802f, -5.697f, -5.492f,
        -5.391f, -5.291f, -5.096f, -5.000f, -4.905f, -4.811f, -4.626f, -4.535f, -4.445f, -4.266f,
        -4.178f, -4.091f, -4.005f, -3.833f, -3.749f, -3.664f, -3.581f, -3.415f, -3.333f, -3.251f,
        -3.088f, -3.008f, -2.927f, -2.847f, -2.687f, -2.608f, -2.528f, -2.370f, -2.291f, -2.211f,
        -2.132f, -1.974f, -1.895f, -1.815f, -1.656f, -1.576f, -1.496f, -1.415f, -1.253f, -1.171f,
        -1.089f, -1.006f, -0.839f, -0.754f, -0.669f, -0.496f, -0.408f, -0.318f, -0.228f, -0.044f,
        0.000f, 0.143f, 0.325f, 0.414f, 0.502f, 0.589f, 0.761f, 0.845f, 0.929f, 1.096f,
        1.178f, 1.260f, 1.341f, 1.503f, 1.583f, 1.663f, 1.743f, 1.902f, 1.981f, 2.061f,
        2.219f, 2.298f, 2.378f, 2.457f, 2.616f, 2.696f, 2.776f, 2.936f, 3.017f, 3.098f,
        3.179f, 3.343f, 3.425f, 3.508f, 3.676f, 3.760f, 3.845f, 3.930f, 4.104f, 4.191f,
        4.279f, 4.368f, 4.549f, 4.640f, 4.733f, 4.921f, 5.016f, 5.112f, 5.210f, 5.409f,
        5.510f, 5.612f, 5.822f, 5.928f, 6.037f, 6.147f, 6.372f, 6.487f, 6.604f, 6.845f,
        6.968f, 7.094f, 7.222f, 7.485f, 7.621f, 7.760f, 7.901f, 8.194f, 8.346f, 8.501f,
        8.824f, 8.992f, 9.164f, 9.341f, 9.711f, 9.904f, 10.104f, 10.524f, 10.745f, 10.974f,
        11.212f, 11.719f, 11.989f, 12.271f, 12.878f, 13.206f, 13.552f, 13.920f, 14.729f, 15.178f,
        15.663f, 16.190f, 17.406f, 18.119f, 18.928f, 20.966f, 22.317f, 24.058f, 26.512f, 55.687f,
        55.687f,
    };
    if (!std::isfinite (knob)) return 0.0f;
    const int percent = static_cast<int> (std::round (std::clamp (knob, -10.0f, 10.0f) * 10.0f));
    return exponents[percent + 100];
}

DestLaw computeLaw (const ParamInfo& info) noexcept
{
    DestLaw law;
    const char* k = info.key;
    const float range = info.max - info.min;
    if (std::strcmp (k, "master.volume") == 0)
    {
        law.kind = DestKind::volume;
        law.width = 7399.44f;
        return law;
    }
    // envelope times: fourth root of seconds
    if (startsWith (k, "env") && (info.unit == Unit::ms || endsWith (k, "_beats")))
    {
        law.kind = DestKind::quart;
        law.scale = info.unit == Unit::ms ? 0.001f : 1.0f; // seconds or beats
        law.invScale = info.unit == Unit::ms ? 1000.0f : 1.0f;
        law.width = (endsWith (k, "delay") || endsWith (k, "hold") || endsWith (k, "delay_beats") || endsWith (k, "hold_beats")) ? 1.41421f : 2.37842f;
        return law;
    }
    if (std::strcmp (k, "master.portamento.time") == 0 || endsWith (k, ".smooth_time"))
    {
        law.kind = DestKind::log2Seconds;
        law.width = 14.0f;
        return law;
    }
    if (info.unit == Unit::Hz && (endsWith (k, ".rate")))
    {
        law.kind = DestKind::log2Hz;
        law.width = std::log2 (info.max / info.min);
        return law;
    }
    if (info.unit == Unit::Hz && (endsWith (k, "cutoff") || endsWith (k, ".center")))
    {
        law.kind = DestKind::note;
        law.width = 128.0f;
        return law;
    }
    if ((endsWith (k, ".level") && info.unit == Unit::percent) || endsWith (k, "unison.detune") || (endsWith (k, ".resonance") && startsWith (k, "eq.")))
    {
        law.kind = DestKind::sqrtLevel;
        law.scale = 0.01f;
        law.width = endsWith (k, "unison.detune") ? 10.0f : 1.0f;
        return law;
    }
    law.kind = DestKind::lin;
    switch (info.unit)
    {
        case Unit::percent: law.scale = 0.01f; law.invScale = 100.0f; break;
        case Unit::degrees: law.scale = 1.0f / 360.0f; law.invScale = 360.0f; break;
        case Unit::cents: law.scale = 0.01f; law.invScale = 100.0f; break;
        default: law.scale = 1.0f; law.invScale = 1.0f; break;
    }
    law.width = range * law.scale;
    if (endsWith (k, ".frame") && startsWith (k, "osc"))
    {
        law.scale = 0.63f;
        law.invScale = 1.0f / 0.63f;
        law.width = 63.0f;
    }
    else if (endsWith (k, ".frame_spread"))
    {
        law.scale = 0.63f;
        law.invScale = 1.0f / 0.63f;
        law.width = 126.0f;
    }
    return law;
}

int computeOwnerNode (const ParamInfo& info) noexcept
{
    const char* k = info.key;
    auto num = [&] (const char* prefix, int digits) -> int
    {
        const size_t n = std::strlen (prefix);
        if (std::strncmp (k, prefix, n) != 0)
            return -1;
        int v = 0, d = 0;
        for (const char* q = k + n; *q >= '0' && *q <= '9'; ++q, ++d)
            v = v * 10 + (*q - '0');
        return d > 0 && d <= digits ? v : -1;
    };
    int n;
    if (std::strncmp (k, "rlfo", 4) == 0 && (n = num ("rlfo", 1)) >= 1 && n <= 4)
        return srcRlfo (n - 1);
    if (std::strncmp (k, "lfo", 3) == 0 && (n = num ("lfo", 2)) >= 1 && n <= 10)
        return srcLfo (n - 1);
    if (std::strncmp (k, "env", 3) == 0 && (n = num ("env", 1)) >= 1 && n <= 6)
        return srcEnv (n - 1);
    if (std::strncmp (k, "macro.", 6) == 0 && (n = num ("macro.", 2)) >= 1 && n <= kNumMacros)
        return srcMacro (n - 1);
    if (std::strncmp (k, "mod", 3) == 0 && endsWith (k, ".amount") && (n = num ("mod", 2)) >= 1 && n <= 64)
        return 100 + n - 1;
    return -1;
}

struct ParamModTable
{
    std::vector<DestLaw> laws;
    std::vector<uint8_t> isVoice;
    std::vector<int16_t> owner;
    ParamModTable()
    {
        const size_t n = paramCount();
        const ParamInfo* tbl = paramTable();
        laws.resize (n);
        isVoice.resize (n);
        owner.resize (n);
        for (size_t i = 0; i < n; ++i)
        {
            laws[i] = computeLaw (tbl[i]);
            isVoice[i] = isVoiceParam (tbl[i]) ? 1u : 0u;
            owner[i] = static_cast<int16_t> (computeOwnerNode (tbl[i]));
        }
    }
};

const ParamModTable& paramModTable() noexcept
{
    static const ParamModTable t;
    return t;
}
} // namespace

const DestLaw& destLawOf (size_t paramIndex) noexcept
{
    const auto& laws = paramModTable().laws;
    return laws[paramIndex < laws.size() ? paramIndex : 0];
}

float destBaseLog (const DestLaw& law, float base, bool fast) noexcept
{
    // tier low (fast): log2 by the polynomial of dsp/fastmath.h (absolute error below 6e-8)
    auto lg2 = [fast] (float x) noexcept { return fast ? fastmath::log2 (x) : std::log2 (x); };
    switch (law.kind)
    {
        case DestKind::log2Seconds: return lg2 (std::max (base, 1.0e-3f) * 0.001f);
        case DestKind::log2Hz:      return lg2 (std::max (base, 1.0e-4f));
        case DestKind::note:        return lg2 (std::max (base, 1.0f) * (1.0f / 8.1757989156f));
        default:                    return 0.0f;
    }
}

float destValueFromLog (const DestLaw& law, float baseLog, float delta, bool fast) noexcept
{
    // tier low (fast): exp2 by the polynomial of dsp/fastmath.h (below 1e-8 relative)
    auto ex2 = [fast] (float x) noexcept { return fast ? fastmath::exp2 (x) : std::exp2 (x); };
    switch (law.kind)
    {
        case DestKind::log2Seconds:
        {
            const float c = baseLog + delta;
            return ex2 (std::clamp (c, -30.0f, 10.0f)) * 1000.0f;
        }
        case DestKind::log2Hz:
        {
            const float c = baseLog + delta;
            return ex2 (std::clamp (c, -14.0f, 14.0f));
        }
        case DestKind::note:
        {
            const float c = 12.0f * baseLog + delta;
            return 8.1757989156f * ex2 (std::clamp (c, 0.0f, 160.0f) * (1.0f / 12.0f));
        }
        default:
            return 0.0f;
    }
}

float modulatedValue (const ParamInfo& info, const DestLaw& law, float base, float delta, bool fast) noexcept
{
    switch (law.kind)
    {
        case DestKind::volume:
        {
            const float db0 = std::min (base, 6.0f);
            const float c = (db0 <= -60.0f ? 0.0f : (db0 + 80.0f) * (db0 + 80.0f)) + delta;
            return c <= 0.0f ? -120.0f : std::sqrt (c) - 80.0f;
        }
        case DestKind::sqrtLevel:
        {
            const float c = std::sqrt (std::max (base * 0.01f * (law.width > 1.5f ? 100.0f : 1.0f), 0.0f)) + delta; // detune: sqrt of the percent
            const float v = c > 0.0f ? c * c : 0.0f;
            return law.width > 1.5f ? v : v * 100.0f;
        }
        case DestKind::quart:
        {
            const float c = std::sqrt (std::sqrt (std::max (base, 0.0f) * law.scale)) + delta;
            const float c2 = c > 0.0f ? c * c : 0.0f;
            return (law.scale == 1.0f) ? (c2 * c2) : (fast ? c2 * c2 * law.invScale : c2 * c2 / law.scale);
        }
        case DestKind::log2Seconds:
        case DestKind::log2Hz:
        case DestKind::note:
            // the control value is log2 of the base plus the modulation: the two halves are functions of their own, so ModValueMemo can keep the first one
            return destValueFromLog (law, destBaseLog (law, base, fast), delta, fast);
        default:
            return (law.scale == 1.0f) ? (base + delta) : (fast ? base + delta * law.invScale : base + delta / law.scale);
    }
    (void) info;
}

namespace
{
/** The dependency graph of the modulators as a plain edge list (no allocation: compile () runs on the audio thread). */
struct EdgeList
{
    int from[256], to[256];
    int n = 0;
    void add (int a, int b) noexcept
    {
        if (n < 256)
        {
            from[n] = a;
            to[n] = b;
            ++n;
        }
    }
    /** True if `target` can be reached from `start` along the edges (source -> dependent). */
    bool reaches (int start, int target) const noexcept
    {
        if (start == target)
            return true;
        bool seen[200] = {};
        int stack[200], sp = 0;
        stack[sp++] = start;
        seen[start] = true;
        while (sp > 0)
        {
            const int u = stack[--sp];
            for (int e = 0; e < n; ++e)
                if (from[e] == u && !seen[to[e]])
                {
                    if (to[e] == target)
                        return true;
                    seen[to[e]] = true;
                    stack[sp++] = to[e];
                }
        }
        return false;
    }
};
} // namespace

void ModMatrix::compile (const float* base) noexcept
{
    const ParamIndex& pi = paramIndex();
    const ParamModTable& pmt = paramModTable();
    count = voiceCount = globalCount = amountCount = 0;
    srcMask.reset();
    globalSrcMask.reset();
    amountTargetMask = 0;
    hasSyncDelay = false;
    hasPolyAftertouchToCutoff = false;
    hasAudioCutoff = false;
    const int cutIdx = pi.filter[0].cutoff;
    audioFilterCutIdx[0] = pi.filter[0].cutoff;
    audioFilterCutIdx[1] = pi.filter[1].cutoff;
    const bool classicCutoff = base[pi.classicCutoffDepth] >= 0.5f;
    const auto importedEms = [&] (int f) noexcept
    {
        return base[pi.filter[f].sourceDrive] >= 0.0f
            && filters::extraFilterTypeOf (static_cast<int> (base[pi.filter[f].model] + 0.5f), static_cast<int> (base[pi.filter[f].style] + 0.5f)) == static_cast<int> (filters::FilterType::EMSLadder);
    };
    const float cutoffWidth[2] = { importedEms (0) ? kClassicFilterCutoffSpan * kClassicEmsCutoffModScale : kClassicFilterCutoffSpan,
                                   importedEms (1) ? kClassicFilterCutoffSpan * kClassicEmsCutoffModScale : kClassicFilterCutoffSpan };
    const int sourceDrive1 = base[pi.filter[0].sourceDrive] >= 0.0f ? pi.filter[0].drive : -1;
    const int sourceDrive2 = base[pi.filter[1].sourceDrive] >= 0.0f ? pi.filter[1].drive : -1;
    EdgeList adj;
    for (int s = 0; s < kNumModSlots; ++s)
    {
        const ModSlotParams& sp = pi.slot[s];
        if (sp.source < 0 || sp.destination < 0 || sp.amount < 0)
            continue;
        const int src = static_cast<int> (base[sp.source] + 0.5f);
        const int dstChoice = static_cast<int> (base[sp.destination] + 0.5f);
        if (src <= 0 || src >= kNumSourceIds || dstChoice <= 0 || (sp.bypass >= 0 && base[sp.bypass] >= 0.5f))
            continue;
        const int dest = modDestinationParamIndex (static_cast<size_t> (dstChoice));
        if (dest < 0 || static_cast<size_t> (dest) >= pmt.laws.size())
            continue;
        const int aux = sp.auxSource >= 0 ? std::clamp (static_cast<int> (base[sp.auxSource] + 0.5f), 0, kNumSourceIds - 1) : 0;
        if (dest == cutIdx && (src == kSrcPolyAftertouch || aux == kSrcPolyAftertouch))
            hasPolyAftertouchToCutoff = true;
        // a connection that would close a loop is not wired
        const int owner = pmt.owner[static_cast<size_t> (dest)];
        if (owner >= 0)
        {
            const int me = 100 + s;
            if (adj.reaches (owner, src) || (aux != 0 && adj.reaches (owner, aux)) || owner == me || adj.reaches (owner, me))
                continue;
            adj.add (src, me);
            if (aux != 0)
                adj.add (aux, me);
            adj.add (me, owner);
        }
        const int slotPos = count++;
        CompiledSlot& c = slots[slotPos];
        c = CompiledSlot();
        c.index = s;
        c.source = src;
        c.dest = dest;
        c.amount = std::clamp (base[sp.amount] * 0.01f, -1.0f, 1.0f);
        c.power = sp.power >= 0 ? base[sp.power] : 0.0f;
        c.bipolar = sp.bipolar >= 0 && base[sp.bipolar] >= 0.5f;
        c.stereo = sp.stereo >= 0 && base[sp.stereo] >= 0.5f;
        c.aux = aux;
        c.auxInv = sp.auxInv >= 0 && base[sp.auxInv] >= 0.5f;
        c.auxPower = sp.auxPower >= 0 ? base[sp.auxPower] : 0.0f;
        c.auxOut = sp.auxOutput >= 0 ? base[sp.auxOutput] * 0.01f : 1.0f;
        c.classicTransfer = base[pi.classicMatrixTransfer] >= 0.5f;
        if (c.classicTransfer)
        {
            c.power = classicMatrixExponent (c.power);
            c.auxPower = classicMatrixExponent (c.auxPower);
            c.auxOut = clamp01 (c.auxOut);
        }
        c.global = pmt.isVoice[static_cast<size_t> (dest)] == 0u;
        c.width = pmt.laws[static_cast<size_t> (dest)].width;
        if (classicCutoff && (dest == cutIdx || dest == pi.filter[1].cutoff))
            c.width = dest == cutIdx ? cutoffWidth[0] : cutoffWidth[1];
        else if (dest == sourceDrive1 || dest == sourceDrive2)
            c.width = 100.0f;
        else if ((dest == pi.filter[0].level && sourceDrive1 >= 0) || (dest == pi.filter[1].level && sourceDrive2 >= 0))
            c.width = 1.0f; // Signed sum in the imported output knob's normalized coordinate.
        else if (c.classicTransfer && (dest == pi.osc[0].pitchCoarse || dest == pi.osc[1].pitchCoarse || dest == pi.osc[2].pitchCoarse)
                 && base[pi.osc[dest == pi.osc[0].pitchCoarse ? 0 : dest == pi.osc[1].pitchCoarse ? 1 : 2].pitchMode] >= 1.5f)
            c.width = kClassicRatioModSpan; // Ratio pitch mode: the ratio knob spans -1 .. 64 and the coarse of the oscillator is the ratio minus 1
        else if (c.classicTransfer && (dest == pi.master.tune || dest == pi.osc[0].pitchCoarse || dest == pi.osc[1].pitchCoarse || dest == pi.osc[2].pitchCoarse || dest == pi.osc[3].pitchCoarse))
            c.width = kClassicCoarseModSpan; // the master tune and the oscillator Coarse of the source (the sub oscillator included) share one modulation span of 128 st
        else if (c.classicTransfer && dest == pi.master.portTime)
            c.width = 1.0f; // summed in the knob domain (the fifth root of the fraction of the range), see Voice::modulatedSlow
        else if (c.classicTransfer && dest == pi.master.volume)
        {
            c.global = false; // Classic VoiceAmp modulation scales each voice linearly: gain 1 + modulation, the knob domain is [0, 2].
            c.width = 2.0f;
        }
        c.riseMs = sp.rise >= 0 ? base[sp.rise] : 0.0f;
        c.fallMs = sp.fall >= 0 ? base[sp.fall] : 0.0f;
        c.hasSlew = c.riseMs > 0.0f || c.fallMs > 0.0f;
        c.delayMs = sp.delay >= 0 ? base[sp.delay] : 0.0f;
        c.delayBeats = sp.delayBeats >= 0 ? base[sp.delayBeats] : 0.0f;
        c.delaySync = sp.delaySync >= 0 && base[sp.delaySync] >= 0.5f;
        c.delaySec = c.delayMs * 0.001f;
        c.hasDelay = c.delaySync ? (c.delayBeats > 0.0f) : (c.delaySec > 0.0f);
        if (c.delaySync && c.delayBeats > 0.0f)
            hasSyncDelay = true;
        if (owner >= 100 && owner < 164)
        {
            c.amountDest = true;
            c.amountSlot = owner - 100;
            amountTargetMask |= (uint64_t (1) << c.amountSlot);
            amountIdx[amountCount++] = static_cast<uint8_t> (slotPos);
        }
        else if (c.global)
            globalIdx[globalCount++] = static_cast<uint8_t> (slotPos);
        else
            voiceIdx[voiceCount++] = static_cast<uint8_t> (slotPos);
        c.curve = (content != nullptr && content->modCurve[static_cast<size_t> (s)].present) ? &content->modCurve[static_cast<size_t> (s)] : nullptr;
        c.auxCurve = content != nullptr ? content->auxCurve[static_cast<size_t> (s)].get() : nullptr;
        if (c.classicTransfer && c.curve != nullptr) c.power = 0.0f;
        c.hasPower = !(std::fabs (-c.power) < 1.0e-4f);
        c.powerDen = c.hasPower ? std::expm1 (-c.power) : 1.0f;
        c.hasAuxPower = c.auxPower != 0.0f && !(std::fabs (-c.auxPower) < 1.0e-4f);
        c.auxPowerDen = c.hasAuxPower ? std::expm1 (-c.auxPower) : 1.0f;
        c.slewCached = false;
        // V4: with a source x <= 0 (+-0, negative, -inf; not NaN) in a lane, one () computes clamp01 (x) = +-0 (no curve, no slew: the test of one () itself), law = copysign
        // (powerShape (|+-0|, -power), +-0): +0 for |power| < 1e-4, else expm1 (+-0) / expm1 (-power) = +-0 for every finite power (expm1 of a finite value is finite, -1 or +inf, and not 0
        // for |power| >= 1e-4); not bipolar (2x - 1 would be -1). Then +-0 * amount * width * aux * gate is +-0 when the other factors are finite: the amount (checked per evaluation:
        // not NaN, it is clamped), the width, the gate (0 or 1) and the aux factor: clamp01 (a) of an aux value a that is not NaN is in [0, 1] (or -0), powerShape (v, -auxPower) of it
        // is finite for a finite |auxPower| <= 80 (expm1 (p v) <= expm1 (80) for v <= 1, and the denominator is not 0), 1 - v is finite, and so is v * auxOut for a finite auxOut. The
        // output +-0 of both lanes is then skipped by the tests after one () anyway (dl == 0 && dr == 0; in the amount loop a +-0 added to a sum that started at +0 changes nothing).
        c.zeroSkip = c.curve == nullptr && !c.bipolar && !c.hasSlew && std::isfinite (c.power) && std::isfinite (c.width)
                     && !(c.classicTransfer && isAudioSource (c.source))
                     && (aux == 0 || (std::isfinite (c.auxPower) && std::fabs (c.auxPower) <= 80.0f && std::isfinite (c.auxOut)));
        if (c.classicTransfer && isAudioSource (c.source) && (dest == audioFilterCutIdx[0] || dest == audioFilterCutIdx[1]))
            hasAudioCutoff = true;
        const SourceMask bits = sourceBit (src) | (aux != 0 ? sourceBit (aux) : SourceMask{});
        c.sourceBits = bits;
        srcMask |= bits;
        if (c.global)
            globalSrcMask |= bits;
    }
    for (int o = 0; o < 4; ++o)
    {
        auto& route = levelRoutes[o];
        route = {};
        const CompiledSlot* level = nullptr;
        for (int i = 0; i < count; ++i)
            if (slots[i].dest == pi.osc[o].level)
            {
                if (level != nullptr) { level = nullptr; break; }
                level = &slots[i];
            }
        if (!level || !level->classicTransfer || level->curve || level->aux || level->hasPower || level->hasSlew
            || level->hasDelay || (amountTargetMask & (uint64_t (1) << level->index)) != 0)
            continue;
        for (int l = 0; l < 10; ++l)
            if (level->source == srcLfo (l))
            {
                // A modulation of the source clock or shape needs the full control evaluator.
                bool modulated = false;
                for (int i = 0; i < count; ++i)
                    modulated |= pmt.owner[slots[i].dest] == level->source;
                if (!modulated)
                {
                    route.lfo = l;
                    route.scale = level->amount * level->width * level->auxOut;
                    route.offset = level->bipolar ? -0.5f * route.scale : 0.0f;
                }
                break;
            }
    }
    // the points of a custom LFO shape that follow a source read that source too
    if (content != nullptr)
        for (const CompiledShape& cs : content->lfo)
            if (cs.present && cs.anyMod)
                for (int i = 0; i < cs.num; ++i)
                {
                    const CompiledPoint& pt = cs.points[static_cast<size_t> (i)];
                    for (const int source : { pt.x.source, pt.y.source, pt.curve.source })
                        if (source > 0 && source < kNumSourceIds)
                            srcMask.set (source);
                }
}

float ModMatrix::evalAudioSource (int slotPos, float rawSample) const noexcept
{
    const CompiledSlot& c = slots[slotPos];
    const float raw = (c.classicTransfer && c.source == kSrcOscD) ? rawSample * (2.0f / 3.0f) : rawSample;
    float x = clamp01 (0.5f * (1.0f + raw));
    if (c.curve != nullptr)
        x = std::clamp (shapes::ShapeData::evaluateTable (c.curve->table.data(), c.curve->table.size(), x), -1.0f, 1.0f);
    const float shaped = c.hasPower ? std::expm1 (-c.power * x) / c.powerDen : x;
    return c.bipolar ? shaped - 0.5f : shaped;
}

void ModMatrix::evaluate (const EvalContext& ctx) const noexcept
{
    if (ctx.audioCut != nullptr)
        ctx.audioCut->count = 0;
    const uint8_t* const scopeIdx = ctx.global ? globalIdx : voiceIdx;
    const int scopeCount = ctx.global ? globalCount : voiceCount;
    if (scopeCount == 0 && (ctx.global || amountCount == 0 || ctx.state == nullptr))
        return;

    // the amounts of the slots that are modulated by other slots (a slot on `modNN.amount`): first, then everything else
    float amountDeltaL[kNumModSlots], amountDeltaR[kNumModSlots];
    const bool anyAmountDest = amountCount > 0;
    if (anyAmountDest)
    {
        // Only amountTargetMask entries are read below. For a sparse amount graph,
        // clear its targets rather than both complete arrays on every voice tick.
        if (!ctx.reference && amountCount < kNumModSlots / 4)
            for (int j = 0; j < amountCount; ++j)
            {
                const int target = slots[amountIdx[j]].amountSlot;
                amountDeltaL[target] = amountDeltaR[target] = 0.0f;
            }
        else
            for (int i = 0; i < kNumModSlots; ++i)
                amountDeltaL[i] = amountDeltaR[i] = 0.0f;
    }

    const float* srcR = ctx.srcR != nullptr ? ctx.srcR : ctx.src;
    const bool checkMask = (ctx.sourceMask != ~SourceMask{});
    const float secPerBeat = hasSyncDelay ? static_cast<float> (60.0 / std::max (ctx.bpm, 1.0)) : 0.0f;
    auto allowed = [&] (const CompiledSlot& c) noexcept
    {
        return (!ctx.idleReadout || !c.hasDelay) && (!checkMask || (c.sourceBits & ~ctx.sourceMask).none());
    };
    // V4: a slot whose output is +-0 in both lanes (CompiledSlot::zeroSkip, the source <= 0 in both lanes, finite amounts, an aux source that is not NaN) adds nothing: not evaluated
    auto zeroOut = [&] (const CompiledSlot& c, float amL, float amR)
    {
        return !ctx.reference && c.zeroSkip && ctx.src[c.source] <= 0.0f && srcR[c.source] <= 0.0f && amL == amL && amR == amR
               && (c.aux == 0 || (ctx.src[c.aux] == ctx.src[c.aux] && srcR[c.aux] == srcR[c.aux]));
    };
    auto bitsOf = [] (float x) noexcept
    {
        uint32_t u;
        std::memcpy (&u, &x, sizeof u);
        return u;
    };
    auto one = [&] (const CompiledSlot& c, float amountL, float amountR, float& outL, float& outR)
    {
        float gate = 1.0f;
        if (ctx.state != nullptr && c.hasDelay)
        {
            const float delay = c.delaySync ? c.delayBeats * secPerBeat : c.delaySec;
            if (ctx.voiceAge < delay)
                gate = 0.0f;
        }
        if (!ctx.reference && gate == 0.0f && !c.hasSlew && std::isfinite (amountL) && std::isfinite (amountR)
            && std::isfinite (ctx.src[c.source]) && std::isfinite (srcR[c.source])
            && !std::signbit (amountL) && !std::signbit (amountR) && !c.bipolar
            && std::isfinite (c.width) && (!c.hasPower || (std::isfinite (c.power) && std::isfinite (c.powerDen) && c.powerDen != 0.0f))
            && (c.aux == 0 || (std::isfinite (c.auxOut) && c.auxPower >= 0.0f && std::isfinite (c.auxPower) && std::isfinite (ctx.src[c.aux]) && std::isfinite (srcR[c.aux]))))
        {
            outL = outR = 0.0f;
            return;
        }
        const float audioScale = (c.classicTransfer && c.source == kSrcOscD) ? (2.0f / 3.0f) : 1.0f;
        float xl = (c.classicTransfer && isAudioSource (c.source)) ? clamp01 (0.5f * (1.0f + ctx.src[c.source] * audioScale)) : clamp01 (ctx.src[c.source]);
        float xr = (c.classicTransfer && isAudioSource (c.source)) ? clamp01 (0.5f * (1.0f + srcR[c.source] * audioScale)) : clamp01 (srcR[c.source]);
        // V9: a lane whose inputs have the same bits as the left one's gives the same bits (the same expressions); the reference computes it all the same
        const bool sameSource = !ctx.reference && bitsOf (xl) == bitsOf (xr);
        if (c.curve != nullptr)
        {
            auto curved = [&] (float x) { return std::clamp (shapes::ShapeData::evaluateTable (c.curve->table.data(), c.curve->table.size(), x), -1.0f, 1.0f); };
            xl = curved (xl);
            xr = sameSource ? xl : curved (xr);
        }
        if (ctx.state != nullptr && c.hasSlew)
        {
            SlotState& st = ctx.state[c.index];
            if (!st.init)
            {
                st.heldL = xl;
                st.heldR = xr;
                st.init = true;
            }
            if (!ctx.reference)
            {
                if (ctx.dt == 0.0f)
                {
                    // Fresh note-on pre-eval (dt == 0): alpha is 0 without thrashing the cached steady-state fdt alpha.
                    auto slew0 = [&] (float held, float x) noexcept
                    {
                        if (x > held)
                            return c.riseMs > 0.0f ? held : x;
                        return c.fallMs > 0.0f ? held : x;
                    };
                    st.heldL = slew0 (st.heldL, xl);
                    st.heldR = slew0 (st.heldR, xr);
                }
                else
                {
                    const uint32_t dtBits = bitsOf (ctx.dt);
                    if (!c.slewCached || dtBits != c.slewDtBits)
                    {
                        c.riseAlpha = c.riseMs > 0.0f ? (1.0f - std::exp (-ctx.dt * 2.302585f / (c.riseMs * 0.001f))) : 0.0f;
                        c.fallAlpha = c.fallMs > 0.0f ? (1.0f - std::exp (-ctx.dt * 2.302585f / (c.fallMs * 0.001f))) : 0.0f;
                        c.slewDtBits = dtBits;
                        c.slewCached = true;
                    }
                    auto slew = [&] (float held, float x) noexcept
                    {
                        if (x > held)
                            return c.riseMs > 0.0f ? held + (x - held) * c.riseAlpha : x;
                        return c.fallMs > 0.0f ? held + (x - held) * c.fallAlpha : x;
                    };
                    st.heldL = slew (st.heldL, xl);
                    st.heldR = slew (st.heldR, xr);
                }
            }
            else
            {
                auto slew = [&] (float held, float x)
                {
                    const float t = x > held ? c.riseMs : c.fallMs;
                    if (!(t > 0.0f))
                        return x;
                    return held + (x - held) * (1.0f - std::exp (-ctx.dt * 2.302585f / (t * 0.001f)));
                };
                st.heldL = slew (st.heldL, xl);
                st.heldR = slew (st.heldR, xr);
            }
            xl = st.heldL;
            xr = st.heldR;
        }
        if (!ctx.reference && gate == 0.0f && std::isfinite (amountL) && std::isfinite (amountR)
            && std::isfinite (xl) && std::isfinite (xr)
            && !std::signbit (amountL) && !std::signbit (amountR) && !c.bipolar
            && std::isfinite (c.width) && (!c.hasPower || (std::isfinite (c.power) && std::isfinite (c.powerDen) && c.powerDen != 0.0f))
            && (c.aux == 0 || (std::isfinite (c.auxOut) && c.auxPower >= 0.0f && std::isfinite (c.auxPower) && std::isfinite (ctx.src[c.aux]) && std::isfinite (srcR[c.aux]))))
        {
            outL = outR = 0.0f;
            return;
        }
        auto law = [&] (float x)
        {
            if (c.classicTransfer)
            {
                const float shaped = c.hasPower ? std::expm1 (-c.power * x) / c.powerDen : x;
                return c.bipolar ? shaped - 0.5f : shaped;
            }
            if (ctx.reference)
            {
                if (c.bipolar)
                {
                    const float y = 2.0f * x - 1.0f;
                    return 0.5f * std::copysign (powerShape (std::fabs (y), -c.power), y); // swings +-0.5 of the full range
                }
                return std::copysign (powerShape (std::fabs (x), -c.power), x);
            }
            auto shaped = [&] (float u) noexcept { return c.hasPower ? std::expm1 (-c.power * u) / c.powerDen : u; };
            if (c.bipolar)
            {
                const float y = 2.0f * x - 1.0f;
                return 0.5f * std::copysign (shaped (std::fabs (y)), y);
            }
            return std::copysign (shaped (std::fabs (x)), x);
        };
        float auxL = c.classicTransfer ? c.auxOut : 1.0f, auxR = auxL;
        auto a = [&] (const float* s)
        {
            float v = clamp01 (s[c.aux]);
            if (c.auxCurve != nullptr)
                v = clamp01 (shapes::ShapeData::evaluateTable (c.auxCurve->table.data(), c.auxCurve->table.size(), v));
            else if (ctx.reference)
            {
                if (c.auxPower != 0.0f)
                    v = powerShape (v, -c.auxPower);
            }
            else
            {
                if (c.hasAuxPower)
                    v = std::expm1 (-c.auxPower * v) / c.auxPowerDen;
            }
            if (c.auxInv)
                v = 1.0f - v;
            return v * c.auxOut;
        };
        if (!ctx.reference && bitsOf (xl) == bitsOf (xr) && bitsOf (amountL) == bitsOf (amountR) && (c.aux == 0 || bitsOf (ctx.src[c.aux]) == bitsOf (srcR[c.aux])))
        {
            if (c.aux != 0)
                auxL = a (ctx.src);
            outL = law (xl) * amountL * c.width * auxL * gate;
            outR = outL;
        }
        else
        {
            if (c.aux != 0)
            {
                auxL = a (ctx.src);
                auxR = a (srcR);
            }
            outL = law (xl) * amountL * c.width * auxL * gate;
            outR = law (xr) * amountR * c.width * auxR * gate;
        }
        if (c.stereo)
            outR = -outR; // the stereo flag turns the right lane around
    };
    const auto report = [&] (const CompiledSlot& c, float left, float right)
    {
        if (ctx.activeSlots != nullptr && (left != 0.0f || right != 0.0f))
            *ctx.activeSlots |= uint64_t (1) << c.index;
    };
    if (anyAmountDest)
        for (int j = 0; j < amountCount; ++j)
        {
            const CompiledSlot& c = slots[amountIdx[j]];
            if (c.amount == 0.0f || !allowed (c) || zeroOut (c, c.amount, c.amount))
                continue;
            float dl, dr;
            one (c, c.amount, c.amount, dl, dr);
            // the control domain of an amount is the fraction (width 2): the sum is added to the amount of the target
            report (c, dl, dr);
            amountDeltaL[c.amountSlot] += dl;
            amountDeltaR[c.amountSlot] += dr;
        }
    for (int j = 0; j < scopeCount; ++j)
    {
        const CompiledSlot& c = slots[scopeIdx[j]];
        if (!allowed (c))
            continue;
        float amL = c.amount, amR = c.amount;
        if (anyAmountDest && ((amountTargetMask >> c.index) & 1ull) != 0ull)
        {
            amL = std::clamp (amL + amountDeltaL[c.index], -1.0f, 1.0f);
            amR = std::clamp (amR + amountDeltaR[c.index], -1.0f, 1.0f);
        }
        if ((amL == 0.0f && amR == 0.0f) || zeroOut (c, amL, amR))
            continue;
        if (ctx.audioCut != nullptr && c.classicTransfer && isAudioSource (c.source)
            && (c.dest == audioFilterCutIdx[0] || c.dest == audioFilterCutIdx[1]))
        {
            float gate = 1.0f;
            if (ctx.state != nullptr && c.hasDelay)
            {
                const float delay = c.delaySync ? c.delayBeats * secPerBeat : c.delaySec;
                if (ctx.voiceAge < delay)
                    gate = 0.0f;
            }
            if (gate > 0.0f)
            {
                auto auxFactor = [&] (const float* s)
                {
                    float v = clamp01 (s[c.aux]);
                    if (c.auxCurve != nullptr)
                        v = clamp01 (shapes::ShapeData::evaluateTable (c.auxCurve->table.data(), c.auxCurve->table.size(), v));
                    else if (c.hasAuxPower)
                        v = std::expm1 (-c.auxPower * v) / c.auxPowerDen;
                    if (c.auxInv)
                        v = 1.0f - v;
                    return v * c.auxOut;
                };
                const float auxL = c.aux != 0 ? auxFactor (ctx.src) : c.auxOut;
                const float auxR = c.aux != 0 ? auxFactor (srcR) : c.auxOut;
                const float sL = amL * c.width * auxL * gate;
                const float sR = (c.stereo ? -1.0f : 1.0f) * amR * c.width * auxR * gate;
                if ((sL != 0.0f || sR != 0.0f) && ctx.audioCut->count < kNumModSlots)
                {
                    ctx.audioCut->mods[ctx.audioCut->count++] = {
                        static_cast<uint8_t> (c.dest == audioFilterCutIdx[1] ? 1 : 0),
                        scopeIdx[j],
                        sL, sR
                    };
                }
            }
            continue;
        }
        float dl, dr;
        one (c, amL, amR, dl, dr);
        if (dl == 0.0f && dr == 0.0f)
            continue;
        report (c, dl, dr);
        if (ctx.delta[c.dest] == 0.0f && (ctx.deltaRight == nullptr || ctx.deltaRight[c.dest] == 0.0f) && *ctx.numTouched < ctx.maxTouched)
            ctx.touched[(*ctx.numTouched)++] = c.dest;
        ctx.delta[c.dest] += dl;
        if (ctx.deltaRight != nullptr)
            ctx.deltaRight[c.dest] += dr;
    }
}
} // namespace synth
} // namespace synthyboy
