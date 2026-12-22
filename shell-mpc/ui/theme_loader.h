// SynthyBoy - MPC plugin-drawn layer: runtime theme token loader (components/colors.json + components/sizes.json).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>

#include "../list_container.h"
#include "theme.h"
#include "theme_json.h"

namespace synthyboy_mpc { namespace ui { namespace theme {

namespace loader_detail
{

constexpr size_t kMaxThemeFileBytes = 1024u * 1024u;

inline bool parseHexRgb (const std::string& s, uint32_t& out) noexcept
{
    if (s.size() != 7 || s[0] != '#')
        return false;
    uint32_t v = 0;
    for (size_t i = 1; i < 7; ++i)
    {
        const char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<uint32_t> (c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t> (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t> (c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

inline bool readSmallFile (const char* shortName, const std::string& path, std::string& out, std::string& error) noexcept
{
    try
    {
        if (path.empty())
        {
            error = std::string (shortName) + ": empty path";
            return false;
        }
        std::error_code ec;
        if (! std::filesystem::is_regular_file (path, ec) || ec)
        {
            error = std::string (shortName) + ": missing or not a file (" + path + ")";
            return false;
        }
        const auto sz = std::filesystem::file_size (path, ec);
        if (ec || sz == 0 || sz > kMaxThemeFileBytes)
        {
            error = std::string (shortName) + ": invalid size (" + path + ")";
            return false;
        }
        std::FILE* f = std::fopen (path.c_str(), "rb");
        if (f == nullptr)
        {
            error = std::string (shortName) + ": cannot open (" + path + ")";
            return false;
        }
        out.assign (static_cast<size_t> (sz), '\0');
        const size_t got = std::fread (&out[0], 1, out.size(), f);
        const int readErr = std::ferror (f);
        std::fclose (f);
        if (readErr != 0 || got == 0)
        {
            out.clear();
            error = std::string (shortName) + ": read failed (" + path + ")";
            return false;
        }
        out.resize (got);
        return true;
    }
    catch (...)
    {
        error = std::string (shortName) + ": out of memory reading file";
        return false;
    }
}

inline bool readColor (const json::Doc& doc, int objIdx, const char* key, uint32_t& out, std::string& error)
{
    const int n = doc.find (objIdx, key);
    if (n < 0 || doc.nodes[static_cast<size_t> (n)].type != json::Type::String)
    {
        error = std::string ("colors.json: missing or non-string token ") + key;
        return false;
    }
    if (! parseHexRgb (doc.text (doc.nodes[static_cast<size_t> (n)].str), out))
    {
        error = std::string ("colors.json: invalid #RRGGBB for ") + key;
        return false;
    }
    return true;
}

inline bool readListContainer (const json::Doc& doc, int objIdx, listcontainer::Kind& out, std::string& error)
{
    const int n = doc.find (objIdx, "list.container");
    if (n < 0 || doc.nodes[static_cast<size_t> (n)].type != json::Type::String
        || ! listcontainer::parse (doc.text (doc.nodes[static_cast<size_t> (n)].str).c_str(), out))
    {
        error = "sizes.json: token list.container must be \"panel\" or \"popup\"";
        return false;
    }
    return true;
}

/** The face named in sizes.json (the names of sdf::Face). */
inline bool parseFace (const char* name, overlay::sdf::Face& out)
{
    static constexpr struct { const char* name; overlay::sdf::Face face; } kFaces[] = {
        { "regular", overlay::sdf::Face::regular }, { "bold", overlay::sdf::Face::bold } };
    for (const auto& f : kFaces)
        if (std::strcmp (f.name, name) == 0)
        {
            out = f.face;
            return true;
        }
    return false;
}

inline bool readNumber (const json::Doc& doc, int objIdx, const char* lookKey, const char* field, double& out, std::string& error)
{
    const int n = doc.find (objIdx, field);
    if (n < 0 || doc.nodes[static_cast<size_t> (n)].type != json::Type::Number)
    {
        error = lookKey[0] != '\0'
                    ? (std::string ("sizes.json: missing or non-numeric token ") + lookKey + "." + field)
                    : (std::string ("sizes.json: missing or non-numeric token ") + field);
        return false;
    }
    const double v = doc.nodes[static_cast<size_t> (n)].number;
    if (! std::isfinite (v))
    {
        error = std::string ("sizes.json: non-finite number for ") + field;
        return false;
    }
    out = v;
    return true;
}

inline bool populateLookColors (const json::Doc& doc, int colorsObj, const char* lookName, Look& out, std::string& error)
{
    struct ColorField { const char* name; uint32_t Look::* member; };
    static constexpr ColorField kScalarColors[] = {
        { "bg0",       &Look::bg0 },
        { "bg1",       &Look::bg1 },
        { "panel0",    &Look::panel0 },
        { "panel1",    &Look::panel1 },
        { "keyline",   &Look::keyline },
        { "keylineHi", &Look::keylineHi },
        { "track",     &Look::track },
        { "grid",      &Look::grid },
        { "text",      &Look::text },
        { "textDim",   &Look::textDim },
        { "textFaint", &Look::textFaint },
        { "onBright",  &Look::onBright },
        { "q",         &Look::q },
        { "negative",  &Look::negative },
    };
    for (const ColorField& f : kScalarColors)
    {
        const std::string key = std::string ("theme.") + lookName + "." + f.name;
        if (! readColor (doc, colorsObj, key.c_str(), out.*(f.member), error))
            return false;
    }

    auto readArray = [&] (const char* field, uint32_t* dst, int count) -> bool
    {
        for (int i = 0; i < count; ++i)
        {
            const std::string key = std::string ("theme.") + lookName + "." + field + "." + std::to_string (i);
            if (! readColor (doc, colorsObj, key.c_str(), dst[i], error))
                return false;
        }
        return true;
    };

    return readArray ("flow", out.flow, 4)
        && readArray ("inst", out.inst, 5)
        && readArray ("src", out.src, kNumSources)
        && readArray ("env", out.env, 2)
        && readArray ("lfo", out.lfo, 2)
        && readArray ("filter", out.filter, 2);
}

inline bool populateLookSizes (const json::Doc& doc, int sizesObj, const char* lookName, Look& out, std::string& error)
{
    const std::string lookKey = std::string ("theme.") + lookName;
    const int lookObj = doc.find (sizesObj, lookKey.c_str());
    if (lookObj < 0 || doc.nodes[static_cast<size_t> (lookObj)].type != json::Type::Object)
    {
        error = "sizes.json: missing " + lookKey + " object";
        return false;
    }

    struct FloatField { const char* name; float Look::* member; };
    static constexpr FloatField kFloatFields[] = {
        { "curve",     &Look::curve },
        { "curveHi",   &Look::curveHi },
        { "curveBack", &Look::curveBack },
        { "hair",      &Look::hair },
        { "arcTrack",  &Look::arcTrack },
        { "arcValue",  &Look::arcValue },
        { "arcMod",    &Look::arcMod },
        { "frame",     &Look::frame },
        { "backGlow",  &Look::backGlow },
        { "afterglow", &Look::afterglow },
        { "fTitle",    &Look::fTitle },
        { "fValue",    &Look::fValue },
        { "fLabel",    &Look::fLabel },
        { "fItem",     &Look::fItem },
        { "fSmall",    &Look::fSmall },
        { "fMin",      &Look::fMin },
        { "rBlock",       &Look::rBlock },
        { "rControl",     &Look::rControl },
        { "rChip",        &Look::rChip },
    };
    for (const FloatField& f : kFloatFields)
    {
        double v = 0.0;
        if (! readNumber (doc, lookObj, lookKey.c_str(), f.name, v, error))
            return false;
        out.*(f.member) = static_cast<float> (v);
    }

    struct FaceField { const char* name; overlay::sdf::Face Look::* member; };
    static constexpr FaceField kFaceFields[] = {
        { "faceTitle", &Look::faceTitle },
        { "faceValue", &Look::faceValue },
        { "faceLabel", &Look::faceLabel },
        { "faceItem",  &Look::faceItem },
        { "faceSmall", &Look::faceSmall },
    };
    for (const FaceField& f : kFaceFields)
    {
        const int n = doc.find (lookObj, f.name);
        overlay::sdf::Face face = overlay::sdf::kDefaultFace;
        if (n < 0 || doc.nodes[static_cast<size_t> (n)].type != json::Type::String || ! parseFace (doc.text (doc.nodes[static_cast<size_t> (n)].str).c_str(), face))
        {
            error = "sizes.json: " + lookKey + "." + f.name + " must be one of regular, bold";
            return false;
        }
        out.*(f.member) = face;
    }

    struct IntField { const char* name; int Look::* member; };
    static constexpr IntField kIntFields[] = {
        { "gap",                 &Look::gap },
        { "pad",                 &Look::pad },
        { "waveViewSwitchMs",    &Look::waveViewSwitchMs },
    };
    for (const IntField& f : kIntFields)
    {
        double v = 0.0;
        if (! readNumber (doc, lookObj, lookKey.c_str(), f.name, v, error))
            return false;
        if (std::floor (v) != v || v < static_cast<double> (std::numeric_limits<int>::min()) || v > static_cast<double> (std::numeric_limits<int>::max()))
        {
            error = "sizes.json: non-integer value for " + lookKey + "." + f.name;
            return false;
        }
        out.*(f.member) = static_cast<int> (v);
    }
    return true;
}

} // namespace loader_detail

/** Parses `colorsPath` and `sizesPath` and populates the native theme and kLook1..3 atomically on success.
    Leaves existing theme storage untouched and sets `error` (naming file and token) on failure. Never throws. */
inline bool loadFromFiles (const std::string& colorsPath, const std::string& sizesPath, std::string& error) noexcept
{
    try
    {
        error.clear();
        std::string colorsText, sizesText;
        if (! loader_detail::readSmallFile ("colors.json", colorsPath, colorsText, error))
            return false;
        if (! loader_detail::readSmallFile ("sizes.json", sizesPath, sizesText, error))
            return false;

        json::Doc colorsDoc, sizesDoc;
        std::string parseErr;
        if (! json::parse (colorsText.data(), colorsText.size(), colorsDoc, parseErr))
        {
            error = "colors.json: " + parseErr;
            return false;
        }
        if (! json::parse (sizesText.data(), sizesText.size(), sizesDoc, parseErr))
        {
            error = "sizes.json: " + parseErr;
            return false;
        }

        const int colorsObj = colorsDoc.find (0, "colors");
        if (colorsObj < 0 || colorsDoc.nodes[static_cast<size_t> (colorsObj)].type != json::Type::Object)
        {
            error = "colors.json: missing colors object";
            return false;
        }
        const int sizesObj = sizesDoc.find (0, "sizes");
        if (sizesObj < 0 || sizesDoc.nodes[static_cast<size_t> (sizesObj)].type != json::Type::Object)
        {
            error = "sizes.json: missing sizes object";
            return false;
        }

        uint32_t canvas = 0;
        if (! loader_detail::readColor (colorsDoc, colorsObj, "surface.canvas", canvas, error))
            return false;

        double pageTitle = 0.0;
        if (! loader_detail::readNumber (sizesDoc, sizesObj, "", "font.page_title", pageTitle, error))
            return false;
        double dialDiameter = 0.0;
        if (! loader_detail::readNumber (sizesDoc, sizesObj, "", "dial.diameter", dialDiameter, error))
            return false;
        listcontainer::Kind container = listcontainer::Kind::panel;
        if (! loader_detail::readListContainer (sizesDoc, sizesObj, container, error))
            return false;

        static const char* const kLookNames[3] = { "neon", "aurora", "plasma" };
        Look looks[3] {};
        for (int i = 0; i < 3; ++i)
        {
            looks[i].name = kLookNames[i];
            if (! loader_detail::populateLookColors (colorsDoc, colorsObj, kLookNames[i], looks[i], error))
                return false;
            if (! loader_detail::populateLookSizes (sizesDoc, sizesObj, kLookNames[i], looks[i], error))
                return false;
        }

        listcontainer::select (container);   // the list container of this process: the token of the package, read once before any instance starts
        kNativeCanvas = canvas;
        kPageTitleSize = static_cast<float> (pageTitle);
        kStandardDialDiameter = static_cast<float> (dialDiameter);
        kLook1 = looks[0];
        kLook2 = looks[1];
        kLook3 = looks[2];
        return true;
    }
    catch (...)
    {
        error = "theme load failed: out of memory";
        return false;
    }
}

/** Loads colors.json and sizes.json from `contentDir`. Never throws. */
inline bool loadFromDir (const std::string& contentDir, std::string& error) noexcept
{
    try
    {
        if (contentDir.empty())
        {
            error = "colors.json: missing Content directory";
            return false;
        }
        return loadFromFiles (contentDir + "/colors.json", contentDir + "/sizes.json", error);
    }
    catch (...)
    {
        error = "theme load failed: out of memory";
        return false;
    }
}

/** Thread-safe one-time startup loader for the plugin process. Loads once on the first successful call;
    returns false with `error` if files are missing or incomplete. Never called on the audio thread or per frame. */
inline bool ensureLoaded (const std::string& contentDir, std::string& error) noexcept
{
    try
    {
        static std::mutex mu;
        static bool loaded = false;
        std::lock_guard<std::mutex> lock (mu);
        if (loaded)
        {
            error.clear();
            return true;
        }
        if (! loadFromDir (contentDir, error))
            return false;
        loaded = true;
        return true;
    }
    catch (...)
    {
        error = "theme load failed";
        return false;
    }
}

}}} // namespace synthyboy_mpc::ui::theme
