// SynthyBoy - core: decoding of a state's content and the wavetable cache setup (see content_decode.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "synthyboy/content_decode.h"

#include "osc/content_set.h"
#include "osc/wavetable_registry.h"

namespace synthyboy
{
std::shared_ptr<const synth::ContentSet> decodeContent (const StateContent& content, const IContentStore* store)
{
    return std::shared_ptr<const synth::ContentSet> (synth::ContentSet::build (content, store));
}

bool contentSlotUsable (const synth::ContentSet& set, ContentSlotKind kind, int slot)
{
    if (slot < 0 || slot >= 4)
        return false;
    switch (kind)
    {
        case ContentSlotKind::wavetable: return set.userTable[slot] != nullptr;
        case ContentSlotKind::sample: return set.sample[slot].valid;
        case ContentSlotKind::multisample: return set.instrument[slot] && set.instrument[slot]->numMissing() == 0;
    }
    return false;
}

bool contentImpulse (const synth::ContentSet& set, int& frames, double& rate)
{
    if (! set.impulse)
        return false;
    frames = set.impulse->frames;
    rate = set.impulse->rate;
    return true;
}

std::size_t contentBytes (const synth::ContentSet& set)
{
    return set.bytes;
}

void configureWavetableCache (const std::string& directory, bool asyncWrites)
{
    synth::WavetableRegistry::instance().setCacheDirectory (directory);
    synth::WavetableRegistry::instance().setAsyncCacheWrites (asyncWrites);
}
} // namespace synthyboy
