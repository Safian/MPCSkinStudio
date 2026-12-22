// SynthyBoy - MPC VST2 shell: the VST2 dispatcher (pluginDispatcher, dispatch).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).

static VstIntPtr dispatch(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);

// The entry the host calls. The plugin runs inside the MPC's own process (no sandbox) and the VST2 interface is a C ABI:
// no exception may leave it. Whatever fails inside (allocation, file access, a parser) ends the call with 0.
static VstIntPtr pluginDispatcher(AEffect* e, VstInt32 opcode, VstInt32 index,
                                   VstIntPtr value, void* ptr, float opt)
{
    if (e != nullptr)
        if (PluginInstance* inst = getInstance (e))
        {
            if (opcode != effClose && inst->closing.load (std::memory_order_acquire))
                return 0;   // effClose has begun: nothing else is served
            if (! inst->hostKnows.load (std::memory_order_relaxed))
                inst->hostKnows.store (true, std::memory_order_release);   // the host holds the AEffect pointer now: the display thread may call it back
        }
    synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kFirstCall);   // the host's first call of this plugin (once; a relaxed load afterwards)
    // What the host waits for while it opens the plugin: the time of every call it makes of us up to the first audio block, the longest of each kind kept (status file host_call_max_ms_*).
    // Not the per-block audio calls; after the first audio block a call costs one relaxed load here.
    int slot = -1;
    const bool timed = synthyboy_mpc::startupTimes().recordingCalls();
    switch (timed ? opcode : effProcessEvents)
    {
        case effOpen: slot = synthyboy_mpc::StartupTimes::kCallOpen; break;
        case effSetProgram: slot = synthyboy_mpc::StartupTimes::kCallSetProgram; break;
        case effGetProgramName: slot = synthyboy_mpc::StartupTimes::kCallGetProgramName; break;
        case effGetProgramNameIndexed: slot = synthyboy_mpc::StartupTimes::kCallGetProgramNameIndexed; break;
        case effGetChunk: slot = synthyboy_mpc::StartupTimes::kCallGetChunk; break;
        case effSetChunk: slot = synthyboy_mpc::StartupTimes::kCallSetChunk; break;
        case effMainsChanged: slot = synthyboy_mpc::StartupTimes::kCallMains; break;
        case effSetSampleRate: slot = synthyboy_mpc::StartupTimes::kCallSampleRate; break;
        case effSetBlockSize: slot = synthyboy_mpc::StartupTimes::kCallBlockSize; break;
        case effGetParamName: case effGetParamLabel: case effGetParamDisplay: case effGetParameterProperties: case effCanBeAutomated: slot = synthyboy_mpc::StartupTimes::kCallParamInfo; break;
        case effProcessEvents: break;   // every block, on the audio thread: not timed here
        default: slot = synthyboy_mpc::StartupTimes::kCallOther; break;
    }
    const int64_t t0 = slot >= 0 ? synthyboy_mpc::StartupTimes::nowNs() : 0;
    VstIntPtr result = 0;
    // The host addresses parameters by its own (dense) list; inside the plugin they have their internal ids (host_param_map.h). A host index that is not on the list has no answer.
    switch (opcode)
    {
        case effGetParamName: case effGetParamLabel: case effGetParamDisplay: case effCanBeAutomated: case effGetParameterProperties: case effString2Parameter:
            index = synthyboy_mpc::hostmap::hostToInternal (index);
            if (index < 0)
                return 0;
            break;
        default: break;
    }
    try { result = dispatch(e, opcode, index, value, ptr, opt); }
    catch (...) { result = 0; }
    if (opcode == effSetProgram || opcode == effSetChunk || opcode == effSetProgramName)
        if (PluginInstance* inst = getInstance (e))
            inst->displayWake.wake();   // a program or state change: the display thread reports what it makes due (names, selectors, the epoch) at once
    if (slot >= 0)
    {
        const auto ns = synthyboy_mpc::StartupTimes::nowNs() - t0;
        synthyboy_mpc::startupTimes().callDone (static_cast<synthyboy_mpc::StartupTimes::Call> (slot), ns);
    }
    return result;
}

static VstIntPtr dispatch(AEffect* e, VstInt32 opcode, VstInt32 index,
                          VstIntPtr value, void* ptr, float opt)
{
    if (opcode == effGetVstVersion)
        return 2400;

    PluginInstance* inst = getInstance(e);
    if (!inst && opcode != effOpen && opcode != effClose)
        return 0;
    // a latency change (the LIMIT switch, a chunk, Bode's latency) is told here: never on the audio thread (effProcessEvents), never while closing
    if (inst && opcode != effProcessEvents && opcode != effClose && inst->latencyDirty.load (std::memory_order_acquire) && inst->latencyDirty.exchange (false, std::memory_order_acq_rel))
    {
        const int lat = inst->latencyNow();
        if (lat != inst->latencyReported.load (std::memory_order_relaxed))
        {
            e->initialDelay = static_cast<VstInt32> (lat);
            inst->latencyReported.store (lat, std::memory_order_relaxed);
            inst->audioMaster (e, audioMasterIOChanged, 0, 0, nullptr, 0.0f);
        }
    }

    switch (opcode)
    {
    case effOpen:
    {
        // effOpen can be called multiple times; the MPC calls it twice during load
        // We don't reallocate: the instance already exists
        return 1;
    }

    case effClose:
    {
        // Free both the instance and the AEffect struct
        if (inst)
        {
            synthyboy_mpc::PlayLog::line ("effClose: instance %p", static_cast<void*> (inst));
            const bool deletable = inst->shutdown(); // the display thread has ended (no host callback after this) or was given up on after its limit, the overlay has forgotten the instance and its slot
            e->object = nullptr;
            if (deletable)
                delete inst;   // else a thread or the overlay still holds it: it frees itself (display thread) or stays (overlay stuck); see PluginInstance::shutdown
            else
                return 1;      // the display thread that was given up on still holds this AEffect and may hand it to the host callback: it stays allocated with the instance
        }
        delete e;
        return 1;
    }

    case effSetProgram:
    {
        if (!inst) return 0;
        // VST2: value is the program index, index is unused
        int prog = static_cast<int>(value);
        synthyboy_mpc::PlayLog::line ("effSetProgram %d (protected %d, window %d)", prog, inst->protectedProgram.load (std::memory_order_relaxed), inst->restoreSinceMs.load (std::memory_order_relaxed) >= 0 ? 1 : 0);
        synthyboy_mpc::startupTimes().noteProgramCall (synthyboy_mpc::StartupTimes::kPcSetProgram, prog);
        int numProgs = inst->numPrograms();
        // Out of range: do nothing
        if (prog < 0 || prog >= numProgs) return 1;

        // A protected reselect updates the current program without changing its sound.
        // Decide under the state lock so a concurrent restore cannot replace the state between those operations.
        {
            std::lock_guard<std::mutex> contentGuard (inst->contentMutex);
            if (inst->protectedProgram.exchange (-1, std::memory_order_relaxed) == prog)
            {
                inst->currentProgram.store (prog, std::memory_order_relaxed);
                inst->setNoProgram (false, std::string());
                return 1;
            }
        }

        inst->restoreClose();   // a program that is really loaded ends the restore window (the protected re-selection of the saved program does not: the host may write the parameters back after it)
#if MPCKIT_DEV_LOG
        const long long t0 = synthyboy_mpc::StartupTimes::nowNs();
        long long tReadNs = t0, tLoadNs = t0, tApplyNs = t0;
#endif
        if (prog == 0)
        {
            // Program 0: Init (default values, empty content)
            const PluginInstance::QBindingRestore qBindingRestore (*inst, true);
            applyProgramState (inst, synthyboy::ParamValues::defaults (), synthyboy::StateContent {}, prog, synthyboy_mpc::kOutputLimiterDefaultOn, 0.0f);   // the default sound: no limiter, no trim
#if MPCKIT_DEV_LOG
            tReadNs = tLoadNs = tApplyNs = synthyboy_mpc::StartupTimes::nowNs();
#endif
        }
        else
        {
            // Program >= 1: load preset file
            const auto& entry = inst->programs[static_cast<size_t> (prog - 1)];
            std::string data;
            if (! synthyboy_mpc::safefile::readWholeBounded (entry.path.c_str(), data, kMaxPresetFileBytes))
                return 1; // file cannot be read, is not a regular file or is larger than a preset can be (4 MB; a preset is a few KB)
#if MPCKIT_DEV_LOG
            tReadNs = synthyboy_mpc::StartupTimes::nowNs();
#endif

            synthyboy::PresetMeta meta;
            synthyboy::StateContent content;
            synthyboy::ParamValues values = synthyboy::ParamValues::defaults();
            synthyboy::LoadResult result = synthyboy::loadPreset (data.data(), data.size(), meta, values, content);
            if (result.status != synthyboy::LoadStatus::ok && result.status != synthyboy::LoadStatus::newer_version)
                return 1; // load failed
#if MPCKIT_DEV_LOG
            tLoadNs = synthyboy_mpc::StartupTimes::nowNs();
#endif

            // the preset says whether its sound needs the output limiter (the member "outputLimiter"; without it the default: off). The project's chunk then carries it.
            bool limiterOn = synthyboy_mpc::kOutputLimiterDefaultOn;
            synthyboy_mpc::outputLimiterFromPreset (data.data(), data.size(), limiterOn);
            float trimDb = 0.0f;
            synthyboy_mpc::tierTrimDbFromPreset (data.data(), data.size(), trimDb);

            const PluginInstance::QBindingRestore qBindingRestore (*inst, true);
            applyProgramState (inst, values, std::move(content), prog, limiterOn, trimDb);   // the content is built on a job's thread when it is not ready: everything the host sees is applied here, the audible part follows
#if MPCKIT_DEV_LOG
            tApplyNs = synthyboy_mpc::StartupTimes::nowNs();
#endif
        }

        inst->requestPlayPresentation();
        // No audioMasterUpdateDisplay, deferred or not: the host re-reads every parameter and the program name by itself after effSetProgram (m-121, m-122), and a second read of ours
        // only delays the new name. What the load raises for the display thread is discarded there (program epoch, requestProxyNames).
#if MPCKIT_DEV_LOG
        const long long tEndNs = synthyboy_mpc::StartupTimes::nowNs();
#endif
        inst->programReturnMs.store (PluginInstance::steadyMs(), std::memory_order_relaxed);
        MPCKIT_LOG ("perf", info, "effSetProgram prog=%d total=%.2fms read=%.2fms parse=%.2fms apply=%.2fms",
                    prog,
                    static_cast<double> (tEndNs - t0) / 1.0e6,
                    static_cast<double> (tReadNs - t0) / 1.0e6,
                    static_cast<double> (tLoadNs - tReadNs) / 1.0e6,
                    static_cast<double> (tApplyNs - tLoadNs) / 1.0e6);
        return 1;
    }

    case effGetProgram:
    {
        if (!inst) return 0;
        synthyboy_mpc::startupTimes().noteProgramCall (synthyboy_mpc::StartupTimes::kPcGetProgram, 0);
        return inst->currentProgram.load (std::memory_order_relaxed);
    }

    case effSetProgramName:
    {
        // Not supported for our fixed program list
        return 0;
    }

    case effGetProgramName:
    {
        if (!inst) return 0;
        char* name = static_cast<char*>(ptr);
        if (!name) return 0;
        synthyboy_mpc::startupTimes().noteProgramCall (synthyboy_mpc::StartupTimes::kPcGetProgramName, 0);
        std::string progName = currentProgramName (inst);
        synthyboy_mpc::putBounded (name, kVstMaxProgNameLen + 1, synthyboy_mpc::truncateUtf8 (progName, synthyboy_mpc::kProgramNameMax).c_str());
        return 1;
    }

    case effGetProgramNameIndexed:
    {
        char* name = static_cast<char*>(ptr);
        if (inst)
            synthyboy_mpc::startupTimes().noteProgramCall (synthyboy_mpc::StartupTimes::kPcGetProgramNameIndexed, static_cast<int> (value));
        if (!inst || !name || index < 0) return 0;
        // value = the VST2 category (-1: no category); the list is flat, the category is ignored. The buffer is char[kVstMaxProgNameLen + 1]: the name is cut to what fits.
        if (index >= inst->numPrograms()) return 0;
        const std::string listName = index == 0 ? std::string ("Init") : inst->programs[static_cast<size_t> (index - 1)].name;
        synthyboy_mpc::putBounded (name, kVstMaxProgNameLen + 1, synthyboy_mpc::truncateUtf8 (listName, synthyboy_mpc::kProgramNameMax).c_str());
        return 1;
    }

    case effGetNumProgramCategories_Deprecated:
    {
        // VST2 program categories: the list is flat, no categories.
        if (!inst) return 0;
        synthyboy_mpc::startupTimes().noteProgramCall (synthyboy_mpc::StartupTimes::kPcNumCategories, static_cast<int> (value));
        return 0;
    }

    case effGetParamName:
    case effGetParamLabel:
    case effGetParamDisplay:
    {
        return hostParamText (inst, opcode, index, ptr);
    }

    case effSetSampleRate:
    {
        if (!inst) return 0;
        if (std::isfinite(opt) && opt > 0.0f)
        {
            inst->sampleRate = opt;
            // the look-ahead of the output limiter at this rate: the host reads initialDelay after effSetSampleRate (it must not rely on it)
            e->initialDelay = static_cast<VstInt32> ((inst->engine ? inst->engine->latencySamples() : 0) + (inst->outputStage.limiter() ? synthyboy::OutputStage::lookaheadFor (opt) : 0));
            inst->latencyReported.store (e->initialDelay, std::memory_order_relaxed);
            inst->overlayRate.store (opt, std::memory_order_relaxed);
        }
        // Only store the rate; prepare is called in effMainsChanged
        return 1;
    }

    case effSetBlockSize:
    {
        if (!inst) return 0;
        inst->maxBlockSize = static_cast<int>(value);
        // Only store the block size; prepare is called in effMainsChanged
        return 1;
    }

    case effMainsChanged:
    {
        if (!inst) return 0;
        inst->mainsOn = (value != 0);
        if (value == 0)
        {
            inst->soundOffRequests.fetch_add (1u, std::memory_order_relaxed);
            inst->eventInbox.stop();
        }
        if (inst->mainsOn)
            synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kResume);
        // Prepare when mains go on if sample rate or block size changed since last prepare
        if (inst->mainsOn && inst->engine)
        {
            double safeSr = (std::isfinite(inst->sampleRate) && inst->sampleRate > 0.0) ? inst->sampleRate : 44100.0;
            int sr = static_cast<int>(safeSr);
            int bs = inst->maxBlockSize > 0 ? inst->maxBlockSize : 128;
            if (!inst->prepared || sr != inst->lastPreparedSampleRate || bs != inst->lastPreparedBlockSize)
            {
                // The quality profile of this device (device_profile.h: a table by device name with overrides, "low" everywhere until the devices are measured), fixed for the life of the process.
                synthyboy::Quality quality = synthyboy_mpc::fixedProfileQuality (synthyboy_mpc::profileInForce().profile);
                quality.realtime = true; // live: audio thread never waits for helper thread
                quality.lazyTables = true; // the 64 frame built-in tables nothing names are built by a low priority thread, not before the host's resume call returns
                inst->engine->prepare(safeSr, bs, quality);
                inst->outputStage.prepare (safeSr);
                inst->prepared = true;
                inst->lastPreparedSampleRate = sr;
                inst->lastPreparedBlockSize = bs;
                synthyboy_mpc::startupTimes().setWavetableMs (inst->engine->wavetableBuildMs());
                synthyboy_mpc::startupTimes().setPrepareParts (inst->engine->prepareDetailMs (0), inst->engine->prepareDetailMs (1));
                MPCKIT_LOG ("startup", info, "engine prepared (sr %d, block %d)", sr, bs);
            }
            else
            {
                // Resume without re-prepare: reset transient state of output stage
                inst->outputStage.reset();
            }
        }
        if (inst->mainsOn)
            synthyboy_mpc::startupTimes().mark (synthyboy_mpc::StartupTimes::kPrepared);
        return 1;
    }

    case effProcessEvents:
    {
        if (!inst) return 0;
        VstEvents* events = static_cast<VstEvents*>(ptr);
        if (!events) return 0;

        int transportPlaying = -1;
        for (VstInt32 i = 0; i < events->numEvents; ++i)
        {
            VstEvent* ev = events->events[i];
            if (!ev || ev->type != kVstMidiType)
                continue;

            VstMidiEvent* midiEv = reinterpret_cast<VstMidiEvent*>(ev);
            const uint8_t* data = reinterpret_cast<const uint8_t*>(midiEv->midiData);
            int numBytes = 3;
            if (data[0] == 0xF0) // SysEx: only first byte
                numBytes = 1;
            else if (data[0] == 0xF7) // SysEx
                numBytes = 1;

            // Clamp negative deltaFrames to 0
            int32_t deltaFrames = midiEv->deltaFrames;
            if (deltaFrames < 0)
                deltaFrames = 0;

            const uint8_t status = data[0] & 0xF0;
            if (status == 0x90 || status == 0x80)
            {
                const int hostVel = numBytes >= 3 ? (data[2] & 0x7F) : 0;
                const bool isNoteOn = (status == 0x90 && hostVel > 0);
                const int note = data[1] & 127;
                auto& key = inst->scaleInputKeys[(data[0] & 15) * 128 + note];
                if (!isNoteOn && key.exchange (PluginInstance::Released) == PluginInstance::Captured)
                    continue;
                if (isNoteOn)
                {
                    int mode = inst->scaleInput.load();
                    const auto snapTicket = inst->oscSnapInput.ticket();
                    if (mode >= PluginInstance::ScaleInputArmed || snapTicket != 0)
                    {
                        const bool live = (midiEv->flags & kVstMidiEventIsRealtime) != 0;
                        if (!live && transportPlaying < 0)
                        {
                            auto* time = inst->audioMaster ? reinterpret_cast<VstTimeInfo*> (
                                inst->audioMaster (e, audioMasterGetTime, 0, kVstTransportPlaying, nullptr, 0)) : nullptr;
                            transportPlaying = !time || (time->flags & kVstTransportPlaying) != 0;
                        }
                        if (live || transportPlaying == 0)
                        {
                            inst->oscSnapInput.noteOn (snapTicket, note);
                            while (mode >= PluginInstance::ScaleInputArmed
                                   && !inst->scaleInput.compare_exchange_weak (mode, note % 12)) {}
                            if (mode >= PluginInstance::ScaleInputArmed)
                            {
                                MPCKIT_LOG ("key_mode", info, "selected root=%d midi_note=%d channel=%d velocity=%d live_flag=%d",
                                            note % 12, note, (data[0] & 15) + 1, hostVel, live ? 1 : 0);
                                uint8_t released = PluginInstance::Released;
                                key.compare_exchange_strong (released, PluginInstance::Captured);
                                continue;
                            }
                        }
                    }
                    key.store (PluginInstance::Sounding);
                }
                if (isNoteOn)
                {
                    synthyboy_mpc::noteDiagnostics().noteOn (hostVel);
                    inst->lastNoteOnKey.store (data[1] & 0x7F, std::memory_order_relaxed);   // the live marker of the NOTE / VELO editors: two relaxed stores, nothing else
                    inst->lastNoteOnVelocity.store (hostVel, std::memory_order_relaxed);
                }
            }

            synthyboy::Event event;
            if (synthyboy::translateMidiMessage(data, numBytes, deltaFrames, event))
            {
                inst->eventInbox.push (event, synthyboy::isMidiReleaseOrStop (event));
            }
        }
        return 1;
    }

    case effCanBeAutomated:
    {
        if (PluginInstance::isNativeUiParam (index) && (index - PluginInstance::nativeUiBase()) == nativeui::kContentUndoRev)
            return 1;
        if (PluginInstance::isReservedParam (index))
            return 0;
        if (PluginInstance::isOverlayParam (index) || PluginInstance::isPlayParam (index) || PluginInstance::isQParam (index) || PluginInstance::isNativeUiParam (index))
            return 0;
        // All parameters are automatable
        return 1;
    }

    case effGetChunk:
    {
        if (!inst) return 0;
        // index: 0 = bank, 1 = program
        std::string chunk = buildStateChunk (inst);
        if (synthyboy_mpc::PlayLog::enabled())
        {
            synthyboy_mpc::PlayLog::line ("effGetChunk size=%zu hash=%08x", chunk.size(), synthyboy_mpc::PlayLog::hash (chunk.data(), chunk.size()));
            synthyboy_mpc::PlayLog::offerChunk (true, chunk.data(), chunk.size());   // written by the display thread, not here
        }
        // Reuse the plugin-owned chunk buffer (VST2: host does not free chunk memory)
        std::lock_guard<std::mutex> chunkGuard (inst->chunkMutex);
        std::vector<char>& buffer = inst->chunkBuffers[inst->chunkNext++ % PluginInstance::kChunkBuffers];
        buffer.assign (chunk.begin(), chunk.end());
        if (ptr)
            *static_cast<void**>(ptr) = buffer.data();
        return static_cast<VstInt32>(chunk.size());
    }

    case effSetChunk:
    {
        if (!inst) return 0;
        // index: 0 = bank, 1 = program
        const void* chunk = ptr;
        VstInt32 size = value;
        MPCKIT_LOG ("host-edit", info, "effSetChunk instance=%u index=%d bytes=%d",
                    inst->logId, static_cast<int> (index), static_cast<int> (size));
        if (synthyboy_mpc::PlayLog::enabled())
        {
            synthyboy_mpc::PlayLog::line ("effSetChunk size=%d hash=%08x index=%d", static_cast<int> (size), size > 0 && chunk ? synthyboy_mpc::PlayLog::hash (chunk, static_cast<size_t> (size)) : 0u, static_cast<int> (index));
            if (size > 0 && chunk)
                synthyboy_mpc::PlayLog::offerChunk (false, chunk, static_cast<size_t> (size));   // written by the display thread, not here
        }

        if (size > 0 && chunk)
        {
            synthyboy::ParamValues newValues = synthyboy::ParamValues::defaults();
            synthyboy::StateContent newContent;
            synthyboy::LoadResult result = synthyboy::loadStateWithContent(chunk, static_cast<size_t>(size), newValues, newContent);

            if (result.status == synthyboy::LoadStatus::ok || result.status == synthyboy::LoadStatus::newer_version)
            {
                // An instance key belongs to a project/bank, not a copied preset.
                if(index==0)synthyboy_mpc::LocalModBus::restoreIdentity(inst->localModNode,synthyboy_mpc::localModIdentityFromChunk(chunk,static_cast<size_t>(size)));
                // Try to extract program number from chunk
                int idx = synthyboy_mpc::programFromChunk(chunk, static_cast<size_t>(size));
                MPCKIT_LOG ("host-edit", info, "effSetChunk decoded instance=%u program=%d notePoints=%zu velocityPoints=%zu",
                            inst->logId, idx, newContent.noteCurve.size(), newContent.velocityCurve.size());

                inst->programEpochClose();   // a chunk restore keeps its refresh: nothing measured says the host re-reads after it
                const PluginInstance::QBindingRestore qBindingRestore (*inst);
                (void) applyStateImpl (inst, newValues, std::move (newContent), true, [&] {
                    inst->restoreOpen();   // the restore window: the host's write-back of the saved parameter values is an echo (PluginInstance::restoreActive)
                    {
                        // the selectors of the project; a chunk without them leaves them as they are. The display thread tells the host (the proxies' values follow the instances)
                        int sel[3] = { inst->playSel[0].load (std::memory_order_relaxed), inst->playSel[1].load (std::memory_order_relaxed), inst->playSel[2].load (std::memory_order_relaxed) };
                        if (synthyboy_mpc::play::playFromChunk (chunk, static_cast<size_t>(size), sel))
                            for (int g = 0; g < 3; ++g)
                                inst->playSetSelector (g, sel[g]);
                        else
                            inst->playSelectFirstActiveOsc();   // a plain state chunk without saved selectors shows its first active oscillator
                    }
                    {
                        // the view state of the merged tabs: a project reload restores it exactly; a chunk without it gives the defaults. A program change (effSetProgram) leaves it: the selector shows the selected item even when the new preset does not use it
                        int tv[synthyboy_mpc::tabview::kFields] = { 0, 0 };
                        synthyboy_mpc::tabview::tabViewFromChunk (chunk, static_cast<size_t>(size), tv);
                        for (int f = 0; f < synthyboy_mpc::tabview::kFields; ++f)
                            inst->tabViewState[f].store (tv[f], std::memory_order_relaxed);
                    }
                    {
                        // the output limiter setting rides in the chunk; a chunk without it leaves the setting as it is (the default, kOutputLimiterDefaultOn: off);
                        // applyOutputLimiter marks the reported latency stale, the next dispatcher call tells the host
                        bool limiterOn = inst->outputLimiter.load (std::memory_order_relaxed);
                        if (synthyboy_mpc::outputLimiterFromChunk (chunk, static_cast<size_t>(size), limiterOn))
                        {
                            inst->setOutputLimiter (limiterOn);
                        }
                    }
                    {
                        // the player's pad setting rides in the chunk; a chunk without it leaves the setting as it is
                        bool on = inst->padPressure.load (std::memory_order_relaxed);
                        float percent = inst->padPressureAmount.load (std::memory_order_relaxed);
                        if (synthyboy_mpc::padPressureFromChunk (chunk, static_cast<size_t>(size), on, percent))
                        {
                            inst->padPressure.store (on, std::memory_order_relaxed);
                            inst->padPressureAmount.store (percent, std::memory_order_relaxed);
                            inst->updateEnginePadPressure();
                        }
                    }

                    inst->programNameRefreshDue.store (true, std::memory_order_release);   // the host marks the program as changed after a chunk restore: it reads the name again
                    if (idx == -1)
                    {
                        // Plain state document without a program number: leave currentProgram / noProgram / noProgramName as they are
                        inst->protectedProgram.store (-1, std::memory_order_relaxed);
                    }
                    else
                    {
                        // Has a program number: try to read the name
                        std::string name;
                        bool hasName = synthyboy_mpc::programNameFromChunk(chunk, static_cast<size_t>(size), name);
                        int r = synthyboy_mpc::resolveProgram (inst->programs, idx, hasName, name);

                        if (r >= 0)
                        {
                            inst->currentProgram.store (r, std::memory_order_relaxed);
                            inst->setNoProgram (false, std::string());
                            inst->protectedProgram.store (r, std::memory_order_relaxed);
                        }
                        else
                        {
                            // Program not found: no-program state
                            inst->currentProgram.store (0, std::memory_order_relaxed);
                            inst->setNoProgram (true, hasName ? name : std::string());
                            inst->protectedProgram.store (-1, std::memory_order_relaxed);
                        }
                    }
                });
                inst->requestPlayPresentation();
            }
            else
            {
                // Load failed: disarm protection
                inst->protectedProgram.store (-1, std::memory_order_relaxed);
            }
        }
        return 1;
    }

    case effGetPlugCategory:
    {
        return kPlugCategSynth;
    }

    case effGetParameterProperties:
    {
        return hostParamProperties (inst, index, ptr);
    }

    case effGetEffectName:
    {
        char* name = static_cast<char*>(ptr);
        if (name)
        {
            synthyboy_mpc::putBounded (name, kVstMaxEffectNameLen + 1, "SynthyBoy");
        }
        return 1;
    }

    case effGetVendorString:
    {
        char* vendor = static_cast<char*>(ptr);
        if (vendor)
        {
            synthyboy_mpc::putBounded (vendor, kVstMaxVendorStrLen + 1, "Safian");
        }
        return 1;
    }

    case effGetProductString:
    {
        char* product = static_cast<char*>(ptr);
        if (product)
        {
            synthyboy_mpc::putBounded (product, kVstMaxProductStrLen + 1, "SynthyBoy");
        }
        return 1;
    }

    case effGetVendorVersion:
    {
        return SYNTHYBOY_VST2_VERSION; // 0.1.0 build 1 -> 101
    }

    case effCanDo:
    {
        const char* s = static_cast<const char*>(ptr);
        if (!s) return 0;

        // The MPC checks these
        if (std::strcmp(s, "receiveVstMidiEvent") == 0) return 1;
        if (std::strcmp(s, "sendVstMidiEvent") == 0) return -1;
        if (std::strcmp(s, "receiveVstEvents") == 0) return 1;
        if (std::strcmp(s, "sendVstEvents") == 0) return -1;
        if (std::strcmp(s, "offline") == 0) return -1;
        if (std::strcmp(s, "audioInput") == 0) return -1;
        // MPE: the engine supports MPE and the shell forwards the channel
        // (translateMidiMessage preserves channel in Event), but VST2 has no
        // per-note-expression mechanism so MPE is limited to channel-based
        // pitch bend / pressure only.
        if (std::strcmp(s, "MPE") == 0) return 1;
        // bypass: not implemented
        if (std::strcmp(s, "bypass") == 0) return 0;
        // pluginCloaking: not implemented
        if (std::strcmp(s, "pluginCloaking") == 0) return 0;

        return 0; // don't know for others
    }

    case effConnectInput_Deprecated:
    case effConnectOutput_Deprecated:
    {
        // Deprecated, but handle gracefully
        return 1;
    }

    case effGetInputProperties:
    case effGetOutputProperties:
    {
        // No inputs, 2 outputs
        VstPinProperties* props = static_cast<VstPinProperties*>(ptr);
        if (!props) return 0;

        std::memset(props, 0, sizeof(*props));
        synthyboy_mpc::putBounded (props->label, sizeof(props->label), "Out");
        props->flags = kVstPinIsActive;

        if (opcode == effGetOutputProperties)
        {
            props->flags |= kVstPinIsStereo;
        }

        return 1;
    }

    case effGetSpeakerArrangement:
    {
        // The MPC passes in/out pointers; we fill them
        VstSpeakerArrangement** inArr = reinterpret_cast<VstSpeakerArrangement**>(ptr);
        VstSpeakerArrangement** outArr = reinterpret_cast<VstSpeakerArrangement**>(value);

        // two const objects, made once (the initialisation of a function-local static is thread safe), never written again: the host's threads may all ask
        static const VstSpeakerArrangement emptyArr = [] { VstSpeakerArrangement a; std::memset (&a, 0, sizeof a); a.type = kSpeakerArrEmpty; a.numChannels = 0; return a; }();
        static const VstSpeakerArrangement stereoArr = []
        {
            VstSpeakerArrangement a;
            std::memset (&a, 0, sizeof a);
            a.type = kSpeakerArrStereo;
            a.numChannels = 2;
            for (int i = 0; i < 2; ++i)
                a.speakers[i].type = i;
            return a;
        }();
        if (inArr)
            *inArr = const_cast<VstSpeakerArrangement*> (&emptyArr);
        if (outArr)
            *outArr = const_cast<VstSpeakerArrangement*> (&stereoArr);
        return 1;
    }

    case effSetSpeakerArrangement:
    {
        // The MPC calls this with arrangement info; we accept it
        return 1;
    }

    case effIdle_Deprecated:
    {
        // No idle processing needed
        return 0;
    }

    case effStartProcess:
    {
        if (inst) inst->outputStage.reset();
        return 1;
    }

    case effStopProcess:
    {
        if (inst)
        {
            inst->soundOffRequests.fetch_add (1u, std::memory_order_relaxed);
            inst->eventInbox.stop();   // the audio thread discards queued events from before the host stopped
        }
        return 1;
    }

    case effVendorSpecific:
    {
        // The one vendor call: offline tools (the preset and chunk dump, the load and render tools) ask for synchronous program loads: effSetProgram then applies the whole state, the content
        // included, before it returns, so the state and the audio right after it never depend on a job's timing. index = kVendorSynchronousLoads, value = 0 / 1. The MPC never sends it.
        if (inst && index == synthyboy_mpc::kVendorSynchronousLoads)
        {
            inst->synchronousLoads.store (value != 0, std::memory_order_relaxed);
            return 1;
        }
        return 0;
    }

    default:
        return 0;
    }
}
