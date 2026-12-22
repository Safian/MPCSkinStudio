// SynthyBoy - MPC VST2 shell: host parameter properties and display text of the engine's parameters.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).
/** effGetParameterProperties of a parameter of the engine's table (also what a Play proxy reports for the instance that is selected). */
static void fillParameterProperties (const synthyboy::ParamInfo& info, VstParameterProperties* props)
{
    std::memset(props, 0, sizeof(*props));
    synthyboy_mpc::putBounded (props->label, sizeof(props->label), synthyboy::unitLabel(info.unit));
    props->stepFloat = info.interval > 0 ? info.interval : (info.max - info.min) / 1000.0f;
    props->smallStepFloat = info.interval > 0 ? info.interval : (info.max - info.min) / 10000.0f;
    props->largeStepFloat = info.interval > 0 ? info.interval : (info.max - info.min) / 100.0f;
    props->flags = kVstParameterCanRamp;
    bool integerRange = (info.flags & synthyboy::kParamStepped) != 0;
    // Master NumericOverlay needs plain integer bounds. These stepped values
    // use a linear engine scale and each already constrains writes to integers.
    if (info.interval == 1.0f && std::strncmp (info.key, "master.", 7) == 0)
        integerRange = true;
    if (integerRange)
    {
        props->flags |= kVstParameterUsesIntegerMinMax;
        props->minInteger = static_cast<VstInt32>(info.min);
        props->maxInteger = static_cast<VstInt32>(info.max);
        props->stepInteger = info.interval > 0 ? static_cast<VstInt32>(info.interval) : 1;
    }
}

// ---------------------------------------------------------------------------
// Dispatcher
// ---------------------------------------------------------------------------

/** The host display text of engine parameter `index` at the plain value `plain` (effGetParamDisplay of a parameter of the engine's table; the native choice lists name their rows with it, so a row
    reads exactly as the control does once it is chosen). */
static void engineParamDisplay (PluginInstance* inst, int index, float plain, char* buf, size_t kCap)
{
    const synthyboy::ParamInfo* info = synthyboy::paramTable() + index;
    static const auto* firstStep = synthyboy::findParamByKey ("voicectl.s1.pan");
    static const auto* lastStep = synthyboy::findParamByKey ("voicectl.s8.mod2");
    if (firstStep && lastStep && info >= firstStep && info <= lastStep)
    {
        const int row = static_cast<int> (info - firstStep) % synthyboy_mpc::ui::voicegrid::kNumRows;
        synthyboy_mpc::ui::voicegrid::formatValue (row, plain * 0.01f, buf, kCap);
        return;
    }
    // Passive native Filter selectors read the engine handle without an
    // editable proxy. STYLE still uses that filter's current model names.
    const FilterStyleParams& fs = filterStyleParams();
    const bool filter1Style = info == fs.style[0];
    const bool filter2Style = info == fs.style[1];
    if (filter1Style || filter2Style)
    {
        const auto* modelInfo = fs.model[filter1Style ? 0 : 1];
        const int model = modelInfo != nullptr ? static_cast<int> (std::lround (
            inst->paramMirror[modelInfo - synthyboy::paramTable()].load (std::memory_order_relaxed))) : 0;
        const int count = synthyboy::filters::filterModelStyleCount (model);
        const auto* names = synthyboy_mpc::ui::shownFilterStyleNames (model, synthyboy::filters::filterModelStyleNames (model));
        synthyboy_mpc::putBounded (buf, kCap, count > 0 && names != nullptr
            ? names[std::clamp (static_cast<int> (std::lround (plain)), 0, count - 1)] : "");
        return;
    }
    // The native Mixer and passive Filter dials read the raw engine handle: the display carries its unit, like the active native dials
    // (the host label of these parameters is empty, see effGetParamLabel).
    if (usesFormattedNativeValue (*info))
    {
        synthyboy_mpc::overlay::uibind::formatValue (*info, plain, buf, kCap);
        return;
    }
    synthyboy::valueToText (*info, plain, buf, kCap);
}

