// SynthyBoy - MPC VST2 shell: the Play state, the restore window, the UI writes, the Q bank and the state of the native UI banks.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp, included inside struct PluginInstance.
    bool overlayAttached = false;

    // ---- the Play page (play_params.h): three selectors (saved in the chunk) and 24 proxy parameters (the real parameter of the selected instance) ----
    std::atomic<int> playSel[synthyboy_mpc::play::kGroups] { { 1 }, { 1 }, { 1 } };
    std::atomic<uint64_t> playOscSelectionRev {};
    /** The chunk-only view state of the merged tabs (tab_view.h "mpcTabView": rnd, waveView): no host parameter. effSetChunk restores it (a chunk without it gives 0), effSetProgram leaves it. */
    std::atomic<int> tabViewState[synthyboy_mpc::tabview::kFields] { { 0 }, { 0 } };
    /** The key and the velocity of the last note-on the plugin received (effProcessEvents): the live x marker of the NOTE / VELO curve editors of the Filter page (IInstanceView::lastPlayed). One atomic per source, written with a
        relaxed store on the thread the host delivers the events on (no lock, no allocation) and read by the overlay thread; -1 until a note was played. Not state: a project reload leaves them. */
    std::atomic<int> lastNoteOnKey { -1 }, lastNoteOnVelocity { -1 };
    std::atomic<bool> playGroupDue[synthyboy_mpc::play::kGroups] { { false }, { false }, { false } };   // a selector changed (host, chunk): the display thread reports the group's proxies once
    static constexpr unsigned kPlayReportWordBits = 32;
    static_assert (std::atomic<uint32_t>::is_always_lock_free, "Play reports are marked from the audio thread");
    std::atomic<uint32_t> playRealDue[(synthyboy::kMaxParams + kPlayReportWordBits - 1) / kPlayReportWordBits] {};
    std::atomic<float> playLast[synthyboy_mpc::play::kProxies] {};                                      // the value of every proxy as the host last heard it (a host write or a report)
    int playLastTarget[synthyboy_mpc::play::kProxies] {};                                               // display thread only
    bool playLastValid = false;                                                                         // display thread only

    // The restore window: from a successful effSetChunk until the first host write to a real parameter that is not an echo, a program that is really loaded (the protected re-selection of the saved program does not end it), or kRestoreWindowMs. The host may
    // write every parameter back after it restored the chunk (values the plugin reported when the project was saved): in the window a write to a real parameter that equals what the plugin reports
    // is an echo (changes nothing, disarms nothing, even when the float round trip differs in the last bit), and a write to a selector or a Play proxy is ignored (the chunk is the authority for
    // the selectors, and a proxy write could only land on an instance other than the one it was saved for).
    static constexpr long long kRestoreWindowMs = 2000;
    static constexpr float kEchoTolerance = 1.0e-6f;
    std::atomic<long long> restoreSinceMs { -1 };
    static long long steadyMs() noexcept { return std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now().time_since_epoch()).count(); }
    void restoreOpen() noexcept { restoreSinceMs.store (steadyMs(), std::memory_order_relaxed); }
    void restoreClose() noexcept { restoreSinceMs.store (-1, std::memory_order_relaxed); }
    bool restoreActive() noexcept
    {
        const long long since = restoreSinceMs.load (std::memory_order_relaxed);
        if (since < 0)
            return false;
        if (steadyMs() - since > kRestoreWindowMs)
        {
            restoreClose();
            return false;
        }
        return true;
    }


    // ---- the writes of the overlay pages (overlay/osc_ui.h): the same write as the host's own, then the display thread tells the host (audioMasterAutomate), so automation recording and the host's
    // own widgets follow. The overlay thread sets the dirty bit, the display thread reports it (one value per parameter, the latest).
    std::atomic<int> playLastSel { 0 };                          // 0 none, 1 envelope, 2 LFO: which of the two Play selectors was set last (the modulation source the UI calls "selected")
    std::atomic<uint64_t> uiDirty[synthyboy::kMaxParams / 64] {};
    std::atomic<uint64_t> uiBeginDirty[synthyboy::kMaxParams / 64] {};
    std::atomic<uint64_t> uiEndDirty[synthyboy::kMaxParams / 64] {};
    std::atomic<uint64_t> uiEditing[synthyboy::kMaxParams / 64] {};
    void uiBeginEdit (int tableIndex) noexcept
    {
        if (tableIndex < 0 || tableIndex >= static_cast<int> (synthyboy::paramCount()))
            return;
        const uint64_t mask = uint64_t { 1 } << (tableIndex & 63);
        uiBeginDirty[tableIndex >> 6].fetch_or (mask, std::memory_order_release);
        displayWake.wake();
        uiEditing[tableIndex >> 6].fetch_or (mask, std::memory_order_release);
    }
    void uiEndEdit (int tableIndex) noexcept
    {
        if (tableIndex < 0 || tableIndex >= static_cast<int> (synthyboy::paramCount()))
            return;
        const uint64_t mask = uint64_t { 1 } << (tableIndex & 63);
        uiEndDirty[tableIndex >> 6].fetch_or (mask, std::memory_order_release);
        displayWake.wake();
        uiEditing[tableIndex >> 6].fetch_and (~mask, std::memory_order_release);
    }
    void uiWrite (int tableIndex, float normalised) noexcept
    {
        if (tableIndex < 0 || tableIndex >= static_cast<int> (synthyboy::paramCount()))
            return;
        writeRealParam (this, static_cast<size_t> (tableIndex), normalised);
        uiDirty[tableIndex >> 6].fetch_or (uint64_t { 1 } << (tableIndex & 63), std::memory_order_release);
        displayWake.wake();
    }
    void uiPoll (AEffect* e)
    {
        if (! audioMaster)
            return;
        uint64_t begunHere[synthyboy::kMaxParams / 64] {};
        for (size_t w = 0; w < synthyboy::kMaxParams / 64; ++w)
        {
            if (uiBeginDirty[w].load (std::memory_order_relaxed) == 0)
                continue;
            uint64_t bits = uiBeginDirty[w].exchange (0, std::memory_order_acq_rel);
            begunHere[w] = bits;
            while (bits != 0)
            {
                const int b = __builtin_ctzll (bits);
                bits &= bits - 1;
                const int hostIdx = synthyboy_mpc::hostmap::engineToHost (static_cast<int> (w) * 64 + b);
                if (hostIdx >= 0)
                    audioMaster (e, audioMasterBeginEdit, hostIdx, 0, nullptr, 0.0f);
            }
        }
        for (size_t w = 0; w < synthyboy::kMaxParams / 64; ++w)
        {
            if (uiDirty[w].load (std::memory_order_relaxed) == 0)
                continue;
            uint64_t bits = uiDirty[w].exchange (0, std::memory_order_acq_rel);
            const uint64_t editing = uiEditing[w].load (std::memory_order_acquire) | begunHere[w];
            while (bits != 0)
            {
                const int b = __builtin_ctzll (bits);
                bits &= bits - 1;
                const int idx = static_cast<int> (w) * 64 + b;
                const int hostIdx = synthyboy_mpc::hostmap::engineToHost (idx);
                if (hostIdx >= 0)
                {
                    const bool wrap = (editing & (uint64_t { 1 } << b)) == 0;
                    if (wrap)
                        audioMaster (e, audioMasterBeginEdit, hostIdx, 0, nullptr, 0.0f);
                    audioMaster (e, audioMasterAutomate, hostIdx, 0, nullptr, qReadNorm (idx));
                    if (wrap)
                        audioMaster (e, audioMasterEndEdit, hostIdx, 0, nullptr, 0.0f);
                }
            }
        }
        for (size_t w = 0; w < synthyboy::kMaxParams / 64; ++w)
        {
            if (uiEndDirty[w].load (std::memory_order_relaxed) == 0)
                continue;
            uint64_t bits = uiEndDirty[w].exchange (0, std::memory_order_acq_rel);
            while (bits != 0)
            {
                const int b = __builtin_ctzll (bits);
                bits &= bits - 1;
                const int hostIdx = synthyboy_mpc::hostmap::engineToHost (static_cast<int> (w) * 64 + b);
                if (hostIdx >= 0)
                    audioMaster (e, audioMasterEndEdit, hostIdx, 0, nullptr, 0.0f);
            }
        }
    }

    // ---- the Q proxies (q_router.h): "Q 1" .. "Q 4" after the last Play proxy; what the four knobs of the plugin's own full-screen pages are mapped to ----
    /** The sixteen proxies: the kit's bank over SynthyBoy's parameter table (kit/q_targets.h). It reads the values through the overlay view (the parameter mirror). */
    mpckit::QProxyBank qBank { mpckit::synthyboy_adapter::Params::get() };
    // Keep the revision and in-flight restore count in one atomic snapshot.
    // A completed restore cannot rearm Q while another restore is still loading.
    static constexpr uint64_t kQRestoreCountMask = 0xffffffffu;
    static constexpr uint64_t kQRevisionStep = kQRestoreCountMask + 1;
    std::atomic<uint64_t> qBindingState { 0 }, qReadyRevision { 0 };

    struct QBindingRestore
    {
        explicit QBindingRestore (PluginInstance& instance, bool programLoad = false) noexcept : inst (instance)
        {
            inst.qBindingState.fetch_add (kQRevisionStep + 1, std::memory_order_acq_rel);
            if (programLoad)
                inst.programLoadGen.fetch_add (1, std::memory_order_acq_rel);   // before the group is cleared: the request its republish raises is this load's
            inst.qBank.setGroup (nullptr, 0);
        }

        QBindingRestore (const QBindingRestore&) = delete;
        QBindingRestore& operator= (const QBindingRestore&) = delete;

        ~QBindingRestore() { inst.qBindingState.fetch_add (kQRevisionStep - 1, std::memory_order_release); }
        PluginInstance& inst;
    };

    bool qBindingsReady() const noexcept
    {
        const auto ready = qReadyRevision.load (std::memory_order_acquire);
        return qBindingState.load (std::memory_order_acquire) == ready;
    }
    static constexpr VstInt32 qBase() noexcept { return playBase() + synthyboy_mpc::play::kParams; }
    static bool isQParam (VstInt32 index) noexcept { return index >= qBase() && index < qBase() + synthyboy_mpc::QRouter::kCount; }
    static constexpr VstInt32 nativeUiBase() noexcept { return qBase() + synthyboy_mpc::QRouter::kCount; }
    static bool isNativeUiParam (VstInt32 index) noexcept { return index >= nativeUiBase() && index < nativeUiBase() + nativeui::kCount; }
    std::atomic<float> nativeStereoMeters[nativeui::kMixerStereoFields * nativeui::kMixerStrips] {};
    std::atomic<bool> nativeMetersDue { false }, nativeModBoardDue { false };
    std::atomic<bool> mixerVisualsDue { true };   // cold state or a host write: report current visuals even while the Mixer is hidden
    std::atomic<bool> mixerHandlesDue { false };   // the masks were replaced (a state load): the display thread tells the host the 19 exported control values (nativeMixerPoll)
    float nativeUiReported[nativeui::kCount] {};   // display thread only
    std::atomic<bool> nativeMixerActive { false };   // the native Mixer strips are on screen
    int nativeVoiceDisplayedRow = -1;   // display thread only
    /** A Q group change by the user (a page or sub-tab switch) asks for the plugin-wide metadata re-read (audioMasterUpdateDisplay: the host asks the name, label, display and properties of every one of its
        parameters on its main thread). It is sent by the display tick AFTER the one that raised the request, so the page's controls are published to the host first; no timer is involved, and requests
        raised in the same tick are one refresh. A program change does not use this path: it asks for no refresh at all. */
    bool pageSwitchNamesPending = false;
    unsigned long long proxyFlushTick = 0;          // display thread only: the number of display ticks (qPoll) so far
    unsigned long long proxyNamesRequestTick = 0;   // display thread only: the tick number at the latest request
    long long proxyNamesRequestedAt = -1;   // display thread only: the first request of the pending refresh (-1 = none pending)
    std::array<std::atomic<int>, nativeui::kMixerStrips> nativeMixerSoloVisual {};
    std::array<std::atomic<int>, nativeui::kMixerStrips> nativeMixerMuteVisual {};
    nativeui::FxCellBank nativeFxCells;
    nativeui::FxChoiceBank nativeFxChoices;
    nativeui::fxheader::Bank nativeFxHeader;
    nativeui::fxchain::Bank nativeFxChain;
    nativeui::fxbands::Bank nativeFxBands;
    nativeui::lfo::Bank nativeLfo;
    uint64_t nativeLfoAnnounced = 0;
    nativeui::lfoeditor::Bank nativeLfoEditor;
    std::array<bool, nativeui::lfoeditor::kCount> nativeLfoEditorAcks {};   // display thread only
    nativeui::lfodetail::Bank nativeLfoDetail;
    std::array<bool, nativeui::lfodetail::kCount> nativeLfoDetailAcks {};   // display thread only
    static_assert (nativeui::kLfoDetailHandles == nativeui::lfodetail::kHandles);
    static_assert (nativeui::kMacroTextLines == nativeui::nativetext::kMacroLines);
    nativeui::lfopick::Bank nativeLfoPick;
    std::array<bool, nativeui::lfopick::kCount> nativeLfoPickAcks {};   // display thread only
    // Program/chunk restoration can run concurrently with the overlay. Both writers
    // publish complete banks here. Host parameter reads and audio callbacks never lock.
    std::mutex playPresentationMutex;
    std::atomic<bool> preparedOscDue { false }, preparedEnvLfoDue { false };
    bool fxPublishReadOnly = false;   // guarded by fxPresentationMutex: prepareFxPresentation() publishes the FX banks with interactive = false
    std::recursive_mutex fxPresentationMutex;   // one writer at a time into the FX banks: the overlay thread and prepareFxPresentation()
    std::atomic<bool> preparedFxDue { false };
    nativeui::playenvlfo::Bank nativePlayEnvLfo;
    std::atomic<uint64_t> playEnvLfoRevision { 0 };
    static_assert (nativeui::kPlayEnvLfoHandles == nativeui::playenvlfo::kOriginalHandles);
    static_assert (nativeui::kPlayOscHandles == nativeui::playoscui::kHandles);
    nativeui::playoscui::Bank nativePlayOsc;
    std::shared_ptr<const std::string> nativePlayOscSourceName;
    /** A display text the host reads for a handle whose value never changes (the source name of an action cell): the host re-reads such a text only when told the names changed (audioMasterUpdateDisplay).
        The overlay thread notes every new text here, the display thread asks for that refresh (pollLabelNotice). The counters are the status file lines <name>_changes, _refreshes and _discarded (the
        program epoch discards a request: the host's own re-read covers it). */
    struct LabelNotice
    {
        std::atomic<bool> changed { false };
        std::atomic<unsigned long> changes { 0 }, refreshes { 0 }, discarded { 0 };
        void note() noexcept
        {
            changes.fetch_add (1, std::memory_order_relaxed);
            changed.store (true, std::memory_order_release);
        }
        void describe (std::string& out, const char* name, const char* text) const
        {
            char line[512];
            std::snprintf (line, sizeof line, "%s: %s\n%s_changes: %lu\n%s_refreshes: %lu\n%s_discarded: %lu\n", name, text, name, changes.load (std::memory_order_relaxed), name,
                           refreshes.load (std::memory_order_relaxed), name, discarded.load (std::memory_order_relaxed));
            out += line;
        }
    };
    LabelNotice playOscLabel, oscSourceLabelNotice;
    void pollLabelNotice (LabelNotice& notice)
    {
        if (! notice.changed.exchange (false, std::memory_order_acq_rel))
            return;
        (requestNativeControlNames() ? notice.refreshes : notice.discarded).fetch_add (1, std::memory_order_relaxed);
    }
    nativeui::FilterCellBank nativeFilter;
    nativeui::NativeCellBank<nativeui::kPzActionSlots> nativePzActions;
    std::atomic<uint64_t> nativePzToolbarPreset {};
    std::atomic<int> nativePzPresentation {0};
    std::array<bool, nativeui::kPzActionSlots> nativePzAcks {};
    std::mutex oscPresentationMutex;
    std::atomic<bool> preparedOscTabDue { false }, preparedOscSettingsDue { false }, preparedOscDetailDue { false };
    nativeui::osc::Bank nativeOsc;
    nativeui::osc::SettingsBank nativeOscSettings;
    nativeui::oscdetail::Bank nativeOscDetail;
    std::array<bool, nativeui::oscdetail::kBindings> nativeOscDetailAcks {};
    std::atomic<int> nativeOscWarpMask { 0 };
    std::shared_ptr<const std::string> nativeOscSourceLabel;
    std::array<bool, nativeui::osc::kSettingsAll> nativeOscSettingAcks {};   // display thread only

    void publishOscAbcState (int warpMask, const char* label)
    {
        nativeOscWarpMask.store (warpMask, std::memory_order_relaxed);
        const char* safeLabel = label != nullptr ? label : "";
        const auto old = std::atomic_load (&nativeOscSourceLabel);
        if ((! old && safeLabel[0] == '\0') || (old && *old == safeLabel))
            return;
        std::atomic_store (&nativeOscSourceLabel, std::make_shared<const std::string> (safeLabel));
        oscSourceLabelNotice.note();   // a new header name (a Q-Link turn, the touch list, a preset, automation: every path ends in the page publishing it)
    }
    std::atomic<int> nativeMasterView { 0 };
    std::atomic<int> nativeMasterSkinPanel { nativeui::master::Main };
    // One atomic mailbox per instrument. A new capture replaces the previous pending root.
    enum { ScaleInputHidden = -3, ScaleInputOff = -2, ScaleInputArmed = -1 };
    std::atomic<int> scaleInput { ScaleInputHidden };
    nativeui::oscdetail::SnapInput oscSnapInput;
    // MIDI delivery may use multiple threads. Preserve releases for notes played before arming.
    enum { Released, Sounding, Captured };
    std::array<std::atomic<uint8_t>, 16 * 128> scaleInputKeys {};
    std::atomic<uint64_t> nativeMasterViewPreset {};
    std::atomic<float> nativeMasterValues[nativeui::master::ClearClip] {};
    std::atomic<int> nativeMasterPolyphony { 16 };
    int nativeMasterReportedPolyphony = 0;  // display thread only
    std::atomic<bool> nativeMasterClearPending { false }, nativeMasterClearAck { false };
    std::array<std::atomic<int>, nativeui::mod::kRows> nativeModRows {};
    std::atomic<bool> nativeOscWaveViewShown { false };   // kOscWaveViewShown, written by OscPageUi, read-only for the host
    nativeui::fxcpu::Flags nativeFxCpu;  // exact 0/1 FX CPU marker flags (kFxCpu + 0 .. 9), written by FxUi, read-only for the host
    std::array<std::atomic<int>, nativeui::mod::kRows> nativeModLive {};   // 0/1 per matrix row (kModLive + 0 .. 6), written by ModUi, read-only for the host
    nativeui::NativeCellBank<nativeui::kMacroTargetCount> nativeMacroTargets;
    std::atomic<uint64_t> nativeMacroTargetPreset {};
    int nativeMacroTargetAck = -1;
    nativeui::targets::Bank nativeModTargets;
    std::array<bool, nativeui::targets::kHandles> nativeModTargetAcks {};
    nativeui::NativeCellBank<nativeui::mod::kFields> nativeMod;
    nativeui::NativeCellBank<nativeui::mod::kNavigation> nativeModNavigation;
    nativeui::NativeCellBank<nativeui::moddetail::kHandles> nativeModDetailNavigation;
    nativeui::NativeCellBank<nativeui::modboard::kHandles> nativeModBoard;
    std::atomic<uint64_t> nativeModBoardPreset { 0 };
    nativeui::nativetext::Lines nativeText;           // the text lines of the Mod page (read-only native Labels)
    nativeui::nativetext::MacroLines nativeMacroText;   // the text lines of the Macros tab: the names and target counts of the cards
    std::atomic<int> nativeTextEntryContext { 0 };   // the native text keyboard: 0 closed, else textentry::kCtx* (the overlay thread writes, the display thread reports)
    nativeui::nativetext::BasicLines<2> nativeTextEntryLines;   // line 0 the title (the display string of the context), line 1 the text with its caret (the display string of the text)
    synthyboy_mpc::textentry::KeyPort nativeTextKeys;   // the key codes the host wrote (debounced), taken by the overlay page
    nativeui::choicelist::ChoiceList playListPort;   // the "Play List" codes the host wrote (debounced), taken by the Play page (native_choice_list.h)
    // ---- the native choice lists (native_choice_list.h): an opener's slot the host wrote (any host thread posts) is taken by choiceListPoll on the display thread, which fills the list cells
    // (nativeModBoard layout 2 and nativeListText) and applies a row through ChoiceList. While a list is open the overlay pages' modboard calls are ignored: choiceListMutex makes the driver and the overlay
    // thread one owner at a time (neither is the audio thread; nobody calls the host under it).
    std::mutex choiceListMutex;
    std::atomic<bool> choiceListOpen { false };   // "Choice List Open": written under choiceListMutex by the display thread, read anywhere
    std::atomic<long long> choiceListRequestedAtMs { -1000000 };   // the last opener write of the host (steadyMs): the list is about to open
    std::atomic<int> choiceOpenerRearm { -1 };   // the opener handle (offset) the host wrote last: the display thread reports it as 0 once, so a toggling write (Enter on the cell) is 1 again the next time
    // ---- diagnostics of the choice lists (the overlay status file, diagnostics () below): atomics written by the host write path and the display thread, never allocating
    using ChoiceCloseReason = synthyboy_mpc::listcontainer::CloseReason;
    static constexpr ChoiceCloseReason kCloseNone = synthyboy_mpc::listcontainer::kCloseNone, kClosePreset = synthyboy_mpc::listcontainer::kClosePreset,
                                       kCloseScreen = synthyboy_mpc::listcontainer::kCloseScreen, kCloseApply = synthyboy_mpc::listcontainer::kCloseApply,
                                       kClosePlugin = synthyboy_mpc::listcontainer::kClosePlugin;
    std::atomic<unsigned long> choiceDiagWrites { 0 };      // the ListOpen writes of 1 the host made (before the debounce)
    std::atomic<int> choiceDiagWriteSlot { -1 };            // the slot of the last of them
    std::atomic<unsigned long> choiceDiagTaken { 0 };       // the requests the display thread took (after the debounce)
    std::atomic<int> choiceDiagSlot { -1 }, choiceDiagHandle { -1 };   // the last request taken
    std::atomic<int> choiceDiagItems { -1 }, choiceDiagCount { 0 };    // choiceItems of that request: -1 never, 0 false, 1 true; its row count
    std::atomic<int> choiceDiagCloseReason { kCloseNone };
    std::mutex choiceDiagMutex;
    char choiceDiagTitle[32] = {};                           // the title of the last choiceItems (the mutex)
    std::atomic<bool> choiceListKeepsEditor { false };   // the editor consumes a leaf while the host popup covers the page
    std::atomic<bool> nativeLfoRetireDue { false };   // the LFO page withdrew its state while a list was up or requested: nativeLfoPoll withdraws it once none is
    std::atomic<bool> nativeFilterRetireDue { false };   // the Filter page withdrew its state while a list was up or requested: nativeFilterPoll withdraws it once none is
    /** A choice list is open, or its opener was written a moment ago (the display thread has not taken it yet): the state of the page that is covered by the panel must stay. */
    bool choiceListHeld() const noexcept
    {
        return choiceListOpen.load (std::memory_order_acquire) || steadyMs() - choiceListRequestedAtMs.load (std::memory_order_acquire) < 1500;
    }
    std::atomic<bool> screenListRequested { false };   // set on host write to a screen-owned list opener until view consumes/closes it
    // ---- the list panel: the list is a part of the page (skin `nativeListPanel`, gated on "Choice List Open")
    nativeui::nativetext::BasicLines<1> nativeListTitle;   // "List Title": its display string is the title of the open list
    unsigned long long listEndSeen = 0;                    // display thread only: the count of listend::count() already handled (a leaf row of a view-owned list, "List Close", the tab change)
    std::atomic<bool> listUp { false };                    // the list state the status lines show
    std::atomic<long long> listOpenedMs { -1 }, listClosedMs { -1 };   // steadyMs() of the last open and the last close
    /** A list is open: a choice list session, or a list a view published (modboard layout 2). The value of "Choice List Open". */
    bool listIsUp() const noexcept { return choiceListOpen.load (std::memory_order_acquire) || nativeModBoard.layout() == 2 || screenListRequested.load (std::memory_order_acquire); }
    /** The stamp of the status lines: the edges of listIsUp (display thread, from the report of "Choice List Open"). */
    void listNote (bool up) noexcept
    {
        if (listUp.exchange (up, std::memory_order_acq_rel) != up)
            (up ? listOpenedMs : listClosedMs).store (steadyMs(), std::memory_order_release);
    }
    /** The title of the open list into "List Title": the top level title of a choice list session, the page title of a view-owned list while it is not on a deeper level (the group name shows in `Title Deeper`). */
    void listUpdateTitle() noexcept
    {
        char title[nativeui::nativetext::kRowLen] {};
        if (choiceListOpen.load (std::memory_order_acquire))
        {
            const std::lock_guard<std::mutex> owner (choiceListMutex);
            std::snprintf (title, sizeof title, "%s", std::as_const (*choiceSession).items().title);
        }
        else if (! nativeListText.copy (-1, title, sizeof title) || ((nativeListStateBits.load (std::memory_order_acquire) >> nativeui::liststate::kDeeperLevel) & 1u) != 0u)
            return;   // no list, or a deeper level: the title stays
        nativeListTitle.set (0, title);
    }
    std::atomic<bool> nativeOverlayReporting { false };
    std::atomic<int> nativeScreen { -1 };         // the overlay view of this instance's page on screen (IInstance::nativeScreenShown): -1 none identified / hidden, -2 another instance's page
    std::unique_ptr<nativeui::choicelist::ChoiceList> choiceSession = std::make_unique<nativeui::choicelist::ChoiceList>();
    mutable std::array<nativeui::FxCell, nativeui::oscdetail::kMenus> oscDetailListHeld {};   // display thread only: see oscDetailListCell
    mutable std::array<nativeui::FxCell, nativeui::oscdetail::kCells> oscDetailValueHeld {};   // the same for the value cells of the grid (the Setup choices)
    std::unique_ptr<nativeui::choicelist::Items> choiceCheck = std::make_unique<nativeui::choicelist::Items>();          // display thread only: the rows again when a row is applied
    bool nativeListWasUp = false;            // display thread only: a list was shown at the last poll (the edges schedule the host's program-name refresh)
    double nativeListRefreshAtMs = -1.0;     // display thread only: when to ask the host to read the program name again (-1: nothing due)
    uint64_t choiceListPreset = 0;   // display thread only: the state generation the open list was built for
    bool choiceListFromMixer = false; // display thread only: the origin survives a popup covering the native markers
    int choiceListScreen = -1;       // display thread only: the overlay view it was opened on (-1: not known)
    synthyboy_mpc::listcontainer::SessionWatch choiceListWatch;   // display thread only: what the list container watches of the open session (the popup: its page markers)
    bool choiceItems (int hostIndex, nativeui::choicelist::Items& items, int& current, bool fromMixer = false) const;
    bool buildWarpItems (int paramIndex, nativeui::choicelist::Items& items, int& current) const;
    static bool isWarpTypeParam (int paramIndex) noexcept;
    void applyChoiceSelection (AEffect* e, int handle, float chosen, bool fromMixer = false);
    void choiceListPoll (AEffect* e, double nowMsOverride = -1.0);
    void choiceListPublish() noexcept;
    /** Stores the 0/1 flags of the open list page (nativeui::liststate + kListCurrent) and marks the cells due when they changed; the caller holds choiceListMutex. */
    void publishListState (const nativeui::liststate::State& state) noexcept
    {
        uint32_t bits = 0;
        if (state.active)
        {
            for (int r = 0; r < nativeui::modboard::kListRows; ++r)
            {
                if (state.rowOpensLevel[r])
                    bits |= (1u << nativeui::liststate::arrowBit (r));
                if (state.rowCurrent[r])
                    bits |= (1u << nativeui::liststate::currentBit (r));
            }
            if (state.deeperLevel)
                bits |= (1u << nativeui::liststate::kDeeperLevel);
            if (state.hasPrev)
                bits |= (1u << nativeui::liststate::kHasPrev);
            if (state.hasNext)
                bits |= (1u << nativeui::liststate::kHasNext);
        }
        if (nativeListStateBits.exchange (bits, std::memory_order_release) != bits)
            nativeModBoardDue.store (true, std::memory_order_release);
    }
    void choiceListClose (int reason = kClosePlugin) noexcept;
    std::atomic<float> nativeMacroSubpage { 0.0f };   // exactly 0 on the cards page of the Macros tab, exactly 1 while its targets / list / keyboard page is open (the gate of the native base page)
    nativeui::nativetext::ListText nativeListText;    // the rows of the lists of the oscillator pages (the modulation picker's cells)
    std::atomic<uint32_t> nativeListStateBits { 0 };  // 0/1 flags of the open list page (nativeui::liststate): row arrows, current flags, deeper level, has prev, has next
    nativeui::NativeCellBank<nativeui::kNoteMaskHandles> nativeNoteMask;   // the twelve notes of the transpose snap and the gate
    std::atomic<uint64_t> nativeNoteMaskPreset { 0 };
    std::atomic<bool> nativeNoteMaskDue { false };
    std::atomic<int> nativeModSourceGroup { 0 }, nativeModDestinationGroup { 0 };
    std::array<int, nativeui::mod::kNavigation> nativeModReportedChoices {};   // display thread only
    std::array<int, nativeui::moddetail::kHandles> nativeModDetailReportedChoices {};   // display thread only
    std::shared_ptr<const synthyboy_mpc::overlay::OscContentSnapshot> nativeModReportedContent;   // display thread only
    nativeui::env::Bank nativeEnvEditor;
    std::atomic<int> nativeEnvTargetCount { 0 };
    int nativeEnvTargetCountReported = -1;
    std::atomic<int> nativeEnvTagCount { 0 };   // the tags the Env tab shows (0..3), read-only gate of the tag Labels
    int nativeEnvTagCountReported = -1;
    nativeui::voice::Bank nativeVoice;
    uint64_t nativeOscAnnounced = 0;
    std::atomic<float> nativeFilterCurve[nativeui::kFilterCurveStateValues] {};
    std::atomic<int> nativeFilterIndicators[nativeui::kFilterIndicators] {};
    static_assert (nativeui::kFilterIndicatorBase - nativeui::kFilterValueBase == nativeui::FilterSlots);
    static_assert (nativeui::kOscBase - nativeui::kFilterIndicatorBase == nativeui::kFilterIndicators);

