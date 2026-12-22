// SynthyBoy - MPC overlay: the faces of the UI font (Titillium Web), shared by the glyph tables (sdf_font.h) and the GPU protocol (gpu/scene.h) without pulling in the atlas data.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace synthyboy_mpc { namespace overlay { namespace sdf {

/** The faces in the order of the atlases of sdf_font_data.h. The host's skin labels draw the same family in Regular and SemiBold with the host's own font; the atlas is only for
    what the plugin draws itself. A third face: one more entry in FACES of scripts/gen-sdf-atlas.py, here and in `parseFace` of ui/theme_loader.h. */
enum class Face : uint8_t { regular = 0, bold = 1 };
constexpr int kNumFaceValues = 2;
constexpr Face kDefaultFace = Face::bold;

}}} // namespace synthyboy_mpc::overlay::sdf
