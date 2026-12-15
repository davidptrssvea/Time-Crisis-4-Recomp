#pragma once
#include <cstdint>
#include <cstring>

namespace tc4 {
struct CampaignInput {
    unsigned previousState=0, previousCount=0;

    // Called on the guest thread, once per tick. The local player precedes
    // the camera tracks in both cabinets. Count committed shots, including
    // automatic fire. A trigger edge, dry fire or reload is not a shot.
    bool tick(unsigned char* ram,unsigned state,int chapter,bool next){
        if(!state || chapter<=0){
            previousState=0;
            return false;
        }
        auto read=[&](unsigned offset){
            unsigned value;
            std::memcpy(&value,ram+state+offset,sizeof(value));
            return value;
        };
        const unsigned count=read(0x1e0);
        const bool shot=previousState==state && count>previousCount && count-previousCount<=4;
        previousState=state;
        previousCount=count;
        if(!next)return shot;

        // Only the four regular weapon slots. Leave special scenes, Continue,
        // ammo, fire cooldowns and pedal state entirely under game control.
        const unsigned slot=read(0x1d4);
        if(slot>=4 || read(0x44)==0 || !(read(0x18c)&0x100000u))return shot;
        for(unsigned n=1;n<4;++n){
            const unsigned choice=(slot+n)%4;
            if(choice && !read(0x1b4+choice*4))continue;
            const unsigned displayTicks=30;
            std::memcpy(ram+state+0x1d4,&choice,4);
            std::memcpy(ram+state+0x1d8,&displayTicks,4);
            break;
        }
        return shot;
    }
};
}
