// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// Measured passband correction (reference minus engine, dB) below the grid in classic_filter_gain.inc, by
// cutoff (rows 0.15 / 0.2 / 0.25 / 0.3) and resonance (columns 0 / 10 / 20 / 35 / 50 / 75 / 100). A type without a row here fades to zero below 0.35.
{ "MgL18", { { 0.3f, 0.4f, 0.5f, 0.7f, 0.9f, 0.0f, 0.0f }, { 0.3f, 0.3f, 0.4f, 0.4f, 0.5f, 0.8f, 0.0f }, { 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, 0.3f, 6.7f }, { 0.2f, 0.2f, 0.2f, 0.2f, 0.3f, 0.3f, 3.9f } } },
