// SynthyBoy - core: conversions between wavetable frames and LFO shapes.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure helpers the shell calls. Nothing here touches a store or the state: the callers write the result back.
#pragma once

#include "content_state.h"
#include "wavetable_edit.h"

namespace synthyboy::convert
{
/**
 * A frame as LFO point list (manual p.197): the 2048 samples (and the closing point = the first sample) are reduced to at most `maxPoints` points of
 * straight segments, adding points where the error is largest until the largest deviation is <= `tolerance` (in LFO units: the LFO range 0..1 is the
 * frame range -1..+1, so a tolerance of 0.002 is 0.4 % of full scale). A frame whose peak exceeds 1 is scaled down to fit. The lfo slot is `lfo`.
 * `error` (not null) receives the largest deviation actually reached. False for maxPoints < 2.
 */
bool frameToLfoShape (const wtedit::Frame& frame, int lfo, ContentLfoShape& out, float tolerance = 0.002f, int maxPoints = kMaxLfoShapePoints, float* error = nullptr);

/** An LFO shape as a frame (manual p.198): the shape (points, curve powers, smoothing) sampled at phase i / 2048, range 0..1 -> -1..+1. */
void lfoShapeToFrame (const ContentLfoShape& shape, wtedit::Frame& out);
} // namespace synthyboy::convert
