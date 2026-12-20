#include <string>
namespace {
struct Chapter { unsigned stage,area,phase,part,group,pair,end; };
constexpr Chapter chapters[]={
    {0x1,0x1,0x1,0x7,0x12e,0x72aef,0x42b174},
    {0x1,0x2,0x1,0x9,0x12f,0x72b07,0x42b210},
    {0x1,0x3,0x1,0xc,0x130,0x72b29,0x42b2c8},
    {0x2,0x1,0x1,0x11,0x132,0x72b4b,0x42b3a8},
    {0x2,0x2,0x1,0x13,0x133,0x72b5d,0x42b44c},
    {0x2,0x3,0x1,0x15,0x134,0x72b77,0x42b4f0},
    {0x3,0x1,0x1,0x1a,0x136,0x72b9d,0x42b5c8},
    {0x3,0x2,0x1,0x1d,0x137,0x72bb9,0x42b678},
    {0x3,0x3,0x1,0x20,0x138,0x72bdb,0x42b730},
    {0x3,0x3,0x2,0x22,0x138,0x72bd9,0x42b788}
};
}
// The launcher can start later by replacing part of the campaign script in
// the private profile. Going back must also restore the original path forward.
namespace {
constexpr unsigned firstCommand=0x42b090, commandBytes=0x42b7a4-firstCommand;
struct ChapterSession {
    unsigned char original[commandBytes]{}, startup[commandBytes]{};
    unsigned active=0, task=0, changing=0;
    bool available=false, replaced=false;
    int pending=0;
    unsigned queuedAt=0;
    static bool valid(const unsigned char* bytes){
        unsigned hash=2166136261u;
        for(unsigned i=0;i<commandBytes;++i)hash=(hash^bytes[i])*16777619u;
        return hash==0xe3bdf09bu;
    }
    void prepare(const unsigned char* ram){
        memcpy(startup,ram+firstCommand,commandBytes);
        memcpy(original,startup,commandBytes);
        available=valid(original);
        if(available)return;
        wchar_t path[32768];
        DWORD n=GetModuleFileNameW(nullptr,path,32768);
        if(!n || n>=32768)return;
        auto* leaf=wcsrchr(path,L'\\');
        if(!leaf)return;
        std::wstring source(path,leaf+1);
        source+=L"TC4LOAD-with-firmware.elf";
        if(auto* f=_wfopen(source.c_str(),L"rb")){
            available=fseek(f,firstCommand-0xfff00,SEEK_SET)==0 &&
                      fread(original,1,commandBytes,f)==commandBytes && valid(original);
            fclose(f);
        }
    }
    void restorePair(unsigned char* ram){
        // The next area may use this same transition later in normal play.
        for(unsigned i=0;i<2;++i){
            unsigned pair=0x72b07+i;
            memcpy(ram+0x42c69c+i*0x50,&pair,4);
            memcpy(ram+0x42c728+i*4,&pair,4);
        }
    }
};
}
extern "C" __declspec(dllexport) int tc4chapter(unsigned char *ram,unsigned frame,int request){
    static ChapterSession session;
    auto read=[&](unsigned p){unsigned v;memcpy(&v,ram+p,4);return v;};
    auto put=[&](unsigned p,unsigned v){memcpy(ram+p,&v,4);};
    const unsigned c=read(0x5acd1c);
    if(c!=session.active){
        if(session.replaced){
            memcpy(ram+firstCommand,session.startup,commandBytes);
            session.restorePair(ram);
        }
        session={};
        session.active=c;
    }
    if(c<0x100000 || c>0x4000000-0x2280 || read(c+0x21f0)!=0x282470)return 0;
    const unsigned stage=read(c+0x2260),area=read(c+0x2264),phase=read(c+0x2268);
    static const bool solo=std::getenv("TC4_LINK_ID")==nullptr;
    const bool intro=solo && stage==1 && area==0 && phase<=1 && read(c+0x2278)<=4;
    if(!intro && (stage<1 || stage>3 || area<1 || area>3 || !(phase==1 || (stage==3 && area==3 && phase==2))))return 0;
    const unsigned current=phase==2?10:(stage-1)*3+area;
    auto campaign=[&](unsigned p){
        return read(p+8)==0x57db58 && read(p+12)==0x42ad7c &&
               read(p+32)==p+36 && (read(p+0x110)&0xffff)==0x128;
    };
    if(!session.task || !campaign(session.task)){
        unsigned t=0xe4b2d0;
        if(!campaign(t)){
            if(frame%30)return 0;
            for(t=0xc00000;t<0x1000000 && !campaign(t);t+=16){}
            if(t==0x1000000)return 0;
        }
        if(!session.task)session.prepare(ram);
        session.task=t;
    }
    const unsigned t=session.task;
    static const bool linked=std::getenv("TC4_LINK_ID")!=nullptr;
    // The local camera is always slot zero, even on cabinet 2.
    const unsigned side=linked ? read(c+0x21fc)>>31 : 0;
    if(linked && session.changing){
        const unsigned bridge=0x42c684+side*0x50;
        const unsigned peerBridge=0x42c684+(1-side)*0x50;
        constexpr unsigned localFlags=0x11b8, peerFlags=0x2148;
        // The intermediate tracks can still be active at the load barrier.
        if(read(t+16)==0x42bc88 && read(c+0x2208)==bridge){
            for(unsigned i=0;i<2;++i){
                const unsigned player=c+0x280+0xf90*i;
                if(read(player+0xf20)==0x42c684+(i^side)*0x50)
                    put(player+0xf38,(read(player+0xf38)&~0x80060003u)|0x8000);
            }
        }
        // A linked transition waits for both camera tracks to retire.
        if(read(t+16)==0x42beac && read(c+0x11a0)==bridge &&
           read(c+0x2130)==peerBridge && (read(c+localFlags)&0x80000)){
            for(unsigned offset : {localFlags,peerFlags})
                put(c+offset,(read(c+offset)&~0x80000u)|0x200000);
        }
        // Release the wait after the new scene has installed its tracks.
        // Keeping the clear bit set would skip the destination's play command.
        if(read(c+0x11a0)!=bridge && (read(c+localFlags)&0x200000)){
            for(unsigned offset : {localFlags,peerFlags}){
                put(c+offset,(read(c+offset)&~0x80260003u)|0x8000);
            }
            put(c+0x21fc,read(c+0x21fc)&~2u);
        }
    }
    // Only at the gameplay wait, never in the movie, score or load handlers.
    if(!session.available)return 0;
    // Area zero has no entry in chapters[]. -2 queues the selection while
    // loading, -1 identifies a playable prologue without a restart button.
    if(intro){
        if(session.changing)return 0;
        if(phase!=1 || read(c+0x2278)!=4 || read(t+16)!=0x42beac || read(t+36)!=0x42beac ||
           read(t+48)!=0x42bd4c || read(t+44)!=0x42b0d4)return -2;
        if(request<1 || request>10)return -1;
    }else if(read(t+16)!=0x42beac || read(t+36)!=0x42beac ||
       read(t+48)!=0x42bd4c || read(t+44)!=(current==10?0x42b7b0:chapters[current-1].end+28))return 0;
    if(session.changing){
        if(current!=session.changing || read(c+0x2278)!=chapters[current-1].part+1)return 0;
        memcpy(ram+firstCommand,session.original,commandBytes);
        session.restorePair(ram);
        // Both views have been created. Hand the second one back to the peer.
        if(linked)put(c+0x2148,read(c+0x2148)|0x80000000u);
        session.changing=0;
        fprintf(stderr,"[chapter] loaded %u at frame %u\n",current,frame);
    }
    if(linked && ::session().role && ::session().rx){
        auto &peer=::session();
        if(request>=1 && request<=10){
            session.pending=request;
            session.queuedAt=frame;
            fprintf(stderr,"[chapter] queued %d at frame %u, RX %u/%u TX %u fence %u\n",
                    request,frame,unsigned(peer.rx->head),unsigned(peer.rx->tail),
                    unsigned(peer.tx->tail),unsigned(peer.chapterFence));
        }
        if(session.pending){
            // Finish consuming the old scene's packets, then observe the host
            // running again. Keep the guest and link servicing packets meanwhile.
            // A disconnected or silent peer must never stall the menu indefinitely.
            const unsigned elapsed=frame-session.queuedAt;
            if(elapsed<12 && peer.rx->ready && LONG(unsigned(peer.rx->head)-unsigned(peer.chapterFence))<=0)
                return 0;
            fprintf(stderr,"[chapter] client released after %u frames, RX %u/%u TX %u\n",
                    elapsed,unsigned(peer.rx->head),unsigned(peer.rx->tail),unsigned(peer.tx->tail));
            request=session.pending;
            session.pending=0;
        }
    }
    if(request<1 || request>10)return int(current);
    const auto [s,a,z,n,g,p,end]=chapters[request-1];
    // Use the ordinary cleanup without the area-clear bonus. Queue the
    // scene group and stage bank, then rejoin the regular play barrier.
    const unsigned script[]={
        0x40003,0x186,s,a,z,
        0xf3d,0x5282d,0xf3d,0x5282a,
        0x59,0x80000+g,0x58+((s-1)<<16),0xffff0058,
        0xf3d,0x52831,0x40003,0x180,s,a,z,
        0xf3d,0x5282a,0x20003,0x94,0xffffffff
    };
    const unsigned bytes=sizeof(script)-(z==2?0:20);
    const unsigned start=(z==2?0x42b7a4:end)-bytes;
    memcpy(ram+firstCommand,session.original,commandBytes);
    memcpy(ram+start,script,bytes);
    // Both camera tracks must retire their old scene tasks before loading.
    for(unsigned i=0;i<2;++i){
        const unsigned player=c+0x280+0xf90*i;
        put(0x42c69c+i*0x50,p+i);
        put(0x42c728+i*4,p+i);
        put(player+0xf78,(read(player+0xf78)&0xffff0000)|(0x2b01+(i^side)));
        put(player+0xf38,(read(player+0xf38)&~0x80060003)|0x48000);
    }
    put(t+44,start);
    put(c+0x2278,n-1);
    session.changing=request;
    session.replaced=true;
    fprintf(stderr,"[chapter] %u -> %d at frame %u\n",current,request,frame);
    return 0;
}
