// SynthyBoy - core: decoding of a state's content off the audio thread, and the process-wide cache of the decoded user wavetables (the shell's view of the engine's content set).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace synthyboy
{
struct StateContent;
class IContentStore;

namespace synth { struct ContentSet; }

/** What one oscillator slot of a decoded content set holds. */
enum class ContentSlotKind { wavetable, sample, multisample };

/** Decodes `content` with `store` (null store: only what needs no file) into the immutable set that `IEngine::setPreparedContent` takes over. Not real time. */
std::shared_ptr<const synth::ContentSet> decodeContent (const StateContent& content, const IContentStore* store);

/** True when oscillator slot `slot` (0 .. 3) of `set` holds a usable item of `kind` (a multisample: every zone file present). */
bool contentSlotUsable (const synth::ContentSet& set, ContentSlotKind kind, int slot);

/** The impulse response of Convolve held by `set`: false when it holds none, else its length in frames and its sample rate. */
bool contentImpulse (const synth::ContentSet& set, int& frames, double& rate);

/** The memory `set` holds, in bytes. */
std::size_t contentBytes (const synth::ContentSet& set);

/** Sets the directory of the process-wide on-disk wavetable cache (empty disables it) and whether its writes happen on a worker thread. Not real time. */
void configureWavetableCache (const std::string& directory, bool asyncWrites);
} // namespace synthyboy
