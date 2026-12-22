// SynthyBoy - pure external modulation catalog and mapping contract.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "synthyboy/modulation.h"
#include "synthyboy/shapes/shape.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
namespace synthyboy_mpc {
inline constexpr const char* kLocalBridgePath="@synthyboy-local";
inline constexpr unsigned kLocalBridgeProject=1;
inline std::string localTargetIdentity(const std::string& name)
{
    const auto space=name.find_last_of(' ');if(space==std::string::npos)return {};
    const auto colon=name.find(':',space+1);if(colon==std::string::npos||colon==space+1)return {};
    return name.substr(space+1,colon-space-1);
}
inline bool validLocalIdentity(const std::string& id) noexcept
{
    if(id.empty()||id.size()>64)return false;
    for(char c:id)if((c<'0'||c>'9')&&c!='-')return false;
    return true;
}
enum class ExternalBlock { None, Busy, Cycle };
struct BridgeEntry { int id = -1; std::string name, type; };
struct BridgeCatalog
{
    int track = 0; // 0 = tracks, otherwise parameters of this track
    std::string target, status;
    unsigned project = 0;
    bool ready = false;
    std::vector<BridgeEntry> entries;
};
// Host discovery names the plugin program, but does not expose the source
// VST instance's stable track identity. Every discovered SynthyBoy track is
// therefore a possible producer of an external route. An edge into that set
// could be a self-loop, even if a different instance is currently selected.
// Fail closed rather than allow an unprovable acyclic feedback graph.
inline bool externalMayFeedProducer(const std::string& type,const std::string& name)
{
    if(type!="plugin")return false;
    std::string key;for(unsigned char c:name)if(std::isalnum(c))key+=static_cast<char>(std::tolower(c));
    return key.find("synthyboy")!=std::string::npos;
}
inline bool externalSourceSupported(int choice) noexcept
{ if(choice<1||choice>static_cast<int>(synthyboy::modSourceCount()))return false;const auto* k=synthyboy::modSourceTable()[choice-1].key;return !std::strncmp(k,"macro",5)||!std::strncmp(k,"lfo",3)||!std::strncmp(k,"rlfo",4)||!std::strncmp(k,"env",3); }
inline float externalUnit(float value,bool bipolar) noexcept
{ return std::clamp(bipolar?(value+1)*0.5f:value,0.0f,1.0f); }
// Only conventional LFOs are converted to signed values by writeReadout.
// Random LFOs already carry the engine's normalized coordinate.
inline bool externalReadoutBipolar(int choice) noexcept
{
    return choice >= 1 && choice <= synthyboy::kNumModSources && synthyboy::modSourceTable()[choice - 1].signedReadout;
}
inline bool externalDelayOpen(float age,float ms,float beats,bool sync,double bpm) noexcept
{
    if(sync&&beats>0&&(!std::isfinite(bpm)||bpm<=0))return false;
    const double delay=sync?(beats>0?beats*60.0/bpm:0.0):ms*0.001;
    return delay<=0||(std::isfinite(age)&&age>=0&&age>=delay);
}
inline float externalShape(float unit,float power) noexcept
{ return synthyboy::shapes::powerScale(unit,-power); }
inline float externalAux(float unit,float power,bool invert,float scale) noexcept
{
    const auto value=externalShape(unit,power);
    return (invert?1-value:value)*std::clamp(scale,0.0f,2.0f);
}
inline float externalSlew(float held,float value,float riseMs,float fallMs,float seconds) noexcept
{
    const float ms=value>held?riseMs:fallMs;
    if(!(ms>0))return value;
    return held+(value-held)*(-std::expm1(-std::max(seconds,0.0f)*2302.585f/ms));
}
inline float externalOffset(float source,bool sourceBipolar,bool routeBipolar,float amount) noexcept
{
    if(!std::isfinite(source)||!std::isfinite(amount))return NAN;
    const float u=externalUnit(source,sourceBipolar);
    return (routeBipolar?(u*2-1):u)*std::clamp(amount,-2.0f,2.0f);
}
inline float externalDepth(float source,bool sourceBipolar,bool routeBipolar,float amount,float base) noexcept
{ return std::clamp(base + externalOffset(source,sourceBipolar,routeBipolar,amount),0.0f,1.0f); }
}
