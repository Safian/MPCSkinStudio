// SynthyBoy - MPC VST2 shell: the parameter writes: the engine parameters (writeRealParam) and the internal parameters (setInternalParameter, with one handler per range of native UI handles).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).


// ---------------------------------------------------------------------------
// Parameter access (normalized 0..1)
// ---------------------------------------------------------------------------

/** The host's write of a parameter of the engine's table (normalised value): mirror, protection, engine. Also the write a Play proxy makes for the instance it stands for. */
static void writeRealParam (PluginInstance* inst, size_t index, float parameter)
{
    const synthyboy::ParamInfo* info = synthyboy::paramTable() + index;
    float plain = synthyboy::fromNormalised(*info, parameter);
    plain = synthyboy::constrainValue(*info, plain);

    // Avoid redundant engine updates (e.g. parameter 0 toggle at every prepare)
    float oldPlain = inst->paramMirror[index].load(std::memory_order_relaxed);
    {
        // The MPC sets parameter 0 to 1.0 and then back to the value it had READ: the normalised round trip of a plain value is not exact (-12 dB comes back as -11.9999981), so the value written
        // back is the one the parameter had before the toggle: take that one exactly (it equals what the host read), the saved state stays exactly what it was.
        const float undo = inst->paramUndo[index].load (std::memory_order_relaxed);
        if (std::isfinite (undo) && undo != oldPlain && synthyboy::toNormalised (*info, undo) == parameter)
            plain = undo;
    }
    if (plain == oldPlain || synthyboy::toNormalised (*info, oldPlain) == parameter)
        return;
    inst->paramUndo[index].store (oldPlain, std::memory_order_relaxed);

    inst->paramMirror[index].store(plain, std::memory_order_relaxed);
    if (static_cast<int> (index) == inst->voiceControlPower && plain < 0.5f)
        inst->nativeVoice.cancelEdits();
    inst->mixerVisualsDue.store (true, std::memory_order_release);
    if(std::strncmp(info->key,"mod",3)==0)inst->externalMatrix.invalidateIfEnabled();

    // Disarm protection: any parameter write from the host disarms it
    inst->protectedProgram.store (-1, std::memory_order_relaxed);

    // Call engine directly (IEngine::setParamAt is lock-free, any thread; the index is the table position, so no search by id)
    if (inst->engine)
    {
        inst->engine->setParamAt (static_cast<int> (index), plain);
        // two writers of one parameter (the host's thread, the overlay's touch, the display thread, a state) can interleave the mirror and the engine: the last store of the mirror wins in both places
        for (int again = 0; again < 2; ++again)
        {
            const float mirrored = inst->paramMirror[index].load(std::memory_order_relaxed);
            if (mirrored == plain)
                break;
            plain = mirrored;
            inst->engine->setParamAt (static_cast<int> (index), plain);
        }
    }
}

/** True while applyChoiceSelection () forwards a host-list row to pluginSetParameter () on this thread (the FX banks keep such a choice across the tab being left). */
static thread_local bool applyingListChoice = false;

/** A handle only the plugin writes (its texts, gates, presentation, read-only facts and flags): a host write changes nothing. */
static void nativeWriteIgnored (PluginInstance*, VstInt32, int, float)
{
}

/** The FX parameter, kind and domain handles and the Filter style menus. */
static void nativeWriteFxValue (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (offset == nativeui::kFilterStyleMode || (offset == nativeui::kFilterStyleMenu && ! applyingListChoice))
        return;
    const auto menu = inst->nativeFilterMenu (offset);
    if (menu.slot >= 0)
    {
        if (std::fabs (parameter - inst->nativeFxValue (menu.cell())) > 1.0e-6f)
            inst->nativeFilter.post (menu, parameter);
    }
    else
    {
        const auto snapshot = inst->nativeFxEndpoint (offset);
        const auto cell = snapshot.cell();
        if (inst->nativeFxHeader.state().on() && cell.target >= 0
            && std::fabs (parameter - inst->nativeFxValue (cell)) > 1.0e-6f)
            inst->nativeFxCells.post (snapshot, parameter);
    }
}

/** The values of the LFO tab. */
static void nativeWriteLfoBase (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = offset - nativeui::kLfoBase;
    if (std::fabs (parameter - inst->nativeLfo.value (field)) > 1.0e-6f)
        inst->nativeLfo.post (field, parameter);
}

/** The values of the Filter tab. */
static void nativeWriteFilterBase (PluginInstance* inst, [[maybe_unused]] VstInt32 index, int offset, float parameter)
{
    const int slot = offset - nativeui::kFilterValueBase;
    if (slot >= 0 && slot < nativeui::FilterSlots && slot != nativeui::FilterModel && slot != nativeui::FilterStyle
        && std::fabs (parameter - inst->nativeFilterValue (slot)) > 1.0e-6f)
    {
        const auto binding = inst->nativeFilter.at (slot);
        MPCKIT_LOG ("host-edit", info, "setParameter instance=%u index=%d filterSlot=%s target=%d norm=%.9g",
                    inst->logId, static_cast<int> (index), nativeui::kFilterNames[slot], binding.cell().target,
                    static_cast<double> (parameter));
        inst->nativeFilter.post (binding, parameter);
    }
}

/** The values of the oscillator tab. */
static void nativeWriteOscBase (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    inst->nativeOsc.post (offset - nativeui::kOscBase, parameter);
}

/** The fields of the Mod matrix page. */
static void nativeWriteModEditor (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (offset >= nativeui::kModFields && std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
        inst->nativeMod.post (inst->nativeMod.at (offset - nativeui::kModFields), parameter);
    return;
}

/** The fields of the envelope editor. */
static void nativeWriteEnvEditor (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (offset >= nativeui::kEnvFields && std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
        inst->nativeEnvEditor.post (inst->nativeEnvEditor.at (offset - nativeui::kEnvFields), parameter);
    return;
}

/** The navigation of the Mod matrix page. */
static void nativeWriteModNavigation (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace n = nativeui::mod;
    const int field = offset - nativeui::kModNavigation;
    if (inst->nativeModNavigation.suspended())
        return;   // a left tab: a stale event must not request a list
    const bool changed = field >= n::Add ? parameter >= 0.5f
        : std::fabs (parameter - inst->nativeModNavigationValue (field)) > 1.0e-6f;
    if (changed)
    {
        if (field >= n::kHeaderNavigation)
        {
            const int rowAction = (field - n::kHeaderNavigation) % n::kRowNavigation;
            if (rowAction == n::OpenSource || rowAction == n::OpenDestination)
                inst->screenListRequested.store (true, std::memory_order_release);
        }
        inst->nativeModNavigation.post (inst->nativeModNavigation.at (field), parameter);
    }
    return;
}

/** The controls of the Voice sequence page. */
static void nativeWriteVoiceSequence (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (! inst->voiceControlEnabled()) return;
    if (applyingListChoice)
    {
        inst->nativeVoice.postListChoice (offset - nativeui::kVoiceSequence, parameter);
        return;
    }
    const auto cell = inst->nativeVoice.at (offset - nativeui::kVoiceSequence);
    if (std::fabs (parameter - inst->nativeVoiceValue (cell.slot, cell.cell())) > 1.0e-6f)
        inst->nativeVoice.post (cell, parameter);
    return;
}

/** The power of an oscillator (one handle per source). */
static void nativeWriteOscPower (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    inst->nativeOsc.postPower (offset - nativeui::kOscPower + 1, parameter);
    return;
}

/** The Master output fields (limiter, clear clip), taken while the Master tab is shown. */
static void nativeWriteMasterOutput (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace m = nativeui::master;
    const int field = offset - nativeui::kMasterOutput;
    if (inst->nativeMasterView.load (std::memory_order_relaxed) == m::Main
        && std::isfinite (parameter))
    {
        if (field == m::Limiter && (parameter >= 0.5f) != inst->outputStage.limiter())
            inst->setOutputLimiter (parameter >= 0.5f);
        else if (field == m::ClearClip && parameter >= 0.5f)
        {
            inst->nativeMasterClearPending.store (true, std::memory_order_relaxed);
            inst->nativeMasterClearAck.store (true, std::memory_order_relaxed);
        }
    }
    return;
}

/** The settings of the oscillator pages. */
static void nativeWriteOscSettings (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = PluginInstance::nativeOscSettingField (offset);
    const auto snapshot = inst->nativeOscSettings.at (field);
    const auto cell = snapshot.cell();
    if (inst->nativeOsc.snapshot().powered() && cell.kind == nativeui::osc::SettingsSource
        && field == nativeui::osc::kSettings + nativeui::osc::AbcSource)
    {
        if (inst->nativeOscSettings.postSourceOpener (snapshot, parameter))
            inst->screenListRequested.store (true, std::memory_order_release);
        return;
    }
    if (inst->nativeOsc.snapshot().powered() && cell.target >= 0
        && std::fabs (parameter - inst->nativeOscSettingValue (cell)) > 1.0e-6f)
        inst->nativeOscSettings.post (snapshot, parameter);
    return;
}

/** The routing of an oscillator (one handle per source). */
static void nativeWriteOscRouting (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    inst->nativeOsc.post (nativeui::osc::kRouting, parameter, offset - nativeui::kOscRoutingBySource + 1);
    return;
}

/** The header of the FX panel and its choices (one retargeted header: the handle is the field). */
static void nativeWriteFxHeader (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace h = nativeui::fxheader;
    const int field = offset - nativeui::kFxHeader;   // ONE retargeted header: the handle is the field
    if (! std::isfinite (parameter) || field >= h::kFields)
        return;
    if (h::State::isChoiceField (field))
    {
        // a panel choice (the effect's parameter, or the Compressor BAND): only while the effect is on (the off veil covers the panel)
        const auto link = inst->nativeFxChoices.at ((field - h::Choice0) / 4);
        const auto choiceCell = link.cell();
        if (choiceCell.source >= 0 && choiceCell.target >= 0 && std::strcmp (synthyboy::paramTable()[choiceCell.source].key, "fxfilter.style") == 0)
        {
            // the grouped list row is a (model, style) pair: only the list writes it, and a row that keeps the style number still changes the model
            if (applyingListChoice && inst->nativeFxHeader.state().on())
                inst->nativeFxChoices.postList (link, parameter);
            return;
        }
        if (inst->nativeFxHeader.state().on() && link.cell().target != -1
            && std::fabs (parameter - inst->nativeFxChoiceValue (field)) > 1.0e-6f)
        {
            if (applyingListChoice)
                inst->nativeFxChoices.postList (link, parameter);
            else
                inst->nativeFxChoices.post (link, parameter);
        }
        return;
    }
    if (std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
    {
        const auto generation = inst->stateGeneration.load (std::memory_order_acquire);
        if (applyingListChoice)
            inst->nativeFxHeader.postList (field, parameter, generation);
        else
            inst->nativeFxHeader.post (field, parameter, generation);
    }
    return;
}

/** The values of the LFO shape editor. */
static void nativeWriteLfoEditor (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace n = nativeui::lfoeditor;
    const int field = offset - nativeui::kLfoEditor - n::kValues;
    if (field >= 0 && field < n::kCount
        && std::fabs (parameter - inst->nativeLfoEditor.value (field)) > 1.0e-6f)
        inst->nativeLfoEditor.post (inst->nativeLfoEditor.at (field), parameter);
    return;
}

/** The tiles of the FX chain. */
static void nativeWriteFxChain (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
    {
        const auto generation = inst->stateGeneration.load (std::memory_order_acquire);
        if (applyingListChoice)
            inst->nativeFxChain.postList (offset - nativeui::kFxChain, parameter, generation);   // the list hid the page: the tab is left and suspended before the page applies it
        else
            inst->nativeFxChain.post (offset - nativeui::kFxChain, parameter, generation);
    }
    return;
}

/** The LFO detail page. */
static void nativeWriteLfoDetail (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = nativeui::lfodetail::handleField (offset - nativeui::kLfoDetail);
    if (field >= 0 && std::fabs (parameter - inst->nativeLfoDetail.value (field)) > 1.0e-6f)
        inst->nativeLfoDetail.post (inst->nativeLfoDetail.at (field), parameter);
    return;
}

/** The envelope and LFO controls of the Play page (also its standard-sync and retrig handles); a handle that maps to no field changes nothing. */
static void nativeWritePlayEnvLfo (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = PluginInstance::nativePlayEnvLfoField (offset);
    if (field >= 0 && std::fabs (parameter - inst->nativePlayEnvLfoValue (field)) > 1.0e-6f)
        inst->nativePlayEnvLfo.post (field, parameter, inst->stateGeneration.load (std::memory_order_acquire),
                                     inst->playEnvLfoRevision.load (std::memory_order_acquire));
    return;
}

/** The oscillator controls of the Play page. */
static void nativeWritePlayOsc (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace n = nativeui::playoscui;
    if (const int field = PluginInstance::playOscShownField (offset); field >= 0)
    {
        const int source = inst->playSel[0].load (std::memory_order_acquire);
        if (source > 0 && std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
            inst->nativePlayOsc.post (source, field, parameter,
                inst->stateGeneration.load (std::memory_order_acquire), inst->playOscSelectionRev.load (std::memory_order_acquire));
        return;
    }
    const int handle = offset - nativeui::kPlayOsc;
    if (handle > 0)
    {
        const int source = (handle - 1) / n::kFields + 1;
        if (source == inst->playSel[0].load (std::memory_order_acquire)
            && std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
            inst->nativePlayOsc.post (source, (handle - 1) % n::kFields, parameter,
                inst->stateGeneration.load (std::memory_order_acquire), inst->playOscSelectionRev.load (std::memory_order_acquire));
    }
    return;
}

/** The controls and menus of the oscillator detail pages. */
static void nativeWriteOscDetail (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace n = nativeui::oscdetail;
    const int handle = nativeui::oscDetailHandle (offset);
    const uint64_t preset = inst->stateGeneration.load (std::memory_order_acquire);
    if (handle >= n::kMenusBase)
    {
        if (std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
            inst->nativeOscDetail.postMenu (handle - n::kMenusBase, parameter, preset);
    }
    else if (handle != n::kView && (handle < n::kKind || handle >= n::kNavigation))
    {
        const int detField = PluginInstance::oscDetailField (handle);
        const auto snapshot = inst->nativeOscDetail.at (detField);
        const auto cell = snapshot.cell();
        const bool readOnly = handle < n::kKind && (cell.kind == n::Choice || cell.kind == n::SnapRoot || cell.kind >= n::kFirstMenuKind);   // the Scale radio writes its Data handle
        const bool legacyPitch = cell.target >= 0 && cell.kind == n::RadioPitchMode
            && inst->paramMirror[cell.target].load (std::memory_order_relaxed) > 2.0f;
        if (! readOnly && (legacyPitch || std::fabs (parameter - inst->oscDetailValue (handle, cell)) > 1.0e-6f))
        {
            if (cell.kind == n::Action && detField == n::kLoad && parameter >= 0.5f)
                inst->screenListRequested.store (true, std::memory_order_release);
            inst->nativeOscDetail.post (snapshot, parameter, preset);
        }
    }
    return;
}

/** The buttons of the PZ toolbar and the dual-response availability. */
static void nativeWritePzToolbar (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int slot = nativeui::pzActionSlot (offset);
    if (slot >= 0 && parameter >= 0.5f && inst->nativePzToolbarPreset.load (std::memory_order_acquire)
            == inst->stateGeneration.load (std::memory_order_acquire))
        inst->nativePzActions.post (inst->nativePzActions.at (slot), parameter);
    return;
}

/** The presentation handles of the oscillator detail page (the root Load button). */
static void nativeWriteOscDetailPresentation (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (offset == nativeui::kOscRootLoad && parameter >= 0.5f)
    {
        const auto load = inst->nativeOscDetail.at (nativeui::oscdetail::kRootLoad);
        if (load.cell().target >= 0)
        {
            inst->screenListRequested.store (true, std::memory_order_release);
            inst->nativeOscDetail.post (load, parameter, inst->stateGeneration.load (std::memory_order_acquire));
        }
    }
    return;
}

/** The Targets page of the Mod tab. */
static void nativeWriteModTargets (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    namespace n = nativeui::targets;
    const int field = offset - nativeui::kModTargets;
    if (field == n::kPrevPage)
    {
        // Previous: the skin button writes 1 here; the Page cell takes it as a step down (0), Next writes 1 on the Page handle
        if (parameter >= 0.5f && inst->nativeModTargets.at (n::Page).cell().target >= 0)
            inst->nativeModTargets.post (inst->nativeModTargets.at (n::Page), 0.0f, inst->stateGeneration.load (std::memory_order_acquire));
        return;
    }
    const auto link = inst->nativeModTargets.at (field);
    const auto cell = link.cell();
    const bool action = field == n::Back || field == n::Add
        || (field >= n::FirstRow && (field - n::FirstRow) % n::RowFields == n::Remove);
    if (field < n::kFields && cell.target >= 0 && (! action || parameter >= 0.5f)
        && std::fabs (parameter - inst->nativeModTargetValue (field, cell)) > 1.0e-6f)
    {
        if (field == n::Add)
            inst->screenListRequested.store (true, std::memory_order_release);
        inst->nativeModTargets.post (link, parameter, inst->stateGeneration.load (std::memory_order_acquire));
    }
    return;
}

/** A target row of the Macros tab. */
static void nativeWriteMacroTarget (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const auto link = inst->nativeMacroTargets.at (offset - nativeui::kMacroTarget);
    if (parameter >= 0.5f && inst->nativeMacroTargetPreset.load (std::memory_order_acquire)
                            == inst->stateGeneration.load (std::memory_order_acquire))
        inst->nativeMacroTargets.post (link, parameter);
    return;
}

/** The Solo and Mute buttons of the Mixer strips. */
static void nativeWriteMixerControl (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int idx = offset - nativeui::kMixerControl;
    const bool solo = idx < nativeui::mixer::kMute;
    const int strip = idx - (solo ? nativeui::mixer::kSolo : nativeui::mixer::kMute);
    if (! std::isfinite (parameter)
        || (inst->nativeMixerActive.load (std::memory_order_relaxed) && ! inst->mixerStripEditable (strip)))
    {
        // Rejected tap: restore the host's Button value without changing the saved masks.
        inst->mixerHandlesDue.store (true, std::memory_order_release);
        return;
    }
    inst->setMixerBit (strip, solo, parameter >= 0.5f);
    inst->refreshNativeMixerVisuals (inst->nativeMixerActive.load (std::memory_order_relaxed));
    inst->mixerVisualsDue.store (true, std::memory_order_release);
    return;
}

/** The controls of the slot detail page of the Mod tab. */
static void nativeWriteModDetailControl (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = offset - nativeui::kModDetailControl;
    if (field == nativeui::moddetail::Confirm)
        return;
    if (parameter >= 0.5f)
    {
        if (field == nativeui::moddetail::Source || field == nativeui::moddetail::Target
            || field == nativeui::moddetail::AuxSource)
            inst->screenListRequested.store (true, std::memory_order_release);
        const auto link = inst->nativeModDetailNavigation.at (field);
        inst->nativeModDetailNavigation.post (link, parameter);
    }
    return;
}

/** The cells of a list page (the logical fields of modboard). */
static void nativeWriteModBoardControl (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = nativeui::modBoardField (offset);
    if (field >= nativeui::modboard::ListGate || field == nativeui::modboard::Gate)
        return;
    if (field >= nativeui::modboard::ListRow && parameter < 0.5f)
        return;
    if (field == nativeui::modboard::Group && parameter >= 0.5f)
        inst->screenListRequested.store (true, std::memory_order_release);
    const auto link = inst->nativeModBoard.at (field);
    inst->nativeModBoard.post (link, parameter);
    return;
}

/** The scale-input button of the Tuning page. */
static void nativeWriteMasterScaleInput (PluginInstance* inst, VstInt32, int, float parameter)
{
    const bool logging = synthyboy_mpc::PlayLog::enabled();
    int mode = inst->scaleInput.load();
    if (parameter >= 0.5f && mode == PluginInstance::ScaleInputOff)
        inst->scaleInput.compare_exchange_strong (mode, PluginInstance::ScaleInputArmed);
    else if (parameter < 0.5f)
        while (mode >= PluginInstance::ScaleInputArmed
               && !inst->scaleInput.compare_exchange_weak (mode, PluginInstance::ScaleInputOff)) {}
    if (logging)
        synthyboy_mpc::PlayLog::line ("key-mode input=%.3f state=%d", parameter, inst->scaleInput.load());
    return;
}

/** The routing menu of the Filter tab. */
static void nativeWriteFilterChainMenu (PluginInstance* inst, VstInt32, int, float parameter)
{
    if (! std::isfinite (parameter) || parameter < 0.0f || parameter > 1.0f || inst->nativeFilter.layout() == 0)
        return;
    const int choice = static_cast<int> (std::lround (parameter * nativeui::kFilterChainLastChoice));
    const auto* route = synthyboy::findParamByKey ("filter.routing");
    if (route != nullptr)
        inst->uiWrite (static_cast<int> (route - synthyboy::paramTable()), static_cast<float> (choice) / nativeui::kFilterChainLastChoice);
    return;
}

/** The action of the LFO targets list. */
static void nativeWriteLfoTargetsAction (PluginInstance* inst, VstInt32, int, float parameter)
{
    namespace n = nativeui::lfo;
    if (parameter > 0.5f && parameter <= 1.0f)
        inst->nativeLfo.post (n::kAction, static_cast<float> (n::kTargets) / n::kActionLast);
    return;
}

/** The band lanes of an FX splitter. */
static void nativeWriteFxBands (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (std::fabs (parameter - inst->nativeUiValue (offset)) > 1.0e-6f)
        inst->nativeFxBands.post (offset - nativeui::kFxBandLanes, parameter, inst->stateGeneration.load (std::memory_order_acquire));
    return;
}

/** The host choices of the LFO (native_lfo_pick.h). */
static void nativeWriteLfoPick (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = nativeui::lfopick::handleField (offset - nativeui::kLfoPick);
    // An explicit NONE leaf must clear a mixed-source selection, although its published index is already zero.
    const bool explicitNone = applyingListChoice && field == nativeui::lfopick::Source && parameter == 0.0f;
    if (field >= 0 && std::isfinite (parameter) && (explicitNone || std::fabs (parameter - inst->nativeLfoPick.value (field)) > 1.0e-6f))
        inst->nativeLfoPick.post (inst->nativeLfoPick.at (field), parameter);
    return;
}

/** The twelve notes of the transpose snap; the gate is read-only. */
static void nativeWriteNoteMask (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    const int field = offset - nativeui::kNoteMask;
    if (field < nativeui::kNoteMaskHandles - 1)   // the gate is read-only
        inst->nativeNoteMask.post (inst->nativeNoteMask.at (field), parameter);
    return;
}

/** A key of the native keyboard: the codes of one tap come twice, the port debounces them. */
static void nativeWriteTextKey (PluginInstance* inst, VstInt32, int, float parameter)
{
    inst->nativeTextKeys.post (synthyboy_mpc::textentry::keyOfValue (parameter, nativeui::kTextEditKeys));
    return;
}

/** A radio Button of the Play page opens one of its lists: the codes of one tap come twice, ChoiceList debounces them; never stored. */
static void nativeWritePlayList (PluginInstance* inst, VstInt32, int, float parameter)
{
    const int code = synthyboy_mpc::nativeui::choicelist::ChoiceList::playCodeOfValue (parameter);
    if (code != 0)
        inst->screenListRequested.store (true, std::memory_order_release);
    inst->playListPort.postPlay (code);
    return;
}

/** An opener of a choice list: one tap comes as 1.0 (twice, ChoiceList debounces it) and 0.0 at the end of the gesture; never stored. */
static void nativeWriteChoiceListOpener (PluginInstance* inst, VstInt32, int offset, float parameter)
{
    if (parameter > 0.5f)
    {
        inst->choiceOpenerRearm.store (offset, std::memory_order_release);
        const int slot = nativeui::choiceListSlotOfOffset (offset);
        const int handle = nativeui::choicelist::slotHandle (slot);
        if (handle < 0)
            return;
        inst->choiceDiagWrites.fetch_add (1, std::memory_order_relaxed);
        inst->choiceDiagWriteSlot.store (slot, std::memory_order_relaxed);
        const bool setup = offset >= nativeui::kChoiceListSetup
            && offset < nativeui::kChoiceListSetup + nativeui::kChoiceListSetupSlots;
        const bool keepsEditor = setup || offset >= nativeui::kChoiceListFilterCurve || nativeui::isLfoPickOffset (handle - inst->nativeUiBase());
        inst->choiceListKeepsEditor.store (keepsEditor, std::memory_order_release);
        inst->choiceListRequestedAtMs.store (PluginInstance::steadyMs(), std::memory_order_release);
        inst->choiceSession->post (slot, 0, nativeui::choicelist::kSlots, inst->nativeMixerActive.load (std::memory_order_relaxed) ? 1u : 0u);
    }
    return;
}

/** The content undo revision the host automates with the physical UNDO / REDO (applied by contentUndoPoll () on the display thread). */
static void nativeWriteContentUndoRev (PluginInstance* inst, VstInt32, int, float parameter)
{
    if (! std::isfinite (parameter) || ! inst->engine)
        return;
    const int targetRev = std::clamp (static_cast<int> (std::lround (parameter * 255.0f)), 0, 255);
    const int curRev = inst->contentUndo.rev();
    MPCKIT_LOG ("host-edit", info, "setParameter contentUndoRev instance=%u targetRev=%d curRev=%d norm=%.6f",
                inst->logId, targetRev, curRev, static_cast<double> (parameter));
    if (targetRev == curRev && inst->contentUndoWanted.load (std::memory_order_acquire) < 0)
        return;
    inst->contentUndoWanted.store (targetRev, std::memory_order_release);   // applied by contentUndoPoll () on the display thread
    return;
}

/** The wavetable display view radio group (2D, STACK). */
static void nativeWriteOscWaveView (PluginInstance* inst, VstInt32, int, float parameter)
{
    if (std::isfinite (parameter))
        inst->tabViewState[synthyboy_mpc::overlay::IInstanceView::kTabViewWaveView].store (parameter > 0.5f ? 1 : 0, std::memory_order_relaxed);
    return;
}

/** The scrim beside the drawer: the open list ends (the display thread and the overlay controller take it). */
static void nativeWriteListClose (PluginInstance*, VstInt32, int, float parameter)
{
    if (parameter > 0.5f)
        synthyboy_mpc::listend::request();
    return;
}

using NativeWriteFn = void (*) (PluginInstance* inst, VstInt32 index, int offset, float parameter);
struct NativeWriter
{
    nativeui::Writer writer;
    NativeWriteFn write;
};
/** The handler of every nativeui::Writer, in the order of the enum (checked below): the table of setInternalParameter (). */
static constexpr NativeWriter kNativeWriters[] =
{
    { nativeui::Writer::Ignored, nativeWriteIgnored },
    { nativeui::Writer::FxValue, nativeWriteFxValue },
    { nativeui::Writer::LfoBase, nativeWriteLfoBase },
    { nativeui::Writer::FilterBase, nativeWriteFilterBase },
    { nativeui::Writer::OscBase, nativeWriteOscBase },
    { nativeui::Writer::ModEditor, nativeWriteModEditor },
    { nativeui::Writer::EnvEditor, nativeWriteEnvEditor },
    { nativeui::Writer::ModNavigation, nativeWriteModNavigation },
    { nativeui::Writer::VoiceSequence, nativeWriteVoiceSequence },
    { nativeui::Writer::OscPower, nativeWriteOscPower },
    { nativeui::Writer::MasterOutput, nativeWriteMasterOutput },
    { nativeui::Writer::OscSettings, nativeWriteOscSettings },
    { nativeui::Writer::OscRouting, nativeWriteOscRouting },
    { nativeui::Writer::FxHeader, nativeWriteFxHeader },
    { nativeui::Writer::LfoEditor, nativeWriteLfoEditor },
    { nativeui::Writer::FxChain, nativeWriteFxChain },
    { nativeui::Writer::LfoDetail, nativeWriteLfoDetail },
    { nativeui::Writer::PlayEnvLfo, nativeWritePlayEnvLfo },
    { nativeui::Writer::PlayOsc, nativeWritePlayOsc },
    { nativeui::Writer::OscDetail, nativeWriteOscDetail },
    { nativeui::Writer::PzToolbar, nativeWritePzToolbar },
    { nativeui::Writer::OscDetailPresentation, nativeWriteOscDetailPresentation },
    { nativeui::Writer::ModTargets, nativeWriteModTargets },
    { nativeui::Writer::MacroTarget, nativeWriteMacroTarget },
    { nativeui::Writer::MixerControl, nativeWriteMixerControl },
    { nativeui::Writer::ModDetailControl, nativeWriteModDetailControl },
    { nativeui::Writer::ModBoardControl, nativeWriteModBoardControl },
    { nativeui::Writer::MasterScaleInput, nativeWriteMasterScaleInput },
    { nativeui::Writer::FilterChainMenu, nativeWriteFilterChainMenu },
    { nativeui::Writer::LfoTargetsAction, nativeWriteLfoTargetsAction },
    { nativeui::Writer::FxBands, nativeWriteFxBands },
    { nativeui::Writer::LfoPick, nativeWriteLfoPick },
    { nativeui::Writer::NoteMask, nativeWriteNoteMask },
    { nativeui::Writer::TextKey, nativeWriteTextKey },
    { nativeui::Writer::PlayList, nativeWritePlayList },
    { nativeui::Writer::ChoiceListOpener, nativeWriteChoiceListOpener },
    { nativeui::Writer::ContentUndoRev, nativeWriteContentUndoRev },
    { nativeui::Writer::OscWaveView, nativeWriteOscWaveView },
    { nativeui::Writer::ListClose, nativeWriteListClose },
};
static constexpr bool nativeWritersInEnumOrder() noexcept
{
    for (size_t i = 0; i < sizeof (kNativeWriters) / sizeof (kNativeWriters[0]); ++i)
        if (static_cast<size_t> (kNativeWriters[i].writer) != i)
            return false;
    return sizeof (kNativeWriters) / sizeof (kNativeWriters[0]) == static_cast<size_t> (nativeui::Writer::kCount);
}
static_assert (nativeWritersInEnumOrder(), "one handler for every nativeui::Writer, in the order of the enum");

/** The write of internal parameter `index` (the host's own writes arrive through pluginSetParameter, which translates its host index). */
static void setInternalParameter(AEffect* e, VstInt32 index, float parameter)
{
    PluginInstance* inst = getInstance(e);
    if (!inst || index < 0)
        return;
    if (PluginInstance::isReservedParam (index))
    {
        inst->reservedValue.store (parameter >= 0.5f ? 1.0f : 0.0f, std::memory_order_relaxed);   // harmless: nothing reads it
        return;
    }
    inst->displayWake.wake();   // what the host writes (a page's handle, a Q proxy, a selector) is reported back by the display thread: at once, not at the end of its idle period

    // The Mixer Mute / Solo handles in the restore window behave like the engine parameters: a write that equals the desired mixer bit is the host's echo of the saved value (ignored), a
    // different value is the user's own tap: it is applied below and ends the window.
    if (PluginInstance::isNativeUiParam (index) && inst->engine != nullptr && inst->restoreActive())
    {
        const int offset = index - PluginInstance::nativeUiBase();
        if (nativeui::isMixerControlOffset (offset))
        {
            const int idx = offset - nativeui::kMixerControl;
            const bool current = idx < nativeui::mixer::kMute ? inst->mixerBit (idx - nativeui::mixer::kSolo, true)
                                                               : inst->mixerBit (idx - nativeui::mixer::kMute, false);
            if (! std::isfinite (parameter) || (parameter >= 0.5f) == current)
                return;
            const int strip = idx < nativeui::mixer::kMute ? idx - nativeui::mixer::kSolo : idx - nativeui::mixer::kMute;
            if (inst->nativeMixerActive.load (std::memory_order_relaxed) && ! inst->mixerStripEditable (strip))
            {
                inst->mixerHandlesDue.store (true, std::memory_order_release);
                return;
            }
            inst->restoreClose();
        }
    }
    {
        // the restore window (PluginInstance::restoreActive) and the log of play_log.h
        const bool restoring = inst->restoreActive();
        const bool logging = synthyboy_mpc::PlayLog::enabled();
        if (PluginInstance::isNativeUiParam (index))
        {
            if (! restoring)
            {
                const int offset = index - PluginInstance::nativeUiBase();
                kNativeWriters[static_cast<size_t> (nativeui::writerOf (offset))].write (inst, index, offset, parameter);   // the range the offset falls in (native_ui_params.h kWriteRanges)
            }
            return;
        }
        if (PluginInstance::isQParam (index))
        {
            const int q = index - PluginInstance::qBase();
            const synthyboy_mpc::QRouter::Write w = inst->qBank.hostWrite (q, parameter, restoring || ! inst->qBindingsReady(),
                                                                          [inst] (int t, float v) { inst->qWrite (t, v); });
            if (logging)
            {
                static const char* const kOutcome[] = { "no target", "echo, nothing changed", "ignored (restore or stale Q map)", "written" };
                synthyboy_mpc::PlayLog::line ("setParameter %d (Q %d, real %d) %.9g -> %s", static_cast<int> (index), q + 1, inst->qBank.target (q), static_cast<double> (parameter), kOutcome[static_cast<int> (w)]);
            }
            return;
        }
        if (PluginInstance::isPlayParam (index))
        {
            namespace pl = synthyboy_mpc::play;
            if (PluginInstance::isPlaySelector (index))
            {
                const int g = index - PluginInstance::playBase();
                if (logging)
                    synthyboy_mpc::PlayLog::line ("setParameter %d (Play selector %d) %.9g -> %s", static_cast<int> (index), g, static_cast<double> (parameter), restoring ? "ignored (restore window)" : "taken");
                if (restoring)
                    return;
                // not a sound edit (no protection disarm): which instance the page shows is the player's view, not part of the sound
                inst->playSetSelector (g, pl::selectorInstance (g, parameter));
                return;
            }
            const int p = PluginInstance::playProxyOf (index);
            if (inst->playProxyBlockedByRandomLfo (p))
            {
                if (logging)
                    synthyboy_mpc::PlayLog::line ("setParameter %d (Play proxy %d) -> ignored (standard LFO control)", static_cast<int> (index), p);
                return;
            }
            const int real = inst->playRealOf (p, PluginInstance::PlayProxyAccess::Write);
            if (real < 0)
                return;
            // the proxy IS the real parameter of the selected instance: the same write as the host's own write to that parameter, so the engine sees an ordinary change. The value the host
            // sends back after a report (or the same value again) changes nothing and disarms nothing.
            const float v = std::isfinite (parameter) ? std::min (std::max (parameter, 0.0f), 1.0f) : 0.0f;
            const bool echo = std::fabs (v - inst->playTargetValue (real)) <= PluginInstance::kEchoTolerance;
            if (logging)
                synthyboy_mpc::PlayLog::line ("setParameter %d (Play proxy %d, real %d) %.9g -> %s", static_cast<int> (index), p, real, static_cast<double> (parameter), echo ? "echo, nothing changed" : (restoring ? "ignored (restore window)" : "written"));
            if (echo || restoring)
                return;
            writeRealParam (inst, static_cast<size_t> (real), v);
            inst->playLast[p].store (v, std::memory_order_relaxed);   // the host knows this value: the poll does not report it back
            inst->playMarkRealDue (static_cast<unsigned> (real));
            return;
        }
        if (const int engIdx = synthyboy_mpc::hostmap::internalToEngine (index); engIdx >= 0)
        {
            if (! inst->mixerHostParamEditable (engIdx))
            {
                // Real handles serve native Mixer cells and host automation. Scope the edit gate to the Mixer;
                // keep the stored value and tell the host what its disabled read-only cell must display.
                if (std::isfinite (parameter) && std::fabs (parameter - inst->playTargetValue (engIdx)) > PluginInstance::kEchoTolerance)
                    inst->playMarkRealDue (static_cast<unsigned> (engIdx));
                return;
            }
#if MPCKIT_DEV_LOG
            // A restore may replay the whole table. Keep the default trace scoped to the Filter observation.
            const char* key = synthyboy::paramTable()[engIdx].key;
            if (std::strncmp (key, "filter1.", 8) == 0 || std::strncmp (key, "filter2.", 8) == 0 || std::strcmp (key, "filter.routing") == 0)
                MPCKIT_LOG ("host-edit", info, "setParameter instance=%u index=%d eng=%d key=%s norm=%.9g restoreWindow=%d",
                            inst->logId, static_cast<int> (index), engIdx, key, static_cast<double> (parameter), restoring ? 1 : 0);
#endif
            // a real parameter: in the restore window the value the plugin reports is an echo (the float round trip of a normalised value may differ in the last bit); anything else is an ordinary
            // edit and ends the window
            if (restoring)
            {
                const synthyboy::ParamInfo& info = synthyboy::paramTable()[engIdx];
                const float reported = synthyboy::toNormalised (info, inst->paramMirror[engIdx].load (std::memory_order_relaxed));
                if (std::isfinite (parameter) && std::fabs (parameter - reported) <= PluginInstance::kEchoTolerance)
                {
                    if (logging)
                        synthyboy_mpc::PlayLog::line ("setParameter %d (real %d) %.9g -> echo (restore window), nothing changed", static_cast<int> (index), engIdx, static_cast<double> (parameter));
                    return;
                }
                inst->restoreClose();
            }
            if (logging)
                synthyboy_mpc::PlayLog::line ("setParameter %d (real %d) %.9g -> written", static_cast<int> (index), engIdx, static_cast<double> (parameter));
        }
        else if (logging)
            synthyboy_mpc::PlayLog::line ("setParameter %d (display / pad pressure) %.9g", static_cast<int> (index), static_cast<double> (parameter));
    }
    if (PluginInstance::isPadPressureParam (index))
    {
        // not a sound edit (no protection disarm): the pad setting is independent of the program
        const float v = std::isfinite (parameter) ? std::min (std::max (parameter, 0.0f), 1.0f) : 0.0f;
        if (index == PluginInstance::padPressureBase())
            inst->padPressure.store (v >= 0.5f, std::memory_order_relaxed);
        else
            inst->padPressureAmount.store (v * 100.0f, std::memory_order_relaxed);
        inst->updateEnginePadPressure();
        return;
    }
    const int engIdx = synthyboy_mpc::hostmap::internalToEngine (index);
    if (engIdx < 0 || inst->voiceControlEditBlocked (engIdx))
        return;
    writeRealParam (inst, static_cast<size_t> (engIdx), parameter);
}

