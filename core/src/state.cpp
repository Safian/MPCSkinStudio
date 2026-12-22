// SynthyBoy - core: versioned state (deterministic JSON text) with a bounded hand-written parser.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/state.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>

#include "json_string.h"
#include "number.h"

namespace synthyboy
{
namespace
{
constexpr const char* kFormatName = "synthyboy-state";
constexpr int kMaxDepth = 8;
constexpr size_t kMaxKeyChars = 63;

/** What the parser collected; indexed like paramTable(). */
struct Parsed
{
    double value[kMaxParams] = {};
    bool has[kMaxParams] = {};
    int version = 0;
    unsigned mixerMute = 0; // the "mixer" block (absent: 0), already masked to the strips
    unsigned mixerSolo = 0;

    /** The content section: its status, and its data when the caller asked for it (loadStateWithContent). */
    ContentStatus contentStatus = ContentStatus::absent;
    StateContent content;
};

class Parser
{
public:
    Parser (const char* b, const char* e, bool takeContent = false) noexcept : p (b), end (e), wantContent (takeContent) {}

    /** `objectOnly`: the document is the object the text begins with; the parse ends at its closing brace (position ()) and what follows it is not read. */
    bool parseDocument (Parsed& out, bool& formatOk, bool& versionSeen, bool objectOnly = false) noexcept
    {
        if (end - p >= 3 && static_cast<unsigned char> (p[0]) == 0xef && static_cast<unsigned char> (p[1]) == 0xbb
            && static_cast<unsigned char> (p[2]) == 0xbf)
            p += 3; // UTF-8 byte order mark

        skipWs();
        if (! consume ('{'))
            return false;

        skipWs();
        if (! consume ('}'))
        {
            for (;;)
            {
                char key[kMaxKeyChars + 1];
                bool truncated = false;
                skipWs();
                if (! parseString (key, sizeof key, truncated))
                    return false;
                skipWs();
                if (! consume (':'))
                    return false;
                skipWs();

                if (! truncated && std::strcmp (key, "format") == 0)
                {
                    char text[32];
                    bool tooLong = false;
                    if (p < end && *p == '"')
                    {
                        if (! parseString (text, sizeof text, tooLong))
                            return false;
                        formatOk = ! tooLong && std::strcmp (text, kFormatName) == 0;
                    }
                    else
                    {
                        formatOk = false;
                        if (! skipValue (1))
                            return false;
                    }
                }
                else if (! truncated && std::strcmp (key, "version") == 0)
                {
                    double v = 0.0;
                    if (! parseNumber (v) || v != std::floor (v) || v < 1.0 || v > 1.0e9)
                        return false;
                    out.version = static_cast<int> (v);
                    versionSeen = true;
                }
                else if (! truncated && std::strcmp (key, "params") == 0 && p < end && *p == '{')
                {
                    if (! parseParams (out))
                        return false;
                }
                else if (! truncated && std::strcmp (key, "mixer") == 0 && p < end && *p == '{')
                {
                    if (! parseMixer (out))
                        return false;
                }
                else if (! truncated && std::strcmp (key, "content") == 0)
                {
                    if (! parseContentSection (out))
                        return false;
                }
                else if (! skipValue (1))
                {
                    return false;
                }

                skipWs();
                if (consume (','))
                    continue;
                if (consume ('}'))
                    break;
                return false;
            }
        }

        if (objectOnly)
            return true;
        skipWs();
        return p == end; // nothing but white space may follow
    }

    /** Where the parse stands (after parseDocument () with objectOnly: one past the closing brace). */
    const char* position() const noexcept { return p; }

private:
    const char* p;
    const char* end;
    bool wantContent;
    bool contentBad = false; // a value of the content section was outside what content_state.h allows

    bool consume (char c) noexcept
    {
        if (p < end && *p == c)
        {
            ++p;
            return true;
        }
        return false;
    }

    void skipWs() noexcept
    {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            ++p;
    }

    /** Copies at most cap - 1 decoded characters into out (out may be null to just validate); truncated is set if more were present. */
    bool parseString (char* out, size_t cap, bool& truncated) noexcept
    {
        truncated = false;
        size_t n = 0;
        auto put = [&] (char c) noexcept
        {
            if (out != nullptr && n + 1 < cap)
                out[n++] = c;
            else
                truncated = true;
        };
        const bool ok = json::readString (p, end, put, [&] (int code) noexcept { put (code > 0 && code < 0x80 ? static_cast<char> (code) : '\x01'); }); // keys are ASCII
        if (ok && out != nullptr && cap > 0)
            out[n] = '\0';
        return ok;
    }

    /** A string of the content section: UTF-8, at most maxBytes (longer: tooLong, the rest is dropped). Not noexcept (allocates). */
    bool parseStringInto (std::string& out, size_t maxBytes, bool& tooLong)
    {
        out.clear();
        tooLong = false;
        auto put = [&] (char c)
        {
            if (out.size() < maxBytes)
                out.push_back (c);
            else
                tooLong = true;
        };
        return json::readString (p, end, put, [&] (int code) { json::putUtf8 (code == 0 ? 0xfffd : code, put); });
    }

    bool parseNumber (double& v) noexcept
    {
        const char* next = nullptr;
        if (! number::parseDecimal (p, end, true, v, next))
            return false;
        p = next;
        return true;
    }

    bool skipLiteral (const char* word) noexcept
    {
        const size_t n = std::strlen (word);
        if (static_cast<size_t> (end - p) < n || std::memcmp (p, word, n) != 0)
            return false;
        p += n;
        return true;
    }

    /** Validates and skips one JSON value; depth is the nesting level of this value. */
    bool skipValue (int depth) noexcept
    {
        if (p >= end)
            return false;

        switch (*p)
        {
            case '{':
            {
                if (depth > kMaxDepth)
                    return false;
                ++p;
                skipWs();
                if (consume ('}'))
                    return true;
                for (;;)
                {
                    bool truncated = false;
                    skipWs();
                    if (! parseString (nullptr, 0, truncated))
                        return false;
                    skipWs();
                    if (! consume (':'))
                        return false;
                    skipWs();
                    if (! skipValue (depth + 1))
                        return false;
                    skipWs();
                    if (consume (','))
                        continue;
                    return consume ('}');
                }
            }
            case '[':
            {
                if (depth > kMaxDepth)
                    return false;
                ++p;
                skipWs();
                if (consume (']'))
                    return true;
                for (;;)
                {
                    skipWs();
                    if (! skipValue (depth + 1))
                        return false;
                    skipWs();
                    if (consume (','))
                        continue;
                    return consume (']');
                }
            }
            case '"':
            {
                bool truncated = false;
                return parseString (nullptr, 0, truncated);
            }
            case 't': return skipLiteral ("true");
            case 'f': return skipLiteral ("false");
            case 'n': return skipLiteral ("null");
            default:
            {
                double ignored = 0.0;
                return parseNumber (ignored);
            }
        }
    }

    // ---- the content section (typed reading; allocates, so only when the caller asked for the content) --------------------------
    // A value of the wrong type or outside the caps is skipped and marks the section bad (contentBad): the section is then dropped
    // as a whole but the document stays valid. Only malformed JSON invalidates the document. depth is the nesting level of the
    // value at p (the document's top level members are at 1, kMaxDepth bounds the recursion).

    bool readNumber (double& v, int depth)
    {
        if (p < end && (*p == '-' || (*p >= '0' && *p <= '9')))
        {
            if (! parseNumber (v))
                return false;
            if (! std::isfinite (v))
            {
                contentBad = true;
                v = 0.0;
            }
            return true;
        }
        contentBad = true;
        return skipValue (depth);
    }

    bool readInt (int& out, int depth)
    {
        double v = 0.0;
        if (! readNumber (v, depth))
            return false;
        if (v != std::floor (v) || v < -2147483648.0 || v > 2147483647.0)
        {
            contentBad = true;
            return true;
        }
        out = static_cast<int> (v);
        return true;
    }

    bool readFloat (float& out, int depth)
    {
        double v = 0.0;
        if (! readNumber (v, depth))
            return false;
        const float f = static_cast<float> (v);
        if (! std::isfinite (f))
        {
            contentBad = true;
            return true;
        }
        out = f;
        return true;
    }

    bool readBool (bool& out, int depth)
    {
        if (p < end && *p == 't')
        {
            out = true;
            return skipLiteral ("true");
        }
        if (p < end && *p == 'f')
        {
            out = false;
            return skipLiteral ("false");
        }
        contentBad = true;
        return skipValue (depth);
    }

    bool readText (std::string& out, size_t maxBytes, int depth)
    {
        if (p < end && *p == '"')
        {
            bool tooLong = false;
            if (! parseStringInto (out, maxBytes, tooLong))
                return false;
            if (tooLong)
                contentBad = true;
            return true;
        }
        contentBad = true;
        return skipValue (depth);
    }

    /** onMember (key, valueDepth, handled): reads the value of a key it knows (and sets handled), or leaves it to be skipped. */
    template <typename F>
    bool readObject (int depth, F&& onMember)
    {
        if (depth > kMaxDepth)
            return false;
        if (p >= end || *p != '{')
        {
            contentBad = true;
            return skipValue (depth);
        }
        ++p;
        skipWs();
        if (consume ('}'))
            return true;
        for (;;)
        {
            char key[kMaxKeyChars + 1];
            bool truncated = false;
            skipWs();
            if (! parseString (key, sizeof key, truncated))
                return false;
            skipWs();
            if (! consume (':'))
                return false;
            skipWs();

            bool handled = false;
            if (! truncated && ! onMember (static_cast<const char*> (key), depth + 1, handled))
                return false;
            if (! handled && ! skipValue (depth + 1))
                return false;

            skipWs();
            if (consume (','))
                continue;
            return consume ('}');
        }
    }

    /** onElement (index, elementDepth) must read the element. At most maxElements are read; further ones are skipped and mark the section bad. */
    template <typename F>
    bool readArray (int depth, size_t maxElements, F&& onElement)
    {
        if (depth > kMaxDepth)
            return false;
        if (p >= end || *p != '[')
        {
            contentBad = true;
            return skipValue (depth);
        }
        ++p;
        skipWs();
        if (consume (']'))
            return true;
        for (size_t i = 0;; ++i)
        {
            skipWs();
            if (i >= maxElements)
            {
                contentBad = true;
                if (! skipValue (depth + 1))
                    return false;
            }
            else if (! onElement (i, depth + 1))
            {
                return false;
            }
            skipWs();
            if (consume (','))
                continue;
            return consume (']');
        }
    }

    bool readFileRefMember (ContentFileRef& r, const char* key, int depth, bool& handled)
    {
        std::string* field = std::strcmp (key, "pack") == 0 ? &r.pack : std::strcmp (key, "file") == 0 ? &r.file
                           : std::strcmp (key, "sha256") == 0 ? &r.sha256 : std::strcmp (key, "name") == 0 ? &r.name : nullptr;
        if (field == nullptr)
            return true;
        handled = true;
        return readText (*field, kMaxContentStringBytes, depth);
    }

    bool readFileRef (ContentFileRef& r, int depth)
    {
        return readObject (depth, [&] (const char* key, int d, bool& handled) { return readFileRefMember (r, key, d, handled); });
    }

    bool readMod (ContentModRef& m, int depth)
    {
        m.present = true;
        return readObject (depth, [&] (const char* key, int d, bool& handled)
        {
            handled = true;
            if (std::strcmp (key, "source") == 0)
                return readText (m.source, kMaxContentStringBytes, d);
            if (std::strcmp (key, "amount") == 0)
                return readFloat (m.amount, d);
            handled = false;
            return true;
        });
    }

    bool readPoint (ContentPoint& pt, int depth, bool withMod)
    {
        return readObject (depth, [&] (const char* key, int d, bool& handled)
        {
            handled = true;
            if (std::strcmp (key, "x") == 0)
                return readFloat (pt.x, d);
            if (std::strcmp (key, "y") == 0)
                return readFloat (pt.y, d);
            if (std::strcmp (key, "power") == 0)
                return readFloat (pt.power, d);
            if (withMod && std::strcmp (key, "mod_x") == 0)
                return readMod (pt.modX, d);
            if (withMod && std::strcmp (key, "mod_y") == 0)
                return readMod (pt.modY, d);
            if (withMod && std::strcmp (key, "mod_curve") == 0)
                return readMod (pt.modCurve, d);
            handled = false;
            return true;
        });
    }

    bool readPoints (std::vector<ContentPoint>& points, size_t maxPoints, int depth, bool withMod)
    {
        return readArray (depth, maxPoints, [&] (size_t, int d)
        {
            points.emplace_back();
            return readPoint (points.back(), d, withMod);
        });
    }

    /** {"points":[...]} of a velocity / note curve. */
    bool readCurve (std::vector<ContentPoint>& points, int depth)
    {
        return readObject (depth, [&] (const char* key, int d, bool& handled)
        {
            if (std::strcmp (key, "points") != 0)
                return true;
            handled = true;
            return readPoints (points, static_cast<size_t> (kMaxCurvePoints), d, false);
        });
    }

    bool readClipNotes (std::vector<ContentClipNote>& notes, size_t maxCount, int depth)
    {
        return readArray (depth, maxCount, [&] (size_t, int d)
        {
            notes.emplace_back();
            auto& n = notes.back();
            return readObject (d, [&] (const char* k, int vd, bool& h)
            {
                h = true;
                if (std::strcmp (k, "beat") == 0) return readFloat (n.beat, vd);
                if (std::strcmp (k, "length") == 0) return readFloat (n.length, vd);
                if (std::strcmp (k, "velocity") == 0) return readFloat (n.velocity, vd);
                if (std::strcmp (k, "note") == 0) return readInt (n.note, vd);
                h = false;
                return true;
            });
        });
    }

    bool readContent (StateContent& c)
    {
        return readObject (1, [&] (const char* key, int d, bool& handled)
        {
            handled = true;
            if (std::strcmp (key, "wavetables") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentWavetables), [&] (size_t, int ed)
                {
                    c.wavetables.emplace_back();
                    auto& w = c.wavetables.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        if (std::strcmp (k, "osc") == 0) { h = true; return readInt (w.osc, vd); }
                        if (std::strcmp (k, "author") == 0) { h = true; return readText (w.author, kMaxContentStringBytes, vd); }
                        if (std::strcmp (k, "frames") == 0) { h = true; return readInt (w.frames, vd); }
                        return readFileRefMember (w.ref, k, vd, h);
                    });
                });
            if (std::strcmp (key, "samples") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentSamples), [&] (size_t, int ed)
                {
                    c.samples.emplace_back();
                    auto& s = c.samples.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        if (std::strcmp (k, "osc") == 0) { h = true; return readInt (s.osc, vd); }
                        if (std::strcmp (k, "sample_rate") == 0) { h = true; return readInt (s.sampleRate, vd); }
                        if (std::strcmp (k, "frames") == 0) { h = true; return readInt (s.frames, vd); }
                        if (std::strcmp (k, "channels") == 0) { h = true; return readInt (s.channels, vd); }
                        if (std::strcmp (k, "origin") == 0) { h = true; return readText (s.origin, kMaxContentStringBytes, vd); }
                        if (std::strcmp (k, "slices") == 0)
                        {
                            h = true;
                            return readArray (vd, static_cast<size_t> (kMaxSampleSlices), [&] (size_t, int sd)
                            {
                                float v = 0.0f;
                                if (! readFloat (v, sd))
                                    return false;
                                s.slices.push_back (v);
                                return true;
                            });
                        }
                        return readFileRefMember (s.ref, k, vd, h);
                    });
                });
            if (std::strcmp (key, "lfo_shapes") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentLfoShapes), [&] (size_t, int ed)
                {
                    c.lfoShapes.emplace_back();
                    auto& l = c.lfoShapes.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp (k, "lfo") == 0) return readInt (l.lfo, vd);
                        if (std::strcmp (k, "name") == 0) return readText (l.name, kMaxContentStringBytes, vd);
                        if (std::strcmp (k, "smooth") == 0) return readBool (l.smooth, vd);
                        if (std::strcmp (k, "link_cycle_ends") == 0) return readBool (l.linkCycleEnds, vd);
                        if (std::strcmp (k, "link_loop_ends") == 0) return readBool (l.linkLoopEnds, vd);
                        if (std::strcmp (k, "envelope_end_phase") == 0) return readFloat (l.envelopeEndPhase, vd);
                        if (std::strcmp (k, "loop_point") == 0) return readInt (l.loopPoint, vd);
                        if (std::strcmp (k, "grid_x") == 0 || std::strcmp (k, "grid_y") == 0)
                        {
                            int g = 0;
                            if (! readInt (g, vd))
                                return false;
                            if (g < kMinLfoGrid || g > kMaxLfoGrid)
                                g = 0;   // not a grid the editor has: as if it was not stored (the section stays valid)
                            (k[5] == 'x' ? l.gridX : l.gridY) = g;
                            return true;
                        }
                        if (std::strcmp (k, "points") == 0) return readPoints (l.points, static_cast<size_t> (kMaxLfoShapePoints), vd, true);
                        h = false;
                        return true;
                    });
                });
            if (std::strcmp (key, "curves") == 0)
                return readObject (d, [&] (const char* k, int vd, bool& h)
                {
                    h = true;
                    if (std::strcmp (k, "velocity") == 0) return readCurve (c.velocityCurve, vd);
                    if (std::strcmp (k, "note") == 0) return readCurve (c.noteCurve, vd);
                    if (std::strcmp (k, "shaper_a") == 0) return readCurve (c.shaperA, vd);
                    if (std::strcmp (k, "shaper_b") == 0) return readCurve (c.shaperB, vd);
                    h = false;
                    return true;
                });
            if (std::strcmp (key, "tuning") == 0)
            {
                c.tuning.present = true;
                return readObject (d, [&] (const char* k, int vd, bool& h)
                {
                    h = true;
                    if (std::strcmp (k, "scl") == 0) return readText (c.tuning.scl, kMaxTuningSclBytes, vd);
                    if (std::strcmp (k, "kbm") == 0)
                    {
                        if (p < end && *p == 'n') // null: no keyboard mapping
                            return skipLiteral ("null");
                        c.tuning.hasKbm = true;
                        return readText (c.tuning.kbm, kMaxTuningKbmBytes, vd);
                    }
                    h = false;
                    return true;
                });
            }
            if (std::strcmp (key, "impulses") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentImpulses), [&] (size_t, int ed)
                {
                    c.impulses.emplace_back();
                    return readFileRef (c.impulses.back(), ed);
                });
            if (std::strcmp (key, "filter_curves") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentFilterCurves), [&] (size_t, int ed)
                {
                    c.filterCurves.emplace_back();
                    auto& f = c.filterCurves.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp (k, "filter") == 0) return readText (f.filter, kMaxContentStringBytes, vd);
                        if (std::strcmp (k, "points") == 0)
                            return readArray (vd, static_cast<size_t> (kMaxFilterCurvePoints), [&] (size_t, int pd)
                            {
                                f.points.emplace_back();
                                auto& pt = f.points.back();
                                return readObject (pd, [&] (const char* pk, int xd, bool& ph)
                                {
                                    ph = true;
                                    if (std::strcmp (pk, "x") == 0) return readFloat (pt.x, xd);
                                    if (std::strcmp (pk, "y") == 0) return readFloat (pt.y, xd);
                                    ph = false;
                                    return true;
                                });
                            });
                        h = false;
                        return true;
                    });
                });
            if (std::strcmp (key, "remaps") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentRemaps), [&] (size_t, int ed)
                {
                    c.remaps.emplace_back();
                    auto& r = c.remaps.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp (k, "osc") == 0) return readInt (r.osc, vd);
                        if (std::strcmp (k, "slot") == 0) return readInt (r.slot, vd);
                        if (std::strcmp (k, "name") == 0) return readText (r.name, kMaxContentStringBytes, vd);
                        if (std::strcmp (k, "points") == 0) return readPoints (r.points, static_cast<size_t> (kMaxRemapPoints), vd, false);
                        h = false;
                        return true;
                    });
                });
            if (std::strcmp (key, "spectral_filters") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentSpectralFilters), [&] (size_t, int ed)
                {
                    c.spectralFilters.emplace_back();
                    auto& r = c.spectralFilters.back();
                    r.slot = 1;
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp (k, "osc") == 0) return readInt (r.osc, vd);
                        if (std::strcmp (k, "name") == 0) return readText (r.name, kMaxContentStringBytes, vd);
                        if (std::strcmp (k, "points") == 0) return readPoints (r.points, static_cast<size_t> (kMaxRemapPoints), vd, false);
                        h = false;
                        return true;
                    });
                });
            if (std::strcmp (key, "instruments") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentInstruments), [&] (size_t, int ed)
                {
                    c.instruments.emplace_back();
                    auto& in = c.instruments.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        if (std::strcmp (k, "osc") == 0) { h = true; return readInt (in.osc, vd); }
                        if (std::strcmp (k, "zones") == 0) { h = true; return readInt (in.zones, vd); }
                        if (std::strcmp (k, "origin") == 0) { h = true; return readText (in.origin, kMaxContentStringBytes, vd); }
                        return readFileRefMember (in.ref, k, vd, h);
                    });
                });
            if (std::strcmp (key, "mod_curves") == 0)
                return readArray (d, static_cast<size_t> (kMaxContentModCurves), [&] (size_t, int ed)
                {
                    c.modCurves.emplace_back();
                    auto& mc = c.modCurves.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp (k, "slot") == 0) return readInt (mc.slot, vd);
                        if (std::strcmp (k, "points") == 0) return readPoints (mc.points, static_cast<size_t> (kMaxModCurvePoints), vd, false);
                        if (std::strcmp (k, "aux_points") == 0) return readPoints (mc.auxPoints, static_cast<size_t> (kMaxModCurvePoints), vd, false);
                        h = false;
                        return true;
                    });
                });
            if (std::strcmp (key, "external_targets") == 0)
                return readArray (d, 64, [&] (size_t, int ed)
                {
                    c.externalTargets.emplace_back(); auto& t = c.externalTargets.back();
                    return readObject (ed, [&] (const char* k, int vd, bool& h)
                    {
                        h = true;
                        if (std::strcmp(k,"slot")==0) return readInt(t.slot,vd);
                        if (std::strcmp(k,"track")==0) return readInt(t.track,vd);
                        if (std::strcmp(k,"parameter")==0) return readInt(t.parameter,vd);
                        if (std::strcmp(k,"target")==0) return readText(t.target,kMaxContentStringBytes,vd);
                        if (std::strcmp(k,"track_name")==0) return readText(t.trackName,kMaxContentStringBytes,vd);
                        if (std::strcmp(k,"parameter_name")==0) return readText(t.parameterName,kMaxContentStringBytes,vd);
                        h = false; return true;
                    });
                });
            if (std::strcmp (key, "macro_names") == 0)
                return readMacroNames (c, d);
            if (std::strcmp (key, "arp") == 0)
                return readObject (d, [&] (const char* k, int vd, bool& h)
                {
                    h = true;
                    auto& a = c.arp;
                    if (std::strcmp (k, "enabled") == 0) return readBool (a.enabled, vd);
                    if (std::strcmp (k, "mode") == 0) return readInt (a.mode, vd);
                    if (std::strcmp (k, "beat_sync") == 0) return readBool (a.beatSync, vd);
                    if (std::strcmp (k, "dotted") == 0) return readBool (a.dotted, vd);
                    if (std::strcmp (k, "rate") == 0) return readFloat (a.rate, vd);
                    if (std::strcmp (k, "gate_pct") == 0) return readFloat (a.gatePercent, vd);
                    if (std::strcmp (k, "transpose_range") == 0) return readInt (a.transposeRange, vd);
                    if (std::strcmp (k, "transpose_shift") == 0) return readInt (a.transposeShift, vd);
                    if (std::strcmp (k, "transpose") == 0) return readInt (a.transpose, vd);
                    if (std::strcmp (k, "key_zone_min") == 0) return readInt (a.keyZoneMin, vd);
                    if (std::strcmp (k, "key_zone_max") == 0) return readInt (a.keyZoneMax, vd);
                    if (std::strcmp (k, "chance_pct") == 0) return readFloat (a.chancePercent, vd);
                    if (std::strcmp (k, "wrap_range") == 0) return readInt (a.wrapRange, vd);
                    if (std::strcmp (k, "wrap_transpose") == 0) return readInt (a.wrapTranspose, vd);
                    if (std::strcmp (k, "wrap_phantom") == 0) return readBool (a.wrapPhantom, vd);
                    if (std::strcmp (k, "wrap_phantom_note") == 0) return readInt (a.wrapPhantomNote, vd);
                    if (std::strcmp (k, "step_chord") == 0) return readBool (a.stepChord, vd);
                    if (std::strcmp (k, "region_end_beats") == 0) return readFloat (a.regionEndBeats, vd);
                    if (std::strcmp (k, "notes") == 0) return readClipNotes (a.pattern, static_cast<size_t> (kMaxArpPatternNotes), vd);
                    h = false;
                    return true;
                });
            if (std::strcmp (key, "clip") == 0)
                return readObject (d, [&] (const char* k, int vd, bool& h)
                {
                    h = true;
                    auto& cl = c.clip;
                    if (std::strcmp (k, "enabled") == 0) return readBool (cl.enabled, vd);
                    if (std::strcmp (k, "playback_mode") == 0) return readInt (cl.playbackMode, vd);
                    if (std::strcmp (k, "span_mode") == 0) return readInt (cl.spanMode, vd);
                    if (std::strcmp (k, "root") == 0) return readInt (cl.root, vd);
                    if (std::strcmp (k, "transpose") == 0) return readInt (cl.transpose, vd);
                    if (std::strcmp (k, "beat_sync") == 0) return readBool (cl.beatSync, vd);
                    if (std::strcmp (k, "rate") == 0) return readFloat (cl.rate, vd);
                    if (std::strcmp (k, "note_gate") == 0) return readBool (cl.noteGate, vd);
                    if (std::strcmp (k, "region_end_beats") == 0) return readFloat (cl.regionEndBeats, vd);
                    if (std::strcmp (k, "notes") == 0) return readClipNotes (cl.notes, static_cast<size_t> (kMaxClipContentNotes), vd);
                    h = false;
                    return true;
                });
            handled = false;
            return true;
        });
    }

    /** "macro_names": an array of up to sixteen strings (entry i = macro i + 1). Never marks the section bad: a name is cleaned and cut (sanitizeMacroName), an entry that is not a string is the default
        name, entries beyond the sixteenth are ignored, a value that is not an array is ignored, so a hand-edited name can never cost the rest of the content. */
    bool readMacroNames (StateContent& c, int depth)
    {
        if (depth > kMaxDepth)
            return false;
        if (p >= end || *p != '[')
            return skipValue (depth);
        ++p;
        skipWs();
        if (consume (']'))
            return true;
        for (int i = 0;; ++i)
        {
            skipWs();
            if (p < end && *p == '"')
            {
                std::string raw;
                bool tooLong = false;
                if (! parseStringInto (raw, 4 * kMaxMacroNameBytes, tooLong))   // a longer text is cut here, then cleaned and cut again
                    return false;
                if (i < kNumMacros)
                    c.macroNames[i] = sanitizeMacroName (raw, i);
            }
            else if (! skipValue (depth + 1))
            {
                return false;
            }
            skipWs();
            if (consume (','))
                continue;
            return consume (']');
        }
    }

    bool parseContentSection (Parsed& out)
    {
        if (! wantContent)
        {
            out.contentStatus = ContentStatus::ignored;
            return skipValue (1);
        }

        contentBad = false;
        StateContent c;
        if (! readContent (c))
            return false; // malformed JSON
        if (contentBad || ! validateContent (c))
        {
            out.contentStatus = ContentStatus::rejected;
            out.content.clear();
            return true; // readContent() has already consumed the full JSON value
        }
        out.contentStatus = ContentStatus::ok;
        out.content = std::move (c);
        return true;
    }

    /** p is at the '{' of the "mixer" object: {"mute":N,"solo":N} (integers, bits above the strips are masked off, other keys skipped). */
    bool parseMixer (Parsed& out) noexcept
    {
        consume ('{');
        skipWs();
        if (consume ('}'))
            return true;
        for (;;)
        {
            char key[kMaxKeyChars + 1];
            bool truncated = false;
            skipWs();
            if (! parseString (key, sizeof key, truncated))
                return false;
            skipWs();
            if (! consume (':'))
                return false;
            skipWs();
            const bool isMute = ! truncated && std::strcmp (key, "mute") == 0;
            const bool isSolo = ! truncated && std::strcmp (key, "solo") == 0;
            if ((isMute || isSolo) && p < end && *p >= '0' && *p <= '9')
            {
                double v = 0.0;
                if (! parseNumber (v))
                    return false;
                // a value that is not a whole number below 2^32 is no mask: nothing muted
                const unsigned mask = (v == std::floor (v) && v >= 0.0 && v < 4294967296.0) ? static_cast<unsigned> (v) & kMixerMaskBits : 0u;
                (isMute ? out.mixerMute : out.mixerSolo) = mask;
            }
            else if (! skipValue (2))
            {
                return false;
            }
            skipWs();
            if (consume (','))
                continue;
            return consume ('}');
        }
    }

    /** p is at the '{' of the "params" object. Numbers for known keys are collected, everything else is skipped. */
    bool parseParams (Parsed& out) noexcept
    {
        consume ('{');
        skipWs();
        if (consume ('}'))
            return true;

        for (;;)
        {
            char key[kMaxKeyChars + 1];
            bool truncated = false;
            skipWs();
            if (! parseString (key, sizeof key, truncated))
                return false;
            skipWs();
            if (! consume (':'))
                return false;
            skipWs();

            int index = -1;
            if (! truncated)
                if (const auto* info = findParamByKey (key))
                    index = static_cast<int> (info - paramTable());

            if (index >= 0 && p < end && (*p == '-' || (*p >= '0' && *p <= '9')))
            {
                double v = 0.0;
                if (! parseNumber (v))
                    return false;
                out.value[index] = v; // duplicate keys: the last one wins
                out.has[index] = true;
            }
            else if (! skipValue (2))
            {
                return false;
            }

            skipWs();
            if (consume (','))
                continue;
            return consume ('}');
        }
    }
};
} // namespace

ParamValues ParamValues::defaults() noexcept
{
    ParamValues v;
    const auto* table = paramTable();
    for (size_t i = 0; i < paramCount(); ++i)
        v.plain[i] = table[i].def;
    return v;
}

namespace
{
void putJsonString (std::string& s, const std::string& text)
{
    s += '"';
    for (const char ch : text)
    {
        const auto u = static_cast<unsigned char> (ch);
        switch (ch)
        {
            case '"': s += "\\\""; break;
            case '\\': s += "\\\\"; break;
            case '\n': s += "\\n"; break;
            case '\r': s += "\\r"; break;
            case '\t': s += "\\t"; break;
            default:
                if (u < 0x20)
                {
                    char esc[8];
                    std::snprintf (esc, sizeof esc, "\\u%04x", static_cast<unsigned> (u));
                    s += esc;
                }
                else
                {
                    s += ch; // UTF-8 bytes pass through
                }
        }
    }
    s += '"';
}

void putJsonFloat (std::string& s, float v)
{
    char buf[32];
    number::formatG9 (v, buf, sizeof buf);
    s += buf;
}

void putJsonInt (std::string& s, int v)
{
    s += std::to_string (v);
}

void putKey (std::string& s, const char* key)
{
    s += '"';
    s += key;
    s += "\":";
}

void putFileRefFields (std::string& s, const ContentFileRef& r)
{
    putKey (s, "pack");
    putJsonString (s, r.pack);
    s += ',';
    putKey (s, "file");
    putJsonString (s, r.file);
    s += ',';
    putKey (s, "sha256");
    putJsonString (s, r.sha256);
    s += ',';
    putKey (s, "name");
    putJsonString (s, r.name);
}

void putMod (std::string& s, const char* key, const ContentModRef& m)
{
    if (! m.present)
        return;
    s += ',';
    putKey (s, key);
    s += '{';
    putKey (s, "source");
    putJsonString (s, m.source);
    s += ',';
    putKey (s, "amount");
    putJsonFloat (s, m.amount);
    s += '}';
}

void putPoints (std::string& s, const std::vector<ContentPoint>& points)
{
    s += '[';
    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto& p = points[i];
        if (i > 0)
            s += ',';
        s += '{';
        putKey (s, "x");
        putJsonFloat (s, p.x);
        s += ',';
        putKey (s, "y");
        putJsonFloat (s, p.y);
        s += ',';
        putKey (s, "power");
        putJsonFloat (s, p.power);
        putMod (s, "mod_x", p.modX);
        putMod (s, "mod_y", p.modY);
        putMod (s, "mod_curve", p.modCurve);
        s += '}';
    }
    s += ']';
}

/** The content section in its fixed order; only the non-empty parts. */
void putContent (std::string& s, const StateContent& c)
{
    s += ",\"content\":{";
    bool first = true;
    const auto section = [&] (const char* name)
    {
        if (! first)
            s += ',';
        first = false;
        putKey (s, name);
    };

    if (! c.wavetables.empty())
    {
        section ("wavetables");
        s += '[';
        for (size_t i = 0; i < c.wavetables.size(); ++i)
        {
            const auto& w = c.wavetables[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "osc");
            putJsonInt (s, w.osc);
            s += ',';
            putFileRefFields (s, w.ref);
            s += ',';
            putKey (s, "author");
            putJsonString (s, w.author);
            s += ',';
            putKey (s, "frames");
            putJsonInt (s, w.frames);
            s += '}';
        }
        s += ']';
    }
    if (! c.samples.empty())
    {
        section ("samples");
        s += '[';
        for (size_t i = 0; i < c.samples.size(); ++i)
        {
            const auto& m = c.samples[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "osc");
            putJsonInt (s, m.osc);
            s += ',';
            putFileRefFields (s, m.ref);
            s += ',';
            putKey (s, "sample_rate");
            putJsonInt (s, m.sampleRate);
            s += ',';
            putKey (s, "frames");
            putJsonInt (s, m.frames);
            s += ',';
            putKey (s, "channels");
            putJsonInt (s, m.channels);
            s += ',';
            if (! m.origin.empty())
            {
                putKey (s, "origin");
                putJsonString (s, m.origin);
                s += ',';
            }
            putKey (s, "slices");
            s += '[';
            for (size_t k = 0; k < m.slices.size(); ++k)
            {
                if (k > 0)
                    s += ',';
                putJsonFloat (s, m.slices[k]);
            }
            s += "]}";
        }
        s += ']';
    }
    if (! c.lfoShapes.empty())
    {
        section ("lfo_shapes");
        s += '[';
        for (size_t i = 0; i < c.lfoShapes.size(); ++i)
        {
            const auto& l = c.lfoShapes[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "lfo");
            putJsonInt (s, l.lfo);
            s += ',';
            putKey (s, "name");
            putJsonString (s, l.name);
            s += ',';
            putKey (s, "smooth");
            s += l.smooth ? "true" : "false";
            if (l.linkCycleEnds)
                s += ",\"link_cycle_ends\":true";
            if (l.linkLoopEnds)
                s += ",\"link_loop_ends\":true";
            if (l.envelopeEndPhase != 1.0f)
            {
                s += ',';
                putKey (s, "envelope_end_phase");
                putJsonFloat (s, l.envelopeEndPhase);
            }
            if (l.loopPoint >= 0)
            {
                s += ',';
                putKey (s, "loop_point");
                putJsonInt (s, l.loopPoint);
            }
            if (l.gridX >= kMinLfoGrid && l.gridX <= kMaxLfoGrid)
            {
                s += ',';
                putKey (s, "grid_x");
                putJsonInt (s, l.gridX);
            }
            if (l.gridY >= kMinLfoGrid && l.gridY <= kMaxLfoGrid)
            {
                s += ',';
                putKey (s, "grid_y");
                putJsonInt (s, l.gridY);
            }
            s += ',';
            putKey (s, "points");
            putPoints (s, l.points);
            s += '}';
        }
        s += ']';
    }
    if (! c.velocityCurve.empty() || ! c.noteCurve.empty() || ! c.shaperA.empty() || ! c.shaperB.empty())
    {
        section ("curves");
        s += '{';
        bool inner = false;
        const auto curve = [&] (const char* name, const std::vector<ContentPoint>& pts)
        {
            if (pts.empty())
                return;
            if (inner)
                s += ',';
            inner = true;
            putKey (s, name);
            s += "{\"points\":";
            putPoints (s, pts);
            s += '}';
        };
        curve ("velocity", c.velocityCurve);
        curve ("note", c.noteCurve);
        curve ("shaper_a", c.shaperA);
        curve ("shaper_b", c.shaperB);
        s += '}';
    }
    if (c.tuning.present)
    {
        section ("tuning");
        s += '{';
        putKey (s, "scl");
        putJsonString (s, c.tuning.scl);
        s += ',';
        putKey (s, "kbm");
        if (c.tuning.hasKbm)
            putJsonString (s, c.tuning.kbm);
        else
            s += "null";
        s += '}';
    }
    if (! c.impulses.empty())
    {
        section ("impulses");
        s += '[';
        for (size_t i = 0; i < c.impulses.size(); ++i)
        {
            s += i > 0 ? ",{" : "{";
            putFileRefFields (s, c.impulses[i]);
            s += '}';
        }
        s += ']';
    }
    if (! c.filterCurves.empty())
    {
        section ("filter_curves");
        s += '[';
        for (size_t i = 0; i < c.filterCurves.size(); ++i)
        {
            const auto& f = c.filterCurves[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "filter");
            putJsonString (s, f.filter);
            s += ',';
            putKey (s, "points");
            s += '[';
            for (size_t k = 0; k < f.points.size(); ++k)
            {
                if (k > 0)
                    s += ',';
                s += '{';
                putKey (s, "x");
                putJsonFloat (s, f.points[k].x);
                s += ',';
                putKey (s, "y");
                putJsonFloat (s, f.points[k].y);
                s += '}';
            }
            s += "]}";
        }
        s += ']';
    }
    if (! c.remaps.empty())
    {
        section ("remaps");
        s += '[';
        for (size_t i = 0; i < c.remaps.size(); ++i)
        {
            const auto& r = c.remaps[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "osc");
            putJsonInt (s, r.osc);
            s += ',';
            putKey (s, "slot");
            putJsonInt (s, r.slot);
            s += ',';
            putKey (s, "name");
            putJsonString (s, r.name);
            s += ',';
            putKey (s, "points");
            putPoints (s, r.points);
            s += '}';
        }
        s += ']';
    }
    if (! c.spectralFilters.empty())
    {
        section ("spectral_filters");
        s += '[';
        for (size_t i = 0; i < c.spectralFilters.size(); ++i)
        {
            const auto& r = c.spectralFilters[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "osc");
            putJsonInt (s, r.osc);
            s += ',';
            putKey (s, "name");
            putJsonString (s, r.name);
            s += ',';
            putKey (s, "points");
            putPoints (s, r.points);
            s += '}';
        }
        s += ']';
    }
    if (! c.instruments.empty())
    {
        section ("instruments");
        s += '[';
        for (size_t i = 0; i < c.instruments.size(); ++i)
        {
            const auto& in = c.instruments[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "osc");
            putJsonInt (s, in.osc);
            s += ',';
            putFileRefFields (s, in.ref);
            s += ',';
            putKey (s, "zones");
            putJsonInt (s, in.zones);
            if (! in.origin.empty())
            {
                s += ',';
                putKey (s, "origin");
                putJsonString (s, in.origin);
            }
            s += '}';
        }
        s += ']';
    }
    if (! c.modCurves.empty())
    {
        section ("mod_curves");
        s += '[';
        for (size_t i = 0; i < c.modCurves.size(); ++i)
        {
            const auto& mc = c.modCurves[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "slot");
            putJsonInt (s, mc.slot);
            s += ',';
            putKey (s, "points");
            putPoints (s, mc.points);
            if (!mc.auxPoints.empty())
            {
                s += ',';
                putKey (s, "aux_points");
                putPoints (s, mc.auxPoints);
            }
            s += '}';
        }
        s += ']';
    }
    if (!c.externalTargets.empty())
    {
        section ("external_targets"); s += '[';
        for (size_t i=0; i<c.externalTargets.size(); ++i)
        {
            const auto& t = c.externalTargets[i]; s += i ? ",{" : "{";
            putKey(s,"slot"); putJsonInt(s,t.slot); s+=',';
            putKey(s,"track"); putJsonInt(s,t.track); s+=',';
            putKey(s,"parameter"); putJsonInt(s,t.parameter); s+=',';
            putKey(s,"target"); putJsonString(s,t.target); s+=',';
            putKey(s,"track_name"); putJsonString(s,t.trackName); s+=',';
            putKey(s,"parameter_name"); putJsonString(s,t.parameterName); s+='}';
        }
        s += ']';
    }
    if (! c.noMacroNames())
    {
        section ("macro_names");
        s += '[';
        for (int i = 0; i < kNumMacros; ++i)
        {
            if (i > 0)
                s += ',';
            putJsonString (s, sanitizeMacroName (c.macroNames[i], i));
        }
        s += ']';
    }
    const auto putClipNotes = [&] (const std::vector<ContentClipNote>& notes)
    {
        s += '[';
        for (size_t i = 0; i < notes.size(); ++i)
        {
            const auto& n = notes[i];
            s += i > 0 ? ",{" : "{";
            putKey (s, "beat"); putJsonFloat (s, n.beat); s += ',';
            putKey (s, "length"); putJsonFloat (s, n.length); s += ',';
            putKey (s, "velocity"); putJsonFloat (s, n.velocity); s += ',';
            putKey (s, "note"); putJsonInt (s, n.note);
            s += '}';
        }
        s += ']';
    };
    if (c.arp.enabled || ! c.arp.pattern.empty())
    {
        section ("arp");
        const auto& a = c.arp;
        s += '{';
        putKey (s, "enabled"); s += a.enabled ? "true" : "false"; s += ',';
        putKey (s, "mode"); putJsonInt (s, a.mode); s += ',';
        putKey (s, "beat_sync"); s += a.beatSync ? "true" : "false"; s += ',';
        if (a.dotted) { s += "\"dotted\":true,"; }
        putKey (s, "rate"); putJsonFloat (s, a.rate); s += ',';
        putKey (s, "gate_pct"); putJsonFloat (s, a.gatePercent); s += ',';
        putKey (s, "transpose_range"); putJsonInt (s, a.transposeRange); s += ',';
        putKey (s, "transpose_shift"); putJsonInt (s, a.transposeShift); s += ',';
        if (a.transpose != 0) { putKey (s, "transpose"); putJsonInt (s, a.transpose); s += ','; }
        putKey (s, "key_zone_min"); putJsonInt (s, a.keyZoneMin); s += ',';
        putKey (s, "key_zone_max"); putJsonInt (s, a.keyZoneMax); s += ',';
        if (a.chancePercent != 100.0f) { putKey (s, "chance_pct"); putJsonFloat (s, a.chancePercent); s += ','; }
        if (a.wrapRange != 0) { putKey (s, "wrap_range"); putJsonInt (s, a.wrapRange); s += ','; }
        if (a.wrapTranspose != 12) { putKey (s, "wrap_transpose"); putJsonInt (s, a.wrapTranspose); s += ','; }
        if (a.wrapPhantom) { s += "\"wrap_phantom\":true,"; }
        if (a.wrapPhantomNote != 60) { putKey (s, "wrap_phantom_note"); putJsonInt (s, a.wrapPhantomNote); s += ','; }
        if (a.stepChord) { s += "\"step_chord\":true,"; }
        if (a.regionEndBeats > 0.0f) { putKey (s, "region_end_beats"); putJsonFloat (s, a.regionEndBeats); s += ','; }
        putKey (s, "notes"); putClipNotes (a.pattern);
        s += '}';
    }
    if (c.clip.enabled || ! c.clip.notes.empty())
    {
        section ("clip");
        const auto& cl = c.clip;
        s += '{';
        putKey (s, "enabled"); s += cl.enabled ? "true" : "false"; s += ',';
        putKey (s, "playback_mode"); putJsonInt (s, cl.playbackMode); s += ',';
        putKey (s, "span_mode"); putJsonInt (s, cl.spanMode); s += ',';
        putKey (s, "root"); putJsonInt (s, cl.root); s += ',';
        if (cl.transpose != 0) { putKey (s, "transpose"); putJsonInt (s, cl.transpose); s += ','; }
        putKey (s, "beat_sync"); s += cl.beatSync ? "true" : "false"; s += ',';
        putKey (s, "rate"); putJsonFloat (s, cl.rate); s += ',';
        putKey (s, "note_gate"); s += cl.noteGate ? "true" : "false"; s += ',';
        if (cl.regionEndBeats > 0.0f) { putKey (s, "region_end_beats"); putJsonFloat (s, cl.regionEndBeats); s += ','; }
        putKey (s, "notes"); putClipNotes (cl.notes);
        s += '}';
    }
    s += '}';
}
} // namespace

std::string saveState (const ParamValues& values, const StateContent& content)
{
    std::string s;
    s.reserve (512);
    s += "{\"format\":\"";
    s += kFormatName;
    s += "\",\"version\":";
    s += std::to_string (kStateVersion);
    s += ",\"params\":{";

    // sparse: only the parameters that differ from the table default are written (the reader starts from the defaults)
    const auto* table = paramTable();
    bool firstParam = true;
    for (size_t i = 0; i < paramCount(); ++i)
    {
        const float v = constrainValue (table[i], values.plain[i]);
        if (v == table[i].def)
            continue;
        if (! firstParam)
            s += ',';
        firstParam = false;
        s += '"';
        s += table[i].key;
        s += "\":";

        char buf[32];
        number::formatG9 (v, buf, sizeof buf);
        s += buf;
    }
    s += '}';
    if ((values.mixerMute & kMixerMaskBits) != 0 || (values.mixerSolo & kMixerMaskBits) != 0)
    {
        s += ",\"mixer\":{\"mute\":";
        s += std::to_string (values.mixerMute & kMixerMaskBits);
        s += ",\"solo\":";
        s += std::to_string (values.mixerSolo & kMixerMaskBits);
        s += '}';
    }
    if (! content.empty() && validateContent (content))
    {
        // the names are written in their clean form whatever the caller put there (they are the only part of the content that may hold free text from a keyboard)
        bool clean = true;
        for (int i = 0; i < kNumMacros; ++i)
            clean = clean && sanitizeMacroName (content.macroNames[i], i) == content.macroNames[i];
        if (clean)
            putContent (s, content);
        else
        {
            StateContent cleaned = content;
            for (int i = 0; i < kNumMacros; ++i)
                cleaned.macroNames[i] = sanitizeMacroName (content.macroNames[i], i);
            if (! cleaned.empty())
                putContent (s, cleaned);
        }
    }
    s += '}';
    return s;
}

std::string saveState (const ParamValues& values)
{
    return saveState (values, StateContent {});
}

namespace
{
int applyParsed (const Parsed& parsed, ParamValues& inOut) noexcept
{
    int applied = 0;
    inOut.mixerMute = parsed.mixerMute; // a loaded document is a whole patch: no block = nothing muted, nothing soloed
    inOut.mixerSolo = parsed.mixerSolo;
    const auto* table = paramTable();
    for (size_t i = 0; i < paramCount(); ++i)
    {
        if (! parsed.has[i])
        {
            inOut.plain[i] = table[i].def; // a key that is not in the document is at its default (the writer leaves those out)
            continue;
        }
        const auto& info = table[i];
        const double lo = static_cast<double> (info.min);
        const double hi = static_cast<double> (info.max);
        const double v = parsed.value[i];
        inOut.plain[i] = constrainValue (info, static_cast<float> (v < lo ? lo : (v > hi ? hi : v)));
        ++applied;
    }
    return applied;
}

/** The loader behind loadState () (contentOut == nullptr: nothing is allocated, a content section is validated as JSON and skipped)
    and loadStateWithContent (). `consumed` non-null: loadStateObject (), the document ends at the closing brace of its object and `*consumed` is its length (0 unless the object was parsed). */
LoadResult loadImpl (const void* data, size_t size, ParamValues& inOut, StateContent* contentOut, size_t* consumed = nullptr) noexcept
{
    LoadResult result;
    if (consumed != nullptr)
        *consumed = 0;
    if (size == 0)
    {
        result.status = LoadStatus::empty;
        return result;
    }
    if (data == nullptr || size > kMaxStateBytes)
        return result;

    const char* begin = static_cast<const char*> (data);
    try
    {
        Parsed parsed;
        bool formatOk = false;
        bool versionSeen = false;
        Parser parser (begin, begin + size, contentOut != nullptr);
        const bool parsedOk = parser.parseDocument (parsed, formatOk, versionSeen, consumed != nullptr);
        if (parsedOk && consumed != nullptr)
            *consumed = static_cast<size_t> (parser.position() - begin);
        if (! parsedOk || ! formatOk || ! versionSeen)
            return result;

        result.version = parsed.version;
        if (parsed.version < kStateVersion) // only the current version is read (a newer one is applied as far as it is known)
            return result;
        result.applied = applyParsed (parsed, inOut);
        result.status = parsed.version > kStateVersion ? LoadStatus::newer_version : LoadStatus::ok;

        result.content = parsed.contentStatus;
        if (contentOut != nullptr)
        {
            if (result.content == ContentStatus::ok)
                *contentOut = std::move (parsed.content);
            else
                contentOut->clear();
        }
        return result;
    }
    catch (...) // std::bad_alloc while the content is read: nothing was applied yet
    {
        return LoadResult {};
    }
}
} // namespace

LoadResult loadState (const void* data, size_t size, ParamValues& inOut) noexcept
{
    return loadImpl (data, size, inOut, nullptr);
}

LoadResult loadStateWithContent (const void* data, size_t size, ParamValues& inOut, StateContent& contentInOut) noexcept
{
    return loadImpl (data, size, inOut, &contentInOut);
}

LoadResult loadStateObject (const void* data, size_t size, ParamValues& inOut, StateContent* contentInOut, size_t& consumed) noexcept
{
    return loadImpl (data, size, inOut, contentInOut, &consumed);
}
} // namespace synthyboy
