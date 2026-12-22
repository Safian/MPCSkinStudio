// SynthyBoy - MPC VST2 shell: the overlay instance parameter, start and stop of the overlay and the display thread, construction, program load jobs, destruction.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp, included inside struct PluginInstance.
    // The display-only parameter "Overlay Instance" (the last parameter of the list; not automatable, not in the chunk): the skin shows it as a film strip colour, so the overlay knows
    // WHICH instance's page is on screen (overlay/instance_slots.h). The value is the frame of this instance's slot / 32; the host reads it with getParameter and redraws the picture
    // when the display thread reports it (audioMasterAutomate): once after creation, when the value changes and whenever the overlay thread asks (requestOverlayReport).
    std::atomic<int> overlaySlot { -1 };                       // the slot the overlay service gave this instance (-1: none, the instance never shows the overlay)
    AEffect* hostEffect = nullptr;                             // the AEffect the host holds for this instance (set once at creation; the developer parameter dump reads the host numbers through it)
    std::atomic<float> reservedValue { 0.0f };   // what getParameter says for "Reserved"
    std::atomic<float> overlayValue { synthyboy_mpc::overlay::instanceParamValue (-1) };   // what getParameter says: the frame of the slot
    std::atomic<bool> uiFullOpen { false };                    // a overlay full screen page is open for this instance: the frame the skin hides the host widgets of the Play page at
    std::atomic<bool> overlayReportDue { false };              // set by any thread; the display thread makes the host call
    /** The display thread's wake-up (kit/display_thread.h): a publish from any thread, the audio thread included (one atomic exchange and at most one write () to a pipe), makes the next tick run within kMinTickGap
        instead of at the end of the 100 ms idle period. The thread of liveLoop uses it as its signal. */
    mpckit::WakeSignal displayWake;
    void markOverlayReportDue() noexcept
    {
        overlayReportDue.store (true, std::memory_order_release);
        displayWake.wake();
    }

    /** The value for the real slot. Display thread and startOverlay. */
    float overlayWantedValue()
    {
        const bool hideHostCells = uiFullOpen.load (std::memory_order_relaxed) && ! nativeMixerActive.load (std::memory_order_relaxed);
        const float real = hideHostCells ? synthyboy_mpc::overlay::fullScreenParamValue() : synthyboy_mpc::overlay::instanceParamValue (overlaySlot.load (std::memory_order_relaxed));
        return real;
    }
    /** The display thread, every tick: a due report is made with the value the slot wants now. Every change of what the value depends on (the slot in startOverlay, uiFullOpen, nativeMixerActive)
        raises overlayReportDue. The value is read AFTER the flag is taken, so a slot that startOverlay stored before it set the flag is never missed. */
    void overlayPoll (AEffect* e, int paramIndex)
    {
        if (! overlayReportDue.exchange (false, std::memory_order_acq_rel))
            return;
        overlayValue.store (overlayWantedValue(), std::memory_order_relaxed);
        if (audioMaster)
            audioMaster (e, audioMasterAutomate, synthyboy_mpc::hostmap::internalToHost (paramIndex), 0, nullptr, overlayValue.load (std::memory_order_relaxed));
    }

    /** The knobs the views show live (the filters' cutoff and resonance, the oscillators' frame and warp): the audio thread takes the list over at the end of its next block. Building the list constructs every
        page once (24 scenes): the display thread does it at its start, not the host's thread in VSTPluginMain. */
    void publishReadoutTargets()
    {
        if (! engine)
            return;
        synthyboy_mpc::StartupDetailScope t (synthyboy_mpc::StartupTimes::kOverlayReadout);
        std::vector<int> idx;
        synthyboy_mpc::overlay::SynthyBoyPageFactory::targetsOfAllPages (idx);
        engine->setReadoutTargets (idx.data(), static_cast<int> (idx.size()));
    }

    void startOverlay()
    {
        if (overlayAttached)
            return;
        if (engine)
        {
            publishOverlayContent();
        }
        // the plugin's tabs (overlay_layout.h) and the maker of their views, and the line of the status file only SynthyBoy knows (the quality profile of the device); the first instance of the process decides (service.h)
        static synthyboy_mpc::overlay::SynthyBoyPageFactory pageFactory;
        synthyboy_mpc::overlay::Service::instance().setStatus ([] { std::string status = "quality_profile: " + synthyboy_mpc::describeProfile (synthyboy_mpc::profileInForce().profile) + " (" + synthyboy_mpc::profileInForce().source + ")\n" + synthyboy_mpc::noteDiagnostics().formatLine();
#if MPCKIT_DEV_LOG
            struct stat flag{};
            synthyboy_mpc::PerformanceDebug::enable(::stat(mpckit::tmpFile("perf-debug").c_str(),&flag)==0);
            status += synthyboy_mpc::PerformanceDebug::report(synthyboy::sectionName);
#endif
            return status; });
        const int slot = synthyboy_mpc::overlay::Service::instance().attach (&overlayView, &mpckit::synthyboy_adapter::PageSet::get(), &pageFactory);   // the slot stays this instance's until effClose; -1: more than 16 instances
        overlaySlot.store (slot, std::memory_order_relaxed);
#if SYNTHYBOY_MPC_WRITE_FILES
        if (slot >= 0 && slot < 16)
        {
            DevDumpRegistry& reg = DevDumpRegistry::get();
            std::lock_guard<std::mutex> g (reg.m);
            reg.bySlot[static_cast<size_t> (slot)] = this;
        }
        synthyboy_mpc::overlay::Service::instance().setDevPoll ([] { serveParameterDump(); });
#endif
        overlayValue.store (synthyboy_mpc::overlay::instanceParamValue (slot), std::memory_order_relaxed);
        markOverlayReportDue();   // the first report: the display thread makes it
        overlayAttached = true;
    }
    /** Set when the overlay thread did not let go of this instance's view in time (Service::detach): the instance must then never be freed. */
    std::atomic<bool> overlayStuck { false };
    void stopOverlay() noexcept
    {
        if (! overlayAttached)
            return;
        overlayAttached = false;
#if SYNTHYBOY_MPC_WRITE_FILES
        {
            DevDumpRegistry& reg = DevDumpRegistry::get();
            std::lock_guard<std::mutex> g (reg.m);
            for (PluginInstance*& p : reg.bySlot)
                if (p == this)
                    p = nullptr;
        }
#endif
        try
        {
            if (! synthyboy_mpc::overlay::Service::instance().detach (&overlayView))
                overlayStuck.store (true, std::memory_order_release);
        }
        catch (...) { overlayStuck.store (true, std::memory_order_release); }
    }

    std::atomic<bool> liveStop { false };
    std::thread liveThread;
    /** What the display thread tells whoever waits for it at effClose (shared, so that it outlives the instance when the thread is abandoned). */
    struct LiveSync { std::mutex m; std::condition_variable cv; bool done = false; };
    std::shared_ptr<LiveSync> liveSync = std::make_shared<LiveSync>();
    /** 0 the instance is deleted by effClose; 1 effClose gave up waiting for the display thread and left the instance to it (reapAfterThread); 2 the display thread has ended and found it so. */
    std::atomic<int> reapState { 0 };
    static constexpr int kLiveJoinMs = 1500;   // how long effClose waits for the display thread (a host call, a sample read: both stop at the closing flag)
    /** The last display parameter, "Overlay Instance" (only in a build with the overlay). */
    static bool isOverlayParam (VstInt32 index) noexcept { return index == overlayParamIndex(); }
    /** "Reserved", the host parameter 0: a boolean the MPC host writes (1.0 on every prepare and stop, then the value it read); nothing reads it. */
    static bool isReservedParam (VstInt32 index) noexcept { return index == reservedParamIndex(); }
    static constexpr VstInt32 reservedParamIndex() noexcept { return overlayParamIndex() + 1; }
    /** Parameter order of the shell (the bases: shell-mpc/host_param_map.h): the engine parameters (internal id == table index), "Pad Pressure", "Pad Pressure Amount",
        "Overlay Instance", Play, Q, native UI handles. */
    static constexpr VstInt32 overlayParamIndex() noexcept
    {
        return static_cast<VstInt32> (synthyboy_mpc::hostmap::kEngineCount)
             + synthyboy_mpc::kPadPressureParams
            ;
    }

    /** The display thread's whole life (called by startLive's thread). The thread is the kit's (kit/display_thread.h): SynthyBoy REGISTERS its features below, in the
        order they run each tick, and the class does the rest - every feature inside a PollGuard (poll_guard.h: an exception is caught, counted, written to the status file and, five times in a row, switches that feature
        off - it never leaves the thread: std::terminate would end the MPC application), the grid of ticks (100 ms) and the scheduling of the
        thread (normal policy, nice 0, all CPUs: not lower than normal, this thread holds host locks while it is inside audioMasterAutomate, and a starved holder would make the host's own threads wait for it). */
    void liveLoop (AEffect* e)
    {
        mpckit::DisplayThread display (this, "sb-display", &displayWake);
#if defined(__linux__)
        unsigned cpuPlanSeen = 0;   // applied on the passes of run () only: run () resets the affinity first (useNormalScheduling), so a call here would mark the plan seen and be undone
        display.addUnguarded ([&] { synthyboy_mpc::overlay::Service::applyCpusToThisThread (cpuPlanSeen); });
#endif
        bool readoutPublished = false;
        display.add ("overlay report", [&] { overlayPoll (e, PluginInstance::overlayParamIndex()); });   // "Overlay Instance": the first parameter of the overlay block (after the LFO cursors and the pad pressure parameters)
        display.add ("program epoch", [&] { programEpochBegin(); });                                         // first: drops what a program change makes redundant before any poll raises a request
        display.add ("Play presentation", [&] { playPresentationPoll(); });                                  // the models a program / state load asked for, built here and not on the host's thread: before the polls that report them
        display.add ("Play proxies", [&] { playPoll (e, PluginInstance::playBase()); });                     // the Play page: the selectors and the proxies after it
        display.add ("choice list", [&] { choiceListPoll (e); });                                              // the native choice lists (native_choice_list.h): before the report of the cells it fills
        display.add ("Native UI", [&] { nativeUiPoll (e); });
        display.add ("macro name", [&] { macroNamePoll(); });
        display.add ("Q proxies", [&] { qPoll (e); });                                                          // the Q proxies after them
        display.add ("page writes", [&] { uiPoll (e); });
#if defined(__linux__)
        display.add ("external matrix", [&] { externalMatrixPoll(); });
#endif                                                      // what the plugin-drawn pages wrote
        display.add ("content loading", [&] { contentPoll(); });                                          // a sample or an instrument the browser asked for
        display.add ("LFO shape", [&] { lfoShapePoll (e); });                                                 // a drawn LFO shape the LFO page wrote
        display.add ("Scalar curve", [&] { scalarCurvePoll (e); });                                                                  // a NOTE / VELO curve the curve editor wrote
        display.add ("PZ filter curve", [&] { filterCurvePoll (e); });
        display.add ("content undo", [&] { contentUndoPoll(); });                                              // an undo step the host asked for through setParameter
        display.addUnguarded ([&]
        {
            if (! readoutPublished)   // once, after the first report of the overlay slot above (see publishReadoutTargets)
            {
                readoutPublished = true;
                try { publishReadoutTargets(); } catch (...) {}
            }
            if (engine)
                synthyboy_mpc::startupTimes().setWavetableMs (engine->wavetableBuildMs());   // the background builder goes on after prepare: the status shows its running total
        });
        display.run ([this] { return liveStop.load (std::memory_order_relaxed) || closing.load (std::memory_order_acquire); },
                     [this] { return hostKnows.load (std::memory_order_acquire); });   // not ready: the host has not called us yet, so it may not hold this effect's pointer: no callback before it does, and no report is taken out of its flag meanwhile
    }

    void startLive (AEffect* e)
    {
        std::shared_ptr<LiveSync> sync = liveSync;
        liveThread = std::thread ([this, e, sync]
        {
            try { liveLoop (e); }
            catch (...) { synthyboy_mpc::PollStatus::report ("display thread", this, 1, true, "an exception reached the top of the thread"); }
            if (contentJob.valid()) contentJob.wait();
            {
                std::lock_guard<std::mutex> g (sync->m);
                sync->done = true;
            }
            sync->cv.notify_all();
            reapAfterThread();   // the last thing this thread does: when effClose gave up waiting, the instance is deleted here
        });
    }

    /** The display thread has ended. When effClose stopped waiting for it (reapState 1) nobody else will free the instance: this thread does, and touches nothing of it afterwards. */
    void reapAfterThread() noexcept
    {
        if (reapState.exchange (2) == 1)
        {
            if (overlayStuck.load (std::memory_order_acquire))
                return;   // the overlay thread may still use the view: the instance stays
            delete this;
        }
    }


    std::atomic<bool> padPressure { synthyboy_mpc::kPadPressureDefaultOn };
    std::atomic<float> padPressureAmount { synthyboy_mpc::kPadPressureDefaultPercent }; // percent, 0 .. 100

    /** Hands the settings to the engine (any thread; a no-op for an engine that has no pad pressure layer). */
    void updateEnginePadPressure() noexcept
    {
        if (engine)
            synthyboy::setPadPressureToCutoff (*engine, synthyboy_mpc::padPressureDepth (padPressure.load (std::memory_order_relaxed), padPressureAmount.load (std::memory_order_relaxed)));
    }

    /** Index of "Pad Pressure": after the engine positions (hostmap::kEngineCount). */
    static constexpr int padPressureBase() noexcept
    {
        return synthyboy_mpc::hostmap::kEngineCount;
    }
    static bool isPadPressureParam (VstInt32 index) noexcept
    {
        return index >= padPressureBase() && index < padPressureBase() + synthyboy_mpc::kPadPressureParams;
    }



    PluginInstance()
    {
        synthyboy_mpc::PlayLog::refresh();   // the debug log of the host's calls (play_log.h) is on from the first call when its switch file is there
        qBank.bind (&overlayView);   // the proxies read the values of the targets through the overlay view (the parameter mirror)
        outputStage.prepare (sampleRate > 0.0 ? sampleRate : 44100.0);
        applyTierTrim();
        outputStage.reset();
        applyOutputLimiter();
        engine = synthyboy::createEngine();
        updateEnginePadPressure();
        synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kEngineCreate);
        MPCKIT_LOG ("startup", info, "engine created at %.2f ms", mpckit::devlog::logger().elapsedMs());

        // Build content store path: Content/ next to the plugin binary.
        // UserContentStore keeps its files under <user directory>/content.
        Dl_info info;
        std::string pluginFolder;
        if (dladdr (reinterpret_cast<const void*>(&VSTPluginMain), &info) && info.dli_fname)
            pluginFolder = synthyboy_mpc::pluginFolderFor (info.dli_fname);

        std::string contentDir;
        if (!pluginFolder.empty())
        {
            contentDir = synthyboy_mpc::contentDirFor (pluginFolder);
            contentDirPath = contentDir;
            const std::string wtCacheDir = synthyboy_mpc::wavetableCacheDirFor (pluginFolder);
            if (! wtCacheDir.empty())
            {
                synthyboy::configureWavetableCache (wtCacheDir, true);   // asynchronous: a table that was built is written to the cache by a worker thread, never by the thread that wanted the table (a 3.1 MB write on the Key 61's flash took part of effSetProgram's 514 ms, m-120)
            }
            // A content directory that is missing or cannot be used must not keep the plugin from loading: it then runs without a store.
            try
            {
                contentStore = std::make_unique<synthyboy::UserContentStore> (contentDir);
                contentStore->addPackRoot (contentDir + "/packs"); // installed content packs: <user directory>/packs/<pack>/<file>
            }
            catch (...) { contentStore.reset(); }
            if (engine && contentStore)
                engine->setContentStore (contentStore.get());
        }
        synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kContentStore);

        // Scan factory presets (never on the audio thread).
        {
            MPCKIT_SCOPE ("startup", "scan factory presets");
            if (!contentDir.empty())
            {
                // the preset index when it is valid and current (one small file, program_list.h), else the scan; user presets outside this folder are not in the index
                std::string source;
                programs = synthyboy_mpc::loadPrograms (contentDir + "/presets", &source);
                MPCKIT_LOG ("startup", info, "%zu programs from %s", programs.size(), source.c_str());
            }
        }
        synthyboy_mpc::startupTimes().setProgramCount (numPrograms());
        synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kScanPresets);

        // Apply default values to engine and mirror
        if (engine)
        {
            const auto* table = synthyboy::paramTable();
            size_t count = synthyboy::paramCount();
            defaultParamWrites = engine->applyDefaultParams();   // the engine holds the defaults from its constructor: only the writes that have a side effect are repeated
            for (size_t i = 0; i < count; ++i)
            {
                paramMirror[i].store(table[i].def, std::memory_order_relaxed);
                paramUndo[i].store (std::nanf (""), std::memory_order_relaxed);
            }
        }
        refreshNativeMixerVisuals (false); // seed the native read-only bank before first exposure
        playSelectFirstActiveOsc();
        requestPlayPresentation();
        synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kDefaultParams);
        localModNode=synthyboy_mpc::LocalModBus::attach(
            [this](int i){return synthyboy::toNormalised(synthyboy::paramTable()[i],paramMirror[i].load(std::memory_order_relaxed));},
            [this](int i,float v,uint64_t g){
                // State capture takes contentMutex before the registry lock. Never wait in reverse order.
                std::unique_lock<std::mutex> stateLock(contentMutex,std::try_to_lock);
                if(!stateLock.owns_lock()||closing.load(std::memory_order_acquire)||programLoadPending.load(std::memory_order_acquire)||stateGeneration.load(std::memory_order_acquire)!=g)return false;
                uiWrite(i,v);return true;
            },
            [this]{return closing.load(std::memory_order_acquire)||localModTransition.load(std::memory_order_acquire)||programLoadPending.load(std::memory_order_acquire)?UINT64_MAX:stateGeneration.load(std::memory_order_acquire);},
            [this]{const int p=currentProgram.load(std::memory_order_relaxed);return p>0&&p<numPrograms()?programs[p-1].name:std::string("Init");},
            [this](uint64_t g,const std::function<bool()>& write){
                std::unique_lock<std::mutex> sourceLock(contentMutex,std::try_to_lock);
                if(!sourceLock.owns_lock()||closing.load(std::memory_order_acquire)||programLoadPending.load(std::memory_order_acquire)||stateGeneration.load(std::memory_order_acquire)!=g)return false;
                return write();
            });
        externalMatrix.setLocalSource(localModNode);
    }

    /** The end of this instance's life (effClose calls it, the destructor again, harmlessly), in the order that keeps everything alive for whoever still uses it:
          0. `closing` is set first: from here no thread of this instance calls the host (the HostGate answers 0), every loop stops at its next look, a sample being read stops at its next block;
          1. the display thread is told to stop and WAITED FOR for at most kLiveJoinMs. It is the only thread of ours that calls the host (audioMasterAutomate) or touches the instance besides the host's own
             threads. When it does not end in time (it is inside a host call that does not return, or a disk read of a slow medium) it is DETACHED and the instance is left to it: this function returns
             false, effClose does not delete the instance, and the thread deletes it itself as the last thing it does (reapAfterThread). Nothing is joined without a limit and nothing is used after it was freed;
             the host is never held up for longer than the limit;
          2. the overlay forgets the instance: its slot is freed and the overlay thread no longer holds the view (Service::detach waits for the controller's lock for a limited time; when the overlay thread
             does not let go, the view could still be used: the instance is then kept alive for good, a few megabytes lost instead of a crash);
          3. only then the callback statistics stop and the members are destroyed (the destructor's own order).
        Returns true when the caller may delete the instance now. */
    bool shutdown() noexcept
    {
        closing.store (true, std::memory_order_release);
        clipShapeImport.invalidate();
        synthyboy_mpc::LocalModBus::detach(localModNode);
        externalMatrix.invalidate();
        bool deletable = true;
        liveStop.store (true, std::memory_order_relaxed);
        if (liveThread.joinable())
        {
            std::unique_lock<std::mutex> lk (liveSync->m);
            const bool ended = liveSync->cv.wait_for (lk, std::chrono::milliseconds (kLiveJoinMs), [this] { return liveSync->done; });
            lk.unlock();
            int expected = 0;
            if (ended || ! reapState.compare_exchange_strong (expected, 1))
                liveThread.join();   // it has ended (or ends this very moment: it has set `done` or finished already)
            else
            {
                liveThread.detach();   // the thread frees the instance when it ends
                deletable = false;
            }
        }
        stopOverlay();
        if (overlayStuck.load (std::memory_order_acquire))
            deletable = false;
        return deletable;
    }

    /** True when a program load of this state should not decode its content on the calling (host) thread: real-time use, an engine and a store to decode with, and content the engine says is not ready. */
    bool backgroundLoadWanted (const synthyboy::ParamValues& values, const synthyboy::StateContent& c) const
    {
        return engine && contentStore && mainsOn && ! synchronousLoads.load (std::memory_order_relaxed)
            && ! engine->contentReadyFor (c, values.plain, synthyboy::paramCount());
    }
    /** The end of a background program load, on the job's thread: the whole audible state at once, or nothing when a newer state change came meanwhile. */
    void finishProgramLoad (uint64_t serial, const synthyboy::ParamValues& values, const synthyboy::StateContent& loaded, uint64_t publishSeqAtCall, std::shared_ptr<const synthyboy::synth::ContentSet> decoded)
    {
        std::lock_guard<std::mutex> g (contentMutex);
        if (serial != programLoadSerial.load (std::memory_order_acquire) || closing.load (std::memory_order_acquire) || ! engine)
        {
            programLoadsDropped.fetch_add (1, std::memory_order_relaxed);   // a newer program or chunk was applied, or the instance is closing: this state is never applied late
            return;
        }
        synthyboy::ParamValues applied = values;
        const size_t count = synthyboy::paramCount();
        for (size_t i = 0; i < count; ++i)   // a write of the host or of the overlay during the wait is in the mirror: it wins over the preset's value
        {
            const float m = paramMirror[i].load (std::memory_order_relaxed);
            if (! std::isnan (m))
                applied.plain[i] = m;
        }
        captureMixer (applied);
        engine->setPresetParams (applied);
        try
        {
            if (decoded && contentPublishSeq.load (std::memory_order_acquire) == publishSeqAtCall)
                engine->setPreparedContent (loaded, std::move (decoded));
            else
                engine->setContent (content);   // another writer changed the content during the wait (a drawn curve, an undo step): the current content, built here (not the host's thread)
            engine->readyContent();
            publishOverlayContent();
            applyOutputLimiter();
            stageTierTrim();
            publishMixer();
        }
        catch (...)
        {
            // The content could not be built (out of memory). The parameters are staged already, so the request below still follows:
            // a stage without its request would keep the audio thread on the old snapshot. The engine keeps the content it has.
        }
        engine->beginPreset();   // last: the audio thread fades the old preset out, then takes the state and the trim
        synthyboy_mpc::noteDiagnostics().setTierTrimDb (tierTrimDb.load (std::memory_order_relaxed));
        programLoadPending.store (false, std::memory_order_release);
        programLoadsApplied.fetch_add (1, std::memory_order_relaxed);
    }
    /** Starts the job of a background program load (the host side of the state is applied already). */
    void startProgramLoad (uint64_t serial, uint64_t publishSeqAtCall, const synthyboy::ParamValues& values, const synthyboy::StateContent& c)
    {
        auto job = [this, serial, publishSeqAtCall, vals = std::make_shared<synthyboy::ParamValues> (values), loaded = c, store = *contentStore] () mutable
        {
            synthyboy_mpc::useNormalScheduling (0, "sb-load");
            const long long t0 = synthyboy_mpc::StartupTimes::nowNs();
            std::shared_ptr<const synthyboy::synth::ContentSet> decoded;
            try { decoded = engine->prepareStateContent (loaded, vals->plain, synthyboy::paramCount(), &store); }
            catch (...) {}
            const double builtMs = static_cast<double> (synthyboy_mpc::StartupTimes::nowNs() - t0) / 1.0e6;
            (void) builtMs;   // the log line below is compiled out in a release build
            if (programLoadGateForTest)
                programLoadGateForTest (serial);
            finishProgramLoad (serial, *vals, loaded, publishSeqAtCall, std::move (decoded));
            MPCKIT_LOG ("perf", info, "program load serial=%llu content built in %.2fms, applied %u dropped %u", static_cast<unsigned long long> (serial), builtMs,
                        programLoadsApplied.load (std::memory_order_relaxed), programLoadsDropped.load (std::memory_order_relaxed));
        };
        std::future<void> started;
        try { started = std::async (std::launch::async, job); }
        catch (...) { job(); return; }   // no thread to be had: the load runs here, as it always did
        std::lock_guard<std::mutex> g (programLoadJobsMutex);
        programLoadJobs.erase (std::remove_if (programLoadJobs.begin(), programLoadJobs.end(),
                                               [] (std::future<void>& f) { return f.wait_for (std::chrono::seconds (0)) == std::future_status::ready; }), programLoadJobs.end());
        programLoadJobs.push_back (std::move (started));
    }
    void drainProgramLoads() noexcept
    {
        std::vector<std::future<void>> jobs;
        {
            std::lock_guard<std::mutex> g (programLoadJobsMutex);
            jobs = std::move (programLoadJobs);
        }
        for (std::future<void>& j : jobs)
            if (j.valid())
                j.wait();
    }

    ~PluginInstance()
    {
        (void) shutdown();
        drainProgramLoads();
        if (contentJob.valid()) contentJob.wait();
        if (engine)
            engine->setContentStore(nullptr);
    }
