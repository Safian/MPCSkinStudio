// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// Desktop preview: existing GPU scene producers, existing CPU raster backend.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
#include "../../shell-mpc/ui/theme_loader.h"
#include "../../shell-mpc/overlay/scene_cpu.h"
#include "../../shell-mpc/overlay/osc_model.h"
#include "../../shell-mpc/overlay/lfo_layout.h"
#include "../../shell-mpc/overlay/filter_geometry.h"
#include "../../shell-mpc/overlay/env_ui.h"
#include "synthyboy/filter_response.h"
#include "synthyboy/params.h"

namespace ui = synthyboy_mpc::ui;
namespace ov = synthyboy_mpc::overlay;

int main (int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--help")
    {
        std::puts("synthyboy_skin_preview osc|lfo|env|filter WIDTH HEIGHT VALUE COLORS_JSON SIZES_JSON LOOK\nOutputs premultiplied RGBA bytes on stdout; VALUE 0..1, LOOK 1..3.");
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--geometry")
    {
        const std::string kind = argv[2];
        const ui::Rect tab{0, 0, ov::EnvUi::kCanvasW, ov::EnvUi::kTabH};
        ui::Rect r{};
        if (kind == "osc") r = ov::oscmodel::abcpage::kDisplay;
        else if (kind == "lfo") r = ov::lfolayout::full(tab, false, false, false).display;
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
        else return 2;
        if (r.empty()) return 3;
        std::printf("[%d,%d,%d,%d]\n", r.x, r.y, r.w, r.h);
        return 0;
    }
    if (argc != 8) return 2; // kind width height normalized-value colors sizes look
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
        // Illustration signal, not a live oscillator or loaded wavetable.
        for (size_t i = 0; i < points.size(); ++i)
            points[i] = static_cast<float>(std::sin(6.283185307179586 * (double(i) / (points.size()-1) + value)));
        ui::display::Data d;
        d.kind = ui::display::Data::Kind::Wave; d.cycle = points.data(); d.n = int(points.size());
        d.colour = ui::theme::L().flow[0];
        ui::display::draw(sb, rect, d);
    }
    else if (kind == "lfo")
    {
        for (size_t i = 0; i < points.size(); ++i)
            points[i] = ui::lfodisplay::restPath(2, float(i) / (points.size()-1));
        ui::lfodisplay::Data d;
        d.kind = ui::lfodisplay::Data::Kind::Shape; d.y = points.data(); d.n = int(points.size()); d.phase = float(value);
        ui::lfodisplay::draw(sb, rect, d);
    }
    else if (kind == "env")
    {
        ui::EnvGraph graph;
        graph.place(rect);
        graph.state.shape.sustain = value;
        graph.draw(sb);
    }
    else if (kind == "filter")
    {
        ui::FilterDisplay graph;
        graph.placeGraph(rect, {}, {});
        auto values = synthyboy::ParamValues::defaults();
        const auto* on = synthyboy::findParamByKey("filter1.on");
        if (on != nullptr) values.plain[synthyboy::findParamIndex(on->id)] = 1.0f;
        synthyboy::FilterResponse response(48000.0);
        synthyboy::FilterResponse::Request req;
        req.cutoffHz = float(ui::FilterDisplay::hzOfNorm(value));
        req.resonancePercent = 20.0f;
        if (!response.compute(values, req, points.data(), int(points.size()))) return 4;
        graph.state.cutoffHz = *req.cutoffHz; graph.state.resonancePct = *req.resonancePercent;
        graph.state.curve1 = points.data(); graph.state.numPoints1 = int(points.size());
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
