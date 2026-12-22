// SynthyBoy - MPC VST2 shell: effGetParameterProperties: the host's properties of a parameter (stepping, range, flags).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).
/** The VstParameterProperties of the internal parameter `index`, written to `ptr`; 1 when the parameter has them. */
static VstIntPtr hostParamProperties (PluginInstance* inst, VstInt32 index, void* ptr)
{
    if (!inst) return 0;
    VstParameterProperties* props = static_cast<VstParameterProperties*>(ptr);
    if (!props || index < 0) return 0;

    const int nativeOffset = index - PluginInstance::nativeUiBase();
    if (nativeui::isNativeTextOffset (nativeOffset) || nativeui::isMacroTextOffset (nativeOffset) || nativeOffset == nativeui::kMacroSubpage || nativeui::isTextEditOffset (nativeOffset) || nativeui::isTextGateOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        return 1;
    }
    if (nativeOffset == nativeui::kPlayList)   // the code of the Play list a skin radio Button opens (native_choice_list.h): a stepped integer 0 .. 14
    {
        static_assert (nativeui::kPlayListLastCode == synthyboy_mpc::nativeui::choicelist::ChoiceList::kLastPlayCode, "the Play List handle's range is the list codes");
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeui::kPlayListLastCode;
        props->stepInteger = props->largeStepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeOffset == nativeui::kChoiceListOpen || nativeOffset == nativeui::kListClose)   // the panel gate (IndexedEnabling/1/2) and the closer: integers 0 .. 1 (no replacementStrings in the skin: the host would quantise the gate to the steps of its names)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeOffset == nativeui::kChoiceListOpen ? synthyboy_mpc::listcontainer::ListContainer::current().gateMaxInteger() : 1;   // the popup gate has three steps (as many as its replacementStrings: the host closes its popup at a tap beside it only for a handle that has them, measured on the XL)
        props->stepInteger = props->largeStepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeOffset == nativeui::kListTitle)
    {
        std::memset (props, 0, sizeof (*props));
        return 1;
    }
    if (PluginInstance::playOscShownField (nativeOffset) >= 0)   // the properties of the same field of the source the Play page shows; the Power is the same switch for every source
    {
        std::memset (props, 0, sizeof (*props));
        const int bound = nativeOffset == nativeui::kPlayOscPower ? nativeui::kPlayOsc + 1 + nativeui::playoscui::Power : inst->playOscShownHandle (nativeOffset);
        return bound >= 0 ? hostParamProperties (inst, PluginInstance::nativeUiBase() + bound, ptr) : 1;
    }
    if (nativeui::isChoiceListOffset (nativeOffset)
        || nativeui::listFlagBit (nativeOffset) >= 0)   // the gate of the list overlay, the openers (native_choice_list.h) and the list state flags: integers 0 .. 1
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = props->stepInteger = props->largeStepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeui::isNoteMaskOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax | kVstParameterIsSwitch;
        props->maxInteger = props->stepInteger = 1;
        return 1;
    }
    if (nativeui::isLfoPickOffset (nativeOffset))
    {
        namespace n = nativeui::lfopick;
        const int handle = nativeOffset - nativeui::kLfoPick;
        const int field = n::handleField (handle);
        const int last = handle == n::kViewHandle ? static_cast<int> (n::LastView) : synthyboy_mpc::overlay::uibind::lfoPickLast (field);
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = std::max (1, last);
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeui::isFxBandsOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeui::fxbands::maxOf ((nativeOffset - nativeui::kFxBandLanes) % nativeui::fxbands::kLaneHandles);
        if (props->maxInteger == 1)
            props->flags |= kVstParameterIsSwitch;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeOffset == nativeui::kFxEditorPower || nativeOffset == nativeui::kLfoTargetsAction)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax | kVstParameterIsSwitch;
        props->maxInteger = props->stepInteger = 1;
        return 1;
    }
    if (nativeOffset == nativeui::kContentUndoRev)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = 0;
        props->maxInteger = 255;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeui::isFilterChainMenu (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeui::kFilterChainLastChoice;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeui::isMixerStereoOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        return 1;
    }
    if (nativeui::isModBoardControlOffset (nativeOffset))
    {
        const int field = nativeui::modBoardField (nativeOffset);
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = field == nativeui::modboard::Source
            ? static_cast<int> (synthyboy::paramTable()[synthyboy::modSlotParams (0).source].max) : 1;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f / props->maxInteger;
        return 1;
    }
    if (nativeui::isMixerControlOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterIsSwitch | kVstParameterUsesIntegerMinMax;
        props->maxInteger = 1;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (nativeui::isMixerSoloVisualOffset (nativeOffset)
        || nativeui::isMixerMuteVisualOffset (nativeOffset))
    {
        const int maxInt = nativeui::mixer::kLastVisualState;
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = maxInt;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f / static_cast<float> (maxInt);
        return 1;
    }
    if (nativeui::isMacroTargetOffset (nativeOffset)
        || nativeui::isModDetailControlOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = 1;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeOffset == nativeui::kModSourceAddPosition)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeui::targets::kAddInToolbar;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeui::isModTargetsOffset (nativeOffset))
    {
        namespace n = nativeui::targets;
        const int field = nativeOffset - nativeui::kModTargets;
        const auto cell = inst->nativeModTargets.at (field).cell();
        std::memset (props, 0, sizeof (*props));
        if (field >= n::FirstRow && field < n::kFields && (field - n::FirstRow) % n::RowFields == n::Amount)
        {
            if (cell.target >= 0)
                fillParameterProperties (synthyboy::paramTable()[cell.target], props);
        }
        else
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->maxInteger = field == n::kView ? n::kLastFrame : field == n::Page || field == n::kPageGate ? 3
                : field == n::kPrevPage ? 1 : field >= n::kRowGate ? 2 : 1;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (nativeui::isOscDetailPresentationOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = 0;
        props->maxInteger = 1;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeOffset == nativeui::kFilterDualAvailable || nativeui::isPzToolbarOffset (nativeOffset))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = 0;
        props->maxInteger = nativeOffset == nativeui::kPzSource ? 2 : nativeOffset == nativeui::kPzAvailability ? 3 : 1;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeOffset == nativeui::kMasterScaleInput)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = 0;
        props->maxInteger = 1;
        props->stepInteger = 1;
        return 1;
    }
    if (nativeui::isOscDetailOffset (nativeOffset))
    {
        namespace n = nativeui::oscdetail;
        const int handle = nativeui::oscDetailHandle (nativeOffset);
        const auto cell = inst->oscDetailCell (handle);
        std::memset (props, 0, sizeof (*props));
        if (((handle >= n::kValue && handle < n::kKind) || handle >= n::kMenusBase) && cell.target >= 0
            && cell.kind != n::Action && cell.kind != n::Semitone && cell.kind != n::Snap && cell.kind != n::SnapHardware && cell.kind != n::Phase
            && cell.kind != n::SnapRoot && cell.kind != n::SnapScale)
        {
            fillParameterProperties (synthyboy::paramTable()[cell.target], props);
            if (cell.kind == n::RadioPitchMode)
                props->maxInteger = 2;
        }
        else
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->minInteger = handle >= n::kValue && handle < n::kKind && cell.kind == n::Semitone ? -11 : 0;
            props->maxInteger = handle == n::kView ? static_cast<int> (n::LastFrame)
                              : handle >= n::kKind && handle < n::kNavigation ? n::kVisualKinds
                              : cell.kind == n::Semitone ? 11 : cell.kind == n::Phase ? 360
                              : cell.kind == n::SnapRoot ? 11 : cell.kind == n::SnapScale ? (n::snap::kScales - 1) : 1;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index))
    {
        namespace n = nativeui::osc;
        const int offset = index - PluginInstance::nativeUiBase();
        if (offset >= nativeui::kOscAbcTitle && offset < nativeui::kFxHeader)
        {
            std::memset (props, 0, sizeof (*props));
            return 1;
        }
        const int field = PluginInstance::nativeOscSettingField (offset);
        if (offset == nativeui::kOscSettingsView || nativeui::isOscWarpEnabledOffset (offset) || field >= 0)
        {
            const auto cell = inst->nativeOscSettings.at (field).cell();
            std::memset (props, 0, sizeof (*props));
            if (field == n::kSettings + n::AbcUnisonCount)
            {
                // The host can cache the voice field's range before any oscillator publishes its bindings.
                const auto& info = *synthyboy::findParamByKey ("osc1.unison.voices");
                std::memset (props, 0, sizeof (*props));
                props->flags = kVstParameterUsesIntegerMinMax | kVstParameterUsesIntStep;
                props->minInteger = static_cast<int> (info.min);
                props->maxInteger = static_cast<int> (info.max);
                props->stepInteger = props->largeStepInteger = 1;
                props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f / (info.max - info.min);
                return 1;
            }
            if (field == n::kNoiseEnvelope)
            {
                // The host can cache this range before the Noise page publishes its cells, and a radio group of five buttons writes k / 4: the range and the step are those of the parameter.
                const auto& info = *synthyboy::findParamByKey ("noise.env");
                const int last = static_cast<int> (info.max - info.min);
                std::memset (props, 0, sizeof (*props));   // the form of the other native radio cells (Play LFO sync, LFO pick): integer flag, range and step, no float step
                props->flags = kVstParameterUsesIntegerMinMax;
                props->minInteger = 0;
                props->maxInteger = last;
                props->stepInteger = 1;
                return 1;
            }
            if (field < 0)
                props->maxInteger = offset == nativeui::kOscSettingsView ? n::kLastSettings : 1;
            else if (cell.target < 0)
                return 1;
            else if (n::settingsAction (cell.kind))
                props->maxInteger = 1;
            else if (cell.kind == n::SettingsType)
                props->maxInteger = 4;
            else if (cell.kind == n::SettingsOctave)
            {
                props->minInteger = -4;
                props->maxInteger = 4;
            }
            else
            {
                const auto& info = synthyboy::paramTable()[cell.target];
                fillParameterProperties (info, props);
                if (cell.kind != n::SettingsNumber)
                    return 1;
                props->minInteger = static_cast<int> (info.min);
                props->maxInteger = static_cast<int> (info.max);
            }
            props->flags |= kVstParameterUsesIntegerMinMax;
            props->stepInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
            return 1;
        }
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kPlayOsc
        && index < PluginInstance::nativeUiBase() + nativeui::kPlayLfoStandardSync)
    {
        namespace n = nativeui::playoscui;
        const int handle = index - PluginInstance::nativeUiBase() - nativeui::kPlayOsc;
        std::memset (props, 0, sizeof (*props));
        if (handle == 0)
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->maxInteger = n::kLastView;
            props->stepInteger = 1;
            return 1;
        }
        const int source = (handle - 1) / n::kFields + 1;
        const int field = (handle - 1) % n::kFields;
        const bool noise = source == n::kSources;
        if ((field == n::Second && noise) || field == n::Pan || field == n::Level)
        {
            if (source == n::Bank::source (inst->nativePlayOsc.view()))
                if (const auto cell = inst->nativePlayOsc.at (field).cell(); cell.target >= 0)
                    fillParameterProperties (synthyboy::paramTable()[cell.target], props);
            return 1;
        }
        props->flags = kVstParameterUsesIntegerMinMax;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        props->minInteger = 0;
        props->maxInteger = field == n::First ? (noise ? 8 : static_cast<int> (std::size (nativeui::osc::kTypeChoices)) - 1)
                          : field == n::Second ? 3
                          : field == n::Route ? nativeui::osc::kLastRoute : 1;
        if (field == n::Power)
            props->flags |= kVstParameterIsSwitch;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kPlayEnvLfo)
    {
        namespace n = nativeui::playenvlfo;
        const int field = PluginInstance::nativePlayEnvLfoField (index - PluginInstance::nativeUiBase());
        if (field == PluginInstance::kUnmappedPlayEnvLfoField)
        {
            std::memset (props, 0, sizeof (*props));
            return 0;
        }
        const int target = inst->nativePlayEnvLfo.at (field).cell().target;
        if (((field >= 0 && field < n::Choose) || field == n::Retrig) && target >= 0)
            fillParameterProperties (synthyboy::paramTable()[target], props);
        else
        {
            std::memset (props, 0, sizeof (*props));
            props->flags = kVstParameterUsesIntegerMinMax;
            props->maxInteger = field < 0 ? static_cast<int> (n::LastView) : field == n::Choose ? n::kLastChoice
                                                               : field == n::StandardSync ? 2 : 1;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kLfoDetail)
    {
        namespace n = nativeui::lfodetail;
        const int handle = index - PluginInstance::nativeUiBase() - nativeui::kLfoDetail;
        const int field = n::handleField (handle);
        const auto range = n::rangeOf (field);
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = range.min;
        props->maxInteger = handle == n::kViewHandle ? static_cast<int> (n::LastView)
                          : handle == n::kPointState ? static_cast<int> (n::LastPointState)
                          : handle == n::kVisibleRows ? n::kRows : range.max;
        if (props->maxInteger == 1)
            props->flags |= kVstParameterIsSwitch;
        props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kFxChain)
    {
        namespace c = nativeui::fxchain;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kFxChain;
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = field == c::View ? c::kModes - 1 : field == c::Count ? c::kVisibleSlots
                          : field >= c::Icon && field < c::Selected ? c::kIconLastFrame
                          : field == c::Menu ? c::kTypes : 1;
        if (props->maxInteger == 1)
            props->flags |= kVstParameterIsSwitch;
        props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kLfoEditor)
    {
        namespace n = nativeui::lfoeditor;
        const int handle = index - PluginInstance::nativeUiBase() - nativeui::kLfoEditor;
        const int field = handle >= n::kValues && handle < n::kAvailability ? handle - n::kValues : -1;
        const auto state = inst->nativeLfoEditor.display();
        const auto range = n::rangeOf (field, state.points, state.scale);
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        if (field < 0 || n::kFields[field].type == n::kToggle || n::kFields[field].type == n::kAction)
            props->flags |= kVstParameterIsSwitch;
        props->minInteger = range.min;
        props->maxInteger = range.max;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f / range.units;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kFxHeader)
    {
        namespace h = nativeui::fxheader;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kFxHeader;   // ONE retargeted header: the handle is the field
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->stepInteger = 1;
        if (field == h::Source)
            props->maxInteger = h::kItems;
        else if (field == h::Layout)
            props->maxInteger = h::kLastLayout;
        else if (field == h::Rack)
            props->maxInteger = inst->nativeFxHeader.state().rackCount() - 1;
        else if (field == h::Page)
        {
            props->maxInteger = 2;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 0.5f;
        }
        else if (field == h::ActiveRack)
        {
            props->maxInteger = 2;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 0.5f;
        }
        else if (field == h::TabCount)
            props->maxInteger = h::State::kTabCountTop;
        else if (h::State::isChoiceField (field))
        {
            const auto cell = inst->nativeFxChoices.at ((field - h::Choice0) / 4).cell();
            if (cell.target == nativeui::FxChoiceBank::kBandSentinel)
                props->maxInteger = 2;
            else if (cell.source >= 0)
            {
                const auto& source = synthyboy::paramTable()[cell.source];
                const int model = nativeui::fxStyleModel (cell.kind);
                props->minInteger = static_cast<int> (source.min);
                props->maxInteger = model >= 0 ? synthyboy::filters::filterModelStyleCount (model) - 1 : static_cast<int> (source.max);
            }
            else
                props->maxInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        }
        else
        {
            props->flags |= kVstParameterIsSwitch;
            props->maxInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kOscRoutingBySource)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = nativeui::osc::kLastRoute;
        props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kMasterOutput)
    {
        namespace m = nativeui::master;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kMasterOutput;
        std::memset (props, 0, sizeof (*props));
        if (field == m::VoiceCount || field >= m::Limiter)
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            if (field >= m::Limiter)
                props->flags |= kVstParameterIsSwitch;
            props->minInteger = 0;
            props->maxInteger = field == m::VoiceCount ? m::kVoiceCountLimit : 1;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kOscPower)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kVoiceSequence)
    {
        namespace n = nativeui::voice;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kVoiceSequence;
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->minInteger = field == n::kValue ? -100 : 0;
        props->maxInteger = field == n::kValue ? 100 : field == n::kRow ? n::kRows - 1 : n::kSteps - 1;
        props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kModNavigation)
    {
        namespace n = nativeui::mod;
        static constexpr int limits[] { n::kLastMode, n::kLastSourceGroup, n::kLastDestinationGroup };
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kModNavigation;
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = field < n::Add ? limits[field] : 1;
        props->stepInteger = 1;
        return 1;
    }
    if (index == PluginInstance::nativeUiBase() + nativeui::kPlayLfoStandard)
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = props->stepInteger = 1;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kEnvView)
    {
        namespace n = nativeui::env;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kEnvFields;
        const int target = inst->nativeEnvEditor.at (field).cell().target;
        if (field >= 0 && field < n::TagCount && target >= 0)
            fillParameterProperties (synthyboy::paramTable()[target], props);
        else
            std::memset (props, 0, sizeof (*props));
        if (field == -1 || field >= n::Beats)
        {
            props->flags |= kVstParameterUsesIntegerMinMax;
            props->maxInteger = field == n::TagCount ? 3 : 1;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kModView)
    {
        const int offset = index - PluginInstance::nativeUiBase();
        const int target = inst->nativeMod.at (offset - nativeui::kModFields).cell().target;
        if (target >= 0)
            fillParameterProperties (synthyboy::paramTable()[target], props);
        else
            std::memset (props, 0, sizeof (*props));
        if (offset < nativeui::kModFields)
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->maxInteger = offset == nativeui::kModView ? nativeui::mod::kLastView : nativeui::mod::kLastSlot;
            props->stepInteger = 1;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kOscBase)
    {
        namespace n = nativeui::osc;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kOscBase;
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterUsesIntegerMinMax;
        props->maxInteger = field == n::kSource ? n::kLastSource - 1 : field == n::kRouting ? n::kLastRoute
                          : field == n::kVisibility ? n::kRootOn : nativeui::master::kLastFrame;
        props->stepInteger = 1;
        props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kFilterBase)
    {
        const int offset = index - PluginInstance::nativeUiBase();
        const int slot = offset - nativeui::kFilterValueBase;
        const auto cell = inst->nativeFilter.at (slot).cell();
        const auto* source = cell.target >= 0 && (slot < nativeui::FilterPoint || slot == nativeui::FilterLegato)
                           ? synthyboy::paramTable() + cell.source : nullptr;
        if (source != nullptr)
            fillParameterProperties (*source, props);
        else
            std::memset (props, 0, sizeof (*props));
        if (slot >= nativeui::FilterPoint && slot <= nativeui::FilterGridY)
        {
            const auto domain = synthyboy_mpc::ui::scurve::kNumericDomains[slot - nativeui::FilterPoint];
            // The MPC's NumericOverlay uses the step flags and both integer step fields.
            // Its plain bounds are separate from stepFloat, which is on the VST 0..1 scale.
            props->flags = kVstParameterUsesIntegerMinMax
                | (domain.step == 1.0f ? kVstParameterUsesIntStep : kVstParameterUsesFloatStep);
            props->minInteger = domain.min;
            props->maxInteger = domain.max;
            props->stepInteger = props->largeStepInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = domain.step / (domain.max - domain.min);
            return 1;
        }
        const int last = offset == nativeui::kFilterBase ? nativeui::kFilterLastViewFrame
                       : slot == nativeui::FilterAction ? nativeui::FilterLastAction
                       : offset >= nativeui::kFilterIndicatorBase ? nativeui::kFilterIndicatorLastFrame : -1;
        if (last > 0)
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->maxInteger = last;
            props->stepInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kLfoBase)
    {
        namespace n = nativeui::lfo;
        const int field = index - PluginInstance::nativeUiBase() - nativeui::kLfoBase;
        const auto* info = PluginInstance::nativeLfoInfo (field);
        if (info != nullptr)
            fillParameterProperties (*info, props);
        else
            std::memset (props, 0, sizeof (*props));
        const int last = field == n::kAction ? n::kActionLast
                       : field == n::kLayout ? n::kLayoutLast
                       : field == n::kTiming ? 4 : field == n::kView ? 1 : -1;
        if (last > 0 || field == n::kTranspose || field == n::kTune)
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->minInteger = info != nullptr ? static_cast<int> (info->min) : 0;
            props->maxInteger = info != nullptr ? static_cast<int> (info->max) : last;
            props->stepInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        }
        return 1;
    }
    if (PluginInstance::isNativeUiParam (index) && index >= PluginInstance::nativeUiBase() + nativeui::kFxValueBase)
    {
        const int offset = index - PluginInstance::nativeUiBase();
        const int domain = offset - nativeui::kFxDomainBase;
        const auto cell = inst->nativeFxEndpoint (offset).cell();
        const auto* source = cell.source >= 0 ? synthyboy::paramTable() + cell.source : nativeui::fxDomainSource (domain);
        if (source != nullptr)
            fillParameterProperties (*source, props);
        else
            std::memset (props, 0, sizeof (*props));
        const int model = offset == nativeui::kFilterStyleMenu
            ? nativeui::fxStyleModel (inst->nativeFilter.at (nativeui::FilterStyle).cell().kind)
            : nativeui::fxStyleModel (nativeui::kFxFirstDomain + domain);
        if (domain >= 0 || cell.kind == nativeui::kFxToggle || (offset >= nativeui::kFxKindBase && offset <= nativeui::kFxLayout))
        {
            props->flags = kVstParameterUsesIntegerMinMax;
            props->minInteger = source != nullptr ? static_cast<int> (source->min) : 0;
            props->maxInteger = offset == nativeui::kFilterStyleMode ? 2
                              : model >= 0 ? synthyboy::filters::filterModelStyleCount (model) - 1
                              : source != nullptr ? static_cast<int> (source->max)
                              : offset == nativeui::kFxLayout ? nativeui::kFxLayoutLast : nativeui::kFxSlotKindLast;
            props->stepInteger = 1;
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
        }
        return 1;
    }
    if (PluginInstance::isReservedParam (index))
    {
        std::memset (props, 0, sizeof (*props));
        props->flags = kVstParameterIsSwitch;
        props->stepFloat = 1.0f;
        props->smallStepFloat = 1.0f;
        props->largeStepFloat = 1.0f;
        return 1;
    }
    if (PluginInstance::isOverlayParam (index))
    {
        std::memset(props, 0, sizeof(*props));
        props->stepFloat = 1.0f / static_cast<float> (synthyboy_mpc::overlay::layout::kInstanceSteps);
        props->smallStepFloat = props->stepFloat;
        props->largeStepFloat = props->stepFloat;
        return 1;
    }
    if (PluginInstance::isQParam (index))
    {
        // a Q proxy has the properties of its target; with none a plain 0 .. 1 knob
        const int real = inst->qBank.target (index - PluginInstance::qBase());
        if (real >= 0)
        {
            fillParameterProperties (synthyboy::paramTable()[real], props);
            if (stepCountOf (synthyboy::paramTable()[real]) >= 2)
            {
                // a stepped target (a toggle, a list, an integer stepper) is driven by the router in steps of its own (6 increments each, q_router.h), so the host must see a plain knob: with the target's integer range
                // (stepInteger / UsesIntegerMinMax) the host quantised its increments itself (a list of 5 jumped four entries for six increments, a list of 20 did not move for fourteen single increments; Key 61)
                props->flags = kVstParameterCanRamp;
                props->minInteger = props->maxInteger = props->stepInteger = 0;
                props->stepFloat = props->smallStepFloat = 1.0f / 128.0f;
                props->largeStepFloat = 1.0f / 16.0f;
            }
            return 1;
        }
        std::memset (props, 0, sizeof (*props));
        props->stepFloat = 0.01f;
        props->smallStepFloat = 0.001f;
        props->largeStepFloat = 0.1f;
        return 1;
    }
    if (PluginInstance::isPlayParam (index))
    {
        std::memset (props, 0, sizeof (*props));
        if (PluginInstance::isPlaySelector (index))
        {
            const int g = index - PluginInstance::playBase();
            const int n = synthyboy_mpc::play::kInstances[g];
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f / static_cast<float> (n - 1);
            props->flags = kVstParameterUsesIntegerMinMax;
            props->minInteger = 0;   // like every stepped parameter of the engine: 0 .. n - 1 (the host's radio buttons and menus count from 0; the display text says "Osc 1" for 0)
            props->maxInteger = n - 1;
            props->stepInteger = 1;
            return 1;
        }
        const int real = inst->playRealOf (PluginInstance::playProxyOf (index));
        if (real < 0)
            return 0;
        fillParameterProperties (synthyboy::paramTable()[real], props);
        return 1;
    }
    if (PluginInstance::isPadPressureParam (index))
    {
        std::memset (props, 0, sizeof (*props));
        if (index == PluginInstance::padPressureBase())
        {
            synthyboy_mpc::putBounded (props->label, sizeof (props->label), "");
            props->stepFloat = props->smallStepFloat = props->largeStepFloat = 1.0f;
            props->flags = kVstParameterIsSwitch | kVstParameterUsesIntegerMinMax;
            props->minInteger = 0;
            props->maxInteger = 1;
            props->stepInteger = 1;
        }
        else
        {
            synthyboy_mpc::putBounded (props->label, sizeof (props->label), "%");
            props->stepFloat = 0.01f;
            props->smallStepFloat = 0.01f;
            props->largeStepFloat = 0.1f;
            props->flags = kVstParameterCanRamp | kVstParameterUsesIntegerMinMax;
            props->minInteger = 0;
            props->maxInteger = 100;
            props->stepInteger = 1;
            props->largeStepInteger = 10;
        }
        return 1;
    }
    const int engIdx = synthyboy_mpc::hostmap::internalToEngine (index);
    if (engIdx < 0) return 0;

    const synthyboy::ParamInfo* info = synthyboy::paramTable() + engIdx;
    fillParameterProperties (*info, props);
    return 1;
}
