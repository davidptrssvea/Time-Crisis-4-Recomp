#pragma once
#include <cstdint>
#include <cstring>

namespace tc4 {
// A49 copies the pending JVS switches to its gameplay bank once per tick.
// Sample the latest local trigger, pedal and sensor together before that
// copy. Never touch the start, service, coin or network state.
struct LateGun {
    unsigned previous=0;
    bool valid=false;
    void sample(unsigned char* ram, uint64_t packed, bool playing) {
        auto word=[&](unsigned addr){unsigned v;std::memcpy(&v,ram+addr,4);return v;};
        if(!playing || !packed || !ram || word(0x347010)!=0x8c47e12c ||
           word(0x347014)!=0xaca7e11c || word(0x343234)!=0x8ca40038 ||
           word(0xc1dfd4)!=1) {
            valid=false;
            return;
        }
        constexpr unsigned mask=0x0c80;
        const unsigned switches=unsigned(packed>>32);
        const unsigned now=((switches&12)<<8)|((switches&0x8000)>>8);
        const unsigned prev=valid?previous:word(0xc1e11c)&mask;
        auto merge=[&](unsigned addr,unsigned bits){
            unsigned result=(word(addr)&~mask)|bits;
            std::memcpy(ram+addr,&result,4);
        };
        merge(0xc1e128,now&~prev);
        merge(0xc1e12c,now);
        merge(0xc1e130,prev);
        merge(0xc1e134,prev&~now);
        previous=now;
        valid=true;
        // The game averages up to four samples. Supply the same point as
        // the trigger, in the original 16-bit gun coordinate system.
        const int point[]={int((packed>>16)&65535),int(packed&65535)};
        if(!(switches&4))for(unsigned i=0;i<4;i++)
            std::memcpy(ram+0xc1e008+i*sizeof(point),point,sizeof(point));
    }
};
// Caller supplies a validated player block at the Solo gameplay barrier.
// Preserve larger pickups and leave scripted equipment alone.
inline unsigned refillPracticeAmmo(unsigned char* player) {
    auto read=[&](unsigned offset){
        unsigned v;
        std::memcpy(&v,player+offset,4);
        return v;
    };
    const unsigned mode=(read(0x18c)>>20)&15;
    if (mode<1 || mode>4 || read(0x1d4)>=4 || read(0x44)-1u>=9) return 0;
    constexpr unsigned stock[]={9,150,30,3};
    unsigned changed=0;
    for(unsigned i=0;i<4;i++){
        const unsigned offset=0x1b4+i*4;
        if(read(offset)<stock[i]){
            std::memcpy(player+offset,stock+i,4);
            changed|=1u<<i;
        }
    }
    return changed;
}

inline bool playable(unsigned stage,unsigned area,unsigned phase,unsigned part){
    return stage>=1 && stage<=3 && area<=3 &&
        ((area==0 && stage==1 && phase==1 && part!=5) ||
         (area>0 && (phase==1 || (stage==3 && area==3 && phase==2))));
}

inline bool pedalState(bool physical,bool hide,bool active,bool focused){
    return hide && active ? focused && !physical : physical;
}

struct CampaignInput {
    unsigned previousState=0, previousCount=0;

    // Called on the guest thread, once per tick. The local player precedes
    // the camera tracks in both cabinets. Count committed shots, including
    // automatic fire. A trigger edge, dry fire or reload is not a shot.
    bool tick(unsigned char* ram,unsigned state,int chapter,bool next){
        if(!state){
            previousState=0;
            return false;
        }
        auto read=[&](unsigned offset){
            unsigned value;
            std::memcpy(&value,ram+state+offset,sizeof(value));
            return value;
        };
        // The script fingerprint only protects chapter changes. Operator settings
        // or a different script revision must not silence an active cabinet.
        // The playable prologue is 1/0/1. It has no chapter menu entry.
        const bool prologue=read(0x2260)==1 && read(0x2264)==0 && read(0x2268)==1;
        if (chapter<=0 && (read(0x21f0)!=0x282470 || (!prologue &&
            (read(0x2260)-1u>=3u || read(0x2264)-1u>=3u || read(0x2268)-1u>=2u)))) {
            previousState=0;
            return false;
        }
        const unsigned count=read(0x1e0);
        // The accuracy counter includes all eleven projectiles from one
        // shotgun event. Emit one pulse and still reject unrelated jumps.
        const unsigned delta=count-previousCount;
        const bool shot=previousState==state && count>previousCount &&
                        (delta<=4 || (delta==11 && read(0x1d4)==2));
        previousState=state;
        previousCount=count;
        if(!next || (chapter<=0 && !(prologue && read(0x2278)!=5)))return shot;

        // Only the four regular weapon slots. Leave special scenes, Continue,
        // ammo, fire cooldowns and pedal state entirely under game control.
        const unsigned slot=read(0x1d4);
        const unsigned flags=read(0x18c);
        const unsigned mode=(flags>>20)&15;
        if(slot>=4 || read(0x44)==0 || mode<1 || mode>4)return shot;
        for(unsigned n=1;n<4;++n){
            const unsigned choice=(slot+n)%4;
            if(choice && !read(0x1b4+choice*4))continue;
            // The cabinet cycles from the one-based mode, not the HUD index.
            // Match both native encodings so a later cover press advances
            // from the displayed slot, including after a chapter reload.
            const unsigned selected=(flags&~0xf00000u)|((choice+1)<<20);
            const unsigned controls=(read(0x1ac)&~0x78u)|(choice<<3);
            std::memcpy(ram+state+0x18c,&selected,4);
            std::memcpy(ram+state+0x1ac,&controls,4);
            const unsigned displayTicks=30;
            std::memcpy(ram+state+0x1d4,&choice,4);
            std::memcpy(ram+state+0x1d8,&displayTicks,4);
            break;
        }
        return shot;
    }
};
}
