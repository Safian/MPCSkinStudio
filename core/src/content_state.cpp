// SynthyBoy - core: validation of the `content` section (see content_state.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/content_state.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>

#include "synthyboy/modulation.h"

namespace synthyboy
{
bool operator== (const ContentModRef& a, const ContentModRef& b) noexcept
{
    return a.present == b.present && a.source == b.source && a.amount == b.amount;
}

bool operator== (const ContentPoint& a, const ContentPoint& b) noexcept
{
    return a.x == b.x && a.y == b.y && a.power == b.power && a.modX == b.modX && a.modY == b.modY && a.modCurve == b.modCurve;
}

namespace
{
bool same (const ContentFileRef& a, const ContentFileRef& b) { return a.tie() == b.tie(); }

template <typename T, typename F>
bool sameVector (const std::vector<T>& a, const std::vector<T>& b, F eq)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (! eq (a[i], b[i]))
            return false;
    return true;
}

bool inRange (double v, double lo, double hi) noexcept
{
    return std::isfinite (v) && v >= lo && v <= hi;
}

bool plainString (const std::string& s, size_t maxBytes) noexcept
{
    if (s.size() > maxBytes)
        return false;
    for (const char c : s)
        if (static_cast<unsigned char> (c) < 0x20)
            return false;
    return true;
}

/** A relative path inside a content pack: no drive, no absolute path, no back slash, no ".." segment. */
bool safePath (const std::string& s) noexcept
{
    if (! plainString (s, kMaxContentStringBytes))
        return false;
    if (s.empty())
        return true;
    if (s[0] == '/' || s.find ('\\') != std::string::npos || s.find (':') != std::string::npos)
        return false;
    // Allocation-free segment scan (upholds noexcept).
    size_t pos = 0;
    while (pos <= s.size())
    {
        const size_t next = s.find ('/', pos);
        const size_t len = (next == std::string::npos) ? (s.size() - pos) : (next - pos);
        if (len == 2 && s[pos] == '.' && s[pos + 1] == '.')
            return false;
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    return true;
}

bool sha256Ok (const std::string& s) noexcept
{
    if (s.empty())
        return true;
    if (s.size() != 64)
        return false;
    for (const char c : s)
        if (! ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    return true;
}

bool refOk (const ContentFileRef& r) noexcept
{
    return safePath (r.pack) && safePath (r.file) && sha256Ok (r.sha256) && plainString (r.name, kMaxContentStringBytes);
}

bool knownSource (const std::string& key) noexcept
{
    const ModSourceInfo* table = modSourceTable();
    for (size_t i = 0; i < modSourceCount(); ++i)
        if (key == table[i].key)
            return true;
    return false;
}

bool modOk (const ContentModRef& m) noexcept
{
    return ! m.present || (knownSource (m.source) && inRange (m.amount, -kMaxPointModAmount, kMaxPointModAmount));
}

/** points with ascending x in 0..1, y in [yLo, yHi], |power| <= kMaxPointPower; 0 points (identity) or 2 .. maxPoints. */
bool pointsOk (const std::vector<ContentPoint>& pts, int maxPoints, bool allowMod, bool required) noexcept
{
    if (pts.empty())
        return ! required;
    if (pts.size() < 2 || pts.size() > static_cast<size_t> (maxPoints))
        return false;
    float previousX = 0.0f;
    for (const auto& p : pts)
    {
        if (! inRange (p.x, 0.0, 1.0) || ! inRange (p.y, 0.0, 1.0) || ! inRange (p.power, -kMaxPointPower, kMaxPointPower) || p.x < previousX)
            return false;
        if (! allowMod && (p.modX.present || p.modY.present || p.modCurve.present))
            return false;
        if (! modOk (p.modX) || ! modOk (p.modY) || ! modOk (p.modCurve))
            return false;
        previousX = p.x;
    }
    return true;
}
} // namespace

bool operator== (const StateContent& a, const StateContent& b) noexcept
{
    return sameVector (a.wavetables, b.wavetables, [] (const ContentWavetable& x, const ContentWavetable& y)
                       { return x.osc == y.osc && same (x.ref, y.ref) && x.author == y.author && x.frames == y.frames; })
        && sameVector (a.samples, b.samples, [] (const ContentSample& x, const ContentSample& y)
                       { return x.osc == y.osc && same (x.ref, y.ref) && x.sampleRate == y.sampleRate && x.frames == y.frames
                             && x.channels == y.channels && x.slices == y.slices && x.origin == y.origin; })
        && sameVector (a.lfoShapes, b.lfoShapes, [] (const ContentLfoShape& x, const ContentLfoShape& y)
                       { return x.lfo == y.lfo && x.name == y.name && x.smooth == y.smooth && x.loopPoint == y.loopPoint && x.gridX == y.gridX && x.gridY == y.gridY
                                && x.linkCycleEnds == y.linkCycleEnds && x.linkLoopEnds == y.linkLoopEnds
                                && x.envelopeEndPhase == y.envelopeEndPhase
                             && sameVector (x.points, y.points, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; }); })
        && sameVector (a.velocityCurve, b.velocityCurve, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; })
        && sameVector (a.noteCurve, b.noteCurve, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; })
        && sameVector (a.shaperA, b.shaperA, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; })
        && sameVector (a.shaperB, b.shaperB, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; })
        && a.tuning.present == b.tuning.present && a.tuning.scl == b.tuning.scl && a.tuning.hasKbm == b.tuning.hasKbm && a.tuning.kbm == b.tuning.kbm
        && sameVector (a.impulses, b.impulses, [] (const ContentFileRef& x, const ContentFileRef& y) { return same (x, y); })
        && sameVector (a.filterCurves, b.filterCurves, [] (const ContentFilterCurve& x, const ContentFilterCurve& y)
                       { return x.filter == y.filter
                             && sameVector (x.points, y.points, [] (const ContentFilterCurvePoint& p, const ContentFilterCurvePoint& q)
                                            { return p.x == q.x && p.y == q.y; }); })
        && sameVector (a.remaps, b.remaps, [] (const ContentRemap& x, const ContentRemap& y)
                       { return x.osc == y.osc && x.slot == y.slot && x.name == y.name
                             && sameVector (x.points, y.points, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; }); })
        && sameVector (a.spectralFilters, b.spectralFilters, [] (const ContentRemap& x, const ContentRemap& y)
                       { return x.osc == y.osc && x.slot == y.slot && x.name == y.name
                             && sameVector (x.points, y.points, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; }); })
        && sameVector (a.instruments, b.instruments, [] (const ContentInstrument& x, const ContentInstrument& y) { return x.osc == y.osc && same (x.ref, y.ref) && x.zones == y.zones && x.origin == y.origin; })
        && sameVector (a.modCurves, b.modCurves, [] (const ContentModCurve& x, const ContentModCurve& y)
                       { return x.slot == y.slot && x.auxPoints == y.auxPoints
                             && sameVector (x.points, y.points, [] (const ContentPoint& p, const ContentPoint& q) { return p == q; }); })
        && a.externalTargets == b.externalTargets
        && std::equal (std::begin (a.macroNames), std::end (a.macroNames), std::begin (b.macroNames))
        && a.arp.enabled == b.arp.enabled && a.arp.mode == b.arp.mode && a.arp.beatSync == b.arp.beatSync && a.arp.dotted == b.arp.dotted
        && a.arp.rate == b.arp.rate && a.arp.gatePercent == b.arp.gatePercent && a.arp.transposeRange == b.arp.transposeRange
        && a.arp.transposeShift == b.arp.transposeShift && a.arp.transpose == b.arp.transpose && a.arp.keyZoneMin == b.arp.keyZoneMin
        && a.arp.keyZoneMax == b.arp.keyZoneMax && a.arp.chancePercent == b.arp.chancePercent && a.arp.wrapRange == b.arp.wrapRange
        && a.arp.wrapTranspose == b.arp.wrapTranspose && a.arp.wrapPhantom == b.arp.wrapPhantom && a.arp.wrapPhantomNote == b.arp.wrapPhantomNote
        && a.arp.stepChord == b.arp.stepChord && a.arp.regionEndBeats == b.arp.regionEndBeats
        && sameVector (a.arp.pattern, b.arp.pattern, [] (const ContentClipNote& x, const ContentClipNote& y)
                       { return x.beat == y.beat && x.length == y.length && x.velocity == y.velocity && x.note == y.note; })
        && a.clip.enabled == b.clip.enabled && a.clip.playbackMode == b.clip.playbackMode && a.clip.spanMode == b.clip.spanMode
        && a.clip.root == b.clip.root && a.clip.transpose == b.clip.transpose && a.clip.beatSync == b.clip.beatSync
        && a.clip.rate == b.clip.rate && a.clip.noteGate == b.clip.noteGate && a.clip.regionEndBeats == b.clip.regionEndBeats
        && sameVector (a.clip.notes, b.clip.notes, [] (const ContentClipNote& x, const ContentClipNote& y)
                       { return x.beat == y.beat && x.length == y.length && x.velocity == y.velocity && x.note == y.note; });
}

bool validateContent (const StateContent& c) noexcept
{
    auto markBit = [] (uint64_t& mask, int bit) noexcept -> bool
    {
        const uint64_t m = 1ull << bit;
        if ((mask & m) != 0u)
            return false;
        mask |= m;
        return true;
    };

    uint64_t externalMask = 0;
    if (c.externalTargets.size() > 64) return false;
    for (const auto& t : c.externalTargets)
        if (!t.valid() || !markBit (externalMask, t.slot)) return false;

    if (c.wavetables.size() > static_cast<size_t> (kMaxContentWavetables))
        return false;
    uint64_t oscMask = 0;
    for (const auto& w : c.wavetables)
        if (w.osc < 1 || w.osc > 4 || ! markBit (oscMask, w.osc - 1) || ! refOk (w.ref) || ! plainString (w.author, kMaxContentStringBytes)
            || w.frames < 0 || w.frames > 4096)
            return false;

    if (c.samples.size() > static_cast<size_t> (kMaxContentSamples))
        return false;
    oscMask = 0;
    for (const auto& s : c.samples)
    {
        if (s.osc < 1 || s.osc > kNoiseSampleOsc || ! markBit (oscMask, s.osc - 1) || ! refOk (s.ref) || s.sampleRate < 0 || s.sampleRate > 768000
            || s.frames < 0 || s.frames > (1 << 30) || s.channels < 0 || s.channels > 2 || s.slices.size() > static_cast<size_t> (kMaxSampleSlices)
            || ! plainString (s.origin, kMaxContentStringBytes))
            return false;
        float previous = 0.0f;
        for (const float v : s.slices)
        {
            if (! inRange (v, 0.0, 1.0) || v < previous)
                return false;
            previous = v;
        }
    }

    if (c.lfoShapes.size() > static_cast<size_t> (kMaxContentLfoShapes))
        return false;
    uint64_t lfoMask = 0;
    for (const auto& l : c.lfoShapes)
        if (l.lfo < 1 || l.lfo > kMaxContentLfoShapes || ! markBit (lfoMask, l.lfo - 1) || ! plainString (l.name, kMaxContentStringBytes)
            || ! pointsOk (l.points, kMaxLfoShapePoints, true, true) || l.loopPoint < -1 || l.loopPoint >= static_cast<int> (l.points.size())
            || ! std::isfinite (l.envelopeEndPhase) || l.envelopeEndPhase < 0.0f || l.envelopeEndPhase > 1.0f
            || (l.gridX != 0 && (l.gridX < kMinLfoGrid || l.gridX > kMaxLfoGrid)) || (l.gridY != 0 && (l.gridY < kMinLfoGrid || l.gridY > kMaxLfoGrid)))
            return false;

    if (! pointsOk (c.velocityCurve, kMaxCurvePoints, false, false) || ! pointsOk (c.noteCurve, kMaxCurvePoints, false, false)
        || ! pointsOk (c.shaperA, kMaxCurvePoints, false, false) || ! pointsOk (c.shaperB, kMaxCurvePoints, false, false))
        return false;

    if (c.tuning.present)
    {
        const auto text = [] (const std::string& s, size_t maxBytes) noexcept
        {
            if (s.size() > maxBytes)
                return false;
            for (const char ch : s)
            {
                const auto u = static_cast<unsigned char> (ch);
                if (u < 0x20 && ch != '\n' && ch != '\r' && ch != '\t')
                    return false;
            }
            return true;
        };
        if (! text (c.tuning.scl, kMaxTuningSclBytes) || ! text (c.tuning.kbm, kMaxTuningKbmBytes) || (! c.tuning.hasKbm && ! c.tuning.kbm.empty()))
            return false;
    }
    else if (c.tuning.hasKbm || ! c.tuning.scl.empty() || ! c.tuning.kbm.empty())
    {
        return false;
    }

    if (c.impulses.size() > static_cast<size_t> (kMaxContentImpulses))
        return false;
    for (const auto& r : c.impulses)
        if (! refOk (r))
            return false;

    if (c.filterCurves.size() > static_cast<size_t> (kMaxContentFilterCurves))
        return false;
    uint64_t filterMask = 0;
    for (const auto& f : c.filterCurves)
    {
        const int fBit = (f.filter == "filter1") ? 0 : (f.filter == "filter2") ? 1 : (f.filter == "fxfilter") ? 2 : -1;
        if (fBit < 0 || ! markBit (filterMask, fBit) || f.points.size() < 2
            || f.points.size() > static_cast<size_t> (kMaxFilterCurvePoints))
            return false;
        float previous = 0.0f;
        for (const auto& p : f.points)
        {
            if (! inRange (p.x, 0.0, 1.0) || ! inRange (p.y, -60.0, 60.0) || p.x < previous)
                return false;
            previous = p.x;
        }
    }

    if (c.remaps.size() > static_cast<size_t> (kMaxContentRemaps))
        return false;
    uint64_t remapMask = 0;
    for (const auto& r : c.remaps)
        if (r.osc < 1 || r.osc > 4 || r.slot < 1 || r.slot > kNumRemapSlots || ! markBit (remapMask, (r.osc - 1) * kNumRemapSlots + (r.slot - 1))
            || ! plainString (r.name, kMaxContentStringBytes) || ! pointsOk (r.points, kMaxRemapPoints, false, true))
            return false;

    if (c.spectralFilters.size() > static_cast<size_t> (kMaxContentSpectralFilters))
        return false;
    uint64_t spectralMask = 0;
    for (const auto& r : c.spectralFilters)
        if (r.osc < 1 || r.osc > 4 || r.slot != 1 || ! markBit (spectralMask, r.osc - 1) || ! plainString (r.name, kMaxContentStringBytes)
            || ! pointsOk (r.points, kMaxRemapPoints, false, true))
            return false;

    if (c.instruments.size() > static_cast<size_t> (kMaxContentInstruments))
        return false;
    uint64_t instrumentMask = 0;
    for (const auto& in : c.instruments)
        if (in.osc < 1 || in.osc > 4 || ! markBit (instrumentMask, in.osc - 1) || ! refOk (in.ref) || in.zones < 0 || in.zones > kMaxContentInstrumentZones || ! plainString (in.origin, kMaxContentStringBytes))
            return false;

    if (c.modCurves.size() > static_cast<size_t> (kMaxContentModCurves))
        return false;
    uint64_t modCurveMask = 0;
    for (const auto& mc : c.modCurves)
        if (mc.slot < 1 || mc.slot > kMaxContentModCurves || ! markBit (modCurveMask, mc.slot - 1)
            || (mc.points.empty() && mc.auxPoints.empty()) || ! pointsOk (mc.points, kMaxModCurvePoints, false, false)
            || ! pointsOk (mc.auxPoints, kMaxModCurvePoints, false, false))
            return false;

    const auto clipNotesOk = [] (const std::vector<ContentClipNote>& notes, int maxCount, int minNote, int maxNote) noexcept
    {
        if (notes.size() > static_cast<size_t> (maxCount))
            return false;
        for (const auto& n : notes)
            if (! inRange (n.beat, 0.0, 1024.0) || ! inRange (n.length, 1e-4, 1024.0)
                || ! inRange (n.velocity, 0.0, 1.0) || n.note < minNote || n.note > maxNote)
                return false;
        return true;
    };
    const auto& a = c.arp;
    if (a.mode < 0 || a.mode > static_cast<int> (ContentArpMode::pattern)
        || ! inRange (a.rate, 0.0, 1.0) || ! inRange (a.gatePercent, 0.0, 400.0)
        || a.transposeRange < 0 || a.transposeRange > 8 || a.transposeShift < -48 || a.transposeShift > 48
        || a.transpose < -48 || a.transpose > 48 || a.keyZoneMin < 0 || a.keyZoneMin > 127
        || a.keyZoneMax < 0 || a.keyZoneMax > 127 || a.keyZoneMin > a.keyZoneMax
        || ! inRange (a.chancePercent, 0.0, 100.0) || a.wrapRange < 0 || a.wrapRange > 48
        || a.wrapTranspose < -48 || a.wrapTranspose > 48 || a.wrapPhantomNote < 0 || a.wrapPhantomNote > 127
        || ! inRange (a.regionEndBeats, 0.0, 1024.0)
        || ! clipNotesOk (a.pattern, kMaxArpPatternNotes, -128, 127))
        return false;

    const auto& cl = c.clip;
    if (cl.playbackMode < 0 || cl.playbackMode > static_cast<int> (ContentClipPlayback::loop)
        || cl.spanMode < 0 || cl.spanMode > static_cast<int> (ContentClipSpan::offset)
        || cl.root < 0 || cl.root > 127 || cl.transpose < -48 || cl.transpose > 48
        || ! inRange (cl.rate, 0.0, 1.0) || ! inRange (cl.regionEndBeats, 0.0, 1024.0)
        || ! clipNotesOk (cl.notes, kMaxClipContentNotes, 0, 127))
        return false;

    return true;
}

std::string defaultMacroName (int index)
{
    return index >= 0 && index < kNumMacros ? "Macro " + std::to_string (index + 1) : std::string();
}

namespace
{
/** One UTF-8 sequence at s[i]: its code point and length, or length 0 when it is not valid (stray continuation byte, truncated, overlong, a surrogate half, beyond U+10FFFF). */
int decodeUtf8 (const std::string& s, size_t i, unsigned& cp) noexcept
{
    const auto at = [&] (size_t k) { return static_cast<unsigned char> (s[k]); };
    const unsigned c = at (i);
    if (c < 0x80u)
    {
        cp = c;
        return 1;
    }
    int len = 0;
    unsigned minimum = 0;
    if (c >= 0xc2u && c <= 0xdfu) { len = 2; cp = c & 0x1fu; minimum = 0x80u; }
    else if (c >= 0xe0u && c <= 0xefu) { len = 3; cp = c & 0x0fu; minimum = 0x800u; }
    else if (c >= 0xf0u && c <= 0xf4u) { len = 4; cp = c & 0x07u; minimum = 0x10000u; }
    else return 0;
    if (i + static_cast<size_t> (len) > s.size())
        return 0;
    for (int k = 1; k < len; ++k)
    {
        const unsigned b = at (i + static_cast<size_t> (k));
        if ((b & 0xc0u) != 0x80u)
            return 0;
        cp = (cp << 6) | (b & 0x3fu);
    }
    if (cp < minimum || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu))
        return 0;
    return len;
}

bool isBlankLike (unsigned cp) noexcept
{
    return cp < 0x20u || (cp >= 0x7fu && cp <= 0x9fu) || (cp >= 0x200bu && cp <= 0x200fu) || (cp >= 0x2028u && cp <= 0x202eu)
        || (cp >= 0x2060u && cp <= 0x2064u) || (cp >= 0x2066u && cp <= 0x2069u) || cp == 0xfeffu || cp == 0xa0u || cp == 0x3000u;
}
} // namespace

std::string sanitizeMacroName (const std::string& text, int index)
{
    std::string out;
    int chars = 0;
    bool pendingSpace = false;
    for (size_t i = 0; i < text.size();)
    {
        unsigned cp = 0;
        const int len = decodeUtf8 (text, i, cp);
        if (len == 0)
        {
            ++i;   // an invalid byte is dropped
            continue;
        }
        const size_t at = i;
        i += static_cast<size_t> (len);
        if (cp == 0x20u || isBlankLike (cp))
        {
            pendingSpace = ! out.empty();   // leading blanks go, a run of blanks is one space
            continue;
        }
        if (chars >= kMaxMacroNameChars)
            break;
        if (pendingSpace)
        {
            if (chars + 1 >= kMaxMacroNameChars)
                break;   // the space would be the last character: it would be trimmed again
            out += ' ';
            ++chars;
            pendingSpace = false;
        }
        out.append (text, at, static_cast<size_t> (len));
        ++chars;
    }
    return out == defaultMacroName (index) ? std::string() : out;
}

std::string macroDisplayName (const StateContent& content, int index)
{
    if (index < 0 || index >= kNumMacros)
        return std::string();
    return content.macroNames[index].empty() ? defaultMacroName (index) : content.macroNames[index];
}
} // namespace synthyboy
