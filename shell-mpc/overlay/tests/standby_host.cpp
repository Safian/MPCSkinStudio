// SynthyBoy - host tests for standby marker recognition and the remembered-patch fallback.
// The fixture contains the awake XL Play page, its dimmed state, and five other host screens.
// The half-brightness cases use synthetically dimmed patches.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "../geometry.h"
#include "../page_detector.h"
#include "../standby.h"

using namespace synthyboy_mpc::overlay;

#ifndef STANDBY_FIXTURE
#define STANDBY_FIXTURE "shell-mpc/overlay/tests/fixtures/standby_fixtures.bin"
#endif

static int g_fails = 0;
static void check (bool ok, const std::string& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (! ok) ++g_fails;
}

static std::map<std::string, standby::Patch> load()
{
    std::map<std::string, standby::Patch> out;
    FILE* f = std::fopen (STANDBY_FIXTURE, "rb");
    if (! f) return out;
    for (;;)
    {
        unsigned char n = 0;
        if (std::fread (&n, 1, 1, f) != 1) break;
        std::string name (n, ' ');
        uint16_t h4[4];
        if (std::fread (&name[0], 1, n, f) != n || std::fread (h4, 2, 4, f) != 4) break;
        standby::Patch p;
        p.x = h4[0]; p.y = h4[1]; p.w = h4[2]; p.h = h4[3];
        std::vector<unsigned char> d (static_cast<size_t> (p.w) * static_cast<size_t> (p.h) * 3u);
        if (std::fread (d.data(), 1, d.size(), f) != d.size()) break;
        for (size_t i = 0; i + 3 <= d.size(); i += 3)
            p.rgb.push_back ((static_cast<uint32_t> (d[i]) << 16) | (static_cast<uint32_t> (d[i + 1]) << 8) | d[i + 2]);
        out[name] = std::move (p);
    }
    std::fclose (f);
    return out;
}

/** The reference of the host's blur, the long way: one axis, the share of cell u + k that the box [u + 0.5 + shift - width / 2, + width) covers. */
static double refCover (int k)
{
    const double lo = 0.5 + standby::kBlurShift - standby::kBlurWidth / 2.0, hi = lo + standby::kBlurWidth;
    const double a = std::max (lo, static_cast<double> (k)), b = std::min (hi, static_cast<double> (k) + 1.0);
    return b > a ? (b - a) / standby::kBlurWidth : 0.0;
}
/** The blurred channel `sh` of the patch at (x, y); the caller keeps 4 pixels away from the edges. */
static double refBlur (const standby::Patch& p, int x, int y, int sh)
{
    double v = 0.0;
    for (int j = -4; j <= 4; ++j)
        for (int i = -4; i <= 4; ++i)
            v += refCover (i) * refCover (j) * static_cast<double> ((p.rgb[static_cast<size_t> (y + j) * static_cast<size_t> (p.w) + static_cast<size_t> (x + i)] >> sh) & 255u);
    return v;
}
/** The patch as the host would show it dimmed at brightness f (the 4 pixel border keeps the awake pixels times f: it is not compared). */
static standby::Patch dimmedBy (const standby::Patch& awake, double f)
{
    standby::Patch out = awake;
    for (int y = 0; y < awake.h; ++y)
        for (int x = 0; x < awake.w; ++x)
        {
            uint32_t v = 0;
            for (int sh = 0; sh <= 16; sh += 8)
            {
                const bool inner = x >= 4 && y >= 4 && x < awake.w - 4 && y < awake.h - 4;
                const double c = f * (inner ? refBlur (awake, x, y, sh) : static_cast<double> ((awake.rgb[static_cast<size_t> (y) * static_cast<size_t> (awake.w) + static_cast<size_t> (x)] >> sh) & 255u));
                v |= static_cast<uint32_t> (std::min (255.0, std::floor (c + 0.5))) << sh;
            }
            out.rgb[static_cast<size_t> (y) * static_cast<size_t> (awake.w) + static_cast<size_t> (x)] = v;
        }
    return out;
}

/** The patch times f, rounded. */
static standby::Patch scaled (const standby::Patch& p, double f)
{
    standby::Patch out = p;
    for (uint32_t& v : out.rgb)
    {
        uint32_t o = 0;
        for (int sh = 0; sh <= 16; sh += 8)
            o |= static_cast<uint32_t> (std::min (255.0, std::floor (f * static_cast<double> ((v >> sh) & 255u) + 0.5))) << sh;
        v = o;
    }
    return out;
}

/** A primary framebuffer made of patches (UI coordinates, through the shared UI -> panel mapping); everything else reads the plain ground. */
class PatchFrame final : public IFrameSource
{
public:
    int rotation = 270, panelW = 800, panelH = 1280;
    int reads = 0;
    void clear() { pix_.clear(); }
    void put (const standby::Patch& p)
    {
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x)
            {
                int px, py;
                uiPointToPanel (rotation, p.x + x, p.y + y, panelW, panelH, px, py);
                pix_[py * panelW + px] = p.rgb[static_cast<size_t> (y) * static_cast<size_t> (p.w) + static_cast<size_t> (x)];
            }
    }
    /** Only the pixels 4 or more away from every edge of the patch (the part dimmedBy () blurred). */
    void putInner (const standby::Patch& p)
    {
        standby::Patch in;
        in.x = p.x + 4; in.y = p.y + 4; in.w = p.w - 8; in.h = p.h - 8;
        for (int y = 0; y < in.h; ++y)
            for (int x = 0; x < in.w; ++x)
                in.rgb.push_back (p.rgb[static_cast<size_t> (y + 4) * static_cast<size_t> (p.w) + static_cast<size_t> (x + 4)]);
        put (in);
    }
    bool begin (int& w, int& h) override { w = panelW; h = panelH; return true; }
    bool pixel (int px, int py, uint32_t& rgb) noexcept override
    {
        if (px < 0 || py < 0 || px >= panelW || py >= panelH)
            return false;
        ++reads;
        auto it = pix_.find (py * panelW + px);
        rgb = it == pix_.end() ? 0x1e1d1eu : it->second;
        return true;
    }
    void end() noexcept override {}

private:
    std::map<int, uint32_t> pix_;
};

static const char* kParts[3] = { "left", "right", "instance" };
static const char* kOthers[5] = { "prefs", "sidebar", "list", "chorus", "fx" };

static void groupFit (std::map<std::string, standby::Patch>& fx)
{
    for (const char* part : kParts)
    {
        const standby::Patch& awake = fx[std::string ("awake/") + part];
        const standby::Patch& dimmed = fx[std::string ("dimmed/") + part];
        const standby::BlurFit fit = standby::fitBlurred (awake, dimmed);
        std::printf ("      %s: factor %.3f mean %.2f max %.2f contrast %.1f\n", part, fit.factor, fit.meanError, fit.maxError, fit.contrast);
        check (fit.ok && fit.factor == 1.0 && fit.meanError < 1.0 && fit.maxError < 10.0, std::string ("XL capture: the dimmed ") + part + " patch is the blurred awake patch at factor 1 (mean error under 1 level, largest under 10)");
        check (! standby::fitBlurred (awake, awake).ok, std::string ("the sharp awake ") + part + " patch is not a dimmed one");
        for (const char* other : kOthers)
        {
            const standby::BlurFit no = standby::fitBlurred (awake, fx[std::string (other) + "/" + part]);
            check (! no.ok, std::string ("XL capture: the host picture '") + other + "' does not fit at the " + part + " patch");
        }
        const standby::BlurFit half = standby::fitBlurred (awake, dimmedBy (awake, 0.49));
        check (half.ok && half.factor == standby::kDimFactor && half.maxError < 1.5, std::string ("half brightness (0.49, the Key 61's) fits at the ") + part + " patch and snaps to kDimFactor");
        const standby::BlurFit f70 = standby::fitBlurred (awake, dimmedBy (awake, 0.70));
        check (f70.ok && std::fabs (f70.factor - 0.70) < 0.01, std::string ("a brightness between (0.70) is reported as measured at the ") + part + " patch");
        check (! standby::fitBlurred (awake, dimmedBy (awake, 0.20)).ok, std::string ("factor 0.20 is below kMinFactor: refused (") + part + ")");
    }
    {
        const standby::Patch& awake = fx["awake/left"];
        standby::Patch moved = fx["dimmed/left"];
        moved.x += 1;
        check (! standby::fitBlurred (awake, moved).ok, "patches of different rectangles never fit");
        standby::Patch shortOne = fx["dimmed/left"];
        shortOne.rgb.pop_back();
        check (! standby::fitBlurred (awake, shortOne).ok && ! standby::fitBlurred (standby::Patch(), standby::Patch()).ok, "a patch whose pixel count is not w * h, and empty patches, never fit");
        standby::Patch flat = awake, flatDim = awake;
        for (uint32_t& v : flat.rgb) v = 0x1e1d1eu;
        for (uint32_t& v : flatDim.rgb) v = 0x0f0e0fu;
        const standby::BlurFit ff = standby::fitBlurred (flat, flatDim);
        check (! ff.ok && ff.contrast < standby::kBlurMinContrast, "a flat patch is no evidence (contrast below kBlurMinContrast), although one factor explains it");
        standby::Patch black = awake;
        for (uint32_t& v : black.rgb) v = 0u;
        check (! standby::fitBlurred (black, black).ok, "an all black awake patch never fits (no division by zero)");
        standby::Patch small;
        small.x = 0; small.y = 0; small.w = 8; small.h = 8;
        small.rgb.assign (64, 0x808080u);
        check (! standby::fitBlurred (small, small).ok, "a patch with no pixel 4 away from every edge never fits");
    }
}

static void groupDetector (std::map<std::string, standby::Patch>& fx)
{
    // two views: the Play view as the captured build had it (markers at screen y 134), and a second one elsewhere (never on screen here)
    static const MarkerSpec markers[4] = { { { 33, 134, 6, 6 }, 0x723a2cu }, { { 1241, 134, 6, 6 }, 0x3a7264u }, { { 33, 400, 6, 6 }, 0x2c3a72u }, { { 1241, 400, 6, 6 }, 0x64723au } };
    static const Rect instances[2] = { { 45, 134, 6, 6 }, { 45, 400, 6, 6 } };
    auto show = [&] (PatchFrame& fr, const std::string& grab)
    {
        fr.clear();
        for (const char* part : kParts)
            fr.put (fx[grab + "/" + part]);
    };
    {
        PatchFrame fr;
        PageDetector det (fr, markers, 2, instances);
        show (fr, "dimmed");
        check (det.blurLook (0, 270, 0, false).ok, "blurLook: the known dimmed Play markers identify the page before an awake capture");
        show (fr, "awake");
        check (det.check (270).view == 0, "the awake capture is the Play view");
        check (! det.blurLook (0, 270, 0, false).ok, "blurLook: the sharp awake picture is not dimmed");
        show (fr, "dimmed");
        check (det.check (270).view == -1, "the dimmed capture has no awake markers");
        const PageDetector::BlurLook look = det.blurLook (0, 270, 0, false);
        check (look.ok && look.measured && look.factor == 1.0, "blurLook: the dimmed capture is the held Play view, factor 1 (the XL only blurs)");
        check (! det.blurLook (1, 270, 0, false).ok && ! det.blurLook (-1, 270, 0, false).ok && ! det.blurLook (2, 270, 0, false).ok, "blurLook: another view, and views outside the table, are not the remembered one");
        check (! det.blurLook (0, 90, 0, false).ok, "blurLook: another rotation than the remembered one is no evidence");
        for (const char* other : kOthers)
        {
            show (fr, other);
            det.check (270);
            check (! det.blurLook (0, 270, 0, false).ok && ! det.blurLook (0, 270, 0, true).ok, std::string ("blurLook: the host picture '") + other + "' is not the dimmed Play view");
        }
        show (fr, "dimmed");
        check (det.blurLook (0, 270, 0, false).ok, "blurLook: the awake patches stay remembered across checks that see no view");

        // the Key 61: blurred and at half brightness (the XL's dimmed capture times 0.49: the three patches overlap, so they must come from one picture)
        fr.clear();
        for (const char* part : kParts)
            fr.put (scaled (fx[std::string ("dimmed/") + part], 0.49));
        const PageDetector::BlurLook half = det.blurLook (0, 270, 0, false);
        check (half.ok && half.factor == standby::kDimFactor, "blurLook: half brightness and blurred: held, factor kDimFactor");

        // another instance's page: its instance picture has another colour
        standby::Patch otherInstance = fx["awake/instance"];
        for (int y = 12; y < 18; ++y)
            for (int x = 12; x < 18; ++x)
                otherInstance.rgb[static_cast<size_t> (y) * static_cast<size_t> (otherInstance.w) + static_cast<size_t> (x)] ^= 0x00ff00u;
        show (fr, "dimmed");
        fr.putInner (dimmedBy (otherInstance, 1.0));
        check (! det.blurLook (0, 270, 0, false).ok, "blurLook: the dimmed page of another instance (another instance picture) is refused");

        // the markers disagree on the brightness
        show (fr, "dimmed");
        fr.put (scaled (fx["dimmed/right"], 0.6));
        check (! det.blurLook (0, 270, 0, false).ok, "blurLook: patches at different brightness (1.0 and 0.6) are not one dimmed picture");

        // the host's Q-Link panel over the right marker
        show (fr, "dimmed");
        standby::Patch panel = fx["dimmed/right"];
        for (uint32_t& v : panel.rgb) v = 0x1e1d1eu;
        fr.put (panel);
        check (det.blurLook (0, 270, 0, true).ok, "blurLook: the right marker may lie under the host's panel: the left marker and the instance picture decide");
        check (! det.blurLook (0, 270, 0, false).ok, "blurLook: ... but only when the panel may be there");
        standby::Patch gone = fx["dimmed/left"];
        for (uint32_t& v : gone.rgb) v = 0x1e1d1eu;
        fr.put (gone);
        check (! det.blurLook (0, 270, 0, true).ok, "blurLook: without the left marker nothing holds the page");
    }
    {
        // remembered while the right marker was under the panel: the right patch is not known, the other two decide
        PatchFrame fr;
        PageDetector det (fr, markers, 2, instances);
        show (fr, "awake");
        // the panel's look: the black line at x 1024 and 1025 over the height, the fill right of it (PageDetector::kPanelLineX, kPanelFillRgb)
        standby::Patch line;
        line.x = 1020; line.y = 0; line.w = 260; line.h = 760;
        line.rgb.assign (static_cast<size_t> (line.w) * static_cast<size_t> (line.h), 0x1e1d1eu);
        for (int y = 0; y < line.h; ++y)
        {
            for (int x = 0; x < 4; ++x) line.rgb[static_cast<size_t> (y) * 260u + static_cast<size_t> (x)] = 0x404040u;
            line.rgb[static_cast<size_t> (y) * 260u + 4u] = 0u;
            line.rgb[static_cast<size_t> (y) * 260u + 5u] = 0u;
        }
        fr.put (line);
        const Detection d = det.check (270);
        check (d.view == 0 && d.qlinkPanel, "awake with the host's panel over the right marker: the Play view, by the panel rule");
        show (fr, "dimmed");
        check (det.blurLook (0, 270, 0, false).ok, "blurLook: the right patch was never seen awake: the left marker and the instance picture decide");
    }
    {
        // markers next to the screen's edges: the remembered patch is cut at the edge, the page is still held
        static const MarkerSpec edge[2] = { { { 2, 300, 6, 6 }, 0x723a2cu }, { { 1272, 300, 6, 6 }, 0x3a7264u } };
        PatchFrame fr;
        PageDetector det (fr, edge, 1);
        standby::Patch a[2];
        for (int m = 0; m < 2; ++m)
        {
            a[m].x = m == 0 ? 0 : 1260; a[m].y = 288; a[m].w = 20; a[m].h = 30;
            a[m].rgb.assign (600, 0x1e1d1eu);
            for (int y = 12; y < 18; ++y)
                for (int x = 0; x < 6; ++x)
                    a[m].rgb[static_cast<size_t> (y) * 20u + static_cast<size_t> (edge[m].rect.x - a[m].x + x)] = edge[m].rgb;
            fr.put (a[m]);
        }
        check (det.check (270).view == 0, "markers 2 pixels from the left and the right edge: the view is on screen");
        fr.clear();
        fr.put (dimmedBy (a[0], 0.49));
        fr.put (dimmedBy (a[1], 0.49));
        const PageDetector::BlurLook e = det.blurLook (0, 270, kSlotUnknown, false);
        check (e.ok && e.factor == standby::kDimFactor, "blurLook: patches cut at the screen's edge still hold the page (half brightness)");
    }
    {
        // a detector without instance pictures: both markers decide
        PatchFrame fr;
        PageDetector det (fr, markers, 2);
        show (fr, "awake");
        check (det.check (270).view == 0, "no instance pictures: the awake capture is the Play view");
        show (fr, "dimmed");
        check (det.blurLook (0, 270, kSlotUnknown, false).ok, "blurLook: no instance pictures: the two markers decide");
        // reading costs a bounded number of pixels
        fr.reads = 0;
        det.blurLook (0, 270, kSlotUnknown, false);
        check (fr.reads <= 2 * (4 + 13 + 30 * 30), "blurLook: bounded background, marker and patch reads for two markers");
    }
}

int main()
{
    std::map<std::string, standby::Patch> fx = load();
    check (fx.size() == 21, "the fixture has 7 grabs x 3 patches");
    if (fx.size() == 21)
    {
        groupFit (fx);
        groupDetector (fx);
    }
    std::printf ("%s (%d failed)\n", g_fails == 0 ? "ALL PASS" : "FAILED", g_fails);
    return g_fails == 0 ? 0 : 1;
}
