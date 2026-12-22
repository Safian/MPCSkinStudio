// SynthyBoy - MPC overlay: the DATA of the effect page of the FX tab (the C++ layer has no UI elements). The page of the selected effect is a table of rows of four cells (ui/fx_layout.h);
// every control of it is a native cell of the host skin. This header holds what the plugin still has to know about that page: which control stands in which cell (the table, the conditions under which a control is live,
// the functional panels, the rows that close up), the engine parameter behind each control, how the skin lays the cells out (nativeLayout, the rectangles the page leaves open), the header facts (title, place, notice,
// power, rack), the compressor's view-local band choice, the lanes of a splitter (data only) and the display (ui::FxDisplay, a graph the host cannot draw). No touch, no drawing of a control.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../native_fx_cells.h"
#include "../ui/fx_display.h"
#include "../ui/fx_layout.h"
#include "../ui/qgroup.h"
#include "synthyboy/fx_types.h"
#include "synthyboy/params.h"

namespace synthyboy_mpc { namespace overlay {

/** The lanes of the page of a splitter as plain data: per band the facts of the tile and the cards of its rack (the native band lanes draw them, nativeui::fxbands). */
struct FxBandData
{
    static constexpr int kMaxBands = 3, kMaxCards = 13;
    struct Card { int item = -1, type = 0; bool on = false; };
    struct Lane
    {
        int kind = 0, band = 0, colour = 0, numCards = 0;
        float low = 0.0f, high = 0.0f;   // the crossover frequencies in Hz
        bool bypassed = false, idle = false, addEnabled = true;
        Card cards[kMaxCards];
    };
    int numBands = 0;
    Lane lane[kMaxBands];
};

class FxEditorModel
{
public:
    static constexpr int kMaxParams = synthyboy::kFxInstanceParams;   // 24
    static constexpr int kMaxRows = ui::fxl::kMaxRows;                 // Q-Link rows (4 values each)
    static constexpr int kSel = kMaxParams;                            // Compressor @band selector (Choice 2)
    static constexpr int kTabY = 110, kTabW = 1280, kTabH = 628;
    static constexpr int kHeaderH = 56, kMargin = 8, kChainBarH = 96;
    static constexpr int kEditorY = kTabY + 168;                       // Effect panel top (tab y = 168 -> screen y = 278)

    // ---- the header of the page: the facts the native header publishes -----------------------------------------------------------------------------------------------------------------------------------------
    bool powerOn = true;
    int rackIndex = 0, rackCount = 3;
    char notice[128] = {};                       // Convolve missing-content notice; empty = none
    ui::FxDisplay display;                       // the graph of the effect (292x248 aperture)
    FxBandData bands;                            // the lanes of a splitter

    FxEditorModel() { setType (synthyboy::kFxTypeChorus, true); }

    void setCanvas (int w) noexcept { w_ = w; layout(); }

    // ---- fixed 1280x628 geometry -----------------------------------------------------------------------------------------------------------------------------------------------------------------------------
    ui::Rect editorRect() const noexcept { return { kMargin, kEditorY, std::max (100, w_ - 2 * kMargin), 452 }; }
    ui::Rect panelHeaderRect() const noexcept { const auto ed = editorRect(); return { ed.x, ed.y, ed.w, kHeaderH }; }
    ui::Rect displayRect() const noexcept { return displayRect_; }
    static constexpr int kGridCols = 5, kGridRowPitch = 210;
    /** The page has controls in the first grid row only: the skin then shows that row in the middle of the panel (half a row pitch lower; `fx_dial_pill.one_row_y`). */
    bool oneRow() const noexcept
    {
        if (nativeLayout() != 1)
            return false;
        bool first = false;
        for (int s = 0; s < nativeui::kFxSlotCount; ++s)
            if (slotControl (s) >= 0)
            {
                if (s >= kGridCols)
                    return false;
                first = true;
            }
        return first;
    }
    ui::Rect slotRect (int slot) const noexcept
    {
        return slot >= 0 && slot < nativeui::kFxSlotCount
            ? ui::Rect { 552 + (slot % kGridCols) * 142, kTabY + 240 + (slot / kGridCols) * kGridRowPitch + (oneRow() ? kGridRowPitch / 2 : 0), 136, 168 }
            : ui::Rect {};
    }
    static constexpr ui::Rect bandLaneRect (int lane) noexcept
    {
        return lane >= 0 && lane < FxBandData::kMaxBands
            ? ui::Rect { 16, kTabY + 232 + lane * 70, 1248, 64 }
            : ui::Rect {};
    }

    /** Calls `visit` with the rectangle of every native control of the panel (displayRect stays open). */
    template <typename Visit>
    void visitNativeControls (Visit&& visit) const
    {
        if (nativeLayout() == 0)
            return;
        visit (panelHeaderRect());   // the native choice dropdowns are also in the header
        if (hasBands())
        {
            for (int l = 0; l < bands.numBands; ++l)
                visit (bandLaneRect (l));
        }
        for (int s = 0; s < nativeui::kFxSlotCount; ++s)
            if (slotControl (s) >= 0)
                visit (slotRect (s));
    }
    bool isNativeControl (int x, int y) const noexcept
    {
        bool found = false;
        visitNativeControls ([&] (ui::Rect area) { found = found || area.contains (x, y); });
        return found;
    }

    /** The native layout of the page: 0 = Empty, 1 = EffectPanel, 2 = SplitterLanes. */
    int nativeLayout() const noexcept
    {
        if (! resolved_ || kind_ <= 0)
            return 0;
        return hasBands() ? 2 : 1;
    }

    /** The kind of native cell a control in Slot[0..9] or Choice[0..3] is (nativeui::kFxHidden: none now). */
    int nativeKindOf (int control) const noexcept
    {
        if (! isLive (control) || nativeLayout() == 0)
            return nativeui::kFxHidden;
        if (control == kSel)
            return nativeui::kFxDial;
        const auto& pi = *infoOf (control);
        switch (baseKind (control))
        {
            case Kind::Dial: return pi.min < 0.0f && pi.max > 0.0f ? nativeui::kFxBipolar : nativeui::kFxDial;
            case Kind::Toggle: return nativeui::kFxToggle;
            default: return nativeui::fxDomainKind (pi, styleModel_);
        }
    }

    /** Live control in panel Choice slot `index` (0..3); returns kSel for Compressor @band, or -1 if hidden. */
    int choiceControl (int index) const noexcept
    {
        if (index < 0 || index >= nativeui::kFxChoices || page_ < 0 || page_ >= ui::fxl::kMaxPanels)
            return -1;
        for (int a = 0; a < ui::fxl::kAlts; ++a)
        {
            const int p = panelChoice_[page_][index][a];
            if (p >= 0 && isLive (p))
                return p;
        }
        return -1;
    }

    /** Live control in panel Control Grid slot `slot` (0..9); returns -1 if hidden. */
    int slotControl (int slot) const noexcept
    {
        if (slot < 0 || slot >= nativeui::kFxSlotCount || page_ < 0 || page_ >= ui::fxl::kMaxPanels)
            return -1;
        for (int a = 0; a < ui::fxl::kAlts; ++a)
        {
            const int p = panelSlot_[page_][slot][a];
            if (p >= 0 && isLive (p))
                return p;
        }
        return -1;
    }

    // ---- the effect on the page ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
    /** How a parameter is shown by its values alone. */
    enum class Kind : uint8_t { Dial, Choice, Toggle, Number };

    int currentType() const noexcept { return kind_; }
    int numParams() const noexcept { return numParams_; }
    int numRows() const noexcept { return numVis_; }
    int numPages() const noexcept { return std::clamp (lay_->numPanels, 1, ui::fxl::kMaxPanels); }
    int pageIndex() const noexcept { return page_; }
    const char* pageName (int p) const noexcept { return p >= 0 && p < numPages() && lay_->panel[p].name != nullptr ? lay_->panel[p].name : ""; }
    int firstRowOfPage() const noexcept { return panelStart_[page_]; }
    int rowsOnPage() const noexcept { return panelStart_[page_ + 1] - panelStart_[page_]; }
    bool hasDisplay() const noexcept { return ! hasBands() && display.kind != ui::FxDisplay::Kind::None; }
    bool hasBands() const noexcept { return kind_ >= ui::fxl::kKindSplitterLh; }
    void setPath (const char* path) { ui::setText (path_, sizeof path_, path != nullptr ? path : ""); }
    const char* path() const noexcept { return path_; }
    const char* title() const noexcept { return name_; }
    bool removable() const noexcept { return removable_; }

    const synthyboy::ParamInfo* infoOf (int p) const noexcept { return p >= 0 && p < kMaxParams ? ctl_[p].info : nullptr; }
    int controlOfKey (const char* key) const noexcept
    {
        for (int p = 0; p < kMaxParams; ++p)
            if (ctl_[p].info != nullptr && std::strcmp (ctl_[p].info->key, key) == 0)
                return p;
        return -1;
    }
    void nameOf (int p, char* out, size_t cap) const
    {
        if (p == kSel)
        {
            std::snprintf (out, cap, "%s", "BAND");
            return;
        }
        if (infoOf (p) == nullptr)
        {
            std::snprintf (out, cap, "%s", "");
            return;
        }
        ui::fxl::controlName (*ctl_[p].alt, *ctl_[p].info, lay_->name, out, cap);
    }
    bool isLive (int p) const noexcept { return p >= 0 && p <= kSel && (p == kSel ? ctl_[p].alt != nullptr : ctl_[p].info != nullptr) && ctl_[p].live; }
    int controlInCell (int row, int col) const noexcept { return row >= 0 && row < numVis_ && col >= 0 && col < 4 ? shown_[vis_[row]][col] : -1; }
    /** The live control in a cell: the members of the Q group of the row. */
    int memberControl (int row, int col) const noexcept { const int p = controlInCell (row, col); return p >= 0 && p < kMaxParams && ctl_[p].live ? p : -1; }
    bool nativeBandShown() const noexcept { return hasBandSel_ && bandsMode_ != 3 && page_ == 0; }
    /** The disabled bands of the selector as the native header publishes them: 4 (high) in Low band mode, 1 (low) in High band mode, else 0. */
    int bandDisabledMask() const noexcept { return (bandsMode_ == 2 ? 1 : 0) | (bandsMode_ == 1 ? 4 : 0); }
    int effectiveBand() const noexcept { return effBand_; }
    void setBand (int sel)
    {
        sel = std::clamp (sel, 0, 2);
        if (sel == bandSel_ && flowed_)
            return;
        bandSel_ = sel;
        if (hasBandSel_ && flowed_)
            recomputeLive();
    }
    const char* rowTitle (int row) const noexcept { return row >= 0 && row < numVis_ ? lay_->row[vis_[row]].title : ""; }
    int rowOfControl (int p) const noexcept
    {
        for (int v = 0; v < numVis_; ++v)
            for (int c = 0; c < 4; ++c)
                if (shown_[vis_[v]][c] == p)
                    return v;
        return -1;
    }
    bool isChoice (int p) const noexcept
    {
        const synthyboy::ParamInfo* pi = infoOf (p);
        return pi != nullptr && pi->numChoices > 0 && pi->choices != nullptr;
    }
    /** The kind a parameter is shown as by its values alone: a knob, a number (whole numbers), an on / off toggle, a dropdown for the other choices. */
    Kind baseKind (int p) const noexcept
    {
        const synthyboy::ParamInfo* pi = infoOf (p);
        if (pi == nullptr)
            return Kind::Dial;
        if (pi->numChoices <= 0 || pi->choices == nullptr)
            return pi->interval == 1.0f && pi->max - pi->min <= 100.0f ? Kind::Number : Kind::Dial;
        if (pi->numChoices == 2 && std::strcmp (pi->choices[0], "Off") == 0 && std::strcmp (pi->choices[1], "On") == 0)
            return Kind::Toggle;
        return Kind::Choice;
    }

    /** Disables the editing of the effect's parameters while POWER and panel navigation stay (the module is off). */
    void setModuleEnabled (bool on)
    {
        const bool changed = on != moduleEnabled_;
        moduleEnabled_ = on;
        if (changed)
            layout();
    }

    /** The effect on the page: `kind` is a type of the pool (1 .. 13) or a splitter (ui::fxl::kKindSplitter*), `removable` a slot of the pool. */
    void setType (int kind, bool removable)
    {
        kind = std::clamp (kind, 0, ui::fxl::kNumKinds - 1);
        const bool changed = kind != kind_ || ! resolved_;
        if (! changed && removable == removable_)
            return;
        removable_ = removable;
        if (! changed)
            return;
        kind_ = kind;
        resolved_ = true;
        lay_ = &ui::fxl::layoutOf (kind);
        display.setKindFromType (kind);
        ui::setText (name_, sizeof name_, lay_->name);
        resolve();
        page_ = 0;
        activeTable_ = -1;
        reflow();
        setActiveRow (0);
    }

    /** The state of the effect: `valueOf (key)` is the plain value of the engine key of the open effect (the keys the conditions of the table name). Returns true when something changed on the page. */
    template <class ValueOf>
    bool setState (ValueOf&& valueOf)
    {
        styleModel_ = kind_ == synthyboy::kFxTypeFilter ? static_cast<int> (std::lround (valueOf ("fxfilter.model"))) : 0;
        for (int p = 0; p <= kSel; ++p)   // the values the conditions name, kept for the next change of the BAND selector
        {
            const ui::fxl::Live& lv = ctl_[p].alt != nullptr ? ctl_[p].alt->live : ui::fxl::Live {};
            snap_[p][0] = lv.key != nullptr && ! ui::fxl::isView (lv.key) ? static_cast<float> (valueOf (lv.key)) : 0.0f;
            snap_[p][1] = lv.key2 != nullptr && ! ui::fxl::isView (lv.key2) ? static_cast<float> (valueOf (lv.key2)) : 0.0f;
        }
        bandsMode_ = hasBandSel_ ? static_cast<int> (std::lround (valueOf ("compressor.bands"))) : 0;
        return recomputeLive();
    }

    int activeRow() const noexcept
    {
        for (int v = 0; v < numVis_; ++v)
            if (vis_[v] == activeTable_)
                return v;
        return 0;
    }
    void setActiveRow (int r)
    {
        if (numVis_ <= 0)
        {
            activeTable_ = -1;
            return;
        }
        r = std::clamp (r, 0, numVis_ - 1);
        activeTable_ = vis_[r];
        if (r < firstRowOfPage() || r >= firstRowOfPage() + rowsOnPage())
        {
            for (int panel = 0; panel < numPages(); ++panel)
                if (r >= panelStart_[panel] && r < panelStart_[panel + 1])
                    page_ = panel;
            applyPage();
        }
    }
    void setPage (int p)
    {
        page_ = std::clamp (p, 0, numPages() - 1);
        applyPage();
        setActiveRow (firstRowOfPage());
    }

private:
    struct Ctl
    {
        const synthyboy::ParamInfo* info = nullptr;
        const ui::fxl::Alt* alt = nullptr;
        bool live = true;
        Kind kind = Kind::Dial;
    };

    int registerAlt (const synthyboy::FxTypeDescriptor& desc, int& nextExtra, const ui::fxl::Alt& alt) noexcept
    {
        if (alt.key == nullptr)
            return -1;
        if (ui::fxl::isView (alt.key))
        {
            ctl_[kSel].alt = &alt;
            hasBandSel_ = true;
            return kSel;
        }
        const synthyboy::ParamInfo* pi = synthyboy::findParamByKey (alt.key);
        if (pi == nullptr)
            return -1;
        const int tableIdx = static_cast<int> (pi - synthyboy::paramTable());
        int p = -1;
        for (int q = 0; q < desc.count; ++q)
            if (desc.source[q] == tableIdx)
                p = q;
        if (p < 0)
        {
            for (int q = desc.count; q < nextExtra && q < kMaxParams; ++q)
                if (ctl_[q].info == pi)
                    p = q;
            if (p < 0)
                p = nextExtra++;
        }
        if (p >= kMaxParams)
            return -1;
        if (ctl_[p].info == nullptr)
        {
            ctl_[p].info = pi;
            ctl_[p].alt = &alt;
            numParams_ = std::max (numParams_, p + 1);
        }
        else if (ctl_[p].alt == nullptr || (ctl_[p].alt->name == nullptr && alt.name != nullptr))
        {
            ctl_[p].alt = &alt;
        }
        return p;
    }

    /** Resolve all panel Choices, panel Slots, and Q-Link rows for this effect kind. */
    void resolve()
    {
        for (Ctl& c : ctl_)
            c = Ctl {};
        bandSel_ = 1;
        for (auto& r : cellCtl_)
            for (auto& c : r)
                for (int& a : c)
                    a = -1;
        for (auto& pan : panelChoice_)
            for (auto& c : pan)
                for (int& a : c)
                    a = -1;
        for (auto& pan : panelSlot_)
            for (auto& s : pan)
                for (int& a : s)
                    a = -1;
        hasBandSel_ = false;
        const synthyboy::FxTypeDescriptor& desc = synthyboy::fxTypeDescriptor (kind_ < synthyboy::kNumFxInstanceTypes ? kind_ : 0);
        int nextExtra = desc.count;
        numParams_ = 0;

        for (int pan = 0; pan < lay_->numPanels && pan < ui::fxl::kMaxPanels; ++pan)
        {
            for (int c = 0; c < ui::fxl::kPanelChoices; ++c)
                for (int a = 0; a < ui::fxl::kAlts; ++a)
                    panelChoice_[pan][c][a] = registerAlt (desc, nextExtra, lay_->panel[pan].choice[c].alt[a]);
            for (int s = 0; s < ui::fxl::kPanelSlots; ++s)
                for (int a = 0; a < ui::fxl::kAlts; ++a)
                    panelSlot_[pan][s][a] = registerAlt (desc, nextExtra, lay_->panel[pan].slot[s].alt[a]);
        }
        for (int r = 0; r < lay_->numRows; ++r)
            for (int c = 0; c < 4; ++c)
                for (int a = 0; a < ui::fxl::kAlts; ++a)
                    cellCtl_[r][c][a] = registerAlt (desc, nextExtra, lay_->row[r].cell[c].alt[a]);

        for (int p = 0; p < kMaxParams; ++p)
            ctl_[p].kind = baseKind (p);
        flowed_ = false;
    }

    /** The live state of every control from the values of the last `setState` and the BAND selector; reflows when something changed. */
    bool recomputeLive()
    {
        bool changed = ! flowed_;
        // the effective band: the selection as the mode of the bands allows it (Low band: low + mid; High band: mid + high; Single band: mid only)
        const int eff = bandsMode_ == 3 ? 1 : (bandsMode_ == 1 && bandSel_ == 2 ? 1 : (bandsMode_ == 2 && bandSel_ == 0 ? 1 : bandSel_));
        changed = changed || eff != effBand_;
        effBand_ = eff;
        for (int p = 0; p <= kSel; ++p)
        {
            if (p < kMaxParams ? ctl_[p].info == nullptr : ctl_[p].alt == nullptr)
                continue;
            const ui::fxl::Live& lv = ctl_[p].alt->live;
            auto value = [&] (const char* key, int which) { return ui::fxl::isView (key) ? static_cast<float> (effBand_) : snap_[p][which]; };
            const bool live = lv.always() || (ui::fxl::Live::in (lv.modes, value (lv.key, 0)) && (lv.key2 == nullptr || ui::fxl::Live::in (lv.modes2, value (lv.key2, 1))));
            changed = changed || live != ctl_[p].live;
            ctl_[p].live = live;
        }
        if (changed)
            reflow();
        return changed;
    }

    /** Reflow Q-Link rows with live controls, then place the fixed display aperture. */
    void reflow()
    {
        numVis_ = 0;
        for (auto& r : shown_)
            for (int& c : r)
                c = -1;
        const auto panels = ui::fxl::panelsOf (kind_);
        for (int panel = 0; panel < panels.count; ++panel)
        {
            panelStart_[panel] = numVis_;
            for (int r = 0; r < lay_->numRows; ++r)
            {
                if (panels.rows[r] != panel)
                    continue;
                int n = 0;
                for (int c = 0; c < 4; ++c)
                    for (int a = 0; a < ui::fxl::kAlts; ++a)
                    {
                        const int p = cellCtl_[r][c][a];
                        if (p >= 0 && ctl_[p].live)
                        {
                            shown_[r][n] = p;
                            ++n;
                            break;
                        }
                    }
                if (n == 0)
                    continue;
                vis_[numVis_++] = r;
            }
        }
        panelStart_[panels.count] = numVis_;
        flowed_ = true;
        page_ = std::clamp (page_, 0, numPages() - 1);
        const int act = activeRow();
        const bool known = numVis_ > 0 && vis_[act] == activeTable_;
        if (! known)
            activeTable_ = numVis_ > 0 ? vis_[std::min (std::max (0, firstRowOfPage()), numVis_ - 1)] : -1;
        applyPage();
    }

    void applyPage()
    {
        page_ = std::clamp (page_, 0, numPages() - 1);
        const int act = activeRow();
        if (numVis_ > 0 && (act < firstRowOfPage() || act >= firstRowOfPage() + rowsOnPage()))
            activeTable_ = vis_[std::min (firstRowOfPage(), numVis_ - 1)];
        layout();
    }

    void layout()
    {
        // The display window (tab coordinates; components/sizes.json fx_panel.display_rect): 340 px high, so that the strip under it (fx_panel.cpu_pill_rect, 4 px below) stays free of the plugin's plane
        // for the skin's CPU LIMIT pill Image (the plane lies over the skin picture where it draws).
        displayRect_ = hasDisplay() ? ui::Rect { 16, 340, 530, 340 } : ui::Rect {};
        display.place (displayRect_);
    }

    int w_ = 1280;
    int kind_ = -1;
    const ui::fxl::Layout* lay_ = &ui::fxl::layoutOf (0);
    bool resolved_ = false, flowed_ = false;
    int numParams_ = 0;
    Ctl ctl_[kMaxParams + 1];   // the parameters' controls, then the selector (kSel)
    int cellCtl_[kMaxRows][4][ui::fxl::kAlts] = {};
    int panelChoice_[ui::fxl::kMaxPanels][ui::fxl::kPanelChoices][ui::fxl::kAlts] = {};
    int panelSlot_[ui::fxl::kMaxPanels][ui::fxl::kPanelSlots][ui::fxl::kAlts] = {};
    float snap_[kMaxParams + 1][2] = {};   // the values the conditions of the controls name, as of the last `setState`
    bool hasBandSel_ = false;
    int bandSel_ = 1, effBand_ = 1, bandsMode_ = 0;
    int shown_[kMaxRows][4] = {};
    int vis_[kMaxRows] = {};
    int numVis_ = 0;
    int panelStart_[4] = {};
    int activeTable_ = -1, page_ = 0;
    bool removable_ = false, moduleEnabled_ = true;
    char name_[24] = {}, path_[72] = {};
    ui::Rect displayRect_;
    int styleModel_ = 0;
};

}} // namespace synthyboy_mpc::overlay
