// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// Desktop preview: existing GPU scene producers, existing CPU raster backend.
#include <array>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "../../shell-mpc/ui/display.h"
#include "../../shell-mpc/ui/lfo_display.h"
#include "../../shell-mpc/ui/env_graph.h"
#include "../../shell-mpc/ui/filter_display.h"
#include "../../shell-mpc/ui/fx_display.h"
#include "../../shell-mpc/ui/theme_loader.h"
#include "../../shell-mpc/overlay/scene_cpu.h"
#include "../../shell-mpc/overlay/osc_model.h"
#include "../../shell-mpc/overlay/lfo_layout.h"
#include "../../shell-mpc/overlay/filter_geometry.h"
#include "../../shell-mpc/overlay/env_ui.h"
#include "../../shell-mpc/ui/play_rows.h"
#include "synthyboy/filter_response.h"
#include "synthyboy/params.h"
#include "synthyboy/lfo_display.h"

namespace ui = synthyboy_mpc::ui;

/** Engine state of the previewed screen: plain values by engine key, read from a text file of `key value` lines ("@instance N" names the envelope / oscillator / LFO / filter the screen shows).
    The scene producers below take it the way the plugin's pages do (overlay/env_ui.h shapeOf, filter_ui.h, osc_ui.h). */
struct EngineState
{
    synthyboy::ParamValues values = synthyboy::ParamValues::defaults();
    int instance = 1;
    bool loaded = false;

    bool load (const char* path)
    {
        std::ifstream in (path);
        if (! in) return false;
        std::string key;
        double value = 0.0;
        for (std::string line; std::getline (in, line);)
        {
            std::istringstream parts (line);
            if (! (parts >> key >> value)) continue;
            if (key == "@instance") { instance = std::max (1, static_cast<int> (value)); continue; }
            if (const auto* info = synthyboy::findParamByKey (key.c_str()))
            {
                const int index = synthyboy::findParamIndex (info->id);
                if (index >= 0) values.plain[index] = static_cast<float> (value);
            }
        }
        loaded = true;
        return true;
    }
    const synthyboy::ParamInfo* info (const std::string& key) const { return synthyboy::findParamByKey (key.c_str()); }
    float plain (const std::string& key, float fallback = 0.0f) const
    {
        const auto* p = info (key);
        const int index = p != nullptr ? synthyboy::findParamIndex (p->id) : -1;
        return index >= 0 ? values.plain[index] : fallback;
    }
    void set (const std::string& key, float value)
    {
        const auto* p = info (key);
        const int index = p != nullptr ? synthyboy::findParamIndex (p->id) : -1;
        if (index >= 0) values.plain[index] = value;
    }
};

/** One cycle of a built-in wavetable at frame 0 (params.json oscN.wavetable choices 0 .. 3: Sine, Saw, Square, Triangle; the others are shown as the sine until a table builder is linked). */
static float wavetableAt (int table, double x)
{
    switch (table)
    {
        case 1: return static_cast<float> (2.0 * x - 1.0);
        case 2: return x < 0.5 ? 1.0f : -1.0f;
        case 3: return static_cast<float> (x < 0.25 ? 4.0 * x : (x < 0.75 ? 2.0 - 4.0 * x : 4.0 * x - 4.0));
        default: return static_cast<float> (std::sin (6.283185307179586 * x));
    }
}
namespace ov = synthyboy_mpc::overlay;

// The pinned reference takes four flags, newer local references three: accept either.
template <typename R> static auto lfoDisplay (const R& tab, int) -> decltype (ov::lfolayout::full (tab, false, false, false).display)
{ return ov::lfolayout::full (tab, false, false, false).display; }
template <typename R> static auto lfoDisplay (const R& tab, long) -> decltype (ov::lfolayout::full (tab, false, false).display)
{ return ov::lfolayout::full (tab, false, false).display; }

int main (int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--help")
    {
        std::puts("synthyboy_skin_preview osc|lfo|env|filter|fx-eq|fx-compressor|fx-delay|fx-distortion|fx-reverb|fx-chorus|fx-flanger|fx-phaser|fx-hyperdim|fx-utility|fx-bode|fx-convolve WIDTH HEIGHT VALUE COLORS_JSON SIZES_JSON LOOK\nOutputs premultiplied RGBA bytes on stdout; VALUE 0..1, LOOK 1..3.");
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--geometry")
    {
        const std::string kind = argv[2];
        const ui::Rect tab{0, 0, ov::EnvUi::kCanvasW, ov::EnvUi::kTabH};
        ui::Rect r{};
        if (kind == "osc" || kind == "noise") r = ov::oscmodel::abcpage::kDisplay;
        else if (kind == "lfo") r = lfoDisplay(tab, 0);
        else if (kind == "filter")
        {
            ov::FilterGeometry geo;
            geo.setPageMode(true); geo.setSubTabPage(true); geo.place(tab);
            r = geo.displayRect();
        }
        else if (kind == "env")
        {
            auto env = std::make_unique<ov::EnvUi>();
            r = env->previewFullGraphRect();
            r.y -= ov::EnvUi::kTabY;
        }
        else if (kind.rfind("play-", 0) == 0)
        {
            // The three thirds of the Play page (OscUi kCompactX/W, EnvUi kCompactX/W, LfoUi kCompactX/W; tab y = 110 + 4, height 628 - 8): the display of each is ui/play_rows.h displayRect.
            const bool o = kind == "play-osc", e = kind == "play-env";
            if (! o && ! e && kind != "play-lfo") return 2;
            r = ui::playrows::displayRect (ui::Rect{ o ? 8 : e ? 440 : 858, 110 + 4, o ? 420 : e ? 400 : 408, 628 - 8 });
            r.y -= 110;
        }
        else if (kind.rfind("fx-", 0) == 0) r = ui::Rect{16, 340 - 110, 530, 340}; // the display aperture of the FX panel (components/sizes.json fx_panel.display_rect, screen y; tab y = screen y - 110)
        else return 2;
        if (r.empty()) return 3;
        std::printf("[%d,%d,%d,%d]\n", r.x, r.y, r.w, r.h);
        return 0;
    }
    if (argc != 8 && argc != 9) return 2; // kind width height normalized-value colors sizes look [engine-state-file]
    EngineState engine;
    if (argc == 9 && ! engine.load (argv[8])) { std::fprintf (stderr, "cannot read the engine state\n"); return 3; }
    const std::string kind = argv[1];
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]), look = std::atoi(argv[7]);
    const double value = std::atof(argv[4]);
    if (w < 120 || h < 100 || w > 1280 || h > 800 || !std::isfinite(value) || value < 0 || value > 1 || look < 1 || look > 3) return 2;
    std::string error;
    if (!ui::theme::loadFromFiles(argv[5], argv[6], error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 3; }
    ui::theme::setLook(look);
    auto scene = std::make_unique<ov::gpu::SceneData>();
    ov::gpu::SceneBuilder sb(*scene);
    sb.begin(ov::gpu::kKindUi, 0, w, h);
    sb.clear(0);
    const ui::Rect rect{0, 0, w, h};
    std::array<float, 256> points{};
    if (kind == "osc")
    {
        // Engine state: the built-in table of oscN.wavetable at frame 0 shifted by oscN.phase; without state an illustration sine.
        const std::string pre = "osc" + std::to_string (engine.instance) + ".";
        const int table = engine.loaded ? static_cast<int> (std::lround (engine.plain (pre + "wavetable"))) : 0;
        const double shift = engine.loaded ? engine.plain (pre + "phase") / 360.0 : value;
        for (size_t i = 0; i < points.size(); ++i)
        {
            double x = double(i) / (points.size()-1) + shift;
            x -= std::floor (x);
            points[i] = wavetableAt (table, x);
        }
        ui::display::Data d;
        d.kind = ui::display::Data::Kind::Wave; d.cycle = points.data(); d.n = int(points.size());
        d.colour = ui::theme::L().flow[0];
        ui::display::draw(sb, rect, d);
    }
    else if (kind == "noise")
    {
        // overlay/osc_display.h: the noise picture of the colour noise.sample, dimmed (ui/display.h Kind::Noise `dim`) while noise.on is off.
        ui::display::Data d;
        d.kind = ui::display::Data::Kind::Noise;
        const auto* sample = engine.info ("noise.sample");
        const auto colour = engine.loaded ? engine.plain ("noise.sample")
            : sample ? sample->min + value * (sample->max - sample->min) : 0.0;
        d.noiseColour = static_cast<int> (std::lround (colour));
        d.dim = engine.loaded && engine.plain ("noise.on") < 0.5f;
        d.colour = ui::theme::L().flow[0];
        ui::display::draw(sb, rect, d);
    }
    else if (kind == "lfo")
    {
        if (engine.loaded)
        {
            // core/src/lfo_display.cpp: the engine's own shape code (shape, swing, direction, phase knob, sync type, smoothing) over one cycle
            synthyboy::LfoDisplay::Request request;
            request.lfo = engine.instance;
            synthyboy::LfoDisplay::compute (engine.values, nullptr, request, points.data(), static_cast<int>(points.size()));
        }
        else
            for (size_t i = 0; i < points.size(); ++i)
                points[i] = ui::lfodisplay::restPath(2, float(i) / (points.size()-1));
        ui::lfodisplay::Data d;
        d.kind = ui::lfodisplay::Data::Kind::Shape; d.y = points.data(); d.n = int(points.size());
        const std::string pre = "lfo" + std::to_string (engine.instance) + ".";
        d.phase = engine.loaded ? engine.plain (pre + "phase") / 360.0f : float(value);
        ui::lfodisplay::draw(sb, rect, d);
    }
    else if (kind == "env")
    {
        ui::EnvGraph graph;
        graph.place(rect);
        if (engine.loaded)
        {
            // overlay/env_ui.h shapeOf: normalised stage times, the sustain level and the three curves of envelope N.
            const std::string pre = "env" + std::to_string (engine.instance) + ".";
            static const char* const kTime[5] = { "delay", "attack", "hold", "decay", "release" };
            auto& s = graph.state.shape;
            for (int i = 0; i < 5; ++i)
            {
                const auto* p = engine.info (pre + kTime[i]);
                if (p == nullptr) continue;
                s.maxMs[i] = p->max;
                s.skew[i] = p->skew;
                s.timeMs[i] = engine.plain (pre + kTime[i]);
                s.t[i] = synthyboy::toNormalised (*p, static_cast<float> (s.timeMs[i]));
            }
            s.sustain = std::clamp (engine.plain (pre + "sustain") / 100.0, 0.0, 1.0);
            static const char* const kCurve[3] = { "attack_curve", "decay_curve", "release_curve" };
            for (int i = 0; i < 3; ++i) s.curve[i] = engine.plain (pre + kCurve[i]);
        }
        else graph.state.shape.sustain = value;
        graph.draw(sb);
    }
    else if (kind == "filter")
    {
        ui::FilterDisplay graph;
        graph.placeGraph(rect, {}, {});
        const std::string pre = "filter" + std::to_string (engine.instance) + ".";
        auto values = engine.values;
        engine.set (pre + "on", 1.0f);
        values = engine.values;
        synthyboy::FilterResponse response(48000.0);
        synthyboy::FilterResponse::Request req;
        req.filter = engine.instance;
        if (engine.loaded)
        {
            // overlay/filter_ui.h: the response of the filter as its knobs stand (no modulation).
            req.cutoffHz = engine.plain (pre + "cutoff", 12000.0f);
            req.resonancePercent = engine.plain (pre + "resonance", 20.0f);
        }
        else
        {
            req.cutoffHz = float(ui::FilterDisplay::hzOfNorm(value));
            req.resonancePercent = 20.0f;
        }
        if (!response.compute(values, req, points.data(), int(points.size()))) return 4;
        graph.state.cutoffHz = *req.cutoffHz; graph.state.resonancePct = *req.resonancePercent;
        graph.state.activeFilter = engine.instance;
        if (engine.loaded) graph.state.liveCutoffHz = *req.cutoffHz;   // ui/filter_display.h: the live (modulated) cutoff line is drawn by the plugin; without a sounding voice it rests on the base cutoff
        graph.state.curve1 = points.data(); graph.state.numPoints1 = int(points.size());
        graph.draw(sb);
        if (engine.loaded) graph.drawLive(sb);   // the live pass is separate in the overlay (uncached)
    }
    else if (kind.rfind("fx-", 0) == 0)
    {
        // The graph the host cannot draw: ui::FxDisplay with its engine models; VALUE drives one headline parameter of the effect.
        ui::FxDisplay graph;
        const std::string fx = kind.substr(3);
        const float v = float(value);
        if (fx == "eq")
        {
            graph.setKind(ui::FxDisplay::Kind::Eq, "EQUALIZER");
            graph.eq.mid.gainDb = (v * 2.0f - 1.0f) * 18.0f;
            graph.eq.low.freq = 120.0f; graph.eq.mid2.freq = 3500.0f; graph.eq.high.freq = 9000.0f;
        }
        else if (fx == "compressor")
        {
            graph.setKind(ui::FxDisplay::Kind::Compressor, "COMPRESSOR");
            graph.comp.bands = 1;
            graph.comp.band[1].upperRatio = v;
        }
        else if (fx == "delay")
        {
            graph.setKind(ui::FxDisplay::Kind::Delay, "ECHOES");
            graph.delay.feedback = v * 0.9f;
        }
        else if (fx == "distortion")
        {
            graph.setKind(ui::FxDisplay::Kind::Distortion, "WAVESHAPER");
            graph.dist.driveDb = v * 36.0f;
            if (engine.loaded)   // overlay/fx_ui.h pullEditor: type, drive (dB) and mix (0 .. 1) of the shown distortion
            {
                graph.dist.type = static_cast<int> (std::lround (engine.plain ("distortion.type")));
                graph.dist.driveDb = engine.plain ("distortion.drive");
                graph.dist.mix = engine.plain ("distortion.mix") * 0.01f;
            }
        }
        else if (fx == "reverb")
        {
            graph.setKind(ui::FxDisplay::Kind::Reverb, "REVERB TAIL");
            graph.reverb.decayMs = 200.0f + v * 6000.0f;
        }
        else if (fx == "chorus") { graph.setKind(ui::FxDisplay::Kind::Chorus, "CHORUS"); graph.chorus.depth = v; }
        else if (fx == "flanger") { graph.setKind(ui::FxDisplay::Kind::Flanger, "FLANGER"); graph.flanger.depth = v; }
        else if (fx == "phaser") { graph.setKind(ui::FxDisplay::Kind::Phaser, "PHASER"); graph.phaser.depthSt = v * 48.0f; }
        else if (fx == "hyperdim") { graph.setKind(ui::FxDisplay::Kind::HyperDim, "HYPER / DIM"); graph.hyperDim.detune = v; }
        else if (fx == "utility") { graph.setKind(ui::FxDisplay::Kind::Utility, "UTILITY"); graph.utility.width = v * 2.0f; }
        else if (fx == "bode") { graph.setKind(ui::FxDisplay::Kind::Bode, "BODE SHIFTER"); graph.bode.shift = v * 2.0f - 1.0f; graph.bode.rangeHz = 2500.0f; }
        else if (fx == "convolve")
        {
            graph.setKind(ui::FxDisplay::Kind::Convolve, "CONVOLVE IR");
            // A one-second example IR shows the gain envelope without loading audio.
            graph.convolve.irSelected = true;
            graph.convolve.sourceFrames = 48000;
            graph.convolve.sourceRate = 48000.0;
            graph.convolve.decay = v;
        }
        else return 2;
        graph.place(rect);
        graph.draw(sb);
    }
    else return 2;
    std::vector<uint32_t> pixels;
    ov::renderScene(*scene, pixels);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    for (const uint32_t p : pixels)
    {
        const unsigned char rgba[] = {static_cast<unsigned char>(p >> 16), static_cast<unsigned char>(p >> 8), static_cast<unsigned char>(p), static_cast<unsigned char>(p >> 24)};
        if (std::fwrite(rgba, 1, 4, stdout) != 4) return 5;
    }
    return 0;
}
