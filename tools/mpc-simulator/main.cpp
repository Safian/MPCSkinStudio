// Offline simulator for the SynthyBoy Tuning & MPE bindings and MIDI.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "kit/q_targets.h"
#include "kit/synthyboy_params.h"
#include "overlay/master_ui.h"
#include "overlay/tests/demo_common.h"
#include "synthyboy/engine.h"
#include "synthyboy/midi_events.h"

namespace
{
using namespace synthyboy;
using namespace synthyboy_mpc::overlay;

class Instance final : public demo::Inst
{
public:
    Instance()
    {
        engine_->prepare (48000, 256, qualityForTier (Tier::high));
        bank.bind (this);
    }

    float param (int i) const noexcept override { return engine_->getParam (paramTable()[i].id); }
    void writeParam (int i, float normalised) noexcept override
    {
        const auto& p = paramTable()[i];
        setPlain (i, fromNormalised (p, normalised));
    }
    void setPlain (int i, float value) noexcept
    {
        const auto& p = paramTable()[i];
        engine_->setParam (p.id, constrainValue (p, value));
    }
    void setQGroup (const int* targets, int count) noexcept override { bank.setGroup (targets, count); }

    void process (const Event* event = nullptr)
    {
        std::array<float, 256> left {}, right {};
        engine_->requestMeters();
        engine_->process (event, event ? 1 : 0, left.data(), right.data(), static_cast<int> (left.size()));
        haveLive = engine_->copyReadout (liveValues);
    }

    mpckit::QProxyBank bank { mpckit::synthyboy_adapter::Params::get() };

private:
    std::unique_ptr<IEngine> engine_ = createEngine();
};

using Rig = demo::Rig<MasterUi, Instance>;

void show (const Rig& rig)
{
    for (const auto& row : MasterUi::kRows)
    {
        if (row.id < MasterUi::kScaleType || row.id > MasterUi::kMpeYBipolar)
            continue;
        const int index = Instance::idx (row.key);
        std::cout << row.key << " = " << rig.inst.param (index);
        if (rig.ui.hidden (row.id))
            std::cout << " (inactive)";
        std::cout << '\n';
    }
    for (int q = 0; q < synthyboy_mpc::QRouter::kCount; ++q)
    {
        const int index = rig.inst.bank.target (q);
        std::cout << "Q" << q + 1 << ' ' << (index >= 0 ? paramTable()[index].key : "-") << '\n';
    }
    const auto& live = rig.inst.liveValues;
    for (size_t i = 0; i < modSourceCount(); ++i)
    {
        const std::string key = modSourceTable()[i].key;
        if (key == "macro1" || key == "macro2" || key == "macro3" || key == "mod_wheel" || key == "slide" || key == "pitch_wheel")
            std::cout << "live " << key << " = " << live.source[i] << '\n';
    }
    std::cout << "voices = " << live.activeVoices << '\n';
}

bool endOfCommand (std::istream& args)
{
    return (args >> std::ws).eof();
}

bool execute (Rig& rig, const std::string& command, std::istream& args)
{
    if (command == "show" && endOfCommand (args))
    {
        show (rig);
        return true;
    }
    if (command == "set")
    {
        std::string key;
        float value;
        if (!(args >> key >> value) || ! std::isfinite (value) || ! endOfCommand (args))
            return false;
        const int i = Instance::idx (key);
        if (i < 0)
            return false;
        rig.inst.setPlain (i, value);
    }
    else if (command == "device")
    {
        std::string name;
        if (!(args >> name) || (name != "xl" && name != "key61") || ! endOfCommand (args))
            return false;
        synthyboy_mpc::ui::QGroup::setWideDevice (name == "xl");
    }
    else if (command == "group")
    {
        int group;
        if (!(args >> group) || group < MasterUi::kFirstTuningGroup || group >= MasterUi::kMaxGroups || ! endOfCommand (args))
            return false;
        rig.ui.setActiveGroup (group);
    }
    else if (command == "q")
    {
        int slot;
        float normalised;
        if (!(args >> slot >> normalised) || slot < 1 || slot > synthyboy_mpc::QRouter::kCount
            || ! std::isfinite (normalised) || normalised < 0 || normalised > 1 || ! endOfCommand (args))
            return false;
        if (rig.inst.bank.target (slot - 1) < 0)
        {
            std::cout << "Q" << slot << " has no target\n";
            return true;
        }
        rig.inst.bank.hostWrite (slot - 1, normalised, false,
                                [&] (int i, float value) { rig.inst.writeParam (i, value); }, rig.now);
    }
    else if (command == "midi")
    {
        std::array<uint8_t, 3> bytes {};
        int count = 0;
        args >> std::hex;
        while (! endOfCommand (args))
        {
            unsigned byte;
            if (count == static_cast<int> (bytes.size()) || !(args >> byte) || byte > 255 || (count > 0 && byte > 127))
                return false;
            bytes[count++] = static_cast<uint8_t> (byte);
        }
        Event event;
        if (! translateMidiMessage (bytes.data(), count, 0, event))
            return false;
        rig.inst.process (&event);
    }
    else
        return false;

    // Let the engine publish the post-event values and the page refresh its Q targets.
    rig.inst.process();
    rig.refresh();
    return true;
}
} // namespace

int main()
{
    Rig rig (2); // Master Tuning sub-tab, through the real page update.
    synthyboy_mpc::ui::QGroup::setWideDevice (true);
    rig.inst.process();
    rig.refresh();
    std::cout << "Tuning & MPE simulator. Commands: show, set <key> <plain>, midi <hex bytes>,\n"
                 "device <xl|key61>, group <5..8>, q <slot> <0..1>, quit.\n";
    bool ok = true;
    for (std::string line; std::getline (std::cin, line);)
    {
        std::istringstream args (line);
        std::string command;
        if (!(args >> command) || command.front() == '#')
            continue;
        if (command == "quit" && endOfCommand (args))
            break;
        if (! execute (rig, command, args))
        {
            std::cerr << "Invalid command: " << line << '\n';
            ok = false;
        }
    }
    return ok ? 0 : 1;
}
