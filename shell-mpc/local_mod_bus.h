// SynthyBoy - in-process modulation endpoints with explicit instance identity.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "external_matrix.h"
#include <map>
#include <climits>

namespace synthyboy_mpc {
// Only background/display threads take this lock. An endpoint is removed
// before its PluginInstance can be destroyed (or on a stuck close).
class LocalModBus
{
    struct Node
    {
        std::function<float(int)> get;
        std::function<bool(int,float,uint64_t)> set;
        std::function<uint64_t()> generation;
        std::function<std::string()> label;
        std::string identity;
        std::function<bool(uint64_t,const std::function<bool()>&)> sourceGuard;
    };
    struct Registry
    {
        std::mutex mutex;
        std::map<int,Node> nodes;
        int next=129;
        const std::string session=std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    };
    static Registry& registry(){static Registry r;return r;}
    static std::string clean(std::string s)
    {for(char& c:s)if(c=='"'||static_cast<unsigned char>(c)<32||c==127)c=' ';return s.substr(0,255);}
    static std::string token(const Node& n,int id,uint64_t generation)
    {return n.identity+":"+std::to_string(id)+":"+std::to_string(generation);}
    static bool parameter(int i)
    {return i>=0&&i<static_cast<int>(synthyboy::paramCount())&&(synthyboy::paramTable()[i].flags&synthyboy::kParamModulatable)!=0;}
    static std::string tracks(const std::vector<BridgeEntry>& remote)
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        std::ostringstream out;size_t count=0;
        for(const auto& e:remote)if(e.id<=128)
        {
            out<<"TRACK n="<<e.id<<" type="<<clean(e.type);
            if(e.type=="plugin")out<<" plugin=\""<<clean(e.name)<<'"';
            out<<'\n';++count;
        }
        for(const auto& [id,n]:r.nodes)
        {
            const auto generation=n.generation();if(generation==UINT64_MAX)continue;
            out<<"TRACK n="<<id<<" type=local plugin=\"SynthyBoy #"<<id-128
               <<" "<<clean(n.label()).substr(0,80)<<" "<<token(n,id,generation)<<"\"\n";++count;
        }
        out<<"END count="<<count<<'\n';return out.str();
    }
public:
    static int attach(std::function<float(int)> get,std::function<bool(int,float,uint64_t)> set,
                      std::function<uint64_t()> generation,std::function<std::string()> label,
                      std::function<bool(uint64_t,const std::function<bool()>&)> sourceGuard={})
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        if(r.next==INT_MAX)return 0;
        const int id=r.next++;
        r.nodes.emplace(id,Node{std::move(get),std::move(set),std::move(generation),std::move(label),r.session+"-"+std::to_string(id),std::move(sourceGuard)});return id;
    }
    static std::string identity(int id)
    {
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        auto it=r.nodes.find(id);return it==r.nodes.end()?std::string{}:it->second.identity;
    }
    static bool restoreIdentity(int id,const std::string& key)
    {
        if(!validLocalIdentity(key))return false;
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        auto it=r.nodes.find(id);if(it==r.nodes.end())return false;
        for(const auto& [other,n]:r.nodes)if(other!=id&&n.identity==key)return false;
        it->second.identity=key;return true;
    }
    static void detach(int id)
    {auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);r.nodes.erase(id);}
    // Local catalogue and operations share the external bridge's request
    // vocabulary so the existing native target picker and writer are reused.
    // No Unix socket, host focus or track-number guessing for local routes.
    static std::string rpc(const std::string& path,const std::string& cmd,bool list)
    {
        if(path!=kLocalBridgePath)
        {
            if(cmd=="hello\n"){auto reply=bridgeRpc(path,cmd,list);return bridgeProject(reply)>=0?reply:"OK ready=1 project=1\n";}
            if(cmd=="tracks\n")return tracks(bridgeEntries(bridgeRpc(path,cmd,list),true,false));
            return bridgeRpc(path,cmd,list);
        }
        if(cmd=="hello\n")return "OK ready=1 project=1\n";
        if(cmd=="tracks\n")return tracks({});
        std::istringstream in(cmd);in.imbue(std::locale::classic());
        std::string verb,kind;int id=-1,index=-1;
        if(!(in>>verb>>id>>kind)||kind!="local")return "ERR target\n";
        auto& r=registry();std::lock_guard<std::mutex> g(r.mutex);
        const auto it=r.nodes.find(id);if(it==r.nodes.end())return "ERR instance gone\n";
        const auto& node=it->second;
        if(verb=="params")
        {
            std::ostringstream out;int count=0;
            for(int i=0;i<static_cast<int>(synthyboy::paramCount());++i)if(parameter(i))
            {out<<"PARAM index="<<i<<" name=\""<<clean(synthyboy::paramTable()[i].name)<<"\" automatable=1\n";++count;}
            out<<"END count="<<count<<'\n';return out.str();
        }
        if(!(in>>index)||!parameter(index))return "ERR parameter\n";
        if(verb=="get")
        {
            const auto v=node.get(index);if(!std::isfinite(v)||v<0||v>1)return "ERR value\n";
            std::ostringstream out;out.imbue(std::locale::classic());out<<"OK value="<<v<<'\n';return out.str();
        }
        if(verb=="set")
        {
            float value=0;std::string guard;int source=0;uint64_t sourceGeneration=UINT64_MAX;
            if(!(in>>value>>guard>>source>>sourceGeneration)||source==id||sourceGeneration==UINT64_MAX||r.nodes.find(source)==r.nodes.end()||r.nodes.at(source).generation()!=sourceGeneration||!std::isfinite(value)||value<0||value>1)return "ERR value\n";
            const auto generation=node.generation();
            if(generation==UINT64_MAX||guard!=token(node,id,generation))return "ERR instance changed\n";
            const auto& from=r.nodes.at(source);
            const auto write=[&]{return node.set(index,value,generation);};
            // Production endpoints hold the source state lock (try only) until
            // the target write finishes; tests may supply an immutable source.
            const bool ok=from.sourceGuard?from.sourceGuard(sourceGeneration,write):(from.generation()==sourceGeneration&&write());
            if(!ok)return "ERR instance changed\n";
            return "OK\n";
        }
        return "ERR command\n";
    }
};
}
