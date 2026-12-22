// SynthyBoy - MPC VST2 shell: the values the host reads of the native UI handles (nativeUiValue and its getters).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp, included inside struct PluginInstance.
    static const synthyboy::ParamInfo* nativeLfoInfo (int field) noexcept
    {
        namespace n = nativeui::lfo;
        static constexpr const char* keys[n::kCount] {
            "lfo1.shape", "rlfo1.style", "lfo1.smooth", "lfo1.smooth_time", nullptr, nullptr,
            "lfo1.rate", "lfo1.division", "lfo1.fade_in", "lfo1.sync", "lfo1.sync_type", "rlfo1.sync_type",
            "lfo1.phase", "lfo1.delay", "lfo1.host", "lfo1.direction", "lfo1.swing", "lfo1.stereo",
            "lfo1.mono", "rlfo1.stereo", "lfo1.keytrack_transpose", "lfo1.keytrack_tune"
        };
        // the keys are looked up once per process: the callers ask per field on every publish and on every host query
        struct Table { const synthyboy::ParamInfo* info[n::kCount]; };
        static const Table table = []() noexcept
        {
            Table t {};
            for (int f = 0; f < n::kCount; ++f)
                t.info[f] = keys[f] == nullptr ? nullptr : synthyboy::findParamByKey (keys[f]);
            return t;
        }();
        return field >= 0 && field < n::kCount ? table.info[field] : nullptr;
    }

    float nativeFilterValue (int slot) const noexcept
    {
        const auto cell = nativeFilter.at (slot).cell();
        if (cell.target < 0 || slot == nativeui::FilterAction)
            return 0.0f;
        if (slot >= nativeui::FilterPoint && slot < nativeui::FilterLegato)
            return nativeFilterCurve[slot - nativeui::FilterPoint].load (std::memory_order_relaxed);
        return qReadNorm (cell.target);
    }

    float nativeModNavigationValue (int field) const noexcept
    {
        namespace n = nativeui::mod;
        if (field == n::Mode)
            return static_cast<float> (nativeModNavigation.layout()) / n::kLastMode;
        if (field == n::SourceGroup)
            return static_cast<float> (nativeModSourceGroup.load (std::memory_order_relaxed)) / n::kLastSourceGroup;
        if (field == n::DestinationGroup)
            return static_cast<float> (nativeModDestinationGroup.load (std::memory_order_relaxed)) / n::kLastDestinationGroup;
        return 0.0f;
    }

    bool externalDestinationLabel(int parameter,char* out,size_t cap) const
    {
        if(parameter<0||parameter>=static_cast<int>(synthyboy::paramCount())||paramMirror[parameter].load(std::memory_order_relaxed)!=0)return false;
        try
        {
            for(int slot=0;slot<synthyboy::kNumModSlots;++slot)
                if(synthyboy::modSlotParams(slot).destination==parameter)
                {
                    const auto t=overlayView.externalTarget(slot);
                    if(!t.valid())return false;
                    const auto block=overlayView.externalBlocked(slot);
                    const char* status=overlayView.externalArmed(slot)?"":block==synthyboy_mpc::ExternalBlock::Cycle?" CYCLE":block==synthyboy_mpc::ExternalBlock::Busy?" BUSY":" OFF";
                    if(t.target=="local")std::snprintf(out,cap,"EXT%s SB #%d %s",status,t.track-128,t.parameterName.c_str());
                    else std::snprintf(out,cap,"EXT%s %d %s",status,t.track,t.parameterName.c_str());
                    return true;
                }
        }
        catch(...) {return false;}
        return false;
    }

    int nativeModDisplayChoice (int field, nativeui::FxCell cell) const noexcept
    {
        namespace n = nativeui::mod;
        if (field < n::kHeaderNavigation || cell.target < 0
            || (field - n::kHeaderNavigation) % n::kRowNavigation == n::OpenMore)
            return 0;
        return nativeModChoice (cell.target, (field - n::kHeaderNavigation) % n::kRowNavigation == n::OpenDestination);
    }
    /** The choice a source or destination field shows: the value of its parameter; for a destination outside the table, a number that follows its label. */
    int nativeModChoice (int target, bool destination) const noexcept
    {
        const int value = static_cast<int> (paramMirror[target].load (std::memory_order_relaxed));
        char label[96] {};
        if (value == 0 && destination && externalDestinationLabel (target, label, sizeof label))
        {
            uint32_t h = 2166136261u;
            for (const unsigned char* c = reinterpret_cast<const unsigned char*> (label); *c; ++c)
                h = (h ^ *c) * 16777619u;
            return -1 - static_cast<int> (h & 0x3fffffffu);
        }
        return value;
    }
    /** The choice a field of the slot detail page shows (Source, Target, Aux Source); 0 for the fields without a choice. */
    int nativeModDetailChoice (int field, nativeui::FxCell cell) const noexcept
    {
        namespace nd = nativeui::moddetail;
        if (cell.target <= 0 || (field != nd::Source && field != nd::Target && field != nd::AuxSource))
            return 0;
        return nativeModChoice (cell.target, field == nd::Target);
    }

    float nativeVoiceValue (int field, nativeui::FxCell cell) const noexcept
    {
        namespace n = nativeui::voice;
        const int target = cell.target;
        if (target < 0)
            return 0.0f;
        if (field == n::kValue)
            return qReadNorm (target);
        const int last = field == n::kRow ? n::kRows - 1 : n::kSteps - 1;
        return static_cast<float> (target) / last;
    }

    static int nativeOscSettingField (int offset) noexcept
    {
        if (nativeui::isOscAbcSettingOffset (offset))
            return nativeui::osc::kSettings + offset - nativeui::kOscAbcSettings;
        return offset >= nativeui::kOscSettings && offset < nativeui::kOscRoutingBySource ? offset - nativeui::kOscSettings : -1;
    }

    float nativeOscSettingValue (nativeui::FxCell cell) const noexcept
    {
        const auto plain = cell.target >= 0 ? paramMirror[cell.target].load (std::memory_order_relaxed) : 0.0f;
        return synthyboy_mpc::overlay::OscUi::nativeSettingsValue (cell, plain);
    }

    static constexpr int kUnmappedPlayEnvLfoField = -2;

    static constexpr int nativePlayEnvLfoField (int offset) noexcept
    {
        if (offset == nativeui::kPlayLfoStandardSync)
            return nativeui::playenvlfo::StandardSync;
        if (offset == nativeui::kPlayLfoRetrig)
            return nativeui::playenvlfo::Retrig;
        // The first handle (-1) is the view. Appended or reserved VST handles
        // do not belong to this panel, even when no earlier handler consumed them.
        if (offset < nativeui::kPlayEnvLfo || offset >= nativeui::kPlayOsc)
            return kUnmappedPlayEnvLfoField;
        return offset - nativeui::kPlayEnvLfo - 1;
    }

    float nativePlayEnvLfoValue (int field) const noexcept
    {
        namespace n = nativeui::playenvlfo;
        if (field == n::Choose)
            return nativePlayEnvLfo.selection();
        const int target = nativePlayEnvLfo.at (field).cell().target;
        if (field == n::StandardSync && target >= 0)
        {
            const int sync = static_cast<int> (std::lround (paramMirror[target].load (std::memory_order_relaxed)));
            return static_cast<float> (synthyboy_mpc::ui::lfo::syncModeOf (sync)) / 2.0f;
        }
        return target >= 0 ? qReadNorm (target) : 0.0f;
    }

    float nativePlayOscValue (int field, nativeui::FxCell cell) const noexcept
    {
        if (cell.target < 0)
            return 0.0f;
        const float plain = paramMirror[cell.target].load (std::memory_order_relaxed);
        if (field == nativeui::playoscui::Route)
            return plain / nativeui::osc::kLastRoute;
        return synthyboy_mpc::overlay::OscUi::nativeSettingsValue (cell, plain);
    }

    static int oscDetailField (int handle) noexcept
    {
        namespace n = nativeui::oscdetail;
        if (handle >= n::kNavigation) return n::kBack + handle - n::kNavigation;
        if (handle >= n::kKind) return handle - n::kKind;
        return handle - n::kValue;
    }

    float oscDetailPresentationValue (int offset) const noexcept
    {
        namespace n = nativeui::oscdetail;
        if (offset == nativeui::kOscRootLoadView)
            return nativeOscDetail.at (n::kRootLoad).cell().target >= 0 ? 1.0f : 0.0f;
        const int view = nativeOscDetail.layout();
        const auto kindAt = [this] (int field) { return n::kind (nativeOscDetail.at (field).cell().kind); };
        if (offset == nativeui::kOscSetupPitchPanel && view == n::Setup)
        {
            // Wave pitch mode or the non-wave pitch controls in the same card.
            const int mode = kindAt (0);
            return mode == n::Choice || (mode == n::Empty && kindAt (8) == n::Number && kindAt (2) == n::Toggle) ? 1.0f : 0.0f;
        }
        if (offset == nativeui::kOscDetailModeCaption && (view == n::Graph || view == n::GraphWithLoad))
        {
            const int kind = nativeOscDetail.at (n::slot (0, 1)).cell().kind;
            return kind == n::RadioDensityMode || kind == n::RadioSliceMode ? 1.0f : 0.0f;
        }
        return 0.0f;
    }

    nativeui::FxCell oscDetailCell (int handle) const noexcept
    {
        namespace n = nativeui::oscdetail;
        return handle >= n::kMenusBase ? nativeOscDetail.domain (n::kFirstMenuKind + handle - n::kMenusBase).cell()
                                        : nativeOscDetail.at (oscDetailField (handle)).cell();
    }

    /** The cell a list of an oscillator detail menu is bound to. The host hides the page markers while its list is up and the overlay then replaces the published detail page, so the cell seen at the opening stays the binding of the open list (display thread only: the opening, the recheck and the apply). */
    nativeui::FxCell oscDetailListCell (int handle) const noexcept
    {
        namespace n = nativeui::oscdetail;
        const auto live = oscDetailCell (handle);
        if (handle < n::kValue || (handle >= n::kKind && handle < n::kMenusBase))
            return live;
        auto& held = handle < n::kMenusBase ? oscDetailValueHeld[handle - n::kValue] : oscDetailListHeld[handle - n::kMenusBase];
        if (live.target >= 0)
            held = live;
        return live.target < 0 && choiceListOpen.load (std::memory_order_acquire) ? held : live;
    }

    float oscDetailValue (int handle, nativeui::FxCell cell) const noexcept
    {
        namespace n = nativeui::oscdetail;
        if (handle >= n::kKind && handle < n::kNavigation)
            return static_cast<float> (n::kind (cell.kind)) / n::kVisualKinds;
        if (cell.target < 0 || (handle >= n::kNavigation && handle < n::kMenusBase) || cell.kind == n::Action)
            return 0.0f;
        if (cell.kind == n::SnapHardware)
            return oscSnapInput.armed (cell.target) ? 1.0f : 0.0f;
        const float plain = paramMirror[cell.target].load (std::memory_order_relaxed);
        if (cell.kind == n::Semitone)
            return (synthyboy_mpc::overlay::OscUi::semOf (static_cast<int> (std::lround (plain))) + 11.0f) / 22.0f;
        if (cell.kind == n::Snap)
            return (static_cast<int> (std::lround (plain)) & 4096) != 0 ? 1.0f : 0.0f;
        if (cell.kind == n::SnapRoot)
            return static_cast<float> (std::clamp (cell.source, 0, 11)) / 11.0f;
        if (cell.kind == n::SnapScale)
            return static_cast<float> (std::clamp (cell.source, 0, n::snap::kScales - 1)) / static_cast<float> (n::snap::kScales - 1);
        if (cell.kind == n::RadioPitchMode)
        {
            // The retired Step mode has no button. Its saved engine value stays intact until edited.
            const int mode = static_cast<int> (std::lround (plain));
            return static_cast<float> (n::pitchRadioIndex (mode)) / 2.0f;
        }
        return qReadNorm (cell.target);
    }

    float nativeModTargetValue (int field, nativeui::FxCell cell) const noexcept
    {
        namespace n = nativeui::targets;
        if (field == n::kView)
            return static_cast<float> (nativeModTargets.layout()) / n::kLastFrame;
        if (field == n::kPageGate)
        {
            const auto page = nativeModTargets.at (n::Page).cell();
            if (page.target < 0)
                return 0.0f;
            return page.source == 0 ? 1.0f : page.source == page.target - 1 ? 1.0f / 3.0f : 2.0f / 3.0f;
        }
        if (field == n::kPrevPage)
            return 0.0f;
        if (field >= n::kRowGate && field < n::kHandles)
        {
            const auto amount = nativeModTargets.at (n::field (field - n::kRowGate, n::Amount)).cell();
            return amount.target < 0 ? 0.0f : nativeModTargets.mode() == n::Targets ? 1.0f : 0.5f;
        }
        if (field < n::FirstRow || cell.target < 0)
            return 0.0f;
        switch ((field - n::FirstRow) % n::RowFields)
        {
            case n::Amount:
            case n::Polarity: return qReadNorm (cell.target);
            case n::Active: return 1.0f - qReadNorm (cell.target);
            default: return 0.0f;
        }
    }

    /** The filter routing (0 Parallel, 1 F1 to F2, 2 F2 to F1): the current choice of the Filter chain menu. */
    int filterRoutingChoice() const noexcept
    {
        static const int index = [] {
            const auto* route = synthyboy::findParamByKey ("filter.routing");
            return route != nullptr ? static_cast<int> (route - synthyboy::paramTable()) : -1;
        }();
        return index < 0 ? 0 : std::clamp (static_cast<int> (paramMirror[index].load (std::memory_order_relaxed) + 0.5f), 0, nativeui::kFilterChainLastChoice);
    }

    /** The note `bit` of the mask of the transpose snap (0 / 1), read from the engine parameter the cells are bound to. */
    float nativeNoteMaskValue (int bit) const noexcept
    {
        const int target = nativeNoteMask.at (bit).cell().target;
        if (target < 0 || target >= static_cast<int> (synthyboy::paramCount()))
            return 0.0f;
        const int mask = static_cast<int> (std::lround (synthyboy::fromNormalised (synthyboy::paramTable()[target], qReadNorm (target)))) & 4095;
        return ((mask >> bit) & 1) != 0 ? 1.0f : 0.0f;
    }

    /** The field (nativeui::playoscui::Field) a handle of the shown Play source stands for, -1 for any other offset. */
    static int playOscShownField (int offset) noexcept
    {
        namespace n = nativeui::playoscui;
        return offset == nativeui::kPlayOscLevel ? n::Level : offset == nativeui::kPlayOscPower ? n::Power : offset == nativeui::kPlayOscPan ? n::Pan : -1;
    }

    /** The shown-source handle of a field, -1 for a field that has none. */
    static int playOscShownOffset (int field) noexcept
    {
        namespace n = nativeui::playoscui;
        return field == n::Level ? nativeui::kPlayOscLevel : field == n::Power ? nativeui::kPlayOscPower : field == n::Pan ? nativeui::kPlayOscPan : -1;
    }

    /** The handle in kPlayOsc a shown-source handle is bound to now (the same field of the source the Play page shows), -1 while it shows none. */
    int playOscShownHandle (int offset) const noexcept
    {
        namespace n = nativeui::playoscui;
        const int field = playOscShownField (offset);
        const int source = n::Bank::source (nativePlayOsc.view());
        return field >= 0 && source > 0 ? nativeui::kPlayOsc + 1 + (source - 1) * n::kFields + field : -1;
    }

    float nativeUiValue (int offset) const noexcept
    {
        if (playOscShownField (offset) >= 0)
        {
            const int bound = playOscShownHandle (offset);
            return bound >= 0 ? nativeUiValue (bound) : 0.0f;
        }
        if (nativeui::isNativeTextOffset (offset))
            return nativeText.value (nativeui::nativeTextLine (offset));
        if (nativeui::isMacroTextOffset (offset))
            return nativeMacroText.value (offset - nativeui::kMacroText);
        if (offset == nativeui::kMacroSubpage)
            return nativeMacroSubpage.load (std::memory_order_relaxed);
        if (nativeui::isTextGateOffset (offset))
            return nativeText.value (nativeui::textGateLine (offset - nativeui::kTextGate)) > 0.0f ? 1.0f : 0.0f;
        if (offset == nativeui::kTextEditContext)
            return synthyboy_mpc::textentry::valueOfContext (nativeTextEntryContext.load (std::memory_order_relaxed), nativeui::kTextEditContexts);
        if (offset == nativeui::kTextEditKey || offset == nativeui::kPlayList || nativeui::isChoiceListOffset (offset))
            return 0.0f;
        if (offset == nativeui::kChoiceListOpen)
            return synthyboy_mpc::listcontainer::ListContainer::current().gateValue (choiceListOpen.load (std::memory_order_acquire), nativeModBoard.layout() == 2);   // Show the panel only once the owner publishes rows. The controller tracks pending openers separately.
        if (offset == nativeui::kListClose)
            return 0.0f;
        if (offset == nativeui::kListTitle)
            return nativeListTitle.value (0);
        if (offset == nativeui::kTextEditText)
            return nativeTextEntryLines.value (1);
        if (nativeui::isNoteMaskOffset (offset))
        {
            const int field = offset - nativeui::kNoteMask;
            return field == nativeui::kNoteMaskHandles - 1 ? (nativeNoteMask.layout() != 0 ? 1.0f : 0.0f) : nativeNoteMaskValue (field);
        }
        if (nativeui::isLfoPickOffset (offset))
        {
            namespace n = nativeui::lfopick;
            const int handle = offset - nativeui::kLfoPick;
            return handle == n::kViewHandle ? static_cast<float> (nativeLfoPick.view()) / n::LastView
                                            : nativeLfoPick.value (n::handleField (handle));
        }
        if (nativeui::isFxBandsOffset (offset))
            return nativeFxBands.value (offset - nativeui::kFxBandLanes);
        if (offset == nativeui::kLfoTargetsAction)
            return 0.0f;
        if (offset == nativeui::kFxEditorPower)
            return nativeFxHeader.state().on() ? 1.0f : 0.0f;
        if (nativeui::isFilterChainMenu (offset))
            return static_cast<float> (filterRoutingChoice()) / nativeui::kFilterChainLastChoice;
        if (nativeui::isMixerStereoOffset (offset))
            return nativeStereoMeters[offset - nativeui::kMixerStereoBase].load (std::memory_order_relaxed);
        if (nativeui::isModLiveOffset (offset))
            return nativeModLive[offset - nativeui::kModLive].load (std::memory_order_relaxed) != 0 ? 1.0f : 0.0f;
        if (nativeui::isFxCpuOffset (offset))
            return nativeFxCpu.value (offset - nativeui::kFxCpu);
        if (offset == nativeui::kOscWaveView)
            return tabViewState[synthyboy_mpc::overlay::IInstanceView::kTabViewWaveView].load (std::memory_order_relaxed) > 0 ? 1.0f : 0.0f;
        if (offset == nativeui::kOscWaveViewShown)
            return nativeOscWaveViewShown.load (std::memory_order_acquire) ? 1.0f : 0.0f;
        if (offset == nativeui::kContentUndoRev)
        {
            const int wanted = contentUndoWanted.load (std::memory_order_acquire);   // a step that is asked for and not applied yet is what the host reads back
            return static_cast<float> (wanted >= 0 ? wanted : contentUndo.rev()) / 255.0f;
        }
        if (nativeui::isModDetailControlOffset (offset))
        {
            const int field = offset - nativeui::kModDetailControl;
            if (field == nativeui::moddetail::Confirm)
            {
                return (nativeModDetailNavigation.layout()
                        && nativeModDetailNavigation.at (nativeui::moddetail::Confirm).cell().source > 0) ? 1.0f : 0.0f;
            }
            return 0.0f;
        }
        if (nativeui::isModBoardControlOffset (offset))
        {
            const int field = nativeui::modBoardField (offset);
            if (field == nativeui::modboard::Gate)
                return nativeModBoard.layout() == 1 ? 1.0f : 0.0f;
            if (field == nativeui::modboard::ListGate)
                return nativeModBoard.layout() == 2 ? 1.0f : 0.0f;
            if (field >= nativeui::modboard::ListRowGate)
                return nativeModBoard.layout() == 2 && nativeModBoard.at (field).cell().target >= 0 ? 1.0f : 0.0f;
            return 0.0f;
        }
        if (const int bit = nativeui::listFlagBit (offset); bit >= 0)
            return (nativeListStateBits.load (std::memory_order_acquire) & (1u << bit)) != 0 ? 1.0f : 0.0f;
        if (nativeui::isMixerSoloVisualOffset (offset))
        {
            const int strip = offset - nativeui::kMixerSoloVisual;
            return static_cast<float> (std::clamp (nativeMixerSoloVisual[strip].load (std::memory_order_acquire),
                                                   0, nativeui::mixer::kLastVisualState))
                / nativeui::mixer::kLastVisualState;
        }
        if (nativeui::isMixerMuteVisualOffset (offset))
        {
            const int strip = offset - nativeui::kMixerMuteVisual;
            return static_cast<float> (std::clamp (nativeMixerMuteVisual[strip].load (std::memory_order_acquire),
                                                   0, nativeui::mixer::kLastVisualState))
                / nativeui::mixer::kLastVisualState;
        }
        if (nativeui::isMixerControlOffset (offset))
        {
            const int idx = offset - nativeui::kMixerControl;
            if (idx < nativeui::mixer::kMute)
            {
                const int strip = idx - nativeui::mixer::kSolo;
                return mixerBit (strip, true) ? 1.0f : 0.0f;
            }
            else
            {
                const int strip = idx - nativeui::mixer::kMute;
                return mixerBit (strip, false) ? 1.0f : 0.0f;
            }
        }
        if (nativeui::isMacroTargetOffset (offset))
            return 0.0f;
        if (nativeui::isOscWarpEnabledOffset (offset))
        {
            const int bit = offset == nativeui::kOscWarp1Enabled ? 1 : 2;
            return nativeOscSettings.layout() >= nativeui::osc::SettingsWavetable
                && (nativeOscWarpMask.load (std::memory_order_relaxed) & bit) != 0 ? 1.0f : 0.0f;
        }
        if (offset == nativeui::kModSourceAddPosition)
        {
            const auto add = nativeModTargets.at (nativeui::targets::Add).cell();
            return add.target < 0 ? 0.0f : static_cast<float> (add.source) / nativeui::targets::kAddInToolbar;
        }
        if (nativeui::isModTargetsOffset (offset))
        {
            const int field = offset - nativeui::kModTargets;
            return nativeModTargetValue (field, nativeModTargets.at (field).cell());
        }
        if (nativeui::isOscDetailPresentationOffset (offset))
            return oscDetailPresentationValue (offset);
        if (offset == nativeui::kFilterDualAvailable)
            return nativeFilterIndicators[0].load (std::memory_order_relaxed) >= nativeui::kFilterDualAvailableBit ? 1.0f : 0.0f;
        if (nativeui::isPzToolbarOffset (offset))
        {
            const int state = nativePzPresentation.load (std::memory_order_acquire);
            return offset == nativeui::kPzSource ? static_cast<float> (state & 3) / 2.0f
                 : offset == nativeui::kPzAvailability ? static_cast<float> (state >> 2) / 3.0f : 0.0f;
        }
        if (offset == nativeui::kMasterScaleInput)
            return scaleInput.load() >= ScaleInputArmed ? 1.0f : 0.0f;
        if (nativeui::isOscDetailOffset (offset))
        {
            namespace n = nativeui::oscdetail;
            const int handle = offset - nativeui::kOscDetail;
            return handle == n::kView ? static_cast<float> (nativeOscDetail.layout()) / n::LastFrame
                                     : oscDetailValue (handle, oscDetailCell (handle));
        }
        if (offset >= nativeui::kPlayOsc && offset < nativeui::kPlayLfoStandardSync)
        {
            namespace n = nativeui::playoscui;
            const int handle = offset - nativeui::kPlayOsc;
            const int view = nativePlayOsc.view();
            if (handle == 0)
                return static_cast<float> (n::Bank::frame (view)) / n::kLastView;
            if ((handle - 1) / n::kFields + 1 != n::Bank::source (view))
                return 0.0f;
            const int field = (handle - 1) % n::kFields;
            return nativePlayOscValue (field, nativePlayOsc.at (field).cell());
        }
        if (offset >= nativeui::kPlayEnvLfo)
        {
            const int field = nativePlayEnvLfoField (offset);
            if (field == kUnmappedPlayEnvLfoField)
                return 0.0f;
            return field < 0 ? static_cast<float> (nativePlayEnvLfo.layout()) / nativeui::playenvlfo::LastView
                             : nativePlayEnvLfoValue (field);
        }
        if (offset >= nativeui::kLfoDetail)
        {
            namespace n = nativeui::lfodetail;
            const int handle = offset - nativeui::kLfoDetail;
            const auto display = nativeLfoDetail.display();
            switch (handle)
            {
                case n::kViewHandle: return static_cast<float> (display.view) / n::LastView;
                case n::kPointState: return static_cast<float> (display.point) / n::LastPointState;
                case n::kHeaderBack: return display.headerBack ? 1.0f : 0.0f;
                case n::kVisibleRows: return static_cast<float> (display.rows) / n::kRows;
                default: return nativeLfoDetail.value (n::handleField (handle));
            }
        }
        if (offset >= nativeui::kFxChain)
            return nativeFxChain.value (offset - nativeui::kFxChain);
        if (offset >= nativeui::kLfoEditor)
        {
            namespace n = nativeui::lfoeditor;
            const int field = offset - nativeui::kLfoEditor;
            if (field == n::kView)
                return nativeLfoEditor.display().shown ? 1.0f : 0.0f;
            if (field == n::kScale)
                return nativeLfoEditor.display().scale ? 1.0f : 0.0f;
            if (field >= n::kAvailability)
                return nativeLfoEditor.at (n::kOptional[field - n::kAvailability]).cell().target >= 0 ? 1.0f : 0.0f;
            return nativeLfoEditor.value (field - n::kValues);
        }
        if (const int field = nativeOscSettingField (offset); field >= 0)
            return nativeOscSettingValue (nativeOscSettings.at (field).cell());
        if (offset >= nativeui::kOscAbcTitle && offset < nativeui::kFxHeader)
            return offset == nativeui::kOscAbcTitle ? nativeOsc.snapshot().abcTitleValue() : 0.0f;
        if (offset >= nativeui::kFxHeader)
        {
            namespace h = nativeui::fxheader;
            const int field = offset - nativeui::kFxHeader;   // ONE retargeted header: the handle IS the field
            if (field >= h::kFields)
                return 0.0f;
            if (h::State::isChoiceField (field))
                return nativeFxChoiceValue (field);
            return nativeFxHeader.value (field);
        }
        if (offset >= nativeui::kOscRoutingBySource)
            return nativeOsc.snapshot().routingValue (offset - nativeui::kOscRoutingBySource + 1);
        if (offset == nativeui::kOscSettingsView)
            return static_cast<float> (nativeOscSettings.layout()) / nativeui::osc::kLastSettings;
        if (offset >= nativeui::kMasterOutput)
        {
            namespace m = nativeui::master;
            const int field = offset - nativeui::kMasterOutput;
            if (field == m::Limiter)
                return outputStage.limiter() ? 1.0f : 0.0f;
            return field == m::ClearClip ? 0.0f : nativeMasterValues[field].load (std::memory_order_relaxed);
        }
        if (offset >= nativeui::kOscPower)
            return nativeOsc.snapshot().powerValue (offset - nativeui::kOscPower + 1);
        if (offset >= nativeui::kVoiceSequence)
        {
            const int field = offset - nativeui::kVoiceSequence;
            return nativeVoiceValue (field, nativeVoice.displayCell (field));
        }
        if (offset >= nativeui::kModNavigation)
            return nativeModNavigationValue (offset - nativeui::kModNavigation);
        if (offset == nativeui::kPlayLfoStandard)
            return playLfoIsStandard() ? 1.0f : 0.0f;
        if (offset == nativeui::kEnvView)
            return static_cast<float> (nativeEnvEditor.layout());
        if (offset >= nativeui::kEnvFields)
            return nativeEnvValue (offset - nativeui::kEnvFields, nativeEnvEditor.at (offset - nativeui::kEnvFields).cell().target);
        if (offset >= nativeui::kModFields)
        {
            const int real = nativeMod.at (offset - nativeui::kModFields).cell().target;
            return real >= 0 ? qReadNorm (real) : 0.0f;
        }
        if (offset >= nativeui::kModRows)
            return static_cast<float> (nativeModRows[offset - nativeui::kModRows].load (std::memory_order_relaxed)) / nativeui::mod::kLastSlot;
        if (offset == nativeui::kModView)
            return static_cast<float> (nativeMod.layout()) / nativeui::mod::kLastView;
        if (offset == nativeui::kMasterView)
            return static_cast<float> (nativeMasterSkinPanel.load (std::memory_order_relaxed)) / nativeui::master::kLastFrame;
        if (offset >= nativeui::kOscBase)
            return nativeOsc.snapshot().value (offset - nativeui::kOscBase);
        if (offset == nativeui::kFilterBase)
            return static_cast<float> (nativeFilter.layout()) / nativeui::kFilterLastViewFrame;
        if (offset >= nativeui::kFilterIndicatorBase)
            return static_cast<float> (nativeFilterIndicators[offset - nativeui::kFilterIndicatorBase].load (std::memory_order_relaxed) & nativeui::kFilterIndicatorLastFrame) / nativeui::kFilterIndicatorLastFrame;
        if (offset >= nativeui::kFilterValueBase)
            return nativeFilterValue (offset - nativeui::kFilterValueBase);
        if (offset >= nativeui::kLfoBase)
            return nativeLfo.value (offset - nativeui::kLfoBase);
        if (offset >= nativeui::kFxValueBase)
        {
            if (offset == nativeui::kFxLayout)
                return static_cast<float> (nativeFxCells.layout()) / nativeui::kFxLayoutLast;
            if (offset >= nativeui::kFxKindBase && offset < nativeui::kFxLayout)
                return static_cast<float> (nativeui::fxSlotKind (nativeFxCells.at (offset - nativeui::kFxKindBase).cell().kind)) / nativeui::kFxSlotKindLast;
            if (offset == nativeui::kFilterStyleMode)
                return nativeFilterStyleMode();
            const auto menu = nativeFilterMenu (offset);
            if (menu.slot >= 0)
                return nativeFxValue (menu.cell());
            return nativeFxValue (nativeFxEndpoint (offset).cell());
        }
        return 0.0f;
    }

    float nativeEnvValue (int field, int target) const noexcept
    {
        namespace n = nativeui::env;
        if (field == n::TagCount)   // read-only gate: shown tags / 3 (no cell behind it)
            return static_cast<float> (std::min (nativeEnvTagCount.load (std::memory_order_relaxed), 3)) / 3.0f;
        if (target < 0 || field == n::Targets || field == n::Fit)   // the two header buttons are actions: every press is a new write
            return 0.0f;
        return qReadNorm (target);
    }

    /** Filter MODEL and STYLE each use one handle; the STYLE cell carries its current model. */
    nativeui::FilterCellBank::Snapshot nativeFilterMenu (int offset) const noexcept
    {
        if (offset == nativeui::kFilterStyleMenu)
            return nativeFilter.at (nativeui::FilterStyle);
        if (offset == nativeui::kFxDomainBase + nativeui::kFxModel)
            return nativeFilter.at (nativeui::FilterModel);
        return {};
    }

    float nativeFilterStyleMode() const noexcept
    {
        const auto cell = nativeFilter.at (nativeui::FilterStyle).cell();
        const int model = nativeui::fxStyleModel (cell.kind);
        if (cell.target < 0 || model < 0)
            return 0.0f;
        return synthyboy::filters::filterModelStyleCount (model) > 1 ? 1.0f : 0.5f;
    }

    /** The unified control slot (Parameter kFxValueBase + 0..9) of the effect panel; the domain handles belong to the Filter tab alone (nativeFilterMenu). */
    nativeui::FxCellBank::Snapshot nativeFxEndpoint (int offset) const noexcept
    {
        if (offset >= nativeui::kFxValueBase && offset < nativeui::kFxValueBase + nativeui::kFxSlotCount)
        {
            const auto snapshot = nativeFxCells.at (offset - nativeui::kFxValueBase);
            if (nativeui::fxCellProxy (snapshot.cell().kind))
                return snapshot;
        }
        return {};
    }

    /** The value of the panel choice slot behind the header field Choice0..3: the engine value of its parameter, the band (Compressor BAND) as band / 2. */
    float nativeFxChoiceValue (int field) const noexcept
    {
        const int index = (field - nativeui::fxheader::Choice0) / 4;
        const auto cell = nativeFxChoices.at (index).cell();
        if (cell.target == nativeui::FxChoiceBank::kBandSentinel)
            return static_cast<float> (std::clamp (nativeFxHeader.state().band, 0, 2)) / 2.0f;
        return nativeFxValue (cell);
    }

    /** The display text of a bound FX cell (a choice reads as its name, a style as the name of the filter model's style, anything else through the engine's own formatter). */
    void fxCellDisplay (const nativeui::FxCell& cell, char* buf, size_t cap) const
    {
        buf[0] = '\0';
        if (cell.target < 0 || cell.source < 0)
            return;
        const auto& source = synthyboy::paramTable()[cell.source];
        const float plain = synthyboy::fromNormalised (source, qReadNorm (cell.target));
        const int model = nativeui::fxStyleModel (cell.kind);
        const int choice = static_cast<int> (std::lround (plain));
        if (model >= 0)
        {
            const auto* names = synthyboy_mpc::ui::shownFilterStyleNames (model, synthyboy::filters::filterModelStyleNames (model));
            const int n = synthyboy::filters::filterModelStyleCount (model);
            synthyboy_mpc::putBounded (buf, cap, n > 0 && names != nullptr ? names[std::clamp (choice, 0, n - 1)] : "");
        }
        else if (source.choices != nullptr && choice >= 0 && choice < source.numChoices)
            synthyboy_mpc::putBounded (buf, cap, synthyboy_mpc::ui::shownChoice (source.key, choice, source.choices[choice]));
        else
            synthyboy_mpc::overlay::uibind::formatValue (source, plain, buf, cap);
    }

    float nativeFxValue (const nativeui::FxCell& cell) const noexcept
    {
        return cell.target >= 0 ? nativeui::fxUiValue (cell, qReadNorm (cell.target)) : 0.0f;
    }

