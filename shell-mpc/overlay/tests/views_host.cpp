// SynthyBoy - MPC overlay tests: the views (data -> expected values and pixels with fakes) and the controller with several views (which view is on screen, the plane follows it,
// the readout targets, the counters, no redraw when nothing changes).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>
#include <unistd.h>

#include "../../../core/engine/osc/content_set.h"   // the test builds a decoded content of its own
#include "fakes.h"
#include "fixtures/test_layout.h"
#include "../gpu/cell_cache.h"
#include "../gpu/cell_plan.h"
#include "../../tab_view.h"
#include "../../host_param_map.h"
#include "../../external_matrix.h"
#include "synthyboy/state.h"
#include "synthyboy/content_store.h"
#include "synthyboy/engine.h"
#include "synthyboy/filter_response.h"
#include "synthyboy/lfo_display.h"
#include "synthyboy/osc_cycle.h"
#include "synthyboy/readout.h"

using namespace ovt;

namespace
{
struct Plain
{
    FakeInstance inst;
    CpuCurveRenderer renderer;
};

ViewInput input (FakeInstance& inst, const synthyboy::LiveValues* live, const float* targets, double now)
{
    ViewInput in;
    in.instance = &inst;
    in.live = live;
    in.targets = targets;
    in.nowMs = now;
    return in;
}

uint32_t px (const std::vector<uint32_t>& cv, int w, int x, int y) { return cv[static_cast<size_t> (y) * static_cast<size_t> (w) + static_cast<size_t> (x)]; }
bool isAccent (uint32_t p) { return (p >> 24) == 255 && ((p >> 16) & 255) > 0xf0 && ((p >> 8) & 255) < 0x80; }
bool isWhite (uint32_t p) { return (p >> 24) == 255 && ((p >> 16) & 255) > 0x90 && ((p >> 8) & 255) > 0x90 && (p & 255) > 0x90; }   // the cursor: white at 60 % over the dark background

/** The rows of accent coloured (line) pixels of column x: first and last, -1 when none. */
void lineRows (const std::vector<uint32_t>& cv, int w, int h, int x, int& first, int& last)
{
    first = last = -1;
    for (int y = 0; y < h; ++y)
        if (isAccent (px (cv, w, x, y)))
        {
            if (first < 0) first = y;
            last = y;
        }
}

int countIf (const std::vector<uint32_t>& cv, bool (*f) (uint32_t)) { int n = 0; for (uint32_t p : cv) n += f (p); return n; }
}

// The ONE source list of an oscillator (osc_ui.h "the ONE source list"): a fake instance with one content root that logs every write in order (the parameters by key, the content requests).
struct PickerInstance : FakeInstance
{
    std::string root;
    std::vector<std::string> log;
    std::shared_ptr<const synthyboy::StateContent> contentState;
    std::array<float, 10> qVirt {};
    std::array<bool, 10> qVirtPending {};
    std::shared_ptr<const synthyboy::StateContent> content() const override { return contentState; }
    void contentRoots (std::vector<ContentRoot>& out) const override { out.assign (1, ContentRoot { "TEST", root, {} }); }
    void requestContent (int osc, int kind, const std::string& path) override { log.push_back ("content " + std::to_string (osc) + " " + std::to_string (kind) + " " + path.substr (root.size())); }
    void setQVirtual (int id, float v) noexcept override { if (id >= 0 && id < 10) qVirt[static_cast<size_t> (id)] = v; }
    bool takeQVirtual (int id, float& v) noexcept override
    {
        if (id < 0 || id >= 10 || ! qVirtPending[static_cast<size_t> (id)])
            return false;
        qVirtPending[static_cast<size_t> (id)] = false;
        v = qVirt[static_cast<size_t> (id)];
        return true;
    }
    void pushQVirtual (int id, float v) noexcept { qVirt[static_cast<size_t> (id)] = v; qVirtPending[static_cast<size_t> (id)] = true; }
    void writeParam (int i, float norm) noexcept override
    {
        FakeInstance::writeParam (i, norm);
        log.push_back (std::string (synthyboy::paramTable()[i].key) + "=" + std::to_string (static_cast<int> (std::lround (param (i)))));
    }
};

int main()
{
    synthyboy_mpc::nativeui::choicelist::ChoiceList::openGuardMs() = 0.0;   // the views are tapped right after they publish a list: no opening guard in these tests (the guard has its own check in choice_list_host)
    {
        modmodel::Matrix matrix;
        matrix.place ({0, 0, 1280, 600});
        matrix.setSlotData (0, "LFO 1", "Cutoff", .5, 1, 1);
        matrix.setSlotData (1, "LFO 2", "Level", .5, 2, 2);
        matrix.refresh();
        matrix.selectRow (1);
        matrix.setFilterMode (modmodel::Matrix::FilterSource);
        matrix.setSourceFilterChoice (2);
        check (matrix.selectedSlot() == 1, "Mod filter preserves the selected slot identity");
        matrix.setSlotData (1, "LFO 2", "Level", .5, 2, 2, true);
        matrix.refresh();
        check (matrix.bypassedAtWindowIndex (0) && matrix.selectedSlot() == 1, "Mod bypass preserves selected route");
        const auto cells = matrix.cells (0);
        check (cells.source.w == 220 && cells.dest.w == 288 && cells.amount.w == 420, "Mod wide native matrix geometry");
        check (matrix.isNativeControl (cells.amount.x + 1, cells.amount.y + 1), "Mod bypass leaves amount editable");
        matrix.setSourceFilterChoice (3);
        check (matrix.selectedSlot() == -1, "Mod empty filter has no Q target");
    }
    {
        PickerInstance inst;
        const auto sp = synthyboy::modSlotParams (0);
        uibind::writePlain (inst, sp.source, 1);
        uibind::writePlain (inst, sp.auxOutput, 0);
        check (uibind::freeSlot (inst) == 0, "Mod incomplete route is reusable");
        uibind::resetModSlot (inst, 0);
        check (inst.param (sp.source) == 0 && inst.param (sp.auxOutput) == uibind::info (sp.auxOutput).def,
               "Mod reset restores auxiliary scale and removes route");
    }
    {
        namespace n = synthyboy_mpc::nativeui::mod;
        namespace nd = synthyboy_mpc::nativeui::moddetail;
        namespace host = synthyboy_mpc::hostmap;
        struct MatrixAuditInstance : PickerInstance
        {
            std::array<synthyboy_mpc::nativeui::FxCell, n::kFields> fields {};
            std::array<synthyboy_mpc::nativeui::FxCell, nd::kHandles> nav {};
            std::array<bool, n::kRows> dots {};
            void setNativeModMatrix (int, const synthyboy_mpc::nativeui::FxCell* cells, const int*) noexcept override
            { if (cells) std::copy_n (cells, n::kFields, fields.begin()); }
            void setNativeModDetailNavigation (const synthyboy_mpc::nativeui::FxCell* cells) noexcept override
            { if (cells) std::copy_n (cells, nd::kHandles, nav.begin()); }
            void setNativeModLive (const bool* on) noexcept override
            { if (on) std::copy_n (on, n::kRows, dots.begin()); else dots.fill (false); }
            bool externalModActive (int slot) const noexcept override { return slot == 0; }
        };
        MatrixAuditInstance inst;
        std::set<int> unique;
        bool valid = true, reset = true;
        for (int slot = 0; slot < synthyboy::kNumModSlots; ++slot)
        {
            const auto sp = synthyboy::modSlotParams (slot);
            for (int p : sp.indices())
            {
                valid &= p >= 0 && p < static_cast<int> (synthyboy::paramCount()) && unique.insert (p).second;
                if (p >= 0)
                    uibind::writePlain (inst, p, synthyboy::paramTable()[p].max);
            }
            uibind::resetModSlot (inst, slot);
            for (int p : sp.indices())
                reset &= std::abs (inst.param (p) - synthyboy::paramTable()[p].def) < 0.001f;
        }
        check (valid && unique.size() == 64 * 16, "Mod all 1024 slot fields have unique valid engine indices");
        check (reset, "Mod every field in every slot resets to its declared default");
        const auto sp = synthyboy::modSlotParams (0);
        uibind::writePlain (inst, sp.source, 1);
        uibind::writePlain (inst, sp.destination, 1);
        ModUi mod; UiStack stack; stack.openFull (ModUi::kElementPage);
        page::Input in {}; in.instance = 1;
        mod.update (inst, stack, 10.0, in);
        mod.openSlotDetail (0, stack);
        mod.update (inst, stack, 20.0, in);
        std::set<int> bound;
        for (int i = 0; i < n::kDetailFields; ++i)
            if (inst.fields[n::kDetail + i].target >= 0) bound.insert (inst.fields[n::kDetail + i].target);
        for (int field : {nd::Source, nd::Target, nd::AuxSource})
            bound.insert (inst.nav[field].target);
        uibind::writePlain (inst, sp.delaySync, 1);
        mod.update (inst, stack, 30.0, in);
        bound.insert (inst.fields[n::kDetail + n::Delay].target);
        const auto indices = sp.indices();
        check (std::all_of (indices.begin(), indices.end(), [&] (int p) { return bound.count (p) != 0; }),
               "Mod all sixteen engine fields bind through native detail and both delay modes");
        bool hostBindings = true;
        for (int i = 0; i < n::kDetailFields; ++i)
            hostBindings &= host::internalToHost (host::kNativeUiBase + synthyboy_mpc::nativeui::kModFields + n::kDetail + i) >= 0;
        for (int f : {nd::Source, nd::Target, nd::AuxSource})
            hostBindings &= host::internalToHost (host::kNativeUiBase + synthyboy_mpc::nativeui::kModDetailControl + f) >= 0;
        for (int i = 0; i < 16; ++i)
            hostBindings &= host::internalToHost (host::kQBase + i) >= 0;
        check (hostBindings, "Mod native detail and Q proxy handles are exposed to the MPC host");
        auto content = std::make_shared<synthyboy::StateContent>();
        synthyboy::ContentExternalTarget ext; ext.slot = 0; ext.track = 2; ext.target = "plug"; ext.parameter = 4; ext.trackName = "Test FX"; ext.parameterName = "Cutoff";
        content->externalTargets.push_back (ext); inst.contentState = content;
        uibind::writePlain (inst, sp.destination, 0);
        mod.update (inst, stack, 40.0, in);
        check (std::find (inst.qGroup, inst.qGroup + 16, sp.auxSource) == inst.qGroup + 16
               && std::find (inst.qGroup, inst.qGroup + 16, sp.stereo) == inst.qGroup + 16,
               "Mod external detail cannot bind unsupported AUX source or stereo Q controls");
        stack.back();
        mod.update (inst, stack, 50.0, in);
        check (inst.dots[0] && std::find (inst.qGroup, inst.qGroup + 16, sp.auxSource) == inst.qGroup + 16,
               "Mod external matrix shows accepted contribution without engine live data and restricts AUX Q");
        ModRowsPage rows {ModRowsPage::Kind::Modulations};
        uibind::RowsWindow window;
        window.count = window.total = 1;
        window.routes[0] = { 3, 1 };
        uibind::ModRow routes[ModRowsPage::kPerPage] {};
        check (uibind::loadRows (rows, routes, window, "TEST", 0xffffffu, false) && ! uibind::loadRows (rows, routes, window, "TEST", 0xffffffu, false),
               "Mod rows load once and an unchanged window is not loaded again");
        window.routes[0].source = 2;
        check (uibind::loadRows (rows, routes, window, "TEST", 0xffffffu, false), "Mod rows with identical text but different source identity reload");
    }
    {
        using Bridge = synthyboy_mpc::ExternalMatrixBridge;
        using Edits = synthyboy_mpc::ModSlotEdits;
        struct DeferredInstance : PickerInstance
        {
            Bridge bridge;
            uint64_t generation = 7;
            uint64_t stateGeneration() const noexcept override { return generation; }
            bool modSlotResetPending (int slot) const override { return bridge.resetPending (slot, generation); }
            void setExternalTarget (const synthyboy::ContentExternalTarget& t, unsigned project) override
            { bridge.edit ({t, project, generation}); }
            void resetModSlotContent (int slot) override
            {
                synthyboy::ContentExternalTarget none; none.slot = slot;
                bridge.edit ({none, 0, generation, true});
            }
            synthyboy::ContentExternalTarget externalTarget (int slot) const override
            { return bridge.pendingTarget (slot, generation, [&] { return IInstanceView::externalTarget (slot); }); }
        };
        DeferredInstance inst;
        auto initial = std::make_shared<synthyboy::StateContent>();
        synthyboy::ContentModCurve curve;
        curve.slot = 1; curve.points = {{0, 0, 0}, {1, 1, 0}}; curve.auxPoints = curve.points;
        initial->modCurves.push_back (curve);
        curve.slot = 64; initial->modCurves.push_back (curve);
        inst.contentState = initial;
        const auto sp = synthyboy::modSlotParams (0);
        uibind::writePlain (inst, sp.source, 1);
        uibind::writePlain (inst, sp.destination, 1);
        uibind::resetModSlot (inst, 0);
        check (!inst.bridge.enabled() && inst.bridge.pendingEdits (7).size() == 1
               && inst.bridge.pendingEdits (7)[0].clearCurves,
               "Mod internal deletion queues content reset even with bridge disabled");
        auto deletion = inst.bridge.pendingEdits (7);
        synthyboy::ContentExternalTarget external {0, 2, 4, "plug", "Test FX", "Cutoff"};
        uibind::writePlain (inst, sp.source, 1);
        inst.setExternalTarget (external, 7);
        check (inst.externalTargetPresent (0) && inst.externalTarget (0) == external
               && uibind::freeSlot (inst) == 1,
               "Mod pending external assignment reserves slot before committed publication");
        auto latest = inst.bridge.pendingEdits (7);
        check (latest.size() == 1 && latest[0].clearCurves && latest[0].target == external,
               "Mod coalescing delete then assign preserves both curve reset and latest target");
        auto saved = *initial;
        for (const auto& e : latest) Edits::apply (saved, e);
        check (saved.modCurves.size() == 1 && saved.modCurves.front().slot == 64
               && saved.externalTarget (0) && *saved.externalTarget (0) == external
               && synthyboy::validateContent (saved),
               "Mod save projection removes both imported curves only from reused slot and retains external target");
        inst.bridge.acknowledgeEdits (deletion, 7);
        check (inst.bridge.pendingEdits (7).size() == 1 && inst.externalTarget (0) == external,
               "Mod completing an older display edit cannot discard a newer assignment");
        uibind::resetModSlot (inst, 0);
        check (!inst.externalTargetPresent (0) && uibind::freeSlot (inst) == 1,
               "Mod pending external deletion hides route immediately and reserves slot until content reset");
        auto remove = inst.bridge.pendingEdits (7);
        for (const auto& e : remove) Edits::apply (saved, e);
        inst.contentState = std::make_shared<const synthyboy::StateContent> (saved);
        inst.bridge.acknowledgeEdits (remove, 7);
        check (!inst.externalTargetPresent (0) && uibind::freeSlot (inst) == 0 && inst.bridge.pendingEdits (7).empty()
               && saved.modCurves.size() == 1 && saved.modCurves.front().slot == 64,
               "Mod committed deletion cannot resurrect external metadata or imported curves");
        DeferredInstance orphan;
        orphan.contentState = initial;
        check (uibind::allocateModSlot (orphan) == 1 && orphan.modSlotResetPending (0),
               "Mod allocation skips an incomplete imported slot until its attached curve is cleared");
        inst.setExternalTarget (external, 7);
        inst.generation = 8;
        auto newState = std::make_shared<synthyboy::StateContent>();
        auto another = external; another.parameter = 5; newState->externalTargets.push_back (another);
        inst.contentState = newState;
        check (inst.bridge.pendingEdits (8).empty() && inst.externalTarget (0) == another,
               "Mod a delayed external edit cannot overwrite a newly loaded preset");
        inst.bridge.acknowledgeEdits ({}, 8);
        check (inst.bridge.pendingEdits (7).empty(), "Mod stale generation edits are discarded");
        inst.bridge.syncGeneration (8);
        inst.bridge.arm ({another, 7, 8});
        check (inst.bridge.armed (0), "Mod external arm is published in the current generation");
        inst.bridge.syncGeneration (9);
        check (!inst.bridge.armed (0) && !inst.bridge.modActive (0), "Mod preset transition clears arm and live flags");
        char shortName[MacroNames::kShortBytes] {};
        bool names = true;
        for (int i = 0; i < MacroNames::kCount; ++i)
        {
            MacroNames::shortForm ("", i, shortName);
            names &= std::string(shortName) == "MAC " + std::to_string(i + 1);
        }
        MacroNames::shortForm ("", -1, shortName);
        check (names && shortName[0] == 0, "Macro all sixteen short labels fit without truncation and invalid index is rejected");
    }
    {
        using Bridge = synthyboy_mpc::ExternalMatrixBridge;
        using Edits = synthyboy_mpc::ModSlotEdits;
        std::atomic<bool> getEntered {false}, allowGet {false};
        std::atomic<int> sets {0};
        Bridge bridge ("test", [&] (const std::string&, const std::string& command, bool) -> std::string
        {
            if (command == "hello\n") return "OK ready=1 project=7\n";
            if (command == "tracks\n") return "TRACK n=2 type=plugin plugin=\"Test FX\"\nEND count=1\n";
            if (command == "params 2 plug\n") return "PARAM index=4 name=Cutoff automatable=1\nEND count=1\n";
            if (command == "get 2 plug 4\n")
            {
                getEntered.store (true);
                while (!allowGet.load()) std::this_thread::sleep_for (std::chrono::milliseconds (1));
                return "OK value=0.5\n";
            }
            if (command.compare (0, 4, "set ") == 0) { ++sets; return "OK\n"; }
            return {};
        });
        synthyboy::ContentExternalTarget route {0, 2, 4, "plug", "Test FX", "Cutoff"};
        synthyboy::StateContent committed;
        bridge.syncGeneration (5);
        bridge.edit ({route, 7, 5});
        auto batch = bridge.pendingEdits (5);
        for (const auto& e : batch) { Edits::apply (committed, e); bridge.arm (e); }
        bridge.acknowledgeEdits (batch, 5);
        auto read = [] (int, float& value, bool& bi, float& amount, bool& routeBi)
        { value = 0.5f; bi = false; amount = 0.5f; routeBi = false; return true; };
        bridge.poll (5, &committed, read);
        for (int i = 0; i < 500 && !getEntered.load(); ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const bool reached = getEntered.load();
        synthyboy::ContentExternalTarget none; none.slot = 0;
        bridge.edit ({none, 0, 5, true});
        allowGet.store (true);
        batch = bridge.pendingEdits (5);
        for (const auto& e : batch) { Edits::apply (committed, e); bridge.disarm (e.target.slot); }
        bridge.acknowledgeEdits (batch, 5);
        for (int i = 0; i < 30; ++i)
        {
            bridge.poll (5, &committed, read);
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
        }
        check (reached && sets.load() == 0 && !bridge.armed (0) && !bridge.modActive (0),
               "Mod delayed bridge response cannot reactivate a deleted route or send a stale SET");
        bridge.edit ({route, 7, 5});
        batch = bridge.pendingEdits (5);
        for (const auto& e : batch) { Edits::apply (committed, e); bridge.arm (e); }
        bridge.acknowledgeEdits (batch, 5);
        for (int i = 0; i < 250 && !bridge.modActive (0); ++i)
        {
            bridge.poll (5, &committed, read);
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
        }
        check (sets.load() > 0 && bridge.modActive (0), "Mod newly armed route publishes accepted bridge contribution");
        bridge.edit ({none, 0, 5, true});
        check (!bridge.modActive (0), "Mod pending edit invalidates accepted activity immediately");
    }
    // External target picker uses the same native list rows and final-leaf action.
    {
        namespace nb=synthyboy_mpc::nativeui::modboard;
        struct ExternalPicker:PickerInstance
        {
            bool local=false;
            std::shared_ptr<const synthyboy_mpc::BridgeCatalog> catalog;
            void requestExternalCatalog(int track,const std::string& target) override
            {auto c=std::make_shared<synthyboy_mpc::BridgeCatalog>();c->track=track;c->target=target;c->ready=true;c->project=track&&local?1:7;c->entries=track?std::vector<synthyboy_mpc::BridgeEntry>{{4,"Cutoff",""}}:local?std::vector<synthyboy_mpc::BridgeEntry>{{129,"SynthyBoy #1 Init 123-129:129:0","local"}}:std::vector<synthyboy_mpc::BridgeEntry>{{2,"Test FX","plugin"}};catalog=c;}
            std::shared_ptr<const synthyboy_mpc::BridgeCatalog> externalCatalog() const override{return catalog;}
            void setExternalTarget(const synthyboy::ContentExternalTarget& t,unsigned project) override
            {auto c=std::make_shared<synthyboy::StateContent>();if(t.valid()&&project==(local?1u:7u))c->externalTargets.push_back(t);contentState=c;}
        };
        for(bool local:{false,true})
        {
            ExternalPicker inst;inst.local=local;
            ModUi mod;UiStack stack;stack.openFull(ModUi::kElementPage);page::Input in;in.instance=1;double now=0;
            auto update=[&]{mod.update(inst,stack,now+=50,in);};
            update();inst.injectModBoardTap(nb::Source,1.0f/static_cast<float>(synthyboy::modSourceCount()));update();update();
            auto tapRow=[&](const char* label){for(int page=0;page<12;++page){for(int r=0;r<nb::kListRows;++r)if(std::strcmp(inst.listPage.rows[r],label)==0){inst.injectModBoardTap(nb::ListRow+r);update();update();return true;}if(!inst.listState.hasNext)break;inst.injectModBoardTap(nb::ListNext);update();update();}return false;};
            check(tapRow("EXTERNAL MPC"),"Mod target list offers external MPC branch");
            check(tapRow(local?"SynthyBoy #1 Init":"2  Test FX"),"native item selects host track or explicit local instance");
            check(tapRow("PLUGIN"),"external target kind selects plugin parameters");
            check(tapRow("Cutoff"),"external parameter leaf is applied");
            check(inst.contentState&&inst.contentState->externalTargets.size()==1&&inst.contentState->externalTargets[0].parameter==4&&inst.contentState->externalTargets[0].target==(local?"local":"plug")&&inst.param(synthyboy::modSlotParams(0).destination)==0&&inst.param(synthyboy::modSlotParams(0).source)==1,"external leaf saves metadata and source without internal target");
            int slots[4]{};check(uibind::slotsOfSource(inst,1,slots,4)==1&&slots[0]==0,"external slot belongs to source target list");
        }
    }
    // A used matrix has a way to the targets page of one source: the source list of a row starts with "TARGETS OF <source>".
    {
        namespace nb = synthyboy_mpc::nativeui::modboard;
        namespace nm = synthyboy_mpc::nativeui::mod;
        struct RowTapInstance : PickerInstance
        {
            int pendingNavigation = -1;
            synthyboy_mpc::nativeui::targets::State targetsPage;
            bool nativeModTargetsSupported() const noexcept override { return true; }
            void publishNativeModTargets (const synthyboy_mpc::nativeui::targets::State& s) noexcept override { targetsPage = s; }
            bool takeNativeModNavigation (int field, const synthyboy_mpc::nativeui::FxCell&, float& value) noexcept override
            {
                if (field != pendingNavigation)
                    return false;
                pendingNavigation = -1;
                value = 1.0f;
                return true;
            }
        };
        RowTapInstance inst;
        const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (0);
        uibind::writePlain (inst, sp.source, 3);
        uibind::writePlain (inst, sp.destination, 1);
        ModUi mod; UiStack stack; stack.openFull (ModUi::kElementPage); page::Input in; in.instance = 1; double now = 0;
        auto update = [&] { mod.update (inst, stack, now += 50, in); };
        update(); update();
        inst.pendingNavigation = nm::kHeaderNavigation + nm::OpenSource;   // the source field of the first row
        update(); update();
        char want[64];
        std::snprintf (want, sizeof want, "TARGETS OF %s", uibind::sourceName (3));
        for (char* p = want; *p != '\0'; ++p) *p = static_cast<char> (std::toupper (static_cast<unsigned char> (*p)));
        check (inst.listState.active && std::strcmp (inst.listPage.rows[0], want) == 0 && inst.listState.rowOpensLevel[0], "source list of a matrix row starts with TARGETS OF its source");
        inst.injectModBoardTap (nb::ListRow);
        update(); update();
        check (inst.targetsPage.owner == synthyboy_mpc::nativeui::targets::Mod && inst.targetsPage.subject == 3 && ! inst.listState.active && inst.param (sp.source) == 3.0f, "the row opens the targets page of that source and changes nothing");
    }
    // The shared native TARGETS page must expose external routes and reclaim
    // their complete content just like the matrix, with ADD gated by capacity.
    {
        namespace targets = synthyboy_mpc::nativeui::targets;
        namespace text = synthyboy_mpc::nativeui::nativetext;
        struct TargetInstance final : PickerInstance
        {
            targets::State page;
            std::string caption, empty;
            synthyboy_mpc::ExternalBlock blocked = synthyboy_mpc::ExternalBlock::None;
            bool armed = false;
            int pressed = -1;
            int resets = 0;
            bool nativeModTargetsSupported() const noexcept override { return true; }
            void publishNativeModTargets (const targets::State& s) noexcept override { page = s; }
            void setNativeText (int line, const char* value) noexcept override
            {
                if (line == text::TargetsRow0) caption = value;
                if (line == text::TargetsEmpty) empty = value;
            }
            bool externalArmed (int) const noexcept override { return armed; }
            synthyboy_mpc::ExternalBlock externalBlocked (int) const noexcept override { return blocked; }
            bool takeNativeModTarget (const targets::State&, int field, float& value) noexcept override
            {
                if (field != pressed) return false;
                pressed = -1; value = 1.0f; return true;
            }
            void resetModSlotContent (int) override { ++resets; contentState.reset(); }
        } inst;
        auto content = std::make_shared<synthyboy::StateContent>();
        content->externalTargets.push_back ({0, 2, 4, "plug", "Test FX", "Cutoff"});
        inst.contentState = content;
        const auto sp = synthyboy::modSlotParams (0);
        uibind::writePlain (inst, sp.source, 1);
        uibind::writePlain (inst, sp.amount, 50);
        uibind::writePlain (inst, sp.rise, 1000);
        ModRowsPage screen;
        screen.place ({0, 110, 1280, 628});
        screen.setIds (10, 11, 12, 20);
        ModRowsPage::Entry entry;
        screen.load (&entry, 1, "ENV 1", 0xffffffu, 1, 0);
        uibind::ModRow rows[ModRowsPage::kPerPage] {{0, 1}};
        NativeModTargets bridge;
        const auto update = [&] {
            bridge.update (inst, screen, true, targets::Mod, 1, rows,
                           [&] (synthyboy_mpc::ui::Change c) {
                               if (c.id == screen.rows[0].remove.id()) {
                                   uibind::resetModSlot (inst, 0);
                                   rows[0] = {};
                                   screen.load (&entry, 0, "ENV 1", 0xffffffu, 0, 0);
                               }
                           });
        };
        update();
        check (inst.caption == "EXT OFF 2 Cutoff" &&
               inst.page.bindings[targets::field (0, targets::Amount)].target == sp.amount &&
               inst.page.bindings[targets::field (0, targets::Polarity)].target == sp.bipolar &&
               inst.page.bindings[targets::field (0, targets::Active)].target == sp.bypass &&
               inst.page.bindings[targets::field (0, targets::Remove)].target == 0,
               "external target keeps all four native controls and its caption");
        inst.blocked = synthyboy_mpc::ExternalBlock::Cycle; update();
        check (inst.caption == "EXT CYCLE 2 Cutoff", "external target shows cycle status");
        inst.blocked = synthyboy_mpc::ExternalBlock::Busy; update();
        check (inst.caption == "EXT BUSY 2 Cutoff", "external target shows ownership status");
        inst.armed = true; update();
        check (inst.caption == "EXT 2 Cutoff", "external target shows armed status");
        for (int i = 1; i < synthyboy::kNumModSlots; ++i)
        {
            const auto occupied = synthyboy::modSlotParams (i);
            uibind::writePlain (inst, occupied.destination, 1);
            uibind::writePlain (inst, occupied.source, 2);
        }
        update();
        check (inst.page.bindings[targets::Add].target < 0 && screen.add.rect().empty(),
               "a full route matrix hides ADD TARGET and its hit area");
        inst.pressed = targets::field (0, targets::Remove); update();
        check (inst.resets == 1 && ! inst.externalTargetPresent (0) &&
               inst.param (sp.rise) == uibind::info (sp.rise).def &&
               inst.caption.empty() && inst.page.bindings[targets::Add].target >= 0,
               "removing an external route resets content and parameters, frees capacity and clears its label");
    }
    // ---- the layout: unique marker colours, regions inside the screen --------------------------------------------------------------------------------------------
    {
        bool unique = true, inside = true;
        for (int i = 0; i < layout::kNumViews; ++i)
        {
            const layout::View& a = layout::kViews[i];
            inside = inside && a.region.x >= 0 && a.region.y >= 110 && a.region.x + a.region.w <= layout::kScreenW && a.region.y + a.region.h <= layout::kScreenH;
            for (int m = 0; m < 2; ++m)
            {
                const layout::Rect& r = a.markers[m].rect;
                inside = inside && r.x >= a.region.x && r.y >= a.region.y && r.x + r.w <= a.region.x + a.region.w && r.y + r.h <= a.region.y + a.region.h;
                for (int j = 0; j < layout::kNumViews; ++j)
                    for (int n = 0; n < 2; ++n)
                    {
                        if (i == j && m == n) continue;
                        const unsigned c = a.markers[m].rgb, d = layout::kViews[j].markers[n].rgb;
                        bool near = true;
                        for (int sh = 0; sh <= 16; sh += 8)
                            near = near && std::abs (static_cast<int> ((c >> sh) & 255) - static_cast<int> ((d >> sh) & 255)) <= 2 * PageDetector::kTolerance;
                        unique = unique && ! near;
                    }
            }
        }
        check (unique, "every marker colour differs from every other by more than twice the detector's tolerance (no view can be mistaken for another)");
        bool instOk = true;
        for (int i = 0; i < layout::kNumViews; ++i)
        {
            const layout::View& a = layout::kViews[i];
            const layout::Rect& r = a.instance;
            instOk = instOk && r.w >= 4 && r.h >= 4 && r.x >= a.region.x && r.y >= a.region.y && r.x + r.w <= a.region.x + a.region.w && r.y + r.h <= a.region.y + a.region.h;
            for (int m = 0; m < 2; ++m)
            {
                const layout::Rect& mr = a.markers[m].rect;
                instOk = instOk && (r.x >= mr.x + mr.w || mr.x >= r.x + r.w || r.y >= mr.y + mr.h || mr.y >= r.y + r.h);
            }
        }
        check (instOk, "every view's instance picture is inside its region, at least 4 x 4, and does not overlap a marker");
        check (inside, "every region is on the screen below the host's header and holds its two marker squares");
    }
    // ---- the readout targets: the union of the views, in the order of the layout ---------------------------------------------------------------------------------
    {
        std::vector<int> t;
        SynthyBoyPageFactory::targetsOfAllPages (t);
        int f1[2], f2[2], o[4];
        synthyboy::FilterResponse::readoutIndices (1, f1);
        synthyboy::FilterResponse::readoutIndices (2, f2);
        std::vector<int> expected;
        // Play and all four standalone OSC tabs share these slices in layout order.
        for (int osc = 1; osc <= 4; ++osc)
        {
            synthyboy::OscCycle::readoutIndices (osc, o);
            expected.insert (expected.end(), o, o + 4);
        }
        for (const char* prefix : { "osc1", "osc2", "osc3", "osc4", "noise" })
            for (const char* field : { ".pan", ".level" })
                expected.push_back (uibind::indexOfKey (std::string (prefix) + field));
        // The Filter tabs share one pair of values per filter.
        expected.insert (expected.end(), f1, f1 + 2);
        expected.insert (expected.end(), f2, f2 + 2);
        for (const char* prefix : { "filter1", "filter2" })
            for (const char* axis : { ".formant.x", ".formant.y" })
                expected.push_back (uibind::indexOfKey (std::string (prefix) + axis));
        check (t == expected, "the readout plan shares the OSC ranges and includes Play outputs and Filter");
    }
    // ---- the Filter 1 view ----------------------------------------------------------------------------------------------------------------------------------------
    {
        Plain p;
        FilterView v (p.renderer, 10.0);
        p.inst.set ("filter1.on", 1.0f);
        p.inst.set ("filter1.model", 3.0f);
        p.inst.set ("filter1.cutoff", 2500.0f);
        p.inst.set ("filter1.resonance", 60.0f);
        p.inst.set ("filter2.cutoff", 123.0f);   // filter 2 must not matter
        check (v.update (input (p.inst, nullptr, nullptr, 0.0)) && v.valid(), "filter 1 view: first update gives a curve");
        synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
        auto set = [&] (const char* k, float x) { pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey (k)->id)] = x; };
        set ("filter1.on", 1.0f); set ("filter1.model", 3.0f); set ("filter1.cutoff", 2500.0f); set ("filter1.resonance", 60.0f);
        synthyboy::FilterResponse fr (48000.0);
        synthyboy::FilterResponse::Request req;
        req.filter = 1;
        std::vector<float> ref (256);
        fr.compute (pv, req, ref.data(), 256);
        check (std::memcmp (ref.data(), v.curve()->curve(), 256 * sizeof (float)) == 0, "filter 1 view: the 256 values are FilterResponse's for filter 1 (bit for bit)");
        const uint32_t h0 = v.hash();
        p.inst.set ("filter1.cutoff", 400.0f);
        p.inst.set ("filter2.cutoff", 5000.0f);
        v.update (input (p.inst, nullptr, nullptr, 300.0));
        check (v.hash() != h0, "filter 1 view: the Filter 1 cutoff changes the curve");
        const uint32_t h1 = v.hash();
        p.inst.set ("filter2.cutoff", 50.0f);
        check (! v.update (input (p.inst, nullptr, nullptr, 700.0)) && v.hash() == h1, "filter 1 view: a Filter 2 knob changes nothing");
        float live[2] = { 800.0f, -10.0f };   // the live resonance below zero (a modulation pulled it under): the curve of 0 %, not the knob's 60 %
        v.update (input (p.inst, nullptr, live, 1100.0));
        set ("filter1.cutoff", 400.0f); set ("filter1.resonance", 0.0f);
        std::vector<float> ref0 (256);
        req.cutoffHz = 800.0f;
        fr.compute (pv, req, ref0.data(), 256);
        check (std::fabs (v.curve()->exactCurve()[100] - ref0[100]) < 1.0e-4f, "filter 1 view: a live resonance below 0 is shown as 0 % (the engine's), not as the knob");
    }
    // ---- the Filter page: the Q groups per model, the Q frame of every group with a dial, a touch on BLEND, the fourth knob of TRACK ------------------------------------------------
    {
        namespace nu = synthyboy_mpc::nativeui;
        namespace ui = synthyboy_mpc::ui;
        struct FilterPageFixture
        {
            FakeInstance inst;
            FilterUi page;
            UiStack stack;
            double now = 0.0;
            explicit FilterPageFixture (int model)
            {
                inst.set ("filter1.on", 1.0f);
                inst.set ("filter1.model", static_cast<float> (model));
                stack.openFull (FilterUi::kElementFilter);
                refresh();
            }
            void refresh() { synthyboy_mpc::overlay::page::Input in; in.instance = 1; page.update (inst, stack, now += 50.0, in); }
            void touch (int slot)   // a finger on the native cell of the slot: the Q bank follows it
            {
                const ui::Rect r = page.geometry().cell (slot);
                TouchEvent ev;
                ev.kind = TouchEvent::Down; ev.x = r.x + r.w / 2; ev.y = r.y + r.h / 2;
                page.touch (ev, stack, inst, now += 50.0);
                ev.kind = TouchEvent::Up;
                page.touch (ev, stack, inst, now += 10.0);
                refresh();
            }
            int paramOf (int slot) const { return page.paramOf (FilterUi::idOfSlot (slot), 1); }
            bool membersAre (int g, const int (&slots)[4]) const
            {
                for (int k = 0; k < 4; ++k)
                    if (page.qMember (g, k) != slots[k])
                        return false;
                return true;
            }
            bool qIs (const int (&slots)[4], int first = 0) const   // the targets on Q 1 .. 4 (first = 0): the active group; the wide device keeps every group on its own four knobs (first = 4 * group)
            {
                for (int k = 0; k < 4; ++k)
                    if (page.qTargets()[first + k] !=(slots[k] < 0 ? -1 : paramOf (slots[k])))
                        return false;
                return true;
            }
        };
        const auto encloses = [] (const ui::Rect& frame, const ui::Rect& cell) { return ! frame.empty() && ! cell.empty() && frame.contains (cell.x, cell.y) && frame.contains (cell.right() - 1, cell.bottom() - 1); };
        const int none = -1;
        const int main4[4] = { nu::FilterCutoff, nu::FilterResonance, nu::FilterDrive, nu::FilterMix };
        const int trackPlain[4] = { nu::FilterKeytrack, nu::FilterEnv1, nu::FilterVar, nu::FilterBlend };
        const int mainFormant[4] = { nu::FilterFormantResonance, nu::FilterMix, none, none };
        const int trackComb[4] = { nu::FilterKeytrack, nu::FilterEnv1, nu::FilterVar, nu::FilterCombOffset };
        const int outPlain[4] = { none, nu::FilterRouting, nu::FilterModel, nu::FilterStyle };
        const int outComb[4] = { nu::FilterBlend, nu::FilterRouting, nu::FilterModel, nu::FilterStyle };
        const int formant4[4] = { nu::FilterFormantX, nu::FilterFormantY, nu::FilterFormantTranspose, nu::FilterFormantSpread };

        // the members of every group per model
        {
            FilterPageFixture plain (0), formant (FilterUi::kModelFormant), comb (FilterUi::kModelComb);
            check (plain.membersAre (0, main4) && plain.membersAre (1, trackPlain) && plain.membersAre (2, outPlain), "Filter Q groups, plain model: MAIN, TRACK [.., BLEND], OUT [-, ROUTING, MODEL, STYLE]");
            check (formant.membersAre (0, formant4) && formant.membersAre (1, mainFormant) && formant.membersAre (2, outPlain), "Filter Q groups, Formant model: FORMANT [X, Y, TRANSPOSE, SPREAD], MAIN [RESONANCE, MIX], OUT");
            check (comb.membersAre (0, main4) && comb.membersAre (1, trackComb) && comb.membersAre (2, outComb), "Filter Q groups, Comb model: TRACK [.., COMB], OUT [BLEND, ROUTING, MODEL, STYLE]");
        }
        // Subscribe the production target range, then draw both Formant views from actual engine output.
        {
            auto engine = synthyboy::createEngine();
            engine->prepare (48000, 256, synthyboy::qualityForTier (synthyboy::Tier::high));
            const auto targets = pages::filterTargets();
            engine->setReadoutTargets (targets.data(), static_cast<int> (targets.size()));
            const auto set = [&] (const char* key, float value)
            {
                engine->setParam (synthyboy::findParamByKey (key)->id, value);
            };
            for (const char* prefix : { "filter1", "filter2" })
            {
                set ((std::string (prefix) + ".on").c_str(), 1);
                set ((std::string (prefix) + ".model").c_str(), FilterUi::kModelFormant);
            }
            int fixed = 0;
            for (size_t i = 0; i < synthyboy::modSourceCount(); ++i)
                if (std::strcmp (synthyboy::modSourceTable()[i].key, "fixed") == 0)
                    fixed = static_cast<int> (i + 1);
            set ("mod01.source", static_cast<float> (fixed));
            set ("mod01.destination", static_cast<float> (synthyboy::modDestinationChoiceOf (uibind::indexOfKey ("filter1.formant.x"))));
            set ("mod01.amount", 30.0f);
            set ("mod02.source", static_cast<float> (fixed));
            set ("mod02.destination", static_cast<float> (synthyboy::modDestinationChoiceOf (uibind::indexOfKey ("filter2.formant.y"))));
            set ("mod02.amount", -30.0f);
            float l[256], r[256];
            for (int i = 0; i < 16; ++i)
                engine->process (nullptr, 0, l, r, 256);
            synthyboy::LiveValues live;
            check (engine->copyReadout (live) && live.numTargets == static_cast<int> (targets.size()),
                   "Formant view's full readout is available");
            FilterPageFixture fixture (FilterUi::kModelFormant);
            fixture.inst.set ("filter2.on", 1.0f);
            fixture.inst.set ("filter2.model", FilterUi::kModelFormant);
            auto scene = std::make_unique<gpu::SceneData>();
            const auto puck = [&] (int filter, const float* values)
            {
                page::Input in;
                in.instance = filter;
                in.live = &live;
                in.targets = values;
                fixture.page.update (fixture.inst, fixture.stack, fixture.now += 16.0, in);
                gpu::SceneBuilder sb (*scene);
                fixture.page.draw (sb);
                for (uint32_t i = 0; i < scene->numOps; ++i)
                {
                    const auto& op = scene->ops[i];
                    if (op.op == gpu::kOpArc && op.f[2] == 7.0f && std::fabs (op.f[4] - 6.283185f) < 0.001f)
                        return std::pair { op.f[0], op.f[1] };
                }
                return std::pair { -1.0f, -1.0f };
            };
            const auto f1 = puck (1, live.target);
            const auto f2 = puck (2, live.target);
            check (f1.first > f2.first && f1.second < f2.second && f2.first > 0.0f,
                   "Filter 1 X increases and Filter 2 Y decreases in the real Formant page");
            check (puck (2, nullptr).first < 0.0f, "Formant live puck clears when readout is unavailable");
        }
        // the Q frame of every group that holds a dial; BLEND sits inside the frame of its group
        {
            FilterPageFixture plain (0), formant (FilterUi::kModelFormant), comb (FilterUi::kModelComb);
            for (FilterPageFixture* f : { &plain, &formant, &comb })
            {
                const FilterGeometry& geo = f->page.geometry();
                bool framed = true;
                for (int g = 0; g < 3; ++g)
                    for (int k = 0; k < 4; ++k)
                    {
                        const int s = f->page.qMember (g, k);
                        const bool dial = s >= 0 && s != nu::FilterRouting && s != nu::FilterModel && s != nu::FilterStyle;
                        if (dial && ! encloses (geo.qFrame (g), geo.cell (s)))
                            framed = false;
                    }
                check (framed, "Filter page: every dial of MAIN, TRACK and OUT lies inside the Q frame of its group");
            }
            check (encloses (plain.page.geometry().qFrame (1), plain.page.geometry().cell (nu::FilterBlend)) && plain.page.geometry().qFrame (2).empty(), "Filter page, plain model: the TRACK frame encloses BLEND, OUT holds no dial and has no frame");
            {
                const FilterGeometry& fg = formant.page.geometry();
                bool hidden = true;
                for (const int s : { nu::FilterCutoff, nu::FilterResonance, nu::FilterDrive, nu::FilterKeytrack, nu::FilterEnv1, nu::FilterVar, nu::FilterBlend })
                    hidden = hidden && fg.cell (s).empty();
                check (hidden
                           && ! fg.cell (nu::FilterFormantResonance).empty() && ! fg.cell (nu::FilterMix).empty() && ! fg.cell (nu::FilterFormantX).empty() && fg.cell (nu::FilterFormantX).y == fg.cell (nu::FilterMix).y,
                       "Filter page, Formant model: the controls its filter ignores are hidden, the six it reads stand in the bottom band");
            }
            const FilterGeometry& cg = comb.page.geometry();
            check (encloses (cg.qFrame (2), cg.cell (nu::FilterBlend)) && ! encloses (cg.qFrame (2), cg.cell (nu::FilterRouting)) && ! encloses (cg.qFrame (1), cg.cell (nu::FilterBlend))
                   && encloses (cg.qFrame (1), cg.cell (nu::FilterCombOffset)),
                   "Filter page, Comb model: OUT has a Q frame around the BLEND cell only, TRACK frames COMB");
            check (plain.page.geometry().cell (nu::FilterCombOffset).empty() && plain.page.geometry().cell (nu::FilterBlend).x == comb.page.geometry().cell (nu::FilterCombOffset).x
                       && plain.page.geometry().cell (nu::FilterBlend).w == comb.page.geometry().cell (nu::FilterCombOffset).w,
                   "Filter page: BLEND takes the place of COMB in the models without Comb");
        }
        // a touch on BLEND selects the group it belongs to; the Q bank follows
        {
            FilterPageFixture plain (0), formant (FilterUi::kModelFormant), comb (FilterUi::kModelComb);
            plain.touch (nu::FilterMix);
            check (plain.page.activeGroup() == 0, "Filter page: a touch on MIX selects MAIN");
            plain.touch (nu::FilterBlend);
            check (plain.page.activeGroup() == 1 && plain.qIs (trackPlain), "Filter page, plain model: a touch on BLEND selects TRACK and Q 1 .. 4 are its members");
            formant.touch (nu::FilterMix);
            check (formant.page.activeGroup() == 1 && formant.qIs (mainFormant), "Filter page, Formant model: a touch on MIX selects MAIN [RESONANCE, MIX]");
            comb.touch (nu::FilterBlend);
            check (comb.page.activeGroup() == 2 && comb.qIs (outComb), "Filter page, Comb model: a touch on BLEND selects OUT and Q 1 .. 4 are its members");
            comb.touch (nu::FilterCombOffset);
            check (comb.page.activeGroup() == 1 && comb.qIs (trackComb), "Filter page, Comb model: a touch on COMB selects TRACK");
            plain.touch (nu::FilterStyle);
            check (plain.page.activeGroup() == 2 && plain.qIs (outPlain), "Filter page, plain model: a touch on STYLE selects OUT (ROUTING, STYLE)");
        }
        // knob 4 of TRACK and knob 1 of OUT
        for (const int model : { 0, static_cast<int> (FilterUi::kModelComb) })   // (the Formant model has no TRACK block)
        {
            FilterPageFixture f (model);
            const bool comb = model == FilterUi::kModelComb;
            const float blend0 = f.inst.get ("filter1.blend"), combOffset0 = f.inst.get ("filter1.comb_offset");
            f.touch (nu::FilterKeytrack);
            f.page.turnQ (3, 8.0, f.stack, f.inst);
            const bool blendMoved = f.inst.get ("filter1.blend") != blend0, combMoved = f.inst.get ("filter1.comb_offset") != combOffset0;
            check (comb ? (combMoved && ! blendMoved) : (blendMoved && ! combMoved), comb ? "Filter page, Comb model: knob 4 of TRACK turns COMB, not BLEND" : "Filter page: knob 4 of TRACK turns BLEND, not COMB");
            if (comb)
            {
                const float blend1 = f.inst.get ("filter1.blend");
                f.touch (nu::FilterBlend);
                f.page.turnQ (0, 8.0, f.stack, f.inst);
                check (f.inst.get ("filter1.blend") != blend1, "Filter page, Comb model: knob 1 of OUT turns BLEND");
            }
            else
            {
                f.touch (nu::FilterStyle);
                const float blend1 = f.inst.get ("filter1.blend");
                f.page.turnQ (0, 8.0, f.stack, f.inst);
                check (f.inst.get ("filter1.blend") == blend1 && f.page.qTargets()[0] == -1, "Filter page: knob 1 of OUT is empty without the Comb model");
            }
        }
        // the wide device takes the same membership in its Q-Links
        {
            ui::QGroup::setWideDevice (true);
            FilterPageFixture f (0), c (FilterUi::kModelComb);
            f.touch (nu::FilterBlend);
            c.touch (nu::FilterBlend);
            check (f.page.activeGroup() == 1 && f.qIs (trackPlain, 4) && c.page.activeGroup() == 2 && c.qIs (outComb, 8), "Filter page, wide device: BLEND is on Q 8 (TRACK) without Comb and on Q 9 (OUT) with Comb");
            ui::QGroup::setWideDevice (false);
        }
    }
    // ---- the LFO view -------------------------------------------------------------------------------------------------------------------------------------------------
    {
        Plain p;
        LfoView v (2, 10.0);
        const int w = 600, h = 240;
        p.inst.set ("lfo2.shape", 0.0f);   // sine: starts at the bottom
        p.inst.set ("lfo2.rate", 2.0f);
        p.inst.set ("lfo2.smooth", 0.0f);
        std::vector<uint32_t> cv (static_cast<size_t> (w) * h);
        check (v.update (input (p.inst, nullptr, nullptr, 0.0)) && v.valid(), "LFO view: first update computes the shape");
        v.render (cv.data(), w, h);
        check (cv[0] == 0xff000000u + layout::kBackgroundRgb, "LFO view: opaque dark background (the skin's picture stays under it when the overlay is off)");
        int a, b;
        lineRows (cv, w, h, 0, a, b);
        const double yBottom = LfoView::valueToY (-1.0, h), yTop = LfoView::valueToY (1.0, h);
        check (a >= 0 && std::fabs (0.5 * (a + b) + 0.5 - yBottom) < 2.5, "sine at x = 0 is at the bottom (-1): row " + std::to_string (0.5 * (a + b)) + " vs " + std::to_string (yBottom));
        lineRows (cv, w, h, w / 2, a, b);
        check (a >= 0 && std::fabs (0.5 * (a + b) + 0.5 - yTop) < 2.5, "sine at half a cycle is at the top (+1)");
        lineRows (cv, w, h, w - 1, a, b);
        check (a >= 0 && std::fabs (0.5 * (a + b) + 0.5 - yBottom) < 2.5, "sine at the end of the cycle is at the bottom again");
        check (countIf (cv, isWhite) == 0, "no voice (no live values): no cursor");
        // the cursor: a held note, phase 0.25
        p.inst.hasLive = true;
        p.inst.voices = 1;
        p.inst.lfoPhase[1] = 0.25f;
        synthyboy::LiveValues lv;
        p.inst.live (lv);
        check (v.update (input (p.inst, &lv, nullptr, 50.0)), "LFO view: the cursor appears (a redraw is asked for)");
        v.render (cv.data(), w, h);
        const int cx = static_cast<int> (std::lround (0.25 * (w - 1)));
        const int whiteCol = [&] { int n = 0; for (int y = 0; y < h; ++y) n += isWhite (px (cv, w, cx, y)) || isWhite (px (cv, w, cx + 1, y)); return n; }();
        check (whiteCol > h / 2, "the cursor is a vertical line at x = 0.25 of the cycle (" + std::to_string (whiteCol) + " white pixels in the column)");
        const double yMid = LfoView::valueToY (0.0, h);   // sine at a quarter cycle crosses the middle: the dot is there
        bool dot = false;
        for (int y = static_cast<int> (yMid) - 3; y <= static_cast<int> (yMid) + 3; ++y)
            dot = dot || isWhite (px (cv, w, cx - 5, y)) || isWhite (px (cv, w, cx + 6, y));
        check (dot, "... with a dot on the curve (value 0 at a quarter of the sine)");
        // it moves; the picture is redrawn only when the cursor pixel changes
        p.inst.lfoPhase[1] = 0.25f;
        p.inst.live (lv);
        check (! v.update (input (p.inst, &lv, nullptr, 60.0)), "the cursor stands still: no redraw");
        p.inst.lfoPhase[1] = 0.5f;
        p.inst.live (lv);
        check (v.update (input (p.inst, &lv, nullptr, 70.0)) && std::fabs (v.cursor() - 0.5f) < 1.0e-6f, "the cursor moved: redraw, at 0.5");
        // no voice: the cursor goes
        p.inst.lfoPhase[1] = -1.0f;
        p.inst.live (lv);
        check (v.update (input (p.inst, &lv, nullptr, 80.0)), "the voice ended: redraw");
        v.render (cv.data(), w, h);
        check (countIf (cv, isWhite) == 0, "... without the cursor");
        // another LFO's cursor does not matter
        p.inst.lfoPhase[0] = 0.7f;
        p.inst.live (lv);
        check (! v.update (input (p.inst, &lv, nullptr, 90.0)), "the cursor of LFO 1 does not move the view of LFO 2");
        // the shape follows its parameters (and only its own)
        const uint32_t h0 = v.hash();
        p.inst.set ("lfo2.shape", 4.0f);
        v.update (input (p.inst, &lv, nullptr, 200.0));
        check (v.hash() != h0, "the shape parameter changes the picture");
        v.render (cv.data(), w, h);
        lineRows (cv, w, h, 100, a, b);
        check (a >= 0 && std::fabs (0.5 * (a + b) + 0.5 - LfoView::valueToY (1.0, h)) < 6.0, "square: the first half of the cycle is high (+1)");
        const uint32_t h1 = v.hash();
        p.inst.set ("lfo1.shape", 7.0f);
        check (! v.update (input (p.inst, &lv, nullptr, 300.0)) && v.hash() == h1, "a parameter of another LFO changes nothing");
        p.inst.set ("lfo2.phase", 90.0f);
        check (v.update (input (p.inst, &lv, nullptr, 400.0)) && v.hash() != h1, "the phase offset shifts the picture");
        // against the core: the dump values are LfoDisplay's
        std::vector<float> ref (LfoView::kPoints);
        synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
        auto set = [&] (const char* k, float x) { pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey (k)->id)] = x; };
        set ("lfo2.shape", 4.0f); set ("lfo2.rate", 2.0f); set ("lfo2.smooth", 0.0f); set ("lfo2.phase", 90.0f);
        synthyboy::LfoDisplay::Request req;
        req.lfo = 2;
        synthyboy::LfoDisplay::compute (pv, nullptr, req, ref.data(), LfoView::kPoints);
        check (std::memcmp (ref.data(), v.shape().data(), ref.size() * sizeof (float)) == 0, "the 300 values of the view are LfoDisplay's (bit for bit)");
        // a custom shape comes from the content of the state
        auto content = std::make_shared<synthyboy::StateContent>();
        synthyboy::ContentLfoShape s;
        s.lfo = 2;
        s.points = { synthyboy::ContentPoint (0.0f, 0.0f), synthyboy::ContentPoint (0.5f, 1.0f), synthyboy::ContentPoint (1.0f, 0.0f) };
        content->lfoShapes.push_back (s);
        p.inst.set ("lfo2.shape", 12.0f);
        p.inst.set ("lfo2.phase", 0.0f);
        p.inst.setContent (content);
        v.update (input (p.inst, &lv, nullptr, 600.0));
        check (v.shape()[LfoView::kPoints / 2] > 0.9f && v.shape()[0] < -0.9f, "a custom shape from the content of the state is drawn (a triangle: low at the ends, high in the middle)");
    }
    // ---- waveform exports never replace another export, even when two instances choose the same name
    {
        namespace sf = synthyboy_mpc::safefile;
        char dir[] = "/tmp/sby-lfo-export-XXXXXX";
        const bool made = ::mkdtemp (dir) != nullptr;
        check (made, "create isolated wavetable export test directory");
        if (made)
        {
            const std::string path = std::string (dir) + "/shape.wav";
            const std::string symlink = std::string (dir) + "/link.wav";
            check (sf::writeNew (path.c_str(), "first", 5) == sf::NewFileResult::Written, "LFO export creates a new file");
            check (sf::writeNew (path.c_str(), "second", 6) == sf::NewFileResult::Exists, "LFO export never replaces an existing file");
            check (::symlink (path.c_str(), symlink.c_str()) == 0 && sf::writeNew (symlink.c_str(), "bad", 3) == sf::NewFileResult::Exists,
                   "LFO export never replaces or follows an existing symlink");
            std::ifstream input (path, std::ios::binary);
            const std::string bytes ((std::istreambuf_iterator<char> (input)), std::istreambuf_iterator<char>());
            check (bytes == "first", "the original exported waveform bytes remain intact");
            ::unlink (symlink.c_str());
            ::unlink (path.c_str());
            ::rmdir (dir);
        }
    }
    // ---- the point modulation cells stand in the left column of the editor, one under the other
    {
        synthyboy_mpc::ui::PointModModel model;
        model.place ({ 972, 100, 164, 174 });
        const auto source = model.sourceRect();
        model.load (1, "", 0., 0, -1);
        check (source.x == 972 && source.y == 160 && source.w == 164 && source.h == 56
               && ! model.nativeHit (source.x + 10, source.y + 10), "point SOURCE uses its exact native aperture and is inactive without a point");
        model.load (1, "", 0., 1, 0);
        check (model.nativeHit (source.x + 10, source.y + 10), "point SOURCE is passed through even before a source is assigned");
        check (model.rect (synthyboy_mpc::ui::PointModModel::kTarget).bottom() <= source.y
               && source.bottom() <= model.rect (synthyboy_mpc::ui::PointModModel::kAmount).y
               && model.rect (synthyboy_mpc::ui::PointModModel::kAmount).bottom() <= model.rect (synthyboy_mpc::ui::PointModModel::kRemove).y, "MODULATE, SOURCE, AMOUNT and REMOVE stand one under the other");
    }
    // ---- custom point sources use the same domain in the legacy and compact Play previews
    {
        FakeInstance inst;
        inst.set ("lfo2.shape", synthyboy::LfoDisplay::kCustomShape);
        inst.set ("lfo2.smooth", 0.0f);
        inst.playSel[2] = 2;
        UiStack stack;
        LfoView legacy (2, 0.0);
        LfoUi compact;
        double now = 0.0;
        for (const char* sourceName : { "lfo1", "lfo10", "rlfo1", "rlfo4_y" })
        {
            const auto* sources = synthyboy::modSourceTable();
            const auto* end = sources + synthyboy::modSourceCount();
            const auto* source = std::find_if (sources, end, [sourceName] (const auto& entry) { return std::strcmp (entry.key, sourceName) == 0; });
            check (source != end, sourceName);
            if (source == end)
                continue;
            auto content = std::make_shared<synthyboy::StateContent>();
            auto& shape = content->lfoShapes.emplace_back();
            shape.lfo = 2;
            shape.points = { { 0.0f, 0.5f }, { 1.0f, 0.5f } };
            for (auto& point : shape.points)
                point.modY = { true, sourceName, 0.25f };
            inst.setContent (content);
            synthyboy::LiveValues live;
            for (float bipolar : { -1.0f, 0.0f, 1.0f })
            {
                live.source[source - sources] = sourceName[0] == 'l' ? bipolar : 0.5f + 0.5f * bipolar;
                now += 40.0;
                legacy.update (input (inst, &live, nullptr, now));
                compact.update (inst, stack, now, &live);
                const auto& d = compact.displayData();
                check (std::fabs (legacy.shape()[0] - 0.5f * bipolar) < 1e-4f,
                       std::string ("legacy point level follows ") + sourceName);
                check (d.y != nullptr && std::fabs (d.y[0] - 0.5f * bipolar) < 1e-4f,
                       std::string ("Play point level follows ") + sourceName);
            }
            now += 40.0;
            legacy.update (input (inst, nullptr, nullptr, now));
            compact.update (inst, stack, now, static_cast<const synthyboy::LiveValues*> (nullptr));
            check (std::fabs (legacy.shape()[0]) < 1e-4f && std::fabs (compact.displayData().y[0]) < 1e-4f,
                   "without a snapshot the authored point level is drawn");
        }
    }

    // ---- the oscillator's display (osc_display.h: the data of the Play page's picture and of the OSC tab's pages) ------------------------------------------------------------------------------------------------------------------------------------------
    {
        Plain p;
        OscDisplay v (10.0);
        ViewCounters counters;
        const int sel = 2;   // the selector's number of oscillator B (osc2)
        auto tg = [] (float a, float b, float c, float d) { static float t[16]; std::fill (t, t + 16, -1.0f); t[4] = a; t[5] = b; t[6] = c; t[7] = d; return t; };   // the readout values of the four oscillators: B's are 4 .. 7
        auto upd = [&] (const float* t, double ms) { return v.update (p.inst, sel, t, nullptr, ms, counters); };
        p.inst.set ("osc2.on", 1.0f);
        p.inst.set ("osc2.type", 0.0f);
        p.inst.set ("osc2.wavetable", 1.0f);   // the saw
        p.inst.set ("osc2.frame", 0.0f);
        check (upd (nullptr, 0.0) && v.valid() && v.kind() == synthyboy::OscCycle::Kind::wavetable, "oscillator display: first update computes a wavetable cycle");
        check (std::fabs (v.cycle()[synthyboy::OscCycle::kSamples / 16] - v.cycle()[synthyboy::OscCycle::kSamples * 15 / 16]) > 1.0f, "the saw's cycle is a ramp: far apart at the two ends");
        // A preset may replace only its content snapshot while all normalized
        // parameters stay equal.  A budget miss must leave that identity dirty
        // so the next due update really refreshes the OscCycle.
        FakeInstance contentOscInst;
        contentOscInst.set ("osc2.on", 1.0f);
        contentOscInst.set ("osc2.type", 0.0f);
        contentOscInst.set ("osc2.wavetable", 1.0f);
        contentOscInst.set ("osc2.frame", 0.0f);
        OscDisplay contentProbe (10.0);
        ViewCounters contentCounters;
        auto contentUpd = [&] (double ms) { return contentProbe.update (contentOscInst, sel, nullptr, nullptr, ms, contentCounters); };
        check (contentUpd (0.0), "oscillator content probe computes its initial cycle");
        const unsigned long oscRecomputes = contentCounters.recomputes;
        contentOscInst.setContent (std::make_shared<synthyboy::StateContent>());
        check (! contentUpd (1.0) && contentCounters.recomputes == oscRecomputes, "oscillator content replacement can be deferred without being consumed");
        check (contentUpd (200.0) && contentCounters.recomputes > oscRecomputes, "deferred oscillator content replacement is retried at the next budget deadline");
        auto engine = synthyboy::createEngine();
        engine->setContent (synthyboy::StateContent {});
        contentOscInst.preparedOsc = engine->preparedOscContent();
        check (contentOscInst.preparedOsc && contentUpd (201.0) && contentCounters.recomputes == oscRecomputes + 2,
               "a prepared snapshot refreshes the same state object immediately, inside the compute budget interval");
        const uint32_t h0 = v.hash();
        // frame: a multi frame table; the knob and the live (modulated) value both move the picture
        int table = -1;   // the first built-in table whose first and last frame differ
        {
            synthyboy::OscCycle probe;
            synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
            auto set = [&] (const char* k, float x) { pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey (k)->id)] = x; };
            set ("osc1.on", 1.0f);
            std::vector<float> a (synthyboy::OscCycle::kSamples), b (a);
            for (int t = 0; t < synthyboy::kNumBuiltinWavetables && table < 0; ++t)
            {
                set ("osc1.wavetable", static_cast<float> (t));
                set ("osc1.frame", 0.0f);
                probe.computeDisplay (pv, {}, a.data());
                set ("osc1.frame", 100.0f);
                probe.computeDisplay (pv, {}, b.data());
                if (a != b && t != synthyboy::kWavetablePresetTable)
                    table = t;
            }
        }
        check (table >= 0, "a multi frame built-in table exists (" + std::to_string (table) + ")");
        const auto pixels = [] (const OscDisplay& osc)
        {
            auto scene = std::make_unique<gpu::SceneData>();
            gpu::SceneBuilder sb (*scene);
            sb.begin (gpu::kKindOsc, 0, 640, 400);
            sb.clear (0u);
            osc.draw (sb, { 0, 0, 640, 400 }, false);
            osc.draw (sb, { 0, 0, 640, 400 }, true);
            std::vector<uint32_t> raster;
            renderScene (*scene, raster);
            return raster;
        };
        const auto matchFresh = [&] (const float* t, double ms)
        {
            OscDisplay fresh (10.0);
            ViewCounters freshCounters;
            return fresh.update (p.inst, sel, t, nullptr, ms, freshCounters) && pixels (fresh) == pixels (v);
        };
        p.inst.set ("osc2.wavetable", static_cast<float> (table));
        upd (nullptr, 300.0);
        const uint32_t hFrame0 = v.hash();
        p.inst.set ("osc2.frame", 100.0f);
        upd (nullptr, 600.0);
        check (v.hash() != hFrame0, "the frame knob changes the picture (hash " + std::to_string (hFrame0) + " -> " + std::to_string (v.hash()) + ")");
        check (matchFresh (nullptr, 600.0), "changing FRAME draws the same plot as a fresh display (2D: the current wave only)");
        p.inst.set ("osc2.frame", 0.0f);
        upd (nullptr, 900.0);
        check (v.hash() == hFrame0, "... and back to the first picture with the knob back");
        const float live[4] = { 100.0f, 0.0f, 0.0f, 0.0f };
        upd (tg (live[0], live[1], live[2], live[3]), 1100.0);
        const uint32_t hLive = v.hash();
        p.inst.set ("osc2.frame", 100.0f);
        upd (nullptr, 1500.0);
        check (hLive == v.hash(), "a modulated frame position from the readout draws the same picture as the knob at that value");
        // warp
        p.inst.set ("osc2.frame", 0.0f);
        p.inst.set ("osc2.warp.type", 4.0f);
        const float warped[4] = { 0.0f, 80.0f, 0.0f, 0.0f };
        upd (tg (warped[0], warped[1], warped[2], warped[3]), 1800.0);
        check (v.hash() != hFrame0, "a modulated warp amount from the readout changes the picture");
        check (matchFresh (tg (warped[0], warped[1], warped[2], warped[3]), 1800.0),
               "a modulated warp refreshes the plot of a fresh display (2D: the current wave only)");
        (void) h0;
        // the types without a single cycle: the empty frame, honestly
        p.inst.set ("osc2.type", 1.0f);
        upd (nullptr, 2100.0);
        check (v.kind() != synthyboy::OscCycle::Kind::wavetable && v.kind() != synthyboy::OscCycle::Kind::off, "a sample oscillator: no single cycle (an overview or no sample)");
        p.inst.set ("osc2.type", 0.0f);
        p.inst.set ("osc2.on", 0.0f);
        upd (nullptr, 2400.0);
        check (v.kind() == synthyboy::OscCycle::Kind::off, "an oscillator that is off: kind off");
        {
            double energy = 0.0;
            for (float x : v.cycle())
                energy += std::fabs (x);
            check (energy > 10.0, "an oscillator that is off keeps the cycle of its current table (the page draws it dim with an OFF tag, not an empty display)");
        }
        // another oscillator's parameters change nothing
        p.inst.set ("osc2.on", 1.0f);
        upd (nullptr, 2700.0);
        const uint32_t hh = v.hash();
        p.inst.set ("osc1.frame", 77.0f);
        check (! upd (nullptr, 3000.0) && v.hash() == hh, "a parameter of another oscillator changes nothing");

        // STACK follows the same edits as the current wave: a changed warp amount refreshes its frames too; only the frames of the shown view are computed, and a settled view
        // draws what a fresh display draws (the switch animation is over)
        {
            namespace dth = synthyboy_mpc::ui::theme;
            p.inst.set ("osc2.type", 0.0f);
            p.inst.set ("osc2.wavetable", static_cast<float> (table));
            p.inst.set ("osc2.frame", 40.0f);
            p.inst.set ("osc2.warp.type", 4.0f);
            double ms = 3010.0;
            for (int view : { 1 })
            {
                p.inst.setTabView (IInstanceView::kTabViewWaveView, view);
                upd (nullptr, ms);
                check (v.animating() && v.view() == view, "the oscillator display animates to view " + std::to_string (view));
                upd (nullptr, ms += 300.0);
                check (! v.animating() && v.view() == view, "view " + std::to_string (view) + ": the animation is over after waveViewSwitchMs");
                p.inst.set ("osc2.warp.amount", 35.0f);
                upd (nullptr, ms += 300.0);
                check (v.stackFrameCount() == dth::D().stackFrames,
                       "view " + std::to_string (view) + ": the frames of the shown view are computed (" + std::to_string (v.stackFrameCount()) + ")");
                check (matchFresh (nullptr, ms), "view " + std::to_string (view) + ": a changed warp amount refreshes the frames as well as the main trace");
            }
            p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
            upd (nullptr, ms += 50.0);
            upd (nullptr, ms += 300.0);
            check (! v.animating() && v.stackFrameCount() == 0 && v.stackWeight() == 0.0f,
                   "back in 2D the animation is over and the frames are dropped");
            p.inst.set ("osc2.warp.type", 0.0f);
            upd (nullptr, ms += 300.0);
        }
        // the two wave views of the oscillator display: 2D (the current wave only, no frames), STACK (7 / 3 frames); the switch between them is an animation
        namespace dth = synthyboy_mpc::ui::theme;
        p.inst.set ("osc2.type", 0.0f);
        p.inst.set ("osc2.wavetable", static_cast<float> (table));
        p.inst.set ("osc2.frame", 25.0f);
        p.inst.set ("osc2.warp.type", 0.0f);
        p.inst.set ("osc2.unison.voices", 1.0f);
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
        struct Picture
        {
            int curves = 0, cells = 0;                              // the curves outside the bloom layer, the cached cells
            std::vector<std::pair<float, float>> spans;             // x and width of each curve, in drawing order
            bool inside = true, overflow = false;
            uint32_t ops = 0, points = 0;
        };
        const auto pictureOf = [] (const OscDisplay& osc)
        {
            auto scene = std::make_unique<gpu::SceneData>();
            gpu::SceneBuilder sb (*scene);
            sb.begin (gpu::kKindOsc, 0, 640, 400);
            sb.clear (0u);
            osc.draw (sb, { 0, 0, 640, 400 }, false);
            osc.draw (sb, { 0, 0, 640, 400 }, true);
            Picture pic;
            pic.overflow = sb.overflow;
            pic.ops = scene->numOps;
            pic.points = scene->numPoints;
            bool inGlow = false;
            for (uint32_t k = 0; k < scene->numOps; ++k)
            {
                const gpu::SceneOp& op = scene->ops[k];
                if (op.op == gpu::kOpGlowBegin) { inGlow = true; continue; }
                if (op.op == gpu::kOpGlowEnd) { inGlow = false; continue; }
                if (op.op == gpu::kOpCellBegin) ++pic.cells;
                if (op.op == gpu::kOpCurve && ! inGlow)
                {
                    const int first = static_cast<int> (op.f[0] + 0.5f), pts = static_cast<int> (op.f[1] + 0.5f);
                    ++pic.curves;
                    pic.spans.push_back ({ op.f[2], op.f[3] });
                    if (op.f[2] < 0.0f || op.f[2] + op.f[3] > 640.0f)
                        pic.inside = false;
                    for (int j = 0; j < pts; ++j)
                        if (scene->y[first + j] < 0.0f || scene->y[first + j] > 400.0f)
                            pic.inside = false;
                }
                else if (op.op == gpu::kOpLine)
                {
                    if (op.f[0] < 0.0f || op.f[0] > 640.0f || op.f[2] < 0.0f || op.f[2] > 640.0f
                        || op.f[1] < 0.0f || op.f[1] > 400.0f || op.f[3] < 0.0f || op.f[3] > 400.0f)
                        pic.inside = false;
                }
            }
            return pic;
        };
        OscDisplay d2d (-1.0), dStack (-1.0);
        ViewCounters c2d, cStack;
        check (d2d.update (p.inst, sel, nullptr, nullptr, 3100.0, c2d) && d2d.view() == 0 && ! d2d.animating(), "oscillator display 2D baseline computes");
        check (d2d.stackFrameCount() == 0, "2D computes no frames: the stack is not computed");
        check (d2d.hasFrames(), "2D still knows the table has frames that differ (the toggle stays shown)");
        const Picture pic2d = pictureOf (d2d);
        check (pic2d.curves == 1 && ! pic2d.overflow && pic2d.inside, "2D draws exactly one wave curve and no stack curves (" + std::to_string (pic2d.curves) + ")");
        const std::vector<uint32_t> px2dBefore = pixels (d2d);
        p.inst.set ("osc2.unison.voices", 4.0f);
        check (d2d.update (p.inst, sel, nullptr, nullptr, 3500.0, c2d), "unison voices changed");
        const Picture pic2dUnison = pictureOf (d2d);
        const int hairs = std::min (3, dth::D().unisonHairs);
        check (pic2dUnison.curves == 1 + hairs, "2D with 4 unison voices draws the wave curve + " + std::to_string (hairs) + " unison hairlines, no stack curves (" + std::to_string (pic2dUnison.curves) + ")");
        p.inst.set ("osc2.unison.voices", 1.0f);
        d2d.update (p.inst, sel, nullptr, nullptr, 3900.0, c2d);

        // STACK: the old 2D stack drawing (the frames behind the current wave, all over the same x range)
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        check (dStack.update (p.inst, sel, nullptr, nullptr, 3200.0, cStack) && dStack.view() == 1 && ! dStack.animating() && dStack.stackWeight() == 1.0f,
               "oscillator display STACK adopts the view at its first picture (no animation)");
        check (dStack.stackFrameCount() == dth::D().stackFrames, "STACK computes the stack frames");
        const Picture picStack = pictureOf (dStack);
        check (picStack.curves == dth::D().stackFrames + 1 && picStack.inside, "STACK draws " + std::to_string (dth::D().stackFrames) + " frames + the current wave (" + std::to_string (picStack.curves) + ")");
        bool sameX = true;
        for (const auto& sp : picStack.spans)
            sameX = sameX && sp.first == picStack.spans[0].first && sp.second == picStack.spans[0].second;
        check (sameX, "STACK frames cover the same x range as the current wave");

        check (dStack.hash() != d2d.hash(), "STACK display hash differs from 2D");
        std::printf ("INFO  osc_display STACK scene: numOps=%u, numPoints=%u\n", picStack.ops, picStack.points);
        check (! picStack.overflow && picStack.points < static_cast<uint32_t> (gpu::kMaxVertices) && picStack.ops < static_cast<uint32_t> (gpu::kMaxOps),
               "STACK scene stays well inside kMaxVertices and kMaxOps");

        // the switch animation 2D -> STACK: the weight a runs from 0 to 1 over waveViewSwitchMs, the frames come out of the current wave's 2D place
        const double switchMs = dth::L().waveViewSwitchMs;
        OscDisplay dv (-1.0);
        ViewCounters cv;
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
        dv.update (p.inst, sel, nullptr, nullptr, 4000.0, cv);
        dv.update (p.inst, sel, nullptr, nullptr, 4800.0, cv);
        check (pictureOf (dv).cells == 2 && ! dv.animating(), "a settled 2D display draws cached (ground cell + data cell)");
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        check (dv.update (p.inst, sel, nullptr, nullptr, 5000.0, cv) && dv.animating() && dv.view() == 1, "a toggle starts the animation");
        check (dv.stackWeight() == 0.0f && dv.stackFrameCount() == dth::D().stackFrames, "it starts at a = 0 and the stack frames are computed when the switch starts");
        check (dv.update (p.inst, sel, nullptr, nullptr, 5000.0 + 0.5 * switchMs, cv), "a picture is requested in the middle of the switch");
        const float aMid = dv.stackWeight();
        check (aMid > 0.0f && aMid < 1.0f && std::fabs (aMid - 0.5f) < 0.001f, "in the middle of waveViewSwitchMs a is strictly between 0 and 1 (smoothstep: " + std::to_string (aMid) + ")");
        const Picture picMid = pictureOf (dv);
        check (picMid.curves == picStack.curves && picMid.cells == 1,
               "the intermediate picture draws every frame (" + std::to_string (picMid.curves) + " curves) and is drawn hot, not cached (" + std::to_string (picMid.cells) + " cell)");
        check (pixels (dv) != pixels (dStack) && pixels (dv) != px2dBefore, "the intermediate picture is neither the 2D nor the STACK picture");
        float aPrev = aMid;
        bool rising = true;
        for (int tenth = 6; tenth <= 9; ++tenth)
        {
            dv.update (p.inst, sel, nullptr, nullptr, 5000.0 + 0.1 * tenth * switchMs, cv);
            rising = rising && dv.stackWeight() >= aPrev;
            aPrev = dv.stackWeight();
        }
        check (rising && aPrev < 1.0f && dv.animating(), "a rises monotonically until the end of the duration");
        check (dv.update (p.inst, sel, nullptr, nullptr, 5000.0 + switchMs + 1.0, cv) && ! dv.animating() && dv.stackWeight() == 1.0f,
               "after the duration the weight is the STACK view's exactly (a = 1) and a last picture is requested");
        check (pixels (dv) == pixels (dStack), "after the duration it is the final STACK picture (the picture of a fresh STACK display)");
        dv.update (p.inst, sel, nullptr, nullptr, 5000.0 + switchMs + 600.0, cv);
        check (pictureOf (dv).cells == 2, "once the data has settled the drawing is cached again");

        // STACK -> 2D: the frames stay until a reaches 0, then they are dropped
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
        double tBack = 6000.0;
        dv.update (p.inst, sel, nullptr, nullptr, tBack, cv);
        dv.update (p.inst, sel, nullptr, nullptr, tBack + 0.5 * switchMs, cv);
        check (dv.animating() && dv.stackWeight() > 0.0f && dv.stackWeight() < 1.0f && dv.stackFrameCount() == dth::D().stackFrames, "animating back to 2D the stack frames stay while a > 0");
        check (pictureOf (dv).curves == picStack.curves, "... and are drawn (fading)");
        dv.update (p.inst, sel, nullptr, nullptr, tBack + switchMs + 1.0, cv);
        check (! dv.animating() && dv.stackWeight() == 0.0f && dv.stackFrameCount() == 0 && pictureOf (dv).curves == 1, "at a = 0 the stack is dropped and 2D draws the current wave alone");
        check (pixels (dv) == px2dBefore, "2D output is identical after toggling STACK off");

        // a display that was not on screen adopts a changed view at once (no animation)
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
        check (dv.update (p.inst, sel, nullptr, nullptr, 20000.0, cv) && ! dv.animating() && dv.view() == 0 && dv.stackWeight() == 0.0f, "a display not updated for a while adopts a changed view without animating");

        // reduced detail uses stackFrames = 3
        dth::setDetail (2);
        ViewCounters cRed;
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        OscDisplay dRedStack (-1.0);
        dRedStack.update (p.inst, sel, nullptr, nullptr, 3400.0, cRed);
        check (pictureOf (dRedStack).curves == dth::kDetailReduced.stackFrames + 1, "STACK reduced detail draws 3 stack curves + 1 main curve");

        // Bit Reduced Sine's current wave near 89% is close to every probe even
        // though the probes differ from one another. Keep the toggle and background.
#ifdef SYNTHYBOY_REPO_ROOT
        const std::string repoRoot = SYNTHYBOY_REPO_ROOT;
#else
        const std::string repoRoot = ".";
#endif
        std::ifstream bitFile (repoRoot + "/content/factory-wavetables/Digital/bit_reduced_sine.flac", std::ios::binary);
        std::vector<uint8_t> bitBytes ((std::istreambuf_iterator<char> (bitFile)), std::istreambuf_iterator<char>());
        check (! bitBytes.empty(), "the Bit Reduced Sine factory FLAC fixture is readable");
        synthyboy::MemoryContentStore bitStore;
        bitStore.add ("test", "bit_reduced_sine.flac", std::move (bitBytes));
        auto bitContent = std::make_shared<synthyboy::StateContent>();
        synthyboy::ContentWavetable bitTable;
        bitTable.osc = 1;
        bitTable.ref.pack = "test";
        bitTable.ref.file = "bit_reduced_sine.flac";
        bitContent->wavetables.push_back (bitTable);
        auto bitEngine = synthyboy::createEngine();
        bitEngine->setContentStore (&bitStore);
        bitEngine->setContent (*bitContent);
        FakeInstance bitInst;
        bitInst.setContent (bitContent);
        bitInst.preparedOsc = bitEngine->preparedOscContent();
        bitInst.set ("osc1.on", 1.0f);
        bitInst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeWavetable));
        bitInst.set ("osc1.wavetable", static_cast<float> (synthyboy::kWavetablePresetTable));
        bitInst.set ("osc1.frame", 100.0f * 227.0f / 255.0f);
        OscPageUi bitPage;
        bitPage.setHostBackground (true);
        UiStack bitStack;
        bitStack.openFull (OscPageUi::kElementPage);
        page::Input bitInput;
        bitInput.instance = 1;
        bitPage.update (bitInst, bitStack, 100.0, bitInput);
        check (bitPage.hasWaveViewToggle(), "Bit Reduced Sine shows STACK when the page first opens near 89%");
        bitInst.setTabView (IInstanceView::kTabViewWaveView, 1);
        bitPage.update (bitInst, bitStack, 200.0, bitInput);
        bitPage.update (bitInst, bitStack, 500.0, bitInput);
        check (bitPage.hasWaveViewToggle() && pictureOf (bitPage.display()).curves == dth::D().stackFrames + 1,
               "Bit Reduced Sine keeps the toggle and draws its background at the same WT POS");
        dth::setDetail (1);
        p.inst.setTabView (IInstanceView::kTabViewWaveView, 0);
    }
    // ---- the controller with several views -------------------------------------------------------------------------------------------------------------------------------
    {
        TempDir dir;
        FakePlane plane;
        FakeFrame frame; frame.views = testlayout::kViews;
        CpuCurveRenderer renderer;
        FakeInstance inst;
        SynthyBoyController ctl (plane, frame, renderer, dir.paths(), Timing(), 10.0, nullptr, nullptr, &testlayout::pageSet());
        inst.numTargets = 16;
        ctl.attach (&inst);
        double now = 0.0;
        auto run = [&] (double ms) { const double end = now + ms; while (now < end) { now += 10.0; ctl.tick (now); } };
        auto until = [&] (auto cond, double maxMs) { const double s = now; while (now - s < maxMs) { now += 10.0; ctl.tick (now); if (cond()) return now - s; } return -1.0; };
        auto line = [&] (const char* key) -> std::string
        {
            const std::string t = dir.read ("status.txt");
            const size_t q = t.find (std::string (key) + ": ");
            if (q == std::string::npos) return "";
            return t.substr (q + std::strlen (key) + 2, t.find ('\n', q) - q - std::strlen (key) - 2);
        };
        auto viewIndex = [] (const char* name) { for (int i = 0; i < testlayout::kNumViews; ++i) if (std::string (testlayout::kViews[i].name) == name) return i; return -1; };
        const int lfo2 = viewIndex ("lfo2"), f1 = viewIndex ("filter1");
        check (lfo2 >= 0 && f1 >= 0, "the layout has filter1 and lfo2");
        // the LFO 2 tab is on screen
        frame.setView (lfo2, true, 90);
        check (until ([&] { return plane.planeOn; }, 500) >= 0, "the markers of LFO 2: the plane is on");
        const layout::Rect& r = testlayout::kViews[lfo2].region;
        check (plane.lastRect == uiRectToPanel (90, Rect { r.x, r.y, r.w, r.h }, 800, 1280), "the plane is the LFO 2 region");
        run (1200);
        check (line ("state") == "visible" && line ("view") == "lfo2" && ! line ("lfo_shape_hash").empty(), "the status file names the view (lfo2) and has its numbers");
        check (line ("markers_read_lfo2").find ("left=") == 0, "the status file has the marker reads of every view");
        // nothing changes: nothing is drawn
        int shown = plane.presented;
        run (3000);
        check (plane.presented == shown, "an idle LFO view: no picture in 3 s");
        // a held note: the cursor runs at about 30 pictures a second, and stops when the voice ends
        inst.hasLive = true;
        inst.voices = 1;
        const int before = plane.presented;
        for (int i = 0; i < 90; ++i) { inst.lfoPhase[1] = std::fmod (0.011f * (float) i, 1.0f); now += 33.0; ctl.tick (now); }
        const int frames = plane.presented - before;
        check (frames >= 70 && frames <= 92, "the cursor moves every 33 ms for 3 s: " + std::to_string (frames) + " pictures (about 30 a second)");
        inst.lfoPhase[1] = -1.0f; inst.voices = 0;
        run (400);
        shown = plane.presented;
        run (2000);
        check (plane.presented == shown, "the voice is gone: the cursor is gone and the pictures stop");
        // nothing on screen: off
        frame.setView (lfo2, false, 90);
        check (until ([&] { return ! plane.planeOn; }, 500) >= 0 && ctl.state() == "hidden: no view on screen", "no markers: the plane goes");
        // filter 1 and its live values (targets 0 and 1)
        frame.setView (f1, true, 90);
        inst.set ("filter1.on", 1.0f);
        inst.set ("filter1.cutoff", 900.0f);
        until ([&] { return plane.planeOn; }, 500);
        run (1200);
        check (line ("view") == "filter1" && ! line ("curve_hash").empty(), "the Filter 1 tab: the status names filter1 and has the curve hash");
        const std::string hashA = line ("curve_hash");
        inst.liveCutoff = 3000.0f; inst.liveRes = 40.0f;
        inst.hasLive = true;
        run (1300);
        check (line ("curve_hash") != hashA && std::stof (line ("live_cutoff_hz")) > 2999.0f, "the live values of the filter 1 targets move the Filter 1 curve (status: cutoff " + line ("live_cutoff_hz") + ")");
        check (line ("view_lfo2").find ("updates=") == 0 && line ("view_filter1").find ("frames=") != std::string::npos, "the status file has the counters of every view");
        // the dump is the visible view's data
        dir.touch ("dump");
        run (1500);
        check (dir.read ("curve.txt").find ("# view filter1:") == 0, "the dump switch writes the data of the visible view (filter1)");
    }
    // ---- two instances with different settings: every view type shows the data of the instance whose slot colour is on screen ---------------------------------------------------
    {
        struct Shot { std::vector<uint32_t> picture; uint32_t hash = 0; };
        auto viewIndex = [] (const char* name) { for (int i = 0; i < testlayout::kNumViews; ++i) if (std::string (testlayout::kViews[i].name) == name) return i; return -1; };
        // the setups of the two instances; the reference is a controller with ONE instance of the same settings
        auto setupA = [] (FakeInstance& i)
        {
            i.numTargets = 16;
            i.set ("lfo2.shape", 0.0f); i.set ("lfo2.rate", 2.0f);
            i.set ("osc3.on", 1.0f); i.set ("osc3.wavetable", 0.0f);
            i.set ("filter1.on", 1.0f); i.set ("filter1.cutoff", 900.0f);
        };
        auto setupB = [] (FakeInstance& i)
        {
            i.numTargets = 16;
            i.set ("lfo2.shape", 4.0f); i.set ("lfo2.rate", 5.0f); i.set ("lfo2.phase", 90.0f);
            i.set ("osc3.on", 1.0f); i.set ("osc3.wavetable", 3.0f); i.set ("osc3.warp.amount", 60.0f);
            i.set ("filter1.on", 1.0f); i.set ("filter1.cutoff", 4000.0f);
            i.hasLive = true; i.voices = 1; i.lfoPhase[1] = 0.3f;
        };
        auto shot = [&] (const char* view, auto setup)
        {
            TempDir dir; FakePlane plane; FakeFrame frame; CpuCurveRenderer renderer; FakeInstance inst; frame.views = testlayout::kViews;
            SynthyBoyController ctl (plane, frame, renderer, dir.paths(), Timing(), 10.0, nullptr, nullptr, &testlayout::pageSet());
            setup (inst);
            ctl.attach (&inst);
            const int v = viewIndex (view);
            frame.setView (v, true, 90);
            double now = 0.0;
            for (int i = 0; i < 80; ++i) { now += 10.0; ctl.tick (now); }
            Shot s;
            s.picture = plane.shownCopy;
            s.hash = ctl.currentView() ? ctl.currentView()->hash() : 0u;
            return s;
        };
        TempDir dir; FakePlane plane; FakeFrame frame; CpuCurveRenderer renderer; FakeInstance a, b; frame.views = testlayout::kViews;
        SynthyBoyController ctl (plane, frame, renderer, dir.paths(), Timing(), 10.0, nullptr, nullptr, &testlayout::pageSet());
        setupA (a); setupB (b);
        check (ctl.attach (&a) == 0 && ctl.attach (&b) == 1, "two instances: slots 0 and 1");
        double now = 0.0;
        auto run = [&] (double ms) { const double end = now + ms; while (now < end) { now += 10.0; ctl.tick (now); } };
        auto until = [&] (auto cond, double maxMs) { const double s0 = now; while (now - s0 < maxMs) { now += 10.0; ctl.tick (now); if (cond()) return now - s0; } return -1.0; };
        for (const char* name : { "lfo2", "filter1" })
        {
            const int v = viewIndex (name);
            const Shot refA = shot (name, setupA), refB = shot (name, setupB);
            frame.setView (v, true, 90);
            frame.setViewInstance (v, 0, true, 90);
            until ([&] { return plane.planeOn && ctl.currentIndex() == v && ctl.activeSlot() == 0; }, 600);
            run (300);
            const bool aOk = ctl.currentView() && ctl.currentView()->hash() == refA.hash && plane.shownCopy == refA.picture;
            frame.setViewInstance (v, 1, true, 90);
            const double t = until ([&] { return ctl.activeSlot() == 1 && ctl.currentView() && ctl.currentView()->hash() == refB.hash; }, 1000);
            run (300);
            const bool bOk = plane.shownCopy == refB.picture;
            check (aOk, std::string (name) + ": slot 0 colour: the data and the picture of instance 0");
            check (t >= 0 && t <= 200 && bOk, std::string (name) + ": slot 1 colour: instance 1's data and picture within 200 ms (took " + std::to_string (t) + " ms)");
            check (refA.hash != refB.hash || refA.picture != refB.picture, std::string (name) + ": (the two instances really draw differently)");
            frame.setView (v, false, 90);
            until ([&] { return ! plane.planeOn; }, 500);
        }
        // the cursor of a voice that plays on instance 1 shows only while instance 1's colour is on screen
        const int lfo2 = viewIndex ("lfo2");
        frame.setView (lfo2, true, 90);
        frame.setViewInstance (lfo2, 0, true, 90);
        until ([&] { return plane.planeOn && ctl.activeSlot() == 0; }, 600);
        run (200);
        const std::vector<uint32_t> noCursor = plane.shownCopy;
        frame.setViewInstance (lfo2, 1, true, 90);
        until ([&] { return ctl.activeSlot() == 1; }, 600);
        run (200);
        check (plane.shownCopy != noCursor, "lfo2: the playing voice of instance 1 is drawn only on instance 1's page");
        // the status file names the instance
        run (1200);
        const std::string t = dir.read ("status.txt");
        check (t.find ("instance_slot: 1") != std::string::npos && t.find ("view: lfo2") != std::string::npos && t.find ("instance_slots_alive: 0003") != std::string::npos, "the status file says view lfo2, instance_slot 1, slots alive 0003");
        ctl.detach (&a);
        ctl.detach (&b);
    }
    // ---- the Play view: its three data sources follow the selectors, one panel at a time --------------------------------------------------------------------------
    {
        FakeInstance inst;
        for (int k = 1; k <= 4; ++k)
        {
            inst.set (("osc" + std::to_string (k) + ".on").c_str(), 1.0f);
            inst.set (("osc" + std::to_string (k) + ".wavetable").c_str(), static_cast<float> (k));
            inst.set (("osc" + std::to_string (k) + ".frame").c_str(), 10.0f * static_cast<float> (k));
        }
        for (int k = 1; k <= 6; ++k)
        {
            inst.set (("env" + std::to_string (k) + ".attack").c_str(), 40.0f * static_cast<float> (k));
            inst.set (("env" + std::to_string (k) + ".sustain").c_str(), 100.0f - 12.0f * static_cast<float> (k));
        }
        for (int k = 1; k <= 10; ++k)
        {
            inst.set (("lfo" + std::to_string (k) + ".shape").c_str(), static_cast<float> (k % 8));
            inst.set (("lfo" + std::to_string (k) + ".rate").c_str(), 0.5f + static_cast<float> (k));
        }
        PlayView v (2, -1.0);
        double now = 0.0;
        auto step = [&] { ViewInput in; in.instance = &inst; in.nowMs = (now += 500.0); return v.update (in); };
        check (step() && v.valid() && v.selection (0) == 1 && v.selection (1) == 1 && v.selection (2) == 1, "the first update: all three panels have data, selection 1 / 1 / 1");
        std::set<uint32_t> osc, env, lfo;
        bool otherPanelsStill = true, changed = true;
        uint32_t h[3] = { v.panelHash (0), v.panelHash (1), v.panelHash (2) };
        osc.insert (h[0]); env.insert (h[1]); lfo.insert (h[2]);
        for (int k = 2; k <= 5; ++k) { inst.playSel[0] = k; changed = step() && changed; osc.insert (v.panelHash (0)); otherPanelsStill = otherPanelsStill && v.panelHash (1) == h[1] && v.panelHash (2) == h[2] && v.selection (0) == k; }
        for (int k = 2; k <= 6; ++k) { inst.playSel[1] = k; changed = step() && changed; env.insert (v.panelHash (1)); otherPanelsStill = otherPanelsStill && v.selection (1) == k; }
        for (int k = 2; k <= 10; ++k) { inst.playSel[2] = k; changed = step() && changed; lfo.insert (v.panelHash (2)); otherPanelsStill = otherPanelsStill && v.selection (2) == k; }
        check (changed, "every selector change makes the view ask for a new picture at once (no wait for the compute budget)");
        check (osc.size() == 5 && env.size() == 6 && lfo.size() == 10, "the data hash of a panel is different for every instance: A, B, C, D, Noise, 6 envelopes, 10 LFOs (" + std::to_string (osc.size()) + " / " + std::to_string (env.size()) + " / " + std::to_string (lfo.size()) + ")");
        check (otherPanelsStill, "a selector changes its own panel's selection (the other panels keep theirs)");
        // a parameter of the selected instance moves the picture, a parameter of another instance does not
        inst.playSel[1] = 3;
        step();
        const uint32_t e3 = v.panelHash (1);
        inst.set ("env4.attack", 5000.0f);
        step();
        check (v.panelHash (1) == e3, "a parameter of an instance that is not selected does not move the picture");
        inst.set ("env3.attack", 5000.0f);
        check (step() && v.panelHash (1) != e3, "a parameter of the selected instance does");
        // out of range selections are limited to what the engine has
        inst.playSel[0] = 9; inst.playSel[1] = 0; inst.playSel[2] = 99;
        step();
        check (v.selection (0) == 5 && v.selection (1) == 1 && v.selection (2) == 10, "a selection outside the instances is limited to the first / last");
        // Compact Play LFOs have the same budgeted content dependency.  Keep
        // parameters identical and change only the custom shape snapshot.
        FakeInstance contentInst;
        contentInst.set ("lfo1.shape", 12.0f);
        auto shapeA = std::make_shared<synthyboy::StateContent>();
        synthyboy::ContentLfoShape triangle;
        triangle.lfo = 1;
        triangle.points = { synthyboy::ContentPoint (0.0f, 0.0f), synthyboy::ContentPoint (0.5f, 1.0f), synthyboy::ContentPoint (1.0f, 0.0f) };
        shapeA->lfoShapes.push_back (triangle);
        contentInst.setContent (shapeA);
        PlayView contentView (1, 10.0);
        ViewInput contentIn;
        contentIn.instance = &contentInst;
        contentIn.nowMs = 0.0;
        check (contentView.update (contentIn), "compact Play LFO computes its initial custom shape");
        const uint32_t contentHash = contentView.panelHash (2);
        auto shapeB = std::make_shared<synthyboy::StateContent> (*shapeA);
        shapeB->lfoShapes[0].points[1].y = -1.0f;
        contentInst.setContent (shapeB);
        contentIn.nowMs = 1.0;
        contentView.update (contentIn);
        check (contentView.panelHash (2) == contentHash, "compact Play LFO keeps the old shape while its deferred budget is closed");
        contentIn.nowMs = 200.0;
        check (contentView.update (contentIn) && contentView.panelHash (2) != contentHash, "compact Play LFO retries an identical-parameter content change when due");
        // the status file names the view and the three instances
        std::ostringstream o;
        v.writeStatus (o);
        const std::string st = o.str();
        check (st.find ("play_view: play1") != std::string::npos && st.find ("play_highlight: 2") != std::string::npos && st.find ("play_osc: 5") != std::string::npos && st.find ("play_env: 1") != std::string::npos
               && st.find ("play_lfo: 10") != std::string::npos && st.find ("play_env_hash:") != std::string::npos, "the status lines name the view, the highlight and the three selected instances, with a hash per panel");
        // Osc A..D draw their own waveforms / Sub type, Noise the noise display
        inst.set ("osc1.on", 1.0f);
        inst.playSel[0] = 1; step();
        std::ostringstream o1; v.writeStatus (o1);
        check (v.selection (0) == 1 && o1.str().find ("play_osc_kind: wavetable") != std::string::npos && play::title (0, 1) == "OSC A" && play::title (0, 5) == "NOISE" && play::title (0, 3) == "OSC C" && play::title (0, 4) == "OSC D", "Osc A: its waveform picture; the titles are OSC A .. OSC D, NOISE");
        inst.set ("osc2.level", 33.0f);
        inst.playSel[0] = 2; step();
        const uint32_t oscB = v.panelHash (0);
        inst.set ("osc1.level", 77.0f); step();
        check (v.panelHash (0) == oscB, "instance 2 is oscillator B (osc2): a parameter of osc1 does not move its picture");
        // the live dot and cursor move the picture
        inst.playSel[1] = 2; inst.playSel[2] = 5; step();
        const uint32_t before = v.hash();
        synthyboy::LiveValues lv; inst.hasLive = true; inst.live (lv);
        lv.lfoPhase[4] = 0.5f; lv.envFineStage[1] = 2.0f; lv.envFineFraction[1] = 0.5f;
        ViewInput in; in.instance = &inst; in.live = &lv; in.nowMs = (now += 500.0);
        check (v.update (in) && v.hash() == before, "a held note: the dot and the cursor change the picture but not the data hash (that is the data only)");
        lv.lfoPhase[4] = 0.9f;
        in.nowMs = (now += 500.0);
        check (v.update (in), "the cursor moves on");

        // Play compact view draws the stack when waveView is 1 (and has no toggle)
        int playTable = -1;
        {
            synthyboy::OscCycle probe;
            synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
            pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.on")->id)] = 1.0f;
            std::vector<float> a (synthyboy::OscCycle::kSamples), b (a);
            for (int t = 0; t < synthyboy::kNumBuiltinWavetables && playTable < 0; ++t)
            {
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.wavetable")->id)] = static_cast<float> (t);
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 0.0f;
                probe.computeDisplay (pv, {}, a.data());
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 100.0f;
                probe.computeDisplay (pv, {}, b.data());
                if (a != b && t != synthyboy::kWavetablePresetTable)
                    playTable = t;
            }
        }
        synthyboy_mpc::ui::theme::setDetail (1);
        UiStack playStack;
        inst.playSel[0] = 1;   // Osc A (osc1)
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (playTable));
        inst.set ("osc1.frame", 30.0f);
        inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        in.io = &inst;
        in.ui = &playStack;
        in.nowMs = (now += 500.0);
        check (v.update (in), "PlayView updates for the STACK wavetable view");
        in.nowMs = (now += 300.0);
        v.update (in);   // the view switch of the display is an animation (waveViewSwitchMs): the picture below is the settled one
        auto playScene = std::make_unique<gpu::SceneData>();
        gpu::SceneBuilder playSb (*playScene);
        check (v.describe (playSb, 0, PlayView::kW, PlayView::kH), "PlayView describes scene");
        int playCurves = 0;
        bool playGlow = false;
        for (uint32_t k = 0; k < playScene->numOps; ++k)
        {
            const gpu::SceneOp& op = playScene->ops[k];
            if (op.op == gpu::kOpGlowBegin) { playGlow = true; continue; }
            if (op.op == gpu::kOpGlowEnd) { playGlow = false; continue; }
            if (op.op == gpu::kOpCurve && ! playGlow)
                ++playCurves;
        }
        check (playCurves >= synthyboy_mpc::ui::theme::D().stackFrames + 1, "PlayView compact oscillator draws the stack curves when waveView=1 (" + std::to_string (playCurves) + ")");
        // A real engine readout drives the compact controls in plain units.
        std::vector<int> targets;
        v.targets (targets);
        auto engine = synthyboy::createEngine();
        engine->prepare (48000, 256, synthyboy::qualityForTier (synthyboy::Tier::high));
        engine->setReadoutTargets (targets.data(), static_cast<int> (targets.size()));
        const auto set = [&] (const char* key, float value)
        {
            engine->setParam (synthyboy::findParamByKey (key)->id, value);
        };
        for (const char* key : { "osc1.pan", "noise.pan" })
        {
            inst.set (key, 0.0f);
            set (key, 0.0f);
        }
        for (const char* key : { "osc1.level", "noise.level" })
        {
            inst.set (key, 50.0f);
            set (key, 50.0f);
        }
        inst.set ("noise.on", 1.0f);
        set ("noise.on", 1.0f);
        set ("osc1.on", 1.0f);
        int fixed = 0;
        for (size_t i = 0; i < synthyboy::modSourceCount(); ++i)
            if (std::strcmp (synthyboy::modSourceTable()[i].key, "fixed") == 0)
                fixed = static_cast<int> (i + 1);
        check (fixed > 0, "fixed modulation source exists");
        for (const auto& route : { std::pair { "mod01.", "osc1.pan" }, std::pair { "mod02.", "osc1.level" },
                                    std::pair { "mod03.", "noise.pan" }, std::pair { "mod04.", "noise.level" } })
        {
            const std::string slot = route.first;
            set ((slot + "source").c_str(), static_cast<float> (fixed));
            const int param = uibind::indexOfKey (route.second);
            const int dst = synthyboy::modDestinationChoiceOf (static_cast<size_t> (param));
            check (dst > 0 && std::find (targets.begin(), targets.end(), param) != targets.end(), route.second);
            set ((slot + "destination").c_str(), static_cast<float> (dst));
        }
        set ("mod01.amount", 25.0f);
        set ("mod02.amount", -25.0f);
        set ("mod03.amount", -25.0f);
        set ("mod04.amount", 25.0f);
        float left[256], right[256];
        for (int block = 0; block < 16; ++block)
            engine->process (nullptr, 0, left, right, 256);
        synthyboy::LiveValues outputLive;
        check (engine->copyReadout (outputLive) && outputLive.numTargets == static_cast<int> (targets.size()),
               "engine publishes all Play targets");
        in.targets = outputLive.target;
        const auto outputArcs = [&]
        {
            in.nowMs = (now += 16.0);
            v.update (in);
            gpu::SceneBuilder scene (*playScene);
            v.describe (scene, 0, PlayView::kW, PlayView::kH);
            std::vector<uint32_t> arcs;
            for (uint32_t k = 0; k < playScene->numOps; ++k)
            {
                const auto& op = playScene->ops[k];
                if (op.op == gpu::kOpArc && (op.rgba == 0x19c6e0d8u || op.rgba == 0xf2705ad8u))
                {
                    arcs.push_back (op.rgba);
                    const int marker = op.rgba == 0x19c6e0d8u ? 4 : 3;
                    const float x = op.f[0] + std::cos (op.f[marker]) * op.f[2];
                    const float y = op.f[1] + std::sin (op.f[marker]) * op.f[2];
                    const auto* dot = k + 1 < playScene->numOps ? &playScene->ops[k + 1] : nullptr;
                    check (dot != nullptr && dot->op == gpu::kOpDisc && dot->rgba == 0xffffffffu
                               && std::fabs (dot->f[0] - x) < 0.001f && std::fabs (dot->f[1] - y) < 0.001f,
                           "live marker is on the signed end of the modulation arc");
                }
            }
            return arcs;
        };
        check (outputArcs() == std::vector<uint32_t> { 0xf2705ad8u, 0x19c6e0d8u }, "Osc A LEVEL down on the left and PAN up on the right");
        inst.playSel[0] = synthyboy_mpc::playosc::kNoise;
        check (outputArcs() == std::vector<uint32_t> { 0x19c6e0d8u, 0xf2705ad8u }, "Noise LEVEL up on the left and PAN down on the right on the first update");
        inst.set ("noise.on", 0.0f);
        check (outputArcs().empty(), "an inactive source has no output markers");
        inst.playSel[0] = synthyboy_mpc::playosc::kA;
        in.targets = nullptr;
        check (outputArcs().empty(), "an unavailable readout has no output markers");
        // Play Q group 4 (extraTargets): [PLAY OSC, OSC FILTER, PLAY ENV, PLAY LFO]
        inst.playSel[0] = 1;
        inst.playSel[2] = 3;
        in.nowMs = (now += 500.0);
        v.update (in);
        int extra[4] = { -1, -1, -1, -1 };
        v.extraTargets (extra);
        check (extra[0] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayOsc, synthyboy_mpc::QRouter::kVirtual)
               && extra[1] == synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.destination")->id)
               && extra[2] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayEnv, synthyboy_mpc::QRouter::kVirtual)
               && extra[3] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayLfo, synthyboy_mpc::QRouter::kVirtual),
               "PlayView extraTargets binds [PlayOsc, osc1.destination, PlayEnv, PlayLfo]");
        inst.playSel[0] = synthyboy_mpc::playosc::kNoise;
        in.nowMs = (now += 500.0);
        v.update (in);
        v.extraTargets (extra);
        check (extra[0] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayOsc, synthyboy_mpc::QRouter::kVirtual)
               && extra[1] == synthyboy::findParamIndex (synthyboy::findParamByKey ("noise.filter")->id)
               && extra[2] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayEnv, synthyboy_mpc::QRouter::kVirtual)
               && extra[3] == synthyboy_mpc::QRouter::encode (PlayView::kVirtPlayLfo, synthyboy_mpc::QRouter::kVirtual),
               "PlayView extraTargets binds [PlayOsc, noise.filter, PlayEnv, PlayLfo] for Noise");
        inst.playSel[0] = 1;
        {
            namespace nu = synthyboy_mpc::nativeui;
            auto keyIdx = [] (const char* k) { return synthyboy::findParamIndex (synthyboy::findParamByKey (k)->id); };
            LfoUi lfoQ;
            UiStack lfoStack;
            int ct[4] = { -1, -1, -1, -1 };

            uibind::chooseLfo (inst, 3);
            inst.set ("lfo3.sync", 0.0f);
            inst.set ("lfo3.sync_type", 0.0f);
            inst.set ("lfo3.fade_in", 250.0f);
            lfoQ.update (inst, lfoStack, now, nullptr);
            lfoQ.compactTargets (ct);
            check (ct[0] == keyIdx ("lfo3.shape") && ct[1] == keyIdx ("lfo3.sync_type")
                   && ct[2] == keyIdx ("lfo3.rate") && ct[3] == keyIdx ("lfo3.fade_in"),
                   "LfoUi compactTargets binds [shape, sync_type, rate, fade_in] for standard LFO in Retrigger");
            check (lfoQ.displayData().riseShare > 0.0f,
                   "LfoUi displayData populates riseShare > 0 when sync_type != 1 and fade_in > 0");

            inst.set ("lfo3.sync_type", 1.0f);   // Free-run
            lfoQ.update (inst, lfoStack, (now += 50.0), nullptr);
            lfoQ.compactTargets (ct);
            check (ct[0] == keyIdx ("lfo3.shape") && ct[1] == keyIdx ("lfo3.sync_type")
                   && ct[2] == keyIdx ("lfo3.rate") && ct[3] == keyIdx ("lfo3.fade_in"),
                   "LfoUi compactTargets keeps FADE IN in Free-run (the engine applies it)");
            check (lfoQ.freeRun() && lfoQ.displayData().riseShare > 0.0f,
                   "LfoUi keeps riseShare in Free-run (sync_type == 1)");

            // Free-run also gates kRise out of nativeView and LFO page Rate Q-group
            struct NativeLfoInst final : FakeInstance
            {
                nu::lfo::ViewState nativeState;
                void setNativeLfoState (const nu::lfo::ViewState& s) noexcept override { nativeState = s; }
            } nInst;
            uibind::chooseLfo (nInst, 3);
            nInst.set ("lfo3.sync_type", 0.0f);
            UiStack pageStack;
            pageStack.openFull (LfoUi::kElementLfo);
            LfoUi pageLfo;
            page::Input pageIn;
            pageIn.instance = 3;
            pageLfo.update (nInst, pageStack, now, pageIn);
            check ((nInst.nativeState.fields & nu::lfo::bit (nu::lfo::kRise)) != 0,
                   "LfoUi nativeView enables kRise when sync_type != 1");
            const auto enabled = [&] (int field) { return (nInst.nativeState.fields & nu::lfo::bit (field)) != 0; };
            check (std::strcmp (nu::lfo::divisionVariantSuffix (0.25f, 8), "") == 0
                   && std::strcmp (nu::lfo::divisionVariantSuffix (0.5f, 8), " D") == 0
                   && std::strcmp (nu::lfo::divisionVariantSuffix (0.75f, 8), " T") == 0
                   && std::strcmp (nu::lfo::divisionVariantSuffix (0.75f, 0), "") == 0,
                   "BPM division labels distinguish straight, dotted, triplet and Freeze");
            check (! enabled (nu::lfo::kHost) && ! enabled (nu::lfo::kMono),
                   "Retrigger disarms HOST and MONO");
            const auto waveform = pageLfo.nativeRect (nu::lfo::kShape);
            const auto targets = pageLfo.nativeRect (nu::lfo::kAction);
            check (waveform.x == 95 && waveform.y == 118 && waveform.w == 993 && waveform.h == 40
                   && targets.x == 1188 && targets.y == 118 && targets.w == 84 && targets.h == 40,
                   "LFO hit rectangles match the shared native Header");
            const auto smooth = pageLfo.nativeRect (nu::lfo::kSmooth);
            const auto smoothTime = pageLfo.nativeRect (nu::lfo::kSmoothTime);
            check (! smooth.empty() && ! smoothTime.empty() && ! pageLfo.covers (smooth.x + smooth.w / 2, smooth.y + smooth.h / 2)
                   && ! pageLfo.covers (smoothTime.x + smoothTime.w / 2, smoothTime.y + smoothTime.h / 2),
                   "both native SMOOTH controls pass through to the host");
            nInst.set ("lfo3.sync_type", 1.0f);
            pageLfo.update (nInst, pageStack, (now += 50.0), pageIn);
            check ((nInst.nativeState.fields & nu::lfo::bit (nu::lfo::kRise)) != 0,
                   "LfoUi nativeView keeps kRise enabled in Free-run (sync_type == 1)");
            check (pageLfo.qTargets()[2] != -1,
                   "LfoUi Rate Q-group keeps kRise in Free-run");
            check (enabled (nu::lfo::kHost) && ! enabled (nu::lfo::kMono), "Free-run in Hz enables HOST but not MONO");
            nInst.set ("lfo3.sync", 4.0f);
            pageLfo.update (nInst, pageStack, (now += 50.0), pageIn);
            check (! enabled (nu::lfo::kHost), "Free-run in KEY disarms HOST");
            nInst.set ("lfo3.sync", 0.0f);
            nInst.set ("lfo3.mono", 1.0f);
            nInst.set ("lfo3.sync_type", 0.0f);
            synthyboy::LiveValues twoVoices;
            twoVoices.numLfoVoices = 2;
            twoVoices.lfoVoicePhase[2][0] = 0.25f;
            twoVoices.lfoVoicePhase[2][1] = 0.75f;
            pageIn.live = &twoVoices;
            pageLfo.update (nInst, pageStack, (now += 50.0), pageIn);
            check (pageLfo.displayData().numCursors == 2, "stored MONO does not hide retrigger voice cursors");
            nInst.set ("lfo3.sync_type", 2.0f);
            pageLfo.update (nInst, pageStack, (now += 50.0), pageIn);
            check (enabled (nu::lfo::kMono) && pageLfo.displayData().numCursors == 1, "envelope mode enables MONO and shares one cursor");
            pageIn.live = nullptr;

            // Key mode clears compactTargets t[2]
            inst.set ("lfo3.sync_type", 0.0f);
            lfoQ.update (inst, lfoStack, (now += 50.0), nullptr);
            nu::playenvlfo::State keyState;
            keyState.context.view = nu::playenvlfo::LfoKey;
            lfoQ.setCompactNativeParts (keyState);
            lfoQ.compactTargets (ct);
            check (ct[2] == -1 && ct[3] == keyIdx ("lfo3.fade_in"),
                   "LfoUi compactTargets clears t[2] in Key mode while keeping FADE IN");

            // Random LFO: [style, sync_type, rate, -]
            uibind::chooseLfo (inst, uibind::kRndBase + 2);
            inst.set ("rlfo2.sync", 0.0f);
            lfoQ.update (inst, lfoStack, (now += 50.0), nullptr);
            keyState.context.view = nu::playenvlfo::RndHz;
            lfoQ.setCompactNativeParts (keyState);
            lfoQ.compactTargets (ct);
            check (ct[0] == keyIdx ("rlfo2.style") && ct[1] == keyIdx ("rlfo2.sync_type")
                   && ct[2] == keyIdx ("rlfo2.rate") && ct[3] == -1,
                   "LfoUi compactTargets binds [style, sync_type, rate, -] for random LFO");

            // Option C fade-in envelope rendering inside LfoDisplay plot area
            const synthyboy_mpc::ui::Rect box { 0, 0, 400, 180 };
            static constexpr float flatY[64] = {};
            synthyboy_mpc::ui::lfodisplay::Data d;
            d.kind = synthyboy_mpc::ui::lfodisplay::Data::Kind::Shape;
            d.y = flatY;
            d.n = 64;
            d.riseShare = 0.5f;
            check (! synthyboy_mpc::ui::lfodisplay::hasLeadStrip (d)
                   && synthyboy_mpc::ui::lfodisplay::plotRect (box, d).h == box.inset (8).h - 12,
                   "LfoDisplay Option C keeps full plot height without top lead strip");

            auto countOps = [] (const gpu::SceneData& sc, uint8_t kind, const char* needle = nullptr)
            {
                int n = 0;
                for (uint32_t k = 0; k < sc.numOps; ++k)
                {
                    if (sc.ops[k].op != kind) continue;
                    if (needle == nullptr) { ++n; continue; }
                    const char* txt = reinterpret_cast<const char*> (sc.text + static_cast<uint32_t> (sc.ops[k].f[3]));
                    if (std::strstr (txt, needle) != nullptr) ++n;
                }
                return n;
            };
            auto fadeScene = std::make_unique<gpu::SceneData>();
            {
                gpu::SceneBuilder fsb (*fadeScene);
                fsb.begin (gpu::kKindPlay, 0, box.w, box.h);
                synthyboy_mpc::ui::lfodisplay::draw (fsb, box, d, false);
            }
            check (countOps (*fadeScene, gpu::kOpCurve) >= 2
                   && countOps (*fadeScene, gpu::kOpFillGradient) >= 2
                   && countOps (*fadeScene, gpu::kOpText, "FADE IN") == 1
                   && countOps (*fadeScene, gpu::kOpRRect) <= 2,
                   "LfoDisplay Option C draws translucent fade-in envelope ramp + FADE IN inside plot without top strip rrect");

            d.riseShare = 0.0f;
            d.delayShare = 0.0f;
            auto cleanScene = std::make_unique<gpu::SceneData>();
            {
                gpu::SceneBuilder csb (*cleanScene);
                csb.begin (gpu::kKindPlay, 0, box.w, box.h);
                synthyboy_mpc::ui::lfodisplay::draw (csb, box, d, false);
            }
            check (countOps (*cleanScene, gpu::kOpCurve) == 1
                   && countOps (*cleanScene, gpu::kOpText, "FADE IN") == 0,
                   "LfoDisplay suppresses fade-in envelope when riseShare == 0 and delayShare == 0");
        }
        {
            namespace nu = synthyboy_mpc::nativeui;
            const synthyboy_mpc::ui::Rect third { 858, 114, 408, 620 };
            const auto stdC = synthyboy_mpc::overlay::lfolayout::compact (third, false);
            const auto rndC = synthyboy_mpc::overlay::lfolayout::compact (third, true);
            auto overlaps = [] (const synthyboy_mpc::ui::Rect& a, const synthyboy_mpc::ui::Rect& b)
            {
                return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
            };
            check (stdC.retrig.w > 0 && stdC.retrig.h > 0 && stdC.retrig.right() <= third.right()
                   && ! overlaps (stdC.retrig, stdC.shape) && ! overlaps (stdC.retrig, stdC.rateKnob)
                   && ! overlaps (stdC.retrig, stdC.modeCells) && ! overlaps (stdC.retrig, stdC.rise) && ! overlaps (stdC.retrig, stdC.smoothTime),
                   "compact standard LFO retrig rect fits without overlap");
            check (rndC.retrig.w > 0 && rndC.retrig.h > 0 && rndC.retrig.right() <= third.right()
                   && ! overlaps (rndC.retrig, rndC.style) && ! overlaps (rndC.retrig, rndC.rateKnob)
                   && ! overlaps (rndC.retrig, rndC.sync) && ! overlaps (rndC.retrig, rndC.stereo),
                   "compact random LFO retrig rect fits without overlap");

            LfoUi lfoUi;
            uibind::chooseLfo (inst, 3);
            lfoUi.prepareCompactPresentation (inst);
            const auto stdPres = PlayEnvLfo::compactPresentation (inst, lfoUi);
            check (stdPres.fields[nu::playenvlfo::Retrig].target == synthyboy::findParamIndex (synthyboy::findParamByKey ("lfo3.sync_type")->id),
                   "compactPresentation binds Retrig to lfo3.sync_type");

            uibind::chooseLfo (inst, uibind::kRndBase + 2);
            lfoUi.prepareCompactPresentation (inst);
            const auto rndPres = PlayEnvLfo::compactPresentation (inst, lfoUi);
            check (rndPres.fields[nu::playenvlfo::Retrig].target == synthyboy::findParamIndex (synthyboy::findParamByKey ("rlfo2.sync_type")->id),
                   "compactPresentation binds Retrig to rlfo2.sync_type");

            // PlayView::openList(PlayLfoRetrig) must populate rows for both LFO and RND
            struct PlayListInst final : FakeInstance
            {
                int req = 0;
                std::string lastTitle;
                int lastRowCount = 0;
                int takePlayListRequest() noexcept override { const int r = req; req = 0; return r; }
                void setNativeListText (const nu::nativetext::ListPage* page) noexcept override
                {
                    if (page)
                    {
                        lastTitle = page->title;
                        lastRowCount = page->count;
                    }
                }
            } listInst;
            PlayView pv (0, 20.0);
            UiStack listUi;
            listInst.playSel[2] = 1;
            listInst.req = nu::choicelist::ChoiceList::PlayLfoRetrig;
            ViewInput lin; lin.instance = &listInst; lin.io = &listInst; lin.ui = &listUi; lin.nowMs = 100.0;
            pv.update (lin);
            check (listInst.lastRowCount >= 2 && listInst.lastTitle == "LFO RETRIG",
                   "PlayView::openList(PlayLfoRetrig) populates rows for standard LFO");
            listInst.playSel[2] = uibind::kRndBase + 1;
            listInst.req = nu::choicelist::ChoiceList::PlayLfoRetrig;
            lin.nowMs = 200.0;
            pv.update (lin);
            check (listInst.lastRowCount >= 2 && listInst.lastTitle == "LFO RETRIG",
                   "PlayView::openList(PlayLfoRetrig) populates rows for random LFO");
        }
    }
    // An empty oscillator modulation page must offer the native ADD SOURCE opener.
    {
        namespace targets = synthyboy_mpc::nativeui::targets;
        struct OscModInstance final : FakeInstance
        {
            targets::State page;
            bool addPressed = false;
            std::array<std::string, ModRowsPage::kPerPage> captions {};
            void setNativeText (int line, const char* text) noexcept override
            {
                const int row = line - synthyboy_mpc::nativeui::nativetext::TargetsRow0;
                if (row >= 0 && row < ModRowsPage::kPerPage)
                    captions[row] = text;
            }

            bool nativeModTargetsSupported() const noexcept override { return true; }
            void publishNativeModTargets (const targets::State& state) noexcept override { page = state; }
            bool takeNativeModTarget (const targets::State&, int field, float& value) noexcept override
            {
                if (field != targets::Add || ! std::exchange (addPressed, false))
                    return false;
                value = 1.0f;
                return true;
            }
        } inst;
        inst.set ("osc1.on", 1.0f);
        OscUi osc;
        osc.setPage (synthyboy_mpc::playosc::kA);
        UiStack stack;
        stack.openFull (OscUi::kElementOsc);
        osc.update (inst, 1, stack, 0.0, 1, 1);
        osc.openNativeMods (OscUi::kBasic + 7, stack, inst);
        osc.update (inst, 1, stack, 50.0, 1, 1);
        osc.syncNativeModulations (inst, stack, targets::Osc);
        const auto level = synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.level")->id);
        check (! osc.listOpen() && osc.modsPage().numRows() == 0 && inst.page.mode == targets::Modulations
               && inst.page.subject == static_cast<int> (synthyboy::modDestinationChoiceOf (level))
               && inst.page.bindings[targets::Add].source == 1
               && osc.modsPage().add.rect().y == osc.modsPage().nameRect (0).y,
               "holding Osc A LEVEL puts ADD SOURCE in the first row of the empty modulation page");
        inst.addPressed = true;
        osc.syncNativeModulations (inst, stack, targets::Osc);
        osc.update (inst, 1, stack, 100.0, 1, 1);
        check (osc.listOpen() && inst.listState.active && inst.listState.rowOpensLevel[0],
               "ADD SOURCE publishes grouped sources for the empty oscillator route list");
        osc.closeOwnedList (stack, inst);
        osc.update (inst, 1, stack, 150.0, 1, 1);
        osc.syncNativeModulations (inst, stack, targets::Osc);
        check (! osc.listOpen() && ! inst.listState.active && inst.page.bindings[targets::Add].target >= 0,
               "closing the source picker returns to the empty oscillator modulation page");

        const auto first = synthyboy::modSlotParams (0);
        synthyboy_mpc::overlay::uibind::writePlain (inst, first.destination, inst.page.subject);
        synthyboy_mpc::overlay::uibind::writePlain (inst, first.source, uibind::lfoSource (1));
        osc.update (inst, 1, stack, 500.0, 1, 1);
        osc.syncNativeModulations (inst, stack, targets::Osc);
        check (osc.modsPage().numRows() == 1 && inst.page.bindings[targets::Add].source == 2
               && osc.modsPage().add.rect().y == osc.modsPage().nameRect (1).y,
               "one oscillator route moves ADD SOURCE below the route");
        check (! inst.captions[0].empty() && inst.captions[0] == uibind::sourceName (uibind::lfoSource (1))
               && inst.captions[1].empty(), "native modulation row publishes its source caption and clears unused captions");
        synthyboy_mpc::overlay::uibind::writePlain (inst, first.source, uibind::lfoSource (2));
        osc.update (inst, 1, stack, 600.0, 1, 1);
        osc.syncNativeModulations (inst, stack, targets::Osc);
        check (inst.captions[0] == uibind::sourceName (uibind::lfoSource (2)), "rebound modulation row publishes the new source caption");
        osc.hideNativeModulations (inst);
        check (inst.captions[0].empty(), "closing a modulation page clears its caption");
        osc.syncNativeModulations (inst, stack, targets::Osc);
        check (inst.captions[0] == uibind::sourceName (uibind::lfoSource (2)), "reopening the modulation page restores its source caption");
        for (int slot = 1; slot < synthyboy::kNumModSlots; ++slot)
        {
            const auto occupied = synthyboy::modSlotParams (slot);
            uibind::writePlain (inst, occupied.destination, inst.page.subject);
            uibind::writePlain (inst, occupied.source, 1);
        }
        osc.update (inst, 1, stack, 1000.0, 1, 1);
        osc.syncNativeModulations (inst, stack, targets::Osc);
        check (inst.page.bindings[targets::Add].target < 0 && osc.modsPage().add.rect().empty(),
               "a full modulation matrix hides and disables ADD SOURCE");

        ModRowsPage page {ModRowsPage::Kind::Modulations};
        ModRowsPage::Entry rows[ModRowsPage::kPerPage];
        page.place ({0, 110, 1280, 628});
        page.load (rows, ModRowsPage::kPerPage, "LEVEL", 0xffffffu, 12, 0);
        page.setSourceAddRow (true, true);
        check (page.add.rect().empty(), "ADD SOURCE is hidden on earlier pages");
        page.load (rows, ModRowsPage::kPerPage, "LEVEL", 0xffffffu, 12, 1);
        check (page.add.rect().y == page.nameRect (ModRowsPage::kPerPage).y
               && page.add.rect().bottom() <= page.rect().bottom(),
               "ADD SOURCE fits below a full final page");
    }
    // ---- tab_view.h + OscPageUi 2D/STACK toggle ----------------------------------------------------------------------------------------------------------------------------
    {
        namespace tv = synthyboy_mpc::tabview;
        const int vals[tv::kFields] = { 2, 1 };
        const std::string cNew = tv::chunkWithTabView ("{\"version\":1}", vals);
        check (cNew == "{\"version\":1,\"mpcTabView\":{\"rnd\":2,\"waveView\":1}}", "chunkWithTabView writes rnd and waveView");
        int out[tv::kFields] = { 0, 0 };
        check (tv::tabViewFromChunk (cNew.data(), cNew.size(), out) && out[0] == 2 && out[1] == 1, "tabViewFromChunk reads rnd and waveView");
        const std::string cBad = "{\"version\":1,\"state\":{\"a\":1234567890},\"mpcTabView\":{\"rnd\":2,\"waveView\":2}}";
        out[0] = 0; out[1] = 0;
        check (! tv::tabViewFromChunk (cBad.data(), cBad.size(), out), "tabViewFromChunk rejects out-of-range waveView");

        int table = -1;
        {
            synthyboy::OscCycle probe;
            synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
            pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.on")->id)] = 1.0f;
            std::vector<float> a (synthyboy::OscCycle::kSamples), b (a);
            for (int t = 0; t < synthyboy::kNumBuiltinWavetables && table < 0; ++t)
            {
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.wavetable")->id)] = static_cast<float> (t);
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 0.0f;
                probe.computeDisplay (pv, {}, a.data());
                pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 100.0f;
                probe.computeDisplay (pv, {}, b.data());
                if (a != b && t != synthyboy::kWavetablePresetTable)
                    table = t;
            }
        }
        FakeInstance inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (table));
        inst.set ("osc1.frame", 25.0f);
        OscPageUi page;
        page.setHostBackground (true);   // the skin carries the radio group: the native root of the standalone tab
        UiStack stack;
        stack.openFull (OscPageUi::kElementPage);
        page::Input pin;
        pin.instance = 1;   // Osc A
        double now = 100.0;
        page.update (inst, stack, now, pin);
        const synthyboy_mpc::ui::Rect dr = page.ui().displayRect(), slot = page.waveViewSlot();
        namespace ab = synthyboy_mpc::overlay::oscmodel::abcpage;
        check (page.hasWaveViewToggle() && inst.waveViewShown && slot.h == ab::kWaveViewSlotH && slot.h >= 56 && slot.right() == dr.right() - ab::kWaveViewInset && slot.bottom() == dr.bottom() - ab::kWaveViewInset && dr.contains (slot),
               "OscPageUi gates the host's wave view radio group on (kOscWaveViewShown) and keeps its 56 px slot in the bottom-right of the display rect, kWaveViewInset inside the frame, for a multi-frame wavetable");
        const synthyboy_mpc::ui::Rect faces = ab::waveViewFaces (dr);
        check (faces.x == slot.x && faces.bottom() == slot.bottom() && faces.w == slot.w && faces.h == ab::kWaveViewFaceH && dr.inset (4).contains (faces),
               "the ground cut-out is the two faces only at the bottom of the slot and lies inside the display frame (the frame line is drawn whole around the group)");
        auto graphOps = [&] (bool nativeGround) {
            page.setHostBackground (nativeGround);
            auto scene = std::make_unique<gpu::SceneData>();
            gpu::SceneBuilder builder (*scene);
            page.draw (builder);
            bool frame = false, curve = false;
            for (uint32_t i = 0; i < scene->numOps; ++i)
            {
                const auto& op = scene->ops[i];
                frame |= op.op == gpu::kOpRRect && op.rgba2 != 0
                    && op.f[0] == dr.x && op.f[1] == dr.y && op.f[2] == dr.right() && op.f[3] == dr.bottom();
                curve |= op.op == gpu::kOpCurve;
            }
            return std::pair<bool, bool> { frame, curve };
        };
        check (graphOps (false) == std::make_pair (true, true), "Osc root fallback draws its frame and curve");
        check (graphOps (true) == std::make_pair (false, true), "Osc root leaves the frame to the native host and draws the curve");
        pin.standbyNativeBackground = true;
        page.setHostBackground (false);
        page.update (inst, stack, now, pin);
        check (graphOps (false) == std::make_pair (false, true), "Osc root standby leaves the frame to the dimmed host and draws the curve");
        pin.standbyNativeBackground = false;
        page.setHostBackground (true);
        page.update (inst, stack, now, pin);
        const int cx = slot.x + slot.w - 10, cy = slot.y + slot.h / 2;
        check (! page.covers (cx, cy), "the plugin's plane covers nothing of the radio slot (the host takes the touch)");
        TouchEvent down { TouchEvent::Down, cx, cy, static_cast<uint64_t> (now * 1000.0) };
        TouchEvent up { TouchEvent::Up, cx, cy, static_cast<uint64_t> ((now + 20.0) * 1000.0) };
        check (page.display().view() == 0, "the page starts in 2D");
        page.touch (down, stack, inst, now);
        page.touch (up, stack, inst, now + 20.0);
        check (inst.tabView (IInstanceView::kTabViewWaveView) == 0, "a tap in the radio slot changes nothing in the plugin (the host writes kOscWaveView)");

        // The host's write (setParameter kOscWaveView) lands in the tab view state: the display follows
        inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        page.update (inst, stack, (now += 50.0), pin);
        check (page.display().view() == 1 && page.display().animating(), "OscPageUi display animates to STACK after the host selects it");
        inst.setTabView (IInstanceView::kTabViewWaveView, 0);
        page.update (inst, stack, (now += 50.0), pin);
        page.update (inst, stack, (now += 300.0), pin);
        check (page.display().view() == 0 && ! page.display().animating() && page.hasWaveViewToggle(), "back in 2D the group stays shown (the table's frames are known from the probe)");

        // Rule 18: when the oscillator is off, the group stays shown
        inst.set ("osc1.on", 0.0f);
        page.update (inst, stack, (now += 300.0), pin);
        check (page.hasWaveViewToggle() && inst.waveViewShown, "group stays shown when the multi-frame wavetable oscillator is OFF");

        // Hidden for single-cycle wavetable, sample, Sub, and detail pages
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.wavetable", 1.0f);   // saw (single cycle)
        page.update (inst, stack, (now += 300.0), pin);
        check (! page.hasWaveViewToggle() && page.waveViewSlot().empty() && ! inst.waveViewShown, "group hidden for single-cycle wavetable");
        inst.set ("osc1.wavetable", static_cast<float> (table));
        inst.set ("osc1.type", 1.0f);        // sample
        page.update (inst, stack, (now += 300.0), pin);
        check (! page.hasWaveViewToggle(), "group hidden for sample oscillator");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSub));
        page.update (inst, stack, (now += 300.0), pin);
        check (! page.hasWaveViewToggle(), "group hidden for Sub type");
        inst.set ("osc1.type", 0.0f);
        pin.instance = 1;
        page.update (inst, stack, (now += 300.0), pin);
        check (page.hasWaveViewToggle() && inst.waveViewShown, "group visible again on Osc A root");
        stack.openDetail (OscUi::kPageSetup);
        page.update (inst, stack, (now += 300.0), pin);
        check (! page.hasWaveViewToggle() && ! inst.waveViewShown, "group hidden on detail pages");
    }
    {
        namespace n = synthyboy_mpc::nativeui::oscdetail;
        struct PianoInstance : FakeInstance
        {
            bool shown = false;
            int pressedNote = -1;
            int pressedField = -1;
            int pressedSetting = -1;
            std::array<synthyboy_mpc::nativeui::FxCell, synthyboy_mpc::nativeui::osc::kSettingsAll> settings {};
            float pressedValue = 0.0f;
            n::State detail;
            bool nativeOscSettingsSupported() const noexcept override { return true; }
            void setNativeOscSettings (int, int, const synthyboy_mpc::nativeui::FxCell* fields) noexcept override
            {
                if (fields != nullptr)
                    std::copy_n (fields, settings.size(), settings.begin());
            }
            bool takeNativeOscSetting (int field, const synthyboy_mpc::nativeui::FxCell&, float& value) noexcept override
            {
                if (field != pressedSetting)
                    return false;
                pressedSetting = -1;
                value = pressedValue;
                return true;
            }
            bool nativeOscDetailSupported() const noexcept override { return true; }
            void setNativeOscDetail (const n::State& state) noexcept override { detail = state; }
            void setNativeNoteMask (bool visible, const synthyboy_mpc::nativeui::FxCell*) noexcept override { shown = visible; }
            bool takeNativeOscDetail (const n::State&, int field, float& value) noexcept override
            {
                if (field != pressedField)
                    return false;
                pressedField = -1;
                value = pressedValue;
                return true;
            }
            bool takeNativeNoteMask (int note, const synthyboy_mpc::nativeui::FxCell&, float& value) noexcept override
            {
                if (note != pressedNote)
                    return false;
                pressedNote = -1;
                value = pressedValue;
                return true;
            }
        } inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeWavetable));
        inst.set ("osc1.transpose_snap", 4096.f);  // empty set, with the whole-note flag set
        OscPageUi page;
        page.setHostBackground (true);
        UiStack stack;
        stack.openFull (OscPageUi::kElementPage);
        page::Input input;
        input.instance = 1;
        double now = 100.0;
        const auto update = [&] { page.update (inst, stack, now += 20.0, input); };
        update();
        check (! inst.shown, "the Setup piano is hidden on the oscillator root");
        namespace os = synthyboy_mpc::nativeui::osc;
        constexpr int voicesField = os::kSettings + os::AbcUnisonCount;
        check (inst.settings[voicesField].kind == os::SettingsNumber, "root Unison Voices is an integer field");
        inst.pressedSetting = voicesField;
        inst.pressedValue = 1.0f;
        update();
        check (inst.get ("osc1.unison.voices") == 16.0f, "the native number field writes the upper voice-count limit");
        inst.pressedSetting = voicesField;
        inst.pressedValue = 0.0f;
        update();
        check (inst.get ("osc1.unison.voices") == 1.0f, "the native number field writes the lower voice-count limit");
        {
            // the Noise ENVELOPE radio (OFF, ENV 1 .. ENV 4) writes k / 4 into its settings cell
            input.instance = 5;
            inst.set ("noise.on", 1.0f);
            update();
            const int target = synthyboy::findParamIndex (synthyboy::hashKey ("noise.env"));
            int slot = -1;
            for (int i = 0; i < os::kSettingsAll; ++i)
                if (inst.settings[i].target == target)
                    slot = i;
            check (slot == os::kNoiseEnvelope && inst.settings[slot].kind == os::SettingsMenu, "the Noise ENVELOPE radio is the settings choice cell kNoiseEnvelope");
            for (int k = 0; slot >= 0 && k <= 4; ++k)
            {
                inst.pressedSetting = slot;
                inst.pressedValue = static_cast<float> (k) / 4.0f;
                update();
                check (inst.get ("noise.env") == static_cast<float> (k), "the Noise ENVELOPE radio writes the choice it names");
            }
            input.instance = 1;
            update();
        }
        stack.openDetail (OscUi::kPageSetup);
        update();
        check (inst.shown && inst.detail.fields[15].source == n::snap::Off, "the inline piano is available with snapping off");
        check (inst.detail.fields[0].kind == n::RadioPitchMode && inst.detail.fields[4].kind == n::RadioSetup
               && inst.detail.fields[25].kind == n::RadioSetup, "pitch, phase memory and unison law use live Setup radio fields");
        inst.pressedField = 0;
        inst.pressedValue = 1.0f;
        update();
        check (inst.get ("osc1.pitch_mode") == 2.0f, "the last pitch button writes Ratio");
        inst.pressedField = 0;
        inst.pressedValue = 0.0f;
        update();
        inst.pressedNote = 1;
        inst.pressedValue = 1.0f;
        update();
        update();
        check (inst.get ("osc1.transpose_snap") == 4098.f && inst.detail.fields[15].source == n::snap::Custom,
               "pressing C sharp selects it in a custom scale and preserves Snap Note");
        inst.pressedNote = 1;
        inst.pressedValue = 0.0f;
        update();
        update();
        check (inst.get ("osc1.transpose_snap") == 4096.f && inst.detail.fields[15].source == n::snap::Off && inst.shown,
               "clearing the last key turns snapping off while the keyboard stays visible");
        const auto bound = [&] (int field) { return inst.detail.fields[field].target >= 0; };
        inst.set ("osc1.wavetable", static_cast<float> (synthyboy::kWavetableSaw));
        inst.set ("osc1.warp.type", 1.0f);
        inst.set ("osc1.unison.voices", 2.0f);
        update();
        check (! bound (26) && ! bound (27) && ! bound (n::kSetupSpreadPanelSlot), "a single-frame table and a single warp pair have no spread controls");
        inst.set ("osc1.unison.voices", 3.0f);
        update();
        check (! bound (26) && bound (27) && ! bound (28) && inst.detail.fields[n::kSetupSpreadPanelSlot].kind == n::Action,
               "only the active warp publishes its spread and shows the shared card once there is a second pair");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSample));
        inst.set ("osc1.unison.voices", 1.0f);
        update();
        check (bound (29) && ! bound (30) && inst.detail.fields[n::kSetupSpreadPanelSlot].kind == n::Action,
               "the first sample voice keeps Start randomization and shows the shared card");
        inst.set ("osc1.unison.voices", 2.0f);
        update();
        check (bound (29) && bound (30), "Span is published when the sample has multiple voices");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSub));
        update();
        check (! inst.shown, "the piano is hidden for a source without transpose snap");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeGranular));
        inst.set ("osc1.gran.length_mode", 1.0f);
        stack.openDetail (oscspec::kGrain);
        update();
        constexpr int lengthField = n::slot (5, 1);
        const int lengthSync = synthyboy::findParamIndex (synthyboy::hashKey ("osc1.gran.length_sync"));
        check (inst.detail.fields[lengthField].target == lengthSync
               && inst.detail.fields[lengthField].kind == n::kFirstMenuKind + 1,
               "tempo-synced Grain Length publishes its Division menu in the second LENGTH tile");
        inst.set ("osc1.gran.length_mode", 2.0f);
        update();
        check (inst.detail.fields[lengthField].target == synthyboy::findParamIndex (synthyboy::hashKey ("osc1.gran.length_percent")),
               "Grain Length Percent reuses the same tile");
        const auto checkRadio = [&] (int field, int kind, const char* key, float gesture, float expected)
        {
            check (inst.detail.fields[field].target == synthyboy::findParamIndex (synthyboy::hashKey (key))
                   && inst.detail.fields[field].kind == kind, "detail radio publishes its own native kind and engine target");
            inst.pressedField = field;
            inst.pressedValue = gesture;
            update();
            check (inst.get (key) == expected, "native radio gesture writes the selected value directly");
        };
        checkRadio (n::slot (0, 1), n::RadioDensityMode, "osc1.gran.density_mode", 0.5f, 1.0f);
        checkRadio (n::slot (4, 1), n::RadioLengthMode, "osc1.gran.length_mode", 0.0f, 0.0f);
        checkRadio (n::slot (0, 2), n::RadioSpawnPattern, "osc1.gran.spawn_pattern", 2.0f / 3.0f, 2.0f);

        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSample));
        stack.openDetail (oscspec::kSampleSlice);
        update();
        checkRadio (n::slot (0, 1), n::RadioSliceMode, "osc1.sample.slice_mode", 0.5f, 1.0f);
        update();
        check (inst.detail.fields[n::slot (1, 1)].kind == n::Uni &&
               std::string_view (inst.detail.labels[n::slot (1, 1)]) == "THRESHOLD", "Auto mode publishes its threshold caption");
        checkRadio (n::slot (0, 2), n::RadioScanRange, "osc1.sample.scan_range", 1.0f, 3.0f);
        update();
        checkRadio (n::slot (4, 1), n::RadioSlicePlay, "osc1.sample.slice_play", 1.0f, 1.0f);
        const auto checkField = [&] (int field, int kind, const char* key, const char* what)
        {
            check (inst.detail.fields[field].target == synthyboy::findParamIndex (synthyboy::hashKey (key)) && inst.detail.fields[field].kind == kind, what);
        };
        checkRadio (n::slot (0, 1), n::RadioSliceMode, "osc1.sample.slice_mode", 1.0f, 2.0f);
        update();
        checkField (n::slot (1, 1), n::Bi, "osc1.sample.slice", "the manual slice select is a bipolar dial");
        check (std::string_view (inst.detail.labels[n::slot (1, 1)]) == "SLICE SELECT", "Manual slice selector publishes its caption");
        checkRadio (n::slot (0, 1), n::RadioSliceMode, "osc1.sample.slice_mode", 0.0f, 0.0f);
        update();
        check (! bound (n::slot (1, 1)) && ! bound (n::slot (4, 1)) && bound (n::slot (0, 1)), "Off hides slice body, keeps mode selector");
        checkField (n::slot (1, 2), n::Toggle, "osc1.sample.scan_reverse", "Scan reverse stays available when slicing is off");
        checkField (n::slot (4, 2), n::Toggle, "osc1.sample.scan_lock_tempo", "Tempo lock stays available when slicing is off");
        checkField (n::slot (5, 2), n::Toggle, "osc1.sample.scan_to_bpm", "To BPM stays available when slicing is off");
        for (int option = 0; option < 4; ++option)
            checkRadio (n::slot (0, 2), n::RadioScanRange, "osc1.sample.scan_range", option / 3.0f, static_cast<float> (option));
        checkRadio (n::slot (1, 2), n::Toggle, "osc1.sample.scan_reverse", 1.0f, 1.0f);
        checkRadio (n::slot (1, 2), n::Toggle, "osc1.sample.scan_reverse", 0.0f, 0.0f);
        checkRadio (n::slot (4, 2), n::Toggle, "osc1.sample.scan_lock_tempo", 1.0f, 1.0f);
        update();
        check (bound (n::slot (6, 2)), "Lock reveals the Beats control");
        checkRadio (n::slot (5, 2), n::Toggle, "osc1.sample.scan_to_bpm", 1.0f, 1.0f);
        checkRadio (n::slot (4, 2), n::Toggle, "osc1.sample.scan_lock_tempo", 0.0f, 0.0f);
        checkRadio (n::slot (5, 2), n::Toggle, "osc1.sample.scan_to_bpm", 0.0f, 0.0f);
        update();
        check (! bound (n::slot (6, 2)), "Beats is hidden when both tempo switches are off");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSpectral));
        stack.openDetail (oscspec::kSpecScan);
        update();
        checkField (n::slot (1, 1), n::Toggle, "osc1.spec.scan_keytrack", "Spectral SCAN publishes KEY TRACK as a switch");
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeMultisample));
        stack.openDetail (OscUi::kPageEnvelope);
        update();
        checkField (n::kEnvelopeFields[1][2], n::Toggle, "osc1.multi.override", "the Multisample envelope page publishes OVERRIDE as a switch");
        checkField (n::kEnvelopeFields[0][0], n::Uni, "osc1.multi.attack", "the Multisample envelope page opens with ATTACK in the first cell of the Env band");
        check (inst.detail.fields[n::kEnvelopeBand].kind == n::Action && ! bound (n::slot (0, 1)), "the Multisample envelope page raises the gate of the Env band and leaves the grid tiles empty");
        check (inst.detail.fields[n::kEnvelopeFit].kind == n::Action && ! page.ui().nativeDetailRect (n::kEnvelopeFit).empty(), "the Multisample envelope page publishes the fit button of its header as an action");
        {
            inst.set ("osc1.multi.attack", 500.0f);
            update();
            const synthyboy_mpc::ui::EnvGraph& graph = page.ui().envelopeGraph();
            check (! graph.state.curves && graph.state.shape.maxMs[2] == 10000.0 && graph.state.shape.maxMs[0] == 2000.0,
                   "the Multisample envelope graph takes its ranges from the multi.* parameters  and offers no curve handles");
            double hx = 0.0, hy = 0.0;
            graph.handlePoint (synthyboy_mpc::ui::envgraph::Attack, hx, hy);
            const int x0 = static_cast<int> (hx), y0 = static_cast<int> (hy);
            const float before = inst.get ("osc1.multi.attack");
            page.touch (TouchEvent { TouchEvent::Down, x0, y0, 0 }, stack, inst, now);
            page.touch (TouchEvent { TouchEvent::Move, x0 + 150, y0, 0 }, stack, inst, now + 30.0);
            page.touch (TouchEvent { TouchEvent::Up, x0 + 150, y0, 0 }, stack, inst, now + 60.0);
            check (inst.get ("osc1.multi.attack") > before + 1.0f, "dragging the ATTACK handle of the Multisample envelope graph lengthens osc1.multi.attack");
            inst.set ("osc1.multi.attack", 0.0f);
        }
        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSample));

        inst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeWavetable));
        inst.set ("osc1.remap.on", 0.0f);
        stack.openDetail (oscspec::kWtMap);
        update();
        check (! bound (n::slot (1, 2)), "the curve selector is hidden when remap is off");
        inst.set ("osc1.remap.on", 1.0f);
        update();
        checkRadio (n::slot (1, 2), n::RadioCurve, "osc1.remap.slot", 2.0f / 3.0f, 2.0f);
    }
    // ---- native two-level lists: row arrows, deeper level flag, pager flags, and returning to the left row's page
    {
        namespace nb = synthyboy_mpc::nativeui::modboard;
        FakeInstance inst;
        synthyboy_mpc::nativeui::choicelist::ChoiceList cells;
        std::array<const char*, 22> items {};   // a flat list has no header row: ten items a page, three pages (10, 10, 2)
        for (int i = 0; i < 22; ++i) items[static_cast<size_t> (i)] = i == 0 ? "Basic \xe2\x96\xb6" : "Row";
        synthyboy_mpc::nativeui::choicelist::ChoiceList::Data catData;
        catData.header = "TEST";
        catData.items = items.data();
        catData.count = 22;
        catData.headerBack = false;
        catData.allRowsOpenLevel = true;
        auto noop = [] {}; auto noopRow = [] (int) {};
        cells.publish (inst, catData, noopRow, noop, noop);
        check (inst.listState.active && ! inst.listState.deeperLevel && ! inst.listState.hasPrev && inst.listState.hasNext, "list cells first page: not deeper, no prev, has next");
        check (std::strcmp (inst.listPage.rows[0], "Basic") == 0, "list cells strips trailing triangle from category row");
        bool allArrows = true;
        for (int r = 0; r < nb::kListRows; ++r) allArrows = allArrows && inst.listState.rowOpensLevel[static_cast<size_t> (r)];
        check (allArrows, "category list reports arrow on every row");
        {
            // ten item rows on a flat page: the tenth row (the kModBoardMore choice cell and gate) has its text, its choice cell and its gate
            bool tenRows = inst.listPage.count == 10 && std::strcmp (inst.listPage.rows[9], "Row") == 0;
            for (int r = 0; r < 10; ++r)
                tenRows = tenRows && inst.modBoardFields[static_cast<size_t> (nb::ListRow + r)].target == nb::kChoiceBias + r && inst.modBoardFields[static_cast<size_t> (nb::ListRowGate + r)].target >= 0;
            check (tenRows, "a flat list shows ten item rows from row 0 (no header row)");
        }

        inst.injectModBoardTap (nb::ListNext);
        cells.publish (inst, catData, noopRow, noop, noop);
        cells.publish (inst, catData, noopRow, noop, noop);
        check (inst.listState.hasPrev && inst.listState.hasNext, "list cells middle page: has prev and has next");

        inst.injectModBoardTap (nb::ListNext);
        cells.publish (inst, catData, noopRow, noop, noop);
        cells.publish (inst, catData, noopRow, noop, noop);
        check (inst.listState.hasPrev && ! inst.listState.hasNext && inst.listState.rowOpensLevel[0] && inst.listState.rowOpensLevel[1] && inst.modBoardFields[static_cast<size_t> (nb::ListRowGate + 2)].target < 0,
              "list cells last page (two items): has prev, no next, the two rows carry arrows, the third has no gate");

        synthyboy_mpc::nativeui::choicelist::ChoiceList::Data finalData;
        finalData.header = "BASIC";
        finalData.items = items.data();
        finalData.count = 5;
        finalData.headerBack = true;
        finalData.allRowsOpenLevel = false;
        cells.restart();
        cells.publish (inst, finalData, noopRow, noop, noop);
        check (inst.listState.deeperLevel && ! inst.listState.hasPrev && ! inst.listState.hasNext, "final level: deeperLevel is 1, single page has no prev/next");
        bool noArrows = true;
        for (int r = 0; r < nb::kListRows; ++r) noArrows = noArrows && ! inst.listState.rowOpensLevel[static_cast<size_t> (r)];
        check (noArrows, "final list reports no row arrows");
        check (inst.listPage.count == 6 && std::strcmp (inst.listPage.rows[0], "") == 0 && std::strcmp (inst.listPage.rows[1], "Basic") == 0
               && inst.modBoardFields[static_cast<size_t> (nb::ListRow + 0)].target < 0 && inst.modBoardFields[static_cast<size_t> (nb::ListRowGate + 0)].target < 0
               && inst.modBoardFields[static_cast<size_t> (nb::ListRow + 1)].target == nb::kChoiceBias + 0 && inst.modBoardFields[static_cast<size_t> (nb::ListRow + 5)].target == nb::kChoiceBias + 4,
               "a deeper level keeps row 0 for the back arrow: its five items sit in rows 1 .. 5");
        {
            std::array<const char*, 12> deep {};
            deep.fill ("Leaf");
            synthyboy_mpc::nativeui::choicelist::ChoiceList::Data deepData;
            deepData.header = "GROUP";
            deepData.items = deep.data();
            deepData.count = 12;
            deepData.headerBack = true;
            cells.restart();
            cells.publish (inst, deepData, noopRow, noop, noop);
            check (inst.listState.hasNext && inst.modBoardFields[static_cast<size_t> (nb::ListRow + 9)].target == nb::kChoiceBias + 8 && inst.listPage.count == 10,
                   "a deeper level holds nine items a page (rows 1 .. 9), the twelve items need a second page");
            int tapped = -1;
            inst.injectModBoardTap (nb::ListRow + 9);
            cells.publish (inst, deepData, [&] (int row) { tapped = row; }, noop, noop);
            check (tapped == 8, "a tap on the last row of a deeper level is item 8 (the row number minus the back arrow row)");
            cells.restart();
        }

        cells.hide (inst);
        check (! inst.listState.active && ! inst.listState.deeperLevel && ! inst.listState.hasPrev && ! inst.listState.hasNext, "hide clears list state flags");

        // EnvUi two-level target list: page 2 group -> deeper level -> header back arrow returns to page 2
        {
            // the target groups (every ADD TARGET / SELECT TARGET list): one group per oscillator, named like its page tab, no group twice
            const auto& groups = uibind::DestIndex::get().groups;
            std::set<std::string> names (groups.begin(), groups.end());
            bool oscNames = names.size() == groups.size();
            for (const char* tab : { "Osc A", "Osc B", "Osc C", "Osc D" })
                oscNames = oscNames && names.count (tab) == 1;
            for (const std::string& g : groups)
                oscNames = oscNames && g.rfind ("Oscillator", 0) != 0 && ! (g.size() == 5 && g.rfind ("Osc ", 0) == 0 && g[4] >= '0' && g[4] <= '9');
            check (oscNames, "the target groups name each oscillator once, as its page tab (Osc A .. Osc D)");
        }
        EnvUi env;
        UiStack stack;
        stack.openFull (EnvUi::kElementEnv);
        stack.openDetail (EnvUi::kPageList);
        page::Input envIn;
        envIn.instance = 1;
        double envNow = 100.0;
        env.update (inst, stack, envNow, envIn);
        check (! inst.listState.deeperLevel && ! inst.listState.hasPrev && inst.listState.hasNext && inst.listState.rowOpensLevel[0], "Env target groups page 1: arrow rows, not deeper, hasNext");
        inst.injectModBoardTap (nb::ListNext);
        env.update (inst, stack, (envNow += 50.0), envIn);
        env.update (inst, stack, (envNow += 50.0), envIn);
        check (inst.listState.hasPrev, "Env target groups moved to page 2");
        inst.injectModBoardTap (nb::ListRow + 1);
        env.update (inst, stack, (envNow += 50.0), envIn);
        env.update (inst, stack, (envNow += 50.0), envIn);
        bool itemArrows = false;
        for (int row = 1; row < nb::kListRows; ++row)   // row 0 of a deeper level is the back arrow row, the items sit below it
            itemArrows = itemArrows || inst.listState.rowOpensLevel[row];
        check (inst.listState.deeperLevel && ! inst.listState.rowOpensLevel[0] && ! itemArrows, "Env target items: deeperLevel is 1 and none of the item rows (1 .. 9) has an arrow");
        inst.injectModBoardTap (nb::ListGroups);
        env.update (inst, stack, (envNow += 50.0), envIn);
        env.update (inst, stack, (envNow += 50.0), envIn);
        check (! inst.listState.deeperLevel && inst.listState.hasPrev && inst.listState.rowOpensLevel[0], "Env back arrow returns to the page holding the group just left");
    }
    // ---- the ONE source list (TYPE and SOURCE are one dropdown): three levels, nothing is written until a final row is touched, a final row writes the type FIRST and then the source
    {
        namespace nb = synthyboy_mpc::nativeui::modboard;
        PickerInstance inst;
        char dir[] = "/tmp/sb-picker-XXXXXX";
        const bool made = mkdtemp (dir) != nullptr;
        check (made, "picker test: a scratch directory");
        inst.root = dir;
        { std::ofstream (inst.root + "/kick.wav") << "x"; }
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", 1.0f);
        inst.playSel[0].store (1);
        OscUi osc;
        UiStack stack;
        double now = 0.0;
        osc.update (inst, 1, stack, (now += 50.0), 1, 1);
        check (osc.typeRaw() == synthyboy::kOscTypeWavetable, "picker: the oscillator is a wavetable");
        auto list = [&] { return osc.compactSourceList(); };
        auto settle = [&] { osc.update (inst, 1, stack, (now += 50.0), 1, 1); };

        // opens at the level of the current table's parent (level 3: the tables of its category), the back arrow climbs to level 2 and to the type list, every move is a no-write
        check (osc.openCompactSourceList (inst) && list().headerBack && list().markOpenRows && ! list().allRowsOpenLevel && list().current >= 0, "picker: opens on the tables of the current table's category, the table marked");
        const std::string category = list().header != nullptr ? list().header : "";
        check (osc.compactSourceUp (inst) && list().allRowsOpenLevel && std::strcmp (list().header, "Wavetable") == 0 && list().headerBack && list().current >= 0, "picker: level 2 is titled by the type, every row opens a level, the current category is marked");
        check (osc.compactSourceUp (inst) && std::strcmp (list().header, "TYPE") == 0 && list().count == 6 && ! list().headerBack && list().allRowsOpenLevel && list().current == 0 && list().markOpenRows,
               "picker: level 1 is the six types, no back arrow, the current type (Wavetable, first row) marked");
        check (! osc.compactSourceUp (inst), "picker: nothing above the type list");
        check (inst.log.empty(), "picker: moving up through the levels writes nothing");
        // the type row only navigates: Sub's six waveforms (a final level), nothing written, nothing marked (the oscillator is no Sub)
        check (osc.chooseCompactSourceRow (5, inst) == OscUi::PickResult::Navigated && std::strcmp (list().header, "Sub") == 0 && list().count == 6 && list().current == -1, "picker: the Sub row opens the six waveforms");
        check (inst.log.empty() && inst.get ("osc1.type") == 0.0f, "picker: a type row writes no parameter");
        // a final row: the type is written first, then the source, in that order, once each
        check (osc.chooseCompactSourceRow (3, inst) == OscUi::PickResult::Leaf, "picker: a Sub waveform is a final row");
        check (inst.log.size() == 2 && inst.log[0] == "osc1.type=5" && inst.log[1] == "osc1.frame=60", "picker: the type is written before the waveform (osc1.type, then osc1.frame)");
        settle();
        check (osc.typeRaw() == synthyboy::kOscTypeSub && list().current == 3, "picker: the oscillator follows, the touched waveform is the current row");
        // the oscillator is a Sub now: another waveform writes the frame only
        inst.log.clear();
        check (osc.chooseCompactSourceRow (1, inst) == OscUi::PickResult::Leaf && inst.log.size() == 1 && inst.log[0] == "osc1.frame=20", "picker: the type of the oscillator is not written again");
        // up to the type list: the current type is Sub (last row), a content type: roots, then a folder with the file
        check (osc.compactSourceUp (inst) && std::strcmp (list().header, "TYPE") == 0 && list().current == 5, "picker: the current type (Sub) is marked after the type change");
        inst.log.clear();
        check (osc.chooseCompactSourceRow (2, inst) == OscUi::PickResult::Navigated && std::strcmp (list().header, "Sample") == 0 && list().count == 1 && list().allRowsOpenLevel == false && list().rowOpensLevel != nullptr && list().rowOpensLevel[0] == 1,
               "picker: the Sample row shows the roots (level 2)");
        check (osc.chooseCompactSourceRow (0, inst) == OscUi::PickResult::Navigated && std::strcmp (list().header, "TEST") == 0 && list().count == 1 && list().rowOpensLevel[0] == 0, "picker: the root opens its files (level 3)");
        check (inst.log.empty() && inst.get ("osc1.type") == 5.0f, "picker: roots and folders write nothing");
        check (osc.chooseCompactSourceRow (0, inst) == OscUi::PickResult::Leaf, "picker: a file is a final row");
        check (inst.log.size() == 2 && inst.log[0] == "osc1.type=1" && inst.log[1] == "content 1 1 /kick.wav", "picker: the type is written before the file request");
        settle();
        // the back arrow of a folder goes up to the roots and to the type list; the root that holds the loaded file is marked, as is the type
        check (osc.compactSourceUp (inst) && list().current == 0 && list().markOpenRows, "picker: the root that holds the current file is marked");
        check (osc.compactSourceUp (inst) && std::strcmp (list().header, "TYPE") == 0 && list().current == 2, "picker: the Sample type is the current one");
        // Wavetable from another type: the tables of a category; the type first, then the table
        inst.log.clear();
        check (osc.chooseCompactSourceRow (0, inst) == OscUi::PickResult::Navigated && std::strcmp (list().header, "Wavetable") == 0 && list().allRowsOpenLevel && list().current == -1, "picker: the Wavetable row shows the categories, none is current for another type");
        check (osc.chooseCompactSourceRow (0, inst) == OscUi::PickResult::Navigated && ! list().allRowsOpenLevel && list().count > 0, "picker: a category row shows its tables");
        check (inst.log.empty(), "picker: a type row and a category row write nothing");
        check (osc.chooseCompactSourceRow (2, inst) == OscUi::PickResult::Leaf && inst.log.size() == 2 && inst.log[0] == "osc1.type=0" && inst.log[1].rfind ("osc1.wavetable=", 0) == 0, "picker: a table writes the type, then the table choice");
        // OscUi::publishNativeLists (the list page of the standalone Osc tabs, a thin caller of synthyboy_mpc::nativeui::choicelist::ChoiceList::publish), over its own stack: the tables of a category are a deeper level (the back arrow row 0 is empty, items in
        // rows 1 .. 9, no arrows), and the type list above is a flat page of six rows (every row opens a level, the current type marked, row 0 is an item)
        {
            UiStack listStack;
            listStack.openFull (1);
            listStack.openDetail (OscUi::kPageList);
            osc.update (inst, 1, listStack, (now += 50.0), 1, 1);
            bool noItemArrow = true;
            for (int row = 0; row < nb::kListRows; ++row)
                noItemArrow = noItemArrow && ! inst.listState.rowOpensLevel[static_cast<size_t> (row)];
            check (inst.listState.active && inst.listState.deeperLevel && noItemArrow && ! inst.listState.rowCurrent[0],
                   "OscUi::publishNativeLists: the tables of a category are a deeper level, the back arrow row 0 is neither an arrow nor current, the items have no arrows");
            check (osc.compactSourceUp (inst) && osc.compactSourceUp (inst), "picker: back to the type list");
            osc.update (inst, 1, listStack, (now += 50.0), 1, 1);
            check (! inst.listState.deeperLevel && inst.listState.rowOpensLevel[0] && inst.listState.rowOpensLevel[5] && ! inst.listState.rowOpensLevel[6] && inst.listState.rowCurrent[0] && ! inst.listState.rowCurrent[1],
                   "OscUi::publishNativeLists: the type list is a flat page, the six rows open a level, the current type (Wavetable) is marked");
        }
        std::remove ((inst.root + "/kick.wav").c_str());
        rmdir (dir);
        // ---- Q2 SOURCE knob steps through files of the current source on Sample, Granular, Spectral, Multisample
        {
            PickerInstance inst2;
        char dir[] = "/tmp/sb-q2src-XXXXXX";
        check (mkdtemp (dir) != nullptr, "q2 source test: scratch dir");
        inst2.root = dir;
        { std::ofstream (inst2.root + "/a.wav") << "x"; }
        { std::ofstream (inst2.root + "/b.wav") << "x"; }
        { std::ofstream (inst2.root + "/c.wav") << "x"; }
        { std::ofstream (inst2.root + "/p1.sfz") << "x"; }
        { std::ofstream (inst2.root + "/p2.sfz") << "x"; }
        auto sc = std::make_shared<synthyboy::StateContent>();
        {
            synthyboy::ContentSample cs;
            cs.osc = 1;
            cs.ref.file = inst2.root + "/b.wav";
            cs.ref.name = "b";
            sc->samples.push_back (cs);
            synthyboy::ContentInstrument ci;
            ci.osc = 1;
            ci.ref.file = inst2.root + "/p1.sfz";
            ci.ref.name = "p1";
            sc->instruments.push_back (ci);
        }
        inst2.contentState = sc;
        inst2.set ("osc1.on", 1.0f);
        inst2.playSel[0].store (1);
        OscUi osc;
        osc.setPage (1);
        UiStack stack;
        stack.openFull (1);
        double now = 0.0;
        for (int t : { synthyboy::kOscTypeSample, synthyboy::kOscTypeGranular, synthyboy::kOscTypeSpectral, synthyboy::kOscTypeMultisample })
        {
            inst2.set ("osc1.type", static_cast<float> (t));
            osc.update (inst2, 1, stack, (now += 50.0), 1, 1);
            const auto* src = osc.item (OscUi::kBasic + 1);
            check (src != nullptr && src->type == OscUi::T::Source, "q2 source: T::Source item exists");
            if (t == synthyboy::kOscTypeMultisample)
                check (src->cell.count == 5 && src->cell.index == 3 && ! src->cell.wrap, "q2 source: multisample leaf count/index/wrap");
            else
                check (src->cell.count == 3 && src->cell.index == 1 && ! src->cell.wrap, "q2 source: sample/granular/spectral leaf count/index/wrap");
            check (osc.qTargets()[3] == synthyboy_mpc::QRouter::encode (OscUi::kVirtualSource, synthyboy_mpc::QRouter::kVirtual), "q4 source: Q4 bound to kVirtualSource");
        }
        inst2.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSample));
        osc.update (inst2, 1, stack, (now += 50.0), 1, 1);
        inst2.log.clear();
        inst2.pushQVirtual (OscUi::kVirtualSource, 1.0f);
        osc.update (inst2, 1, stack, (now += 50.0), 1, 1);
        check (inst2.log.size() == 1 && inst2.log[0] == "content 1 1 /c.wav", "q4 source: turning Q4 requests the stepped leaf file");
        std::remove ((inst2.root + "/a.wav").c_str());
        std::remove ((inst2.root + "/b.wav").c_str());
        std::remove ((inst2.root + "/c.wav").c_str());
        std::remove ((inst2.root + "/p1.sfz").c_str());
        std::remove ((inst2.root + "/p2.sfz").c_str());
        rmdir (dir);
    }
    // ---- the list cells mark a current row that opens a level only when the data says so
        {
            synthyboy_mpc::nativeui::choicelist::ChoiceList cells;
            std::array<const char*, 3> rows { { "A", "B", "C" } };
            synthyboy_mpc::nativeui::choicelist::ChoiceList::Data d;
            d.header = "TYPE";
            d.items = rows.data();
            d.count = 3;
            d.current = 1;
            d.allRowsOpenLevel = true;
            auto noop = [] {}; auto noopRow = [] (int) {};
            cells.publish (inst, d, noopRow, noop, noop);
            check (! inst.listState.rowCurrent[1], "list cells: the current row that opens a level carries no mark by default");
            d.markOpenRows = true;
            cells.publish (inst, d, noopRow, noop, noop);
            check (inst.listState.rowCurrent[1] && ! inst.listState.rowCurrent[0] && inst.listState.rowOpensLevel[1], "list cells: markOpenRows marks the current row of a level list");
            // a list opens on the page of its current leaf (10 rows a page): row 15 of 22 is on the second page, sixth row (index 5), marked
            std::array<const char*, 22> many {};
            many.fill ("Row");
            synthyboy_mpc::nativeui::choicelist::ChoiceList paged;
            synthyboy_mpc::nativeui::choicelist::ChoiceList::Data pd;
            pd.header = "T";
            pd.items = many.data();
            pd.count = 22;
            pd.current = 15;
            paged.showRow (pd.current);
            paged.publish (inst, pd, noopRow, noop, noop);
            check (inst.listState.hasPrev && inst.listState.hasNext && inst.listState.rowCurrent[5] && ! inst.listState.rowCurrent[0] && ! inst.listState.rowOpensLevel[5],
                   "list cells: the list opens on the page of the current leaf (row 15 of 22 -> page 2, sixth row marked), a single level has no arrows");
        }
        (void) nb::kListRows;
    }
    // ---- the wave views scale with the display: the size of the display may change; everything drawn is a fraction of the plot rect (except the 56 px touch target and hairline widths)
    {
        namespace dsp = synthyboy_mpc::ui::display;
        namespace uth = synthyboy_mpc::ui::theme;
        using URect = synthyboy_mpc::ui::Rect;
        constexpr int kN = 256;
        constexpr float kRowMargin = 32.0f;   // display.h kRowMargin: the curve rows are bounded to this margin around the frame, clipped at the frame
        std::vector<float> cyc (kN), stk[7];
        for (int i = 0; i < kN; ++i)
        {
            const float t = static_cast<float> (i) / kN;
            cyc[static_cast<size_t> (i)] = std::sin (6.2832f * t) * 0.8f;
        }
        for (int f = 0; f < 7; ++f)
        {
            stk[f].resize (kN);
            for (int i = 0; i < kN; ++i)
                stk[f][static_cast<size_t> (i)] = std::sin (6.2832f * (1.0f + 0.6f * static_cast<float> (f)) * static_cast<float> (i) / kN) * 0.9f;
        }
        const URect playDisplay = synthyboy_mpc::ui::playrows::displayRect (URect { 0, 0, 426, 720 });
        struct Case { const char* name; URect rect, area; };
        const Case cases[] = {
            { "Play compact plot", playDisplay, synthyboy_mpc::ui::playrows::compactPlotRect (playDisplay) },
            { "Osc tab display 978x328", { 20, 30, 978, 328 }, {} },
            { "large 1200x600", { 20, 30, 1200, 600 }, {} },
            { "flat 1000x150", { 20, 30, 1000, 150 }, {} },
        };
        struct Mix { const char* name; float s; };
        const Mix mixes[] = { { "2D", 0 }, { "STACK", 1 }, { "2D->STACK mid", 0.5f } };
        for (const Case& c : cases)
        {
            for (const Mix& m : mixes)
            {
                dsp::Data d;
                d.kind = dsp::Data::Kind::Wave;
                d.cycle = cyc.data();
                d.n = kN;
                d.pos = 0.5f;
                d.voices = 4;
                d.detune = 0.6f;
                d.blend = 0.5f;
                d.area = c.area;
                d.stackWeight = m.s;
                d.numStack = 7;
                for (int f = 0; f < 7; ++f) d.stack[f] = stk[f].data();
                auto scene = std::make_unique<gpu::SceneData>();
                gpu::SceneBuilder sb (*scene);
                const float W = static_cast<float> (c.rect.right() + 10), H = static_cast<float> (c.rect.bottom() + 10);
                sb.begin (gpu::kKindOsc, 0, static_cast<int> (W), static_cast<int> (H));
                sb.clear (0u);
                dsp::draw (sb, c.rect, d, false);
                const float rx0 = static_cast<float> (c.rect.x) - 0.01f, rx1 = static_cast<float> (c.rect.right()) + 0.01f, ry0 = static_cast<float> (c.rect.y) - 0.01f, ry1 = static_cast<float> (c.rect.bottom()) + 0.01f;
                bool inside = true, glow = false;
                int curves = 0;
                for (uint32_t k = 0; k < scene->numOps; ++k)
                {
                    const gpu::SceneOp& op = scene->ops[k];
                    if (op.op == gpu::kOpGlowBegin) { glow = true; continue; }
                    if (op.op == gpu::kOpGlowEnd) { glow = false; continue; }
                    if (op.op == gpu::kOpCurve && ! glow)
                    {
                        const int first = static_cast<int> (op.f[0] + 0.5f), pts = static_cast<int> (op.f[1] + 0.5f);
                        ++curves;
                        if (op.f[2] < rx0 || op.f[2] + op.f[3] > rx1)
                            inside = false;
                        for (int j = 0; j < pts; ++j)
                            if (scene->y[first + j] < ry0 - kRowMargin || scene->y[first + j] > ry1 + kRowMargin)   // the rows may run out of the frame by the margin of display.h; the scissor clips them there
                                inside = false;
                    }
                    else if (op.op == gpu::kOpLine)
                        if (op.f[0] < rx0 || op.f[0] > rx1 || op.f[2] < rx0 || op.f[2] > rx1 || op.f[1] < ry0 || op.f[1] > ry1 || op.f[3] < ry0 || op.f[3] > ry1)
                            inside = false;
                }
                const std::string tag = std::string (c.name) + " " + std::to_string (c.rect.w) + "x" + std::to_string (c.rect.h) + " / " + m.name;
                check (! sb.overflow && curves > 0 && inside, "scale: every curve and line lies inside the rect: " + tag);
                if (m.s == 0.0f)
                    check (curves == 1 + std::min (3, uth::D().unisonHairs), "scale: 2D draws only the current wave and its hairlines: " + tag);
            }
        }
    }
    // ---- static-vs-animated display layer split (protocol 8 across all views) ---------------------------------------------------------------------------
    {
        using namespace synthyboy_mpc::overlay::gpu;
        auto liveRectsOf = [] (const SceneData& s, const CellPlan& plan)
        {
            std::vector<DamageRect> out;
            const uint32_t n = std::min<uint32_t> (s.numOps, static_cast<uint32_t> (kMaxOps));
            for (uint32_t k = 0; k < n; ++k)
            {
                if (k < plan.inCell.size() && plan.inCell[k])
                    continue;
                const SceneOp& o = s.ops[k];
                auto push = [&] (float x0, float y0, float x1, float y1)
                {
                    if (x1 > x0 && y1 > y0)
                        out.push_back ({ static_cast<int> (std::floor (x0)) - 2, static_cast<int> (std::floor (y0)) - 2,
                                         static_cast<int> (std::ceil (x1)) + 2, static_cast<int> (std::ceil (y1)) + 2 });
                };
                switch (o.op)
                {
                    case kOpRect: case kOpFrame: case kOpRRect:
                        push (o.f[0], o.f[1], o.f[2], o.f[3]);
                        break;
                    case kOpVLine:
                        push (o.f[0] - o.f[3] * 0.5f - 2.0f, o.f[1], o.f[0] + o.f[3] * 0.5f + 2.0f, o.f[2]);
                        break;
                    case kOpLine:
                        push (std::min (o.f[0], o.f[2]) - o.f[4], std::min (o.f[1], o.f[3]) - o.f[4],
                              std::max (o.f[0], o.f[2]) + o.f[4], std::max (o.f[1], o.f[3]) + o.f[4]);
                        break;
                    case kOpDisc:
                        push (o.f[0] - o.f[2] - 2.0f, o.f[1] - o.f[2] - 2.0f, o.f[0] + o.f[2] + 2.0f, o.f[1] + o.f[2] + 2.0f);
                        break;
                    case kOpArc:
                        push (o.f[0] - o.f[2] - 6.0f, o.f[1] - o.f[2] - 6.0f, o.f[0] + o.f[2] + 6.0f, o.f[1] + o.f[2] + 6.0f);
                        break;
                    case kOpCurve:
                    {
                        int first = 0, pts = 0;
                        if (curveSpan (o.f[0], o.f[1], first, pts))
                        {
                            float lo = 1e9f, hi = -1e9f;
                            for (int i = 0; i < pts; ++i)
                            {
                                lo = std::min (lo, s.y[first + i]);
                                hi = std::max (hi, s.y[first + i]);
                            }
                            push (o.f[2], lo - 4.0f, o.f[2] + o.f[3], hi + 4.0f);
                        }
                        break;
                    }
                    default:
                        break;
                }
            }
            return out;
        };
        auto areaOf = [] (const std::vector<DamageRect>& rects) -> long long
        {
            long long total = 0;
            for (const DamageRect& r : rects)
                total += static_cast<long long> (std::max (0, r.x1 - r.x0)) * std::max (0, r.y1 - r.y0);
            return total;
        };
        auto scenePixels = [] (const SceneData& s)
        {
            std::vector<uint32_t> px;
            renderScene (s, px);
            return px;
        };

        // 1. FilterDisplay pixel-identity: Part::Ground + Part::Data + drawLive == Part::All + drawLive
        {
            namespace uth = synthyboy_mpc::ui::theme;
            synthyboy_mpc::ui::FilterDisplay fd;
            fd.placeGraph ({ 20, 120, 900, 320 }, {}, {});
            std::vector<float> c1 (256), c2 (256), cr (256);
            for (int i = 0; i < 256; ++i)
            {
                c1[static_cast<size_t> (i)] = -6.0f + 18.0f * std::sin (i * 0.04f);
                c2[static_cast<size_t> (i)] = -12.0f + 12.0f * std::cos (i * 0.03f);
                cr[static_cast<size_t> (i)] = std::max (c1[static_cast<size_t> (i)], c2[static_cast<size_t> (i)]);
            }
            fd.state.dual = true;
            fd.state.curve1 = c1.data(); fd.state.numPoints1 = 256;
            fd.state.curve2 = c2.data(); fd.state.numPoints2 = 256;
            fd.state.curveResult = cr.data(); fd.state.numPointsResult = 256;
            fd.state.cutoffHz1 = 800.0; fd.state.cutoffHz2 = 3400.0;
            fd.state.liveCutoffHz = 1500.0;
            fd.state.numVoices = 2;
            fd.state.voiceCutoffs[0] = 600.0f;
            fd.state.voiceCutoffs[1] = 2400.0f;

            auto sAll = std::make_unique<SceneData>(), sSplit = std::make_unique<SceneData>();
            SceneBuilder bAll (*sAll), bSplit (*sSplit);
            bAll.begin (kKindUi, 0, 1000, 500);
            bAll.clear (0u);
            fd.draw (bAll, true, synthyboy_mpc::ui::FilterDisplay::Part::All);
            fd.drawLive (bAll);
            bSplit.begin (kKindUi, 0, 1000, 500);
            bSplit.clear (0u);
            fd.draw (bSplit, true, synthyboy_mpc::ui::FilterDisplay::Part::Ground);
            fd.draw (bSplit, false, synthyboy_mpc::ui::FilterDisplay::Part::Data);
            fd.drawLive (bSplit);
            check (scenePixels (*sAll) == scenePixels (*sSplit), "FilterDisplay: Ground + Data + drawLive matches All + drawLive pixel-for-pixel");
            CellPlan pSplit;
            check (planCells (*sSplit, pSplit) && pSplit.layer[0] && ! pSplit.layer[1], "FilterDisplay: Ground is cached on Layer 0 and hot Data + drawLive form one contiguous live pass");

            fd.assignIds (1, 2, 3, 4);
            fd.state.cutoffHz1 = fd.state.cutoffHz2;
            fd.state.filter1On = false;
            const auto touchF2 = fd.touchDown (472, 260, 100.0);
            check (touchF2 && touchF2.index == 2, "FilterDisplay dual touch ignores a bypassed F1 at the same cutoff");
            fd.touchUp (472, 260);
            fd.state.filter1On = fd.state.filter2On = false;
            check (! fd.touchDown (472, 260, 200.0), "FilterDisplay dual touch ignores two bypassed filters");
            fd.touchUp (472, 260);
            fd.state.filter1On = fd.state.filter2On = true;

            fd.state.isFormant = true;
            fd.state.formantX = 35.0; fd.state.formantY = 70.0;
            fd.state.liveFormantX = 62.0; fd.state.liveFormantY = 48.0;
            SceneBuilder bFAll (*sAll), bFSplit (*sSplit);
            bFAll.begin (kKindUi, 0, 1000, 500); bFAll.clear (0u);
            fd.draw (bFAll, true, synthyboy_mpc::ui::FilterDisplay::Part::All);
            fd.drawLive (bFAll);
            bFSplit.begin (kKindUi, 0, 1000, 500); bFSplit.clear (0u);
            fd.draw (bFSplit, true, synthyboy_mpc::ui::FilterDisplay::Part::Ground);
            fd.draw (bFSplit, false, synthyboy_mpc::ui::FilterDisplay::Part::Data);
            fd.drawLive (bFSplit);
            check (scenePixels (*sAll) == scenePixels (*sSplit), "FilterDisplay formant: Ground + Data + drawLive matches All + drawLive pixel-for-pixel");
            (void) uth::L();
        }

        // 2. All 11 views satisfy protocol 8 (planCells == true) and steady animated frames only damage tiny live rectangles
        struct PageProbe
        {
            const char* name;
            int kind;
            int index;
        };
        const PageProbe probes[] = {
            { "play1",  layout::kKindPlay,     1 },
            { "osca",   layout::kKindOscUi,    1 },
            { "filter1",layout::kKindFilterUi, 1 },
            { "env1",   layout::kKindEnvUi,    1 },
            { "lfo1",   layout::kKindLfoUi,    1 },
            { "mod",    layout::kKindMod,      0 },
            { "macros", layout::kKindMacros,   0 },
            { "mixer",  layout::kKindMixer,    0 },
            { "master", layout::kKindMaster,   0 },
            { "fx",     layout::kKindFx,       0 },
            { "voice",  layout::kKindVoice,    0 },
        };

        FakeInstance inst;
        inst.numTargets = 32;
        inst.hasLive = true;
        inst.voices = 1;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", 1.0f);
        inst.set ("filter1.on", 1.0f);
        inst.set ("filter1.cutoff", 1200.0f);
        inst.set ("distortion.on", 1.0f);
        inst.set ("fx.order.1", 3.0f);
        auto content = std::make_shared<synthyboy::StateContent>();
        inst.setContent (content);

        SynthyBoyPageFactory factory (nullptr, 10.0);
        auto scene = std::make_unique<SceneData>();
        const int clipFull[4] = { 0, 0, 1280, 800 };

        for (const PageProbe& p : probes)
        {
            mpckit::PageDef def {};
            def.name = p.name;
            def.kind = p.kind;
            def.index = p.index;
            std::unique_ptr<IView> view = factory.make (def);
            view->setHostBackground (true);
            UiStack stack;
            if (p.kind != layout::kKindPlay)
                stack.openFull (view->pageElement());

            synthyboy::LiveValues lv {};
            lv.numTargets = 32;
            lv.activeVoices = 1;
            lv.lfoPhase[0] = 0.2f;
            lv.lfoVoicePhase[0][0] = 0.2f;
            lv.numLfoVoices = 1;
            lv.envFineStage[0] = 2.0f;
            lv.envFineFraction[0] = 0.4f;
            lv.voiceStep[0] = 1.0f;
            lv.stripPeak[9] = 0.6f;

            std::vector<float> tgts (32, 0.0f);
            tgts[0] = 0.3f; tgts[1] = 0.2f; tgts[2] = 0.5f; tgts[3] = 0.1f;
            tgts[16] = 1200.0f; tgts[17] = 25.0f; tgts[18] = 1200.0f; tgts[19] = 25.0f;

            ViewInput vin;
            vin.instance = &inst;
            vin.io = &inst;
            vin.ui = &stack;
            vin.live = &lv;
            vin.targets = tgts.data();
            vin.nowMs = 1000.0;
            view->update (vin);

            SceneBuilder sb0 (*scene);
            const bool desc0 = view->describe (sb0, 0, 1280, 800);
            CellPlan plan0;
            const bool planned0 = desc0 && planCells (*scene, plan0);
            check (planned0, std::string ("layer split: ") + p.name + " follows protocol 8 (planCells true)");
            if (! planned0)
                continue;

            // Settle initial 350ms hot-display window so Data cells commit to LayerCache
            vin.nowMs = 1600.0;
            view->update (vin);
            SceneBuilder sbSettle (*scene);
            const bool descSettle = view->describe (sbSettle, 0, 1280, 800);
            CellPlan planSettle;
            const bool plannedSettle = descSettle && planCells (*scene, planSettle);
            check (plannedSettle, std::string ("layer split settled: ") + p.name + " follows protocol 8");
            if (! plannedSettle)
                continue;

            LayerCache cache;
            PartialPaint partial;
            std::vector<DamageRect> out;
            for (int l = 0; l < 2; ++l)
                if (planSettle.layer[l])
                    cache.commit (l, LayerCache::keysOf (planSettle, l));
            std::vector<DamageRect> none;
            partial.plan (none, liveRectsOf (*scene, planSettle), clipFull, 0, true, 1280, 800, out);

            // Next steady animated frame (move playhead/cursor/dot/step without changing static layout)
            lv.lfoPhase[0] = 0.55f;
            lv.lfoVoicePhase[0][0] = 0.55f;
            lv.envFineFraction[0] = 0.7f;
            lv.voiceStep[0] = 3.0f;
            lv.stripPeak[9] = 0.8f;
            vin.nowMs = 1633.0;
            view->update (vin);

            SceneBuilder sb1 (*scene);
            const bool desc1 = view->describe (sb1, 0, 1280, 800);
            CellPlan plan1;
            const bool planned1 = desc1 && planCells (*scene, plan1);
            check (planned1, std::string ("layer split steady frame: ") + p.name + " keeps protocol 8");
            if (! planned1)
                continue;

            std::vector<DamageRect> layerDmg;
            for (int l = 0; l < 2; ++l)
            {
                if (! plan1.layer[l])
                {
                    cache.forget (l);
                    continue;
                }
                std::vector<DamageRect> d;
                cache.damage (l, LayerCache::keysOf (plan1, l), d);
                layerDmg.insert (layerDmg.end(), d.begin(), d.end());
            }
            check (layerDmg.empty(), std::string ("layer split steady frame: ") + p.name + " redraws 0 cached cells");

            const bool usePartial = partial.plan (layerDmg, liveRectsOf (*scene, plan1), clipFull, 1, true, 1280, 800, out);
            const long long px = areaOf (out);
            const long long tightPx = std::string (p.name).rfind ("lfo", 0) == 0 ? 956LL * 438LL : 250000LL;   // an LFO page animates its curve: the 956 x 438 canvas is the live region
            check (usePartial && px <= tightPx, std::string ("layer split steady frame: ") + p.name + " tight partial damage (" + std::to_string (px) + " px)");
        }

        // 3. OscPageUi in Sample mode with region marks + moving playhead keeps 0 cached cell redraws
        {
            const uint32_t samples = 256, dataBytes = samples * 2, riffSize = 36 + dataBytes;
            std::vector<uint8_t> wavBytes = {
                'R','I','F','F', static_cast<uint8_t> (riffSize), static_cast<uint8_t> (riffSize >> 8), static_cast<uint8_t> (riffSize >> 16), static_cast<uint8_t> (riffSize >> 24),
                'W','A','V','E','f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x80,0xbb,0,0, 0,0x77,1,0, 2,0, 16,0,
                'd','a','t','a', static_cast<uint8_t> (dataBytes), static_cast<uint8_t> (dataBytes >> 8), static_cast<uint8_t> (dataBytes >> 16), static_cast<uint8_t> (dataBytes >> 24)
            };
            for (uint32_t i = 0; i < samples; ++i)
            {
                const int16_t s = static_cast<int16_t> (16000.0 * std::sin (6.28318 * i / 32.0));
                wavBytes.push_back (static_cast<uint8_t> (s & 0xff));
                wavBytes.push_back (static_cast<uint8_t> ((s >> 8) & 0xff));
            }
            synthyboy::MemoryContentStore store;
            store.add ("p", "test.wav", std::move (wavBytes));
            struct SampleFakeInstance : FakeInstance
            {
                const synthyboy::IContentStore* store = nullptr;
                const synthyboy::IContentStore* contentStore() const noexcept override { return store; }
            } sampInst;
            sampInst.store = &store;
            sampInst.numTargets = 32;
            sampInst.set ("osc1.on", 1.0f);
            sampInst.set ("osc1.type", static_cast<float> (synthyboy::kOscTypeSample));
            sampInst.set ("osc1.sample.start", 15.0f);
            sampInst.set ("osc1.sample.end", 85.0f);
            auto sc = std::make_shared<synthyboy::StateContent>();
            synthyboy::ContentSample cs;
            cs.osc = 1;
            cs.ref.pack = "p";
            cs.ref.file = "test.wav";
            cs.sampleRate = 48000;
            cs.frames = 256;
            cs.channels = 1;
            sc->samples.push_back (cs);
            auto engine = synthyboy::createEngine();
            engine->setContentStore (&store);
            engine->setContent (*sc);
            sampInst.setContent (sc);
            sampInst.preparedOsc = engine->preparedOscContent();

            mpckit::PageDef def {};
            def.name = "osca"; def.kind = layout::kKindOscUi; def.index = 1;
            std::unique_ptr<IView> view = factory.make (def);
            view->setHostBackground (true);
            UiStack stack;
            stack.openFull (view->pageElement());

            synthyboy::LiveValues lv {};
            lv.numTargets = 32;
            lv.activeVoices = 1;
            for (int v = 0; v < synthyboy::LiveValues::kReadVoices; ++v)
                lv.voicePos[0][v] = -1.0f;
            lv.voicePos[0][0] = 0.30f;
            std::vector<float> tgts (32, -1.0f);
            ViewInput vin;
            vin.instance = &sampInst; vin.io = &sampInst; vin.ui = &stack; vin.live = &lv; vin.targets = tgts.data();
            vin.nowMs = 1000.0; view->update (vin);
            vin.nowMs = 1600.0; view->update (vin);
            SceneBuilder sb0 (*scene);
            view->describe (sb0, 0, 1280, 800);
            CellPlan p0;
            check (planCells (*scene, p0), "osca sample with marks follows protocol 8");
            LayerCache cache;
            PartialPaint partial;
            std::vector<DamageRect> out;
            for (int l = 0; l < 2; ++l)
                if (p0.layer[l])
                    cache.commit (l, LayerCache::keysOf (p0, l));
            std::vector<DamageRect> none;
            partial.plan (none, liveRectsOf (*scene, p0), clipFull, 0, true, 1280, 800, out);

            lv.voicePos[0][0] = 0.65f;
            vin.nowMs = 1633.0; view->update (vin);
            SceneBuilder sb1 (*scene);
            view->describe (sb1, 0, 1280, 800);
            CellPlan p1;
            check (planCells (*scene, p1), "osca sample steady playhead keeps protocol 8");
            std::vector<DamageRect> layerDmg;
            for (int l = 0; l < 2; ++l)
                if (p1.layer[l])
                {
                    std::vector<DamageRect> d;
                    cache.damage (l, LayerCache::keysOf (p1, l), d);
                    layerDmg.insert (layerDmg.end(), d.begin(), d.end());
                }
            const bool usePartial = partial.plan (layerDmg, liveRectsOf (*scene, p1), clipFull, 1, true, 1280, 800, out);
            const long long px = areaOf (out);
            check (layerDmg.empty() && usePartial && px > 0 && px < 50000, "osca sample steady playhead: 0 cached redraws, tight damage (" + std::to_string (px) + " px)");
        }
    }
    // verify every FX type/page slot kind fits components/sizes.json fx_dial_pill.slot_kinds
    {
        namespace nu = synthyboy_mpc::nativeui;
        auto inList = [] (int s1, const int* list, int n) {
            for (int i = 0; i < n; ++i)
                if (list[i] == s1) return true;
            return false;
        };
        constexpr int kUni[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
        constexpr int kBi[]  = { 1, 2, 3, 4, 5, 6, 7, 9, 10 };
        constexpr int kTog[] = { 4, 8, 9, 10 };
        FxEditorModel ed;
        int checked = 0;
        for (int kind = 0; kind < synthyboy::kNumFxInstanceTypes; ++kind)
        {
            ed.setType (kind, true);
            for (int page = 0; page < ed.numPages(); ++page)
            {
                ed.setPage (page);
                if (ed.hasDisplay())
                {
                    bool graphIsClear = true;
                    ed.visitNativeControls ([&] (const synthyboy_mpc::ui::Rect& area) {
                        graphIsClear = graphIsClear && ! area.overlaps (ed.displayRect());
                    });
                    check (graphIsClear, "FX native control apertures leave the graph intact in standby");
                }
                for (int slot = 0; slot < nu::kFxSlotCount; ++slot)
                {
                    const int p = ed.slotControl (slot);
                    const int sk = nu::fxSlotKind (ed.nativeKindOf (p));
                    const int s1 = slot + 1;
                    if (sk == nu::kFxSlotUniDial)
                        check (inList (s1, kUni, 9), "UniDial slot allowed in fx_dial_pill.slot_kinds");
                    else if (sk == nu::kFxSlotBiDial)
                        check (inList (s1, kBi, 9), "BiDial slot allowed in fx_dial_pill.slot_kinds");
                    else if (sk == nu::kFxSlotToggle)
                        check (inList (s1, kTog, 4), "Toggle slot allowed in fx_dial_pill.slot_kinds");
                    ++checked;
                }
            }
        }
        check (checked > 0, "checked FX slot kinds (" + std::to_string (checked) + ")");
    }
    // Empty splitter bands retain their breadcrumb independently of the selected effect.
    {
        struct FxBandPathFake : FakeInstance
        {
            std::string path;
            bool inBand = false, hasSelection = false;
            void setNativeFxHeader (const synthyboy_mpc::nativeui::fxheader::State& s) noexcept override
            {
                path = s.path;
                inBand = s.inBand;
                hasSelection = s.hasSelection;
            }
        };
        FxBandPathFake inst;
        inst.set ("splitter_lmh.on", 1.0f);
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        fx.openBand (1);
        fx.update (inst, stack, 1010.0, in);
        check (inst.inBand && ! inst.hasSelection && inst.path == "MAIN CHAIN  >  SPLITTER L/M/H  >  MID BAND",
               "FX empty mid band retains its breadcrumb");
    }
    // FX long-chain range follows the window as the edge cards are selected.
    {
        struct FxRangeFake : FakeInstance
        {
            std::string path;
            int pressed = -1;
            void setNativeFxHeader (const synthyboy_mpc::nativeui::fxheader::State& s) noexcept override { path = s.path; }
            bool takeNativeFxChain (int field, const synthyboy_mpc::nativeui::fxchain::State&, float& value) noexcept override
            {
                if (field != pressed) return false;
                pressed = -1; value = 1.0f; return true;
            }
        };
        FxRangeFake inst;
        for (int i = 0; i < 10; ++i)
        {
            const auto& keys = synthyboy::fxInstanceKeys (i);
            inst.writeParam (keys.type, synthyboy::toNormalised (synthyboy::paramTable()[keys.type], synthyboy::kFxTypeChorus));
            inst.writeParam (keys.on, 1.0f);
        }
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        check (inst.path == "FX 1-8 / 10", "FX long chain shows its first visible range");
        inst.pressed = synthyboy_mpc::nativeui::fxchain::Select + 7;
        fx.update (inst, stack, 1010.0, in);
        check (inst.path == "FX 2-9 / 10", "FX selecting the last visible card advances the range");
        inst.pressed = synthyboy_mpc::nativeui::fxchain::Select + 7;
        fx.update (inst, stack, 1020.0, in);
        check (inst.path == "FX 3-10 / 10", "FX end of chain exposes the last card");
    }
    // FX trash reads the matrix state and clears the retired slot's complete routes through the host.
    {
        FakeInstance inst;
        inst.set ("fxi01.type", synthyboy::kFxTypeDelay);
        inst.set ("fxi01.on", 1.0f);
        const auto first = synthyboy::modSlotParams (0);
        const auto second = synthyboy::modSlotParams (1);
        const auto set = [&] (int p, float plain) {
            inst.writeParam (p, synthyboy::toNormalised (synthyboy::paramTable()[p], plain));
        };
        for (int p : first.indices())
            set (p, synthyboy::paramTable()[p].max);
        set (first.destination, static_cast<float> (synthyboy::modDestinationChoiceOf (synthyboy::fxInstanceKeys (0).p[0])));
        set (second.source, 1.0f);
        set (second.destination, static_cast<float> (synthyboy::modDestinationChoiceOf (synthyboy::fxInstanceKeys (1).p[0])));
        const float other = inst.param (second.destination);
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        fx.removeSelected (inst);
        bool cleared = true;
        for (int p : first.indices())
            cleared = cleared && std::abs (inst.param (p) - synthyboy::paramTable()[p].def) < 0.001f;
        check (cleared && inst.get ("fxi01.type") == 0.0f && inst.param (second.destination) == other,
               "FX trash clears all fields of only the removed pool slot's matrix routes");
    }
    // FX graphics read hidden algorithm parameters from the actual selected module or pool instance.
    {
        FakeInstance inst;
        inst.set ("reverb.on", 1.0f);
        inst.set ("reverb.type", 3.0f);
        inst.set ("reverb.classic_mix", 1.0f);
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        check (fx.editor().display.kind == synthyboy_mpc::ui::FxDisplay::Kind::Reverb && fx.editor().display.reverb.classic
               && ! synthyboy_mpc::ui::fxdisp::ReverbTailTarget (fx.editor().display.reverb).supported,
               "FX Reverb reads the hidden classic algorithm flag");
    }
    {
        FakeInstance inst;
        const int type = synthyboy::kFxTypeChorus;
        const auto& keys = synthyboy::fxInstanceKeys (0);
        const auto& desc = synthyboy::fxTypeDescriptor (type);
        inst.set ("fxi01.type", static_cast<float> (type));
        inst.set ("fxi01.on", 1.0f);
        const auto set = [&] (const char* key, float value) {
            for (int p = 0; p < desc.count; ++p)
                if (std::strcmp (synthyboy::paramTable()[desc.source[p]].key, key) == 0)
                    inst.writeParam (keys.p[p], synthyboy::fxInstanceNormalise (type, p, value));
        };
        set ("chorus.sync", 2.0f);
        set ("chorus.division", 8.0f);
        set ("chorus.classic_phase", 10.0f);
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        check (fx.editor().display.kind == synthyboy_mpc::ui::FxDisplay::Kind::Chorus && fx.editor().display.chorus.classic
               && std::abs (fx.editor().display.chorus.rateHz - 4.0f / 3.0f) < 0.0001f,
               "FX Chorus reads the selected pool's classic flag and dotted tempo rate");
        set ("chorus.classic_phase", -1.0f);
        fx.update (inst, stack, 1010.0, in);
        check (!fx.editor().display.chorus.classic, "FX Chorus returns to the native model when the pool flag changes");
    }
    {
        FakeInstance inst;
        inst.set ("convolve.on", 1.0f);
        inst.set ("convolve.ir", 1.0f);
        inst.set ("convolve.sync", 2.0f);
        inst.set ("convolve.division", 4.0f);
        auto prepared = std::make_shared<synthyboy::synth::ContentSet>();
        auto impulse = std::make_shared<synthyboy::synth::ContentSet::Impulse>();
        impulse->frames = 24000;
        impulse->rate = 48000.0;
        prepared->impulse = impulse;
        inst.preparedOsc = prepared;
        FxUi fx;
        UiStack stack;
        page::Input in {};
        fx.update (inst, stack, 1000.0, in);
        const auto& state = fx.editor().display.convolve;
        check (fx.editor().display.kind == synthyboy_mpc::ui::FxDisplay::Kind::Convolve && state.irSelected
               && state.sourceFrames == 24000 && state.sourceRate == 48000.0 && std::abs (state.predelayMs - 750.0f) < 0.01f,
               "FX Convolve graph uses the prepared IR duration and synchronized predelay");
        inst.preparedOsc.reset();
        fx.update (inst, stack, 1010.0, in);
        check (state.sourceFrames == 0 && state.sourceRate == 0.0, "FX Convolve graph clears a missing impulse");
    }
    // FX CPU budget markers: the page publishes the exact 0/1 flags the skin gates its pictures on and draws nothing of its own for them
    {
        struct FxBudgetFakeInstance : FakeInstance
        {
            synthyboy::FxBudgetStatus budget {};
            uint32_t cpuBits = 0;
            bool fxBudgetStatus (synthyboy::FxBudgetStatus& out) const noexcept override { out = budget; return true; }
            void setNativeFxCpu (uint32_t bits) noexcept override { cpuBits = bits; }
        };
        FxBudgetFakeInstance inst;
        inst.writeParam (synthyboy::findParamIndex (synthyboy::hashKey ("reverb.on")), 1.0f);
        FxUi fx;
        fx.setHostBackground (true);
        UiStack stack;
        synthyboy::LiveValues lv {};
        page::Input pin {};
        pin.live = &lv;
        auto drawCount = [&] (uint32_t& ops, uint32_t& textBytes) {
            fx.update (inst, stack, 1000.0, pin);
            auto sc = std::make_unique<gpu::SceneData>();
            gpu::SceneBuilder sb (*sc);
            fx.draw (sb);
            ops = sc->numOps;
            textBytes = sc->numText;
        };
        uint32_t clearOps = 0, clearText = 0, overOps = 0, overText = 0;
        drawCount (clearOps, clearText);
        inst.budget.overModules = synthyboy::kFxReverb;
        drawCount (overOps, overText);
        check (overOps == clearOps && overText == clearText, "FX over-budget draws nothing of its own on the plane (the markers are skin Images)");
        check ((inst.cpuBits & 1u) != 0u && (inst.cpuBits >> synthyboy_mpc::nativeui::fxcpu::kHandles) == 0u,
               "FX over-budget raises the flag of chain tile 0 (the reverb) and no flag beyond the handles");
        inst.budget.overModules = 0u;
        fx.update (inst, stack, 1100.0, pin);
        check ((inst.cpuBits & ~(1u << synthyboy_mpc::nativeui::fxcpu::kOneRow)) == 0u, "FX within budget publishes no CPU marker flag");
    }
    std::printf (g_fails ? "views_host: FAILED (%d)\n" : "views_host: OK\n", g_fails);
    return g_fails ? 1 : 0;
}
