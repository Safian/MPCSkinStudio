// SynthyBoy - MPC overlay tests: the faces of the UI font (sdf_font.h): every face has the full sorted glyph table with the arrows and triangles, a face reaches its own rows of the stacked atlas,
// the two weights differ in width and ink, and the face survives the GPU protocol (a Text op carries it, a byte count below 65536 stays whole).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdio>
#include <memory>
#include <string>

#include "../gpu/scene.h"
#include "../scene_cpu.h"
#include "../sdf_font.h"

using namespace synthyboy_mpc::overlay;
namespace sd = synthyboy_mpc::overlay::sdf;

static int g_fails = 0;
static void check (bool ok, const std::string& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (! ok) ++g_fails;
}

static long ink (sd::Face face)
{
    std::unique_ptr<uint32_t[]> cv (new uint32_t[120 * 60] ());
    draw::text (cv.get(), 120, 60, 4.0f, 44.0f, 40.0f, "Hg", 2, 0.0f, face, [] (float, float, float* out) { out[0] = out[1] = out[2] = out[3] = 1.0f; });
    long sum = 0;
    for (int i = 0; i < 120 * 60; ++i)
        sum += static_cast<long> (cv[i] >> 24);
    return sum;
}

int main()
{
    const sd::Face faces[] = { sd::Face::regular, sd::Face::bold };
    for (sd::Face f : faces)
    {
        const std::string name = "face " + std::to_string (static_cast<int> (f));
        bool sorted = true, arrows = true, rows = true;
        for (int i = 1; i < sd::kNumGlyphs; ++i)
            sorted = sorted && sd::kGlyphs[static_cast<int> (f)][i - 1].cp < sd::kGlyphs[static_cast<int> (f)][i].cp;
        for (uint32_t cp : { 0x2190u, 0x2191u, 0x2192u, 0x2193u, 0x25b2u, 0x25b6u, 0x25bcu, 0x25c0u, 0x2026u, 0x151u, 0x171u })
            arrows = arrows && sd::find (cp, f) != nullptr && sd::find (cp, f)->advance > 0.0f;
        for (int i = 0; i < sd::kNumGlyphs; ++i)
        {
            const sd::GlyphData& g = sd::kGlyphs[static_cast<int> (f)][i];
            rows = rows && g.x + g.w <= sd::kAtlasW && g.y + g.h <= sd::kAtlasH;
        }
        check (sorted, name + ": glyph table sorted");
        check (arrows, name + ": arrows, triangles, ellipsis and the Hungarian double accents present");
        check (rows, name + ": every bitmap inside its atlas");
        float v0 = 1e9f, v1 = -1e9f;
        sd::layout ("Hg1", 3, 0.0f, 30.0f, 20.0f, 0.0f, f, [&] (const sd::Quad& q) { v0 = std::min (v0, q.v0); v1 = std::max (v1, q.v1); });
        check (v0 >= static_cast<float> (static_cast<int> (f) * sd::kAtlasH) && v1 <= static_cast<float> ((static_cast<int> (f) + 1) * sd::kAtlasH), name + ": quads stay in the face's rows");
        check (ink (f) > 0, name + ": draws ink");
    }
    check (sd::textWidth ("Wave", 20.0f, 0.0f, sd::Face::bold) > sd::textWidth ("Wave", 20.0f, 0.0f, sd::Face::regular), "Bold is wider than Regular");
    check (ink (sd::Face::bold) > ink (sd::Face::regular), "Bold has more ink than Regular");
    check (sd::textWidth ("Wave", 20.0f) == sd::textWidth ("Wave", 20.0f, 0.0f, sd::Face::bold), "the default face is Bold");

    static gpu::SceneData data;
    gpu::SceneBuilder sb (data);
    sb.text (10.0f, 20.0f, 16.0f, "Attack", 0xffffffffu, 0.0f, -1, sd::Face::regular);
    sb.text (10.0f, 40.0f, 16.0f, "Level", 0xffffffffu);
    gpu::TextGeom a, b;
    check (gpu::textGeom (data.ops[0], a) && a.face == sd::Face::regular && a.length == 6, "Text op: Regular face and byte count survive");
    check (gpu::textGeom (data.ops[1], b) && b.face == sd::kDefaultFace && b.length == 5, "Text op: default face is Bold");
    check (gpu::textString (data, data.ops[0]) == "Attack", "Text op: the string is read back");
    std::printf ("%d failed\n", g_fails);
    return g_fails ? 1 : 0;
}
