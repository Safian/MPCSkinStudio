// MpcKit - the DISPLAY THREAD of a plugin: a normal-priority thread (never the audio thread) that tells the host what changed since the last look - a parameter a overlay page wrote, a Q proxy whose
// target moved, the instance frame of "Overlay Instance", a live display value - with audioMasterAutomate / audioMasterUpdateDisplay. The plugin REGISTERS its features; the class runs them in order once
// a tick, each inside a PollGuard (shell-mpc/poll_guard.h): an exception is caught, counted, written to the status file and, five times in a row, switches that feature off - it never leaves the thread
// (std::terminate would end the MPC application). The thread waits on the idle period kPeriod; a publish WAKES it (WakeSignal::wake, any thread, real-time safe), so what a page change publishes is reported within about kMinTickGap instead of waiting out the period.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//     mpckit::DisplayThread display (this, "my-display");
//     display.add ("overlay report", [&] { ... audioMasterAutomate ... });
//     display.add ("Q proxies", [&] { qBank.poll (reportQ, reportReal, groupChanged); });
//     thread = std::thread ([&] { display.run ([&] { return stop.load(); }, [&] { return hostKnows.load(); }); });
//
// WHY THE TWO CALLBACKS OF run (): `stop` ends the thread (checked after every sleep, so a stop is answered within one period); `ready` says the host has called the plugin at least once (before that the host may
// not hold the effect's pointer yet: no callback into it): while it is false the tick is skipped and the grid goes on.
//
// THREADS. add / addUnguarded before run (); run () on the display thread only.
//
// NO DEPENDENCY on the synthesizer engine of SynthyBoy.
#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include "../poll_guard.h"
#include "../thread_policy.h"

namespace mpckit {

/** The wake-up of a waiting thread by any other thread, including the audio thread: wake () is one atomic exchange and, only when no wake is pending yet, one write () of a byte to a non-blocking pipe (no lock, no
    allocation, no wait; write () is async-signal-safe). The waiter polls the read end with a timeout. POSIX only (Linux and macOS alike), so the Mac host tests run the same code as the device. A pipe that could not
    be created leaves wake () a no-op and wait () a plain sleep until the deadline. */
class WakeSignal
{
public:
    WakeSignal()
    {
        int fds[2];
        if (::pipe (fds) != 0)
            return;
        for (int fd : fds)
        {
            ::fcntl (fd, F_SETFL, ::fcntl (fd, F_GETFL, 0) | O_NONBLOCK);
            ::fcntl (fd, F_SETFD, FD_CLOEXEC);
        }
        readFd_ = fds[0];
        writeFd_ = fds[1];
    }
    ~WakeSignal()
    {
        if (readFd_ >= 0) ::close (readFd_);
        if (writeFd_ >= 0) ::close (writeFd_);
    }
    WakeSignal (const WakeSignal&) = delete;
    WakeSignal& operator= (const WakeSignal&) = delete;

    /** The thread that runs the ticks marks itself while a tick runs: a wake made inside a tick is ignored (the later features of that tick already see what was published, and a self-wake would make the thread tick back to back). */
    static bool& inTick() noexcept { static thread_local bool flag = false; return flag; }

    /** Any thread. Whatever the caller published before this call is visible to the waiter once wait () returns true. */
    void wake() noexcept
    {
        if (writeFd_ < 0 || inTick() || pending_.exchange (true, std::memory_order_acq_rel))
            return;
        const char byte = 1;
        (void) ::write (writeFd_, &byte, 1);   // a full pipe cannot happen: at most one byte is in it per pending flag
    }

    /** The waiting thread only: waits until a wake or `deadline`; true when woken. A wake that arrived before the call returns at once. */
    bool wait (std::chrono::steady_clock::time_point deadline) noexcept
    {
        for (;;)
        {
            const auto left = std::chrono::duration_cast<std::chrono::microseconds> (deadline - std::chrono::steady_clock::now()).count();
            const int ms = left <= 0 ? 0 : static_cast<int> ((left + 999) / 1000);
            pollfd p { readFd_, POLLIN, 0 };
            const int r = readFd_ >= 0 ? ::poll (&p, 1, ms) : ::poll (nullptr, 0, ms);
            if (r > 0)
            {
                char buf[16];
                while (::read (readFd_, buf, sizeof buf) > 0) {}
                pending_.store (false, std::memory_order_seq_cst);   // AFTER the drain: a wake that came before this store is covered by the tick that follows this return, one that comes after writes a new byte
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
        }
    }

private:
    int readFd_ = -1, writeFd_ = -1;
    std::atomic<bool> pending_ { false };
};

class DisplayThread
{
public:
    /** The idle period: with no publish the thread ticks this often (the LFO cursor feature, which asked for a short period while a voice sounded, is gone). */
    static constexpr std::chrono::milliseconds kPeriod { 100 };
    /** The shortest gap between two ticks: a publish wakes the thread at once, but a host that writes parameters continuously gets at most one tick per gap (250 a second), not one per write. 4 ms is a quarter of one 60 Hz display frame (16.7 ms): the wait is below what a page change shows, and the tick rate stays bounded. */
    static constexpr std::chrono::milliseconds kMinTickGap { 4 };

    /** `owner` tells the instances apart in the status file, `threadName` is the name of the thread (at most 15 characters on Linux). */
    DisplayThread (const void* owner, const char* threadName, WakeSignal* signal = nullptr) : owner_ (owner), name_ (threadName), signal_ (signal != nullptr ? signal : &ownSignal_) {}

    /** A publish: any thread, real-time safe (WakeSignal::wake). The next tick runs within kMinTickGap, not at the end of the period. */
    void wake() noexcept { signal_->wake(); }

    /** A feature: `tick` runs inside a PollGuard named `name` once per tick, in the order the features were added. */
    void add (const char* name, std::function<void()> tick)
    {
        features_.push_back (std::make_unique<Feature> (name, owner_, std::move (tick)));
    }
    /** A step that is not guarded (it cannot throw, or catches for itself): runs in its place in the order. */
    void addUnguarded (std::function<void()> tick) { features_.push_back (std::make_unique<Feature> (nullptr, owner_, std::move (tick))); }


    /** The thread's whole life: own scheduling (normal policy, nice 0: not lower than normal, because this thread holds host locks while it is inside a callback), then ticks until `stop` returns true: one at the end of every idle period, and one
        after every wake (at least kMinTickGap after the previous tick). */
    void run (const std::function<bool()>& stop, const std::function<bool()>& ready)
    {
        using Clock = std::chrono::steady_clock;
        synthyboy_mpc::useNormalScheduling (0, name_);
        auto next = Clock::now();
        auto lastTick = Clock::now() - kMinTickGap;
        while (! stop())
        {
            next += kPeriod;
            auto now = Clock::now();
            if (next < now)
                next = now;   // a tick that was late (a host call blocked): no catch-up burst of calls, one tick now and the grid goes on from here
            const bool woken = signal_->wait (next);
            if (stop())
                break;
            now = Clock::now();
            if (woken)
            {
                if (now - lastTick < kMinTickGap)
                    std::this_thread::sleep_for (kMinTickGap - (now - lastTick));
                now = Clock::now();
                next = now;   // the idle period starts again from this tick
            }
            if (! ready())
                continue;
            lastTick = now;
            tick();
        }
    }

    /** One tick: every feature once, in order (run () does it; the tests do it without a thread). */
    void tick()
    {
        WakeSignal::inTick() = true;
        struct Leave { ~Leave() { WakeSignal::inTick() = false; } } leave;
        for (const std::unique_ptr<Feature>& f : features_)
        {
            if (f->guarded)
                f->guard.run (f->fn);
            else
                f->fn();
        }
    }

    /** How often feature `index` (in the order added) failed, and whether it is switched off (for the tests and the status). */
    long failures (size_t index) const noexcept { return index < features_.size() ? features_[index]->guard.failures : 0; }
    bool off (size_t index) const noexcept { return index < features_.size() && features_[index]->guard.off; }

private:
    struct Feature
    {
        Feature (const char* featureName, const void* owner, std::function<void()> tickFn) : guarded (featureName != nullptr), guard (featureName != nullptr ? featureName : "", owner), fn (std::move (tickFn)) {}
        bool guarded;
        synthyboy_mpc::PollGuard guard;
        std::function<void()> fn;
    };

    const void* owner_;
    const char* name_;
    WakeSignal ownSignal_;
    WakeSignal* signal_;
    std::vector<std::unique_ptr<Feature>> features_;
};

} // namespace mpckit
