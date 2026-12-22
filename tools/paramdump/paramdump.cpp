// SynthyBoy - paramdump: the whole parameter table as JSON, the machine readable description of the parameters
// (docs/ARCHITECTURE.md R4). docs/params.json is this output.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   synthyboy_paramdump            writes the parameter table JSON to stdout
//
// Keys: key, id, name, group, min, max, default, scale (linear | exp_skew | stepped), skew, interval, decimals, unit,
// flags, choices (stepped parameters with a name list) or choiceSet ("modSource" | "modDestination", the lists are at the top
// of the document), modulatable (1-based choice value of the parameter in the destination list, 0 = not a destination),
// supported (the engine acts on it). Floats are "%.9g" (exact, locale independent).

#include <cstdio>
#include <cstring>
#include <string>

#include "number.h"
#include "synthyboy/engine.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/state.h"

using namespace synthyboy;

namespace
{
std::string quote (const char* text)
{
    std::string s = "\"";
    for (const char* p = text; *p != '\0'; ++p)
    {
        const unsigned char c = static_cast<unsigned char> (*p);
        if (c == '"' || c == '\\')
        {
            s += '\\';
            s += static_cast<char> (c);
        }
        else if (c < 0x20)
        {
            char buf[8];
            std::snprintf (buf, sizeof buf, "\\u%04x", c);
            s += buf;
        }
        else
        {
            s += static_cast<char> (c);
        }
    }
    s += '"';
    return s;
}

std::string num (float v)
{
    char buf[32];
    number::formatG9 (v, buf, sizeof buf);
    return buf;
}

const char* scaleName (Scale s)
{
    switch (s)
    {
        case Scale::linear:   return "linear";
        case Scale::exp_skew: return "exp_skew";
        case Scale::stepped:  return "stepped";
    }
    return "?";
}

const char* unitName (Unit u)
{
    switch (u)
    {
        case Unit::none:     return "none";
        case Unit::dB:       return "dB";
        case Unit::Hz:       return "Hz";
        case Unit::ms:       return "ms";
        case Unit::percent:  return "percent";
        case Unit::semitone: return "semitone";
        case Unit::cents:    return "cents";
        case Unit::beats:    return "beats";
        case Unit::degrees:  return "degrees";
        case Unit::voices:   return "voices";
    }
    return "?";
}

std::string flagList (uint32_t flags)
{
    std::string s = "[";
    const struct { uint32_t bit; const char* name; } names[] = {
        { kParamAutomatable, "automatable" }, { kParamModulatable, "modulatable" }, { kParamPerNote, "per_note" },
        { kParamHidden, "hidden" },           { kParamStepped, "stepped" },         { kParamEngineSpecific, "engine_specific" }
    };
    bool first = true;
    for (const auto& n : names)
        if ((flags & n.bit) != 0)
        {
            s += first ? "" : ",";
            s += quote (n.name);
            first = false;
        }
    return s + "]";
}

std::string deriveShortLabel (const ParamInfo& p)
{
    std::string name = p.name;
    const char* prefixes[] = {
        "Osc 1 Sample ", "Osc 2 Sample ", "Osc 3 Sample ",
        "Osc 1 Warp 2 ", "Osc 2 Warp 2 ", "Osc 3 Warp 2 ",
        "Master ", "Filter 1 ", "Filter 2 ", "FX Filter ", "FX ", "Filter ",
        "Osc 1 ", "Osc 2 ", "Osc 3 ", "Noise ", "Envelope 1 ", "Envelope 2 ",
        "Envelope 3 ", "Envelope 4 ", "Envelope 5 ", "Envelope 6 ",
        "Env 1 ", "Env 2 ", "Env 3 ", "Env 4 ", "Env 5 ", "Env 6 ",
        "LFO 1 ", "LFO 2 ", "LFO 3 ", "LFO 4 ", "LFO 5 ", "LFO 6 ", "LFO 7 ", "LFO 8 ",
        "LFO 9 ", "LFO 10 ",
        "Random LFO 1 ", "Random LFO 2 ", "Random LFO 3 ", "Random LFO 4 ",
        "Chorus ", "Compressor ", "Delay ", "Distortion ", "EQ ", "Flanger ", "Phaser ", "Reverb ",
        "Hyper Dimension ", "Hyper ", "Dimension ",
        "Utility ", "Bode ", "Convolve ",
        "Splitter L/M/H ", "Splitter L/H ", "Splitter M/S ",
        "Bus 1 ", "Bus 2 ", "Direct ", "Main ",
        "Mod 01 ", "Mod 02 ", "Mod 03 ", "Mod 04 ", "Mod 05 ", "Mod 06 ", "Mod 07 ", "Mod 08 ",
        "Mod 09 ", "Mod 10 ", "Mod 11 ", "Mod 12 ", "Mod 13 ", "Mod 14 ", "Mod 15 ", "Mod 16 "
    };
    for (const char* pre : prefixes)
    {
        const size_t len = std::strlen (pre);
        if (name.compare (0, len, pre) == 0)
        {
            name = name.substr (len);
            break;
        }
    }
    if (name.length() > 10)
    {
        const struct { const char* from; const char* to; } abbrevs[] = {
            { "Formant Resonance", "Fmt Reso" },
            { "Formant Transpose", "Fmt Trans" },
            { "Formant Spread", "Fmt Spread" },
            { "Comb Offset", "Comb Off" },
            { "Unison Voices", "Voices" },
            { "Unison Detune", "Detune" },
            { "Unison Spread", "Spread" },
            { "Unison Detune Curve", "Det Curve" },
            { "Unison Stack", "Stack" },
            { "Unison Blend", "Blend" },
            { "Morph Amount", "Morph Amt" },
            { "Morph Spread", "Morph Spd" },
            { "Warp Amount", "Warp Amt" },
            { "Warp Spread", "Warp Spd" },
            { "Frame Spread", "Frame Spd" },
            { "Random Phase", "Rand Phase" },
            { "Attack Curve", "Atk Curve" },
            { "Decay Curve", "Dec Curve" },
            { "Release Curve", "Rel Curve" },
            { "Lower Threshold", "Low Thresh" },
            { "Upper Threshold", "Upper Thr" },
            { "Lower Ratio", "Low Ratio" },
            { "Upper Ratio", "Up Ratio" },
            { "Filter Resonance", "Filt Reso" },
            { "Filter Cutoff", "Filt Cut" },
            { "Filter Blend", "Filt Blend" },
            { "Filter Order", "Filt Order" },
            { "Phase Offset", "Phase Off" },
            { "Chorus Amount", "Chor Amt" },
            { "Chorus Rate", "Chor Rate" },
            { "Low Shelf Cutoff", "Low Cut" },
            { "Low Shelf Gain", "Low Gain" },
            { "High Shelf Cutoff", "High Cut" },
            { "High Shelf Gain", "High Gain" },
            { "Pre High Cut", "Pre High" },
            { "Pre Low Cut", "Pre Low" },
            { "Portamento Time", "Porta Time" },
            { "Portamento Slope", "Porta Slp" },
            { "Portamento Always", "Porta Alw" },
            { "Portamento Scaled", "Porta Scl" },
            { "Velocity Track", "Vel Track" },
            { "Key Track Transpose", "Key Trans" },
            { "Key Track Tune", "Key Tune" },
            { "Key Track", "Key Track" },
            { "Destination", "Dest" },
            { "Wavetable", "Wave" },
            { "Transpose", "Trans" },
            { "Polyphony", "Poly" },
            { "Bend Range", "Bend" },
            { "Pitch Tracking", "Pitch Track" },
            { "Loop Crossfade", "Loop XFade" },
            { "Lock To Tempo", "Lock Tempo" },
            { "Length To BPM", "Len To BPM" },
            { "Length (Beats)", "Length Bts" },
            { "Unison Start", "Uni Start" },
            { "Unison Span", "Uni Span" },
            { "Polarity Left", "Polarity L" },
            { "Polarity Right", "Polarity R" },
            { "Mono Bass Frequency", "Mono Freq" },
            { "Mono Bass", "Mono Bass" },
            { "Mono Input", "Mono In" },
            { "Minimum Phase", "Min Phase" },
            { "Output Scale", "Out Scale" },
            { "MPE Pitch Bend Range", "MPE Bend" },
            { "Concert Pitch A4", "Pitch A4" },
            { "Tuning MTS-ESP Note-On Only", "MTS NoteOn" },
            { "Tuning MTS-ESP", "MTS-ESP" },
            { "Tuning Scale", "Tuning Scl" },
            { "Velocity Curve Legato", "Vel Legato" },
            { "Note Curve Legato", "Note Legato" },
            { "Split Frequency", "Split Freq" },
            { "Low Split Frequency", "Low Split" },
            { "High Split Frequency", "High Split" },
            { "Low Bypass", "Low Byp" },
            { "High Bypass", "High Byp" },
            { "Mid Bypass", "Mid Byp" },
            { "Side Bypass", "Side Byp" },
            { "Scan Lock To Tempo", "Lock Tempo" },
            { "Same Note Mode", "Same Note" },
            { "Voice Steal Priority", "Steal Prio" },
            { "Poly Legato", "Poly Leg" },
            { "Pitch Bend Down Range", "Bend Down" },
            { "Stereo Spread", "Stereo Spd" },
            { "4x Oversampling", "4x Over" },
            { "No Smoothing", "No Smooth" }
        };
        for (const auto& a : abbrevs)
        {
            if (name == a.from)
            {
                name = a.to;
                break;
            }
        }
        if (name.length() > 10)
            name = name.substr (0, 10);
    }
    return name;
}

int dumpParams()
{
    const auto engine = createEngine();

    std::string out;
    out += "{\"format\":\"synthyboy-params\",\"version\":1,\"stateVersion\":" + std::to_string (kStateVersion) + ",\"count\":"
           + std::to_string (paramCount()) + ",\n";

    out += "\"modSources\":[";
    for (size_t k = 0; k < modSourceCount(); ++k)
    {
        const auto& s = modSourceTable()[k];
        out += (k > 0 ? ",\n  " : "\n  ");
        out += "{\"choice\":" + std::to_string (k + 1) + ",\"key\":" + quote (s.key) + ",\"name\":" + quote (s.name)
               + ",\"bipolar\":" + (s.bipolar ? "true" : "false") + "}";
    }
    out += "\n],\n\"modDestinations\":[";
    for (size_t k = 1; k <= modDestinationCount(); ++k)
    {
        const auto& p = paramTable()[modDestinationParamIndex (k)];
        out += (k > 1 ? ",\n  " : "\n  ");
        out += "{\"choice\":" + std::to_string (k) + ",\"key\":" + quote (p.key) + ",\"name\":" + quote (p.name) + "}";
    }
    out += "\n],\n\"params\":[";

    for (size_t i = 0; i < paramCount(); ++i)
    {
        const auto& p = paramTable()[i];
        out += (i > 0 ? ",\n  " : "\n  ");
        out += "{\"key\":" + quote (p.key) + ",\"id\":" + std::to_string (p.id) + ",\"name\":" + quote (p.name) + ",\"group\":" + quote (p.group)
               + ",\"min\":" + num (p.min) + ",\"max\":" + num (p.max) + ",\"default\":" + num (p.def) + ",\"scale\":" + quote (scaleName (p.scale))
               + ",\"skew\":" + num (p.skew) + ",\"interval\":" + num (p.interval) + ",\"decimals\":" + std::to_string (p.decimals)
               + ",\"unit\":" + quote (unitName (p.unit)) + ",\"flags\":" + flagList (p.flags);
        if (p.choiceSet == ChoiceSet::list)
        {
            out += ",\"choices\":[";
            for (size_t k = 0; k < choiceCount (p); ++k)
                out += (k > 0 ? "," : "") + quote (choiceName (p, k));
            out += "]";
        }
        else if (p.choiceSet == ChoiceSet::modSource)
        {
            out += ",\"choiceSet\":\"modSource\"";
        }
        else if (p.choiceSet == ChoiceSet::modDestination)
        {
            out += ",\"choiceSet\":\"modDestination\"";
        }
        out += ",\"modulatable\":" + std::to_string (modDestinationChoiceOf (i)) + ",\"supported\":" + (engine->supportsParam (p.id) ? "true" : "false") + "}";
    }
    out += "\n]}\n";

    std::fputs (out.c_str(), stdout);
    return 0;
}

} // namespace

int main()
{
    return dumpParams();
}
