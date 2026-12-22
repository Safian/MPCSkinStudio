// SynthyBoy - MPC overlay: the clock of the GPU while the picture moves. The GPUs of the MPCs are under a devfreq governor (the Key 61: simple_ondemand, 100 .. 600 MHz) that lowers the clock when the load is
// low: a picture that needs 2 ms at 600 MHz then takes 10 ms at 100 MHz, the clock changes cost a stall of tens of milliseconds, and the animation misses its slots. While pictures are produced
// continuously the plugin raises the LOWEST clock the governor may use (min_freq) to a moderate one and puts it back when the picture rests; the governor still goes up when it needs to. The level it was
// at is kept in a file, so a run that died raised does not leave the machine raised. Plain file operations in a directory that tests can fake.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdio>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <dirent.h>
#include <unistd.h>

#include "../kit/branding.h"
#include "../safe_file.h"

namespace synthyboy_mpc { namespace overlay {

// Same discovery for the clock hint and read-only diagnostics. No writes or
// governor changes are made by the lookup itself.
template<class Accept>
inline std::string findGpuDevfreq(const std::string& root,Accept accept)
{
    std::string result;
    if(DIR* d=::opendir(root.c_str()))
    {
        while(const dirent* e=::readdir(d))
        {
            const std::string n=e->d_name;
            if(n.empty()||n[0]=='.'||n.find("gpu")==std::string::npos)continue;
            const std::string p=root+"/"+n;
            if(accept(p)){result=p;break;}
        }
        ::closedir(d);
    }
    return result;
}
inline long readGpuFrequency(const std::string& root="/sys/class/devfreq")
{
    long hz=-1;
    findGpuDevfreq(root,[&](const std::string& p){return safefile::readInt((p+"/cur_freq").c_str(),hz)&&hz>0;});
    return hz>0?hz:-1;
}

// Rockchip devfreq load may be an integer percent or "28@300000000Hz".
// Do not infer utilisation from frequency, or report zero for an absent node.
inline int parseGpuLoad(const char* text) noexcept
{
    if(!text)return -1;
    while(std::isspace(static_cast<unsigned char>(*text)))++text;
    if(!std::isdigit(static_cast<unsigned char>(*text)))return -1;
    char* end=nullptr;errno=0;const auto n=std::strtol(text,&end,10);
    if(errno||n<0||n>100)return -1;
    if(*end=='%')++end;
    else if(*end=='@')
    {
        const char* freq=++end;if(!std::isdigit(static_cast<unsigned char>(*freq)))return -1;
        while(std::isdigit(static_cast<unsigned char>(*end)))++end;
        if(end[0]!='H'||end[1]!='z')return -1;
        end+=2;
    }
    while(std::isspace(static_cast<unsigned char>(*end)))++end;
    return *end? -1:static_cast<int>(n);
}
inline int readGpuLoad(const std::string& root="/sys/class/devfreq")
{
    int percent=-1;
    findGpuDevfreq(root,[&](const std::string& p){
        char text[128]{};
        if(safefile::readSmall((p+"/load").c_str(),text,sizeof text)<=0)return false;
        percent=parseGpuLoad(text);return percent>=0;
    });
    return percent;
}

class GpuClock
{
public:
    /** The file that keeps the min_freq an earlier run raised (the branding of the plugin: kit/branding.h; SynthyBoy: /tmp/synthyboy-overlay-gpu-minfreq.orig). */
    static std::string defaultStateFile() { return mpckit::tmpFile ("overlay-gpu-minfreq.orig"); }
    explicit GpuClock (std::string devfreqRoot = "/sys/class/devfreq", std::string stateFile = defaultStateFile(), long long wantHz = 300000000LL)
        : root_ (std::move (devfreqRoot)), state_ (std::move (stateFile)), wantHz_ (wantHz) {}
    ~GpuClock() { release(); }
    GpuClock (const GpuClock&) = delete;
    GpuClock& operator= (const GpuClock&) = delete;

    /** Finds the node of the GPU (a directory of the devfreq root with "gpu" in its name that has min_freq and available_frequencies) and the clock to raise to: the lowest available one that is at least
        wantHz and below the highest. A min_freq that an earlier run left raised (the state file) is put back first. false: no such node (nothing is done). */
    bool open()
    {
        if (opened_)
            return ! node_.empty();
        opened_ = true;
        node_=findGpuDevfreq(root_,[](const std::string& p){
            return ::access((p+"/min_freq").c_str(),W_OK)==0&&::access((p+"/available_frequencies").c_str(),R_OK)==0;
        });
        if (node_.empty())
            return false;
        // the clocks the GPU offers (a sysfs file: at most 4 KB of it are read); every number written into min_freq below is one of these (a file in /tmp must not choose what goes into sysfs)
        std::vector<long long> f;
        {
            char text[4096];
            if (safefile::readSmall ((node_ + "/available_frequencies").c_str(), text, sizeof text) > 0)
                for (const char* at = text; *at != '\0';)
                {
                    char* end = nullptr;
                    const long long v = std::strtoll (at, &end, 10);
                    if (end == at)
                        break;
                    f.push_back (v);
                    at = end;
                }
        }
        long long old = 0;
        if (long n = 0; safefile::readInt (state_.c_str(), n) && n > 0)
            old = n;
        if (old > 0)
        {
            if (std::find (f.begin(), f.end(), old) != f.end())
                write (old);   // the run before this one died with the clock raised
            ::unlink (state_.c_str());
        }
        std::sort (f.begin(), f.end());
        raisedHz_ = 0;
        // a moderate level: at least wantHz and at least half of the highest clock (the Key 61: 100 .. 600 MHz -> 300; the XL: 300 .. 1000 MHz, its lowest is 300 -> 500)
        const long long floorHz = f.empty() ? wantHz_ : std::max (wantHz_, f.back() / 2);
        for (size_t i = 0; i + 1 < f.size(); ++i)
            if (f[i] >= floorHz)
            {
                raisedHz_ = f[i];
                break;
            }
        if (raisedHz_ == 0 && f.size() >= 2)
            raisedHz_ = f[f.size() - 2];
        if (raisedHz_ == 0)
            node_.clear();
        return ! node_.empty();
    }

    /** true: min_freq is raised (the level before is remembered and written to the state file); false: put back. Does nothing when there is no node. */
    void boost (bool on)
    {
        if (! open() || on == boosted_)
            return;
        if (on)
        {
            long cur = 0;
            if (! safefile::readInt ((node_ + "/min_freq").c_str(), cur) || cur <= 0 || cur >= raisedHz_)
                return;   // unreadable, or already at least that high: not ours to change
            saved_ = cur;
            char text[32];
            const int len = std::snprintf (text, sizeof text, "%lld\n", saved_);
            if (safefile::writeSmall (state_.c_str(), text, static_cast<size_t> (len)))
                if (write (raisedHz_))
                    boosted_ = true;
        }
        else
            release();
    }
    void release()
    {
        if (! boosted_)
            return;
        write (saved_);
        ::unlink (state_.c_str());
        boosted_ = false;
    }
    bool boosted() const noexcept { return boosted_; }
    long long raisedHz() const noexcept { return raisedHz_; }
    const std::string& node() const noexcept { return node_; }

private:
    bool write (long long hz) const
    {
        std::ofstream out (node_ + "/min_freq");
        out << hz << "\n";
        return static_cast<bool> (out);
    }
    std::string root_, state_, node_;
    long long wantHz_, raisedHz_ = 0, saved_ = 0;
    bool opened_ = false, boosted_ = false;
};

}} // namespace synthyboy_mpc::overlay
