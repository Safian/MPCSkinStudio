// SynthyBoy - MPC VST2 shell: instance lookup, native value formatting helpers, program name, state chunk, applying a state.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp, included after struct PluginInstance.
// ---------------------------------------------------------------------------
// Helper: get instance from AEffect
// ---------------------------------------------------------------------------

/** The rule of usesFormattedNativeValue () by the parameter's key (run once per parameter, when the table of usesFormattedNativeValue () is built). */
static bool formattedNativeValueByKey (const synthyboy::ParamInfo& info) noexcept
{
    const char* key = info.key;
    // Mixer native labels read direct engine parameters. Include the same units
    // and PAN names as the overlay; effGetParamLabel is empty for these handles.
    if (std::strcmp (key, "master.volume") == 0 || std::strcmp (key, "bus1.level") == 0
        || std::strcmp (key, "bus2.level") == 0)
        return true;
    const char* sourceField = nullptr;
    mixerGeneratorField (key, sourceField);
    if (mixerGeneratorLevelField (sourceField))
        return true;
    if (std::strncmp (key, "filter", 6) != 0 || (key[6] != '1' && key[6] != '2') || key[7] != '.')
        return false;
    for (const char* name : { "cutoff", "resonance", "drive", "mix", "keytrack", "var", "comb_offset", "blend",
                              "formant.x", "formant.y", "formant.transpose", "formant.resonance", "formant.spread",
                              "bus1_send", "bus2_send", "level", "pan" })
        if (std::strcmp (key + 8, name) == 0)
            return true;
    return false;
}

/** True for the direct native controls of the Mixer (levels, pan, bus sends) and the Filter pages (cutoff, resonance, drive, mix, keytrack, var, comb offset, blend and the formant fields).
    `info` is an entry of paramTable (); the answer comes from a table by position that is built once per process (the host asks per parameter in effGetParamDisplay and effGetParamLabel). */
static bool usesFormattedNativeValue (const synthyboy::ParamInfo& info) noexcept
{
    static const std::vector<unsigned char> table = []
    {
        const synthyboy::ParamInfo* all = synthyboy::paramTable();
        std::vector<unsigned char> t (synthyboy::paramCount());
        for (size_t i = 0; i < t.size(); ++i)
            t[i] = formattedNativeValueByKey (all[i]) ? 1 : 0;
        return t;
    }();
    const ptrdiff_t i = &info - synthyboy::paramTable();
    return i >= 0 && static_cast<size_t> (i) < table.size() ? table[static_cast<size_t> (i)] != 0 : formattedNativeValueByKey (info);
}

/** The four parameters the STYLE display of a filter needs, looked up once per process. */
struct FilterStyleParams
{
    const synthyboy::ParamInfo* style[2] {};
    const synthyboy::ParamInfo* model[2] {};
};
static const FilterStyleParams& filterStyleParams() noexcept
{
    static const FilterStyleParams p = []() noexcept
    {
        FilterStyleParams f;
        f.style[0] = synthyboy::findParamByKey ("filter1.style");
        f.style[1] = synthyboy::findParamByKey ("filter2.style");
        f.model[0] = synthyboy::findParamByKey ("filter1.model");
        f.model[1] = synthyboy::findParamByKey ("filter2.model");
        return f;
    }();
    return p;
}

static PluginInstance* getInstance(AEffect* e) noexcept
{
    return static_cast<PluginInstance*>(e->object);
}


// ---------------------------------------------------------------------------
// Helper: current program name (handles the "no program" state)
// ---------------------------------------------------------------------------

static std::string currentProgramName (PluginInstance* inst)
{
    {
        std::lock_guard<std::mutex> g (inst->programMutex);
        if (inst->noProgram)
            return inst->noProgramName.empty() ? "Init" : inst->noProgramName;
    }
    int prog = static_cast<int> (inst->currentProgram.load (std::memory_order_relaxed));
    if (prog >= 1 && prog < inst->numPrograms())
        return inst->programs[static_cast<size_t> (prog - 1)].name;
    return "Init";
}

/** The chunk of effGetChunk. */
template <class AfterRead>
static std::string captureStateChunk (PluginInstance* inst, AfterRead afterRead)
{
    // A whole-state load uses the same lock as this read of the mirror and content.
    std::lock_guard<std::mutex> contentGuard (inst->contentMutex);
    synthyboy::ParamValues values = synthyboy::ParamValues::defaults();
    for (size_t i = 0; i < synthyboy::paramCount(); ++i)
        values.plain[i] = inst->paramMirror[i].load (std::memory_order_relaxed);
    inst->captureMixer (values);
    afterRead();
    // A save immediately after deleting/assigning a route must include pending metadata and curve resets.
    const auto edits = inst->externalMatrix.pendingEdits(inst->stateGeneration.load(std::memory_order_acquire));
    std::string state;
    if(edits.empty())
        state=synthyboy::saveState(values,inst->content);
    else
    {
        auto content=inst->content;
        for(const auto& edit:edits)synthyboy_mpc::ModSlotEdits::apply(content,edit);
        state=synthyboy::saveState(values,content);
    }
    // the shell's members in the order of state_chunk.h (program head, state, Play selectors, tab views, limiter, pad pressure last), written in one pass
    synthyboy_mpc::ChunkMembers m;
    m.program = static_cast<int> (inst->currentProgram.load (std::memory_order_relaxed));
    m.programName = currentProgramName (inst);
    m.localModIdentity=synthyboy_mpc::LocalModBus::identity(inst->localModNode);
    for (int g = 0; g < synthyboy_mpc::play::kGroups; ++g)
        m.playSel[g] = inst->playSel[g].load (std::memory_order_relaxed);
    for (int f = 0; f < synthyboy_mpc::tabview::kFields; ++f)
        m.tabView[f] = inst->tabViewState[f].load (std::memory_order_relaxed);
    m.outputLimiter = inst->outputLimiter.load (std::memory_order_relaxed);
    m.padPressure = inst->padPressure.load (std::memory_order_relaxed);
    m.padPressureAmount = inst->padPressureAmount.load (std::memory_order_relaxed);
    return synthyboy_mpc::composeStateChunk (state, m);
}

static std::string buildStateChunk (PluginInstance* inst)
{
    return captureStateChunk (inst, [] {});
}

// ---------------------------------------------------------------------------
// Apply a complete state to the engine and mirror
// ---------------------------------------------------------------------------

/** Applies a complete state. `audible` true: all of it, the engine's side included (the synchronous load: effSetChunk, an offline effSetProgram, and a program whose content is ready). `audible` false: everything the
    host and the project can see (the parameter mirror, the content of the state, the names), but nothing that reaches the engine or the overlay's copy of the content: a background program load applies that later
    (PluginInstance::finishProgramLoad). Returns the serial of this state change and the content publication counter after it (a background load needs both); every call moves the serial, which drops a program load
    that is still waiting for its content. */
template <class CommitShellState>
static std::pair<uint64_t, uint64_t> applyStateImpl (PluginInstance* inst, const synthyboy::ParamValues& values, synthyboy::StateContent&& content,
                                                      bool audible, CommitShellState commitShellState)
{
    inst->externalMatrix.invalidate();
    inst->clipShapeImport.invalidate();
    inst->ensureUserWavetableRootsFor (content);   // a file of the user wavetable folders: the drives are pack roots before the engine reads the reference (the lock below is not held yet)
    std::lock_guard<std::mutex> contentGuard (inst->contentMutex);
    struct LocalTransition { std::atomic<bool>& flag; explicit LocalTransition(std::atomic<bool>& f):flag(f){flag.store(true,std::memory_order_release);} ~LocalTransition(){flag.store(false,std::memory_order_release);} } transition(inst->localModTransition);
    const uint64_t serial = inst->programLoadSerial.fetch_add (1, std::memory_order_acq_rel) + 1;
    inst->programLoadPending.store (! audible, std::memory_order_release);
    const size_t count = synthyboy::paramCount();
    if (audible && inst->engine)
        inst->engine->readyContentFor (values.plain, count);   // not the audio thread: the tables the state names are built BEFORE its parameters are set, so index and table take effect together
    for (size_t i = 0; i < count; ++i)
    {
        inst->paramMirror[i].store(values.plain[i], std::memory_order_relaxed);
        inst->paramUndo[i].store (std::nanf (""), std::memory_order_relaxed);   // a whole new state: no "value before the last change" any more
    }
    inst->stageMixer (values);   // a preset / chunk without a mixer block clears the desired masks
    inst->refreshNativeMixerVisuals (false);
    inst->mixerVisualsDue.store (true, std::memory_order_release);
    inst->mixerHandlesDue.store (true, std::memory_order_release);   // the host's Mute / Solo handles follow the new masks
    bool namesChanged = false;
    for (int m = 0; m < synthyboy::kNumMacros; ++m)
        namesChanged = namesChanged || inst->content.macroNames[m] != content.macroNames[m];
    inst->content = std::move(content);
    inst->contentUndo.reset (synthyboy_mpc::curvesOf (inst->content));
    commitShellState();
    if (audible && inst->engine)
    {
        auto applied = values;
        inst->captureMixer (applied);
        inst->engine->setPresetParams (applied);
        try
        {
            inst->engine->setContent(inst->content);
            inst->engine->readyContent();   // not the audio thread: the built-in tables the state names are there before the next block (a table another thread is still making is waited for)
            inst->publishMixer();
        }
        catch (...)
        {
            // As in finishProgramLoad: the request must follow the stage also when the content could not be built.
        }
        inst->engine->beginPreset();    // the whole audible state is applied: the audio thread fades the old output out and swaps (IEngine::beginPreset)
    }
    else if (audible)
        inst->publishMixer();
    inst->scaleInput.store (PluginInstance::ScaleInputHidden);
    inst->oscSnapInput.bind (-1);
    if (audible)
        inst->publishOverlayContent();
    if (namesChanged)
        inst->macroNamesDue.store (true, std::memory_order_release);   // the display thread tells the host the names of the Q proxies are other now
    inst->externalMatrix.invalidate();
    inst->stateGeneration.fetch_add (1, std::memory_order_release);
    inst->clipShapeImport.invalidate();
    return { serial, inst->contentPublishSeq.load (std::memory_order_acquire) };
}

/** The state of effSetProgram, with the output stage settings of its preset. When the engine says the content is not ready and the use is real-time, the content is built on a job's thread and the audible part
    (the engine's parameters and content, the output limiter and trim) follows when it is ready; the previous preset sounds unchanged until then. Otherwise everything is applied before the call returns, as ever. */
static void applyProgramState (PluginInstance* inst, const synthyboy::ParamValues& values, synthyboy::StateContent&& content,
                               int program, bool limiterOn, float trimDb)
{
    const bool audible = ! inst->backgroundLoadWanted (values, content);
    synthyboy::StateContent loadingContent;
    if (! audible)
        loadingContent = content;
    const auto mark = applyStateImpl (inst, values, std::move (content), audible, [&] {
        inst->currentProgram.store (program, std::memory_order_relaxed);
        inst->setNoProgram (false, std::string());
        inst->playSelectFirstActiveOsc();
        inst->outputLimiter.store (limiterOn, std::memory_order_relaxed);
        inst->tierTrimDb.store (trimDb, std::memory_order_relaxed);
        if (audible)
        {
            inst->stageTierTrim();
            inst->applyOutputLimiter();
            synthyboy_mpc::noteDiagnostics().setTierTrimDb (trimDb);
        }
    });
    if (! audible)
        inst->startProgramLoad (mark.first, mark.second, values, loadingContent);
}

