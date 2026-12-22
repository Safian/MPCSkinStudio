// SynthyBoy - MPC VST2 shell: one plugin instance: core state, programs, mixer, output stage, host gate, overlay view.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit), included inside struct PluginInstance.
#if MPCKIT_DEV_LOG
    inline static std::atomic<unsigned> nextLogId { 1 };
    const unsigned logId = nextLogId.fetch_add (1, std::memory_order_relaxed);
#endif
    // Core
    std::unique_ptr<synthyboy::IEngine> engine;
    synthyboy::StateContent content;
    int localModNode=0;
    synthyboy_mpc::ExternalMatrixBridge externalMatrix{"/run/paramBridge.sock",synthyboy_mpc::LocalModBus::rpc};
    synthyboy_mpc::ClipShapeImport clipShapeImport;
#if MPCKIT_DEV_LOG
    synthyboy_mpc::PerformanceDebug performanceDebug;
#endif
    EventBuffer events;                                         // the events of the block being rendered (audio thread only)
    synthyboy_mpc::PlaybackInbox<synthyboy::Event> eventInbox;     // effProcessEvents pushes here (any thread), processReplacing takes them over at the start of its block

    // Transport
    double sampleRate = 44100.0;
    int lastPreparedSampleRate = 0;
    int lastPreparedBlockSize = 0;
    int maxBlockSize = 128;
    bool mainsOn = false;
    bool prepared = false; // true after the first successful prepare

    // Programs
    std::vector<synthyboy_mpc::ProgramEntry> programs;   // built once at start, never changed afterwards: no lock; program 0 is Init, program i the preset programs[i - 1]. currentProgram is always a preset or Init.
    int numPrograms() const noexcept { return static_cast<int> (programs.size()) + 1; }
    std::atomic<int> currentProgram {0};
    std::atomic<uint64_t> stateGeneration { 0 };
    // The "chunk wins" protection: the MPC saves the program number in the project
    // and may select that program again right after restoring the chunk; that selection
    // must not overwrite the restored (possibly edited) state.
    // Host order: loads program 0, restores the chunk (which arms protection), then
    // may re-select the saved program number. Disarmed by any effSetProgram or
    // parameter write; armed by effSetChunk when the chunk contains a valid program index.
    std::atomic<int> protectedProgram {-1};

    // "no program" state = the loaded chunk names a program this package does not have;
    // the sound is the chunk's, the host is given index 0, the saved name is shown
    // and saved again. Written by effSetProgram / effSetChunk and read by the program name calls and the chunk, which the host may make from different threads:
    // programMutex guards both, and is never taken by the audio thread (processReplacing, setParameter and getParameter do not look at them).
    mutable std::mutex programMutex;
    bool noProgram = false;
    std::string noProgramName;
    void setNoProgram (bool on, const std::string& name)
    {
        std::lock_guard<std::mutex> g (programMutex);
        noProgram = on;
        noProgramName = on ? name : std::string();
    }
    // The program name the host reads never carries a "modified" mark (removed by design; docs/dsp-knowledge/skin-host-behaviour.md, the program-change path). The host drops its own "*" when it is told to read the program name again
    // (audioMasterUpdateDisplay): programNameRefreshDue is set by a chunk restore (and the edges of a native list), and the display thread tells the host once. effSetProgram does not set it: the host
    // reads the whole parameter set and the program name again by itself after it (m-121, m-122), see the program epoch below.
    std::atomic<bool> programNameRefreshDue { false };

    // The program epoch: from effSetProgram's load until the overlay has bound the Q group of the new state and the display thread has polled everything that binding published, every request for the
    // host metadata refresh (audioMasterUpdateDisplay) that the display thread raises is the load's own effect, and the host re-reads all of it by itself after effSetProgram: such a request is discarded
    // (requestProxyNames, log "refreshSuppressed"). programLoadGen is raised by the load (QBindingRestore with programLoad, after the Q binding went unready and before the group is cleared), programLoadClosedGen by the
    // display thread (programEpochPoll) or by a chunk restore, whose refresh stays. Open = closed < gen. Nothing is raised or waited for by time.
    std::atomic<uint64_t> programLoadGen { 0 }, programLoadClosedGen { 0 };
    std::atomic<long long> programReturnMs { -1 };   // steadyMs() at the end of the latest effSetProgram (developer log only)
    uint64_t programEpochReadyGen = 0;               // display thread only: the epoch whose Q binding was seen ready at the end of the previous tick
    uint64_t programLoadDroppedGen = 0;              // display thread only: the epoch whose pending requests were dropped
    /** The slot whose instance the overlay shows (the test replaces it: there is no overlay thread in a host test). */
    std::function<int()> overlayShownSlot = [] { return synthyboy_mpc::overlay::Service::instance().shownSlot(); };
    bool programEpochOpen() const noexcept { return programLoadClosedGen.load (std::memory_order_acquire) < programLoadGen.load (std::memory_order_acquire); }
    void programEpochClose() noexcept
    {
        const uint64_t gen = programLoadGen.load (std::memory_order_acquire);
        uint64_t closed = programLoadClosedGen.load (std::memory_order_relaxed);
        while (closed < gen && ! programLoadClosedGen.compare_exchange_weak (closed, gen, std::memory_order_release, std::memory_order_relaxed))
        {}
    }

    // Chunk buffers: owned by the plugin instance, reused across effGetChunk calls. The host reads the chunk AFTER the call returned, and may ask from two threads (an autosave worker and the UI): every call fills
    // the next of kChunkBuffers buffers under chunkMutex, so the pointer one call returned stays valid while the next three calls are made. Never touched by the audio thread.
    static constexpr size_t kChunkBuffers = 4;
    std::mutex chunkMutex;
    std::vector<char> chunkBuffers[kChunkBuffers];
    size_t chunkNext = 0;

    // User content store (for resolving content references)
    std::unique_ptr<synthyboy::UserContentStore> contentStore;

    // Thread-safe parameter mirror (single source of truth for all threads)
    std::atomic<float> paramMirror[synthyboy::kMaxParams];
    std::atomic<float> paramUndo[synthyboy::kMaxParams];   // the value a parameter had before the host's last change of it (NaN: none): see writeRealParam

    // The host and the save see the desired masks; the old masks stay audible
    // while content is prepared. One word orders edits against both transitions.
    static constexpr int kMixerBits = synthyboy::kMixerStripCount;
    static constexpr int kMixerPairBits = 2 * kMixerBits;
    static constexpr uint32_t kMixerMask = (1u << kMixerBits) - 1u;
    static constexpr uint32_t kMixerPairMask = (1u << kMixerPairBits) - 1u;
    static constexpr uint64_t kMixerPending = 1ull << (2 * kMixerPairBits);
    static_assert (2 * kMixerPairBits < 64 && std::atomic<uint64_t>::is_always_lock_free, "lock-free mixer state");
    std::atomic<uint64_t> mixerState { 0 };

    static uint32_t mixerDesired (uint64_t state) noexcept { return static_cast<uint32_t> (state) & kMixerPairMask; }
    static uint32_t mixerAudible (uint64_t state) noexcept { return static_cast<uint32_t> (state >> kMixerPairBits) & kMixerPairMask; }

    bool mixerBit (int strip, bool solo) const noexcept
    {
        if (strip < 0 || strip >= kMixerBits)
            return false;
        return (mixerDesired (mixerState.load()) & (1u << (strip + (solo ? kMixerBits : 0)))) != 0;
    }

    /** Recheck the live generator power at the host write boundary, not the last painted skin or Q bank.
        Filter and FX bypass are signal-routing states, not disabled controls. */
    bool mixerStripEditable (int strip) const noexcept
    {
        const auto& p = synthyboy::MixerRouteParams::get();
        const int power = strip >= 0 && strip < 4 ? p.oscOn[strip] : strip == 4 ? p.noiseOn : -1;
        return power < 0 || paramMirror[power].load (std::memory_order_relaxed) >= 0.5f;
    }

    bool mixerParamEditable (int param, bool destinationOnly = false) const noexcept
    {
        if (param < 0 || static_cast<size_t> (param) >= synthyboy::paramCount())
            return true;
        const char* field = nullptr;
        const int strip = mixerGeneratorField (synthyboy::paramTable()[param].key, field);
        const bool destination = field != nullptr && std::strcmp (field, "destination") == 0;
        return strip < 0 || (! destination && (destinationOnly || ! mixerGeneratorLevelField (field)))
            || mixerStripEditable (strip);
    }

    bool mixerHostParamEditable (int param) const noexcept
    {
        return ! nativeMixerActive.load (std::memory_order_relaxed) || mixerParamEditable (param);
    }

    bool mixerDestinationEditable (int handle) const noexcept
    {
        // Direct destination lists are UI gestures even when their popup hides the Mixer markers.
        return mixerParamEditable (synthyboy_mpc::hostmap::internalToEngine (handle), true);
    }

    void captureMixer (synthyboy::ParamValues& values) const noexcept
    {
        const uint32_t bits = mixerDesired (mixerState.load());
        values.mixerMute = bits & kMixerMask;
        values.mixerSolo = bits >> kMixerBits;
    }

    void syncAudibleMixer() noexcept
    {
        if (! engine)
            return;
        uint32_t bits;
        do
        {
            bits = mixerAudible (mixerState.load());
            engine->setMixerMasks (bits & kMixerMask, bits >> kMixerBits);
        } while (mixerAudible (mixerState.load()) != bits);
    }

    void stageMixer (const synthyboy::ParamValues& values) noexcept
    {
        const uint32_t desired = (values.mixerMute & kMixerMask) | ((values.mixerSolo & kMixerMask) << kMixerBits);
        uint64_t previous = mixerState.load();
        while (! mixerState.compare_exchange_weak (previous,
            kMixerPending | (static_cast<uint64_t> (mixerAudible (previous)) << kMixerPairBits) | desired))
        {}
    }

    void publishMixer() noexcept
    {
        uint64_t previous = mixerState.load();
        uint64_t desired;
        do { desired = mixerDesired (previous); }
        while (! mixerState.compare_exchange_weak (previous, (desired << kMixerPairBits) | desired));
        syncAudibleMixer();
    }

    void setMixerBit (int strip, bool solo, bool enabled) noexcept
    {
        if (strip < 0 || strip >= kMixerBits)
            return;
        const uint64_t bit = 1u << (strip + (solo ? kMixerBits : 0));
        uint64_t previous = mixerState.load();
        uint64_t mask;
        do { mask = (previous & kMixerPending) ? bit : (bit << kMixerPairBits) | bit; }
        while (! mixerState.compare_exchange_weak (previous, enabled ? previous | mask : previous & ~mask));
        if ((previous & kMixerPending) == 0)
            syncAudibleMixer();
    }

    // Output stage: the make-up gain of the MPC shell (synthyboy::kMakeupGainDb, applied once in the constructor) and the look-ahead peak limiter behind it (the setting LIMIT, below).
    // Only the audio thread calls process(); prepare() runs with the engine's prepare (effMainsChanged, the host is not processing then).
    synthyboy_mpc::OutputStage outputStage;
    std::atomic<unsigned> soundOffRequests { 0 };
    // The output limiter is a shell setting saved as "mpcOutputLimiter". Its native Master handle reflects the actual stage state.
    // SYNTHYBOY_MPC_OUTPUT_LIMITER forces the stage state for tests (output_stage.h).
    std::atomic<bool> outputLimiter { synthyboy_mpc::kOutputLimiterDefaultOn };
    void applyOutputLimiter() noexcept
    {
        const int forced = synthyboy_mpc::outputLimiterForced();
        outputStage.setLimiter (forced >= 0 ? forced == 1 : outputLimiter.load (std::memory_order_relaxed));
        latencyDirty.store (true, std::memory_order_release);   // the look-ahead is part of the reported latency only while the limiter is on
    }
    void setOutputLimiter (bool on) noexcept
    {
        outputLimiter.store (on, std::memory_order_relaxed);
        applyOutputLimiter();
    }
    std::atomic<float> tierTrimDb { 0.0f };
    float tierGainDbNow() const noexcept
    {
        const bool isLow = synthyboy_mpc::profileInForce().profile == synthyboy_mpc::profileLow();
        const float trim = isLow ? tierTrimDb.load (std::memory_order_relaxed) : 0.0f;
        return synthyboy::kMakeupGainDb + trim;
    }
    void applyTierTrim() noexcept { outputStage.setGainDb (tierGainDbNow()); }
    // The trim of a preset load: staged here, taken at the engine's preset swap (renderAudioBlock), when the old output has faded to silence, so that the new preset's first note does not ride a ramp of the old trim.
    std::atomic<float> stagedGainDb { 0.0f };
    std::atomic<bool> gainStaged { false };
    uint32_t presetSwapsSeen = 0;   // audio thread
    void stageTierTrim() noexcept
    {
        stagedGainDb.store (tierGainDbNow(), std::memory_order_relaxed);
        gainStaged.store (true, std::memory_order_release);
    }
    // The latency the host is told (AEffect::initialDelay): the engine's (Bode's frequency shifter) plus the output limiter's look-ahead while it is on, in samples at the prepared
    // rate. Any thread may mark it stale (the switch, the audio thread when the engine's latency moved); the next dispatcher call that is not effProcessEvents (so never on the
    // audio thread) writes the field and sends audioMasterIOChanged (reportLatency in dispatch).
    std::atomic<bool> latencyDirty { false };
    std::atomic<int> latencyReported { 0 };
    int latencyNow() const noexcept { return (engine ? engine->latencySamples() : 0) + outputStage.latencySamples(); }

    // ---- the life of the instance towards the host ----
    // closing: effClose has begun. From that moment no thread of this instance calls the host (the gate below answers 0 at once), every loop of ours stops at its next look, and nothing new is started.
    // hostKnows: the host has called the dispatcher at least once, so it holds the AEffect pointer: a callback for an effect the host has not registered yet (before VSTPluginMain returned and the host
    // stored the pointer) never happens - the display thread waits for this flag before its first callback and keeps every report due.
    std::atomic<bool> closing { false };
    std::atomic<bool> hostKnows { false };

    /** The callback into the host, behind the two flags: what the display thread (and anyone) calls is `audioMaster (e, opcode, ...)` as before, but while the instance is closing or the host does not know it yet the call
        is not made and answers 0. The identification call of VSTPluginMain (audioMasterVersion) is made on the host's own thread before the pointer is returned: the only one that passes before hostKnows. */
    struct HostGate
    {
        audioMasterCallback raw = nullptr;
        const std::atomic<bool>* closingFlag = nullptr;
        const std::atomic<bool>* knowsFlag = nullptr;
        HostGate& operator= (audioMasterCallback cb) noexcept { raw = cb; return *this; }
        explicit operator bool() const noexcept { return raw != nullptr; }
        VstIntPtr operator() (AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt) const
        {
            if (raw == nullptr)
                return 0;
            if (opcode != audioMasterVersion && (closingFlag->load (std::memory_order_acquire) || ! knowsFlag->load (std::memory_order_acquire)))
                return 0;
            return raw (e, opcode, index, value, ptr, opt);
        }
    };
    HostGate audioMaster { nullptr, &closing, &hostKnows };   // the host's callback (transport queries, automation reports)
    synthyboy::TransportInfo transport { 120.0, 0.0, false };

    // What the overlay thread may ask of this instance: lock free reads of the parameter mirror and of the engine's readout.
    struct OverlayView final : synthyboy_mpc::overlay::IInstanceView
    {
        explicit OverlayView (PluginInstance& owner) : inst (owner) {}
        float param (int tableIndex) const noexcept override { return static_cast<unsigned> (tableIndex) < synthyboy::kMaxParams ? inst.paramMirror[tableIndex].load (std::memory_order_relaxed) : 0.0f; }
        uint64_t stateGeneration() const noexcept override { return inst.stateGeneration.load (std::memory_order_acquire); }
        bool live (synthyboy::LiveValues& out) const noexcept override
        {
            return inst.engine && inst.engine->copyReadout (out) && out.block != 0; // block 0: the engine wrote no values yet
        }
        bool takeClipFlag() noexcept override
        {
            return inst.engine ? inst.engine->takeClipFlag() : false;
        }
        bool fxBudgetStatus (synthyboy::FxBudgetStatus& out) const noexcept override { return inst.engine && inst.engine->fxBudgetStatus (out); }
        void requestMeters() noexcept override { if (inst.engine) inst.engine->requestMeters(); }
        bool nativeMixerCellsAvailable() const noexcept override { return true; }
        void setNativeMixerStereoMeter (int strip, const float* fields) noexcept override
        {
            if (strip < 0 || strip >= nativeui::kMixerStrips || fields == nullptr) return;
            for (int field = 0; field < nativeui::kMixerStereoFields; ++field)
                inst.nativeStereoMeters[field * nativeui::kMixerStrips + strip].store (
                    nativeui::meterValue (fields[field]), std::memory_order_relaxed);
            inst.nativeMetersDue.store (true, std::memory_order_release);
        }
        void setNativeMixerActive (bool active) noexcept override
        {
            if (inst.nativeMixerActive.exchange (active, std::memory_order_relaxed) != active)
                inst.markOverlayReportDue();
        }
        void setNativeEnvEditor (bool active, const nativeui::FxCell* fields) noexcept override { inst.nativeEnvEditor.publish (active ? 1 : 0, fields); }
        void suspendNativeEnvEditor() noexcept override { inst.nativeEnvEditor.suspend(); }
        void setNativeEnvTagCount (int shown) noexcept override
        {
            if (inst.nativeEnvTagCount.load (std::memory_order_relaxed) != shown)
                inst.nativeEnvTagCount.store (shown, std::memory_order_relaxed);
        }
        void setNativeEnvTargetCount (int count) noexcept override
        {
            if (inst.nativeEnvTargetCount.load (std::memory_order_relaxed) != count)
                inst.nativeEnvTargetCount.store (count, std::memory_order_relaxed);
        }
        bool takeNativeEnvField (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeEnvEditor.take (field, expected, value);
        }
        bool nativeLfoControls() const noexcept override { return true; }
        bool nativeLfoShapeEditor() const noexcept override { return true; }
        void setNativeLfoEditor (const nativeui::lfoeditor::State& state) noexcept override { inst.nativeLfoEditor.publish (state); }
        bool takeNativeLfoEditor (const nativeui::lfoeditor::State& state, int field, float& value) noexcept override
        {
            const bool taken = inst.nativeLfoEditor.take (state, field, value);
            if (taken && nativeui::lfoeditor::kFields[field].type == nativeui::lfoeditor::kAction)
                inst.nativeLfoEditorAcks[field] = true;
            return taken;
        }
        bool nativeLfoShapeDetails() const noexcept override { return true; }
        void setNativeLfoDetail (const nativeui::lfodetail::State& state) noexcept override { inst.nativeLfoDetail.publish (state); }
        bool takeNativeLfoDetail (const nativeui::lfodetail::State& state, int field, float& value) noexcept override
        {
            namespace n = nativeui::lfodetail;
            const bool taken = inst.nativeLfoDetail.take (state, field, value);
            if (taken && field != n::Target && field != n::Amount)
                inst.nativeLfoDetailAcks[field] = true;
            return taken;
        }
        bool nativeLfoPick() const noexcept override { return true; }
        void setNativeLfoPick (const nativeui::lfopick::State& state) noexcept override { inst.nativeLfoPick.publish (state); }
        bool takeNativeLfoPick (const nativeui::lfopick::State& state, int field, float& value) noexcept override
        {
            const bool taken = inst.nativeLfoPick.take (state, field, value);
            if (taken)
                inst.nativeLfoPickAcks[field] = true;
            return taken;
        }
        bool nativePlayEnvLfoControls() const noexcept override { return true; }
        uint64_t nativePlayEnvLfoRevision() const noexcept override { return inst.playEnvLfoRevision.load (std::memory_order_acquire); }
        void setNativePlayEnvLfo (const nativeui::playenvlfo::State& state) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            if (state.context.view != nativeui::playenvlfo::Hidden && (state.context.preset != stateGeneration() || state.context.selection != nativePlayEnvLfoRevision()))
                return;
            inst.nativePlayEnvLfo.publish (state);
        }
        void suspendNativePlayEnvLfo() noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            inst.nativePlayEnvLfo.suspend();
        }
        bool takeNativePlayEnvLfo (const nativeui::playenvlfo::State& state, int field, float& value) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            return inst.nativePlayEnvLfo.take (state, field, value);
        }
        /** The list panel covers the page's left marker, and the page then leaves its tab and withdraws its state. The list of an LFO field (choiceItems, and the check before a row is applied)
            and the write of the chosen row need that state: a withdrawal that comes while a list is open or was just requested is held (nativeLfoPoll withdraws it after the list closed). */
        void setNativeLfoState (const nativeui::lfo::ViewState& state) noexcept override
        {
            if (state.layout == 0 && inst.choiceListHeld())
            {
                inst.nativeLfoRetireDue.store (true, std::memory_order_release);
                return;
            }
            inst.nativeLfoRetireDue.store (false, std::memory_order_release);
            inst.nativeLfo.publish (state);
        }
        bool takeNativeLfo (const nativeui::lfo::ViewState& wanted, int field, float& value) noexcept override
        {
            return inst.nativeLfo.take (wanted, field, value);
        }
        // The overlay thread publishes the FX banks; prepareFxPresentation() (program / chunk restore) publishes them from another thread: one writer at a time.
        void setNativeFxCells (int layout, const nativeui::FxCell* cells) noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxCells.publish (layout, cells, ! inst.fxPublishReadOnly);
        }
        bool takeNativeFxCell (int slot, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeFxCells.take (slot, expected, value);
        }
        void setNativeFxChoices (const nativeui::ChoiceSlot* choices, int count) noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxChoices.publish (choices, count, ! inst.fxPublishReadOnly);
        }
        bool takeNativeFxChoice (int index, const nativeui::ChoiceSlot& expected, float& value) noexcept override
        {
            return inst.nativeFxChoices.take (index, expected, value);
        }
        void setNativeFxHeader (const nativeui::fxheader::State& state) noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxHeader.publish (state, inst.stateGeneration.load (std::memory_order_acquire), ! inst.fxPublishReadOnly);
        }
        bool takeNativeFxHeader (int field, const nativeui::fxheader::State& state, float& value) noexcept override
        {
            return inst.nativeFxHeader.take (field, state, value);
        }
        void setNativeFxChain (const nativeui::fxchain::State& state) noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxChain.publish (state, inst.stateGeneration.load (std::memory_order_acquire), ! inst.fxPublishReadOnly);
        }
        bool takeNativeFxChain (int field, const nativeui::fxchain::State& state, float& value) noexcept override
        {
            return inst.nativeFxChain.take (field, state, value);
        }
        void setNativeFxCpu (uint32_t bits) noexcept override
        {
            inst.nativeFxCpu.publish (bits);
        }
        void setNativeOscWaveViewShown (bool shown) noexcept override
        {
            inst.nativeOscWaveViewShown.store (shown, std::memory_order_release);
        }
        void setNativeFxBands (const nativeui::fxbands::State& state) noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxBands.publish (state, inst.stateGeneration.load (std::memory_order_acquire), ! inst.fxPublishReadOnly);
        }
        bool takeNativeFxBands (int handle, const nativeui::fxbands::State& state, float& value) noexcept override
        {
            return inst.nativeFxBands.take (handle, state, value);
        }
        /** The FX tab was left (page-load pattern rule 6): every FX bank keeps its display values and labels readable, nothing is written until the next publish. */
        void suspendNativeFx() noexcept override
        {
            std::lock_guard<std::recursive_mutex> guard (inst.fxPresentationMutex);
            inst.nativeFxCells.suspend();
            inst.nativeFxChoices.suspend();
            inst.nativeFxHeader.suspend();
            inst.nativeFxChain.suspend();
            inst.nativeFxBands.suspend();
        }
        void setNativeFilterControls (int view, const nativeui::FxCell* cells, const float* fields, const int* indicators) noexcept override
        {
            if (view == 0 && inst.choiceListHeld())
            {
                inst.nativeFilterRetireDue.store (true, std::memory_order_release);
                return;
            }
            inst.nativeFilterRetireDue.store (false, std::memory_order_release);
            for (int i = 0; i < nativeui::kFilterCurveStateValues; ++i)
                inst.nativeFilterCurve[i].store (fields != nullptr ? fields[i] : 0.0f, std::memory_order_relaxed);
            for (int i = 0; i < nativeui::kFilterIndicators; ++i)
                inst.nativeFilterIndicators[i].store (indicators != nullptr ? indicators[i] : 0, std::memory_order_relaxed);
            inst.nativeFilter.publish (view, cells);
        }
        bool takeNativeFilterSlot (int slot, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeFilter.take (slot, expected, value);
        }
        bool nativePzToolbarSupported() const noexcept override { return true; }
        void setNativePzToolbar (int filter, int availability) noexcept override
        {
            const auto preset = inst.stateGeneration.load (std::memory_order_acquire);
            if (preset != inst.nativePzToolbarPreset.load (std::memory_order_relaxed))
                inst.nativePzActions.invalidate();
            nativeui::FxCell bindings[nativeui::kPzActionSlots] {};
            if (filter >= 1 && filter <= 2)
                for (int action = nativeui::pz::Back; action <= nativeui::pz::Apply; ++action)
                    bindings[2 * (action - 1) + filter - 1] = {filter, action, nativeui::kFxToggle};
            inst.nativePzActions.publish (filter, bindings);
            inst.nativePzToolbarPreset.store (preset, std::memory_order_release);
            inst.nativePzPresentation.store (filter | (availability << 2), std::memory_order_release);
        }
        bool takeNativePzAction (int filter, int& action) noexcept override
        {
            if (inst.nativePzToolbarPreset.load (std::memory_order_acquire) != inst.stateGeneration.load (std::memory_order_acquire))
                return false;
            for (int command = nativeui::pz::Back; command <= nativeui::pz::Apply; ++command)
            {
                const int slot = 2 * (command - 1) + filter - 1;
                float value;
                if (inst.nativePzActions.take (slot, {filter, command, nativeui::kFxToggle}, value))
                {
                    inst.nativePzAcks[slot] = true;
                    action = command;
                    return true;
                }
            }
            return false;
        }
        void setNativeOscState (const nativeui::osc::ViewState& state) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            if (state.source != 0 && state.preset != stateGeneration())
                return;
            inst.nativeOsc.publish (state);
        }
        bool takeNativeOsc (const nativeui::osc::ViewState& state, int field, int& choice) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            return inst.nativeOsc.take (state, field, choice);
        }
        bool nativeOscSettingsSupported() const noexcept override { return true; }
        void setNativeOscSettings (int source, int view, const nativeui::FxCell* fields) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            inst.nativeOscSettings.publish (source, view, fields);
        }
        bool takeNativeOscSetting (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            if (! inst.nativeOscSettings.take (field, expected, value))
                return false;
            if (nativeui::osc::settingsAction (expected.kind))
                inst.nativeOscSettingAcks[field] = true;
            return true;
        }
        void setNativeOscAbcState (int warpMask, const char* label) override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            inst.publishOscAbcState (warpMask, label);
        }
        bool nativeOscDetailSupported() const noexcept override { return true; }
        void setNativeOscDetail (const nativeui::oscdetail::State& state) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            if (state.frame != nativeui::oscdetail::Hidden && state.preset != stateGeneration())
                return;
            inst.nativeOscDetail.publish (state);
        }
        void setNativeOscDetailMenu (int menu) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            inst.nativeOscDetail.setMenu (menu);
        }
        bool takeNativeOscDetail (const nativeui::oscdetail::State& state, int field, float& value) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            if (! inst.nativeOscDetail.take (state, field, value))
                return false;
            if (field >= nativeui::oscdetail::kCells || state.fields[field].kind == nativeui::oscdetail::Action)
                inst.nativeOscDetailAcks[field] = true;
            return true;
        }
        void suspendNativeOsc() noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            inst.nativeOsc.suspend();
            inst.nativeOscSettings.suspend();
            inst.nativeOscDetail.suspend();
            inst.oscSnapInput.bind (-1);
        }
        void suspendNativeOscRoot (const nativeui::osc::ViewState& view, nativeui::osc::SettingsView settingsView,
                                   const nativeui::FxCell* settingsFields, int warpMask, const char* sourceLabel,
                                   const nativeui::oscdetail::State& detail) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.oscPresentationMutex);
            if (view.preset != stateGeneration())
                return;
            const bool sourceChanged = inst.nativeOscSettings.source() != view.source;
            inst.nativeOsc.publish (view, false);
            inst.nativeOscSettings.publish (view.source, settingsView, settingsFields, false);
            if (settingsView >= nativeui::osc::SettingsWavetable || settingsView == nativeui::osc::SettingsNoiseSample)
                inst.publishOscAbcState (warpMask, sourceLabel);
            inst.nativeOscDetail.publish (detail, false);
            if (sourceChanged)
            {
                inst.preparedOscTabDue.store (true, std::memory_order_release);
                inst.preparedOscSettingsDue.store (true, std::memory_order_release);
                inst.preparedOscDetailDue.store (true, std::memory_order_release);
            }
        }
        void setNativeMasterView (nativeui::master::View view) noexcept override
        {
            publishMasterView (view, view);
        }
        void leaveNativeMasterView (nativeui::master::View returnPanel) noexcept override
        {
            // The host owns tab visibility. Keep its next panel ready while disarming hidden inputs.
            publishMasterView (nativeui::master::Hidden, returnPanel);
        }
        void publishMasterView (nativeui::master::View view, nativeui::master::View skinPanel) noexcept
        {
            const auto preset = inst.stateGeneration.load (std::memory_order_acquire);
            if (view != nativeui::master::Tuning || preset != inst.nativeMasterViewPreset.load (std::memory_order_relaxed))
                inst.scaleInput.store (ScaleInputHidden);
            if (view == nativeui::master::Tuning)
            {
                int hidden = ScaleInputHidden;
                inst.scaleInput.compare_exchange_strong (hidden, ScaleInputOff);
            }
            inst.nativeMasterViewPreset.store (preset, std::memory_order_release);
            inst.nativeMasterSkinPanel.store (skinPanel, std::memory_order_relaxed);
            inst.nativeMasterView.store (view, std::memory_order_relaxed);
            if (view != nativeui::master::Main)
                inst.nativeMasterClearPending.store (false, std::memory_order_relaxed);
        }
        bool masterScaleInputActive() const noexcept override { return inst.scaleInput.load() >= ScaleInputArmed; }
        int takeMasterScaleRoot() noexcept override
        {
            int root = inst.scaleInput.load();
            if (root >= 0 && inst.nativeMasterViewPreset.load() == inst.stateGeneration.load()
                && inst.scaleInput.compare_exchange_strong (root, ScaleInputArmed))
                return root;
            return -1;
        }
        bool takeNativeMasterClipClear() noexcept override
        {
            return inst.nativeMasterClearPending.exchange (false, std::memory_order_relaxed);
        }
        void setNativeMasterOutput (const nativeui::master::OutputReadout& state) noexcept override
        {
            namespace m = nativeui::master;
            auto* const value = inst.nativeMasterValues;
            const int polyphony = std::clamp (state.polyphony, 1, m::kVoiceCountLimit);
            const int voices = std::clamp (state.activeVoices, 0, m::kVoiceCountLimit);
            inst.nativeMasterPolyphony.store (polyphony, std::memory_order_relaxed);
            value[m::PeakL].store (nativeui::meterValue (state.peakL), std::memory_order_relaxed);
            value[m::PeakR].store (nativeui::meterValue (state.peakR), std::memory_order_relaxed);
            value[m::HoldL].store (nativeui::meterValue (state.holdL), std::memory_order_relaxed);
            value[m::HoldR].store (nativeui::meterValue (state.holdR), std::memory_order_relaxed);
            value[m::VoiceRatio].store (nativeui::meterValue (static_cast<float> (voices) / polyphony), std::memory_order_relaxed);
            value[m::VoiceCount].store (static_cast<float> (voices) / m::kVoiceCountLimit, std::memory_order_relaxed);
            value[m::Clip].store (state.clipped ? 1.0f : 0.0f, std::memory_order_relaxed);
        }
        bool nativeMacroTargetsSupported() const noexcept override { return true; }
        void publishNativeMacroTargets (bool visible) noexcept override
        {
            const auto preset = stateGeneration();
            if (inst.nativeMacroTargetPreset.load (std::memory_order_relaxed) != preset)
                inst.nativeMacroTargets.invalidate();
            nativeui::FxCell cells[nativeui::kMacroTargetCount];
            for (int i = 0; i < nativeui::kMacroTargetCount; ++i)
                cells[i] = { i, i, nativeui::kFxDial };
            inst.nativeMacroTargets.publish (visible ? 1 : 0, cells);
            inst.nativeMacroTargetPreset.store (preset, std::memory_order_release);
        }
        int takeNativeMacroTarget() noexcept override
        {
            if (inst.nativeMacroTargetPreset.load (std::memory_order_acquire) != stateGeneration())
                return -1;
            for (int i = 0; i < nativeui::kMacroTargetCount; ++i)
            {
                float value;
                if (inst.nativeMacroTargets.take (i, { i, i, nativeui::kFxDial }, value))
                {
                    inst.nativeMacroTargetAck = i;
                    return i;
                }
            }
            return -1;
        }
        bool nativeModTargetsSupported() const noexcept override { return true; }
        void publishNativeModTargets (const nativeui::targets::State& state) noexcept override
        {
            inst.nativeModTargets.publish (state);
        }
        void hideNativeModTargets (const void* presenter) noexcept override { inst.nativeModTargets.hide (presenter); }
        bool takeNativeModTarget (const nativeui::targets::State& state, int slot, float& value) noexcept override
        {
            if (! inst.nativeModTargets.take (state, slot, value))
                return false;
            inst.nativeModTargetAcks[slot] = true;
            if (slot == nativeui::targets::Page && value < 0.5f)
                inst.nativeModTargetAcks[nativeui::targets::kPrevPage] = true;   // the Previous handle was pressed: its value returns to 0
            return true;
        }
        void setNativeModMatrix (int view, const nativeui::FxCell* fields, const int* rows) noexcept override
        {
            for (int row = 0; row < nativeui::mod::kRows; ++row)
                inst.nativeModRows[row].store (rows != nullptr ? rows[row] : 0, std::memory_order_relaxed);
            inst.nativeMod.publish (view, fields);
        }
        bool takeNativeModField (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeMod.take (field, expected, value);
        }
        void suspendNativeMod() noexcept override
        {
            inst.nativeMod.suspend();
            inst.nativeModNavigation.suspend();
            inst.nativeModDetailNavigation.suspend();
            inst.nativeMod.renewInputRevisions();
            inst.nativeModNavigation.renewInputRevisions();
            inst.nativeModDetailNavigation.renewInputRevisions();
        }
        void setNativeModLive (const bool* on) noexcept override
        {
            for (int row = 0; row < nativeui::mod::kRows; ++row)
                inst.nativeModLive[row].store (on != nullptr && on[row] ? 1 : 0, std::memory_order_relaxed);
        }
        void setNativeModNavigation (int mode, int source, int destination, const nativeui::FxCell* fields) noexcept override
        {
            inst.nativeModSourceGroup.store (source, std::memory_order_relaxed);
            inst.nativeModDestinationGroup.store (destination, std::memory_order_relaxed);
            inst.nativeModNavigation.publish (mode, fields);
        }
        bool takeNativeModNavigation (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeModNavigation.take (field, expected, value);
        }
        void setNativeModDetailNavigation (const nativeui::FxCell* fields) noexcept override
        {
            inst.nativeModDetailNavigation.publish (fields != nullptr ? 1 : 0, fields);
        }
        bool takeNativeModDetailNavigation (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeModDetailNavigation.take (field, expected, value);
        }
        void setNativeModBoard (int gate, const nativeui::FxCell* fields) noexcept override
        {
            const std::lock_guard<std::mutex> owner (inst.choiceListMutex);
            if (inst.choiceListOpen.load (std::memory_order_relaxed))
                return;   // a native choice list owns the cells (choiceListPoll); the page publishes again after it closed
            const auto preset = stateGeneration();
            const bool newPreset = inst.nativeModBoardPreset.load (std::memory_order_relaxed) != preset;
            if (gate == 0 && inst.nativeModBoard.layout() == 0 && ! newPreset)
                return;
            if (newPreset)
                inst.nativeModBoard.invalidate();
            const bool layoutChanged = inst.nativeModBoard.layout() != gate;
            inst.nativeModBoard.publish (gate, fields);
            inst.nativeModBoardPreset.store (preset, std::memory_order_release);
            inst.nativeModBoardDue.store (true, std::memory_order_release);
            if (layoutChanged)
                inst.displayWake.wake();
        }
        bool takeNativeModBoard (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            const std::lock_guard<std::mutex> owner (inst.choiceListMutex);
            return ! inst.choiceListOpen.load (std::memory_order_relaxed)
                && inst.nativeModBoardPreset.load (std::memory_order_acquire) == stateGeneration()
                && inst.nativeModBoard.take (field, expected, value);
        }
        void setNativeText (int line, const char* text) noexcept override { inst.nativeText.set (line, text); }
        void setNativeMacroText (int line, const char* text) noexcept override { inst.nativeMacroText.set (line, text); }
        void setNativeMacroSubpage (bool open) noexcept override { inst.nativeMacroSubpage.store (open ? 1.0f : 0.0f, std::memory_order_relaxed); }
        void setNativeTextEntry (int context, const char* title, const char* text) noexcept override
        {
            inst.nativeTextEntryContext.store (context, std::memory_order_relaxed);
            inst.nativeTextEntryLines.set (0, context != 0 ? title : "");
            inst.nativeTextEntryLines.set (1, context != 0 ? text : "");
        }
        int takeNativeTextKey() noexcept override { return inst.nativeTextKeys.take(); }
        int takePlayListRequest() noexcept override { return inst.playListPort.take (nativeui::choicelist::ChoiceList::PlayNone); }
        bool nativeChoiceListOpen() const noexcept override { return inst.choiceListOpen.load (std::memory_order_acquire); }
        /** The choice list lines of the overlay status file: read them after one tap (the writes seen, the request taken, what choiceItems said, why the list closed, the LFO page state). */
        void diagnostics (std::string& out) const override
        {
            const char* const* const reasons = synthyboy_mpc::listcontainer::kReasonNames;
            char title[sizeof inst.choiceDiagTitle];
            {
                const std::lock_guard<std::mutex> diag (inst.choiceDiagMutex);
                std::memcpy (title, inst.choiceDiagTitle, sizeof title);
            }
            title[sizeof title - 1] = '\0';
            const int items = inst.choiceDiagItems.load (std::memory_order_acquire);
            const int reason = std::clamp (inst.choiceDiagCloseReason.load (std::memory_order_acquire), 0, 6);
            char line[512];
            std::snprintf (line, sizeof line,
                           "choice_list_requests: %lu\nchoice_list_last_write: slot %d\nchoice_list_taken: %lu\nchoice_list_last_request: slot %d handle %d\n"
                           "choice_list_last_items: %s count %d title %s\nchoice_list_last_close_reason: %s\nchoice_list_open: %d\nlfo_publication: %llx\n",
                           inst.choiceDiagWrites.load (std::memory_order_relaxed), inst.choiceDiagWriteSlot.load (std::memory_order_relaxed),
                           inst.choiceDiagTaken.load (std::memory_order_relaxed), inst.choiceDiagSlot.load (std::memory_order_relaxed), inst.choiceDiagHandle.load (std::memory_order_relaxed),
                           items < 0 ? "never" : items != 0 ? "true" : "false", inst.choiceDiagCount.load (std::memory_order_relaxed), title,
                           reasons[reason], inst.choiceListOpen.load (std::memory_order_acquire) ? 1 : 0,
                           static_cast<unsigned long long> (inst.nativeLfo.publication()));
            out += line;
            std::snprintf (line, sizeof line, "list: %s\nlist_opened_ms: %lld\nlist_closed_ms: %lld\n",
                           inst.listUp.load (std::memory_order_acquire) ? "open" : "closed",
                           inst.listOpenedMs.load (std::memory_order_acquire), inst.listClosedMs.load (std::memory_order_acquire));
            out += line;
            const auto label = std::atomic_load (&inst.nativeOscSourceLabel);
            inst.oscSourceLabelNotice.describe (out, "osc_source_label", label ? label->c_str() : "");
            const auto playName = std::atomic_load (&inst.nativePlayOscSourceName);
            inst.playOscLabel.describe (out, "play_osc_source_label", playName ? playName->c_str() : "");
        }
        bool nativeScreenListOpen() const noexcept override
        {
            return (! inst.choiceListOpen.load (std::memory_order_acquire) && inst.nativeModBoard.layout() == 2)
                || inst.screenListRequested.load (std::memory_order_acquire)
                || (inst.choiceListKeepsEditor.load (std::memory_order_acquire) && inst.choiceListHeld());
        }
        bool nativeScreenListRequested() const noexcept override { return inst.screenListRequested.load (std::memory_order_acquire); }
        void clearNativeScreenListRequested() noexcept override { inst.screenListRequested.store (false, std::memory_order_release); }
        void nativeScreenShown (int view) noexcept override
        {
            inst.nativeScreen.store (view, std::memory_order_release);
            inst.nativeOverlayReporting.store (true, std::memory_order_release);
        }
        void clearNativeTextKeys() noexcept override { inst.nativeTextKeys.clear(); }
        void setNativeListText (const nativeui::nativetext::ListPage* page) noexcept override
        {
            const std::lock_guard<std::mutex> owner (inst.choiceListMutex);
            if (inst.choiceListOpen.load (std::memory_order_relaxed))
                return;   // a native choice list owns the names
            if (page != nullptr)
                inst.nativeListText.set (*page);
            else
                inst.nativeListText.clear();
            inst.nativeModBoardDue.store (true, std::memory_order_release);
        }
        void setNativeListState (const nativeui::liststate::State& state) noexcept override
        {
            const std::lock_guard<std::mutex> owner (inst.choiceListMutex);
            if (inst.choiceListOpen.load (std::memory_order_relaxed))
                return;   // a native choice list owns the flags (ChoiceList::publishSession)
            inst.publishListState (state);
        }
        void setNativeNoteMask (bool shown, const nativeui::FxCell* fields) noexcept override
        {
            const auto preset = stateGeneration();
            const bool newPreset = inst.nativeNoteMaskPreset.load (std::memory_order_relaxed) != preset;
            if (! shown && inst.nativeNoteMask.layout() == 0 && ! newPreset)
                return;
            if (newPreset)
                inst.nativeNoteMask.invalidate();
            inst.nativeNoteMask.publish (shown ? 1 : 0, fields);
            inst.nativeNoteMaskPreset.store (preset, std::memory_order_release);
            inst.nativeNoteMaskDue.store (true, std::memory_order_release);
        }
        void bindOscSnapInput (int target) noexcept override { inst.oscSnapInput.bind (target); }
        void armOscSnapInput (int target, bool armed) noexcept override { inst.oscSnapInput.arm (target, armed); }
        uint16_t takeOscSnapInput (int target) noexcept override { return inst.oscSnapInput.take (target); }
        bool takeNativeNoteMask (int field, const nativeui::FxCell& expected, float& value) noexcept override
        {
            return inst.nativeNoteMaskPreset.load (std::memory_order_acquire) == stateGeneration()
                && inst.nativeNoteMask.take (field, expected, value);
        }
        bool nativeVoiceSequenceControls() const noexcept override { return true; }
        void setNativeVoiceState (const nativeui::voice::ViewState& state) noexcept override { inst.nativeVoice.publish (state); }
        bool takeNativeVoice (const nativeui::voice::ViewState& state, int field, float& value) noexcept override
        {
            return inst.nativeVoice.take (state, field, value);
        }
        double bpm() const noexcept override { return inst.overlayBpm.load (std::memory_order_relaxed); }
        bool tablesLoading() const noexcept override { return (inst.engine && inst.engine->contentPending()) || inst.wtLoading.load (std::memory_order_relaxed); }   // a built-in table in the making, or a wavetable file the display thread is loading
        bool nativePlayOscControls() const noexcept override { return true; }
        uint64_t playOscSelectionRevision() const noexcept override { return inst.playOscSelectionRev.load (std::memory_order_acquire); }
        void setNativePlayOsc (const nativeui::playoscui::State& state, const char* sourceName) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            if (state.source != 0 && (state.preset != stateGeneration() || state.selection != playOscSelectionRevision()))
                return;
            inst.nativePlayOsc.publish (state);
            if (state.source == 0)
                return;   // Hidden controls have no new caption to publish.
            const auto old = std::atomic_load (&inst.nativePlayOscSourceName);
            if ((old == nullptr || *old != sourceName) && (old != nullptr || sourceName[0] != '\0'))
            {
                std::atomic_store (&inst.nativePlayOscSourceName, sourceName[0] != '\0'
                                   ? std::make_shared<const std::string> (sourceName) : std::shared_ptr<const std::string> {});
                inst.playOscLabel.note();
            }
        }
        void suspendNativePlayOsc() noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            inst.nativePlayOsc.suspend();
        }
        bool takeNativePlayOsc (const nativeui::playoscui::State& state, int field, float& value) noexcept override
        {
            std::lock_guard<std::mutex> guard (inst.playPresentationMutex);
            return inst.nativePlayOsc.take (state, field, value);
        }
        int playSelection (int group) const noexcept override { return group >= 0 && group < synthyboy_mpc::play::kGroups ? inst.playSel[group].load (std::memory_order_relaxed) : 1; }
        void setQGroup (const int* targets, int n) noexcept override { inst.qBank.setGroup (targets, n); }
        uint64_t qBindingRevision() const noexcept override { return inst.qBindingState.load (std::memory_order_acquire); }
        void finishQBindingUpdate (uint64_t revision) noexcept override
        {
            if ((revision & kQRestoreCountMask) != 0)
                return;
            auto ready = inst.qReadyRevision.load (std::memory_order_relaxed);
            while (ready != revision && revision == qBindingRevision()
                   && ! inst.qReadyRevision.compare_exchange_weak (ready, revision, std::memory_order_release, std::memory_order_relaxed))
            {}
        }
        void writeParam (int tableIndex, float normalised) noexcept override { inst.uiWrite (tableIndex, normalised); }
        void beginParamEdit (int tableIndex) noexcept override { inst.uiBeginEdit (tableIndex); }
        void endParamEdit (int tableIndex) noexcept override { inst.uiEndEdit (tableIndex); }
        int lastPlayed (int which) const noexcept override { return which == 1 ? inst.lastNoteOnKey.load (std::memory_order_relaxed) : (which == 0 ? inst.lastNoteOnVelocity.load (std::memory_order_relaxed) : -1); }
        int tabView (int what) const noexcept override { return what >= 0 && what < synthyboy_mpc::tabview::kFields ? inst.tabViewState[what].load (std::memory_order_relaxed) : 0; }
        void setTabView (int what, int value) noexcept override
        {
            if (what < 0 || what >= synthyboy_mpc::tabview::kFields)
                return;
            const int next = std::clamp (value, 0, synthyboy_mpc::tabview::kMax[what]);
            if (inst.tabViewState[what].exchange (next, std::memory_order_relaxed) != next && what == kTabViewRnd)
                inst.playEnvLfoRevision.fetch_add (1, std::memory_order_release);
        }
        void setPlaySelection (int group, int instance) noexcept override { if (group >= 0 && group < synthyboy_mpc::play::kGroups) inst.playSetSelector (group, instance); }
        int playLastSelector() const noexcept override { return inst.playLastSel.load (std::memory_order_relaxed); }
        void setUiFullOpen (bool open) noexcept override
        {
            if (inst.uiFullOpen.exchange (open, std::memory_order_relaxed) != open)
                inst.markOverlayReportDue();   // the display thread reports the frame at once
        }
        void requestExternalCatalog(int track,const std::string& target) override {inst.externalMatrix.request(track,target);inst.displayWake.wake();}
        std::shared_ptr<const synthyboy_mpc::BridgeCatalog> externalCatalog() const override {return inst.externalMatrix.catalog();}
        void setExternalTarget(const synthyboy::ContentExternalTarget& target,unsigned project) override
        {inst.externalMatrix.edit({target,project,inst.stateGeneration.load(std::memory_order_acquire)});inst.displayWake.wake();}
        bool modSlotResetPending (int slot) const override
        { return inst.externalMatrix.resetPending(slot,stateGeneration()); }
        void resetModSlotContent (int slot) override
        {
            synthyboy::ContentExternalTarget empty;
            empty.slot = slot;
            inst.externalMatrix.edit({empty,0,stateGeneration(),true});
            inst.displayWake.wake();
        }
        synthyboy::ContentExternalTarget externalTarget (int slot) const override
        {
            return inst.externalMatrix.pendingTarget(slot,stateGeneration(),[&] { return IInstanceView::externalTarget(slot); });
        }
        bool externalModActive (int slot) const noexcept override { return inst.externalMatrix.modActive (slot); }
        bool externalArmed(int slot) const noexcept override {return !inst.externalMatrix.slotPending(slot,stateGeneration())&&inst.externalMatrix.armed(slot);}
        synthyboy_mpc::ExternalBlock externalBlocked(int slot) const noexcept override {return inst.externalMatrix.blocked(slot);}
        uint64_t requestClipShape() override {return inst.clipShapeImport.request();}
        uint64_t previewClipWrite(std::vector<synthyboy::ContentClipNote> notes) override {return inst.clipShapeImport.preview(std::move(notes));}
        uint64_t confirmClipWrite(uint64_t ticket) override {return inst.clipShapeImport.write(ticket);}
        void cancelClipPreview() override {inst.clipShapeImport.cancelPreview();}
        std::shared_ptr<const synthyboy_mpc::ClipShapeResult> clipShapeResult() override {return inst.clipShapeImport.result();}
        std::shared_ptr<const synthyboy::StateContent> content() const override { const auto p = std::atomic_load (&inst.overlayContent); return p ? p->state : nullptr; }
        synthyboy_mpc::overlay::OscContentSnapshot oscContent() const override
        {
            const auto p = std::atomic_load (&inst.overlayContent);
            return p ? *p : synthyboy_mpc::overlay::OscContentSnapshot {};
        }
        const synthyboy::IContentStore* contentStore() const noexcept override { return inst.contentStore.get(); }
        void contentRoots (std::vector<ContentRoot>& out) const override { inst.contentRootsOf (out); }
        void requestContent (int osc, int kind, const std::string& path) override { inst.requestContentLoad (osc, kind, path); }
        int contentLoad (std::string* message) const override { return inst.contentLoadState (message); }
        void wavetableSources (synthyboy::CatalogueSources& out) const override { inst.wavetableSourcesOf (out); }
        void requestWavetable (int osc, const synthyboy::ContentFileRef& ref) override { inst.requestWavetableLoad (osc, ref); }
        void cancelWavetable (int osc) override { inst.cancelWavetableLoad (osc); }
        int takeWavetableSteps (int osc) noexcept override { return osc >= 1 && osc <= 4 ? inst.wtStepMail[osc - 1].exchange (0, std::memory_order_relaxed) : 0; }
        void setLfoShape (int lfo, const synthyboy::ContentLfoShape& shape, bool final = true) override { inst.requestLfoShape (lfo, shape, final); }
        void setScalarCurve (int which, const std::vector<synthyboy::ContentPoint>& points, bool final = true) override { inst.requestScalarCurve (which, points, final); }
        void setFilterCurve (int filter, const std::vector<synthyboy::ContentFilterCurvePoint>& points, uint64_t generation, bool final = true) override
        {
            if (filter >= 1 && filter <= 2 && final)
                inst.filterCurveFinalDue[filter - 1].store (true, std::memory_order_release);
            inst.filterCurveEdits.post (filter, points, generation);
        }
        void setMacroName (int macro, const std::string& name, uint64_t generation) override
        {
            inst.macroNameQueue.post (macro, name, generation);
        }
        bool outputLimiter (bool& on) const noexcept override
        {
            on = inst.outputStage.limiter();   // what the stage runs (the setting, or the state the environment forces)
            return true;
        }
        void setOutputLimiter (bool on) noexcept override
        {
            inst.setOutputLimiter (on);
        }
        bool padPressure (bool& on, float& percent) const noexcept override
        {
            on = inst.padPressure.load (std::memory_order_relaxed);
            percent = inst.padPressureAmount.load (std::memory_order_relaxed);
            return true;
        }
        void setPadPressure (bool on, float percent) noexcept override
        {
            inst.padPressure.store (on, std::memory_order_relaxed);
            inst.padPressureAmount.store (std::min (std::max (percent, 0.0f), 100.0f), std::memory_order_relaxed);
            inst.updateEnginePadPressure();
        }
        unsigned missingContent() const noexcept override { return inst.engine != nullptr ? inst.engine->missingContent() : 0u; }
        void voiceStatus (std::string& out) const override
        {
            synthyboy::VoiceStats s;
            if (inst.engine == nullptr || ! inst.engine->voiceStats (s))
                return;
            char b[480];
            std::snprintf (b, sizeof b, "voices_active: %d\nvoices_released: %d\nvoices_sustaining: %d\nheld_keys: %d\nheld_lowest: %d\nheld_highest: %d\norphan_voices: %d\nnote_ons: %u\nnote_offs: %u\nnote_offs_unmatched: %u\nvoices_stolen: %u\nsustain_pedal: %d\nsound_off_requests: %u\nmissing_content: %u\n",
                           s.active, s.released, s.sustaining, s.heldKeys, s.lowestHeld, s.highestHeld, s.orphans, s.noteOns, s.noteOffs, s.unmatchedNoteOffs, s.stolen, s.sustainPedal ? 1 : 0,
                           inst.soundOffRequests.load (std::memory_order_relaxed), inst.engine->missingContent());
            out += b;
        }
        void setQVirtual (int id, float normalised) noexcept override { inst.qBank.setVirtual (id, normalised); }
        bool takeQVirtual (int id, float& normalised) noexcept override { return inst.qBindingsReady() && inst.qBank.takeVirtual (id, normalised); }
        unsigned long qWriteCount() const noexcept override { return inst.qBank.writeCount(); }
        void qStatus (std::string& out) const override { inst.qBank.describe (out); }
        double sampleRate() const noexcept override { return inst.overlayRate.load (std::memory_order_relaxed); }
        void requestOverlayReport() noexcept override
        {
            inst.markOverlayReportDue();
        }
        PluginInstance& inst;
    };
