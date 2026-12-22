// SynthyBoy - external Mod Matrix discovery and control-rate transport.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "external_matrix_model.h"
#include "mod_slot_edits.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <locale>
#include <sstream>
#include <string>
#include <utility>
#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include "synthyboy/content_state.h"
#include <future>
#include <functional>
#include <cerrno>
#include <mutex>
#include <vector>
#include <array>
#include <memory>
#include <poll.h>
#include <limits>

namespace synthyboy_mpc {
inline std::string bridgeField (const std::string& line, const char* key)
{
    // Tokenise outside quoted text: names can themselves contain " value=".
    size_t p=line.find(' ');
    while(p!=std::string::npos&&p<line.size())
    {
        p=line.find_first_not_of(" \t",p);if(p==std::string::npos)break;
        const auto eq=line.find('=',p),end=line.find_first_of(" \t\r\n",p);
        if(eq==std::string::npos||(end!=std::string::npos&&eq>=end)){p=end;continue;}
        const bool match=line.compare(p,eq-p,key)==0;
        p=eq+1;if(p>=line.size())break;
        if(line[p]=='"')
        {const auto e=line.find('"',p+1);if(e==std::string::npos)return {};if(match)return line.substr(p+1,e-p-1);p=e+1;}
        else
        {const auto e=line.find_first_of(" \t\r\n",p);if(match)return line.substr(p,e-p);p=e;}
    }
    return {};
}
inline int bridgeNumber (const std::string& s)
{
    if (s.empty() || s.size()>10) return -1;
    uint64_t n=0; for(char c:s) { if(c<'0'||c>'9') return -1; n=n*10+c-'0'; if(n>2147483647L) return -1; } return static_cast<int>(n);
}
inline std::vector<BridgeEntry> bridgeEntries (const std::string& response, bool tracks, bool plugin)
{
    std::vector<BridgeEntry> out; std::istringstream lines(response); std::string line; int count=0;
    while(std::getline(lines,line))
    {
        if(line.compare(0,4,"END ")==0)
            return bridgeNumber(bridgeField(line,"count"))==count&&lines.peek()==EOF?out:std::vector<BridgeEntry>{};
        if (tracks ? line.compare(0,6,"TRACK ")!=0 : line.compare(0,6,"PARAM ")!=0) return {};
        if(++count>4096)return {};
        BridgeEntry e; e.id=bridgeNumber(bridgeField(line,tracks?"n":plugin?"index":"id"));
        if(e.id < (tracks?1:0) || (!tracks&&e.id>65535)) continue;
        if(tracks) { e.type=bridgeField(line,"type"); e.name=(e.type=="plugin"||e.type=="local")?bridgeField(line,"plugin"):e.type; if(e.type=="none" || e.type=="other" || (e.id>128)!=(e.type=="local")) continue; }
        else { e.name=bridgeField(line,"name"); if(plugin && bridgeField(line,"automatable")!="1") continue; }
        if(e.name.empty() || e.name.size()>255) continue;
        if(std::none_of(out.begin(),out.end(),[&](const auto& v){return v.id==e.id;})) out.push_back(std::move(e));
    }
    return {};
}
// Single bounded request on a worker, never from the display or audio callback.
inline std::string bridgeRpc (const std::string& path, const std::string& command, bool list=false)
{
#if defined(__linux__) || defined(__APPLE__)
    const int fd=::socket(AF_UNIX,SOCK_STREAM,0); if(fd<0) return {};
    struct Close { int fd; ~Close(){::close(fd);} } close{fd};
    if(::fcntl(fd,F_SETFL,O_NONBLOCK)<0 || ::fcntl(fd,F_SETFD,FD_CLOEXEC)<0) return {};
#if defined(__APPLE__)
    int one=1; if(::setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one)<0) return {};
#endif
    sockaddr_un addr{}; addr.sun_family=AF_UNIX; if(path.size()>=sizeof addr.sun_path) return {};
    std::memcpy(addr.sun_path,path.c_str(),path.size()+1);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(750);
    auto wait=[&](short events){
        while(std::chrono::steady_clock::now()<deadline)
        {
            pollfd p{fd,events,0};const int n=::poll(&p,1,20);
            if(n>0)return (p.revents&events)!=0;
            if(n<0&&errno!=EINTR)return false;
        }
        return false;
    };
    if(::connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof addr)!=0)
    {
        if(errno!=EINPROGRESS||!wait(POLLOUT))return {};
        int err=0;socklen_t len=sizeof err;
        if(::getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&len)!=0||err!=0)return {};
    }
    int flags=MSG_DONTWAIT;
#if defined(__linux__)
    flags|=MSG_NOSIGNAL;
#endif
    size_t sent=0;
    while(sent<command.size()&&wait(POLLOUT))
    {
        const auto n=::send(fd,command.data()+sent,command.size()-sent,flags);
        if(n>0)sent+=static_cast<size_t>(n);
        else if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR))return {};
    }
    if(sent!=command.size())return {};
    std::string response;
    while(response.size()<1024*1024&&wait(POLLIN))
    {
        char buf[4096];auto n=::recv(fd,buf,sizeof buf,MSG_DONTWAIT);
        if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR))continue;
        if(n<=0)return {};
        response.append(buf,static_cast<size_t>(n));
        if(response.size()>1024*1024)return {};
        if(response.back()=='\n')
        {
            if(!list||response.compare(0,4,"ERR ")==0)return response;
            const size_t end=response.size()>1?response.rfind('\n',response.size()-2):std::string::npos;
            const size_t start=end==std::string::npos?0:end+1;
            if(response.compare(start,10,"END count=")==0)return response;
        }
    }
#else
    (void)path;(void)command;(void)list;
#endif
    return {};
}
using BridgeRpc = std::function<std::string(const std::string&,const std::string&,bool)>;
inline int bridgeProject(const std::string& reply) { return reply.compare(0,3,"OK ")==0 && bridgeField(reply,"ready")=="1" ? bridgeNumber(bridgeField(reply,"project")) : -1; }
inline BridgeCatalog discoverBridge(const std::string& path,int track,const std::string& target,const std::atomic<uint64_t>* revision=nullptr,uint64_t ticket=0,const BridgeRpc& rpc=bridgeRpc)
{
    BridgeCatalog r; r.track=track;r.target=target;r.status="BRIDGE UNAVAILABLE";
    auto cancelled=[&]{return revision&&revision->load(std::memory_order_relaxed)!=ticket;};
    if(cancelled())return r;
    int project=bridgeProject(rpc(path,"hello\n",false)); if(project<0||cancelled()) return r;
    const bool plugin=target=="plug"||target=="local";
    auto result=rpc(path,track==0?"tracks\n":plugin?"params "+std::to_string(track)+" "+target+"\n":"params\n",true);
    if(result.empty()||result.compare(0,4,"ERR ")==0||cancelled()) return r;
    if(bridgeProject(rpc(path,"hello\n",false))!=project) {r.status="PROJECT CHANGED";return r;}
    r.project=static_cast<unsigned>(project);r.ready=true;r.entries=bridgeEntries(result,track==0,plugin);
    if(track==0)r.entries.erase(std::remove_if(r.entries.begin(),r.entries.end(),[](const auto& e){return externalMayFeedProducer(e.type,e.name);}),r.entries.end());
    r.status=r.entries.empty()?"NO TARGETS":"READY";return r;
}
// Requests are posted by the overlay. Display poll starts a worker only for a
// discovery or a changed armed route. Worker captures values, never the plugin.
class ExternalMatrixBridge
{
public:
    explicit ExternalMatrixBridge(std::string path="/run/paramBridge.sock",BridgeRpc rpc=bridgeRpc):path_(std::move(path)),rpc_(std::move(rpc)){for(auto& a:active_)a.store(false,std::memory_order_relaxed);for(auto& b:blocked_)b.store(ExternalBlock::None,std::memory_order_relaxed);for(auto& a:activity_)a.store(0,std::memory_order_relaxed);}
    ~ExternalMatrixBridge(){invalidate();catalogRevision_->fetch_add(1,std::memory_order_relaxed);if(job_.valid())job_.wait();releaseClaims(true);}
    void setLocalSource(int id) noexcept {localSource_=id;}
    using Edit = ModSlotEdits::Edit;
    void request(int track,std::string target)
    { enabled_.store(true,std::memory_order_relaxed); std::lock_guard<std::mutex> g(m_); request_={track,std::move(target),true,catalogRevision_->fetch_add(1,std::memory_order_relaxed)+1}; std::atomic_store(&catalog_,std::make_shared<const BridgeCatalog>()); }
    std::shared_ptr<const BridgeCatalog> catalog() const {return std::atomic_load(&catalog_);}
    void edit(Edit e)
    {
        const int slot=e.target.slot;
        if(slot<0||slot>=synthyboy::kNumModSlots)return;
        if (e.target.valid()) enabled_.store(true,std::memory_order_relaxed);
        active_[slot].store(false,std::memory_order_release);
        activity_[slot].store(0,std::memory_order_release);
        blocked_[slot].store(ExternalBlock::None,std::memory_order_relaxed);
        edits_.post(std::move(e));
        invalidate();
    }
    ModSlotEdits::Batch pendingEdits(uint64_t generation) const {return edits_.snapshot(generation);}
    bool slotPending(int slot,uint64_t generation) const {return edits_.pending(slot,generation);}
    bool resetPending(int slot,uint64_t generation) const {return edits_.resetPending(slot,generation);}
    void acknowledgeEdits(const ModSlotEdits::Batch& batch,uint64_t generation) {edits_.acknowledge(batch,generation);}
    template<class ReadCommitted>
    synthyboy::ContentExternalTarget pendingTarget(int slot,uint64_t generation,ReadCommitted read) const
    {return edits_.target(slot,generation,read);}
    // Keep generation transition on the display thread, before arming a new generation.
    void syncGeneration(uint64_t generation)
    {
        if(generation==generation_)return;
        generation_=generation;
        for(auto& r:armed_)r={};
        for(auto& a:active_)a.store(false,std::memory_order_relaxed);
        for(auto& a:activity_)a.store(0,std::memory_order_relaxed);
        for(auto& b:blocked_)b.store(ExternalBlock::None,std::memory_order_relaxed);
        invalidate();
    }
    void invalidate() noexcept { cancellation_->fetch_add(1,std::memory_order_relaxed); }
    bool enabled() const noexcept {return enabled_.load(std::memory_order_relaxed);}
    void invalidateIfEnabled() noexcept {if(enabled_.load(std::memory_order_relaxed))invalidate();}
    void arm(const Edit& e)
    {
        if(!e.target.valid())return;
        Armed r{};r.target=e.target;r.project=e.project;r.generation=e.generation;r.active=true;
        for(const auto& x:armed_)if(x.active&&sameDestination(x,r)&&x.haveBase){r.base=x.base;r.haveBase=true;r.last=x.last;r.checked=x.checked;break;}
        blocked_[e.target.slot].store(ExternalBlock::None,std::memory_order_relaxed);
        armed_[e.target.slot]=std::move(r);
        activity_[e.target.slot].store(0,std::memory_order_relaxed);
        active_[e.target.slot].store(true,std::memory_order_release);
    }
    void disarm(int slot){if(slot>=0&&slot<64){armed_[slot]={};active_[slot].store(false,std::memory_order_release);activity_[slot].store(0,std::memory_order_relaxed);blocked_[slot].store(ExternalBlock::None,std::memory_order_relaxed);}invalidate();}
    ExternalBlock blocked(int slot)const noexcept{return slot>=0&&slot<64?blocked_[slot].load(std::memory_order_relaxed):ExternalBlock::None;}
    bool armed(int slot) const noexcept {return slot>=0&&slot<64&&active_[slot].load(std::memory_order_relaxed);}
    /** Cross-thread read of an accepted contribution; invalidation immediately makes its token obsolete. */
    bool modActive (int slot) const noexcept
    {
        if (slot < 0 || slot >= static_cast<int> (armed_.size()))
            return false;
        return active_[slot].load (std::memory_order_acquire)
            && activity_[slot].load (std::memory_order_acquire) == cancellation_->load (std::memory_order_acquire) + 1;
    }

    template<class Read>
    void poll(uint64_t generation,const synthyboy::StateContent* content,Read read)
    {
        if(!enabled_.load(std::memory_order_relaxed))return;
        syncGeneration(generation);

        if(job_.valid())
        {
            if(job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            auto result=job_.get();
            if(result.discovery) {if(result.token==catalogRevision_->load(std::memory_order_relaxed))std::atomic_store(&catalog_,std::make_shared<const BridgeCatalog>(std::move(result.catalog)));}
            else if(result.slot>=0)
            {
                const auto r=armed_[result.slot];
                if(r.active&&r.target==result.target&&result.generation==generation_&&result.token==cancellation_->load())
                    for(size_t j=0;j<armed_.size();++j)if(armed_[j].active&&sameDestination(armed_[j],r))
                    {
                        auto& member = armed_[j];
                        if (!result.ok)
                        {
                            member.active = false;
                            active_[j].store (false);
                        }
                        else
                        {
                            member.base = result.base;
                            member.haveBase = true;
                            member.last = result.value;
                            member.checked = std::chrono::steady_clock::now();
                            member.activityToken = result.token;
                            activity_[j].store (std::isfinite (result.value) && (result.activity & (uint64_t (1) << j)) != 0 ? result.token + 1 : 0, std::memory_order_release);
                        }
                    }
            }
        }
        releaseClaims(false);
        Request req; {std::lock_guard<std::mutex> g(m_);req=request_;request_.due=false;}
        if(req.due){auto rev=catalogRevision_;job_=std::async(std::launch::async,[path=req.target=="local"?std::string(kLocalBridgePath):path_,rpc=rpc_,req,rev,source=localSource_]{Result result;result.discovery=true;result.token=req.revision;result.catalog=discoverBridge(path,req.track,req.target,rev.get(),req.revision,rpc);if(req.track==0)result.catalog.entries.erase(std::remove_if(result.catalog.entries.begin(),result.catalog.entries.end(),[&](const auto& e){return e.type=="local"&&e.id==source;}),result.catalog.entries.end());return result;});return;}
        if(!content)return;
        auto now=std::chrono::steady_clock::now();if(now-lastPoll_<std::chrono::milliseconds(100))return;
        lastPoll_=now;
        for(int k=0;k<64;++k)
        {
            const auto evaluationToken = cancellation_->load (std::memory_order_acquire);
            int i=(next_+k)%64;auto& r=armed_[i];if(!r.active||slotPending(i,generation))continue;
            const auto* saved=content->externalTarget(i);if(!saved||!(*saved==r.target)||r.generation!=generation){r.active=false;active_[i].store(false);continue;}
            // Merge offsets sharing a physical destination, clamping only the sum.
            float offset=0;bool haveSignal=false;
            uint64_t activity = 0;
            for(int j=0;j<64;++j)
            {
                auto& member=armed_[j];if(!member.active||!sameDestination(member,r)||slotPending(j,generation))continue;
                const auto* route=content->externalTarget(j);
                if(!route||!(*route==member.target)||member.generation!=generation){member.active=false;active_[j].store(false);continue;}
                float signal=0,amount=0;bool sourceBi=false,routeBi=false;
                if(!read(j,signal,sourceBi,amount,routeBi))continue;
                const float delta=externalOffset(signal,sourceBi,routeBi,amount);
                if(!std::isfinite(delta))continue;
                offset+=delta;haveSignal=true;
                if (delta != 0.0f)
                    activity |= uint64_t (1) << j;
            }
            if (!r.active || !haveSignal)
            {
                for (size_t j=0;j<armed_.size();++j)
                    if (armed_[j].active && sameDestination (armed_[j], r))
                        activity_[j].store(0,std::memory_order_release);
                continue;
            }
            if (evaluationToken != cancellation_->load(std::memory_order_acquire)) return;
            const auto block=claim(r);
            if(block!=ExternalBlock::None)
            {
                const auto group=r;
                for(size_t j=0;j<armed_.size();++j)if(armed_[j].active&&sameDestination(armed_[j],group))
                {armed_[j].active=false;active_[j].store(false);blocked_[j].store(block,std::memory_order_relaxed);}
                continue;
            }
            const float target=std::clamp(r.base+offset,0.0f,1.0f);
            if (r.haveBase && r.activityToken == evaluationToken
                && std::fabs (target - r.last) < 0.001f && now - r.checked < std::chrono::seconds (2))
            {
                for (size_t j = 0; j < armed_.size(); ++j)
                    if (armed_[j].active && sameDestination (armed_[j], r))
                    {
                        activity_[j].store ((activity & (uint64_t (1) << j)) != 0 ? evaluationToken + 1 : 0, std::memory_order_release);
                        armed_[j].activityToken = evaluationToken;
                    }
                continue;
            }
            next_=(i+1)%64;lastPoll_=now;
            auto token=cancellation_;auto ticket=evaluationToken;auto copy=r;const bool changed=!r.haveBase||!std::isfinite(r.last)||std::fabs(target-r.last)>=0.001f;
            job_=std::async(std::launch::async,[path=copy.target.target=="local"?std::string(kLocalBridgePath):path_,rpc=rpc_,copy,offset,changed,activity,token,ticket,i,source=localSource_]{
                Result result;result.slot=i;result.target=copy.target;result.generation=copy.generation;result.token=ticket;result.activity=activity;
                const auto& t=copy.target;auto prefix=std::to_string(t.track)+" "+t.target+" "+std::to_string(t.parameter);
                if(token->load()!=ticket||bridgeProject(rpc(path,"hello\n",false))!=static_cast<int>(copy.project))return result;
                if(token->load()!=ticket)return result;
                auto tracks=bridgeEntries(rpc(path,"tracks\n",true),true,false);
                if(std::none_of(tracks.begin(),tracks.end(),[&](const auto& x){return x.id==t.track&&x.name==t.trackName&&!externalMayFeedProducer(x.type,x.name);}))return result;
                if(token->load()!=ticket)return result;
                float base=copy.base;
                if(t.target=="local")
                {
                    if(t.parameter<0||t.parameter>=static_cast<int>(synthyboy::paramCount()))return result;
                    const auto& info=synthyboy::paramTable()[t.parameter];
                    if(!(info.flags&synthyboy::kParamModulatable)||t.parameterName!=info.name)return result;
                }
                else
                {
                    auto params=bridgeEntries(rpc(path,t.target=="plug"?"params "+std::to_string(t.track)+" plug\n":"params\n",true),false,t.target=="plug");
                    if(std::none_of(params.begin(),params.end(),[&](const auto& x){return x.id==t.parameter&&x.name==t.parameterName;}))return result;
                }
                if(token->load()!=ticket)return result;
                if(!copy.haveBase){
                    auto reply=rpc(path,"get "+prefix+"\n",false);auto v=bridgeField(reply,"value");std::istringstream in(v);in.imbue(std::locale::classic());if(reply.compare(0,3,"OK ")!=0||!(in>>base)||!std::isfinite(base)||base<0||base>1)return result;
                    result.base=base;result.value=std::numeric_limits<float>::quiet_NaN();result.ok=true;return result;
                }
                result.base=base;result.value=std::clamp(base+offset,0.0f,1.0f);
                if(token->load()!=ticket||!std::isfinite(result.value)||bridgeProject(rpc(path,"hello\n",false))!=static_cast<int>(copy.project)||token->load()!=ticket)return result;
                if(!changed){result.ok=true;return result;}
                std::ostringstream cmd;cmd.imbue(std::locale::classic());cmd<<"set "<<prefix<<' '<<result.value;if(t.target=="local")cmd<<' '<<t.trackName.substr(t.trackName.find_last_of(' ')+1)<<' '<<source<<' '<<copy.generation;cmd<<'\n';result.ok=rpc(path,cmd.str(),false)=="OK\n";return result;
            });return;
        }
    }
private:
    struct Request{int track=0;std::string target;bool due=false;uint64_t revision=0;};
    struct Armed{ synthyboy::ContentExternalTarget target;unsigned project=0;uint64_t generation=0;bool active=false,haveBase=false;float base=0,last=0;std::chrono::steady_clock::time_point checked{};uint64_t activityToken=0;};
    static bool sameDestination(const Armed& a,const Armed& b) noexcept {return a.project==b.project&&a.generation==b.generation&&a.target.track==b.target.track&&a.target.target==b.target.target&&a.target.parameter==b.target.parameter&&a.target.trackName==b.target.trackName&&a.target.parameterName==b.target.parameterName;}
    // The physical host parameter has one writer across SynthyBoy instances.
    // Different routes within that owner are summed; another instance must
    // disarm the owner before arming the same destination.
    struct Claim{const ExternalMatrixBridge* owner;std::string path;unsigned project;int track,param;std::string target;int source;};
    struct Claims{std::mutex mutex;std::vector<Claim> entries;};
    static Claims& claims(){static Claims c;return c;}
    bool matches(const Claim& c,const Armed& a)const noexcept
    {return c.path==path_&&c.project==a.project&&c.track==a.target.track&&c.param==a.target.parameter&&c.target==a.target.target;}
    ExternalBlock claim(const Armed& a)
    {
        auto& c=claims();std::lock_guard<std::mutex> g(c.mutex);
        for(const auto& e:c.entries)if(matches(e,a))return e.owner==this?ExternalBlock::None:ExternalBlock::Busy;
        if(a.target.target=="local")
        {
            if(localSource_<=128)return ExternalBlock::Cycle;
            std::vector<int> pending{a.target.track},seen;
            while(!pending.empty())
            {
                const int node=pending.back();pending.pop_back();
                if(node==localSource_)return ExternalBlock::Cycle;
                if(std::find(seen.begin(),seen.end(),node)!=seen.end())continue;
                seen.push_back(node);
                for(const auto& e:c.entries)if(e.target=="local"&&e.source==node)pending.push_back(e.track);
            }
        }
        c.entries.push_back({this,path_,a.project,a.target.track,a.target.parameter,a.target.target,localSource_});return ExternalBlock::None;
    }
    void releaseClaims(bool all)
    {
        auto& c=claims();std::lock_guard<std::mutex> g(c.mutex);
        c.entries.erase(std::remove_if(c.entries.begin(),c.entries.end(),[&](const Claim& e){
            return e.owner==this&&(all||std::none_of(armed_.begin(),armed_.end(),[&](const Armed& a){return a.active&&matches(e,a);}));
        }),c.entries.end());
    }
    struct Result{bool discovery=false,ok=false;BridgeCatalog catalog;int slot=-1;synthyboy::ContentExternalTarget target;uint64_t generation=0,token=0,activity=0;float base=0,value=0;};
    int localSource_=0;std::atomic<bool> enabled_{false};std::string path_;BridgeRpc rpc_;std::mutex m_;Request request_;ModSlotEdits edits_;std::shared_ptr<const BridgeCatalog> catalog_;std::array<Armed,64> armed_{};std::array<std::atomic<bool>,64> active_{};std::array<std::atomic<uint64_t>,64> activity_{};std::array<std::atomic<ExternalBlock>,64> blocked_{};
    std::shared_ptr<std::atomic<uint64_t>> cancellation_=std::make_shared<std::atomic<uint64_t>>(0),catalogRevision_=std::make_shared<std::atomic<uint64_t>>(0);uint64_t generation_=0;int next_=0;std::chrono::steady_clock::time_point lastPoll_{};std::future<Result> job_;
};
}
