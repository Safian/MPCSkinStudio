// SynthyBoy - MPC overlay: IInstanceView, one plugin instance as the overlay and the overlay pages of SynthyBoy see it. The generic half is mpckit::IInstance (kit/instance.h); this class adds what is SynthyBoy's: the
// live values of the engine, the content of the state, the Play selectors, the content browser, the pad pressure layer, the macro names. Split from curve_source.h: the filter curve (CurveSource) stays there.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../kit/instance.h"
#include "../kit/synthyboy_params.h"
#include "../native_fx_cells.h"
#include "../external_matrix_model.h"
#include "../clip_bridge_model.h"
#include "../native_fx_header.h"
#include "../native_fx_chain.h"
#include "../native_fx_bands.h"
#include "../native_play_env_lfo.h"
#include "../ui/clip_hold.h"
#include "synthyboy/content_state.h"
#include "synthyboy/content_store.h"
#include "synthyboy/engine.h"
#include "synthyboy/readout.h"
#include "synthyboy/state.h"
#include "synthyboy/wavetable_catalogue.h"

#include "../native_lfo_controls.h"
#include "../native_lfo_editor.h"
#include "../native_master_controls.h"
#include "../native_osc_controls.h"
#include "../native_osc_detail.h"
#include "../native_text.h"
#include "../native_play_osc.h"
#include "../native_voice_controls.h"

namespace synthyboy { namespace synth { struct ContentSet; } }
namespace synthyboy_mpc::nativeui::lfodetail { struct State; }
namespace synthyboy_mpc::nativeui::lfopick { struct State; }
namespace synthyboy_mpc::nativeui::oscdetail { struct State; }
namespace synthyboy_mpc::nativeui::targets { struct State; }

namespace synthyboy_mpc { namespace overlay {

struct OscContentSnapshot
{
    std::shared_ptr<const synthyboy::StateContent> state;
    std::shared_ptr<const synthyboy::synth::ContentSet> prepared;
};

/** One plugin instance as the overlay sees it: the generic half is mpckit::IInstance (kit/instance.h: param, writeParam, sampleRate, bpm, setQGroup, setQVirtual, takeQVirtual, qWriteCount, qStatus, setUiFullOpen,
    requestOverlayReport: the same signatures as before, documented there), this class adds what is SynthyBoy's (live values, content, the Play selectors, pad pressure, ...). All methods are called from the overlay
    thread while the instance is registered; they must be lock free. */
class IInstanceView : public mpckit::IInstance
{
public:
    /** Monotonic marker for a successful preset/chunk state load. UI pages use
        it to reset transient selection without mistaking ordinary knob edits
        for a new program. */
    virtual uint64_t stateGeneration() const noexcept { return 0; }
    virtual void requestExternalCatalog(int, const std::string&) {}
    virtual std::shared_ptr<const BridgeCatalog> externalCatalog() const {return {};}
    virtual void setExternalTarget(const synthyboy::ContentExternalTarget&, unsigned) {}
    /** Resolve pending external edits before committed content. */
    virtual synthyboy::ContentExternalTarget externalTarget (int slot) const
    {
        const auto c = content();
        if (c)
            if (const auto* t = c->externalTarget (slot))
                return *t;
        return {};
    }
    /** A slot whose old content is still being reset cannot be reused until publication. */
    virtual bool modSlotResetPending (int) const { return false; }
    /** Explicit route reset removes both external metadata and any imported source/AUX curve. */
    virtual void resetModSlotContent (int slot)
    {
        synthyboy::ContentExternalTarget empty;
        empty.slot = slot;
        setExternalTarget (empty, 0);
    }
    virtual bool externalModActive (int) const noexcept { return false; }
    virtual bool externalArmed(int) const noexcept {return false;}
    virtual ExternalBlock externalBlocked(int) const noexcept {return ExternalBlock::None;}
    virtual uint64_t requestClipShape() {return 0;}
    virtual uint64_t previewClipWrite(std::vector<synthyboy::ContentClipNote>) {return 0;}
    virtual uint64_t confirmClipWrite(uint64_t) {return 0;}
    virtual void cancelClipPreview() {}
    virtual std::shared_ptr<const ClipShapeResult> clipShapeResult() {return {};}
    bool externalTargetPresent(int slot) const noexcept
    {try {return externalTarget(slot).valid();}catch(...){return false;}}

    /** The parameter table of SynthyBoy as the kit's IParamSource (the same object for every instance). */
    const mpckit::IParamSource& params() const noexcept override { return mpckit::synthyboy_adapter::Params::get(); }
    /** The page-facing generic writes keep their old defaults (do nothing) for the instances that have no host to tell (tools, tests): the kit's interface has them pure. */
    void writeParam (int /*tableIndex*/, float /*normalised*/) noexcept override {}
    void setQGroup (const int* /*targets*/, int /*n*/) noexcept override {}
    /** The kit's opaque live block is SynthyBoy's LiveValues. */
    bool readLive (void* out, size_t bytes) const noexcept override { return out != nullptr && bytes == sizeof (synthyboy::LiveValues) && live (*static_cast<synthyboy::LiveValues*> (out)); }
    /** The live values of the engine (readout of the targets the overlay subscribed, the LFO phases, the envelope stages ...). false: the engine has not written any yet. */
    virtual bool live (synthyboy::LiveValues& out) const noexcept = 0;
    /** Current FX CPU budget status (IEngine::fxBudgetStatus): overModules / overSlots bitmasks of instances bypassed by the tier-low FX budget. */
    virtual bool fxBudgetStatus (synthyboy::FxBudgetStatus& /*out*/) const noexcept { return false; }
    /** True if the master stage safety knee was hit since the last poll (IEngine::takeClipFlag). Cleared on read. */
    virtual bool takeClipFlag() noexcept { return false; }
    /** The timed warning belongs to this instance. Only the overlay thread updates it. */
    bool pollMasterClip (double nowMs) noexcept
    {
        masterClipHold_.update (takeClipFlag(), nowMs);
        if (takeNativeMasterClipClear())
            masterClipHold_.clear();
        return masterClipHold_.active (nowMs);
    }
    virtual bool takeNativeMasterClipClear() noexcept { return false; }
    virtual void setNativeMasterOutput (const nativeui::master::OutputReadout&) noexcept {}
    /** The Mixer page is on screen: the engine measures the source strips (LiveValues::stripPeak[0 .. 6]) for the next moments (IEngine::requestMeters). Called every update of that page; lock free. */
    virtual void requestMeters() noexcept {}
    /** Native Mixer widgets receive the same live level and peak hold as the overlay. */
    virtual bool nativeMixerCellsAvailable() const noexcept { return false; }
    virtual void setNativeMixerStereoMeter (int /*strip*/, const float* /*sixFields*/) noexcept {}
    /** The native Mixer strips are on screen (and no destination list covers them): meter updates and Mixer-specific native input are active; the host retains the read-only solo/mute presentation separately. */
    virtual void setNativeMixerActive (bool /*active*/) noexcept {}
    /** One display frame per visible standalone Env selector cell. */
    virtual void setNativeEnvEditor (bool /*active*/, const nativeui::FxCell* /*fields*/) noexcept {}
    /** The Env tab was left: the cells stay readable, nothing is written until the next publish (page-load pattern rule 6). */
    virtual void suspendNativeEnvEditor() noexcept { setNativeEnvEditor (false, nullptr); }
    /** The number of tags the Env tab shows (0..3): the read-only tag-count gate of the skin. */
    virtual void setNativeEnvTagCount (int /*shown*/) noexcept {}
    /** Display text for TARGETS. The normalized button action stays independent of the routed destination count. */
    virtual void setNativeEnvTargetCount (int /*count*/) noexcept {}
    virtual bool takeNativeEnvField (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    virtual bool nativeLfoControls() const noexcept { return false; }
    virtual void setNativeLfoState (const nativeui::lfo::ViewState&) noexcept {}
    virtual bool takeNativeLfo (const nativeui::lfo::ViewState&, int /*field*/, float& /*value*/) noexcept { return false; }
    virtual bool nativeLfoShapeEditor() const noexcept { return false; }
    virtual void setNativeLfoEditor (const nativeui::lfoeditor::State&) noexcept {}
    virtual bool takeNativeLfoEditor (const nativeui::lfoeditor::State&, int /*field*/, float& /*value*/) noexcept { return false; }
    virtual bool nativeLfoShapeDetails() const noexcept { return false; }
    virtual void setNativeLfoDetail (const nativeui::lfodetail::State&) noexcept {}
    virtual bool takeNativeLfoDetail (const nativeui::lfodetail::State&, int /*field*/, float& /*value*/) noexcept { return false; }
    /** The host choices of the LFO (native_lfo_pick.h): the plugin publishes the current indexes and takes the index the host applied. */
    virtual bool nativeLfoPick() const noexcept { return false; }
    virtual void setNativeLfoPick (const nativeui::lfopick::State&) noexcept {}
    virtual bool takeNativeLfoPick (const nativeui::lfopick::State&, int /*field*/, float& /*value*/) noexcept { return false; }
    virtual bool nativePlayEnvLfoControls() const noexcept { return false; }
    virtual uint64_t nativePlayEnvLfoRevision() const noexcept { return 0; }
    virtual void setNativePlayEnvLfo (const nativeui::playenvlfo::State&) noexcept {}
    virtual void suspendNativePlayEnvLfo() noexcept { setNativePlayEnvLfo ({}); }
    virtual bool takeNativePlayEnvLfo (const nativeui::playenvlfo::State&, int /*field*/, float& /*value*/) noexcept { return false; }
    virtual void setNativeFxCells (int /*layout*/, const nativeui::FxCell* /*cells*/) noexcept {}
    virtual bool takeNativeFxCell (int /*slot*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    virtual void setNativeFxChoices (const nativeui::ChoiceSlot* /*choices*/, int /*count*/) noexcept {}
    virtual bool takeNativeFxChoice (int /*index*/, const nativeui::ChoiceSlot& /*expected*/, float& /*value*/) noexcept { return false; }
    virtual void setNativeFxHeader (const nativeui::fxheader::State&) noexcept {}
    virtual bool takeNativeFxHeader (int /*field*/, const nativeui::fxheader::State&, float& /*value*/) noexcept { return false; }
    virtual void setNativeFxChain (const nativeui::fxchain::State&) noexcept {}
    virtual bool takeNativeFxChain (int /*field*/, const nativeui::fxchain::State&, float& /*value*/) noexcept { return false; }
    /** The FX CPU marker flags (native_fx_cpu.h): bit i = chain tile i (0 .. 7) is bypassed by the FX CPU budget, bit 8 = the effect of the open panel is; the skin gates its marker pictures on them. */
    virtual void setNativeFxCpu (uint32_t /*bits*/) noexcept {}
    /** The Osc wave view radio group (kOscWaveViewShown) is on screen: the root page shows a wavetable display. */
    virtual void setNativeOscWaveViewShown (bool /*shown*/) noexcept {}
    virtual void setNativeFxBands (const nativeui::fxbands::State&) noexcept {}
    virtual bool takeNativeFxBands (int /*handle*/, const nativeui::fxbands::State&, float& /*value*/) noexcept { return false; }
    /** The FX tab was left: all four FX banks + choices stay readable while writes are disarmed (page-load pattern rule 6). */
    virtual void suspendNativeFx() noexcept {}
    virtual void setNativeFilterControls (int /*view*/, const nativeui::FxCell* /*cells*/, const float* /*curveValues*/, const int* /*indicators*/) noexcept {}
    virtual bool takeNativeFilterSlot (int /*slot*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    virtual bool nativeMacroTargetsSupported() const noexcept { return false; }
    virtual void publishNativeMacroTargets (bool) noexcept {}
    virtual int takeNativeMacroTarget() noexcept { return -1; }
    virtual bool nativeModTargetsSupported() const noexcept { return false; }
    virtual void publishNativeModTargets (const nativeui::targets::State&) noexcept {}
    virtual void hideNativeModTargets (const void*) noexcept {}
    virtual bool takeNativeModTarget (const nativeui::targets::State&, int, float&) noexcept { return false; }
    virtual bool nativePzToolbarSupported() const noexcept { return false; }
    virtual void setNativePzToolbar (int /*filter*/, int /*availability*/) noexcept {}
    virtual bool takeNativePzAction (int /*filter*/, int& /*action*/) noexcept { return false; }
    virtual void setNativeOscState (const nativeui::osc::ViewState&) noexcept {}
    virtual bool takeNativeOsc (const nativeui::osc::ViewState&, int /*field*/, int& /*choice*/) noexcept { return false; }
    virtual bool nativeOscSettingsSupported() const noexcept { return false; }
    virtual void setNativeOscSettings (int /*source*/, int /*view*/, const nativeui::FxCell* /*fields*/) noexcept {}
    virtual bool takeNativeOscSetting (int /*field*/, const nativeui::FxCell&, float& /*value*/) noexcept { return false; }
    virtual void setNativeOscAbcState (int /*warpMask*/, const char* /*sourceLabel*/) {}
    virtual bool nativeOscDetailSupported() const noexcept { return false; }
    virtual void setNativeOscDetail (const nativeui::oscdetail::State&) noexcept {}
    virtual bool takeNativeOscDetail (const nativeui::oscdetail::State&, int, float&) noexcept { return false; }
    virtual void setNativeOscDetailMenu (int) noexcept {}
    virtual void suspendNativeOsc() noexcept
    {
        setNativeOscState ({});
        setNativeOscSettings (0, nativeui::osc::SettingsHidden, nullptr);
        setNativeOscAbcState (0, "");
        setNativeOscDetail ({});
    }
    virtual void suspendNativeOscRoot (const nativeui::osc::ViewState&, nativeui::osc::SettingsView,
                                       const nativeui::FxCell*, int /*warpMask*/, const char* /*sourceLabel*/,
                                       const nativeui::oscdetail::State&) noexcept
    {
        suspendNativeOsc();
    }
    virtual void setNativeMasterView (nativeui::master::View /*view*/) noexcept {}
    virtual void leaveNativeMasterView (nativeui::master::View /*returnPanel*/) noexcept { setNativeMasterView (nativeui::master::Hidden); }
    virtual bool masterScaleInputActive() const noexcept { return false; }
    virtual int takeMasterScaleRoot() noexcept { return -1; }
    virtual bool nativeVoiceSequenceControls() const noexcept { return false; }
    virtual void setNativeVoiceState (const nativeui::voice::ViewState&) noexcept {}
    virtual bool takeNativeVoice (const nativeui::voice::ViewState&, int, float&) noexcept { return false; }
    virtual void setNativeModMatrix (int /*view*/, const nativeui::FxCell* /*fields*/, const int* /*rows*/) noexcept {}
    virtual bool takeNativeModField (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    /** read-only live modulation dot of each matrix row (nativeui::mod::kRows flags, 1 = the slot is moving its destination now); nullptr clears every dot. */
    virtual void setNativeModLive (const bool* /*on*/) noexcept {}
    virtual void setNativeModNavigation (int /*mode*/, int /*source*/, int /*destination*/, const nativeui::FxCell* /*fields*/) noexcept {}
    virtual bool takeNativeModNavigation (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    virtual void setNativeModDetailNavigation (const nativeui::FxCell* /*fields*/) noexcept {}
    virtual bool takeNativeModDetailNavigation (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    /** The Mod tab was left (page-load pattern rule 6): the three Mod banks stay readable, writes are disarmed and the input revisions renewed. */
    virtual void suspendNativeMod() noexcept {}
    virtual void setNativeModBoard (int /*gate*/, const nativeui::FxCell* /*fields*/) noexcept {}
    virtual bool takeNativeModBoard (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    /** The text lines of the Mod page (nativeui::nativetext::Line) the host skin shows with native Labels. */
    virtual void setNativeText (int /*line*/, const char* /*text*/) noexcept {}
    /** The text lines of the Macros tab (nativeui::nativetext::MacroLine): the names of the sixteen cards. */
    virtual void setNativeMacroText (int /*line*/, const char* /*text*/) noexcept {}
    /** The gate of the Macros tab: true while the targets, the add-target list or the rename keyboard is open (the native cards and texts of the cards page are hidden by it). */
    virtual void setNativeMacroSubpage (bool /*open*/) noexcept {}
    /** The native text keyboard of the skin (components/native/keyboard): `context` 0 closes it, 1..16 names macro 1..16, 17 / 18 the LFO shape name (textentry::kCtx*); `title` is the host display string of the context, `text` (caret included) the one of the text parameter. */
    virtual void setNativeTextEntry (int /*context*/, const char* /*title*/, const char* /*text*/) noexcept {}
    /** The next key code the host wrote into "TextEdit Key" (debounced, textentry::kKey*), 0 when there is none. */
    virtual int takeNativeTextKey() noexcept { return 0; }
    /** Forgets the keys queued so far (the keyboard opens). */
    virtual void clearNativeTextKeys() noexcept {}
    /** The latest list code a radio Button of the Play page wrote into "Play List" (debounced, nativeui::choicelist::ChoiceList::PlayCode), 0 when there is none; the Play page opens that list (play_view.h). */
    virtual int takePlayListRequest() noexcept { return 0; }
    /** The names of the rows of the list the modulation picker's native cells show (the file browsers and the source of a new modulation of the oscillator pages); nullptr: the picker's own names. */
    virtual void setNativeListText (const nativeui::nativetext::ListPage* /*page*/) noexcept {}
    /** The exact 0/1 state of the open list page (which rows open a deeper level, whether the header shows the back arrow, whether PREVIOUS / NEXT have a page). */
    virtual void setNativeListState (const nativeui::liststate::State& /*state*/) noexcept {}
    /** The twelve notes of the transpose snap as native toggle cells: `fields` the 13 cells of nativeui::kNoteMask (the gate last), `shown` false hides them. */
    virtual void setNativeNoteMask (bool /*shown*/, const nativeui::FxCell* /*fields*/) noexcept {}
    virtual void bindOscSnapInput (int /*target*/) noexcept {}
    virtual void armOscSnapInput (int /*target*/, bool /*armed*/) noexcept {}
    virtual uint16_t takeOscSnapInput (int /*target*/) noexcept { return 0; }
    virtual bool takeNativeNoteMask (int /*field*/, const nativeui::FxCell& /*expected*/, float& /*value*/) noexcept { return false; }
    /** true while a wavetable the current program names is still being built (the sound is the table the oscillator had until then): the overlay pages show a thin amber bar at the top of the tab. */
    virtual bool tablesLoading() const noexcept { return false; }
    /** The content of the state (custom LFO shapes, user wavetables, remap curves): a snapshot that stays valid while the pointer is held; changes when the state changes. */
    virtual std::shared_ptr<const synthyboy::StateContent> content() const { return nullptr; }
    virtual OscContentSnapshot oscContent() const { return { content(), nullptr }; }
    virtual const synthyboy::IContentStore* contentStore() const noexcept { return nullptr; }
    virtual bool nativePlayOscControls() const noexcept { return false; }
    virtual uint64_t playOscSelectionRevision() const noexcept { return 0; }
    virtual void setNativePlayOsc (const nativeui::playoscui::State&, const char* /*sourceName*/) noexcept {}
    virtual void suspendNativePlayOsc() noexcept { setNativePlayOsc ({}, ""); }
    virtual bool takeNativePlayOsc (const nativeui::playoscui::State&, int /*field*/, float& /*value*/) noexcept { return false; }
    /** The instance the Play page shows in panel `group` (0 oscillator 1 .. 5: Sub, A, B, C, Noise (play_osc.h), 1 envelope 1 .. 6, 2 LFO 1 .. 10): the plugin parameters "Play Osc", "Play Env", "Play LFO". 1 when the instance has none. */
    virtual int playSelection (int /*group*/) const noexcept { return 1; }
    /** The overlay compact view sets the oscillator selector of the Play page (1 .. 5: Sub, A, B, C, Noise) like the host's own widget (saved in the chunk, the proxies and the host follow). */
    virtual void setPlaySelection (int /*group*/, int /*instance*/) noexcept {}
    /** The chunk-only view state of the merged tabs (`mpcTabView`, no host parameter, no engine parameter): `what` kTabViewRnd = the random LFO being edited (0 = a standard LFO, 1 .. 4),
        kTabViewWaveView = oscillator wavetable display view (0 = 2D: the current wave only, 1 = STACK: the frames stacked with an offset; one icon button each on the OSC page). Default 0. A project reload (effSetChunk) restores them, a chunk without them gives 0; a program change leaves them. Lock free.
        The Env and LFO selections themselves are the Play selectors (playSelection (1) / (2)): the tab and the Play page share them. */
    static constexpr int kTabViewRnd = 0, kTabViewWaveView = 1, kTabViewFields = 2;
    /** The key (which 1: 0 .. 127) and the velocity (which 0: 1 .. 127) of the last note-on the plugin received, -1 until a note was played: the live x marker of the NOTE / VELO curve editors (x = key / 127, velocity / 127, the
        engine's scale). One atomic per source fed from the MIDI the plugin already gets (effProcessEvents); lock free, no allocation on the MIDI thread. */
    virtual int lastPlayed (int /*which*/) const noexcept { return -1; }
    virtual int tabView (int /*what*/) const noexcept { return 0; }
    virtual void setTabView (int /*what*/, int /*value*/) noexcept {}
    /** Which of the Play page's envelope / LFO selectors was touched last: 0 none yet, 1 envelope, 2 LFO (the modulation source the overlay pages treat as "selected"). */
    virtual int playLastSelector() const noexcept { return 0; }
    /** The places the content browser of the oscillator UI starts from (label, absolute folder): the plugin offers the ones that exist on this machine (the SD card, its own content folder, the USB drives).
        Fills `out` (cleared first). Empty: this instance cannot load content. */
    struct ContentRoot { std::string label, path, hidden; };   // hidden: a folder below the root that is not listed (the plugin's own store), else empty
    virtual void contentRoots (std::vector<ContentRoot>& out) const { out.clear(); }
    /** Asks the instance to load a file into oscillator `osc` (1 .. 3): kind 1 = a WAV sample (the sample of the granular oscillator), kind 2 = an instrument for the multisample oscillator (an SFZ file, or a
        WAV that becomes one zone over the keyboard). The load happens off the overlay thread (the plugin's display thread: reading, decoding, the content store, the engine); the result is the
        content () of a later moment and `contentLoad`. Called from the overlay thread; it only stores the request. */
    virtual void requestContent (int /*osc*/, int /*kind*/, const std::string& /*path*/) {}
    /** The state of the last load: 0 none yet, 1 loading, 2 done, 3 failed (`message` gets the reason when it is not null). */
    virtual int contentLoad (std::string* /*message*/) const { return 0; }
    /** The wavetable browser (overlay/wavetable_browser.h): where the catalogue looks for tables, the installed packs and the roots that may hold SynthyBoy/Wavetables (wavetable_catalogue.h). Called from the overlay thread when the
        browser opens. Empty (the default): the browser lists the built-in tables only. */
    virtual void wavetableSources (synthyboy::CatalogueSources& out) const { out = synthyboy::CatalogueSources {}; }
    /** Asks the instance to load the wavetable FILE `ref` (pack, file; the SHA-256 is computed by the instance) as the table of oscillator `osc` (1 .. 3): the display thread reads and checks the file, puts the reference into the content,
        gives it to the engine and then sets oscN.wavetable to "Preset table"; the old table plays until the new one is built. The latest request wins. The result is `contentLoad` (3 = refused, with "not a wavetable file: <reason>") and
        content () of a later moment. Called from the overlay thread; it only stores the request. */
    virtual void requestWavetable (int /*osc*/, const synthyboy::ContentFileRef& /*ref*/) {}
    /** Withdraws a wavetable FILE request of oscillator `osc` (1 .. 3) that is still queued or decoding, so that it cannot set oscN.wavetable to "Preset table" after a newer built-in choice. Called from the overlay
        thread right before it writes a built-in table; a sample or instrument request is kept. */
    virtual void cancelWavetable (int /*osc*/) {}
    /** The steps the Q knob of oscillator `osc` made while its table is a file (-1 / +1 summed since the last call; the Q knob of the stepper does not move the parameter then): the overlay loads the previous / next file of the
        category for them. Lock free, 0 when there are none. */
    virtual int takeWavetableSteps(int /*osc*/) noexcept { return 0; }
    /** Begins / ends a parameter edit gesture from the overlay thread so the host records one Undo step (audioMasterBeginEdit / audioMasterEndEdit). */
    virtual void beginParamEdit (int /*tableIndex*/) noexcept {}
    virtual void endParamEdit (int /*tableIndex*/) noexcept {}

    /** The overlay LFO page writes the DRAWN shape of LFO `lfo` (1 .. 10) into the content of the state (a shape with 2 .. 128 points, the loop point, the smooth flag): a request, applied by the plugin's display
        thread (the engine gets the new content, the chunk keeps it, content () shows it a moment later); a newer request for the same LFO replaces an older one that was not applied yet. Called from the overlay
        thread; it only stores the request. */
    virtual void setLfoShape (int /*lfo*/, const synthyboy::ContentLfoShape& /*shape*/, bool /*final*/ = true) {}
    /** The overlay NOTE / VELO curve editor writes the curve of the source `which` (0 velocity, 1 note) into the content of the state (content.curves.velocity / .note: 2 .. 64 points of x, y, power with ascending x; an EMPTY vector
        is the identity): a request, applied by the plugin's display thread exactly like setLfoShape (the engine gets the new content, the chunk keeps it, content () shows it a moment later; a newer request for the same source
        replaces an older one that was not applied yet; a curve the content validation would refuse is not applied). There is no engine parameter for the points; the two legato keys are ordinary parameters (writeParam). Called from the
        overlay thread; it only stores the request. */
    virtual void setScalarCurve (int /*which*/, const std::vector<synthyboy::ContentPoint>& /*points*/, bool /*final*/ = true) {}
    /** A drawn PZ response for F1 / F2. A queued edit belongs to the preset in which it was made. */
    virtual void setFilterCurve (int /*filter*/, const std::vector<synthyboy::ContentFilterCurvePoint>& /*points*/, uint64_t /*generation*/, bool /*final*/ = true) {}
    /** The plugin-wide pad pressure layer (shell parameters "Pad Pressure" and "Pad Pressure Amount"): fills `on` and `percent` (0 .. 100) and returns true, false when this instance has none
        (the Master page then shows the two controls disabled). Lock free. */
    virtual bool padPressure (bool& /*on*/, float& /*percent*/) const noexcept { return false; }
    /** The Master page sets the layer (the instance applies it to its settings and to the engine, the chunk keeps it). Lock free. */
    virtual void setPadPressure (bool /*on*/, float /*percent*/) noexcept {}
    /** The output limiter of the plugin (Master page, OUTPUT block, "LIMIT"): fills `on` with the state the output stage runs and returns true, false when this
        instance has none (the toggle is then disabled). Lock free. */
    virtual bool outputLimiter (bool& /*on*/) const noexcept { return false; }
    /** The Master page switches the limiter (the instance applies it to its output stage, the chunk keeps it). Lock free. */
    virtual void setOutputLimiter (bool /*on*/) noexcept {}
    /** The overlay Macros page names macro `macro` (0 .. 15): `name` is cleaned and cut (synthyboy::sanitizeMacroName), "" is the default name. A request, applied by the plugin's display thread
        (the state's content, the chunk and content () show it a moment later; the host is told the names of the Q proxies changed); a newer request for the same macro replaces an older one that was
        not applied yet. Called from the overlay thread; it only stores the request. */
    virtual void setMacroName (int /*macro*/, const std::string& /*name*/) {}
    virtual void setMacroName (int macro, const std::string& name, uint64_t generation)
    {
        if (stateGeneration() == generation)
            setMacroName (macro, name);
    }
    /** Appends the voice and held key diagnostics of the instance to the status file (voices_active, voices_released, voices_sustaining, held_keys, held_lowest, held_highest, orphan_voices,
        note_ons, note_offs, note_offs_unmatched, voices_stolen, sustain_pedal, sound_off_requests): atomics the audio thread updates, no lock; nothing when the engine has none. */
    virtual void voiceStatus (std::string& /*out*/) const {}
    /** The kit's diagnostics of an instance are SynthyBoy's voice status. */
    void diagnostics (std::string& out) const override { voiceStatus (out); }
    /** The content the sound of this instance needs and does not have (IEngine::missingContent () bits; 0 = nothing missing). The oscillator page shows "content missing: ..." from it (the text is the page's). Lock free. */
    virtual unsigned missingContent() const noexcept { return 0; }

private:
    ui::ClipHold masterClipHold_;
};

}} // namespace synthyboy_mpc::overlay
