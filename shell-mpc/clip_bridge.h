// SynthyBoy - optional Clip Bridge protocol 2, selected clip velocity-gate import.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "clip_bridge_model.h"
#include "external_matrix.h"
#include <map>
#include <set>

namespace synthyboy_mpc {
inline int64_t clipInteger(const std::string& line,const char* key)
{
    const auto v=bridgeField(line,key);
    if(v.empty()||v.size()>19)return -1;
    int64_t n=0;
    for(char c:v){if(c<'0'||c>'9'||n>(INT64_MAX-(c-'0'))/10)return -1;n=n*10+c-'0';}
    return n;
}
inline ClipSelection clipSelection(const std::string& line)
{
    if(line.compare(0,3,"OK ")||clipInteger(line,"proto")!=2||clipInteger(line,"ready")!=1)return {};
    const auto caps=","+bridgeField(line,"caps")+",";
    if(caps.find(",native_clips_rw,")==std::string::npos||caps.find(",epoch,")==std::string::npos)return {};
    const auto c=clipInteger(line,"sel_col"),r=clipInteger(line,"sel_row");
    if(c<0||c>=128||r<0||r>=128)return {};
    return {static_cast<int>(c),static_cast<int>(r),clipInteger(line,"epoch"),clipInteger(line,"rev")};
}
inline bool clipRecords(const std::string& reply,const std::string& prefix,size_t limit,std::vector<std::string>& out)
{
    std::istringstream in(reply);std::string line;out.clear();
    while(std::getline(in,line))
    {
        if(line.compare(0,4,"END ")==0)return clipInteger(line,"count")==static_cast<int64_t>(out.size())&&in.peek()==EOF;
        if(line.compare(0,prefix.size(),prefix)||out.size()>=limit)return false;
        out.push_back(line);
    }
    return false;
}
inline bool selectedClipMetadata(const std::string& reply,const ClipSelection& sel,int64_t& length,int64_t& count)
{
    std::vector<std::string> clips;
    if(!clipRecords(reply,"CLIP ",512,clips))return false;
    for(const auto& line:clips)if(clipInteger(line,"col")==sel.col&&clipInteger(line,"row")==sel.row)
    {length=clipInteger(line,"len");count=clipInteger(line,"notes");return length>0&&length<=983040&&count>=0;}
    return false;
}
// The curve is the maximum of the active notes' velocities, with vertical
// transitions at exact ticks. Pitch and chance are intentionally not encoded.
inline ClipShapeResult clipVelocityShape(int64_t length,const std::vector<std::string>& notes)
{
    ClipShapeResult r;r.status="INVALID CLIP";
    if(length<=0||length>983040||notes.empty())return r;
    struct Events{std::vector<int> on,off;};
    std::map<int64_t,Events> events;
    for(const auto& n:notes)
    {
        const auto tick=clipInteger(n,"tick"),len=clipInteger(n,"len"),vel=clipInteger(n,"vel"),pitch=clipInteger(n,"note"),prob=clipInteger(n,"prob");
        if(tick<0||tick>=length||len<1||vel<1||vel>127||pitch<0||pitch>127||prob<0||prob>100)return r;
        if(prob==0)continue;
        events[tick].on.push_back(static_cast<int>(vel));
        events[tick+std::min(len,length-tick)].off.push_back(static_cast<int>(vel));
    }
    std::multiset<int> active;
    auto level=[&]{return active.empty()?0:*active.rbegin();};
    auto add=[&](int64_t tick,int value){r.shape.points.emplace_back(static_cast<float>(static_cast<double>(tick)/length),value/127.0f);};
    add(0,0);
    for(const auto& [tick,e]:events)
    {
        const auto before=level();
        for(int v:e.off){auto i=active.find(v);if(i==active.end())return r;active.erase(i);}
        for(int v:e.on)active.insert(v);
        const auto after=level();
        if(before!=after&&tick<length)
        {
            if(tick>0)add(tick,before);
            add(tick,after);
        }
        if(tick==length){add(tick,before);break;}
    }
    if(r.shape.points.back().x<1)add(length,level());
    if(r.shape.points.size()>synthyboy::kMaxLfoShapePoints){r.status="CLIP HAS TOO MANY SHAPE POINTS";r.shape.points.clear();return r;}
    r.ok=true;r.beats=length/960.0;r.status="CLIP VELOCITY SHAPE";return r;
}
inline ClipShapeResult importSelectedClip(const std::string& path,const BridgeRpc& transport=bridgeRpc)
{
    ClipShapeResult r;r.status="CLIP BRIDGE UNAVAILABLE";
    auto rpc=[&](const std::string& cmd,bool list=false){return transport(path,cmd,list);};
    const auto sel=clipSelection(rpc("HELLO\n"));if(!sel.valid())return r;
    r.status="NO SELECTED CLIP";
    std::vector<std::string> notes;
    int64_t length=-1,count=-1;
    if(!selectedClipMetadata(rpc("LIST\n",true),sel,length,count)||count<=0)return r;
    r.status="CLIP READ INCOMPLETE";
    if(count>2048||!clipRecords(rpc("READ "+std::to_string(sel.col)+" "+std::to_string(sel.row)+"\n",true),"NOTE ",2048,notes)||static_cast<int64_t>(notes.size())!=count)return r;
    if(!(clipSelection(rpc("HELLO\n"))==sel)){r.status="MPC CLIP CHANGED - RETRY";return r;}
    return clipVelocityShape(length,notes);
}
// Convert only actual stored MIDI notes, not an invented pattern. Reject
// an out-of-loop note instead of truncating, transposing or resizing the clip.
inline std::string clipBatch(const ClipWritePlan& p)
{
    if(!p.selection.valid()||p.length<1||p.length>983040||p.notes.empty()||p.notes.size()>512)return {};
    std::ostringstream out;out.imbue(std::locale::classic());
    out<<"WRITE_BATCH "<<p.selection.col<<' '<<p.selection.row<<' '<<p.notes.size()<<" if_epoch="<<p.selection.epoch<<'\n';
    for(const auto& n:p.notes)
    {
        if(n.note<0||n.note>127||!std::isfinite(n.beat)||!std::isfinite(n.length)||!std::isfinite(n.velocity)||n.beat<0||n.beat>1024||n.length<=0||n.length>1024||n.velocity<0||n.velocity>1)return {};
        const auto tick=std::llround(n.beat*960.0),len=std::max(1LL,std::llround(n.length*960.0));
        if(tick>=p.length||len>p.length-tick)return {};
        out<<n.note<<' '<<tick<<' '<<std::clamp(std::lround(n.velocity*127.0f),1L,127L)<<' '<<len<<" 100\n";
    }
    return out.str();
}
inline ClipShapeResult previewClipWrite(const std::string& path,std::vector<synthyboy::ContentClipNote> notes,const BridgeRpc& rpc=bridgeRpc)
{
    ClipShapeResult r;r.action=ClipAction::Preview;r.status="CLIP BRIDGE UNAVAILABLE";
    auto& p=r.plan;p.selection=clipSelection(rpc(path,"HELLO\n",false));
    if(!p.selection.valid())return r;
    r.status="NO EXISTING SELECTED CLIP";
    if(!selectedClipMetadata(rpc(path,"LIST\n",true),p.selection,p.length,p.count))return r;
    if(p.count>2048||notes.size()>static_cast<size_t>(2048-p.count)){r.status="CLIP TOO LARGE TO VERIFY APPEND";return r;}
    p.notes=std::move(notes);r.status="PRESET NOTES DO NOT FIT CLIP";
    if(clipBatch(p).empty())return r;
    r.status="MPC CLIP CHANGED - RETRY";
    if(!(clipSelection(rpc(path,"HELLO\n",false))==p.selection))return r;
    r.ok=true;r.status="CONFIRM APPEND";return r;
}
inline ClipShapeResult writeClip(const std::string& path,const ClipWritePlan& p,const BridgeRpc& rpc=bridgeRpc,const std::function<bool()>& cancelled={})
{
    ClipShapeResult r;r.action=ClipAction::Write;r.status="MPC CLIP CHANGED - RETRY";
    auto cmd=clipBatch(p);if(cmd.empty())return r;
    if(!(clipSelection(rpc(path,"HELLO\n",false))==p.selection))return r;
    int64_t length=-1,count=-1;
    if(!selectedClipMetadata(rpc(path,"LIST\n",true),p.selection,length,count)||length!=p.length||count!=p.count)return r;
    if(!(clipSelection(rpc(path,"HELLO\n",false))==p.selection))return r;
    // The native command carries the epoch guard and is one undo operation.
    // An absent/malformed reply is an unknown outcome: never retry a write.
    if(cancelled&&cancelled()){r.status="CLIP APPEND CANCELLED";return r;}
    auto reply=rpc(path,cmd,false);const auto written=clipInteger(reply,"written");
    if(reply.compare(0,4,"ERR ")==0){r.status="MPC REJECTED APPEND";return r;}
    if(reply.compare(0,3,"OK ")||written<0||written>static_cast<int64_t>(p.notes.size())){r.status="APPEND UNCONFIRMED - CHECK MPC";return r;}
    // A success response is an accepted native edit, not a guarantee of
    // playback state. Read back the explicit destination, without retrying
    // the mutation, and confirm every requested note exists.
    r.status="APPEND ACCEPTED - CHECK MPC";
    const auto after=clipSelection(rpc(path,"HELLO\n",false));
    if(after.epoch!=p.selection.epoch||after.col!=p.selection.col||after.row!=p.selection.row)return r;
    std::vector<std::string> records;
    if(!clipRecords(rpc(path,"READ "+std::to_string(p.selection.col)+" "+std::to_string(p.selection.row)+"\n",true),"NOTE ",2048,records))return r;
    for(const auto& n:p.notes)
    {
        const auto tick=std::llround(n.beat*960.0),len=std::max(1LL,std::llround(n.length*960.0));
        const auto vel=std::clamp(std::lround(n.velocity*127.0f),1L,127L);
        if(std::none_of(records.begin(),records.end(),[&](const auto& line){
            return clipInteger(line,"note")==n.note&&clipInteger(line,"tick")==tick&&clipInteger(line,"len")==len&&clipInteger(line,"vel")==vel&&clipInteger(line,"prob")==100;
        }))return r;
    }
    const auto verified=clipSelection(rpc(path,"HELLO\n",false));
    if(!(verified==after))return r;
    r.ok=true;r.status="APPENDED "+std::to_string(written)+" NOTES - MPC UNDO";return r;
}
// One outstanding worker for import, preview or confirmed write. The preview
// ticket is consumed before starting a native write, even if it fails.
class ClipShapeImport
{
    std::future<ClipShapeResult> job_;
    std::shared_ptr<const ClipShapeResult> result_;
    uint64_t next_=0,previewTicket_=0,jobRevision_=0,previewRevision_=0;
    std::shared_ptr<std::atomic<uint64_t>> revision_=std::make_shared<std::atomic<uint64_t>>(0);
    template<class F> uint64_t start(ClipAction action,F f)
    {
        result();if(job_.valid())return 0;
        const auto ticket=++next_;jobRevision_=revision_->load(std::memory_order_acquire);
        try
        {
            job_=std::async(std::launch::async,[ticket,action,f=std::move(f)]()mutable{
                try{auto r=f();r.ticket=ticket;return r;}
                catch(...){ClipShapeResult r;r.ticket=ticket;r.action=action;r.status="CLIP ACTION FAILED";return r;}
            });
        }
        catch(...){return 0;}
        return ticket;
    }
public:
    uint64_t request(const std::string& path="/run/mpc-ext.sock",BridgeRpc rpc=bridgeRpc)
    {result();if(job_.valid())return 0;invalidate();previewTicket_=0;return start(ClipAction::Import,[path,rpc]{return importSelectedClip(path,rpc);});}
    uint64_t preview(std::vector<synthyboy::ContentClipNote> notes,const std::string& path="/run/mpc-ext.sock",BridgeRpc rpc=bridgeRpc)
    {result();if(job_.valid())return 0;invalidate();previewTicket_=0;return start(ClipAction::Preview,[path,rpc,notes=std::move(notes)]()mutable{return previewClipWrite(path,std::move(notes),rpc);});}
    uint64_t write(uint64_t ticket,const std::string& path="/run/mpc-ext.sock",BridgeRpc rpc=bridgeRpc)
    {
        auto p=result();if(!p||!p->ok||p->action!=ClipAction::Preview||p->ticket!=ticket||previewTicket_!=ticket||job_.valid()||previewRevision_!=revision_->load(std::memory_order_acquire))return 0;
        auto rev=revision_;const auto expected=previewRevision_;
        previewTicket_=0;return start(ClipAction::Write,[path,rpc,p,rev,expected]{return writeClip(path,p->plan,rpc,[rev,expected]{return rev->load(std::memory_order_acquire)!=expected;});});
    }
    // Safe from a host state-load/close thread; only the overlay owns the future.
    void invalidate()noexcept{revision_->fetch_add(1,std::memory_order_acq_rel);}
    void cancelPreview()noexcept{invalidate();previewTicket_=0;}
    std::shared_ptr<const ClipShapeResult> result()
    {
        if(job_.valid()&&job_.wait_for(std::chrono::seconds(0))==std::future_status::ready)
        {
            auto completed=job_.get();
            if(completed.action!=ClipAction::Write&&jobRevision_!=revision_->load(std::memory_order_acquire)){completed.ok=false;completed.status="CLIP ACTION CANCELLED";}
            result_=std::make_shared<const ClipShapeResult>(std::move(completed));
            previewRevision_=jobRevision_;
            previewTicket_=result_->ok&&result_->action==ClipAction::Preview&&jobRevision_==revision_->load(std::memory_order_acquire)?result_->ticket:0;
        }
        return result_;
    }
};
}
