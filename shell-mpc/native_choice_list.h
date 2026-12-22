// SynthyBoy - MPC unified native choice list (`ChoiceList`): the ONE list driver for slot-opened choice lists, Play lists, and screen-owned browser/modulation lists (the list panel `nativeListPanel`).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Skin: every choice opener definition holds a transparent Button (handle ListOpen, id 1 of 2) (a tap writes the opener handle; the plugin opens the list panel of the page); each instance maps ListOpen to
// "ResetOnGestureEnd/Parameter <slotParameter(slot)>", where slot is the index of the instance's Data handle in kSlotTable (choice_list_slots.h). scripts/validate_synthyboy_skin.py checks that pairing.
// Screen-owned lists (Play via kPlayList, Osc browsers / +ADD, Env / Filter / Macro / Mod target & source pickers) open the same list panel (`nativeListPanel`) and publish into the
// same 10-row cell bank (nativeui::modboard layout 2 + nativeui::liststate + nativeui::nativetext::ListText) through ChoiceList.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

#include "native_text.h"

namespace synthyboy_mpc::nativeui
{
struct FxCell;
namespace liststate
{
struct State;
void copyRowName (char* out, size_t cap, const char* text) noexcept;
}
}

namespace synthyboy_mpc::nativeui::choicelist
{
/** The opener slots of the plugin's choice lists: the first block, the tail block (after liststate) and the late block (so no earlier handle ever moves). The handle each slot opens
    the list of is the table `kSlotTable` of shell-mpc/choice_list_slots.h (it names parameters, which needs the host parameter layout). */
constexpr int kFirstBlockSlots = 93;
constexpr int kTailBlockSlots = 19;
constexpr int kLateBlockSlots = 5;
constexpr int kSetupBlockSlots = 8;
constexpr int kFilterCurveBlockSlots = 6;
constexpr int kSlots = kFirstBlockSlots + kTailBlockSlots + kLateBlockSlots + kSetupBlockSlots + kFilterCurveBlockSlots;

/** The host delivers one tap as two press events 30..140 ms apart with no release between (Key 61 measurement, textentry::kDebounceMs): the same opener inside this window is one request. */
constexpr double kDebounceMs = 250.0;
/** The rows of a page: ten on a flat list or Level 1, nine below the back arrow row 0 on a deeper level (modboard::rowsPerPage). */
constexpr int kRows = modboard::kListRows;
/** ADD TARGET holds the modulation matrix's destinations, grouped in the drawer. */
constexpr int kMaxItems = 1536;
/** A name as long as a row of the list page the host reads (nativetext::ListPage), terminator included. */
constexpr int kNameLen = nativetext::kRowLen;
/** Bounds for optional two-level grouping on a choice list (flat lists have rootCount == 0). */
constexpr int kMaxGroups = 36;
constexpr int kMaxGroupEntries = 32;
constexpr int kMaxRootRows = 36;
constexpr int kMaxOpenerIds = 256;

/** Verbatim copies of the skin's replacementStrings for the Mod navigation handles kModNavigation + mod::SourceGroup / DestinationGroup (checked by scripts/validate_synthyboy_skin.py). */
inline constexpr const char* kModSourceGroupNames[] = { "ALL SOURCES", "ENVELOPES", "LFOS", "MACROS", "PLAYER", "SOUND" };
inline constexpr const char* kModDestinationGroupNames[] = { "ALL MODULES", "OSC A", "OSC B", "OSC C", "OSC D / NOISE", "FILTER 1", "FILTER 2", "ENVELOPES", "LFOS", "FX", "MASTER", "EXTERNAL MPC" };

/** The ONE native list driver of the plugin: debounced opener port (slot indices and Play radio codes), owned or borrowed list rows, flat 10-row / deeper 9-row paging,
    cell-bank & state-flag publication, and cell gesture consumption. */
class ChoiceList
{
public:
    /** Stepped codes of the Play page's shared "Play List" radio opener (`nativeui::kPlayList`): the code is the radio `buttonId` of the opener in skin/defs_play.json, `numButtonsInGroup` is kLastPlayCode + 1 (the rows of `selector.skin_list_cells`, components/sizes.json). */
    enum PlayCode
    {
        PlayNone = 0,
        PlaySource = 1,
        PlayLfoChoose = 2,
        PlayNoiseSound = 3,
        PlayLfoShape = 4,
        PlayLfoStandard = 5,
        PlayOscSelect = 6,
        PlayEnvSelect = 7,
        PlayOscRoute = 8,
        PlayLfoStyle = 9,
        PlayLfoSync = 10,
        PlayLfoRetrig = 11,
        kLastPlayCode = PlayLfoRetrig
    };
    static constexpr int kLfoChooseRows = 14, kLfoStandardRows = 10, kOscSelectRows = 5, kEnvSelectRows = 6;

    static int playCodeOfValue (float value) noexcept
    {
        if (! (value > 0.0f) || value > 1.0f)
            return PlayNone;
        return std::clamp (static_cast<int> (std::lround (value * static_cast<float> (kLastPlayCode))), 0, static_cast<int> (kLastPlayCode));
    }
    static const char* playTitle (int code) noexcept
    {
        switch (code)
        {
            case PlaySource: return "SOURCE";
            case PlayLfoChoose: case PlayLfoStandard: return "SELECT LFO";
            case PlayNoiseSound: return "NOISE SOUND";
            case PlayLfoShape: return "LFO SHAPE";
            case PlayOscSelect: return "OSCILLATOR";
            case PlayEnvSelect: return "ENVELOPE";
            case PlayOscRoute: return "ROUTE";
            case PlayLfoStyle: return "LFO STYLE";
            case PlayLfoSync: return "LFO SYNC";
            case PlayLfoRetrig: return "LFO RETRIG";
            default: return "";
        }
    }
    static const char* const* playLfoNames() noexcept
    {
        static const char* const names[kLfoChooseRows] = { "LFO 1", "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6", "LFO 7", "LFO 8", "LFO 9", "LFO 10", "RND 1", "RND 2", "RND 3", "RND 4" };
        return names;
    }
    static const char* const* playOscSelectNames() noexcept
    {
        static const char* const names[kOscSelectRows] = { "Oscillator A", "Oscillator B", "Oscillator C", "Oscillator D", "Noise" };
        return names;
    }
    static const char* const* playEnvSelectNames() noexcept
    {
        static const char* const names[kEnvSelectRows] = { "Env 1", "Env 2", "Env 3", "Env 4", "Env 5", "Env 6" };
        return names;
    }

    /** Borrowed descriptor of one active list level (used by screen-owned lists: Osc, Play, Mod, Env, Filter, Macros). */
    struct Data
    {
        const char* header = nullptr;
        const char* fallbackTitle = "";
        const char* const* items = nullptr;
        int count = 0;
        int current = -1;
        bool headerBack = false;
        bool allRowsOpenLevel = false;
        const uint8_t* rowOpensLevel = nullptr;
        bool markOpenRows = false;
        bool hasCurrent = true;
    };

    /** Fixed-capacity owned item and optional two-level group table (used by slot-opened choice lists, allocated lazily on heap). */
    struct Items
    {
        struct Group
        {
            char name[kNameLen] {};
            int entries[kMaxGroupEntries] {};
            int count = 0;
            int first = -1;
            int entry (int row) const noexcept { return first >= 0 ? first + row : entries[row]; }
        };
        struct RootRow
        {
            int item = -1;
            int group = -1;
        };

        char title[kNameLen] {};
        char names[kMaxItems][kNameLen] {};
        float values[kMaxItems] {};
        int count = 0;
        Group groups[kMaxGroups] {};
        int groupCount = 0;
        RootRow root[kMaxRootRows] {};
        int rootCount = 0;
        bool hasCurrent = true;
        uint64_t binding = 0;

        void clear() noexcept
        {
            hasCurrent = true;
            binding = 0;
            count = 0;
            title[0] = '\0';
            groupCount = 0;
            rootCount = 0;
        }
        void setTitle (const char* text) noexcept { putElided (title, sizeof title, text != nullptr ? text : "", true); }   // a long title keeps its end
        bool add (const char* name, float value) noexcept
        {
            if (count >= kMaxItems)
                return false;
            std::snprintf (names[count], sizeof names[count], "%s", name != nullptr ? name : "");
            values[count] = value;
            ++count;
            return true;
        }
        bool addRootItem (int itemIndex) noexcept
        {
            if (rootCount >= kMaxRootRows || itemIndex < 0 || itemIndex >= count)
                return false;
            root[rootCount++] = { itemIndex, -1 };
            return true;
        }
        bool addGroup (const char* name, const int* entries, int entryCount) noexcept
        {
            if (groupCount >= kMaxGroups || rootCount >= kMaxRootRows || entries == nullptr || entryCount <= 0 || entryCount > kMaxGroupEntries)
                return false;
            auto& g = groups[groupCount];
            std::snprintf (g.name, sizeof g.name, "%s", name != nullptr ? name : "");
            g.count = 0;
            g.first = -1;
            for (int i = 0; i < entryCount; ++i)
            {
                const int idx = entries[i];
                if (idx < 0 || idx >= count)
                    return false;
                g.entries[g.count++] = idx;
            }
            root[rootCount++] = { -1, groupCount };
            ++groupCount;
            return true;
        }
        bool addGroupRange (const char* name, int first, int end) noexcept
        {
            if (groupCount >= kMaxGroups || rootCount >= kMaxRootRows || first < 0 || first >= end || end > count)
                return false;
            auto& g = groups[groupCount];
            std::snprintf (g.name, sizeof g.name, "%s", name);
            g.first = first;
            g.count = end - first;
            root[rootCount++] = { -1, groupCount++ };
            return true;
        }
        uint32_t signature() const noexcept
        {
            uint32_t h = 2166136261u;
            auto mix = [&h] (const char* text) { for (const char* c = text; *c != '\0'; ++c) h = (h ^ static_cast<unsigned char> (*c)) * 16777619u; h = (h ^ 0xffu) * 16777619u; };
            mix (title);
            h = (h ^ static_cast<uint32_t> (binding >> 32)) * 16777619u;
            h = (h ^ static_cast<uint32_t> (binding)) * 16777619u;
            for (int i = 0; i < count; ++i)
            {
                mix (names[i]);
                uint32_t bits = 0;
                static_assert (sizeof bits == sizeof values[i]);
                std::memcpy (&bits, &values[i], sizeof bits);
                h = (h ^ bits) * 16777619u;
            }
            h = (h ^ static_cast<uint32_t> (rootCount)) * 16777619u;
            h = (h ^ static_cast<uint32_t> (groupCount)) * 16777619u;
            for (int r = 0; r < rootCount; ++r)
            {
                h = (h ^ static_cast<uint32_t> (root[r].item + 2)) * 16777619u;
                h = (h ^ static_cast<uint32_t> (root[r].group + 2)) * 16777619u;
            }
            for (int g = 0; g < groupCount; ++g)
            {
                mix (groups[g].name);
                h = (h ^ static_cast<uint32_t> (groups[g].count)) * 16777619u;
                for (int e = 0; e < groups[g].count; ++e)
                    h = (h ^ static_cast<uint32_t> (groups[g].entry (e))) * 16777619u;
            }
            return (h ^ static_cast<uint32_t> (count)) * 16777619u;
        }
    };

    static_assert (kSlots <= kMaxOpenerIds && kLastPlayCode + 1 <= kMaxOpenerIds, "opener debounce table covers both slot indices and Play codes");

    ChoiceList() noexcept { lastOpenerMs_.fill (-1.0); }

    // ---- Debounced opener queue (host parameter thread -> display / overlay thread; never the audio thread)
    void post (int id, double nowMs, int minId = 0, int limit = kSlots, unsigned context = 0) noexcept
    {
        if (id < minId || id >= limit || id < 0 || id >= kMaxOpenerIds)
            return;
        std::lock_guard<std::mutex> g (openerMutex_);
        const double last = lastOpenerMs_[static_cast<size_t> (id)];
        if (last >= 0.0 && nowMs >= last && nowMs - last < kDebounceMs)
            return;
        lastOpenerMs_[static_cast<size_t> (id)] = nowMs;
        pendingOpener_ = id;
        pendingContext_ = context;
    }
    void post (int id, int minId = 0, int limit = kSlots, unsigned context = 0) noexcept
    {
        post (id, nowSteadyMs(), minId, limit, context);
    }
    void postPlay (int code, double nowMs) noexcept { post (code, nowMs, 1, kLastPlayCode + 1); }
    void postPlay (int code) noexcept { postPlay (code, nowSteadyMs()); }
    int take (int empty = -1, unsigned* context = nullptr) noexcept
    {
        std::lock_guard<std::mutex> g (openerMutex_);
        const int id = pendingOpener_;
        if (context != nullptr)
            *context = pendingContext_;
        pendingOpener_ = -1;
        pendingContext_ = 0;
        return id >= 0 ? id : empty;
    }
    void clear() noexcept
    {
        std::lock_guard<std::mutex> g (openerMutex_);
        pendingOpener_ = -1;
        pendingContext_ = 0;
    }

    // ---- Owned-items session (slot-opened choice lists)
    Items& items()
    {
        if (! items_)
            items_ = std::make_unique<Items>();
        return *items_;
    }
    const Items& items() const noexcept
    {
        static const Items empty {};
        return items_ ? *items_ : empty;
    }

    /** The window after a list opens in which its cell gestures are ignored: the host sends one tap as two press events 30..140 ms apart (kDebounceMs); the first opens the list, the second
        lands on what the list now covers (a row, the scrim, BACK). A host test that taps right after an opening sets it to 0. */
    static double& openGuardMs() noexcept
    {
        static double ms = kDebounceMs;
        return ms;
    }

    bool open (int slot, int current, double nowMs = -1.0) noexcept
    {
        openedAtMs_ = nowMs >= 0.0 ? nowMs : nowSteadyMs();
        const auto& it = items();
        open_ = slot >= 0 && slot < kSlots && it.count > 0;
        slot_ = open_ ? slot : -1;
        openGroup_ = -1;
        first_ = 0;
        markCurrent_ = it.hasCurrent;
        current_ = open_ && markCurrent_ && current >= 0 && current < it.count ? current : -1;
        if (open_)
        {
            if (it.rootCount == 0)
                first_ = current > 0 && current < it.count ? current - current % kRows : 0;
            else
                locateCurrent (current);
        }
        signature_ = open_ ? it.signature() : 0;
        published_ = false;
        return open_;
    }
    void close() noexcept
    {
        open_ = false;
        slot_ = -1;
        openGroup_ = -1;
        first_ = 0;
        current_ = -1;
        markCurrent_ = true;
    }
    bool isOpen() const noexcept { return open_; }
    int slot() const noexcept { return slot_; }
    int current() const noexcept { return open_ ? current_ : -1; }
    const char* title() const noexcept
    {
        const auto& it = items();
        if (open_ && openGroup_ >= 0 && openGroup_ < it.groupCount)
            return it.groups[openGroup_].name;
        return it.title;
    }
    int first() const noexcept { return first_; }
    int perPage() const noexcept { return modboard::rowsPerPage (deeperLevel()); }
    int rowsOnPage() const noexcept { return open_ ? std::clamp (levelCount() - first_, 0, perPage()) : 0; }
    const char* rowName (int row) const noexcept
    {
        if (! open_ || row < 0 || row >= rowsOnPage())
            return "";
        return sessionItemName (first_ + row);
    }
    uint32_t signature() const noexcept { return signature_; }
    int lastFirst() const noexcept
    {
        const int n = levelCount();
        return n > 0 ? ((n - 1) / perPage()) * perPage() : 0;
    }
    bool deeperLevel() const noexcept { return open_ && openGroup_ >= 0; }
    bool rowOpensLevel (int row) const noexcept
    {
        if (! open_ || items().rootCount == 0 || openGroup_ >= 0 || row < 0 || row >= rowsOnPage())
            return false;
        return items().root[first_ + row].group >= 0;
    }
    bool rowIsCurrent (int row) const noexcept
    {
        if (! open_ || current_ < 0 || row < 0 || row >= rowsOnPage())
            return false;
        return sessionItemCurrent (first_ + row);
    }
    bool hasPrevious() const noexcept { return open_ && first_ > 0; }
    bool hasNext() const noexcept { return open_ && first_ + perPage() < levelCount(); }
    bool previous() noexcept { return page (-perPage()); }
    bool next() noexcept { return page (perPage()); }
    bool up() noexcept
    {
        const auto& it = items();
        if (! open_ || openGroup_ < 0)
            return false;
        int rootRow = 0;
        for (int r = 0; r < it.rootCount; ++r)
        {
            if (it.root[r].group == openGroup_)
            {
                rootRow = r;
                break;
            }
        }
        openGroup_ = -1;
        first_ = rootRow - rootRow % perPage();
        return true;
    }
    bool choose (int row, float& value) noexcept
    {
        const auto& it = items();
        if (! open_ || row < 0 || row >= rowsOnPage())
            return false;
        const int idx = first_ + row;
        if (it.rootCount == 0)
        {
            value = it.values[idx];
            if (markCurrent_)
                current_ = idx;
            return true;
        }
        if (openGroup_ >= 0 && openGroup_ < it.groupCount)
        {
            const int entry = it.groups[openGroup_].entry (idx);
            value = it.values[entry];
            if (markCurrent_)
                current_ = entry;
            return true;
        }
        const auto& rr = it.root[idx];
        if (rr.group >= 0)
        {
            openGroup_ = rr.group;
            first_ = 0;
            return false;
        }
        value = it.values[rr.item];
        if (markCurrent_)
            current_ = rr.item;
        return true;
    }

    // ---- Shared paging & unified cell-bank publication / gesture consumption (screen-owned Data lists & slot-opened Sessions)
    void restart() noexcept { first_ = 0; }
    void showRow (int row) noexcept { first_ = row > 0 ? row : 0; }

    template <class Inst, class Row, class Back, class Groups, class Cell = nativeui::FxCell, class State = nativeui::liststate::State>
    bool publish (Inst& inst, const Data& data, Row&& onRow, Back&& onBack, Groups&& onGroups)
    {
        namespace nb = nativeui::modboard;
        if (! dataLive_)
        {
            dataLive_ = true;
            openedAtMs_ = nowSteadyMs();
        }
        std::array<Cell, nb::kHandles> fields {};
        const int per = nb::rowsPerPage (data.headerBack);
        const int firstRow = nb::firstItemRow (data.headerBack);
        const int last = std::max (0, ((data.count - 1) / per) * per);
        writeCells<Cell, State> (
            data.header != nullptr ? data.header : data.fallbackTitle,
            data.count,
            data.headerBack,
            [&] (int item) { return data.items != nullptr ? data.items[item] : nullptr; },
            [&] (int item) { return data.rowOpensLevel != nullptr ? data.rowOpensLevel[item] != 0 : data.allRowsOpenLevel; },
            [&] (int item, bool opens) { return data.hasCurrent && (data.markOpenRows || ! opens) && item == data.current; },
            fields,
            [&] (const nativeui::nativetext::ListPage* p) { inst.setNativeListText (p); },
            [&] (const State& s) { inst.setNativeListState (s); },
            [&] (int gate, const Cell* f) { inst.setNativeModBoard (gate, f); });

        for (int field = nb::ListRow; field < nb::ListGate; ++field)
        {
            float value = 0.0f;
            if (! inst.takeNativeModBoard (field, fields[field], value) || value < 0.5f)
                continue;
            if (nowSteadyMs() - openedAtMs_ < openGuardMs())
                return false;   // the second press event of the tap that opened the list
            serial_ = (serial_ + 1) % 8000;
            if (field < nb::ListBack)
                onRow (first_ + field - nb::ListRow - firstRow);
            else if (field == nb::ListBack)
                onBack();
            else if (field == nb::ListGroups)
                onGroups();
            else
                first_ = std::clamp (first_ + (field == nb::ListPrev ? -per : per), 0, last);
            return true;
        }
        return false;
    }

    template <class SetText, class SetState, class SetCells, class Cell = nativeui::FxCell, class State = nativeui::liststate::State>
    void publishSession (SetText&& setText, SetState&& setState, SetCells&& setCells)
    {
        namespace nb = nativeui::modboard;
        if (! open_)
            return;
        published_ = false;   // fresh cell identity on open or session gesture so the host re-reads names and re-arms row cells
        std::array<Cell, nb::kHandles> fields {};
        writeCells<Cell, State> (
            title(),
            levelCount(),
            deeperLevel(),
            [this] (int item) { return sessionItemName (item); },
            [this] (int item) { return items().rootCount > 0 && openGroup_ < 0 && items().root[item].group >= 0; },
            [this] (int item, bool) { return sessionItemCurrent (item); },
            fields,
            setText,
            setState,
            setCells);
    }

    template <class TakeCell, class SetText, class SetState, class SetCells, class OnClose, class OnLeaf>
    bool pollSession (TakeCell&& takeCell, SetText&& setText, SetState&& setState, SetCells&& setCells, OnClose&& onClose, OnLeaf&& onLeaf, double nowMs = -1.0)
    {
        namespace nb = nativeui::modboard;
        if (! open_)
            return false;
        for (int field = nb::ListRow; field < nb::ListGate; ++field)
        {
            float value = 0.0f;
            if (! takeCell (field, value) || value < 0.5f)
                continue;
            if ((nowMs >= 0.0 ? nowMs : nowSteadyMs()) - openedAtMs_ < openGuardMs())
                return true;   // taken and dropped: the second press event of the tap that opened the list
            const int openedSlot = slot_;
            const uint32_t openedSig = signature_;
            float chosen = 0.0f;
            bool apply = false;
            if (field < nb::ListBack)
                apply = choose (field - nb::ListRow - nb::firstItemRow (deeperLevel()), chosen);
            else if (field == nb::ListBack)
                close();
            else if (field == nb::ListGroups)
                up();
            else if (field == nb::ListPrev)
                previous();
            else if (field == nb::ListNext)
                next();
            if (open_)
                publishSession (setText, setState, setCells);
            else
                onClose();
            if (apply)
                onLeaf (openedSlot, openedSig, chosen);
            return true;
        }
        return false;
    }

    template <class SetText, class SetState, class SetCells, class Cell = nativeui::FxCell, class State = nativeui::liststate::State>
    void closeAndHide (SetText&& setText, SetState&& setState, SetCells&& setCells) noexcept
    {
        close();
        published_ = false;
        lastDeeper_ = false;
        setCells (0, static_cast<const Cell*> (nullptr));
        setText (static_cast<const nativeui::nativetext::ListPage*> (nullptr));
        setState (State {});
    }

    template <class Inst, class State = nativeui::liststate::State>
    void hide (Inst& inst)
    {
        dataLive_ = false;
        if (! published_)
            return;
        inst.setNativeModBoard (0, nullptr);
        inst.setNativeListText (nullptr);
        inst.setNativeListState (State {});
        published_ = false;
        lastDeeper_ = false;
    }

private:
    static constexpr int kCellDial = 1, kCellToggle = 2;

    static double nowSteadyMs() noexcept
    {
        return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    template <class Cell, class State, class NameFn, class OpensFn, class CurFn, class SetText, class SetState, class SetCells>
    void writeCells (const char* headerText, int count, bool deeper, NameFn&& nameOf, OpensFn&& opensOf, CurFn&& curOf,
                     std::array<Cell, nativeui::modboard::kHandles>& fields,
                     SetText&& setText, SetState&& setState, SetCells&& setCells)
    {
        namespace nb = nativeui::modboard;
        const int per = nb::rowsPerPage (deeper);
        const int firstRow = nb::firstItemRow (deeper);
        const int last = std::max (0, ((count - 1) / per) * per);
        first_ = std::clamp (first_ - first_ % per, 0, last);

        nativeui::nativetext::ListPage page;
        putElided (page.title, sizeof page.title, headerText != nullptr ? headerText : "", true);   // a title longer than the row (a deep folder path) keeps its end: the folder that is open
        page.up = false;
        const int onPage = std::clamp (count - first_, 0, per);
        page.count = firstRow + onPage;

        State state;
        state.active = true;
        state.deeperLevel = deeper;
        state.hasPrev = first_ > 0;
        state.hasNext = first_ + per < count;

        uint32_t sig = 2166136261u;
        auto mix = [&] (const char* text)
        {
            for (const char* c = text; *c != '\0'; ++c)
                sig = (sig ^ static_cast<unsigned char> (*c)) * 16777619u;
            sig = (sig ^ 0xffu) * 16777619u;
        };
        mix (page.title);
        for (int row = firstRow; row < page.count; ++row)
        {
            const int item = first_ + row - firstRow;
            nativeui::liststate::copyRowName (page.rows[row], sizeof page.rows[row], nameOf (item));
            mix (page.rows[row]);
            const bool opens = opensOf (item);
            state.rowOpensLevel[static_cast<size_t> (row)] = opens;
            state.rowCurrent[static_cast<size_t> (row)] = curOf (item, opens);
            if (opens)
                sig = (sig ^ static_cast<uint32_t> (0x100u + row)) * 16777619u;
            if (state.rowCurrent[static_cast<size_t> (row)])
                sig = (sig ^ static_cast<uint32_t> (0x200u + row)) * 16777619u;
        }
        sig = (sig ^ static_cast<uint32_t> (first_ * 4 + count * 64 + (deeper ? 2 : 0))) * 16777619u;
        if (! published_ || pubSignature_ != sig)
        {
            pubSignature_ = sig;
            serial_ = (serial_ + 1) % 8000;
            setText (&page);
            published_ = true;
        }
        const int identity = serial_ + 1;
        for (int row = 0; row < onPage; ++row)
        {
            fields[static_cast<size_t> (nb::ListRow + firstRow + row)] = { nb::kChoiceBias + first_ + row, identity, kCellDial };
            fields[static_cast<size_t> (nb::ListRowGate + firstRow + row)] = { 1, 1, kCellToggle };
        }
        for (int field : { nb::ListBack, nb::ListPrev, nb::ListNext, nb::ListGroups, nb::ListGate, nb::ListTitle })
            fields[static_cast<size_t> (field)] = { 1, identity, kCellToggle };
        // The host reads the state flags and the cell bank separately. The header of a deeper level (Title Deeper, Back Arrow) sits where row 1 of a flat page does, so the two must never both
        // show: entering a deeper level hides the rows first (cells, then the flag that shows the header), leaving it hides the header first (flag, then the cells that show row 1)..
        if (deeper && ! lastDeeper_)
        {
            setCells (2, fields.data());
            setState (state);
        }
        else
        {
            setState (state);
            setCells (2, fields.data());
        }
        lastDeeper_ = deeper;
    }

    int levelCount() const noexcept
    {
        const auto& it = items();
        if (! open_)
            return 0;
        if (it.rootCount == 0)
            return it.count;
        if (openGroup_ >= 0 && openGroup_ < it.groupCount)
            return it.groups[openGroup_].count;
        return it.rootCount;
    }
    const char* sessionItemName (int idx) const noexcept
    {
        const auto& it = items();
        if (it.rootCount == 0)
            return it.names[idx];
        if (openGroup_ >= 0 && openGroup_ < it.groupCount)
            return it.names[it.groups[openGroup_].entry (idx)];
        const auto& rr = it.root[idx];
        return rr.group >= 0 ? it.groups[rr.group].name : it.names[rr.item];
    }
    bool sessionItemCurrent (int idx) const noexcept
    {
        const auto& it = items();
        if (current_ < 0)
            return false;
        if (it.rootCount == 0)
            return idx == current_;
        if (openGroup_ >= 0 && openGroup_ < it.groupCount)
            return it.groups[openGroup_].entry (idx) == current_;
        const auto& rr = it.root[idx];
        return rr.group < 0 && rr.item == current_;
    }
    void locateCurrent (int current) noexcept
    {
        const auto& it = items();
        if (current < 0 || current >= it.count)
            return;
        for (int r = 0; r < it.rootCount; ++r)
        {
            if (it.root[r].item == current)
            {
                openGroup_ = -1;
                first_ = r - r % modboard::rowsPerPage (false);
                return;
            }
        }
        for (int r = 0; r < it.rootCount; ++r)
        {
            const int g = it.root[r].group;
            if (g < 0 || g >= it.groupCount)
                continue;
            const auto& grp = it.groups[g];
            for (int e = 0; e < grp.count; ++e)
            {
                if (grp.entry (e) == current)
                {
                    openGroup_ = g;
                    first_ = e - e % modboard::rowsPerPage (true);
                    return;
                }
            }
        }
    }
    bool page (int delta) noexcept
    {
        const int to = std::clamp (first_ + delta, 0, lastFirst());
        if (! open_ || to == first_)
            return false;
        first_ = to;
        return true;
    }

    std::mutex openerMutex_;
    int pendingOpener_ = -1;
    unsigned pendingContext_ = 0; // opener provenance, protected by openerMutex_ together with its id
    std::array<double, kMaxOpenerIds> lastOpenerMs_ {};

    std::unique_ptr<Items> items_;
    int slot_ = -1, openGroup_ = -1, first_ = 0, current_ = -1, serial_ = 0;
    bool markCurrent_ = true, open_ = false, published_ = false, lastDeeper_ = false, dataLive_ = false;
    double openedAtMs_ = -1.0e9;
    uint32_t signature_ = 0, pubSignature_ = 0;
};

using Items = ChoiceList::Items;
} // namespace synthyboy_mpc::nativeui::choicelist
