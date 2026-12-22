// SynthyBoy - MPC VST2 shell: the report loop of the display thread: what the host is told of the native UI handles, the Q groups, the Play proxies and the parameter names.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp, included inside struct PluginInstance.
    void reportNativeValue (AEffect* e, int offset, float value, bool force = false)
    {
        if (value == nativeUiReported[offset] && ! force)
            return;
        nativeUiReported[offset] = value;
        if (const int hostIdx = synthyboy_mpc::hostmap::internalToHost (nativeUiBase() + offset); hostIdx >= 0)   // a handle no skin binds is not on the host list: the host is told nothing
            audioMaster (e, audioMasterAutomate, hostIdx, 0, nullptr, value);
    }

    void nativeLfoEditorPoll (AEffect* e)
    {
        namespace n = nativeui::lfoeditor;
        constexpr int base = nativeui::kLfoEditor;
        const bool shown = nativeLfoEditor.display().shown;
        if (! shown && nativeUiReported[base + n::kView] == 0.0f)
            return;
        for (int field = 0; field < n::kCount; ++field)
        {
            const auto link = nativeLfoEditor.at (field);
            const bool moved = nativeLfoEditor.needsReport (link);
            const bool acknowledged = std::exchange (nativeLfoEditorAcks[field], false);
            reportNativeValue (e, base + n::kValues + field, nativeLfoEditor.value (field),
                               shown && (moved || acknowledged));
            if (moved)
                nativeLfoEditor.report (link);
        }
        for (int field = n::kAvailability; field <= n::kScale; ++field)
            reportNativeValue (e, base + field, nativeUiValue (base + field));
        reportNativeValue (e, base + n::kView, shown ? 1.0f : 0.0f);
    }

    void nativeLfoPickPoll (AEffect* e)
    {
        namespace n = nativeui::lfopick;
        constexpr int base = nativeui::kLfoPick;
        const auto view = nativeLfoPick.view();
        if (view == n::Hidden && nativeUiReported[base + n::kViewHandle] == 0.0f)
            return;
        for (int field = 0; field < n::kCount; ++field)
        {
            const auto link = nativeLfoPick.at (field);
            const bool moved = nativeLfoPick.needsReport (link);
            const bool acknowledged = std::exchange (nativeLfoPickAcks[field], false);
            if (moved)
                nativeLfoPick.report (link);
            reportNativeValue (e, base + n::fieldHandle (field), nativeLfoPick.value (field),
                               view != n::Hidden && (moved || acknowledged));
        }
        reportNativeValue (e, base + n::kViewHandle, static_cast<float> (view) / n::LastView);
    }

    void nativeLfoDetailPoll (AEffect* e)
    {
        namespace n = nativeui::lfodetail;
        constexpr int base = nativeui::kLfoDetail;
        const auto display = nativeLfoDetail.display();
        if (display.view == n::Hidden && nativeUiReported[base + n::kViewHandle] == 0.0f)
            return;
        for (int field = 0; field < n::kCount; ++field)
        {
            const auto link = nativeLfoDetail.at (field);
            const bool moved = nativeLfoDetail.needsReport (link);
            const bool acknowledged = std::exchange (nativeLfoDetailAcks[field], false);
            if (moved)
                nativeLfoDetail.report (link);
            reportNativeValue (e, base + n::fieldHandle (field), nativeLfoDetail.value (field),
                               display.view != n::Hidden && (moved || acknowledged));
        }
        reportNativeValue (e, base + n::kPointState, static_cast<float> (display.point) / n::LastPointState);
        reportNativeValue (e, base + n::kHeaderBack, display.headerBack ? 1.0f : 0.0f);
        reportNativeValue (e, base + n::kVisibleRows, static_cast<float> (display.rows) / n::kRows);
        reportNativeValue (e, base + n::kViewHandle, static_cast<float> (display.view) / n::LastView);
    }

    /** Cold pre-population of the FX tab (page-load pattern rule 7): a private FxUi builds the Main rack (its first effect selected, or the empty chain with its + tile) and publishes it through the
        view hooks, then every FX bank is suspended: the values, kinds, texts and icons are readable for the first visit, no write is armed and no gesture or Q group is claimed. A live FX tab is left alone. */
    void prepareFxPresentation()
    {
        namespace ov = synthyboy_mpc::overlay;
        std::lock_guard<std::recursive_mutex> guard (fxPresentationMutex);
        if (! nativeFxChain.suspended() && nativeFxChain.value (nativeui::fxchain::View) > 0.0f)
            return;
        auto fx = std::make_unique<ov::FxUi>();
        synthyboy::LiveValues liveValues;
        ov::page::Input in;
        in.live = overlayView.live (liveValues) ? &liveValues : nullptr;
        fxPublishReadOnly = true;
        fx->prepareSnapshot (overlayView, in);
        fxPublishReadOnly = false;
        overlayView.suspendNativeFx();
        preparedFxDue.store (true, std::memory_order_release);
    }

    /** Cold pre-population of the Mod tab (page-load pattern rule 7): a private ModUi publishes the matrix/navigation banks, which are then suspended. A live Mod tab is left alone. */
    void prepareModPresentation()
    {
        namespace ov = synthyboy_mpc::overlay;
        if (nativeMod.layout() > 0 && ! nativeMod.suspended())
            return;
        auto mod = std::make_unique<ov::ModUi>();
        mod->prepareSnapshot (overlayView);
    }

    /** The engine parameters the constructor wrote with a side effect (IEngine::applyDefaultParams); the host test reads it. */
    int defaultParamWrites = 0;
    /** How many times preparePlayPresentation () has run (the host tests). */
    std::atomic<unsigned> playPresentationRuns { 0 };
    /** A program or state load, and the constructor, ask for the Play presentation: it builds five UI models, which the host's thread (effSetProgram, effSetChunk, VSTPluginMain) must not pay for. The display thread
        builds it at its next tick ("Play presentation", before the polls that report it; the wake makes that tick follow at once). Offline use (synchronousLoads) builds it before the call returns, as it applies
        everything else. */
    std::atomic<bool> playPresentationDue { false };
    void requestPlayPresentation()
    {
        if (synchronousLoads.load (std::memory_order_relaxed))
        {
            preparePlayPresentation();
            return;
        }
        playPresentationDue.store (true, std::memory_order_release);
        displayWake.wake();
    }
    /** The display thread, every tick, before the polls that report the presentation. */
    void playPresentationPoll()
    {
        if (playPresentationDue.exchange (false, std::memory_order_acq_rel))
            preparePlayPresentation();
    }

    void preparePlayPresentation()
    {
        namespace ov = synthyboy_mpc::overlay;
        playPresentationRuns.fetch_add (1u, std::memory_order_relaxed);
        prepareFxPresentation();
        prepareModPresentation();
        // Private models build the exact same compact bindings as Play without touching
        // the displayed page, its Q group, pending gestures or the audio engine.
        auto osc = std::make_unique<ov::OscUi>();
        std::string sourceName;
        const auto oscState = osc->prepareCompactPresentation (overlayView, sourceName);
        auto lfo = std::make_unique<ov::LfoUi>();
        lfo->prepareCompactPresentation (overlayView);
        const auto envLfo = ov::PlayEnvLfo::compactPresentation (overlayView, *lfo);
        {
            std::lock_guard<std::mutex> guard (playPresentationMutex);
            if (oscState.preset == overlayView.stateGeneration() && oscState.selection == overlayView.playOscSelectionRevision()
                && envLfo.context.preset == oscState.preset && envLfo.context.selection == overlayView.nativePlayEnvLfoRevision())
            {
                nativePlayOsc.publish (oscState, false);
                nativePlayEnvLfo.publish (envLfo, false);
                std::atomic_store (&nativePlayOscSourceName, std::make_shared<const std::string> (std::move (sourceName)));
                preparedOscDue.store (true, std::memory_order_release);
                preparedEnvLfoDue.store (true, std::memory_order_release);
            }
        }
        // Seed the standalone Osc A read-only presentation without claiming gestures or Q groups.
        const uint64_t oscPreset = overlayView.stateGeneration();
        auto standaloneOsc = std::make_unique<ov::OscUi>();
        const auto oscRoot = standaloneOsc->prepareStandaloneRoot (overlayView, synthyboy_mpc::playosc::kA, oscPreset);
        const bool oscPowered = ov::OscPageUi::isInstanceOn (overlayView, synthyboy_mpc::playosc::kA);
        const nativeui::osc::ViewState oscView {
            synthyboy_mpc::playosc::kA, oscPowered, oscPreset,
            ov::OscPageUi::currentDestination (overlayView, synthyboy_mpc::playosc::kA), oscPowered
        };
        std::lock_guard<std::mutex> oscGuard (oscPresentationMutex);
        if (oscPreset != overlayView.stateGeneration())
            return;
        if (nativeOsc.snapshot().source() != 0 && ! nativeOsc.suspended() && nativeOsc.preset() == oscPreset)
            return;
        nativeOsc.publish (oscView, false);
        nativeOscSettings.publish (synthyboy_mpc::playosc::kA, oscRoot.settingsView, oscRoot.settingsFields.data(), false);
        if (oscRoot.settingsView >= nativeui::osc::SettingsWavetable)
            publishOscAbcState (oscRoot.warpMask, oscRoot.sourceLabel.c_str());
        nativeOscDetail.publish (oscRoot.detail, false);
        preparedOscTabDue.store (true, std::memory_order_release);
        preparedOscSettingsDue.store (true, std::memory_order_release);
        preparedOscDetailDue.store (true, std::memory_order_release);
    }

    void nativePlayOscPoll (AEffect* e)
    {
        constexpr int base = nativeui::kPlayOsc;
        nativePlayOsc.poll (nativeUiReported[base], [&] (int field, nativeui::FxCell cell) {
            return nativePlayOscValue (field, cell);
        }, [&] (int handle, float value, bool force) {
            reportNativeValue (e, base + handle, value, force);
            if (const int shown = handle > 0 ? playOscShownOffset ((handle - 1) % nativeui::playoscui::kFields) : -1; shown >= 0)
                reportNativeValue (e, shown, value, force);
        }, preparedOscDue.exchange (false, std::memory_order_acq_rel));
        pollLabelNotice (playOscLabel);
    }

    void nativePlayEnvLfoPoll (AEffect* e)
    {
        namespace n = nativeui::playenvlfo;
        constexpr int base = nativeui::kPlayEnvLfo;
        const float view = nativeUiValue (base);
        if ((! preparedEnvLfoDue.exchange (false, std::memory_order_acq_rel) && nativePlayEnvLfo.suspended()) || (view == 0.0f && nativeUiReported[base] == 0.0f))
            return;
        for (int field = 0; field < n::Count; ++field)
        {
            const auto link = nativePlayEnvLfo.at (field);
            const bool moved = nativePlayEnvLfo.report (link);
            const int offset = field == n::StandardSync ? nativeui::kPlayLfoStandardSync
                             : field == n::Retrig       ? nativeui::kPlayLfoRetrig
                                                        : base + 1 + field;
            reportNativeValue (e, offset, nativePlayEnvLfoValue (field), moved && view != 0.0f);
        }
        reportNativeValue (e, base, view);
    }

    void nativeLfoPoll (AEffect* e)
    {
        namespace n = nativeui::lfo;
        if (nativeLfoRetireDue.load (std::memory_order_acquire) && ! choiceListHeld())
        {
            nativeLfoRetireDue.store (false, std::memory_order_release);
            nativeLfo.retire();
        }
        const uint64_t active = nativeLfo.publication();
        if (active == 0 && nativeLfoAnnounced == 0)
            return;
        const bool moved = active != nativeLfoAnnounced;
        std::array<float, n::kCount> values {};
        if (active != 0)
            for (int field = 0; field < n::kCount; ++field)
                values[field] = nativeLfo.value (field);
        if (nativeLfo.publication() != active)
            return;
        const int layout = static_cast<int> (std::lround (values[n::kLayout] * n::kLayoutLast));
        const bool syncChanged = values[n::kSync] != nativeUiReported[nativeui::kLfoBase + n::kSync];
        for (int field = 0; field < n::kCount; ++field)
        {
            // These cells are visible in every standard layout, even when their writes are disarmed.
            // Report the stored values so a disabled cell never inherits another LFO's display.
            const bool readOnly = layout >= 1 && layout <= 3 && (field == n::kRise || field == n::kHost || field == n::kMono);
            if (field != n::kLayout && field != n::kAction && field != n::kView && ((active & n::bit (field)) != 0 || readOnly))
                reportNativeValue (e, nativeui::kLfoBase + field, values[field], moved || (field == n::kDivision && syncChanged));
        }
        reportNativeValue (e, nativeui::kLfoBase + n::kLayout, values[n::kLayout]);
        nativeLfo.report (active);
        nativeLfoAnnounced = active;
    }

    void nativeFilterPoll (AEffect* e)
    {
        for (int slot = 0; slot < nativeui::kPzActionSlots; ++slot)
        {
            const auto link = nativePzActions.at (slot);
            reportNativeValue (e, nativeui::pzActionOffset (slot), 0.0f, nativePzAcks[slot]
                               || (link.cell().target >= 0 && nativePzActions.needsReport (link)));
            nativePzActions.report (link);
            nativePzAcks[slot] = false;
        }
        reportNativeValue (e, nativeui::kPzAvailability, nativeUiValue (nativeui::kPzAvailability));
        reportNativeValue (e, nativeui::kPzSource, nativeUiValue (nativeui::kPzSource));
        if (nativeFilterRetireDue.load (std::memory_order_acquire) && ! choiceListHeld())
        {
            nativeFilterRetireDue.store (false, std::memory_order_release);
            for (int i = 0; i < nativeui::kFilterCurveStateValues; ++i)
                nativeFilterCurve[i].store (0.0f, std::memory_order_relaxed);
            for (int i = 0; i < nativeui::kFilterIndicators; ++i)
                nativeFilterIndicators[i].store (0, std::memory_order_relaxed);
            nativeFilter.publish (0, nullptr);
        }
        const float view = nativeUiValue (nativeui::kFilterBase);
        if (view == 0.0f && nativeUiReported[nativeui::kFilterBase] == 0.0f)
            return;
        for (int i = 0; i < nativeui::kFilterChainRoutes; ++i)
            reportNativeValue (e, nativeui::kFilterChainMenu + i, nativeUiValue (nativeui::kFilterChainMenu + i));
        for (int slot = 0; slot < nativeui::FilterSlots; ++slot)
        {
            const auto link = nativeFilter.at (slot);
            const bool moved = nativeFilter.needsReport (link);
            reportNativeValue (e, nativeui::kFilterValueBase + slot, nativeFilterValue (slot), moved);
            const auto cell = link.cell();
            if (slot == nativeui::FilterModel || slot == nativeui::FilterStyle)
            {
                const int offset = slot == nativeui::FilterStyle ? nativeui::kFilterStyleMenu : nativeui::kFxDomainBase + nativeui::kFxModel;
                reportNativeValue (e, offset, nativeFxValue (cell), moved);
            }
            if (moved)
                nativeFilter.report (link);
        }
        reportNativeValue (e, nativeui::kFilterStyleMode, nativeFilterStyleMode());
        for (int offset = nativeui::kFilterIndicatorBase; offset < nativeui::kOscBase; ++offset)
            reportNativeValue (e, offset, nativeUiValue (offset));
        reportNativeValue (e, nativeui::kFilterDualAvailable, nativeUiValue (nativeui::kFilterDualAvailable));
        reportNativeValue (e, nativeui::kFilterBase, view);
    }

    void nativeOscPoll (AEffect* e)
    {
        namespace n = nativeui::osc;
        if (! preparedOscTabDue.exchange (false, std::memory_order_acq_rel) && nativeOsc.suspended())
            return;
        const auto state = nativeOsc.snapshot();
        if (state.bindingRevision() == nativeOscAnnounced && state.source() == 0)
            return;
        const bool moved = state.bindingRevision() != nativeOscAnnounced;
        for (int source = 1; source <= n::kLastSource; ++source)
        {
            const bool activeSource = state.displaysSource (source);
            reportNativeValue (e, nativeui::kOscPower + source - 1, state.powerValue (source), moved && activeSource);
            reportNativeValue (e, nativeui::kOscRoutingBySource + source - 1, state.routingValue (source), moved && activeSource);
        }
        reportNativeValue (e, nativeui::kOscAbcTitle, state.abcTitleValue(), moved && n::isAbcSource (state.source()));
        if (state.source() != 0)
        {
            if (state.visibility() == n::kRootOn)
                reportNativeValue (e, nativeui::kOscBase + n::kRouting, state.value (n::kRouting), moved);
            reportNativeValue (e, nativeui::kOscBase + n::kSource, state.value (n::kSource), moved);
        }
        reportNativeValue (e, nativeui::kOscBase + n::kVisibility, state.value (n::kVisibility));
        nativeOsc.report (state);
        nativeOscAnnounced = state.bindingRevision();
    }

    void nativeMasterPoll (AEffect* e)
    {
        namespace m = nativeui::master;
        constexpr int base = nativeui::kMasterOutput;
        const float view = nativeUiValue (nativeui::kMasterView);
        if (nativeMasterView.load (std::memory_order_relaxed) == m::Main)
        {
            const int polyphony = nativeMasterPolyphony.load (std::memory_order_relaxed);
            for (int field = 0; field < m::ClearClip; ++field)
                reportNativeValue (e, base + field, nativeUiValue (base + field),
                                   field == m::VoiceCount && polyphony != nativeMasterReportedPolyphony);
            nativeMasterReportedPolyphony = polyphony;
        }
        if (nativeMasterClearAck.exchange (false, std::memory_order_relaxed))
            reportNativeValue (e, base + m::ClearClip, 0.0f, true);
        reportNativeValue (e, nativeui::kMasterScaleInput, nativeUiValue (nativeui::kMasterScaleInput));
        reportNativeValue (e, nativeui::kMasterView, view);
    }

    void nativeOscDetailPoll (AEffect* e)
    {
        namespace n = nativeui::oscdetail;
        constexpr int base = nativeui::kOscDetail;
        if (! preparedOscDetailDue.exchange (false, std::memory_order_acq_rel) && nativeOscDetail.suspended())
            return;
        const float view = nativeUiValue (base);
        if (view == 0.0f && nativeUiReported[base] == 0.0f)
            return;
        for (int field = 0; field < n::kBindings; ++field)
        {
            const auto snapshot = nativeOscDetail.at (field);
            const bool rebound = nativeOscDetail.needsReport (snapshot);
            const auto cell = snapshot.cell();
            const bool rootLoad = field >= n::kRootLoad;
            const int handle = field < n::kCells ? n::kValue + field : n::kNavigation + field - n::kBack;
            const int offset = rootLoad ? nativeui::kOscRootLoad : base + handle;
            reportNativeValue (e, offset, rootLoad ? 0.0f : oscDetailValue (handle, cell),
                               (rebound && cell.target >= 0) || nativeOscDetailAcks[field]);
            if (field < n::kCells)
            {
                reportNativeValue (e, base + n::kKind + field, oscDetailValue (n::kKind + field, cell));
                if (cell.kind >= n::kFirstMenuKind)
                {
                    const int menuIndex = cell.kind - n::kFirstMenuKind;
                    const int menuHandle = n::kMenusBase + menuIndex;
                    reportNativeValue (e, nativeui::oscDetailMenuOffset (menuIndex), oscDetailValue (menuHandle, cell), rebound);
                }
            }
            if (rebound)
                nativeOscDetail.report (snapshot);
            nativeOscDetailAcks[field] = false;
        }
        for (const int offset : { nativeui::kOscSetupPitchPanel, nativeui::kOscDetailModeCaption, nativeui::kOscRootLoadView })
            reportNativeValue (e, offset, oscDetailPresentationValue (offset));
        reportNativeValue (e, base, view);
    }

    void nativeOscSettingsPoll (AEffect* e)
    {
        if (! preparedOscSettingsDue.exchange (false, std::memory_order_acq_rel) && nativeOscSettings.suspended())
            return;
        const float view = nativeUiValue (nativeui::kOscSettingsView);
        if (view == 0.0f && nativeUiReported[nativeui::kOscSettingsView] == 0.0f)
            return;
        pollLabelNotice (oscSourceLabelNotice);
        for (int field = 0; field < nativeui::osc::kSettingsAll; ++field)
        {
            const auto snapshot = nativeOscSettings.at (field);
            const bool moved = nativeOscSettings.needsReport (snapshot);
            const int offset = field < nativeui::osc::kSettings ? nativeui::kOscSettings + field
                : nativeui::kOscAbcSettings + field - nativeui::osc::kSettings;
            reportNativeValue (e, offset, nativeOscSettingValue (snapshot.cell()), moved || nativeOscSettingAcks[field]);
            nativeOscSettings.report (snapshot);
            nativeOscSettingAcks[field] = false;
        }
        reportNativeValue (e, nativeui::kOscWarp1Enabled, nativeUiValue (nativeui::kOscWarp1Enabled));
        reportNativeValue (e, nativeui::kOscWarp2Enabled, nativeUiValue (nativeui::kOscWarp2Enabled));
        reportNativeValue (e, nativeui::kOscSettingsView, view);
    }

    /** The five FX banks report in the order the page-load pattern asks (rule 8): the values, kinds, texts and icons first, the layout / view / source gates last, so the host
        never shows a gate before what it opens. A suspended bank (the tab was left) reports nothing; `due` lets prepareFxPresentation() publish it once. */
    bool nativeFxHeaderPoll (AEffect* e, bool due)
    {
        if (! due && nativeFxHeader.suspended())
            return false;
        constexpr int base = nativeui::kFxHeader;
        nativeFxHeader.poll ([&] (int field, float value, bool force)
        {
            reportNativeValue (e, base + field, value, force);
        });
        reportNativeValue (e, nativeui::kFxEditorPower, nativeFxHeader.state().on() ? 1.0f : 0.0f);
        return nativeFxHeader.takeLabelsChanged();
    }

    bool nativeFxChoicesPoll (AEffect* e, bool due)
    {
        if (! due && nativeFxChoices.suspended())
            return false;
        namespace h = nativeui::fxheader;
        bool rebound = false;
        for (int index = 0; index < nativeui::kFxChoices; ++index)
        {
            const auto link = nativeFxChoices.at (index);
            const bool moved = nativeFxChoices.needsReport (link);
            const int field = h::choiceField (index);
            reportNativeValue (e, nativeui::kFxHeader + field, link.cell().target != -1 ? nativeFxChoiceValue (field) : 0.0f, moved);
            if (moved)
            {
                nativeFxChoices.report (link);
                rebound = true;
            }
        }
        return rebound;
    }

    bool nativeFxChainPoll (AEffect* e, bool due)
    {
        if (! due && nativeFxChain.suspended())
            return false;
        namespace c = nativeui::fxchain;
        bool labelChanged = false;
        nativeFxChain.poll ([&] (int field, float value, bool force)
        {
            reportNativeValue (e, nativeui::kFxChain + field, value, force);
            labelChanged |= force && field >= c::Select && field < c::Icon;
        });
        return labelChanged;
    }

    bool nativeFxBandsPoll (AEffect* e, bool due)
    {
        if (! due && nativeFxBands.suspended())
            return false;
        return nativeFxBands.poll ([&] (int handle, float value, bool force)
        {
            reportNativeValue (e, nativeui::kFxBandLanes + handle, value, force);
        });
    }

    /** The ten unified control slots (value + kind); the panel layout gate kFxLayout follows after the header (nativeUiPoll). */
    bool nativeFxCellsPoll (AEffect* e, bool due)
    {
        if (! due && nativeFxCells.suspended())
            return false;
        bool rebound = false;
        for (int slot = 0; slot < nativeui::kFxSlotCount; ++slot)
        {
            const auto snapshot = nativeFxCells.at (slot);
            const auto cell = snapshot.cell();
            const bool moved = nativeFxCells.needsReport (snapshot);
            if (cell.target >= 0 && nativeui::fxCellProxy (cell.kind))
                reportNativeValue (e, nativeui::kFxValueBase + slot, nativeFxValue (cell), moved);
            reportNativeValue (e, nativeui::kFxKindBase + slot, static_cast<float> (nativeui::fxSlotKind (cell.kind)) / nativeui::kFxSlotKindLast);
            if (moved)
            {
                nativeFxCells.report (snapshot);
                rebound |= cell.target >= 0;
            }
        }
        return rebound;
    }

    void refreshNativeMixerVisuals (bool useLive = true) noexcept
    {
        if (engine == nullptr)
            return;
        const uint32_t bits = mixerDesired (mixerState.load());
        const auto route = synthyboy::computeMixerRouteState (bits >> kMixerBits, bits & kMixerMask, [this] (int idx) noexcept {
            return static_cast<unsigned> (idx) < synthyboy::kMaxParams
                ? paramMirror[idx].load (std::memory_order_relaxed) : 0.0f;
        }, synthyboy::kMixerRouteUnavailable, useLive ? engine->mixerRouteSnapshot() : 0u);
        for (int s = 0; s < nativeui::kMixerStrips; ++s)
        {
            nativeMixerSoloVisual[s].store (route.soloVisual[s], std::memory_order_release);
            nativeMixerMuteVisual[s].store (route.muteVisual[s], std::memory_order_release);
        }
    }

    void nativeMixerPoll (AEffect* e)
    {
        if (nativeMetersDue.load (std::memory_order_acquire) && nativeMetersDue.exchange (false, std::memory_order_acq_rel))
        {
            // Leaving the mixer also writes a final zero, after its input gate is disabled.
            for (int i = 0; i < nativeui::kMixerStereoFields * nativeui::kMixerStrips; ++i)
                reportNativeValue (e, nativeui::kMixerStereoBase + i, nativeStereoMeters[i].load (std::memory_order_relaxed));
        }
        if (mixerHandlesDue.load (std::memory_order_acquire) && mixerHandlesDue.exchange (false, std::memory_order_acq_rel))
        {
            // the host's toggle Buttons hold the values they last knew: after a load that replaced the masks the host must get the desired values (forced: what we reported before is not what
            // the host holds after the user's own taps), otherwise the next tap would flip a stale state and do nothing
            for (int s = 0; s < nativeui::kMixerStrips; ++s)
            {
                if (s < nativeui::kMixerStrips - 1) // MAIN has FX enable, not a Solo control.
                    reportNativeValue (e, nativeui::kMixerControl + nativeui::mixer::kSolo + s, nativeUiValue (nativeui::kMixerControl + nativeui::mixer::kSolo + s), true);
                reportNativeValue (e, nativeui::kMixerControl + nativeui::mixer::kMute + s, nativeUiValue (nativeui::kMixerControl + nativeui::mixer::kMute + s), true);
            }
        }
        const bool enabled = nativeMixerActive.load (std::memory_order_relaxed);
        const bool changed = mixerVisualsDue.exchange (false, std::memory_order_acq_rel);
        if (! enabled && ! changed)
            return; // the read-only cache survives exit; only the meters are cleared
        refreshNativeMixerVisuals (enabled);
        for (int s = 0; s < nativeui::kMixerStrips; ++s)
        {
            reportNativeValue (e, nativeui::kMixerSoloVisual + s, nativeUiValue (nativeui::kMixerSoloVisual + s));
            reportNativeValue (e, nativeui::kMixerMuteVisual + s, nativeUiValue (nativeui::kMixerMuteVisual + s));
        }
    }

    bool fxCardChangedThisPoll = false; // display thread, consumed by the following Q poll
    bool fxQNamesDue = false;

    void nativeUiPoll (AEffect* e)
    {
        // FX: values, kinds, texts and icons of every bank first, then the header (Source, Layout last) and the chain view (page-load pattern rule 8).
        const bool fxDue = preparedFxDue.exchange (false, std::memory_order_acq_rel);
        const float previousFxSource = nativeUiReported[nativeui::kFxHeader];
        bool fxLabelsChanged = nativeFxChoicesPoll (e, fxDue);
        fxLabelsChanged |= nativeFxCellsPoll (e, fxDue);
        fxLabelsChanged |= nativeFxBandsPoll (e, fxDue);
        fxLabelsChanged |= nativeFxChainPoll (e, fxDue);
        fxLabelsChanged |= nativeFxHeaderPoll (e, fxDue);
        nativeFxCpu.poll ([&] (int handle, float value) { reportNativeValue (e, nativeui::kFxCpu + handle, value); });
        reportNativeValue (e, nativeui::kOscWaveView, nativeUiValue (nativeui::kOscWaveView));
        reportNativeValue (e, nativeui::kOscWaveViewShown, nativeUiValue (nativeui::kOscWaveViewShown));
        if (fxDue || ! nativeFxCells.suspended())
            reportNativeValue (e, nativeui::kFxLayout, nativeUiValue (nativeui::kFxLayout));   // the panel gate after every value and text it opens
        const float currentFxSource = nativeUiReported[nativeui::kFxHeader];
        fxCardChangedThisPoll = previousFxSource > 0.0f && currentFxSource > 0.0f && previousFxSource != currentFxSource;
        if (previousFxSource <= 0.0f && currentFxSource > 0.0f)
            pageSwitchNamesPending = true;   // the FX tab was entered: the Q-Link names follow the trailing edge of the page switch
        nativeLfoPoll (e);
        nativeLfoEditorPoll (e);
        nativeLfoDetailPoll (e);
        nativeLfoPickPoll (e);
        nativePlayEnvLfoPoll (e);
        nativePlayOscPoll (e);
        nativeFilterPoll (e);
        nativeOscPoll (e);
        nativeOscSettingsPoll (e);
        nativeOscDetailPoll (e);
        nativeMasterPoll (e);
        nativeMixerPoll (e);
        if (nativeMacroTargets.layout() || nativeMacroTargetAck >= 0)
        {
            for (int i = 0; i < nativeui::kMacroTargetCount; ++i)
            {
                const auto link = nativeMacroTargets.at (i);
                reportNativeValue (e, nativeui::kMacroTarget + i, 0.0f,
                                   i == nativeMacroTargetAck || nativeMacroTargets.needsReport (link));
                nativeMacroTargets.report (link);
            }
            nativeMacroTargetAck = -1;
        }
        nativeModTargetsPoll (e);
        nativeModPoll (e);
        nativeModNavigationPoll (e);
        if (nativeModDetailNavigation.layout())
        {
            for (int i = 0; i < nativeui::moddetail::kHandles; ++i)
            {
                const auto link = nativeModDetailNavigation.at (i);
                const float val = (i == nativeui::moddetail::Confirm)
                    ? (link.cell().source > 0 ? 1.0f : 0.0f) : 0.0f;
                const int choice = nativeModDetailChoice (i, link.cell());
                const bool moved = nativeModDetailNavigation.needsReport (link) || choice != nativeModDetailReportedChoices[static_cast<size_t> (i)];
                nativeModDetailReportedChoices[static_cast<size_t> (i)] = choice;
                reportNativeValue (e, nativeui::kModDetailControl + i, val, moved);
                nativeModDetailNavigation.report (link);
            }
        }
        if (nativeModBoardDue.load (std::memory_order_acquire) && nativeModBoardDue.exchange (false, std::memory_order_acq_rel))
        {
            for (int i = 0; i < nativeui::liststate::kHandles; ++i)   // the row arrows, back arrow and pager flags before the cells and the list gate (CLAUDE.md page-load item 8)
                reportNativeValue (e, nativeui::kListState + i, nativeUiValue (nativeui::kListState + i));
            for (int i = 0; i < nativeui::modboard::kBaseRows; ++i)   // exact 0/1 current-choice flags per list row (appended after kChoiceListTail)
                reportNativeValue (e, nativeui::kListCurrent + i, nativeUiValue (nativeui::kListCurrent + i));
            for (int i = 0; i < nativeui::liststate::kMoreHandles; ++i)   // the current flags and arrows of rows 8 and 9 (appended after kListCurrent)
                reportNativeValue (e, nativeui::kListMore + i, nativeUiValue (nativeui::kListMore + i));
            for (int i = 0; i < nativeui::liststate::kLateHandles; ++i)   // the current flag and the arrow of row 10 (appended after the cells of rows 8 .. 10)
                reportNativeValue (e, nativeui::kListLate + i, nativeUiValue (nativeui::kListLate + i));
            for (int i = 0; i < nativeui::modboard::kHandles; ++i)
            {
                const auto link = nativeModBoard.at (i);
                const float val = nativeUiValue (nativeui::modBoardOffset (i));
                reportNativeValue (e, nativeui::modBoardOffset (i), val,
                                   nativeModBoard.needsReport (link));
                nativeModBoard.report (link);
            }
        }
        if (synthyboy_mpc::listcontainer::ListContainer::current().bindsPanelHandles())
        {
            listUpdateTitle();
            reportNativeValue (e, nativeui::kListTitle, nativeUiValue (nativeui::kListTitle));   // the title before the gate: the panel shows its title when it appears
        }
        listNote (listIsUp());
        reportNativeValue (e, nativeui::kChoiceListOpen, nativeUiValue (nativeui::kChoiceListOpen));   // after the rows, their gates and names of the list (choiceListPoll): the panel shows a filled list; the 0 of a list that ended is reported here, on the display thread, not from inside the host's own setParameter (Open MPC wrapper/popup.h)
        if (const int opener = choiceOpenerRearm.exchange (-1, std::memory_order_acq_rel); opener >= 0)
            reportNativeValue (e, opener, 0.0f, true);   // an opener is never stored: the host's copy of it goes back to 0 (the Button's tap is reset by the host at the end of the gesture, a toggle by Enter is not)
        for (int line = 0; line < nativeui::nativetext::kLines; ++line)
            reportNativeValue (e, nativeui::nativeTextHandle (line), nativeText.value (line));
        for (int line = 0; line < nativeui::nativetext::kMacroLines; ++line)
            reportNativeValue (e, nativeui::kMacroText + line, nativeMacroText.value (line));
        reportNativeValue (e, nativeui::kMacroSubpage, nativeMacroSubpage.load (std::memory_order_relaxed));
        for (int gate = 0; gate < nativeui::kTextGates; ++gate)
            reportNativeValue (e, nativeui::kTextGate + gate, nativeUiValue (nativeui::kTextGate + gate));
        reportNativeValue (e, nativeui::kTextEditContext, nativeUiValue (nativeui::kTextEditContext));
        reportNativeValue (e, nativeui::kTextEditText, nativeUiValue (nativeui::kTextEditText));
        if (nativeNoteMask.layout() != 0 || nativeNoteMaskDue.exchange (false, std::memory_order_acq_rel))
        {
            for (int i = 0; i < nativeui::kNoteMaskHandles; ++i)
            {
                const auto link = nativeNoteMask.at (i);
                reportNativeValue (e, nativeui::kNoteMask + i, nativeUiValue (nativeui::kNoteMask + i), nativeNoteMask.needsReport (link));
                nativeNoteMask.report (link);
            }
        }
        nativeVoicePoll (e);
        nativeEnvPoll (e);
        const bool refreshFxLabels = ! fxCardChangedThisPoll
            && (currentFxSource > 0.0f || nativeFxChain.value (nativeui::fxchain::View) > 0.0f);
        if (fxLabelsChanged && refreshFxLabels)
            requestNativeControlNames();
    }

    void nativeEnvPoll (AEffect* e)
    {
        const float view = nativeUiValue (nativeui::kEnvView);
        if (view == 0.0f && nativeUiReported[nativeui::kEnvView] == 0.0f)
            return;
        bool changed = false;
        for (int field = 0; field < nativeui::env::kFields; ++field)
        {
            const auto snapshot = nativeEnvEditor.at (field);
            const int target = snapshot.cell().target;
            bool report = nativeEnvEditor.needsReport (snapshot);
            if (field == nativeui::env::TagCount)
            {
                const int shown = nativeEnvTagCount.load (std::memory_order_relaxed);
                report |= shown != nativeEnvTagCountReported;
                nativeEnvTagCountReported = shown;
            }
            if (field == nativeui::env::Targets && target >= 0)
            {
                const int count = nativeEnvTargetCount.load (std::memory_order_relaxed);
                report |= count != nativeEnvTargetCountReported;
                nativeEnvTargetCountReported = count;
            }
            reportNativeValue (e, nativeui::kEnvFields + field, nativeEnvValue (field, target), report);
            nativeEnvEditor.report (snapshot);
            changed |= report && target >= 0;
        }
        reportNativeValue (e, nativeui::kEnvView, view);
        if (changed)
            requestNativeControlNames();
    }

    void nativeModTargetsPoll (AEffect* e)
    {
        namespace n = nativeui::targets;
        constexpr int base = nativeui::kModTargets;
        const auto view = nativeUiValue (base + n::kView);
        if (view == 0.0f && nativeUiReported[base + n::kView] == 0.0f)
            return;
        bool names = false;
        for (int field = 0; field < n::kFields; ++field)
        {
            const auto link = nativeModTargets.at (field);
            const auto cell = link.cell();
            const bool rebound = nativeModTargets.needsReport (link);
            reportNativeValue (e, base + field, nativeModTargetValue (field, cell),
                               nativeModTargetAcks[field] || (rebound && cell.target >= 0));
            nativeModTargetAcks[field] = false;
            names |= rebound && cell.target >= 0;
            nativeModTargets.report (link);
        }
        for (int field = n::kPageGate; field < n::kHandles; ++field)
        {
            reportNativeValue (e, base + field, nativeUiValue (base + field), field == n::kPrevPage && nativeModTargetAcks[field]);
            nativeModTargetAcks[field] = false;
        }
        reportNativeValue (e, nativeui::kModSourceAddPosition, nativeUiValue (nativeui::kModSourceAddPosition));
        reportNativeValue (e, base + n::kView, view);
        if (names)
            requestNativeControlNames();
    }

    void nativeModPoll (AEffect* e)
    {
        const float view = nativeUiValue (nativeui::kModView);
        if (view == 0.0f && nativeUiReported[nativeui::kModView] == 0.0f)
            return;
        for (int field = 0; field < nativeui::mod::kFields; ++field)
        {
            const auto snapshot = nativeMod.at (field);
            const int real = snapshot.cell().target;
            const int offset = nativeui::kModFields + field;
            reportNativeValue (e, offset, real >= 0 ? qReadNorm (real) : 0.0f, nativeMod.needsReport (snapshot));
            nativeMod.report (snapshot);
        }
        for (int row = 0; row < nativeui::mod::kRows; ++row)
            reportNativeValue (e, nativeui::kModLive + row, nativeUiValue (nativeui::kModLive + row));
        for (int row = nativeui::kModRows; row < nativeui::kModFields; ++row)
            reportNativeValue (e, row, nativeUiValue (row));
        reportNativeValue (e, nativeui::kModView, view);
    }

    void nativeVoicePoll (AEffect* e)
    {
        namespace v = nativeui::voice;
        if (! nativeVoice.layout())
        {
            nativeVoiceDisplayedRow = -1;
            return;
        }
        const auto row = nativeVoice.at (v::kRow);
        const bool entering = nativeVoiceDisplayedRow < 0;
        for (int field = 0; field < v::kCount; ++field)
        {
            const auto snapshot = field == v::kRow ? row : nativeVoice.at (field);
            if (snapshot.cell().target < 0)
                continue;
            // Equal normalized values can have different text (MID, 0 c, 0%).
            const bool formatChanged = field == v::kValue && snapshot.cell().source / v::kSteps != nativeVoiceDisplayedRow;
            reportNativeValue (e, nativeui::kVoiceSequence + field, nativeVoiceValue (field, snapshot.cell()), entering || formatChanged);
            if (field == v::kValue)
                nativeVoiceDisplayedRow = snapshot.cell().source / v::kSteps;
            if (nativeVoice.needsReport (snapshot))
                nativeVoice.report (snapshot);
        }
    }

    void nativeModNavigationPoll (AEffect* e)
    {
        namespace n = nativeui::mod;
        const int base = nativeui::kModNavigation;
        const float mode = nativeModNavigationValue (n::Mode);
        if (mode == 0.0f && nativeUiReported[base + n::Mode] == 0.0f)
            return;
        const auto content = std::atomic_load (&overlayContent);
        nativeModReportedContent = content;
        for (int field = n::SourceGroup; field < n::kNavigation; ++field)
        {
            const auto snapshot = nativeModNavigation.at (field);
            const int choice = nativeModDisplayChoice (field, snapshot.cell());
            const bool moved = nativeModNavigation.needsReport (snapshot) || choice != nativeModReportedChoices[field];
            nativeModReportedChoices[field] = choice;
            reportNativeValue (e, base + field, nativeModNavigationValue (field), moved);
            nativeModNavigation.report (snapshot);
        }
        const auto snapshot = nativeModNavigation.at (n::Mode);
        reportNativeValue (e, base + n::Mode, mode);
        nativeModNavigation.report (snapshot);
    }

    /** The normalised value of a real parameter (table index) as the host reads it. */
    float qReadNorm (int tableIndex) const noexcept { return qBank.readNorm (tableIndex); }
    /** The display thread, every tick: the host is told the Q values after a group change or a change of a target, and the real parameter a Q write changed. */
    void qPoll (AEffect* e)
    {
        if (! audioMaster)
            return;
        if (programNameRefreshDue.exchange (false, std::memory_order_acq_rel))
        {
            if (requestProxyNames (kReasonProgramName))   // the same notification refreshes the restored program name and Q labels
                pageSwitchNamesPending = true;
        }
        const VstInt32 base = qBase();
        const bool switchedFxCard = std::exchange (fxCardChangedThisPoll, false);
        if (! switchedFxCard && std::exchange (fxQNamesDue, false))
            requestNativeControlNames();
        qBank.poll ([&] (int q, float v) { audioMaster (e, audioMasterAutomate, synthyboy_mpc::hostmap::internalToHost (base + q), 0, nullptr, v); },
                    [&] (int real) {
                        if (const int hostIdx = synthyboy_mpc::hostmap::engineToHost (real); hostIdx >= 0)
                            audioMaster (e, audioMasterAutomate, hostIdx, 0, nullptr, qReadNorm (real));
                    },
                    [&] {
                        if (switchedFxCard)
                            fxQNamesDue = true;
                        else if (requestProxyNames (kReasonQGroup))
                            pageSwitchNamesPending = true;
                    });
        ++proxyFlushTick;
        flushProxyNames (e);
        programEpochPoll();
    }
    /** The first feature of the display tick: a program change drops the refresh request that was still waiting (a page switch up to the settle wait earlier): the host re-reads everything after
        effSetProgram, so sending it would only start a second read. Only the display thread's own pending state; programNameRefreshDue / macroNamesDue are consumed (and discarded) by the polls while the epoch is open. */
    void programEpochBegin() noexcept
    {
        const uint64_t gen = programLoadGen.load (std::memory_order_acquire);
        if (gen == programLoadDroppedGen)
            return;
        programLoadDroppedGen = gen;
        if (proxyNamesRequestedAt >= 0)
            MPCKIT_LOG ("perf", info, "refreshSuppressed reason=%s pending", reasonNames (proxyReasons).c_str());
        proxyNamesRequestedAt = -1;
        proxyReasons = 0;
        pageSwitchNamesPending = false;
        fxQNamesDue = false;
    }
    /** The end of the display tick (after every poll that raises a request): the program epoch ends when the overlay has bound the Q group of the loaded state and one whole tick after it
        has seen that, because the polls before qPoll of this tick may have run before the overlay published what it bound. An instance the overlay does not show (another slot, nothing on screen, no overlay)
        is not rebound by it, and the host's re-read follows effSetProgram whether it is shown or not: its epoch ends like the no-overlay case, so a request raised when it is selected later reaches the host. */
    void programEpochPoll() noexcept
    {
        const uint64_t gen = programLoadGen.load (std::memory_order_acquire);
        if (programLoadClosedGen.load (std::memory_order_acquire) >= gen)
            return;
        const int slot = overlaySlot.load (std::memory_order_relaxed);
        if (slot >= 0 && overlayShownSlot() == slot && ! qBindingsReady())
        {
            programEpochReadyGen = 0;
            return;
        }
        if (programEpochReadyGen == gen)
            programEpochClose();
        else
            programEpochReadyGen = gen;
    }
    /** The names, units and value texts of the Q proxies or native controls are other now (a page or sub-tab switch, a Q group change by the user, a macro rename, a chunk restore). The host keeps what it read for good unless it is told
        (docs/dsp-knowledge/skin-host-behaviour.md): audioMasterUpdateDisplay makes it read them again, audioMasterIOChanged does not. The one place that calls it. A program change (effSetProgram) never gets here: the host
        re-reads everything after it by itself and a second read only delays the name (m-121, m-122). */
    void qNotifyGroup (AEffect* e, [[maybe_unused]] int reasons)
    {
        const long long t0 = steadyMs();
        audioMaster (e, audioMasterUpdateDisplay, 0, 0, nullptr, 0.0f);
        [[maybe_unused]] const long long dt = steadyMs() - t0;
        [[maybe_unused]] const long long progAt = programReturnMs.load (std::memory_order_relaxed);
        MPCKIT_LOG ("perf", info, "audioMasterUpdateDisplay reason=%s sinceProgram=%lldms dt=%lldms", reasonNames (reasons).c_str(), progAt >= 0 ? t0 - progAt : -1LL, dt);
    }

    static constexpr int kReasonProgramName = 1, kReasonMacroNames = 2, kReasonQGroup = 4, kReasonNativeControl = 8;
    static std::string reasonNames (int reasons)
    {
        static const char* const names[4] = { "programName", "macroNames", "qGroup", "nativeControl" };
        std::string out;
        for (int b = 0; b < 4; ++b)
            if (reasons & (1 << b))
                out += (out.empty() ? "" : "+") + std::string (names[b]);
        return out;
    }
    int proxyReasons = 0;   // display thread only: the reasons of the pending refresh (developer log)

    // Allow one primary-frame update before asking the MPC to rebuild parameter menus,
    // and coalesce rapid page/control bursts onto the trailing-edge settle window.
    bool requestNativeControlNames()
    {
        if (! requestProxyNames (kReasonNativeControl))
            return false;
        pageSwitchNamesPending = true;
        return true;
    }

    /** False = discarded: the load of an effSetProgram raised it (program epoch), and the host reads the same after it by itself. */
    bool requestProxyNames (int reason)
    {
        if (programEpochOpen())
        {
            MPCKIT_LOG ("perf", info, "refreshSuppressed reason=%s", reasonNames (reason).c_str());
            return false;
        }
        proxyReasons |= reason;
        proxyNamesRequestTick = proxyFlushTick;
        displayWake.wake();   // the refresh follows in the next display tick at once, not at the end of its idle wait
        if (proxyNamesRequestedAt < 0)
            proxyNamesRequestedAt = steadyMs();
        return true;
    }

    void flushProxyNames (AEffect* e)
    {
        if (proxyNamesRequestedAt < 0)
            return;
        // A full metadata refresh rebuilds the MPC menus and postpones the primary-plane redraw: a page switch is refreshed by the display tick after the one that raised it (the new controls were published
        // before), never by a timer. A program change does not get here (program epoch).
        if (pageSwitchNamesPending && proxyFlushTick <= proxyNamesRequestTick + 1)
            return;
        pageSwitchNamesPending = false;
        proxyNamesRequestedAt = -1;
        const int reasons = std::exchange (proxyReasons, 0);
        qNotifyGroup (e, reasons);
    }

    static constexpr VstInt32 playBase() noexcept { return reservedParamIndex() + 1; }   // "Play Osc"; "Play Env" and "Play LFO" follow, then the proxies
    static bool isPlayParam (VstInt32 index) noexcept { return index >= playBase() && index < playBase() + synthyboy_mpc::play::kParams; }
    static bool isPlaySelector (VstInt32 index) noexcept { return index >= playBase() && index < playBase() + synthyboy_mpc::play::kSelectors; }
    static int playProxyOf (VstInt32 index) noexcept { return index - playBase() - synthyboy_mpc::play::kSelectors; }   // 0 .. 23
    static int playGroupOfProxy (int proxy) noexcept { return proxy / synthyboy_mpc::play::kSlots; }
    static int playSlotOfProxy (int proxy) noexcept { return proxy % synthyboy_mpc::play::kSlots; }
    enum class PlayProxyAccess { Read, Write };
    /** Real parameter of the selected instance. The native oscillator dials are read-only while their source is off. */
    int playRealOf (int proxy, PlayProxyAccess access = PlayProxyAccess::Read) const noexcept
    {
        namespace pl = synthyboy_mpc::play;
        const int g = playGroupOfProxy (proxy);
        const int instance = playSel[g].load (std::memory_order_relaxed);
        const int slot = playSlotOfProxy (proxy);
        if (access == PlayProxyAccess::Write && g == 0 && (slot == pl::kOscPanSlot || slot == pl::kOscLevelSlot))
        {
            const int power = pl::oscPowerIndex (instance);
            if (power < 0 || paramMirror[power].load (std::memory_order_relaxed) < 0.5f)
                return -1;
        }
        if (access == PlayProxyAccess::Write && g == 2 && slot == pl::kLfoSmoothTimeSlot)
        {
            const int enabled = pl::realIndex (g, instance, pl::kLfoSmoothOnSlot);
            if (enabled < 0 || paramMirror[enabled].load (std::memory_order_relaxed) < 0.5f)
                return -1;
        }
        if (g == 1)
        {
            const int beats = pl::envBeatsIndex (instance, slot);
            const int units = pl::envUnitsIndex (instance);
            if (beats >= 0 && units >= 0 && paramMirror[units].load (std::memory_order_relaxed) >= 0.5f)
                return beats;
        }
        return pl::realIndex (g, instance, slot);
    }
    bool playLfoIsStandard() const noexcept
    {
        return tabViewState[synthyboy_mpc::overlay::IInstanceView::kTabViewRnd].load (std::memory_order_relaxed) == 0;
    }
    bool playProxyBlockedByRandomLfo (int proxy) const noexcept
    {
        namespace pl = synthyboy_mpc::play;
        const int slot = playSlotOfProxy (proxy);
        return playGroupOfProxy (proxy) == 2 && ! playLfoIsStandard()
            && (slot == pl::kLfoRiseSlot || slot == pl::kLfoSmoothTimeSlot || slot == pl::kLfoSmoothOnSlot);
    }
    float playTargetValue (int real) const noexcept
    {
        if (real < 0)
            return 0.0f;
        return synthyboy::toNormalised (synthyboy::paramTable()[real], paramMirror[real].load (std::memory_order_relaxed));
    }
    float playProxyValue (int proxy) const noexcept { return playTargetValue (playRealOf (proxy)); }
    void playMarkRealDue (unsigned real) noexcept
    {
        playRealDue[real / kPlayReportWordBits].fetch_or (uint32_t { 1 } << (real % kPlayReportWordBits), std::memory_order_release);
    }
    /** Sets a selector (any thread; the value is limited to the instances the engine has) and has the display thread report the group. */
    void playSetSelector (int group, int instance) noexcept
    {
        instance = std::min (std::max (instance, 1), synthyboy_mpc::play::kInstances[group]);
        if (group == 1 || group == 2)
            playLastSel.store (group, std::memory_order_relaxed);
        if (playSel[group].exchange (instance, std::memory_order_acq_rel) != instance)
        {
            if (group == 0)
                playOscSelectionRev.fetch_add (1, std::memory_order_release);
            else
                playEnvLfoRevision.fetch_add (1, std::memory_order_release);
            playGroupDue[group].store (true, std::memory_order_release);
        }
    }
    /** The Play oscillator selector (re)initialisation rule: show the FIRST oscillator that is ON, in the selector's order (Osc A, B, C, D, Noise), never an offline one. Called when the instance starts,
        after a preset load and after a state restore that does not carry saved selectors, NOT while the player works (switching the shown oscillator off does not move the selector). When none is on the selector stays as it is. */
    void playSelectFirstActiveOsc() noexcept
    {
        namespace pl = synthyboy_mpc::play;
        for (int instance = 1; instance <= synthyboy_mpc::playosc::kInstances; ++instance)
        {
            const int power = pl::oscPowerIndex (instance);
            if (power >= 0 && paramMirror[power].load (std::memory_order_relaxed) >= 0.5f)
            {
                playSetSelector (0, instance);
                return;
            }
        }
    }
    /** The display thread, every tick: the proxies follow their real parameters (a preset, the parameter's own tab, automation, a selector change) and the host is told. A selector change
        re-reports ALL proxies of its group (and the selector) once; a proxy the host wrote makes the real parameter reported too. A value is reported only when it differs from what the host last
        heard (so the host's own writes and its echoes are not reported back: no feedback). */
    void playPoll (AEffect* e, VstInt32 firstParam)
    {
        namespace pl = synthyboy_mpc::play;
        if (! audioMaster)
            return;
        const VstInt32 base = firstParam;
        if (! playLastValid)
        {
            for (int p = 0; p < pl::kProxies; ++p)
            {
                playLastTarget[p] = playRealOf (p);
                playLast[p].store (playTargetValue (playLastTarget[p]), std::memory_order_relaxed);
            }
            // RND can be restored before the first poll. A cached zero
            // would suppress its first announcement to the compact skin.
            nativeUiReported[nativeui::kPlayLfoStandard] = -1.0f;
            playLastValid = true;
        }
        for (int g = 0; g < pl::kGroups; ++g)
            if (playGroupDue[g].exchange (false, std::memory_order_acq_rel))
            {
                audioMaster (e, audioMasterAutomate, synthyboy_mpc::hostmap::internalToHost (base + g), 0, nullptr, pl::selectorNormalised (g, playSel[g].load (std::memory_order_relaxed)));
                for (int s = 0; s < pl::kSlots; ++s)
                {
                    const int p = g * pl::kSlots + s;
                    playLastTarget[p] = playRealOf (p);
                    const float v = playTargetValue (playLastTarget[p]);
                    playLast[p].store (v, std::memory_order_relaxed);
                    audioMaster (e, audioMasterAutomate, synthyboy_mpc::hostmap::internalToHost (base + pl::kSelectors + p), 0, nullptr, v);
                }
            }
        bool targetChanged = false;
        for (int p = 0; p < pl::kProxies; ++p)
        {
            const int real = playRealOf (p);
            const float v = playTargetValue (real);
            const bool retargeted = playLastTarget[p] != real;
            if (retargeted || std::fabs (v - playLast[p].load (std::memory_order_relaxed)) > 1.0e-6f)
            {
                playLastTarget[p] = real;
                playLast[p].store (v, std::memory_order_relaxed);
                audioMaster (e, audioMasterAutomate, synthyboy_mpc::hostmap::internalToHost (base + pl::kSelectors + p), 0, nullptr, v);
                targetChanged |= retargeted;
            }
        }
        (void) targetChanged;

        reportNativeValue (e, nativeui::kPlayLfoStandard, nativeUiValue (nativeui::kPlayLfoStandard));

        // Retargeting a proxy between writes can leave several real parameters to report.
        for (size_t word = 0; word < std::size (playRealDue); ++word)
        {
            if (playRealDue[word].load (std::memory_order_relaxed) == 0)
                continue;
            uint32_t pending = playRealDue[word].exchange (0, std::memory_order_acquire);
            for (int written = static_cast<int> (word * kPlayReportWordBits); pending != 0; ++written, pending >>= 1)
                if ((pending & 1u) != 0)
                    if (const int hostIdx = synthyboy_mpc::hostmap::engineToHost (written); hostIdx >= 0)
                        audioMaster (e, audioMasterAutomate, hostIdx, 0, nullptr, playTargetValue (written));
        }
    }

