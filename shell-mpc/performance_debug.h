// SynthyBoy - opt-in developer-only per-instance audio deadline diagnostics.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <string>

namespace synthyboy_mpc {
class PerformanceDebug
{
    static_assert(std::atomic<uint32_t>::is_always_lock_free,"audio diagnostics must be lock free");
    struct Registry
    {
        std::mutex mutex;
        std::array<PerformanceDebug*,64> instances{};
        std::atomic<bool> enabled{false};
    };
    static Registry& registry(){static Registry r;return r;}
    static constexpr int kMaxSections=64;
    std::array<std::atomic<uint32_t>,kMaxSections> sectionUs_{};
    std::array<std::atomic<uint32_t>,4> oscUs_{};
    std::atomic<uint32_t> sections_{0},contentKiB_{0};
    int slot_=-1;
    std::atomic<uint32_t> blocks_{0},late_{0},last_{0},peak_{0},voices_{0};
public:
    PerformanceDebug()
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        for(int i=0;i<static_cast<int>(r.instances.size());++i)if(!r.instances[i]){r.instances[i]=this;slot_=i;break;}
    }
    ~PerformanceDebug()
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        if(slot_>=0)r.instances[slot_]=nullptr;
    }
    PerformanceDebug(const PerformanceDebug&)=delete;
    PerformanceDebug& operator=(const PerformanceDebug&)=delete;
    static void enable(bool enabled)noexcept{registry().enabled.store(enabled,std::memory_order_relaxed);}
    bool enabled()const noexcept{return slot_>=0&&registry().enabled.load(std::memory_order_relaxed);}
    static uint64_t nowNs()noexcept
    {return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
    // Single audio writer, no allocations or locks; load is in permille of the
    // block's own audio-time deadline, not CPU utilisation of the entire MPC.
    void record(uint64_t elapsedNs,int frames,double rate,int voices)noexcept
    {
        if(frames<=0||!std::isfinite(rate)||rate<=0)return;
        const auto ratio=static_cast<double>(elapsedNs)*rate/(1.0e6*frames);
        const auto load=static_cast<uint32_t>(std::clamp(ratio,0.0,1000000.0));
        last_.store(load,std::memory_order_relaxed);
        const auto old=peak_.load(std::memory_order_relaxed);
        if(load>old)peak_.store(load,std::memory_order_relaxed);
        if(ratio>1000)late_.fetch_add(1,std::memory_order_relaxed);
        voices_.store(static_cast<uint32_t>(std::max(voices,0)),std::memory_order_relaxed);
        blocks_.fetch_add(1,std::memory_order_relaxed);
    }
    void setContentBytes(size_t bytes) noexcept {contentKiB_.store(static_cast<uint32_t>(std::min<size_t>(bytes/1024,UINT32_MAX)),std::memory_order_relaxed);}
    void recordSection(int index,double ms) noexcept
    {
        if(index<0||index>=kMaxSections||!std::isfinite(ms)||ms<0)return;
        sectionUs_[index].store(static_cast<uint32_t>(std::min(ms*1000.0,1000000000.0)),std::memory_order_relaxed);
        sections_.store(static_cast<uint32_t>(index+1),std::memory_order_relaxed);
    }
    void recordOsc(int osc,double ms) noexcept
    {if(osc>=0&&osc<4&&std::isfinite(ms)&&ms>=0)oscUs_[osc].store(static_cast<uint32_t>(std::min(ms*1000.0,1000000000.0)),std::memory_order_relaxed);}
    static std::string report(const char*(*sectionName)(int) noexcept=nullptr)
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        std::ostringstream out;
        out<<"perf_debug_enabled: "<<r.enabled.load(std::memory_order_relaxed)<<'\n';
        if(!r.enabled.load(std::memory_order_relaxed))return out.str();
        for(size_t i=0;i<r.instances.size();++i)if(const auto* p=r.instances[i])
        {
            out<<"perf_instance_"<<i<<": blocks="<<p->blocks_.load()<<" deadline_overruns="<<p->late_.load()
               <<" last_permille="<<p->last_.load()<<" peak_permille="<<p->peak_.load()<<" active_voices="<<p->voices_.load()<<" content_estimate_kib="<<p->contentKiB_.load()<<'\n';
            if(p->sections_.load(std::memory_order_relaxed))for(size_t j=0;j<4;++j)out<<"perf_osc_"<<i<<"_"<<j<<": render_us="<<p->oscUs_[j].load(std::memory_order_relaxed)<<'\n';
            if(sectionName)for(uint32_t j=0;j<p->sections_.load(std::memory_order_relaxed)&&j<kMaxSections;++j)
                out<<"perf_section_"<<i<<"_"<<j<<": us="<<p->sectionUs_[j].load(std::memory_order_relaxed)<<" name="<<sectionName(static_cast<int>(j))<<'\n';
        }
        return out.str();
    }
};
}
