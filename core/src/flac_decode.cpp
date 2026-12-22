// SynthyBoy - core: shared RFC 9639 FLAC decoder.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Decodes FLAC after RFC 9639: STREAMINFO, constant / verbatim / fixed / LPC subframes, Rice residuals,
// the three stereo decorrelation modes, wasted bits. CRCs are skipped (frames are decoded directly).
#include "synthyboy/flac_decode.h"
#include "synthyboy/wav_header.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace synthyboy
{
namespace
{
inline int countLeadingZeros64 (uint64_t x) noexcept
{
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_clzll (x);
#else
    int n = 0;
    while ((x & (1ull << 63)) == 0) { x <<= 1; ++n; }
    return n;
#endif
}

/** Buffered 64-bit MSB-first bit reader (bit-identical to a 1-bit-at-a-time reader, ~10x faster on Rice residuals). */
struct Bits
{
    const uint8_t* p;
    size_t n;
    size_t bytePos = 0;
    uint64_t cache = 0;
    int avail = 0; // valid bits at the MSB end of `cache`; all lower (64 - avail) bits are always 0
    bool bad = false;

    Bits (const uint8_t* d, size_t size) noexcept : p (d), n (size) {}

    inline void refill() noexcept
    {
        while (avail <= 56 && bytePos < n)
        {
            cache |= static_cast<uint64_t> (p[bytePos++]) << (56 - avail);
            avail += 8;
        }
    }

    inline uint32_t bit() noexcept
    {
        if (avail == 0)
        {
            refill();
            if (avail == 0) { bad = true; return 0; }
        }
        const uint32_t v = static_cast<uint32_t> (cache >> 63);
        cache <<= 1;
        --avail;
        return v;
    }

    inline uint64_t bits (int count) noexcept
    {
        if (count <= 0) return 0;
        if (avail < count)
            refill();
        if (avail < count)
        {
            bad = true;
            avail = 0;
            cache = 0;
            return 0;
        }
        const uint64_t v = cache >> (64 - count);
        cache <<= count;
        avail -= count;
        return v;
    }

    inline int64_t sbits (int count) noexcept
    {
        if (count <= 0) return 0;
        const uint64_t v = bits (count);
        const uint64_t sign = 1ull << (count - 1);
        return static_cast<int64_t> (v ^ sign) - static_cast<int64_t> (sign);
    }

    inline void align() noexcept
    {
        const int rem = avail & 7;
        if (rem != 0)
        {
            cache <<= rem;
            avail -= rem;
        }
    }

    inline size_t bytesConsumed() const noexcept
    {
        return bytePos - static_cast<size_t> (avail >> 3);
    }

    inline uint32_t unary() noexcept // zeros before the first one
    {
        uint32_t q = 0;
        for (;;)
        {
            if (avail < 32)
                refill();
            if (avail == 0)
            {
                bad = true;
                return q;
            }
            if (cache != 0)
            {
                const int lz = countLeadingZeros64 (cache);
                q += static_cast<uint32_t> (lz);
                const int drop = lz + 1;
                cache = (drop >= 64) ? 0ull : (cache << drop);
                avail -= drop;
                if (q > (1u << 24))
                    bad = true;
                return q;
            }
            q += static_cast<uint32_t> (avail);
            avail = 0;
            if (q > (1u << 24))
            {
                bad = true;
                return q;
            }
        }
    }
};

bool readResidual (Bits& br, int blockSize, int order, std::vector<int64_t>& res)
{
    const int method = static_cast<int> (br.bits (2));
    if (method > 1) return false;
    const int partOrder = static_cast<int> (br.bits (4));
    const int partitions = 1 << partOrder;
    if ((blockSize >> partOrder) < order || (blockSize & (partitions - 1)) != 0) return false;
    res.resize (static_cast<size_t> (blockSize - order));
    int64_t* dst = res.data();
    size_t at = 0;
    for (int part = 0; part < partitions; ++part)
    {
        const int param = static_cast<int> (br.bits (method == 0 ? 4 : 5));
        const int escape = method == 0 ? 15 : 31;
        const int count = (blockSize >> partOrder) - (part == 0 ? order : 0);
        if (count < 0) return false;
        if (param == escape)
        {
            const int raw = static_cast<int> (br.bits (5));
            for (int i = 0; i < count; ++i) dst[at++] = br.sbits (raw);
        }
        else if (param == 0)
        {
            for (int i = 0; i < count; ++i)
            {
                const uint64_t v = br.unary();
                dst[at++] = static_cast<int64_t> (v >> 1) ^ -static_cast<int64_t> (v & 1);
            }
        }
        else
        {
            for (int i = 0; i < count; ++i)
            {
                const uint64_t q = br.unary();
                const uint64_t v = (q << param) | br.bits (param);
                dst[at++] = static_cast<int64_t> (v >> 1) ^ -static_cast<int64_t> (v & 1);
            }
        }
        if (br.bad) return false;
    }
    return true;
}

bool readSubframe (Bits& br, int blockSize, int bps, std::vector<int64_t>& out, std::vector<int64_t>& resScratch)
{
    if (br.bit() != 0) return false;
    const int type = static_cast<int> (br.bits (6));
    int wasted = 0;
    if (br.bit())
    {
        wasted = 1;
        while (br.bit() == 0 && ! br.bad)
            if (++wasted > 32) return false;
    }
    const int sb = bps - wasted;
    if (sb <= 0 || sb > 33) return false;
    out.resize (static_cast<size_t> (blockSize));
    int64_t* const o = out.data();
    if (type == 0)
    {
        const int64_t v = br.sbits (sb);
        std::fill (o, o + blockSize, v);
    }
    else if (type == 1)
    {
        for (int i = 0; i < blockSize; ++i) o[i] = br.sbits (sb);
    }
    else if (type >= 8 && type <= 12)
    {
        const int order = type - 8;
        if (order > blockSize) return false;
        for (int i = 0; i < order; ++i) o[i] = br.sbits (sb);
        if (! readResidual (br, blockSize, order, resScratch)) return false;
        const int64_t* const r = resScratch.data();
        // Unsigned wrapping addition prevents signed-overflow UB on corrupt streams while remaining identical on valid FLAC.
        switch (order)
        {
            case 0:
                std::memcpy (o, r, static_cast<size_t> (blockSize) * sizeof (int64_t));
                break;
            case 1:
                for (int i = 1; i < blockSize; ++i)
                    o[i] = static_cast<int64_t> (static_cast<uint64_t> (o[i - 1]) + static_cast<uint64_t> (r[i - 1]));
                break;
            case 2:
                for (int i = 2; i < blockSize; ++i)
                    o[i] = static_cast<int64_t> (2ull * static_cast<uint64_t> (o[i - 1]) - static_cast<uint64_t> (o[i - 2]) + static_cast<uint64_t> (r[i - 2]));
                break;
            case 3:
                for (int i = 3; i < blockSize; ++i)
                    o[i] = static_cast<int64_t> (3ull * static_cast<uint64_t> (o[i - 1]) - 3ull * static_cast<uint64_t> (o[i - 2]) + static_cast<uint64_t> (o[i - 3]) + static_cast<uint64_t> (r[i - 3]));
                break;
            default:
                for (int i = 4; i < blockSize; ++i)
                    o[i] = static_cast<int64_t> (4ull * static_cast<uint64_t> (o[i - 1]) - 6ull * static_cast<uint64_t> (o[i - 2]) + 4ull * static_cast<uint64_t> (o[i - 3]) - static_cast<uint64_t> (o[i - 4]) + static_cast<uint64_t> (r[i - 4]));
                break;
        }
    }
    else if (type >= 32)
    {
        const int order = type - 31;
        if (order > blockSize) return false;
        for (int i = 0; i < order; ++i) o[i] = br.sbits (sb);
        const int precision = static_cast<int> (br.bits (4)) + 1;
        if (precision == 16) return false;
        const int shift = static_cast<int> (br.sbits (5));
        if (shift < 0) return false;
        uint64_t coef[32];
        for (int i = 0; i < order; ++i) coef[i] = static_cast<uint64_t> (br.sbits (precision));
        if (! readResidual (br, blockSize, order, resScratch)) return false;
        const int64_t* const r = resScratch.data();
        for (int i = order; i < blockSize; ++i)
        {
            uint64_t sum = 0;
            for (int j = 0; j < order; ++j) sum += coef[j] * static_cast<uint64_t> (o[i - 1 - j]);
            o[i] = static_cast<int64_t> (static_cast<uint64_t> (static_cast<int64_t> (sum) >> shift) + static_cast<uint64_t> (r[i - order]));
        }
    }
    else
        return false;
    if (wasted)
        for (int i = 0; i < blockSize; ++i) o[i] = static_cast<int64_t> (static_cast<uint64_t> (o[i]) << wasted);
    return ! br.bad;
}
} // namespace

namespace
{
/** The metadata blocks: the STREAMINFO values, and `pos` = the first byte after the last block (the first frame). False when the blocks are cut short or
    STREAMINFO is missing or out of range. Reads no audio. */
bool readStreamInfo (const uint8_t* d, size_t size, int& infoRate, int& infoCh, int& infoBps, uint64_t& infoTotalSamples, size_t& pos) noexcept
{
    if (d == nullptr || size < 42 || std::memcmp (d, "fLaC", 4) != 0) return false;
    pos = 4;
    infoRate = infoCh = infoBps = 0;
    infoTotalSamples = 0;
    bool last = false;
    while (! last)
    {
        if (size - pos < 4) return false;
        last = (d[pos] & 0x80) != 0;
        const int type = d[pos] & 0x7F;
        const size_t len = (static_cast<size_t> (d[pos + 1]) << 16) | (static_cast<size_t> (d[pos + 2]) << 8) | d[pos + 3];
        pos += 4;
        if (size - pos < len) return false;
        if (type == 0 && len >= 18)
        {
            const uint8_t* s = d + pos;
            infoRate = (s[10] << 12) | (s[11] << 4) | (s[12] >> 4);
            infoCh = ((s[12] >> 1) & 7) + 1;
            infoBps = (((s[12] & 1) << 4) | (s[13] >> 4)) + 1;
            infoTotalSamples = (static_cast<uint64_t> (s[13] & 0x0F) << 32)
                             | (static_cast<uint64_t> (s[14]) << 24)
                             | (static_cast<uint64_t> (s[15]) << 16)
                             | (static_cast<uint64_t> (s[16]) << 8)
                             | static_cast<uint64_t> (s[17]);
        }
        pos += len;
    }
    return infoRate > 0 && infoCh > 0 && infoCh <= 8 && infoBps >= 4 && infoBps <= 32;
}
} // namespace

namespace
{
/** Decodes the frames of a stream and hands every decoded block to `emit (channels, blockSize)` (one int64_t array per channel, valid during the call), so a caller
    stores the samples in the width it needs and no whole-stream buffer of wide samples exists. `reserve (frames)` is called once, before the first block, when the
    header states the length. May throw what the callbacks throw (std::bad_alloc); false = not a stream this decoder takes. */
template <typename Reserve, typename Emit>
bool decodeFlacFrames (const uint8_t* d, size_t size, size_t maxFrames, FlacInfo& info, Reserve&& reserve, Emit&& emit)
{
    {
        info = FlacInfo {};
        size_t pos = 0;
        int infoRate = 0, infoCh = 0, infoBps = 0;
        uint64_t infoTotalSamples = 0;
        if (! readStreamInfo (d, size, infoRate, infoCh, infoBps, infoTotalSamples, pos)) return false;
        if (infoTotalSamples > 0 && infoTotalSamples > maxFrames) return false;
        info.sampleRate = infoRate;
        info.channels = infoCh;
        info.bitsPerSample = infoBps;
        if (infoTotalSamples > 0)
        {
            // Cap upfront reserve against input size so a tiny corrupt STREAMINFO cannot trigger multi-GB OOM.
            const size_t reserveFrames = static_cast<size_t> (std::min<uint64_t> (infoTotalSamples, std::max<uint64_t> (static_cast<uint64_t> (size) * 8ull, 65536ull)));
            reserve (reserveFrames);
        }
        std::vector<std::vector<int64_t>> ch (static_cast<size_t> (infoCh));
        std::vector<int64_t> resScratch;
        size_t frames = 0;
        while (pos < size)
        {
            if (size - pos < 7) return false;
            Bits br (d + pos, size - pos);
            if (br.bits (15) != 0x7FFC) return false; // 14-bit sync 0x3FFE + reserved 0 bit (RFC 9639)
            br.bit();
            const int bsCode = static_cast<int> (br.bits (4)), rateCode = static_cast<int> (br.bits (4));
            const int chCode = static_cast<int> (br.bits (4)), sizeCode = static_cast<int> (br.bits (3));
            br.bit();
            if (rateCode == 15) return false;
            const uint32_t first = static_cast<uint32_t> (br.bits (8));
            const int extra = first < 0x80 ? 0 : first < 0xC0 ? -1 : first < 0xE0 ? 1 : first < 0xF0 ? 2 : first < 0xF8 ? 3 : first < 0xFC ? 4 : first < 0xFE ? 5 : 6;
            if (extra < 0) return false;
            for (int i = 0; i < extra; ++i) br.bits (8);
            int blockSize = bsCode == 1 ? 192 : (bsCode >= 2 && bsCode <= 5) ? 576 << (bsCode - 2) : (bsCode >= 8) ? 256 << (bsCode - 8) : 0;
            if (bsCode == 6) blockSize = static_cast<int> (br.bits (8)) + 1;
            else if (bsCode == 7) blockSize = static_cast<int> (br.bits (16)) + 1;
            if (rateCode == 12) br.bits (8);
            else if (rateCode == 13 || rateCode == 14) br.bits (16);
            br.bits (8); // CRC-8
            if (blockSize <= 0 || br.bad) return false;
            int bps = infoBps;
            if (sizeCode == 3) return false;
            switch (sizeCode) { case 1: bps = 8; break; case 2: bps = 12; break; case 4: bps = 16; break; case 5: bps = 20; break; case 6: bps = 24; break; case 7: bps = 32; break; default: break; }
            const int nch = chCode < 8 ? chCode + 1 : 2;
            if (chCode > 10 || nch != infoCh) return false;
            if (frames + static_cast<size_t> (blockSize) > maxFrames) return false;
            for (int c = 0; c < nch; ++c)
            {
                int sb = bps;
                if ((chCode == 8 && c == 1) || (chCode == 9 && c == 0) || (chCode == 10 && c == 1)) sb = bps + 1;
                if (! readSubframe (br, blockSize, sb, ch[static_cast<size_t> (c)], resScratch)) return false;
            }
            br.align();
            br.bits (16); // CRC-16
            if (br.bad) return false;
            if (chCode == 8)
            {
                int64_t* const c0 = ch[0].data(), * const c1 = ch[1].data();
                for (int i = 0; i < blockSize; ++i) c1[i] = static_cast<int64_t> (static_cast<uint64_t> (c0[i]) - static_cast<uint64_t> (c1[i]));
            }
            else if (chCode == 9)
            {
                int64_t* const c0 = ch[0].data(), * const c1 = ch[1].data();
                for (int i = 0; i < blockSize; ++i) c0[i] = static_cast<int64_t> (static_cast<uint64_t> (c0[i]) + static_cast<uint64_t> (c1[i]));
            }
            else if (chCode == 10)
            {
                int64_t* const c0 = ch[0].data(), * const c1 = ch[1].data();
                for (int i = 0; i < blockSize; ++i)
                {
                    const uint64_t side = static_cast<uint64_t> (c1[i]);
                    const uint64_t mid = (static_cast<uint64_t> (c0[i]) << 1) | (side & 1ull);
                    c0[i] = static_cast<int64_t> (mid + side) >> 1;
                    c1[i] = static_cast<int64_t> (mid - side) >> 1;
                }
            }
            emit (ch, blockSize);
            frames += static_cast<size_t> (blockSize);
            const size_t consumed = br.bytesConsumed();
            if (consumed == 0) return false;
            pos += consumed;
        }
        return frames != 0 && (infoTotalSamples == 0 || frames == infoTotalSamples);
    }
}
} // namespace

bool decodeFlacFloat (const uint8_t* data, size_t size, size_t maxFrames, FlacInfo& info, std::vector<float>& interleaved) noexcept
{
    try
    {
        interleaved.clear();
        double scale = 0.0;
        const bool ok = decodeFlacFrames (data, size, maxFrames, info,
            [&] (size_t frames) { interleaved.reserve (frames * static_cast<size_t> (info.channels)); },
            [&] (const std::vector<std::vector<int64_t>>& ch, int blockSize)
            {
                if (scale == 0.0)
                    scale = 1.0 / std::ldexp (1.0, info.bitsPerSample - 1);
                const size_t nch = ch.size();
                const size_t base = interleaved.size();
                interleaved.resize (base + static_cast<size_t> (blockSize) * nch);
                float* const dst = interleaved.data() + base;
                for (size_t c = 0; c < nch; ++c)
                {
                    const int64_t* const src = ch[c].data();
                    for (int i = 0; i < blockSize; ++i)
                        dst[static_cast<size_t> (i) * nch + c] = static_cast<float> (static_cast<double> (src[i]) * scale);
                }
            });
        if (! ok)
        {
            info = FlacInfo {};
            interleaved.clear();
        }
        return ok;
    }
    catch (...)
    {
        info = FlacInfo {};
        interleaved.clear();
        return false;
    }
}

bool flacToCanonicalWav (const uint8_t* data, size_t size, size_t maxFrames, std::vector<uint8_t>& wavOut) noexcept
{
    try
    {
        wavOut.clear();
        FlacInfo info;
        // the header says whether this can become a 16-bit mono WAV: nothing is decoded for a stream that cannot
        {
            size_t pos = 0;
            int rate = 0, channels = 0, bits = 0;
            uint64_t total = 0;
            if (! readStreamInfo (data, size, rate, channels, bits, total, pos) || channels != 1 || bits != 16)
                return false;
        }
        // the 16-bit samples are written behind the 44 header bytes block by block: the only whole-stream buffer is the WAV itself
        wavOut.assign (44u, 0);
        const bool ok = decodeFlacFrames (data, size, maxFrames, info,
            [&] (size_t frames) { wavOut.reserve (44u + frames * 2u); },
            [&] (const std::vector<std::vector<int64_t>>& ch, int blockSize)
            {
                const size_t base = wavOut.size();
                wavOut.resize (base + static_cast<size_t> (blockSize) * 2u);
                uint8_t* const dst = wavOut.data() + base;
                const int64_t* const src = ch[0].data();
                for (int i = 0; i < blockSize; ++i)
                {
                    const uint16_t u = static_cast<uint16_t> (static_cast<int16_t> (std::clamp<int64_t> (src[i], -32768, 32767)));
                    dst[i * 2] = static_cast<uint8_t> (u);
                    dst[i * 2 + 1] = static_cast<uint8_t> (u >> 8);
                }
            });
        const size_t dataBytes = wavOut.size() - 44u;
        if (! ok || info.channels != 1 || info.bitsPerSample != 16 || info.sampleRate <= 0 || dataBytes == 0 || dataBytes > 0xFFFFFF00u - 44u)
        {
            wavOut.clear();
            return false;
        }
        const uint32_t dataSize = static_cast<uint32_t> (dataBytes);
        wavheader::putRiffFmt (wavOut.data(), 36u + dataSize, 1u, static_cast<uint32_t> (info.sampleRate), 16u);   // 16 bit mono PCM
        wavheader::putChunkHead (wavOut.data() + wavheader::kRiffFmtBytes, "data", dataSize);
        return true;
    }
    catch (...)
    {
        wavOut.clear();
        return false;
    }
}
} // namespace synthyboy
