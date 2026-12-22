// SynthyBoy - MPC VST2 shell: the native choice lists: the rows of a control and the driver on the display thread.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).
// ---------------------------------------------------------------------------
// Native choice lists (native_choice_list.h): the rows of a control, the driver on the display thread
// ---------------------------------------------------------------------------

bool PluginInstance::isWarpTypeParam (int paramIndex) noexcept
{
    if (paramIndex < 0 || paramIndex >= static_cast<int> (synthyboy::paramCount()))
        return false;
    const char* key = synthyboy::paramTable()[paramIndex].key;
    if (key == nullptr || std::strncmp (key, "osc", 3) != 0)
        return false;
    const size_t len = std::strlen (key);
    auto endsWith = [key, len] (const char* suffix) noexcept
    {
        const size_t slen = std::strlen (suffix);
        return len >= slen && std::strcmp (key + len - slen, suffix) == 0;
    };
    return endsWith (".warp.type") || endsWith (".warp2.type");
}

bool PluginInstance::buildWarpItems (int paramIndex, nativeui::choicelist::Items& items, int& current) const
{
    namespace wg = nativeui::warpgroups;
    static_assert (wg::kNumWarpTypes == synthyboy::kNumWarpTypes);
    static_assert (wg::kFirstSpectralWarp == synthyboy::kFirstSpectralWarp);
    if (paramIndex < 0 || paramIndex >= static_cast<int> (synthyboy::paramCount()))
        return false;
    const auto& info = synthyboy::paramTable()[paramIndex];
    if (info.choices == nullptr || info.numChoices != synthyboy::kNumWarpTypes)
        return false;
    int oscType = synthyboy::kOscTypeWavetable;
    if (info.key != nullptr && std::strncmp (info.key, "osc", 3) == 0 && info.key[3] >= '1' && info.key[3] <= '4')
    {
        static const int kOscTypeIdx[4] = {
            synthyboy::findParamIndex (synthyboy::hashKey ("osc1.type")),
            synthyboy::findParamIndex (synthyboy::hashKey ("osc2.type")),
            synthyboy::findParamIndex (synthyboy::hashKey ("osc3.type")),
            synthyboy::findParamIndex (synthyboy::hashKey ("osc4.type")),
        };
        const int typeIdx = kOscTypeIdx[info.key[3] - '1'];
        if (typeIdx >= 0)
            oscType = static_cast<int> (std::lround (paramMirror[typeIdx].load (std::memory_order_relaxed)));
    }
    if (! wg::populateWarpItems (
            items,
            [&] (int idx) { return synthyboy_mpc::ui::shownChoice (info.key, idx, info.choices[idx]); },
            [&] (int idx) { return synthyboy::toNormalised (info, info.min + static_cast<float> (idx)); },
            [&] (int idx)
            {
                // Spectral warps (76..98) only act on the Spectral oscillator (core/include/synthyboy/params.h:128, core/src/param_table.cpp:57).
                if (idx >= synthyboy::kFirstSpectralWarp && oscType != synthyboy::kOscTypeSpectral)
                    return false;
                return true;
            }))
        return false;
    current = std::clamp (static_cast<int> (std::lround (paramMirror[paramIndex].load (std::memory_order_relaxed) - info.min)),
                          0, synthyboy::kNumWarpTypes - 1);
    return true;
}

/** The rows of the control whose Data handle is host parameter `hostIndex` and the row it shows now (`current`). Every name comes from the source the host's display of that handle reads (the engine
    display text, the native handle's effGetParamDisplay branch, the name tables of the domains and picks), and every value is exactly the normalised value the host writes into that handle for the choice
    (its effGetParameterProperties integer range). false: the control lists nothing now (unbound, unavailable or no names); no list opens. Display thread; it reads atomics and snapshots only. */
bool PluginInstance::choiceItems (int hostIndex, nativeui::choicelist::Items& items, int& current, bool fromMixer) const
{
    namespace cl = nativeui::choicelist;
    items.clear();
    current = 0;
    if (fromMixer && ! mixerDestinationEditable (hostIndex))
        return false;
    char name[cl::kNameLen];
    auto title = [&items] (const char* text)
    {
        items.setTitle (text);
        for (char* c = items.title; *c != '\0'; ++c)
            *c = static_cast<char> (std::toupper (static_cast<unsigned char> (*c)));
    };
    auto choiceNames = [&] (const char* const* names, int count, int now)   // index i is the handle's integer i of 0 .. count - 1
    {
        for (int i = 0; i < count; ++i)
            items.add (names[i], count > 1 ? static_cast<float> (i) / static_cast<float> (count - 1) : 0.0f);
        current = std::clamp (now, 0, std::max (0, count - 1));
    };

    // ---- an engine parameter: its stepped choices; the row reads as effGetParamDisplay, the value is the normalised plain value (what getParameter reports for it)
    if (const int engIdx = synthyboy_mpc::hostmap::internalToEngine (hostIndex); engIdx >= 0)
    {
        if (voiceControlEditBlocked (engIdx)) return false;
        if (isWarpTypeParam (engIdx))
            return buildWarpItems (engIdx, items, current);
        const auto& info = synthyboy::paramTable()[engIdx];
        if (info.scale != synthyboy::Scale::stepped || info.choices == nullptr || info.numChoices < 2)
            return false;
        PluginInstance* self = const_cast<PluginInstance*> (this);   // engineParamDisplay only reads the mirror
        for (int i = 0; i < static_cast<int> (info.numChoices) && info.min + static_cast<float> (i) <= info.max; ++i)
        {
            const float plain = info.min + static_cast<float> (i);
            engineParamDisplay (self, engIdx, plain, name, synthyboy_mpc::kParamStrBytes);
            items.add (name, synthyboy::toNormalised (info, plain));
        }
        synthyboy_mpc::shortName (info.name, name, sizeof name, synthyboy_mpc::kParamNameChars);
        title (name);
        current = std::clamp (static_cast<int> (std::lround (paramMirror[engIdx].load (std::memory_order_relaxed) - info.min)), 0, std::max (0, items.count - 1));
        return items.count > 0;
    }
    if (! isNativeUiParam (hostIndex))
        return false;
    const int offset = hostIndex - nativeUiBase();

    // ---- the list of a bound cell (FX domain, panel choice): the choices of its parameter, names as effGetParamDisplay shows them
    const auto cellChoices = [&] (const nativeui::FxCell& cell) -> bool
    {
        if (cell.target < 0 || cell.source < 0)
            return false;
        const auto& source = synthyboy::paramTable()[cell.source];
        const float plainNow = synthyboy::fromNormalised (source, qReadNorm (cell.target));
        const int model = nativeui::fxStyleModel (cell.kind);
        if (model >= 0)
        {
            const auto* names = synthyboy_mpc::ui::shownFilterStyleNames (model, synthyboy::filters::filterModelStyleNames (model));
            const int n = synthyboy::filters::filterModelStyleCount (model);
            if (names == nullptr || n < 2)
                return false;
            choiceNames (names, n, static_cast<int> (std::lround (plainNow)));
        }
        else
        {
            if (source.choices == nullptr || source.numChoices < 2)
                return false;
            // effGetParamDisplay names choice lround (plain) with choices[lround (plain)], and the handle's integer range is the source's min .. max
            for (int i = 0; i < static_cast<int> (source.numChoices); ++i)
                if (static_cast<float> (i) >= source.min && static_cast<float> (i) <= source.max)
                    items.add (synthyboy_mpc::ui::shownChoice (source.key, i, source.choices[i]), synthyboy::toNormalised (source, static_cast<float> (i)));
            current = std::clamp (static_cast<int> (std::lround (plainNow - source.min)), 0, std::max (0, items.count - 1));
        }
        const char* label = synthyboy_mpc::ui::shownLabel (source.key);
        if (label != nullptr)
            title (label);
        else
        {
            synthyboy_mpc::shortName (source.name, name, sizeof name, synthyboy_mpc::kParamNameChars);
            title (name);
        }
        return items.count > 0;
    };

    // ---- FX header Rack selector (MAIN, BUS 1, BUS 2, and splitter bands for instance 0 non-splitters); a bypassed effect can be moved too
    if (offset == nativeui::kFxHeader + nativeui::fxheader::Rack)
    {
        const auto state = nativeFxHeader.state();
        if (! state.hasSelection || state.layout == nativeui::fxheader::Hidden)
            return false;
        const int n = state.rackCount();
        for (int r = 0; r < n; ++r)
            items.add (synthyboy_mpc::ui::fxl::rackName (r), static_cast<float> (r) / (n - 1));
        current = std::clamp (state.rack, 0, n - 1);
        title ("RACK");
        return items.count > 0;
    }

    // ---- the four panel choices of the selected effect (Choice0..3): the effect's own parameter, or the Compressor BAND (view-local: LOW / MID / HIGH, the bands the splitter mode permits)
    if (offset >= nativeui::kFxHeader && offset < nativeui::kFxHeader + nativeui::fxheader::kFields
        && nativeui::fxheader::State::isChoiceField (offset - nativeui::kFxHeader))
    {
        const int index = (offset - nativeui::kFxHeader - nativeui::fxheader::Choice0) / 4;
        const auto state = nativeFxHeader.state();
        const auto cell = nativeFxChoices.at (index).cell();   // setParameter drops a choice write while the effect is off
        if (cell.target < 0 || ! state.on())
            return false;
        if (cell.target == nativeui::FxChoiceBank::kBandSentinel)
        {
            constexpr const char* bands[] { "LOW", "MID", "HIGH" };
            for (int band = 0; band < 3; ++band)
                if (state.permitsBand (band))
                    items.add (bands[band], static_cast<float> (band) / 2.0f);
            current = 0;
            for (int i = 0; i < items.count; ++i)
                if (std::fabs (items.values[i] - static_cast<float> (std::clamp (state.band, 0, 2)) / 2.0f) < 1.0e-6f)
                    current = i;
            char label[sizeof (nativeui::ChoiceSlot::label)];
            nativeFxChoices.label (index, label, sizeof label);
            title (label[0] != '\0' ? label : "BAND");
            return items.count > 0;
        }
        if (cell.source >= 0 && std::strcmp (synthyboy::paramTable()[cell.source].key, "fxfilter.style") == 0 && nativeui::fxStyleModel (cell.kind) >= 0)
        {
            // the grouped list of the FX filter, as on the Filter tab: the model is the group, its styles are the rows; the chosen row writes both (the overlay decodes it)
            const auto* modelInfo = synthyboy::findParamByKey ("fxfilter.model");
            if (modelInfo == nullptr || modelInfo->choices == nullptr || static_cast<int> (modelInfo->numChoices) < nativeui::filterstyles::kModels)
                return false;
            const int model = nativeui::fxStyleModel (cell.kind);
            const int style = static_cast<int> (std::lround (synthyboy::fromNormalised (synthyboy::paramTable()[cell.source], qReadNorm (cell.target))));
            current = nativeui::filterstyles::populate (
                items, model, std::clamp (style, 0, std::max (0, synthyboy::filters::filterModelStyleCount (model) - 1)),
                [&] (int m) { return synthyboy_mpc::ui::shownChoice (modelInfo->key, m, modelInfo->choices[m]); },
                [&] (int m, int s) { return synthyboy_mpc::ui::shownFilterStyleNames (m, synthyboy::filters::filterModelStyleNames (m))[s]; });
            title ("FILTER");
            return items.count > 0 && current >= 0;
        }
        return cellChoices (cell);
    }

    // ---- FX chain + ADD effect menu (effects and splitters currently offered by the chain)
    if (offset == nativeui::kFxChain + nativeui::fxchain::Menu)
    {
        namespace c = nativeui::fxchain;
        namespace fx = synthyboy_mpc::ui::fxl;
        if (nativeFxChain.at (c::Menu).cell().target < 0)
            return false;
        const uint32_t offered = nativeFxChain.offered();
        for (int k = 1; k <= c::kTypes; ++k)
            if ((offered & (1u << (k - 1))) != 0)
                items.add (fx::layoutOf (k).name, static_cast<float> (k) / c::kTypes);
        current = -1;
        items.hasCurrent = false;   // a command list: no row is current, neither on open nor after a tap (every row stays in the regular weight)
        title ("ADD EFFECT");
        return items.count > 0;
    }

    // ---- Filter chain routing (Parallel, F1 to F2, F2 to F1)
    if (nativeui::isFilterChainMenu (offset))
    {
        if (nativeFilter.layout() == 0)
            return false;
        choiceNames (nativeui::kFilterChainNames, nativeui::kFilterChainRoutes, filterRoutingChoice());
        title ("FILTER CHAIN");
        return true;
    }

    // ---- the standalone LFO / RND page choice fields (WAVEFORM, STYLE, DIVISION, MODE, DIRECTION)
    if (offset >= nativeui::kLfoBase && offset < nativeui::kFilterBase)
    {
        namespace n = nativeui::lfo;
        const int field = offset - nativeui::kLfoBase;
        const uint64_t active = nativeLfo.publication();
        if (active == 0 || (active & n::bit (field)) == 0)
            return false;
        const auto* info = PluginInstance::nativeLfoInfo (field);
        if (info == nullptr || info->choices == nullptr || info->numChoices < 2)
            return false;
        for (int i = 0; i < info->numChoices && info->min + static_cast<float> (i) <= info->max; ++i)
        {
            const char* row = (field == n::kShape && i == n::kShapeLast) ? "Drawn" : info->choices[i];
            const float norm = synthyboy::toNormalised (*info, info->min + static_cast<float> (i));
            if (field == n::kDivision)
            {
                char label[32];
                std::snprintf (label, sizeof label, "%s%s", row, n::divisionVariantSuffix (nativeLfo.value (n::kSync), i));
                items.add (label, norm);
            }
            else
                items.add (row, norm);
        }
        const float plain = synthyboy::fromNormalised (*info, nativeLfo.value (field));
        current = std::clamp (static_cast<int> (std::lround (plain - info->min)), 0, std::max (0, items.count - 1));
        title (field == n::kShape ? "WAVEFORM"
             : field == n::kStyle ? "STYLE"
             : field == n::kDivision ? "DIVISION"
             : field == n::kDirection ? "DIRECTION" : "MODE");
        return items.count > 0;
    }

    if (offset >= nativeui::kFilterValueBase + nativeui::FilterPoint && offset <= nativeui::kFilterValueBase + nativeui::FilterGridY)
    {
        const int slot = offset - nativeui::kFilterValueBase;
        const int field = slot - nativeui::FilterPoint;
        const auto link = nativeFilter.at (slot);
        if (link.cell().target < 0)
            return false;
        const auto domain = synthyboy_mpc::ui::scurve::kNumericDomains[field];
        const float active = nativeFilterCurve[nativeui::kFilterCurveFields + field].load (std::memory_order_relaxed);
        const int points = static_cast<int> (nativeFilterCurve[nativeui::kFilterCurvePointCount].load (std::memory_order_relaxed));
        float first = static_cast<float> (domain.min), last = static_cast<float> (domain.max);
        if (slot == nativeui::FilterPoint)
            last = static_cast<float> (points);
        else if (slot == nativeui::FilterX)
        {
            first = nativeFilterCurve[nativeui::kFilterCurveXMin].load (std::memory_order_relaxed);
            last = nativeFilterCurve[nativeui::kFilterCurveXMax].load (std::memory_order_relaxed);
        }
        else if (slot == nativeui::FilterCurve && link.cell().source >= points)
            first = last = active;
        if (points < synthyboy_mpc::ui::scurve::kMinPoints)
            return false;
        if (first > last)
            first = last = active;

        title (nativeui::kFilterNames[slot]);
        items.binding = link.link;
        current = static_cast<int> (std::lround ((active - first) / domain.step));
        for (float value = first; value <= last; value += domain.step)
        {
            std::snprintf (name, sizeof name, slot == nativeui::FilterCurve ? "%.2f" : slot == nativeui::FilterY ? "%.0f%%" : "%.0f",
                           static_cast<double> (value));
            items.add (name, (value - domain.min) / (domain.max - domain.min));
        }
        current = std::clamp (current, 0, items.count - 1);
        return true;
    }

    if (offset == nativeui::kFilterStyleMenu)
    {
        // one dropdown for the filter: the model is the group, the styles of the model are its rows (the chosen row writes both, applyChoiceSelection)
        const auto menu = nativeFilterMenu (offset);
        const auto modelCell = nativeFilter.at (nativeui::FilterModel).cell();
        if (menu.cell().target < 0 || modelCell.target < 0 || modelCell.source < 0 || menu.cell().source < 0)
            return false;
        const auto& modelInfo = synthyboy::paramTable()[modelCell.source];
        if (modelInfo.choices == nullptr || static_cast<int> (modelInfo.numChoices) < nativeui::filterstyles::kModels)
            return false;
        items.binding = menu.link;
        const int model = std::clamp (static_cast<int> (std::lround (synthyboy::fromNormalised (modelInfo, qReadNorm (modelCell.target)))), 0, nativeui::filterstyles::kModels - 1);
        const int style = static_cast<int> (std::lround (synthyboy::fromNormalised (synthyboy::paramTable()[menu.cell().source], qReadNorm (menu.cell().target))));
        current = nativeui::filterstyles::populate (
            items, model, std::clamp (style, 0, std::max (0, synthyboy::filters::filterModelStyleCount (model) - 1)),
            [&] (int m) { return synthyboy_mpc::ui::shownChoice (modelInfo.key, m, modelInfo.choices[m]); },
            [&] (int m, int s) { return synthyboy_mpc::ui::shownFilterStyleNames (m, synthyboy::filters::filterModelStyleNames (m))[s]; });
        title ("FILTER");
        return items.count > 0 && current >= 0;
    }
    if (offset == nativeui::kFxDomainBase + nativeui::kFxModel)
    {
        const auto menu = nativeFilterMenu (offset);
        items.binding = menu.link;
        return cellChoices (menu.cell());
    }

    // ---- the group choices of the Mod page header (bound only in their filter mode); the host shows the skin's names (kModSourceGroupNames / kModDestinationGroupNames)
    if (offset == nativeui::kModNavigation + nativeui::mod::SourceGroup || offset == nativeui::kModNavigation + nativeui::mod::DestinationGroup)
    {
        const bool sources = offset == nativeui::kModNavigation + nativeui::mod::SourceGroup;
        if (nativeModNavigation.at (offset - nativeui::kModNavigation).cell().target < 0)
            return false;
        static_assert (std::size (cl::kModSourceGroupNames) == nativeui::mod::kLastSourceGroup + 1);
        static_assert (std::size (cl::kModDestinationGroupNames) == nativeui::mod::kLastDestinationGroup + 1);
        if (sources)
            choiceNames (cl::kModSourceGroupNames, nativeui::mod::kLastSourceGroup + 1, nativeModSourceGroup.load (std::memory_order_relaxed));
        else
            choiceNames (cl::kModDestinationGroupNames, nativeui::mod::kLastDestinationGroup + 1, nativeModDestinationGroup.load (std::memory_order_relaxed));
        title (sources ? "Source group" : "Target module");
        return true;
    }

    // ---- the Voice page: the row list and the step of the sequence ("STEP n" as effGetParamDisplay writes it)
    if (offset == nativeui::kVoiceSequence + nativeui::voice::kRow || offset == nativeui::kVoiceSequence + nativeui::voice::kStep)
    {
        namespace n = nativeui::voice;
        if (! voiceControlEnabled()) return false;
        const int field = offset - nativeui::kVoiceSequence;
        const auto cell = nativeVoice.displayCell (field);
        if (cell.target < 0)
            return false;
        if (field == n::kRow)
            choiceNames (n::kRowNames, n::kRows, cell.target);
        else
        {
            for (int step = 0; step < n::kSteps; ++step)
            {
                std::snprintf (name, sizeof name, "STEP %d", step + 1);
                items.add (name, static_cast<float> (step) / (n::kSteps - 1));
            }
            current = std::clamp (cell.target, 0, n::kSteps - 1);
        }
        title (field == n::kRow ? "Row" : "Step");
        return true;
    }

    // ---- the routing of one source on the Osc pages (shown only while that source is on screen): the seven destinations
    if (offset >= nativeui::kOscRoutingBySource && offset < nativeui::kOscRoutingBySource + nativeui::osc::kLastSource)
    {
        namespace n = nativeui::osc;
        const auto state = nativeOsc.snapshot();
        if (! state.displaysSource (offset - nativeui::kOscRoutingBySource + 1))
            return false;
        choiceNames (n::kDestinationNames, n::kLastRoute + 1, state.destination());
        title ("Routing");
        return true;
    }

    // ---- the MODE of the LFO shape editor: the names of lfo1.sync_type as effGetParamDisplay formats them
    if (offset == nativeui::kLfoEditor + nativeui::lfoeditor::kValues + nativeui::lfoeditor::kMode)
    {
        namespace n = nativeui::lfoeditor;
        const auto* mode = synthyboy::findParamByKey ("lfo1.sync_type");
        if (mode == nullptr || nativeLfoEditor.at (n::kMode).cell().target < 0)
            return false;
        const auto range = n::rangeOf (n::kMode, 0, false);
        for (int i = range.min; i <= range.max; ++i)
        {
            synthyboy_mpc::overlay::uibind::formatValue (*mode, static_cast<float> (i), name, synthyboy_mpc::kParamStrBytes);
            items.add (name, range.encode (i));
        }
        current = static_cast<int> (range.decode (nativeLfoEditor.value (n::kMode))) - range.min;
        title ("Mode");
        return true;
    }

    // ---- MODULATE of a point modulation: TIME / LEVEL / CURVE (bound while points are selected)
    if (offset == nativeui::kLfoDetail + nativeui::lfodetail::fieldHandle (nativeui::lfodetail::Target))
    {
        namespace n = nativeui::lfodetail;
        if (nativeLfoDetail.at (n::Target).cell().target < 0)
            return false;
        const auto range = n::rangeOf (n::Target);
        for (int i = range.min; i <= range.max; ++i)
            items.add (n::kPointTargets[i], range.encode (i));
        current = static_cast<int> (range.decode (nativeLfoDetail.value (n::Target))) - range.min;
        title ("Modulate");
        return true;
    }

    // ---- the standalone Osc main-page header and settings (TYPE / WAVEFORM / KIND / SOUND / WARP): open the bound engine parameter's list while powered
    if (const int field = nativeOscSettingField (offset); field >= 0)
    {
        const auto cell = nativeOscSettings.at (field).cell();
        if (cell.target < 0 || ! nativeOsc.snapshot().powered())
            return false;
        const int layout = nativeOscSettings.layout();
        if (layout >= nativeui::osc::SettingsWavetable)
        {
            if (field == nativeui::osc::kSettings + nativeui::osc::AbcUnisonCount)
            {
                const auto& info = synthyboy::paramTable()[cell.target];
                const int minimum = static_cast<int> (info.min);
                const int maximum = static_cast<int> (info.max);
                const int active = static_cast<int> (std::lround (paramMirror[cell.target].load (std::memory_order_relaxed)));
                for (int count = minimum; count <= maximum; ++count)
                {
                    char label[16] {};
                    std::snprintf (label, sizeof (label), "%d", count);
                    items.add (label, synthyboy::toNormalised (info, static_cast<float> (count)));
                }
                current = active - minimum;
                title ("VOICES");
                return true;
            }
            if (isWarpTypeParam (cell.target))
                return buildWarpItems (cell.target, items, current);
            if (field == nativeui::osc::kSettings + nativeui::osc::AbcType && cell.kind == nativeui::osc::SettingsType)
            {
                const auto& info = synthyboy::paramTable()[cell.target];
                constexpr int kTypes = static_cast<int> (std::size (nativeui::osc::kTypeChoices));
                if (info.choices == nullptr || info.numChoices != kTypes)
                    return false;
                const int raw = static_cast<int> (std::lround (paramMirror[cell.target].load (std::memory_order_relaxed)));
                for (int i = 0; i < kTypes; ++i)
                {
                    const int choice = nativeui::osc::kTypeChoices[i];
                    items.add (synthyboy_mpc::ui::shownChoice (info.key, choice, info.choices[choice]), static_cast<float> (i) / (kTypes - 1));
                    if (choice == raw)
                        current = i;
                }
                title ("TYPE");
                return true;
            }
            return false;
        }
        if (layout == nativeui::osc::SettingsNoise && field == nativeui::osc::kSubSettings + 1)
        {
            const auto& info = synthyboy::paramTable()[cell.target];
            if (info.choices == nullptr || info.numChoices < 2)
                return false;
            for (int i = 0; i < static_cast<int> (info.numChoices) && info.min + static_cast<float> (i) <= info.max; ++i)
                items.add (synthyboy_mpc::ui::shownChoice (info.key, i, info.choices[i]), synthyboy::toNormalised (info, info.min + static_cast<float> (i)));
            current = std::clamp (static_cast<int> (std::lround (paramMirror[cell.target].load (std::memory_order_relaxed) - info.min)), 0, std::max (0, items.count - 1));
            title ("SOUND");
            return items.count > 0;
        }
        return false;
    }

    // ---- a menu or selector of the oscillator detail / setup page: the choices of the engine parameter bound to it (ui::shownChoice, as effGetParamDisplay)
    if (nativeui::isOscDetailOffset (offset))
    {
        namespace n = nativeui::oscdetail;
        const int detailHandle = nativeui::oscDetailHandle (offset);
        if (detailHandle >= n::kMenusBase || (detailHandle >= n::kValue && detailHandle < n::kKind))
        {
            const auto cell = oscDetailListCell (detailHandle);
            if (detailHandle < n::kMenusBase && cell.kind != n::Choice && cell.kind != n::SnapRoot && cell.kind != n::SnapScale)
                return false;
            if (cell.target < 0 || cell.kind == n::Action || cell.kind == n::Semitone || cell.kind == n::Snap || cell.kind == n::Phase)
                return false;
            if (cell.kind == n::SnapRoot)
            {
                for (int i = 0; i < 12; ++i)
                    items.add (n::snap::kRootNames[i], static_cast<float> (i) / 11.0f);
                current = std::clamp (cell.source, 0, 11);
                title ("ROOT");
                return true;
            }
            if (cell.kind == n::SnapScale)
            {
                for (int i = 0; i < n::snap::kScales; ++i)
                    items.add (n::snap::kScaleNames[i], static_cast<float> (i) / static_cast<float> (n::snap::kScales - 1));
                current = std::clamp (cell.source, 0, n::snap::kScales - 1);
                title ("SCALE");
                return true;
            }
            if (isWarpTypeParam (cell.target))
                return buildWarpItems (cell.target, items, current);
            const auto& info = synthyboy::paramTable()[cell.target];
            if (info.choices == nullptr || info.numChoices < 2)
                return false;
            for (int i = 0; i < static_cast<int> (info.numChoices) && info.min + static_cast<float> (i) <= info.max; ++i)
                items.add (synthyboy_mpc::ui::shownChoice (info.key, i, info.choices[i]), synthyboy::toNormalised (info, info.min + static_cast<float> (i)));
            current = std::clamp (static_cast<int> (std::lround (paramMirror[cell.target].load (std::memory_order_relaxed) - info.min)), 0, std::max (0, items.count - 1));
            synthyboy_mpc::shortName (info.name, name, sizeof name, synthyboy_mpc::kParamNameChars);
            title (name);
            return items.count > 0;
        }
    }

    // LFO and RND share the destination hierarchy. Group rows only navigate;
    // a leaf carries the matrix destination number to the armed editor.
    if (nativeui::isLfoPickOffset (offset))
    {
        namespace n = nativeui::lfopick;
        namespace ub = synthyboy_mpc::overlay::uibind;
        const int field = n::handleField (offset - nativeui::kLfoPick);
        const auto link = nativeLfoPick.at (field);
        if (link.cell().target < 0)
            return false;
        const int last = ub::lfoPickLast (field);
        const auto range = n::rangeOf (last);
        items.binding = link.link;
        items.hasCurrent = field == n::Source && nativeLfoDetail.display().point != nativeui::lfodetail::MixedSources;
        current = items.hasCurrent ? static_cast<int> (range.decode (nativeLfoPick.value (field))) : -1;
        const auto snapshot = std::atomic_load (&overlayContent);
        synthyboy_mpc::overlay::MacroNames macros;
        macros.load (snapshot ? snapshot->state.get() : nullptr);
        const synthyboy_mpc::overlay::NamesScope scope (macros);
        if (field != n::Target)
        {
            title (field == n::Source ? "Source" : "Add source");
            if (field == n::Source)
                items.add ("NONE", range.encode (0));
            for (int i = 1; i <= last; ++i)
                items.add (synthyboy_mpc::overlay::ModUi::sourceName (i), range.encode (i));
            return items.count > 0;
        }

        title ("Add target");
        const auto& dest = ub::DestIndex::get();
        for (size_t group = 0; group < dest.groups.size(); ++group)
        {
            const int first = items.count;
            for (const int choice : dest.choices[group])
                if (! items.add (synthyboy_mpc::overlay::ModUi::destName (choice), range.encode (choice)))
                    return false;
            if (! items.addGroupRange (dest.groups[group].c_str(), first, items.count))
                return false;
        }
        return items.count > 0;
    }

    return false;
}

/** Publishes the page of the open list into the modulation picker's list cells exactly as nativeui::choicelist::ChoiceList::publish does (the names first, then the cells: rows with kChoiceBias + index, their gates, BACK,
    PREVIOUS, NEXT, GROUPS / back arrow, the list gate and the title, all with a fresh identity per page so the host reads the names again). Display thread, under choiceListMutex. */
void PluginInstance::choiceListPublish() noexcept
{
    const auto preset = stateGeneration.load (std::memory_order_acquire);
    if (nativeModBoardPreset.load (std::memory_order_relaxed) != preset)
        nativeModBoard.invalidate();
    choiceSession->publishSession (
        [this] (const nativeui::nativetext::ListPage* p) { if (p != nullptr) nativeListText.set (*p); else nativeListText.clear(); },
        [this] (const nativeui::liststate::State& s) { publishListState (s); },
        [this] (int gate, const nativeui::FxCell* f) { nativeModBoard.publish (gate, f); });
    nativeModBoardPreset.store (preset, std::memory_order_release);
    nativeModBoardDue.store (true, std::memory_order_release);
}

/** Closes the open list: the gate goes to 0 and the cells go back to layout 0 with no names, so the overlay pages publish theirs again. Display thread, under choiceListMutex. */
void PluginInstance::choiceListClose (int reason) noexcept
{
    MPCKIT_LOG ("ui", info, "list close reason=%s seen=%d", synthyboy_mpc::listcontainer::kReasonNames[std::clamp (reason, 0, 6)], choiceListWatch.popupSeen ? 1 : 0);
    choiceDiagCloseReason.store (reason, std::memory_order_release);
    choiceListWatch = {};
    choiceListOpen.store (false, std::memory_order_release);
    choiceSession->closeAndHide (
        [this] (const nativeui::nativetext::ListPage*) { nativeListText.clear(); },
        [this] (const nativeui::liststate::State& s) { publishListState (s); },
        [this] (int gate, const nativeui::FxCell* f) { nativeModBoard.publish (gate, f); });
    nativeModBoardDue.store (true, std::memory_order_release);
}

/** The driver of the native choice lists, on the display thread (a display.add step before "Native UI", which reports the cells and then the gate). It works with the overlay off: it needs only the
    host's writes and this thread.
    - Closes the open list when the state changed (a program, a chunk: stateGeneration), when the overlay identified another page of this instance or another instance's page (nativeScreen,
      IInstance::nativeScreenShown; without the overlay nothing tells the page and the list stays until a row, BACK or a new opener), or when the control no longer lists the same rows.
    - Takes the latest opener (a new one replaces an open list), builds its rows (choiceItems) and opens on the page of the current row; a control that lists nothing opens nothing.
    - Takes one gesture of the list cells: a row applies its value and closes, BACK closes, PREVIOUS / NEXT page, GROUPS does nothing.
    A row is applied via applyChoiceSelection: standalone Osc A/B/C setting (the TYPE row mapped to its engine value) and Osc Detail menu handles write their bound engine target directly (uiWrite) and mark the bank report due (so opening Choice List or disabling the overlay cannot drop the choice); engine parameters and other handles go through pluginSetParameter + uiDirty. */
void PluginInstance::applyChoiceSelection (AEffect* e, int handle, float chosen, bool fromMixer)
{
    if (fromMixer && ! mixerDestinationEditable (handle))
        return; // a popup leaf may be queued when its generator powers off
    if (isNativeUiParam (handle))
    {
        const int offset = handle - nativeUiBase();
        if (offset == nativeui::kFilterStyleMenu)
        {
            // the grouped filter list: the row is a (model, style) pair, both engine parameters are written together
            const auto modelCell = nativeFilter.at (nativeui::FilterModel).cell();
            const auto styleCell = nativeFilter.at (nativeui::FilterStyle).cell();
            int model = 0, style = 0;
            if (modelCell.target >= 0 && styleCell.target >= 0 && nativeui::filterstyles::decode (chosen, model, style))
            {
                uiWrite (modelCell.target, synthyboy::toNormalised (synthyboy::paramTable()[modelCell.source], static_cast<float> (model)));
                uiWrite (styleCell.target, synthyboy::toNormalised (synthyboy::paramTable()[styleCell.source], static_cast<float> (style)));
            }
            return;
        }
        if (offset >= nativeui::kFilterValueBase + nativeui::FilterPoint && offset <= nativeui::kFilterValueBase + nativeui::FilterGridY)
        {
            // The picker already rechecked the open list's binding. It can apply while the host drawer owns focus.
            const auto link = nativeFilter.at (offset - nativeui::kFilterValueBase);
            if (link.cell().target >= 0)
                nativeFilter.storePendingUnreported (link, chosen);
            return;
        }
        if (const int field = nativeOscSettingField (offset); field >= 0)
        {
            const auto cell = nativeOscSettings.at (field).cell();
            if (cell.target >= 0 && nativeOsc.snapshot().powered()
                && cell.kind != nativeui::osc::SettingsSource && cell.kind != nativeui::osc::SettingsAction
                && cell.kind != nativeui::osc::SettingsOctave)
            {
                if (cell.kind == nativeui::osc::SettingsType)
                {
                    // the TYPE rows carry the picture index i / (n - 1) (kTypeChoices order, n = its size: six with the Sub), the engine value is kTypeChoices[i]; the page reads the type parameter on every update and switches its layout.
                    // A post into the settings bank would wait for that page update, which does not run while the host list hides the page markers, and the pending edit expires when the page republishes.
                    const auto& info = synthyboy::paramTable()[cell.target];
                    constexpr int lastType = static_cast<int> (std::size (nativeui::osc::kTypeChoices)) - 1;
                    const int picture = std::clamp (static_cast<int> (std::lround (chosen * static_cast<float> (lastType))), 0, lastType);
                    chosen = synthyboy::toNormalised (info, static_cast<float> (nativeui::osc::kTypeChoices[picture]));
                }
                uiWrite (cell.target, chosen);
                preparedOscSettingsDue.store (true, std::memory_order_release);
                return;
            }
        }
        if (nativeui::isOscDetailOffset (offset))
        {
            namespace n = nativeui::oscdetail;
            const int detailHandle = nativeui::oscDetailHandle (offset);
            if (detailHandle >= n::kMenusBase || (detailHandle >= n::kValue && detailHandle < n::kKind))
            {
                const auto cell = oscDetailListCell (detailHandle);
                if (cell.target >= 0 && (cell.kind == n::SnapRoot || cell.kind == n::SnapScale))
                {
                    const int field = PluginInstance::oscDetailField (detailHandle);
                    nativeOscDetail.post (nativeOscDetail.at (field), chosen, stateGeneration.load (std::memory_order_acquire));
                    return;
                }
                if (cell.target >= 0 && (cell.kind == n::Choice || cell.kind >= n::kFirstMenuKind))
                {
                    uiWrite (cell.target, chosen);
                    preparedOscDetailDue.store (true, std::memory_order_release);
                    return;
                }
            }
        }
    }
    applyingListChoice = true;
    setInternalParameter (e, handle, chosen);
    applyingListChoice = false;
    if (const int engIdx = synthyboy_mpc::hostmap::internalToEngine (handle); engIdx >= 0)
        uiDirty[engIdx >> 6].fetch_or (uint64_t { 1 } << (engIdx & 63), std::memory_order_release);   // the host learns the engine write (uiPoll)
}

void PluginInstance::choiceListPoll (AEffect* e, double nowMsOverride)
{
    namespace cl = nativeui::choicelist;
    namespace nb = nativeui::modboard;
    auto& session = *choiceSession;
    const synthyboy_mpc::listcontainer::ListContainer& container = synthyboy_mpc::listcontainer::ListContainer::current();
    const double now = nowMsOverride >= 0.0 ? nowMsOverride : steadyMs();
    const uint64_t preset = stateGeneration.load (std::memory_order_acquire);
    const int screen = nativeScreen.load (std::memory_order_acquire);
    // The tap that opens a list (and the tap on a row) is a write of the host's own button, and the host puts its "*" after the preset name for it. The plugin shows no modified mark by design:
    // the host drops its "*" when it reads the program name again, so that is asked once at each edge of a list, after the writes of the tap are over.
    {
        const bool listUp = choiceListOpen.load (std::memory_order_acquire) || nativeModBoard.layout() == 2;
        if (listUp != nativeListWasUp)
        {
            nativeListWasUp = listUp;
            nativeListRefreshAtMs = now + cl::kDebounceMs;
        }
        if (nativeListRefreshAtMs >= 0.0 && now >= nativeListRefreshAtMs)
        {
            nativeListRefreshAtMs = -1.0;
            programNameRefreshDue.store (true, std::memory_order_release);
        }
    }
    // "List Close" written by the host (a tap beside the drawer), a leaf row of a view-owned list or the overlay controller (the tab changed) ends an open session here, the display thread; the count is taken at every poll, open list or not
    const bool reporting = nativeOverlayReporting.load (std::memory_order_acquire);
    if (container.takeEnd (listEndSeen) && session.isOpen())
    {
        const std::lock_guard<std::mutex> owner (choiceListMutex);
        choiceListClose (kClosePlugin);
    }
    if (session.isOpen())
    {
        if (choiceListScreen < 0 && screen >= 0)
            choiceListScreen = screen;   // opened before the overlay identified the page: the first page it identifies is the list's
        int closeReason = kCloseNone;
        if (preset != choiceListPreset)
            closeReason = kClosePreset;
        else if (screen == -2 || (choiceListScreen >= 0 && screen >= 0 && screen != choiceListScreen))
            closeReason = kCloseScreen;
        else if (choiceListFromMixer && ! mixerDestinationEditable (cl::slotHandle (session.slot())))
            closeReason = kClosePlugin;
        if (closeReason == kCloseNone)
            closeReason = static_cast<ChoiceCloseReason> (container.endedByScreen (choiceListWatch, reporting, screen, now));   // the popup: its page markers went and came back, or never went
        if (closeReason != kCloseNone)
        {
            const std::lock_guard<std::mutex> owner (choiceListMutex);
            choiceListClose (closeReason);
        }
    }

    unsigned openerContext = 0;
    const int request = session.take (-1, &openerContext);
    if (request >= 0)
    {
        int current = 0;
        const int handle = cl::slotHandle (request);
        const std::lock_guard<std::mutex> owner (choiceListMutex);
        choiceDiagTaken.fetch_add (1, std::memory_order_relaxed);
        choiceDiagSlot.store (request, std::memory_order_relaxed);
        choiceDiagHandle.store (handle, std::memory_order_relaxed);
        const bool fromMixer = openerContext != 0;
        const bool itemsOk = choiceItems (handle, session.items(), current, fromMixer);
        {
            const std::lock_guard<std::mutex> diag (choiceDiagMutex);
            synthyboy_mpc::putBounded (choiceDiagTitle, sizeof choiceDiagTitle, session.items().title);
        }
        choiceDiagCount.store (session.items().count, std::memory_order_relaxed);
        choiceDiagItems.store (itemsOk ? 1 : 0, std::memory_order_release);
        MPCKIT_LOG ("ui", info, "list request slot=%d handle=%d items=%d count=%d title=%s screen=%d", request, handle, itemsOk ? 1 : 0, session.items().count,
                    session.items().title, screen);
        if (itemsOk && session.open (request, current, now))
        {
            choiceListPreset = preset;
            choiceListFromMixer = fromMixer;
            choiceListScreen = screen >= 0 ? screen : -1;
            container.sessionOpened (choiceListWatch, reporting, screen, now);
            choiceListPublish();
            choiceListOpen.store (true, std::memory_order_release);
        }
        else if (choiceListOpen.load (std::memory_order_relaxed))
            choiceListClose (kClosePlugin);   // the new opener replaces the open list, also when it lists nothing
        else
            session.close();
        choiceListRequestedAtMs.store (-1000000, std::memory_order_release);   // answered (opened or not): only an open list holds the page state now
        return;
    }
    if (! session.isOpen())
        return;

    int applySlot = -1;
    uint32_t openedSig = 0;
    float chosen = 0.0f;
    bool apply = false;
    {
        const std::lock_guard<std::mutex> owner (choiceListMutex);
        session.pollSession (
            [this] (int field, float& val)
            {
                const auto link = nativeModBoard.at (field);
                const auto cell = link.cell();
                return cell.target >= 0 && nativeModBoard.take (field, cell, val);
            },
            [this] (const nativeui::nativetext::ListPage* p) { if (p != nullptr) nativeListText.set (*p); else nativeListText.clear(); },
            [this] (const nativeui::liststate::State& s) { publishListState (s); },
            [this, preset] (int gate, const nativeui::FxCell* f)
            {
                if (nativeModBoardPreset.load (std::memory_order_relaxed) != preset)
                    nativeModBoard.invalidate();
                nativeModBoard.publish (gate, f);
                nativeModBoardPreset.store (preset, std::memory_order_release);
                nativeModBoardDue.store (true, std::memory_order_release);
            },
            [this] { choiceListClose (kCloseApply); },
            [&] (int slot, uint32_t sig, float val) { applySlot = slot; openedSig = sig; chosen = val; apply = true; },
            now);
    }
    if (apply)
    {
        const int handle = cl::slotHandle (applySlot);
        int current = 0;
        if (choiceItems (handle, *choiceCheck, current, choiceListFromMixer) && choiceCheck->signature() == openedSig)
        {
            applyChoiceSelection (e, handle, chosen, choiceListFromMixer);
            container.leafApplied();   // the popup: the host keeps its popup open after a row, one tap beside the drawer closes it (host_popup_close.h)
            if (container.endsSessionOnLeaf())
            {
                const std::lock_guard<std::mutex> owner (choiceListMutex);
                choiceListClose (kCloseApply);   // the panel: a leaf ends the session here, on the display thread: nativeUiPoll reports "Choice List Open" = 0 right after (never from inside the host's own setParameter)
            }
        }
    }
}

