#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cstdint>

namespace {
constexpr unsigned COUNT=128;
struct Packet { unsigned total,reserved,id,flags,offset,size; unsigned pad[10]; unsigned char data[1024]; };
struct Ring { volatile LONG tail,head,ready,frame; Packet slot[COUNT]; };
static_assert(sizeof(Ring)==16+COUNT*1088);
struct Link {
    Ring *tx=nullptr,*rx=nullptr;
    unsigned role=0,stamp[2]={},sent=0,recv=0;
    Packet msg{};
    HANDLE mapping=nullptr;
    volatile LONG *owners=nullptr;
    bool trace=false;
    unsigned firstTick=0;
    bool clockStarted=false;
    // Last host packet published before this client confirms the chapter.
    volatile LONG chapterFence=0;
    ~Link(){
        if(owners){
            InterlockedExchange(&tx->ready,0);
            InterlockedExchange(&owners[role],0);
        }
        if(tx) UnmapViewOfFile(tx-role);
        if(mapping) CloseHandle(mapping);
    }
    Link(){
        const char* name=getenv("TC4_LINK_ID");
        role=getenv("TC4_LINK_SIDE") && *getenv("TC4_LINK_SIDE")=='2';
        trace=getenv("TC4_LINK_TRACE")!=nullptr;
        if(!name || strncmp(name,"Local\\TC4-",10)!=0 || strlen(name)!=42 ||
           strspn(name+10,"0123456789abcdef")!=32)return;
        const bool local=getenv("TC4_LINK_LOCAL")!=nullptr;
        mapping=OpenFileMappingA(FILE_MAP_WRITE,FALSE,name);
        if(!mapping)return;
        auto pair=(Ring*)MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Ring)*2+(local?2*sizeof(LONG)+96:0));
        if(!pair)return;
        tx=&pair[role];rx=&pair[1-role];
        if(local){
            owners=reinterpret_cast<volatile LONG*>(pair+2);
            InterlockedExchange(&owners[role],LONG(GetCurrentProcessId()));
        }
        InterlockedExchange(&tx->ready,1);
        fprintf(stderr,"[Link] side %u opened\n",role+1);
    }
    void send(unsigned tick){
        if(msg.size>=16 && tx && rx->ready){
            // Allow short bursts, but don't let a fast cabinet get seconds
            // ahead while the other one is loading. Keep servicing incoming data.
            auto t=unsigned(tx->tail);
            // Local cabinet 1 can send several packets per vblank. Comparing
            // packet counts here throttles the host even when it is behind.
            // Publish elapsed guest ticks in the local ring only. Packet IDs
            // and LAN relay metadata keep their original wire format.
            if(owners){
                if(!clockStarted){firstTick=tick;clockStarted=true;}
                const unsigned clock=tick-firstTick+1;
                InterlockedExchange(&tx->frame,LONG(clock));
                const auto deadline=GetTickCount64()+130;
                while(rx->ready==1 && tx->ready==1 && rx->frame &&
                      LONG(clock-unsigned(rx->frame))>4 && GetTickCount64()<deadline)
                    Sleep(1);
            }else{
                for(unsigned wait=0;rx->ready && LONG(t-unsigned(rx->tail))>=4 && wait<130;++wait) Sleep(1);
            }
            // Queue capacity is still measured in packets for both transports.
            for(unsigned wait=0;t-unsigned(tx->head)>5 && rx->head==rx->tail && rx->ready && wait<200;++wait) Sleep(1);
            if(t-unsigned(tx->head)<COUNT){
                msg.total=msg.size+64;msg.offset=64;msg.id=stamp[0];msg.flags=stamp[1];
                memcpy(&tx->slot[t%COUNT],&msg,msg.total);
                InterlockedIncrement(&tx->tail);
                if(!owners)InterlockedExchange(&tx->frame,LONG(msg.id));
                ++sent;
            }
        }
        msg.size=0;
    }
};

Link &session(){
    static Link link;
    return link;
}
}
extern "C" __declspec(dllexport) int tc4paused(int mine){
    auto &link=session();
    if(!link.tx)return 0;
    // Wire values are 1-based: running, paused, input test, leave test,
    // ready for chapter. 12..21 requests and 22..31 acknowledges a chapter.
    if(link.role && mine>=21 && mine<=30 && link.tx->ready!=1+mine)
        InterlockedExchange(&link.chapterFence,link.rx->tail);
    InterlockedExchange(&link.tx->ready,1+mine);
    return std::max(0,int(link.rx->ready)-1);
}
extern "C" __declspec(dllexport) int tc4link(unsigned char* ram,unsigned fn,unsigned from,unsigned a,unsigned b,unsigned c,unsigned gp,unsigned frame,unsigned *out){
    auto &link=session();
    if(!link.tx)return 0;
    auto read=[&](unsigned p){unsigned v=0;if(p<=0x3fffffc)memcpy(&v,ram+p,4);return v;};
    auto put=[&](unsigned p,unsigned v){if(p>=0x100000 && p<=0x3fffffc)memcpy(ram+p,&v,4);};
    auto ret=[&](unsigned v){*out=v;return 1;};
    const auto base=read(gp-0x7510);
    if(link.trace){
        static unsigned counts[0x4000]={},prev=0;
        if(counts[(from>>2)&0x3fff]++==0)
            fprintf(stderr,"[Link:fn] f%u %x->%x %x %x %x s=%x\n",frame,from,fn,a,b,c,base);
        if(frame>=prev+120 && base){
            prev=frame;
            fprintf(stderr,"[Link:stats] f%u %u/%u state %x %x %x %x %x %x side=%x err=%x\n",frame,link.sent,link.recv,read(base),read(base+0x5860),read(base+0x5864),read(base+0x5878),read(base+0x5868),read(base+0x5848),read(base+0x5888),read(base+0x5884));
        }
    }
    if(from==0x365bbc)return ret(2);
    if(fn==0x346400)return ret((read(0xc1e11c)&~64u)|(link.role?64:0));
    if(from<0x365600 || from>=0x366c40)return 0;
    switch(fn){
    case 0x3642c0:case 0x364220:case 0x364370:case 0x364340:case 0x363790:return ret(0);
    case 0x364180:return ret(link.rx->ready?3:1);
    case 0x3637e0:return ret(0);
    case 0x364100:return ret(a<2?link.stamp[a]:0);
    case 0x364140:if(a<2)link.stamp[a]=b;return ret(1);
    case 0x363eb0:
        if(b>1024-link.msg.size || a>0x4000000-b)return ret(0);
        memcpy(link.msg.data+link.msg.size,ram+a,b);link.msg.size+=b;return ret(1);
    case 0x363d60:link.send(frame);return ret(1);
    case 0x3638f0:{
        auto h=unsigned(link.rx->head),n=unsigned(link.rx->tail)-h;
        if(!n || n>COUNT)return ret(0);
        // Inspect and deliver the same bounded packet snapshot.
        const Packet p=link.rx->slot[h%COUNT];
        if(p.size<16 || p.size>1024 || p.offset!=64 || p.total!=64+p.size){InterlockedIncrement(&link.rx->head);return ret(0);}
        // This is the game's network driver's workspace. With that driver
        // replaced it is available for the packet until the guest dequeues it.
        memcpy(ram+0xc21080,&p,p.total);
        if(a)put(a,n==1);
        return ret(0xc21080);}
    case 0x363860:if(link.rx->head!=link.rx->tail){InterlockedIncrement(&link.rx->head);++link.recv;}return ret(0);
    }
    return 0;
}

#define TC4_INPUT_IMPL
#include "input_api.h"
#include "gyro_backend.inl"
#include "cabinet_input.inl"

#include "chapter.inl"
