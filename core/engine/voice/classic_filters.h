// SynthyBoy - engine: the eight classic filter models (Analog, Dirty, Ladder, Digital, Diode, Formant, Comb, Phaser), original code written from their measured responses. Models 8 and up are the filters-extra collection.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../dsp/util.h"
#include "../dsp/simd.h"
#include "../dsp/fastmath.h"
#include "../dsp/neon_cmp.h"
#include "../fx/fx_dsp.h"

#ifndef SB_MID_SAT
#define SB_MID_SAT 1.0f
#endif
#ifndef SB_DIRTY_Q1
#define SB_DIRTY_Q1 0.556f
#endif
#ifndef SB_DIRTY_SAT
#define SB_DIRTY_SAT 0.5f
#endif
#ifndef SB_DIODE_CORNER
#define SB_DIODE_CORNER 0.765f
#endif
#ifndef SB_DIODE_GAIN
#define SB_DIODE_GAIN 9.8f
#endif
#ifndef SB_DIODE_FB
#define SB_DIODE_FB 0.28f
#endif

namespace synthyboy
{
namespace synth
{
struct ClassicParams
{
    int model = 3, style = 0;
    float cutoffHz = 1000.0f, res = 0.2f, driveDb = 0.0f, blendRaw = 0.0f; // blendRaw 0 .. 2
    float combOffset = 42.0f, fx = 0.5f, fy = 0.5f, fres = 0.85f, fspread = 0.0f, ftranspose = 0.0f;
    bool fast = false; // tier low: tanh by a rational approximation (error < 1e-4)
};

/** One channel of a classic model. process () takes the block's start and end parameters and interpolates the coefficients every 8 samples. */
class ClassicFilter
{
    friend struct ClassicFilterTestAccess; // tests: the private setups and loops of the models, to compare them with a reference
public:
    /** The weights of the sections for a style and the blend `b` in -1 .. 1. */
    struct Wt { float lp, bp, hp; };
    /** Everything an svfModel call derives from its arguments (tan, divisions, weights, square roots): computed when the parameters change. */
    struct SvfSetup
    {
        float g = 0.0f, R = 0.0f, R1 = 0.0f, dEff = 1.0f, post = 1.0f;
        Wt wa {}, wb {};
        bool two = false, shelf = false;
    };
    struct LadderSetup
    {
        float G = 0.0f, k = 0.0f, pre = 1.0f, post = 1.0f, invDen = 1.0f, c[5] = {};
    };
    /** Everything the Diode loop derives from its parameters: the base values (k, dIn, post, g, amount, gh, gf, gp, hfA) and what follows from g and gh (the tridiagonal elimination
        bb, cp, invD, invBb and the high pass coefficient hpA). */
    struct DiodeSetup
    {
        float k = 0.0f, dIn = 0.0f, post = 1.0f, g = 0.0f, amount = 0.0f, gh = 0.0f, gf = 0.0f, gp = 0.0f, bb = 1.0f, cp[4] = {}, invBb = 1.0f, hpA = 0.0f, hfA = 0.0f, invD[4] = {};
    };
    void prepare (double sampleRate, bool allocComb = true)
    {
        sr = sampleRate;
        memoValid = false;
        rampValid = false;
        svfRampValid = false;
        rampKey = false;
        svfKey = false;
        dioRampValid = false;
        dioKey = false;
        if (allocComb)
            comb.prepare (static_cast<int> (sampleRate * 0.1));
        else
            comb.bind (nullptr, 0);
        reset();
    }

    bool hasComb() const noexcept { return !comb.empty(); }
    void ensureComb() { if (comb.empty()) comb.prepare (static_cast<int> (sr * 0.1)); }
    static std::vector<float> makeCombStorage (double sampleRate)
    {
        return std::vector<float> (static_cast<size_t> (static_cast<int> (sampleRate * 0.1)) + 4, 0.0f);
    }
    void adoptCombStorage (std::vector<float>&& buf) noexcept
    {
        comb.adopt (std::move (buf));
        combUsed = false;
    }

    void reset() noexcept
    {
        s[0] = s[1] = s[2] = s[3] = s[4] = s[5] = 0.0f;
        for (auto& x : dv) x = 0.0f;
        dHp[0] = dHp[1] = dFb = dU = dPre = tilt = 0.0f;
        for (auto& f : fm) f.reset();
        if (combUsed) // the comb line (32 KB) is cleared only if the Comb model has written into it
        {
            comb.reset();
            combUsed = false;
        }
        for (auto& z : ap) z = 0.0f;
        fbState = 0.0f;
        lpA = lpB = 0.0f;
    }

    /** The coefficients change on the absolute 8 sample grid of the control period (t0 = position in the period), so the result does not depend on how the
        host cuts the blocks. */
    void process (const float* in, float* out, int n, const ClassicParams& a, const ClassicParams& b, int t0) noexcept
    {
        if (sameParams (a, b) && a.cutoffHz >= 1.0f)
        {
            // nothing moves across the period: every 8 sample piece would get exactly b (pow (1, t) = 1, lerp (x, x, t) = x), and the sample loops
            // carry their state from piece to piece, so one call gives the same samples
            block (in, out, n, b);
            return;
        }
        if (b.fast && a.fast && a.model == b.model && a.style == b.style)
        {
            if (b.model == 2)
            {
                ladderRamp (in, out, n, a, b, t0);
                return;
            }
            if (b.model == 0 || b.model == 1 || b.model == 3)
            {
                svfRamp (in, out, n, a, b, t0);
                return;
            }
            if (b.model == 4)
            {
                diodeRamp (in, out, n, a, b, t0);
                return;
            }
        }
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            const ClassicParams p = pieceParams (a, b, t);
            block (in + i, out + i, m, p);
            i += m;
        }
    }

public:
    /** The ramp setups of another channel with the same parameters (the right channel of a filter whose two cutoffs are equal needs what the left one just computed). */
    void adoptRamp (const ClassicFilter& o) noexcept
    {
        rampA = o.rampA; rampB = o.rampB; rampP = o.rampP; rampPa = o.rampPa; rampPb = o.rampPb; rampValid = o.rampValid; rampKey = o.rampKey;
        svfRampA = o.svfRampA; svfRampB = o.svfRampB; svfRampP = o.svfRampP; svfRampPa = o.svfRampPa; svfRampPb = o.svfRampPb; svfRampValid = o.svfRampValid; svfKey = o.svfKey;
        dioRampA = o.dioRampA; dioRampB = o.dioRampB; dioRampP = o.dioRampP; dioRampPa = o.dioRampPa; dioRampPb = o.dioRampPb; dioRampValid = o.dioRampValid; dioKey = o.dioKey;
    }
    /** The memo of another channel with the same parameters (what remember (), ensureSvf (), the Ladder, Diode and Formant setups derived from them): the right channel of a
        filter whose two cutoffs are equal finds the setup the left one just computed instead of computing the same values again. States are not touched. */
    void adoptMemo (const ClassicFilter& o) noexcept
    {
        memoP = o.memoP; memoValid = o.memoValid; fastMath = o.fastMath;
        mf = o.mf; md = o.md; mr = o.mr; mbraw = o.mbraw;
        svf = o.svf; svfValid = o.svfValid;
        lad = o.lad; ladValid = o.ladValid;
        dio = o.dio; dioValid = o.dioValid;
        fmt = o.fmt; fmtValid = o.fmtValid;
        cmb = o.cmb; cmbValid = o.cmbValid;
        phs = o.phs; phsValid = o.phsValid;
        for (int k = 0; k < 4; ++k)
            fmtCf[k] = o.fmtCf[k];
    }
    /** Two channels whose start parameters are equal and whose end parameters are equal (the pan of the filter is 0): the same samples as `A.process (inA, outA, n, a, b, t0)`
        followed by `B.process (inB, outB, n, a, b, t0)` (with `B.adoptRamp (A)` between them where the ramp setups apply), with the setup of every piece (the cutoff power,
        the tangents, square roots, exp2 and divisions of the model) computed once for the two channels instead of once for each. The states of the channels stay apart. */
    static void processTwin (ClassicFilter& A, ClassicFilter& B, const float* inA, float* outA, const float* inB, float* outB, int n, const ClassicParams& a, const ClassicParams& b,
                             int t0, bool steady) noexcept
    {
        // `steady`: sameParams (a, b), known to the caller
        if (steady && a.cutoffHz >= 1.0f)
        {
            A.block (inA, outA, n, b);
            B.adoptMemo (A);
            B.block (inB, outB, n, b);
            return;
        }
        if (b.fast && a.fast && a.model == b.model && a.style == b.style && (b.model == 2 || b.model == 0 || b.model == 1 || b.model == 3))
        {
            A.process (inA, outA, n, a, b, t0);
            B.adoptRamp (A);
            B.process (inB, outB, n, a, b, t0);
            return;
        }
        if (b.fast && a.fast && a.model == b.model && a.style == b.style && b.model == 4)
        {
            // the Diode ramp: the setup of the two ends once for the two channels, and the interpolated setup of every piece once as well
            A.ensureDiodeRamp (a, b);
            B.adoptRamp (A);
            B.fastMath = true;
            for (int i = 0; i < n;)
            {
                const int pos = t0 + i;
                const int m = std::min (8 - (pos % 8), n - i);
                const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
                const DiodeSetup z = diodeRampAt (A.dioRampA, A.dioRampB, t);
                A.diodeRun (z, inA + i, outA + i, m);
                B.diodeRun (z, inB + i, outB + i, m);
                i += m;
            }
            return;
        }
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            const ClassicParams p = pieceParams (a, b, t);
            A.block (inA + i, outA + i, m, p);
            B.adoptMemo (A);
            B.block (inB + i, outB + i, m, p);
            i += m;
        }
    }
    /** The parameters of the piece that ends at t (0 .. 1) of the period: the cutoff by a power, the rest linearly. */
    static ClassicParams pieceParams (const ClassicParams& a, const ClassicParams& b, float t) noexcept
    {
        ClassicParams p = b;
        p.cutoffHz = (a.cutoffHz == b.cutoffHz && a.cutoffHz >= 1.0f) ? a.cutoffHz : a.cutoffHz * std::pow (b.cutoffHz / std::max (a.cutoffHz, 1.0f), t);
        p.res = lerp (a.res, b.res, t);
        p.driveDb = lerp (a.driveDb, b.driveDb, t);
        p.blendRaw = lerp (a.blendRaw, b.blendRaw, t);
        return p;
    }
    static bool sameParams (const ClassicParams& a, const ClassicParams& b) noexcept
    {
        return a.model == b.model && a.style == b.style && a.cutoffHz == b.cutoffHz && a.res == b.res && a.driveDb == b.driveDb && a.blendRaw == b.blendRaw
            && a.combOffset == b.combOffset && a.fx == b.fx && a.fy == b.fy && a.fres == b.fres && a.fspread == b.fspread && a.ftranspose == b.ftranspose && a.fast == b.fast;
    }
    static float sat (float v) noexcept { return v - 0.9f * v * v * v / (v * v + 3.0f); }
    /** tanh: the library function, or at tier low a [7/6] Pade approximant (absolute error below 1e-4, clamped to +-1 beyond |x| = 4.972 where it reaches 1). */
    float th (float x) const noexcept
    {
        return fastMath ? fastmath::tanh (x) : std::tanh (x);
    }
    float hardtanh (float v) const noexcept
    {
        // |v| <= 0.66f on the bit pattern (0x3f28f5c3 is 0.66f; a NaN is above it, as the float compare is false for it): the knee test without a VFP flag transfer
        uint32_t u;
        std::memcpy (&u, &v, sizeof u);
        if ((u & 0x7fffffffu) <= 0x3f28f5c3u)
            return v;
        const float a = std::fabs (v);
        return std::copysign (0.66f + 0.34f * th ((a - 0.66f) / 0.34f), v);
    }
    bool fastMath = false;
    bool scalarLoops = false; // measurements (setSavingsOff, kSavingVectorFilters): the scalar pair loop also where the NEON form exists
    /** The values derived from the parameters (several pow / sqrt / tan) are kept while the parameters stay the same, as they do for most control periods. */
    void remember (const ClassicParams& p) noexcept
    {
        if (memoValid && sameParams (p, memoP))
            return;
        memoP = p;
        fastMath = p.fast;
        memoValid = true;
        svfValid = false;
        ladValid = false;
        dioValid = false;
        fmtValid = false;
        cmbValid = false;
        phsValid = false;
        mf = std::clamp (p.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
        md = (p.driveDb == 0.0f) ? 1.0f : std::pow (10.0f, p.driveDb * 0.05f);
        mr = clamp01 (p.res);
        mbraw = std::clamp (p.blendRaw, 0.0f, 2.0f);
    }
    /** The setup of the state variable models (0 Analog, 1 Dirty, 3 Digital) for the parameters last passed to remember (). */
    void ensureSvf (const ClassicParams& p) noexcept
    {
        if (svfValid)
            return;
        const float f = mf, d = md, r = mr;
        switch (p.model)
        {
            case 3: svf = svfSetup (f, 0.5f + 15.5f * r * r * r, 1.0f, d, d / (2.0f * r * r * r + 1.0f), 1.0f / std::sqrt (d), 3, p.style, p.blendRaw, r); break;
            case 0: svf = svfSetup (f * kAn[0], kAn[1] + kAn[2] * std::pow (2.0f * r, 5.1f), kAn[4], d, d / (2.0f * r + 1.0f), 1.0f / std::sqrt (d) * (p.style != 0 ? kAn[5] : kAn[3]), 0, p.style, p.blendRaw, r); break;
            default: svf = svfSetup (f, 1.0f / std::max (1.8f - 1.87f * std::sqrt (r), 0.03f), kDirtyQ1, 2.0f * (d - 1.0f) + 1.0f, (2.0f * (d - 1.0f) + 1.0f) / (r + 1.0f), 1.0f / std::sqrt (d) * 1.05f, 1, p.style, p.blendRaw, r); break;
        }
        svfValid = true;
    }

    void block (const float* in, float* out, int n, const ClassicParams& p) noexcept
    {
        remember (p);
        const float f = mf, d = md, r = mr, braw = mbraw;
        switch (p.model)
        {
            case 3: satLoop = false; ensureSvf (p); svfModel (in, out, n, 3, true); break;
            case 0: satLoop = false; ensureSvf (p); svfModel (in, out, n, 0, false); break;
            case 1: satLoop = true; ensureSvf (p); svfModel (in, out, n, 1, false); break;
            case 2: ladder (in, out, n, f, r, d, p.style, braw - 1.0f); break;
            case 4: diode (in, out, n, f, r, d, p); break;
            case 5: formant (in, out, n, p); break;
            case 6: combFilter (in, out, n, f, r, p); break;
            case 7: phaserFilter (in, out, n, f, r, d, p); break;
            default: std::copy (in, in + n, out); break;
        }
    }

public:
    /** Two channels of the state variable models with parameters that stay put across the period, in one loop: the two recurrences are independent, so they overlap
        instead of running one after the other. The samples are those of two separate process () calls. False (nothing done) if the case does not apply. */
    /** Two channels of the state variable models in one loop, the setups given (the two chains are independent and overlap). */
    static void svfPairLoop (ClassicFilter& A, ClassicFilter& B, const SvfSetup& za, const SvfSetup& zb, const float* inA, float* outA, const float* inB, float* outB, int n, int model) noexcept
    {
#if SB_NEON
        if (model == 3 && !A.scalarLoops)
        {
            svfPairLoopDigitalNeon<true> (A, B, za, zb, inA, outA, inB, outB, n);
            return;
        }
#endif
        svfPairLoopScalar (A, B, za, zb, inA, outA, inB, outB, n, model);
    }
#if SB_NEON
    /** The Digital model (3) of svfPairLoopScalar () with the two channels in the two lanes of a NEON register: the operations of tpt () and of the loop one by one
        (separate multiply and add, the true division: one instruction on AArch64, two scalar divisions on 32 bit ARM), flushDenormal () as a select, and the limiter
        hardtanh () as the scalar function itself for a lane above its knee (below it the value passes: the common case costs a compare). The same samples. With `Recip` (tier low,
        both channels) the two divisions per sample are multiplications by the reciprocals of the denominators, made once per call by the same scalar expressions as in
        svfPairLoopScalar () and svfRun (): the same samples as those loops, within the bound of tpt () of the exact division. */
    template <bool Recip>
    static void svfPairLoopDigitalNeon (ClassicFilter& A, ClassicFilter& B, const SvfSetup& za, const SvfSetup& zb, const float* inA, float* outA, const float* inB, float* outB, int n) noexcept
    {
        // the lanes are written as the S halves of the D register (GCC's vector subscript; a float t[2] went through the stack on 32 bit ARM), and the compares are
        // the integer forms of dsp/neon_cmp.h (GCC makes a float compare on 32 bit ARM lane by lane through the VFP flags): the same masks for every input
        auto pair = [] (float a, float b) noexcept { float32x2_t r = vdup_n_f32 (a); r[1] = b; return r; };
        auto divide = [] (float32x2_t a, float32x2_t b) noexcept
        {
 #if defined(__aarch64__)
            return vdiv_f32 (a, b);
 #else
            float32x2_t r = a;
            r[0] = a[0] / b[0];
            r[1] = a[1] / b[1];
            return r;
 #endif
        };
        auto flush = [] (float32x2_t v) noexcept { return neoncmp::flushTiny (v); };
        auto limit = [&A, &B] (float32x2_t v) noexcept
        {
            // hardtanh (): a <= 0.66 ? v : ...; the comparison of the scalar function, per lane (a NaN is not <= 0.66 and goes through the function, as there)
            const uint32x2_t below = neoncmp::absLe (v, 0.66f);
            if ((vget_lane_u32 (below, 0) & vget_lane_u32 (below, 1)) != 0u)
                return v;
            float32x2_t r = vdup_n_f32 (A.hardtanh (vget_lane_f32 (v, 0)));
            r[1] = B.hardtanh (vget_lane_f32 (v, 1));
            return r;
        };
        const bool two = za.two;
        const float32x2_t g = pair (za.g, zb.g), R = pair (za.R, zb.R), dEff = pair (za.dEff, zb.dEff), post = pair (za.post, zb.post);
        const float32x2_t waLp = pair (za.wa.lp, zb.wa.lp), waBp = pair (za.wa.bp, zb.wa.bp), waHp = pair (za.wa.hp, zb.wa.hp);
        const float32x2_t wbLp = pair (za.wb.lp, zb.wb.lp), wbBp = pair (za.wb.bp, zb.wb.bp), wbHp = pair (za.wb.hp, zb.wb.hp);
        // the denominators of tpt (): 1 + g Rloop + g g, with Rloop = R1 in the first section and R in the last (the same expression, once instead of per sample)
        const float32x2_t den1 = (!Recip && two) ? pair (1.0f + za.g * za.R1 + za.g * za.g, 1.0f + zb.g * zb.R1 + zb.g * zb.g) : vdup_n_f32 (1.0f);
        const float32x2_t den2 = !Recip ? pair (1.0f + za.g * za.R + za.g * za.g, 1.0f + zb.g * zb.R + zb.g * zb.g) : vdup_n_f32 (1.0f);
        // tier low: the reciprocals, by the scalar divisions of svfPairLoopScalar () (one per denominator and call), not a vector estimate: the same values
        const float32x2_t inv1 = Recip && two ? pair (1.0f / (1.0f + za.g * za.R1 + za.g * za.g), 1.0f / (1.0f + zb.g * zb.R1 + zb.g * zb.g)) : vdup_n_f32 (1.0f);
        const float32x2_t inv2 = Recip ? pair (1.0f / (1.0f + za.g * za.R + za.g * za.g), 1.0f / (1.0f + zb.g * zb.R + zb.g * zb.g)) : vdup_n_f32 (1.0f);
        auto quotient = [&divide] (float32x2_t num, float32x2_t den, float32x2_t inv) noexcept { return Recip ? vmul_f32 (num, inv) : divide (num, den); };
        const float32x2_t twoV = vdup_n_f32 (2.0f);
        const int k2 = two ? 3 : 0;
        float32x2_t a1 = pair (A.s[0], B.s[0]), a2 = pair (A.s[1], B.s[1]);       // the states of the first section (the only one when !two)
        float32x2_t b1 = pair (A.s[k2], B.s[k2]), b2 = pair (A.s[k2 + 1], B.s[k2 + 1]); // the states of the last section
        for (int i = 0; i < n; ++i)
        {
            float32x2_t u = vmul_f32 (pair (inA[i], inB[i]), dEff);
            if (two)
            {
                // tpt (0, u, g, R1, R, ...): the loop runs with R1, the high pass output with the true R
                const float32x2_t v3 = vsub_f32 (u, a2);
                const float32x2_t v1 = quotient (vadd_f32 (a1, vmul_f32 (g, v3)), den1, inv1);
                const float32x2_t v2 = vadd_f32 (a2, vmul_f32 (g, v1));
                a1 = flush (vsub_f32 (vmul_f32 (twoV, v1), a1));
                a2 = flush (vsub_f32 (vmul_f32 (twoV, v2), a2));
                const float32x2_t hp = vsub_f32 (vsub_f32 (u, vmul_f32 (R, v1)), v2);
                const float32x2_t y1 = vadd_f32 (vadd_f32 (vmul_f32 (waLp, v2), vmul_f32 (waBp, v1)), vmul_f32 (waHp, hp));
                u = limit (y1);
            }
            float32x2_t& c1 = two ? b1 : a1;
            float32x2_t& c2 = two ? b2 : a2;
            const float32x2_t v3 = vsub_f32 (u, c2);
            const float32x2_t v1 = quotient (vadd_f32 (c1, vmul_f32 (g, v3)), den2, inv2);
            const float32x2_t v2 = vadd_f32 (c2, vmul_f32 (g, v1));
            c1 = flush (vsub_f32 (vmul_f32 (twoV, v1), c1));
            c2 = flush (vsub_f32 (vmul_f32 (twoV, v2), c2));
            const float32x2_t hp = vsub_f32 (vsub_f32 (u, vmul_f32 (R, v1)), v2);
            const float32x2_t y = limit (vadd_f32 (vadd_f32 (vmul_f32 (wbLp, v2), vmul_f32 (wbBp, v1)), vmul_f32 (wbHp, hp)));
            const float32x2_t o = vmul_f32 (y, post);
            outA[i] = vget_lane_f32 (o, 0);
            outB[i] = vget_lane_f32 (o, 1);
        }
        if (two)
        {
            A.s[0] = vget_lane_f32 (a1, 0); B.s[0] = vget_lane_f32 (a1, 1);
            A.s[1] = vget_lane_f32 (a2, 0); B.s[1] = vget_lane_f32 (a2, 1);
            A.s[3] = vget_lane_f32 (b1, 0); B.s[3] = vget_lane_f32 (b1, 1);
            A.s[4] = vget_lane_f32 (b2, 0); B.s[4] = vget_lane_f32 (b2, 1);
        }
        else
        {
            A.s[0] = vget_lane_f32 (a1, 0); B.s[0] = vget_lane_f32 (a1, 1);
            A.s[1] = vget_lane_f32 (a2, 0); B.s[1] = vget_lane_f32 (a2, 1);
        }
    }
#endif
    /** The scalar loop of svfPairLoop (): every model, every build. */
    static void svfPairLoopScalar (ClassicFilter& A, ClassicFilter& B, const SvfSetup& za, const SvfSetup& zb, const float* inA, float* outA, const float* inB, float* outB, int n, int model) noexcept
    {
        const bool linearHard = model == 3;
        const bool two = za.two;
        const bool sat = A.satLoop;
        // All tiers multiply by the per-call reciprocals of the tpt () denominators (verified within -103.6 dB RMS / 4.5e-7 abs in test_filter_savings.cpp)
        constexpr bool recip = true;
        const float inva1 = two ? 1.0f / (1.0f + za.g * za.R1 + za.g * za.g) : 1.0f, invb1 = two ? 1.0f / (1.0f + zb.g * zb.R1 + zb.g * zb.g) : 1.0f;
        const float inva2 = 1.0f / (1.0f + za.g * za.R + za.g * za.g), invb2 = 1.0f / (1.0f + zb.g * zb.R + zb.g * zb.g);
        for (int i = 0; i < n; ++i)
        {
            float ua = inA[i] * za.dEff, ub = inB[i] * zb.dEff;
            if (two)
            {
                float lpa, bpa, hpa, lpb, bpb, hpb;
                A.tpt (0, ua, za.g, za.R1, model == 3 ? za.R : za.R1, lpa, bpa, hpa, false, recip, inva1);
                B.tpt (0, ub, zb.g, zb.R1, model == 3 ? zb.R : zb.R1, lpb, bpb, hpb, false, recip, invb1);
                const float y1a = za.wa.lp * lpa + za.wa.bp * bpa + za.wa.hp * hpa;
                const float y1b = zb.wa.lp * lpb + zb.wa.bp * bpb + zb.wa.hp * hpb;
                ua = linearHard ? A.hardtanh (y1a) : (model == 1 ? y1a : (kMidSat == 1.0f ? A.th (y1a) : A.th (y1a * kMidSat) * kInvMidSat));
                ub = linearHard ? B.hardtanh (y1b) : (model == 1 ? y1b : (kMidSat == 1.0f ? B.th (y1b) : B.th (y1b * kMidSat) * kInvMidSat));
            }
            float lpa, bpa, hpa, lpb, bpb, hpb;
            A.tpt (two ? 3 : 0, ua, za.g, za.R, za.R, lpa, bpa, hpa, sat, recip, inva2);
            B.tpt (two ? 3 : 0, ub, zb.g, zb.R, zb.R, lpb, bpb, hpb, sat, recip, invb2);
            float ya = za.wb.lp * lpa + za.wb.bp * bpa + za.wb.hp * hpa;
            float yb = zb.wb.lp * lpb + zb.wb.bp * bpb + zb.wb.hp * hpb;
            ya = linearHard ? A.hardtanh (ya) : ya;
            yb = linearHard ? B.hardtanh (yb) : yb;
            outA[i] = ya * za.post;
            outB[i] = yb * zb.post;
        }
    }
    /** Tier low, two channels with the same moving parameters: one setup for both, the four pieces of the period in the paired loops. False if the case does not apply. */
    static bool processRampPair (ClassicFilter& A, ClassicFilter& B, const float* inA, float* outA, const float* inB, float* outB, int n, const ClassicParams& a, const ClassicParams& b,
                                 int t0) noexcept
    {
        if (!(a.fast && b.fast && a.model == b.model && a.style == b.style && (b.model == 0 || b.model == 1 || b.model == 2 || b.model == 3)))
            return false;
        A.fastMath = B.fastMath = true;
        const bool ladder = b.model == 2;
        if (ladder)
            A.ensureLadderRamp (a, b);
        else
        {
            A.ensureSvfRamp (a, b);
            if (A.svfRampB.shelf || A.svfRampA.shelf)
                return false;
            A.satLoop = B.satLoop = b.model == 1;
        }
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            if (ladder)
            {
                const LadderSetup z = rampAt (A.rampA, A.rampB, t);
                ladderPairLoop (A, B, z, z, inA + i, outA + i, inB + i, outB + i, m);
            }
            else
            {
                const SvfSetup z = svfRampAt (A.svfRampA, A.svfRampB, t);
                svfPairLoop (A, B, z, z, inA + i, outA + i, inB + i, outB + i, m, b.model);
            }
            i += m;
        }
        return true;
    }
    static bool processPair (ClassicFilter& A, ClassicFilter& B, const float* inA, float* outA, const float* inB, float* outB, int n, const ClassicParams& aA, const ClassicParams& bA,
                             const ClassicParams& aB, const ClassicParams& bB) noexcept
    {
        if (!(sameParams (aA, bA) && aA.cutoffHz >= 1.0f && sameParams (aB, bB) && aB.cutoffHz >= 1.0f))
            return false;
        return processPairSteady (A, B, inA, outA, inB, outB, n, bA, bB);
    }
    /** processPair () for two channels whose parameters the caller knows to stay put across the period (sameParams (a, b) and a cutoff of at least 1 Hz on both sides). */
    static bool processPairSteady (ClassicFilter& A, ClassicFilter& B, const float* inA, float* outA, const float* inB, float* outB, int n, const ClassicParams& bA, const ClassicParams& bB) noexcept
    {
        const int model = bA.model;
        if (bB.model != model || bB.style != bA.style || !(model == 0 || model == 1 || model == 2 || model == 3))
            return false;
        if (model == 2)
            return processPairLadder (A, B, inA, outA, inB, outB, n, bA, bB);
        A.remember (bA);
        B.remember (bB);
        A.ensureSvf (bA);
        B.ensureSvf (bB);
        if (A.svf.shelf || B.svf.shelf || A.svf.two != B.svf.two)
            return false;
        A.satLoop = B.satLoop = model == 1;
        svfPairLoop (A, B, A.svf, B.svf, inA, outA, inB, outB, n, model);
        return true;
    }

private:
    ClassicParams memoP;
    bool memoValid = false;
    float mf = 0.0f, md = 1.0f, mr = 0.0f, mbraw = 0.0f;

    static void styleWeights (int style, float b, Wt& A, Wt& B) noexcept
    {
        const float t = 0.5f * (b + 1.0f), pn = std::min (b, 0.0f), m = std::sqrt (0.5f * std::max (b, 0.0f) * std::max (b, 0.0f) + 0.5f);
        switch (style)
        {
            case 2: A = B = { std::min (1.0f - b, 1.0f), 0.0f, std::min (1.0f + b, 1.0f) }; break;
            case 3: A = { t, 0.0f, 1.0f }; B = { 1.0f, 0.0f, t }; break;
            case 4: A = B = { m * (1.0f + pn), 2.0f * m * (1.0f + pn - b), m * (1.0f + pn) }; break;
            default: A = B = { std::max (-b, 0.0f), std::sqrt (std::max (0.0f, 1.0f - b * b)), std::max (b, 0.0f) }; break;
        }
    }

    // one or two (24 dB) state variable sections with the weights of the style; the saturation of the Dirty model sits in the loop of the section
    // `dRaw` is the drive as set, `dComp` the drive compensated by the resonance of the model; the style blends them
    SvfSetup svf;
    bool svfValid = false;

    void svfModel (const float* in, float* out, int n, int model, bool linearHard) noexcept
    {
        svfRun (svf, in, out, n, model, linearHard);
    }
    void svfRun (const SvfSetup& z, const float* in, float* out, int n, int model, bool linearHard, bool recip = true) noexcept
    {
        if (z.shelf)
        {
            std::copy (in, in + n, out); // the shelving mode at 0 dB: LP + HP + R BP = u exactly
            return;
        }
        const float g = z.g, R = z.R, R1 = z.R1, dEff = z.dEff, post = z.post;
        const Wt wa = z.wa, wb = z.wb;
        const bool two = z.two;
        // All tiers multiply by the per-call reciprocals of the tpt () denominators (`recip = false` kept for ClassicFilterTestAccess tolerance comparison)
        const float inv1 = recip && two ? 1.0f / (1.0f + g * R1 + g * g) : 1.0f, inv2 = recip ? 1.0f / (1.0f + g * R + g * g) : 1.0f;
        for (int i = 0; i < n; ++i)
        {
            float u = in[i] * dEff;
            if (two)
            {
                // the first section: R = 1 in the loop, the weights with the true R inside the high pass
                float lp, bp, hp;
                tpt (0, u, g, R1, model == 3 ? R : R1, lp, bp, hp, false, recip, inv1);
                float y1 = wa.lp * lp + wa.bp * bp + wa.hp * hp;
                u = linearHard ? hardtanh (y1) : (model == 1 ? y1 : (kMidSat == 1.0f ? th (y1) : th (y1 * kMidSat) * kInvMidSat));
            }
            float lp, bp, hp;
            tpt (two ? 3 : 0, u, g, R, R, lp, bp, hp, satLoop, recip, inv2);
            float y = wb.lp * lp + wb.bp * bp + wb.hp * hp;
            y = linearHard ? hardtanh (y) : y;
            out[i] = y * post;
        }
    }
    /** The setup of the state variable models for parameters p, without touching the memo of block (). */
    SvfSetup svfSetupFor (const ClassicParams& p) const noexcept
    {
        const float f = std::clamp (p.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
        const float d = (p.driveDb == 0.0f) ? 1.0f : (p.fast ? fastmath::pow10 (p.driveDb * 0.05f) : std::pow (10.0f, p.driveDb * 0.05f));
        const float r = clamp01 (p.res);
        switch (p.model)
        {
            case 3: return svfSetup (f, 0.5f + 15.5f * r * r * r, 1.0f, d, d / (2.0f * r * r * r + 1.0f), 1.0f / std::sqrt (d), 3, p.style, p.blendRaw, r);
            case 0: return svfSetup (f * kAn[0], kAn[1] + kAn[2] * std::pow (2.0f * r, 5.1f), kAn[4], d, d / (2.0f * r + 1.0f), 1.0f / std::sqrt (d) * (p.style != 0 ? kAn[5] : kAn[3]), 0, p.style, p.blendRaw, r);
            default: return svfSetup (f, 1.0f / std::max (1.8f - 1.87f * std::sqrt (r), 0.03f), kDirtyQ1, 2.0f * (d - 1.0f) + 1.0f, (2.0f * (d - 1.0f) + 1.0f) / (r + 1.0f), 1.0f / std::sqrt (d) * 1.05f, 1, p.style, p.blendRaw, r);
        }
    }
    /** Tier low, state variable models with moving parameters: the setup (tan, pow, sqrt, divisions) is computed at the two ends of the period, its coefficients are
        interpolated linearly over the four pieces of 8 samples (see ladderRamp). */
    void ensureSvfRamp (const ClassicParams& a, const ClassicParams& b) noexcept
    {
        fastMath = true;
        satLoop = b.model == 1;
        if (!(svfKey && sameParams (svfRampPa, a) && sameParams (svfRampPb, b)))
        {
            const SvfSetup startSetup = (svfRampValid && sameParams (svfRampP, a)) ? svfRampB : svfSetupFor (a);
            svfRampA = startSetup;
            if (onlyCutoffDiffers (a, b))
            {
                svfRampB = startSetup; // only the cutoff moved: g is the only part of the setup that depends on it
                const float f = std::clamp (b.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
                svfRampB.g = std::tan (kPif * std::min ((b.model == 0 ? f * kAn[0] : f) / static_cast<float> (sr), 0.499f));
            }
            else
                svfRampB = svfSetupFor (b);
            svfRampP = b;
            svfRampValid = true;
            svfRampPa = a;
            svfRampPb = b;
            svfKey = true;
        }
    }
    static SvfSetup svfRampAt (const SvfSetup& A, const SvfSetup& B, float t) noexcept
    {
        SvfSetup z = B; // the flags (two, shelf) are those of the end of the period
        z.g = lerp (A.g, B.g, t);
        z.R = lerp (A.R, B.R, t);
        z.R1 = lerp (A.R1, B.R1, t);
        z.dEff = lerp (A.dEff, B.dEff, t);
        z.post = lerp (A.post, B.post, t);
        z.wa = { lerp (A.wa.lp, B.wa.lp, t), lerp (A.wa.bp, B.wa.bp, t), lerp (A.wa.hp, B.wa.hp, t) };
        z.wb = { lerp (A.wb.lp, B.wb.lp, t), lerp (A.wb.bp, B.wb.bp, t), lerp (A.wb.hp, B.wb.hp, t) };
        return z;
    }
    void svfRamp (const float* in, float* out, int n, const ClassicParams& a, const ClassicParams& b, int t0) noexcept
    {
        ensureSvfRamp (a, b);
        const bool linearHard = b.model == 3;
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            const SvfSetup z = svfRampAt (svfRampA, svfRampB, t);
            svfRun (z, in + i, out + i, m, b.model, linearHard);
            i += m;
        }
    }
    SvfSetup svfRampA, svfRampB;
    ClassicParams svfRampP, svfRampPa, svfRampPb;
    bool svfRampValid = false, svfKey = false;
    SvfSetup svfSetup (float f, float Q, float Q1, float dRaw, float dComp, float postBase, int model, int style, float blendRaw, float resKnob) const noexcept
    {
        SvfSetup z;
        z.g = std::tan (kPif * std::min (f / static_cast<float> (sr), 0.499f));
        z.R = 1.0f / std::max (Q, 0.3f);
        z.R1 = 1.0f / Q1;
        const float b = std::clamp (blendRaw - 1.0f, -1.0f, 1.0f);
        if (model == 3 && style == 5)
        {
            z.shelf = true;
            return z;
        }
        styleWeights (style == 5 ? 1 : style, b, z.wa, z.wb);
        // the sections: the Digital model runs one for the styles 0 and 5, two for 1 .. 4; Analog and Dirty one for style 0, two for the others (style 3 the dual pair)
        z.two = style != 0;
        float w = 1.0f, dEff;
        switch (style)
        {
            case 2: w = std::fabs (b); break;
            case 4: w = std::min (1.0f - b, 1.0f); break;
            default: w = 1.0f; break;
        }
        const float t = 0.5f * (b + 1.0f);
        if (style == 3)
            dEff = lerp (dRaw, dComp * (2.0f - t), std::min (1.0f - b, 1.0f));
        else
            dEff = lerp (dRaw, dComp, w);
        float post;
        if (model == 3)
            post = postBase; // 1 / sqrt (d) with the raw drive
        else if (model == 0)
            post = postBase * std::sqrt ((2.0f * resKnob + 1.0f) * dComp) / std::sqrt (std::max ((2.0f * resKnob + 1.0f) * dEff, 1.0e-6f)); // 1 / sqrt ((2 r + 1) d_eff)
        else
            post = postBase * std::sqrt (std::max (dComp, 1.0e-6f) / std::max (dEff, 1.0e-6f)) * (style >= 2 ? 1.0f - 0.2f * z.wb.hp : 1.0f); // (measured: the high pass share of the Dirty styles sits about 2 dB low)
        z.dEff = dEff;
        z.post = post;
        return z;
    }
    static constexpr float kMidSat = SB_MID_SAT, kInvMidSat = 1.0f / SB_MID_SAT;
    static constexpr float kDirtyQ1 = SB_DIRTY_Q1, kDirtySat = SB_DIRTY_SAT, kInvDirtySat = 1.0f / SB_DIRTY_SAT;
    bool satLoop = false;
    /** One sample of a state variable section. With `recip` (tier low) the division by 1 + g Rloop + g g is the multiplication by `inv`, the caller's reciprocal of that
        denominator: the result differs from the quotient by at most one unit in the last place per step (the quotient is rounded once, the reciprocal and the product twice;
        the state recursion contracts, so the difference stays at that level: the bound is measured in test_filter_savings.cpp, svf_reciprocal). The exact tier keeps the division. */
    void tpt (int k, float u, float g, float Rloop, float Rhp, float& lp, float& bp, float& hp, bool saturate, bool recip, float inv) noexcept
    {
        float& ic1 = s[k];
        float& ic2 = s[k + 1];
        const float v3 = u - ic2;
        const float v1 = recip ? (ic1 + g * v3) * inv : (ic1 + g * v3) / (1.0f + g * Rloop + g * g);
        const float v2 = ic2 + g * v1;
        ic1 = flushDenormal (2.0f * (saturate ? th (v1 * kDirtySat) * kInvDirtySat : v1) - ic1);
        ic2 = flushDenormal (2.0f * v2 - ic2);
        lp = v2;
        bp = v1;
        hp = u - Rhp * v1 - v2;
    }

    // four saturating one pole stages with global feedback (zero delay feedback solved linearly); the output is a weighted sum of the input and the stage outputs
    LadderSetup lad;
    bool ladValid = false;

    LadderSetup ladderSetup (float f, float r, float d, int style, float bRaw) const noexcept
    {
        LadderSetup z;
        const float g = std::tan (kPif * std::min (f / static_cast<float> (sr), 0.499f));
        z.G = g / (1.0f + g);
        const float b = std::clamp (bRaw, -1.0f, 1.0f);
        const float Lw = std::max (-b, 0.0f), Bw = std::sqrt (std::max (0.0f, 1.0f - b * b)), Hw = std::max (b, 0.0f);
        const float H = std::min (1.0f + b, 1.0f), L = std::min (1.0f - b, 1.0f);
        const float pn = std::min (b, 0.0f), m = std::sqrt (0.5f * Hw * Hw + 0.5f), q = m * (1.0f + pn), band = 2.0f * m * (1.0f + pn - b);
        const float ab = 1.0f - std::fabs (b);
        float* c = z.c;
        switch (style)
        {
            case 1: c[0] = Hw; c[1] = -4.0f * Hw; c[2] = 6.0f * Hw - ab; c[3] = -4.0f * Hw + 2.0f * ab; c[4] = Lw + Hw - ab; break;
            case 2: c[0] = H * H; c[1] = -4.0f * H * H; c[2] = 6.0f * H * H + 2.0f * H * L; c[3] = -4.0f * H * H - 4.0f * H * L; c[4] = H * H + L * L + 2.0f * H * L; break;
            case 3: c[0] = H; c[1] = -4.0f * H; c[2] = 8.0f * H + 4.0f * L; c[3] = -8.0f * H - 8.0f * L; c[4] = 4.0f * H + 4.0f * L; break;
            case 4: c[0] = q; c[1] = band - 2.0f * q; c[2] = 2.0f * q - band; c[3] = 0.0f; c[4] = 0.0f; break;
            default: c[0] = Hw; c[1] = Bw - 2.0f * Hw; c[2] = Lw - Bw + Hw; c[3] = 0.0f; c[4] = 0.0f; break; // style 0 and 5
        }
        const int st5 = style == 5 ? 0 : style;
        // drive: d (1 + r') faded to d as the blend goes to high pass; style 3 uses the raw drive, style 4 fades between d and that
        const float rp = st5 == 0 ? r : std::sin (r);
        const float dL = d * lerp (1.0f + rp, 1.0f, Hw);
        z.pre = st5 == 3 ? d : (st5 == 4 ? lerp (d, dL, std::min (1.0f - b, 1.0f)) : dL);
        z.post = 1.0f / std::sqrt ((d - 1.0f) * (st5 == 1 ? 0.25f : 0.5f) + 1.0f);
        const float rr = st5 == 0 ? r : std::sin (kPif * 0.5f * r);
        z.k = lerp (0.001f, 4.1f, rr);
        z.invDen = 1.0f / (1.0f + z.k * z.G * z.G * z.G * z.G);
        return z;
    }
    void ladder (const float* in, float* out, int n, float f, float r, float d, int style, float bRaw) noexcept
    {
        if (!ladValid)
        {
            lad = ladderSetup (f, r, d, style, bRaw);
            ladValid = true;
        }
        ladderRun (lad, in, out, n);
    }
    void ladderRun (const LadderSetup& z, const float* in, float* out, int n, bool recip = true) noexcept
    {
        const float G = z.G, k = z.k, pre = z.pre, post = z.post;
        const float c0 = z.c[0], c1 = z.c[1], c2 = z.c[2], c3 = z.c[3], c4 = z.c[4];
        const float omG = 1.0f - G, g2 = G * G, g3 = g2 * G;
        const float den = recip ? 1.0f : (1.0f + k * g2 * g2);
        for (int i = 0; i < n; ++i)
        {
            const float S = omG * (g3 * s[0] + g2 * s[1] + G * s[2] + s[3]); // what the four stages add to the input's share G^4 u (y = G x + (1 - G) s per stage)
            const float u = th ((recip ? (pre * in[i] - k * S) * z.invDen : (pre * in[i] - k * S) / den) * 0.9f) * 1.1f;
            float x = u, st[4];
            for (int j = 0; j < 4; ++j)
            {
                const float v = (x - s[j]) * G;
                const float y = v + s[j];
                s[j] = flushDenormal (y + v);
                st[j] = y;
                x = sat (y);
            }
            out[i] = (c0 * u + c1 * st[0] + c2 * st[1] + c3 * st[2] + c4 * st[3]) * post;
        }
    }
    /** The Ladder setup of parameters p, without touching the memo of block (). */
    LadderSetup ladderSetupFor (const ClassicParams& p) const noexcept
    {
        const float f = std::clamp (p.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
        const float d = (p.driveDb == 0.0f) ? 1.0f : (p.fast ? fastmath::pow10 (p.driveDb * 0.05f) : std::pow (10.0f, p.driveDb * 0.05f));
        return ladderSetup (f, clamp01 (p.res), d, p.style, std::clamp (p.blendRaw, 0.0f, 2.0f) - 1.0f);
    }
    /** Tier low, Ladder with moving parameters: the setup (tan, sin, sqrt) is computed at the two ends of the period and its coefficients are interpolated linearly over the
        four pieces of 8 samples, instead of the cutoff by a power and the whole setup again for every piece. The end of one period is the start of the next. */
    void ensureLadderRamp (const ClassicParams& a, const ClassicParams& b) noexcept
    {
        fastMath = true;
        if (!(rampKey && sameParams (rampPa, a) && sameParams (rampPb, b)))
        {
            // the setup is computed once for a pair of parameter sets: a second call in the same period (the period was cut by an event) and the other channel
            // (adoptRamp) find it again; the start of this period is the end of the last one
            const LadderSetup startSetup = (rampValid && sameParams (rampP, a)) ? rampB : ladderSetupFor (a);
            rampA = startSetup;
            if (onlyCutoffDiffers (a, b))
            {
                rampB = startSetup; // only the cutoff moved: everything but G (and what follows from it) is the setup of a
                rampB.G = cutoffToG (b);
                rampB.invDen = 1.0f / (1.0f + rampB.k * rampB.G * rampB.G * rampB.G * rampB.G);
            }
            else
                rampB = ladderSetupFor (b);
            rampP = b;
            rampValid = true;
            rampPa = a;
            rampPb = b;
            rampKey = true;
        }
    }
    static LadderSetup rampAt (const LadderSetup& A, const LadderSetup& B, float t) noexcept
    {
        LadderSetup z;
        z.G = lerp (A.G, B.G, t);
        z.k = lerp (A.k, B.k, t);
        z.pre = lerp (A.pre, B.pre, t);
        z.post = lerp (A.post, B.post, t);
        z.invDen = lerp (A.invDen, B.invDen, t);
        for (int j = 0; j < 5; ++j)
            z.c[j] = lerp (A.c[j], B.c[j], t);
        return z;
    }
    void ladderRamp (const float* in, float* out, int n, const ClassicParams& a, const ClassicParams& b, int t0) noexcept
    {
        ensureLadderRamp (a, b);
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            const LadderSetup z = rampAt (rampA, rampB, t);
            ladderRun (z, in + i, out + i, m);
            i += m;
        }
    }
    LadderSetup rampA, rampB;
    ClassicParams rampP, rampPa, rampPb;
    bool rampValid = false, rampKey = false;
    static bool onlyCutoffDiffers (const ClassicParams& a, const ClassicParams& b) noexcept
    {
        ClassicParams t = a;
        t.cutoffHz = b.cutoffHz;
        return sameParams (t, b);
    }
    /** g / (1 + g) of the Ladder for the cutoff of p (what ladderSetup () computes from f). */
    float cutoffToG (const ClassicParams& p) const noexcept
    {
        const float f = std::clamp (p.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
        const float g = std::tan (kPif * std::min (f / static_cast<float> (sr), 0.499f));
        return g / (1.0f + g);
    }
public:
    /** Two channels of the Ladder model in one loop (see processPair). */
    /** Two channels of the Ladder in one loop, the setups given. */
    static void ladderPairLoop (ClassicFilter& A, ClassicFilter& B, const LadderSetup& za, const LadderSetup& zb, const float* inA, float* outA, const float* inB, float* outB, int n) noexcept
    {
        const float omGa = 1.0f - za.G, ga2 = za.G * za.G, ga3 = ga2 * za.G;
        const float omGb = 1.0f - zb.G, gb2 = zb.G * zb.G, gb3 = gb2 * zb.G;
        for (int i = 0; i < n; ++i)
        {
            const float Sa = omGa * (ga3 * A.s[0] + ga2 * A.s[1] + za.G * A.s[2] + A.s[3]);
            const float Sb = omGb * (gb3 * B.s[0] + gb2 * B.s[1] + zb.G * B.s[2] + B.s[3]);
            const float ua = A.th (((za.pre * inA[i] - za.k * Sa) * za.invDen) * 0.9f) * 1.1f;
            const float ub = B.th (((zb.pre * inB[i] - zb.k * Sb) * zb.invDen) * 0.9f) * 1.1f;
            float xa = ua, xb = ub, sta[4], stb[4];
            for (int j = 0; j < 4; ++j)
            {
                const float va = (xa - A.s[j]) * za.G, vb = (xb - B.s[j]) * zb.G;
                const float ya = va + A.s[j], yb = vb + B.s[j];
                A.s[j] = flushDenormal (ya + va);
                B.s[j] = flushDenormal (yb + vb);
                sta[j] = ya;
                stb[j] = yb;
                xa = sat (ya);
                xb = sat (yb);
            }
            outA[i] = (za.c[0] * ua + za.c[1] * sta[0] + za.c[2] * sta[1] + za.c[3] * sta[2] + za.c[4] * sta[3]) * za.post;
            outB[i] = (zb.c[0] * ub + zb.c[1] * stb[0] + zb.c[2] * stb[1] + zb.c[3] * stb[2] + zb.c[4] * stb[3]) * zb.post;
        }
    }
    static bool processPairLadder (ClassicFilter& A, ClassicFilter& B, const float* inA, float* outA, const float* inB, float* outB, int n, const ClassicParams& bA, const ClassicParams& bB) noexcept
    {
        A.remember (bA);
        B.remember (bB);
        if (!A.ladValid)
        {
            A.lad = A.ladderSetup (A.mf, A.mr, A.md, bA.style, A.mbraw - 1.0f);
            A.ladValid = true;
        }
        if (!B.ladValid)
        {
            B.lad = B.ladderSetup (B.mf, B.mr, B.md, bB.style, B.mbraw - 1.0f);
            B.ladValid = true;
        }
        ladderPairLoop (A, B, A.lad, B.lad, inA, outA, inB, outB, n);
        return true;
    }
private:

    /** The diode ladder: a two pole high pass in front (cutoff by the blend), four stages that average with their neighbours, a feedback of the
        fourth stage through a fixed 20 Hz high pass, the input stage tanh (0.5 (d' hp - k s4)). The stage dynamics are solved with the trapezoidal rule as a tridiagonal
        system (zero delay feedback inside the ladder); the saturators act on the old states. The corner is on the scale of the measured responses (kDiodeCorner). */
    static constexpr float kDiodeCorner = SB_DIODE_CORNER, kDiodeGain = SB_DIODE_GAIN, kDiodePre = 100.0f, kDiodeFb = SB_DIODE_FB, kDiodeW = 1.0f;
    /** The base values of the Diode setup for a cutoff f, resonance r, drive gain d (what remember () derived from the parameters p): a square root, tangents, an exp2. */
    DiodeSetup diodeBase (float f, float r, float d, const ClassicParams& p) const noexcept
    {
        DiodeSetup z;
        z.k = 0.7f + 16.3f * r * r * r;
        z.dIn = (0.5f * z.k + 1.0f) * d;
        z.post = 1.0f / std::sqrt (d);
        diodeCutoffTerms (z, f, p);
        z.amount = diodeAmount (p);
        z.gf = std::tan (kPif * 20.0f / static_cast<float> (sr));
        z.hfA = z.gf / (1.0f + z.gf);
        return z;
    }
    /** The high pass in front: 24 dB style: the corner moves from cutoff 2^-9 to 2^-1 with the blend; 12 dB style: fixed 2^-1, the amount is blend^2 / 4. */
    static float diodeAmount (const ClassicParams& p) noexcept
    {
        const float brawS = clamp01 (p.blendRaw * 0.5f); // 0 .. 1
        return p.style == 0 ? brawS * brawS * 0.25f : 1.0f;
    }
    /** What the cutoff f sets in the Diode setup: the ladder's g and the corner of the high pass in front (gh); gp, the optional extra pole, only if it is switched on (kDiodePre < 50). */
    void diodeCutoffTerms (DiodeSetup& z, float f, const ClassicParams& p) const noexcept
    {
        const float fc = std::clamp (f * kDiodeCorner, 5.0f, static_cast<float> (sr) * 0.45f);
        z.g = std::tan (kPif * std::min (fc / static_cast<float> (sr), 0.499f));
        const float brawS = clamp01 (p.blendRaw * 0.5f); // 0 .. 1
        const bool style12S = p.style == 0;
        const float hpHz = f * std::exp2 (style12S ? -1.0f : -9.0f + 8.0f * brawS);
        z.gh = std::tan (kPif * std::clamp (hpHz, 1.0f, static_cast<float> (sr) * 0.45f) / static_cast<float> (sr));
        if (kDiodePre < 50.0f)
            z.gp = std::tan (kPif * std::clamp (f * kDiodePre, 5.0f, static_cast<float> (sr) * 0.45f) / static_cast<float> (sr));
    }
    /** What follows from g and gh: the tridiagonal elimination (stage i takes w/2 of each neighbour and (1 - w) of the previous stage; w = 1 averages the neighbours) and the
        coefficient of the input high pass. With `reciprocal` (the interpolated setups of a ramp, tier low) cp is made from the reciprocals invD instead of by divisions: four divisions
        in place of seven (a few units in the last place against the divided form); the setup of a parameter set that stays put keeps the divisions. */
    static void diodeDerive (DiodeSetup& z, bool reciprocal) noexcept
    {
        const float wS = kDiodeW, upS = 0.5f * wS, loS = 1.0f - 0.5f * wS;
        z.bb = 1.0f + z.g;
        z.invBb = 1.0f / z.bb;
        z.hpA = z.gh / (1.0f + z.gh);
        z.invD[0] = 0.0f;
        if (reciprocal)
        {
            z.cp[0] = -z.g * upS * z.invBb;
            for (int j = 1; j < 4; ++j)
            {
                z.invD[j] = 1.0f / (z.bb + z.g * loS * z.cp[j - 1]);
                z.cp[j] = (j < 3 ? -z.g * upS : 0.0f) * z.invD[j];
            }
            return;
        }
        z.cp[0] = -z.g * upS / z.bb;
        for (int j = 1; j < 4; ++j)
            z.cp[j] = (j < 3 ? -z.g * upS : 0.0f) / (z.bb + z.g * loS * z.cp[j - 1]);
        // tier low: the divisions by constants of the block become multiplications by their reciprocals (a few units in the last place)
        for (int j = 1; j < 4; ++j)
            z.invD[j] = 1.0f / (z.bb + z.g * loS * z.cp[j - 1]);
    }
    void diode (const float* in, float* out, int n, float f, float r, float d, const ClassicParams& p) noexcept
    {
        // Everything below up to the sample loop is a function of the parameters alone (a square root, four tangents, an exp2, a dozen divisions): it is kept while
        // they stay the same (remember ()), as the setups of the other models are. The same expressions, so the same values.
        if (!dioValid)
        {
            dio = diodeBase (f, r, d, p);
            diodeDerive (dio, false);
            dioValid = true;
        }
        diodeRun (dio, in, out, n);
    }
    /** Tier low, Diode with moving parameters: the base setup (square root, tangents, exp2) is computed at the two ends of the 32 sample control period (the end of one period is the
        start of the next: one setup per voice and period), and g, gh, k, dIn, post and amount are interpolated linearly over the four pieces of 8 samples, from which bb, cp, invD
        and hpA are derived (four divisions and the high pass one) instead of the whole setup, the cutoff power and a pow of the drive for every piece. NOT bit identical to the
        generic piece loop (the cutoff moved by a power and every value derived from it): the bound is stated in docs/MPC.md and tested in test_filter_savings.cpp. */
    void ensureDiodeRamp (const ClassicParams& a, const ClassicParams& b) noexcept
    {
        fastMath = true;
        if (!(dioKey && sameParams (dioRampPa, a) && sameParams (dioRampPb, b)))
        {
            // the setup of the end of the last period is the start of this one (if the parameters are continuous), else it is made
            DiodeSetup startSetup;
            if (dioRampValid && sameParams (dioRampP, a))
                startSetup = dioRampB;
            else
                startSetup = diodeBase (std::clamp (a.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f), clamp01 (a.res), a.driveDb == 0.0f ? 1.0f : fastmath::pow10 (a.driveDb * 0.05f), a);
            dioRampA = startSetup;
            const float fb = std::clamp (b.cutoffHz, 8.0f, static_cast<float> (sr) * 0.45f);
            if (onlyCutoffDiffers (a, b))
            {
                dioRampB = startSetup; // only the cutoff moved: g and the corner of the input high pass are what follows from it
                diodeCutoffTerms (dioRampB, fb, b);
            }
            else
                dioRampB = diodeBase (fb, clamp01 (b.res), b.driveDb == 0.0f ? 1.0f : fastmath::pow10 (b.driveDb * 0.05f), b);
            dioRampP = b;
            dioRampValid = true;
            dioRampPa = a;
            dioRampPb = b;
            dioKey = true;
        }
    }
    static DiodeSetup diodeRampAt (const DiodeSetup& A, const DiodeSetup& B, float t) noexcept
    {
        DiodeSetup z = B; // gf, hfA (constants of the sample rate) and gp are those of the end
        z.k = lerp (A.k, B.k, t);
        z.dIn = lerp (A.dIn, B.dIn, t);
        z.post = lerp (A.post, B.post, t);
        z.g = lerp (A.g, B.g, t);
        z.amount = lerp (A.amount, B.amount, t);
        z.gh = lerp (A.gh, B.gh, t);
        diodeDerive (z, true);
        return z;
    }
    void diodeRamp (const float* in, float* out, int n, const ClassicParams& a, const ClassicParams& b, int t0) noexcept
    {
        ensureDiodeRamp (a, b);
        for (int i = 0; i < n;)
        {
            const int pos = t0 + i;
            const int m = std::min (8 - (pos % 8), n - i);
            const float t = static_cast<float> ((pos / 8) * 8 + 8) / static_cast<float> (kControlPeriod);
            const DiodeSetup z = diodeRampAt (dioRampA, dioRampB, t);
            diodeRun (z, in + i, out + i, m);
            i += m;
        }
    }
    DiodeSetup dioRampA, dioRampB;
    ClassicParams dioRampP, dioRampPa, dioRampPb;
    bool dioRampValid = false, dioKey = false;
    /** The sample loop of the Diode for a setup z (all tiers use the precomputed setup reciprocals `hpA`, `hfA`, `invBb`, `invD`; `recip = false` kept for ClassicFilterTestAccess). */
    void diodeRun (const DiodeSetup& z, const float* in, float* out, int n, bool recip = true) noexcept
    {
        const float k = z.k, post = z.post, g = z.g, amount = z.amount, gh = z.gh, gf = z.gf, gp = z.gp, bb = z.bb;
        // w = kDiodeW = 1: every stage averages its two neighbours (up = lo = 1/2) and nothing of the stage itself is added back, so the terms (1 - w) * x of the right hand side
        // below are +-0 and the neighbour of stage 4 above it is 0: they are not computed. The result differs from the form with the zero terms only in the sign of an exact
        // zero (x + (+-0) = x for every other finite x) and where a state is not finite (0 * inf = NaN there); test_filter_savings.cpp (diode_dead_terms).
        static_assert (kDiodeW == 1.0f, "the right hand side below is written for w = 1");
        constexpr float lo = 0.5f;
        const float* const cp = z.cp;
        const float* const invD = z.invD;
        const float invBb = z.invBb, hpA = z.hpA, hfA = z.hfA;
        const float omG = 1.0f - g;
        const float gLo = g * lo;
        const float halfDIn = 0.5f * z.dIn;
        const float halfKFb = 0.5f * (k * kDiodeFb);
        const float diag[4] = { bb, recip ? 1.0f : bb + gLo * cp[0], recip ? 1.0f : bb + gLo * cp[1], recip ? 1.0f : bb + gLo * cp[2] };
        for (int i = 0; i < n; ++i)
        {
            const float x = in[i];
            // two pole high pass (two cascaded one pole trapezoidal sections)
            float h = x;
            for (int j = 0; j < 2; ++j)
            {
                const float v = recip ? (h - dHp[j]) * hpA : (h - dHp[j]) * gh / (1.0f + gh);
                const float lp = v + dHp[j];
                dHp[j] = flushDenormal (lp + v);
                h = h - lp;
            }
            const float xin = lerp (x, h, amount);
            // 20 Hz high pass of the fed back fourth stage
            const float vf = recip ? (dv[3] - dFb) * hfA : (dv[3] - dFb) * gf / (1.0f + gf);
            const float lpf = vf + dFb;
            dFb = flushDenormal (lpf + vf);
            const float fb = dv[3] - lpf;
            float xp = xin;
            if (kDiodePre < 50.0f) // optional extra pole in front (calibration of the measured response)
            {
                dPre += gp / (1.0f + gp) * (xin - dPre);
                xp = dPre;
            }
            const float u = th (halfDIn * xp - halfKFb * fb) * kDiodeGain;
            // right hand side with the old states (the neighbours through the algebraic saturator; g * 0.5f == gLo)
            const float s0 = sat (dv[0]), s1 = sat (dv[1]), s2 = sat (dv[2]), s3 = sat (dv[3]);
            float rhs[4] = { omG * dv[0] + gLo * (dU + s1) + gLo * u, omG * dv[1] + gLo * (s0 + s2), omG * dv[2] + gLo * (s1 + s3), omG * dv[3] + gLo * s2 };
            dU = u;
            float dp[4];
            dp[0] = recip ? rhs[0] * invBb : rhs[0] / bb;
            for (int j = 1; j < 4; ++j)
                dp[j] = recip ? (rhs[j] + gLo * dp[j - 1]) * invD[j] : (rhs[j] + gLo * dp[j - 1]) / diag[j];
            float v[4];
            v[3] = dp[3];
            for (int j = 2; j >= 0; --j)
                v[j] = dp[j] - cp[j] * v[j + 1];
            for (int j = 0; j < 4; ++j)
                dv[j] = flushDenormal (v[j]);
            out[i] = dv[3] * post;
        }
    }
    float dv[4] = {}, dHp[2] = {}, dFb = 0.0f, dU = 0.0f, dPre = 0.0f, tilt = 0.0f;
    DiodeSetup dio;      // the setup of the diode model for the parameters last passed to remember ()
    bool dioValid = false;
    struct FormantSetup { float gain[4] = {}, kq[4] = {}, bpGain[4] = {}; };
    bool fmtValid = false;

    void formant (const float* in, float* out, int n, const ClassicParams& p) noexcept
    {
        // vowels: gain dB, resonance share, centre note per formant
        static const float kV[5][4][3] = {
            { { -2, 0.66f, 75.755f }, { -8, 0.75f, 84.545f }, { -9, 1.0f, 100.085f }, { -10, 1.0f, 101.646f } },   // A
            { { 0, 0.66f, 67.350f }, { -14, 0.75f, 92.400f }, { -4, 1.0f, 99.755f }, { -14, 1.0f, 103.350f } },    // E
            { { 0, 0.80f, 61.783f }, { -15, 0.75f, 94.050f }, { -17, 1.0f, 101.038f }, { -20, 1.0f, 103.618f } },  // I
            { { -2, 0.70f, 67.350f }, { -6, 0.75f, 79.350f }, { -14, 1.0f, 99.755f }, { -14, 1.0f, 101.038f } },   // O
            { { 0, 0.70f, 65.038f }, { -20, 0.75f, 74.370f }, { -17, 1.0f, 100.409f }, { -14, 1.0f, 101.646f } } };// U
        static const int kStyle0[4] = { 0, 2, 4, 3 }, kStyle1[4] = { 0, 3, 2, 1 }, kStyle2[4] = { 1, 4, 3, 0 }; // corners (0,0) (1,0) (0,1) (1,1): A I U O / A O I E / E U O A
        // The gains and the coefficients of the four resonators (four pow, four exp2, four tan, eight divisions) are functions of the parameters alone: kept while
        // they stay the same (remember ()). The same expressions, so the same values.
        if (!fmtValid)
        {
        const int* c = p.style == 0 ? kStyle0 : (p.style == 1 ? kStyle1 : kStyle2);
        const float tract = p.style >= 2 ? 1.25f : 1.0f; // the vocal tract style: the same four resonators, narrower, with a gentle spectral tilt (the glottal source)
        float* const gain = fmt.gain;
        float note[4], q[4];
        for (int k = 0; k < 4; ++k)
        {
            auto mixv = [&] (int comp)
            {
                const float b0 = lerp (kV[c[0]][k][comp], kV[c[1]][k][comp], p.fx), b1 = lerp (kV[c[2]][k][comp], kV[c[3]][k][comp], p.fx);
                return lerp (b0, b1, p.fy);
            };
            gain[k] = std::pow (10.0f, mixv (0) * 0.05f);
            float nt = mixv (2) + p.ftranspose;
            nt = lerp (nt, 80.0f, std::clamp (p.fspread, -1.0f, 1.0f));
            note[k] = nt;
            const float rr = clamp01 (p.fres * mixv (1));
            q[k] = (4.0f + 26.0f * rr * rr * rr) * tract;
        }
        // the four resonators keep their frequency and Q for the whole block: the coefficients (an exp2, a tan, a division each) are computed once, not for every sample
        Svf::Coef* const cf = fmtCf;
        float* const kq = fmt.kq;
        float* const bpGain = fmt.bpGain;
        for (int k = 0; k < 4; ++k)
        {
            const float hz = 8.1757989f * std::exp2 (note[k] / 12.0f);
            kq[k] = 1.0f / q[k];
            cf[k] = Svf::coefficients (Svf::coefficient (hz, sr), kq[k]);
            bpGain[k] = kq[k];
        }
        fmtValid = true;
        }
        const Svf::Coef* const cf = fmtCf;
        const float* const gain = fmt.gain;
        const float* const kq = fmt.kq;
        const float* const bpGain = fmt.bpGain;
#if SB_NEON
        if (!scalarLoops && n > 0)
        {
            // The four resonators are four independent filters fed the same sample: one NEON register holds the four. Svf::step () lane by lane (separate multiply
            // and add, flushDenormal as a select); the four band outputs are weighted in the lanes and summed one after the other, as the scalar loop sums them.
            auto four = [] (float a, float b, float c, float d) noexcept { const float t[4] = { a, b, c, d }; return vld1q_f32 (t); };
            auto flush = [] (float32x4_t v) noexcept { return neoncmp::flushTiny (v); }; // flushDenormal () on the bit patterns (dsp/neon_cmp.h)
            const float32x4_t a1 = four (cf[0].a1, cf[1].a1, cf[2].a1, cf[3].a1), a2 = four (cf[0].a2, cf[1].a2, cf[2].a2, cf[3].a2), a3 = four (cf[0].a3, cf[1].a3, cf[2].a3, cf[3].a3);
            const float32x4_t vk = vld1q_f32 (kq), vgain8 = vmulq_f32 (vld1q_f32 (gain), vdupq_n_f32 (8.0f)); // * 8 is exact power-of-2
            const float32x4_t vbpGain = vld1q_f32 (bpGain), two = vdupq_n_f32 (2.0f);
            float32x4_t s1 = four (fm[0].s1, fm[1].s1, fm[2].s1, fm[3].s1), s2 = four (fm[0].s2, fm[1].s2, fm[2].s2, fm[3].s2);
            float32x4_t v1 = vdupq_n_f32 (0.0f), v2 = v1, x = v1;
            for (int i = 0; i < n; ++i)
            {
                x = vdupq_n_f32 (in[i]);
                const float32x4_t v3 = vsubq_f32 (x, s2);
                v1 = vaddq_f32 (vmulq_f32 (a1, s1), vmulq_f32 (a2, v3));
                v2 = vaddq_f32 (vaddq_f32 (s2, vmulq_f32 (a2, s1)), vmulq_f32 (a3, v3));
                s1 = flush (vsubq_f32 (vmulq_f32 (two, v1), s1));
                s2 = flush (vsubq_f32 (vmulq_f32 (two, v2), s2));
                const float32x4_t wv = vmulq_f32 (vmulq_f32 (v1, vgain8), vbpGain);
                float y = 0.0f;
                y += vgetq_lane_f32 (wv, 0);
                y += vgetq_lane_f32 (wv, 1);
                y += vgetq_lane_f32 (wv, 2);
                y += vgetq_lane_f32 (wv, 3);
                if (p.style >= 2)
                {
                    tilt += 0.35f * (y - tilt);
                    y = 0.6f * y + 0.4f * tilt;
                }
                out[i] = y;
            }
            // the resonators keep what the last step left in them (states and outputs)
            float ts1[4], ts2[4], tlp[4], tbp[4], thp[4];
            vst1q_f32 (ts1, s1);
            vst1q_f32 (ts2, s2);
            vst1q_f32 (tlp, v2);
            vst1q_f32 (tbp, v1);
            vst1q_f32 (thp, vsubq_f32 (vsubq_f32 (x, vmulq_f32 (vk, v1)), v2));
            for (int k = 0; k < 4; ++k)
            {
                fm[k].s1 = ts1[k];
                fm[k].s2 = ts2[k];
                fm[k].lp = tlp[k];
                fm[k].bp = tbp[k];
                fm[k].hp = thp[k];
            }
            return;
        }
#endif
        for (int i = 0; i < n; ++i)
        {
            float y = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                fm[k].step (in[i], cf[k], kq[k]);
                y += fm[k].bp * gain[k] * bpGain[k] * 8.0f;
            }
            if (p.style >= 2)
            {
                tilt += 0.35f * (y - tilt); // a one pole low pass mixed in: -6 dB per octave above 3 kHz like a glottal source
                y = 0.6f * y + 0.4f * tilt;
            }
            out[i] = y;
        }
    }

    /** What the Comb model derives from its parameters (the delay length, the one pole coefficients, the phase delay of the loop filter by a polar / atan2 / exp2 / exp):
        made when the parameters change (remember ()) and shared with the other channel (adoptMemo ()). */
    struct CombSetup
    {
        bool styled = false, band = false;
        int fbStyle = 0;
        float a = 0.0f, aA = 0.0f, aB = 0.0f, lowGain = 1.0f, highGain = 0.0f, readAt = 0.0f, fb = 0.0f, scale = 1.0f, sgn = 1.0f;
    };
    /** What the phaser model derives from its parameters (the stage coefficient by a tan, the tap weights, the two one pole coefficients by exp). */
    struct PhaserSetup
    {
        float a = 0.0f, p1 = 0.0f, p3 = 0.0f, p5 = 0.0f, inv = 1.0f, c1 = 0.0f, c2 = 0.0f, drive = 1.0f, r = 0.0f;
    };

    /** The Comb model: style 0 is the plain comb (the one-pole loop filter at the comb offset; blend and style are not read), styles 1 .. 5 are
        `style = feedback_style + 3 * filter_style` (feedback_style 0 comb, 1 positive flange, 2 negative flange; filter_style 0 low / high blend, 1 band); a style above 5 is 5. */
    void combFilter (const float* in, float* out, int n, float f, float r, const ClassicParams& p) noexcept
    {
        if (!cmbValid)
        {
            cmb = combSetup (f, r, p);
            cmbValid = true;
        }
        combRun (cmb, in, out, n);
    }

    CombSetup combSetup (float f, float r, const ClassicParams& p) const noexcept
    {
        CombSetup z;
        const int st = std::clamp (p.style, 0, 5);
        if (st == 0)
        {
            const float T = std::clamp (static_cast<float> (sr) / std::max (f, 20.0f), 2.0f, static_cast<float> (sr) * 0.09f);
            float fb = lerp (-1.0f, 1.0f, r);
            fb = fb / std::sqrt (std::fabs (fb) + 1.0e-5f);
            z.fb = std::clamp (fb, -0.98f, 0.98f);
            z.scale = 1.0f - 0.5f * z.fb * z.fb;
            const float loopHz = std::clamp (f * std::exp2 (p.combOffset / 12.0f), 20.0f, static_cast<float> (sr) * 0.45f);
            z.a = OnePole::coefficient (loopHz, sr);
            // The loop filter delays the signal as well: the phase delay of its one pole at the pitch (about T / 70 at the default offset of 42 semitones, 1.1 % of the period
            // = 19 cents flat) is taken off the length of the delay line, so the comb resonates at sr / T, the pitch of the cutoff.
            const float w0 = kTwoPif * std::max (f, 20.0f) / static_cast<float> (sr), bpole = 1.0f - z.a;
            const float loopDelay = std::atan2 (bpole * std::sin (w0), 1.0f - bpole * std::cos (w0)) / w0;
            z.readAt = std::max (T - 1.0f - loopDelay, 0.0f);
            return z;
        }
        z.styled = true;
        z.fbStyle = st % 3;
        z.band = st >= 3;
        const float srf = static_cast<float> (sr), fe = std::max (f, 20.0f);
        const float T = std::clamp (srf / fe, 2.0f, srf * 0.09f);
        const float fc = fe * std::exp2 (p.combOffset / 12.0f);
        const float edge = srf / 2.1f;
        if (!z.band)
        {
            // a low / high blend around the corner n_cut + comb_offset (one pole split), then a second one pole high pass at n_cut - 48 semitones
            z.aA = OnePole::coefficient (std::clamp (fc, 1.0f, edge), sr);
            z.lowGain = std::clamp (2.0f - p.blendRaw, 0.0f, 1.0f);
            z.highGain = std::clamp (p.blendRaw, 0.0f, 1.0f);
            z.aB = OnePole::coefficient (std::clamp (fe * 0.0625f, 1.0f, edge), sr);
        }
        else
        {
            // a band around n_cut + comb_offset whose half width is blend * 4 octaves: a high pass at the lower corner, a low pass at the upper one
            const float octaves = clamp01 (p.blendRaw * 0.5f) * 4.0f;
            z.aA = OnePole::coefficient (std::clamp (fc * std::exp2 (octaves), 1.0f, edge), sr);
            z.aB = OnePole::coefficient (std::clamp (fc * std::exp2 (-octaves), 1.0f, edge), sr);
        }
        // the loop filter delays the signal at the pitch: its phase delay is taken off the delay line (as for the plain comb), so the comb rings at sr / T
        using Cx = std::complex<float>;
        const float w0 = kTwoPif * fe / srf;
        const Cx zi = std::polar (1.0f, -w0);
        auto onePole = [&] (float a) { return Cx (a) / (Cx (1.0f) - Cx (1.0f - a) * zi); };
        Cx H;
        if (!z.band)
        {
            const Cx lp = onePole (z.aA);
            H = (z.lowGain * lp + z.highGain * (Cx (1.0f) - lp)) * (Cx (1.0f) - onePole (z.aB));
        }
        else
            H = (Cx (1.0f) - onePole (z.aB)) * onePole (z.aA);
        const float loopDelay = -std::arg (H) / w0;
        const float lineT = z.fbStyle == 2 ? 0.5f * T : T;
        z.readAt = std::max (lineT - 1.0f - loopDelay, 0.0f);
        if (z.fbStyle == 0)
        {
            float fb = lerp (-1.0f, 1.0f, r);
            fb = fb / std::sqrt (std::fabs (fb) + 1.0e-5f);
            z.fb = std::clamp (fb, -0.98f, 0.98f);
            z.scale = 1.0f - 0.5f * z.fb * z.fb;
        }
        else
        {
            // flanges: the delay line holds x / sqrt (2) + hardtanh (fb filtered (delay)); the output is x / sqrt (2) scale + filtered (negative: the feedback and the output term
            // inverted, the read at T / 2)
            z.fb = std::min (clamp01 (r), 0.98f);
            z.sgn = z.fbStyle == 2 ? -1.0f : 1.0f;
            z.scale = 1.0f / (1.0f + z.fb);
        }
        return z;
    }

    void combRun (const CombSetup& z, const float* in, float* out, int n) noexcept
    {
        if (comb.empty())
        {
            std::fill (out, out + n, 0.0f);
            return;
        }
        combUsed = true;
        if (!z.styled)
        {
            const float a = z.a, fb = z.fb, scale = z.scale, readAt = z.readAt;
            for (int i = 0; i < n; ++i)
            {
                const float v = scale * in[i] + fb * comb.read (readAt);
                lpA += a * (v - lpA);
                lpA = flushDenormal (lpA);
                const float w = hardtanh (lpA);
                comb.push (w);
                out[i] = w;
            }
            return;
        }
        const bool band = z.band;
        const float aA = z.aA, aB = z.aB, lowGain = z.lowGain, highGain = z.highGain, readAt = z.readAt, fb = z.fb, scale = z.scale;
        auto filtered = [&] (float x) noexcept
        {
            if (!band)
            {
                lpA = flushDenormal (lpA + aA * (x - lpA));
                const float sp = lowGain * lpA + highGain * (x - lpA);
                lpB = flushDenormal (lpB + aB * (sp - lpB));
                return sp - lpB;
            }
            lpB = flushDenormal (lpB + aB * (x - lpB));
            const float h = x - lpB;
            lpA = flushDenormal (lpA + aA * (h - lpA));
            return lpA;
        };
        if (z.fbStyle == 0)
        {
            for (int i = 0; i < n; ++i)
            {
                const float w = hardtanh (filtered (scale * in[i] + fb * comb.read (readAt)));
                comb.push (w);
                out[i] = w;
            }
            return;
        }
        const float sgn = z.sgn;
        const float inGain = 0.70710678f;
        for (int i = 0; i < n; ++i)
        {
            const float fd = filtered (comb.read (readAt));
            comb.push (inGain * in[i] + hardtanh (sgn * fb * fd));
            out[i] = inGain * in[i] * scale + sgn * fd;
        }
    }

    void phaserFilter (const float* in, float* out, int n, float f, float r, float d, const ClassicParams& p) noexcept
    {
        if (!phsValid)
        {
            phs = phaserSetup (f, r, d, p);
            phsValid = true;
        }
        phaserRun (phs, in, out, n);
    }

    PhaserSetup phaserSetup (float f, float r, float d, const ClassicParams& p) const noexcept
    {
        PhaserSetup z;
        const float g = phaserStageG (f, sr);
        z.a = g / (1.0f + g);
        const float braw = std::clamp (p.blendRaw, 0.0f, 2.0f);
        z.p1 = clamp01 (1.0f - braw);
        z.p5 = clamp01 (braw - 1.0f);
        z.p3 = 1.0f - z.p1 - z.p5;
        z.inv = p.style == 1 ? -1.0f : 1.0f;
        z.c1 = OnePole::coefficient (f / 20.0f, sr);
        z.c2 = OnePole::coefficient (f * 20.0f, sr);
        z.drive = d * (1.0f + 0.5f * r); // the product the loop formed per sample first: (d * (1 + 0.5 r)) * in
        z.r = r;
        return z;
    }

    void phaserRun (const PhaserSetup& z, const float* in, float* out, int n) noexcept
    {
        const float a = z.a, p1 = z.p1, p3 = z.p3, p5 = z.p5, inv = z.inv, c1 = z.c1, c2 = z.c2, drive = z.drive, r = z.r;
        for (int i = 0; i < n; ++i)
        {
            float x = hardtanh (drive * in[i] + inv * fbState);
            auto stage4 = [&] (int base) noexcept
            {
                for (int st = base; st < base + 4; ++st)
                {
                    const float v = (x - ap[st]) * a;
                    const float lp = v + ap[st];
                    ap[st] = flushDenormal (lp + v);
                    x = x - 2.0f * lp;
                }
                return x;
            };
            const float tap0 = stage4 (0);
            const float tap1 = stage4 (4);
            const float tap2 = stage4 (8);
            const float outAp = p1 * tap0 + p3 * tap1 + p5 * tap2;
            lpA = flushDenormal (lpA + c2 * (outAp - lpA));
            lpB = flushDenormal (lpB + c1 * (lpA - lpB));
            fbState = flushDenormal (r * (lpA - lpB));
            out[i] = 0.5f * (in[i] + inv * outAp);
        }
    }

    CombSetup cmb;       // the setups of the Comb and phaser models for the parameters last passed to remember ()
    PhaserSetup phs;
    bool cmbValid = false, phsValid = false;

    double sr = 48000.0;
    static constexpr float kAn[6] = { 1.0f, 0.462f, 1.088f, 0.915f, 1.249f, 0.97f };
    float s[6] = {};
    Svf fm[4];
    FormantSetup fmt;    // the setup of the formant model for the parameters last passed to remember ()
    Svf::Coef fmtCf[4];
    DelayLine comb;
    bool combUsed = false;
    float ap[12] = {};
    float fbState = 0.0f, lpA = 0.0f, lpB = 0.0f;
};
} // namespace synth
} // namespace synthyboy
