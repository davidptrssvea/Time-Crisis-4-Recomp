// Called from the host's UI thread. Integrate every timestamped SDL sample,
// not one angular velocity reading per rendered frame.
#include "gyro_api.h"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <array>
#include <cmath>
#include <filesystem>
#include <string>
namespace motion {
using Vec = std::array<double,3>;
struct Profile {
    TC4Gyro view;
    Vec bias{};
    unsigned identity=0;
};
struct Device {
    SDL_JoystickID id=0;
    SDL_Gamepad* pad=nullptr;
    unsigned identity=0;
    bool sensor=false;
    Uint64 last=0;
    double dx=0, dy=0;
    void close() {
        if(pad)SDL_CloseGamepad(pad);
        *this={};
    }
};
static std::filesystem::path file(int seat) {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr,path,32768);
    return std::filesystem::path(path).parent_path()/L"system256"/(seat?L"gyro-p2.ini":L"gyro-p1.ini");
}
struct Seat {
    Profile config;
    int index=0, slot=-1, previous=-1;
    SDL_JoystickID lastId=0;
    unsigned buttons=0, samples=0;
    Uint64 begin=0, start=0, lastSample=0;
    Vec sum{}, square{};
    bool center=false, keyDown=false;
    bool calibrating()const{
        int state=config.view.status;
        return state==GyroWaiting || state==GyroSampling;
    }
    void load(int i){
        index=i;
        FILE* f=nullptr;
        if(_wfopen_s(&f,file(i).c_str(),L"r")!=0)return;
        Profile p;
        auto& v=p.view;
        int n=fscanf_s(f,"TC4gyro1 %d %d %d %d %u %lf %lf %lf",
            &v.enabled,&v.sensitivity,&v.hold,&v.center,&p.identity,&p.bias[0],&p.bias[1],&p.bias[2]);
        fclose(f);
        if(n!=8 || unsigned(v.enabled)>1 || v.sensitivity<25 || v.sensitivity>300 ||
           unsigned(v.hold)>2 || unsigned(v.center)>17 || v.center==14)return;
        for(double b:p.bias)if(!std::isfinite(b)||std::abs(b)>.16)return;
        config=p;
    }
    void save(){
        auto& v=config.view;
        v.saveFailed=true;
        const auto dst=file(index);
        auto tmp=dst;
        tmp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
        FILE* f=nullptr;
        if(_wfopen_s(&f,tmp.c_str(),L"w")!=0)return;
        bool written=std::fprintf(f,"TC4gyro1 %d %d %d %d %u %.9f %.9f %.9f\n",
           v.enabled,v.sensitivity,v.hold,v.center,config.identity,
           config.bias[0],config.bias[1],config.bias[2])>0;
        if(fclose(f)==0 && written && MoveFileExW(tmp.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING))
            v.saveFailed=false;
        else DeleteFileW(tmp.c_str());
    }
    void calibrate(Uint64 now){
        auto& v=config.view;
        v.progress=0;
        if(!v.sensor){v.status=GyroUnavailable;return;}
        v.status=GyroWaiting;
        begin=now;
        lastSample=now;
        start=0;samples=0;sum={};square={};
    }
    void sample(Device& d,const float* rate,Uint64 stamp,Uint64 now){
        auto& v=config.view;
        Vec value{rate[0],rate[1],rate[2]};
        for(double x:value)if(!std::isfinite(x))return;
        if(calibrating()){
            lastSample=now;
            if(now-begin<600)return; // let the player release L3 and put the pad down
            v.status=GyroSampling;
            if(!start)start=now;
            for(int i=0;i<3;i++){
                double x=value[i];
                if(std::abs(x)>.16){v.status=GyroMoving;return;}
                sum[i]+=x;square[i]+=x*x;
            }
            samples++;
            v.progress=int(std::min<Uint64>(99,(now-start)*100/1600));
            if(now-start>=1600 && samples>=30){
                Vec next{};
                for(int i=0;i<3;i++){
                    next[i]=sum[i]/samples;
                    if(square[i]/samples-next[i]*next[i]>.000225){v.status=GyroMoving;return;}
                }
                config.bias=next;
                config.identity=d.identity;
                v.status=GyroReady;v.progress=100;v.enabled=1;v.calibrated=true;
                center=true;d.last=0;save();
            }
            return;
        }
        auto prev=d.last;
        d.last=stamp;
        if(!v.enabled || !prev || stamp<=prev || stamp-prev>75000000ULL)return;
        const double dt=double(stamp-prev)*1.e-9;
        if(config.identity==d.identity)
            for(int i=0;i<3;i++)value[i]-=config.bias[i];
        double horizontal=-value[1], vertical=-value[0];
        if(v.hold){ // Grip rotated 90 degrees around the forward axis.
            const double sign=v.hold==1?1.:-1.;
            horizontal=-sign*value[0];vertical=sign*value[1];
        }
        auto filtered=[](double x){
            return std::copysign(std::max(0.,std::abs(x)-.006),x);
        };
        const double gain=dt*v.sensitivity*.02;
        d.dx+=filtered(horizontal)*gain;
        d.dy+=filtered(vertical)*gain;
    }
};
struct Hub {
    Seat seats[2];
    Device pads[2];
    bool active=false, attempted=false, rescan=true;
    Uint64 lastScan=0,lastPump=0;
    Hub(){seats[0].load(0);seats[1].load(1);}
    void shutdown(){
        if(active){
            for(auto& d:pads)d.close();
            SDL_Quit();
        }
        active=attempted=false;
    }
    bool open(){
        if(attempted)return active;
        attempted=true;
        SDL_SetMainReady();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
        SDL_SetHint(SDL_HINT_JOYSTICK_THREAD,"1");
        SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT,"0");
        active=SDL_Init(SDL_INIT_GAMEPAD);
        return active;
    }
    void scan(){
        for(auto& d:pads)if(d.pad && !SDL_GamepadConnected(d.pad))d.close();
        int count=0;
        auto ids=SDL_GetGamepads(&count);
        for(int i=0;i<count;i++){
            if(ids[i]==pads[0].id || ids[i]==pads[1].id)continue;
            Device* d=!pads[0].id?&pads[0]:!pads[1].id?&pads[1]:nullptr;
            if(!d)break;
            auto p=SDL_OpenGamepad(ids[i]);
            if(!p)continue;
            d->id=ids[i];d->pad=p;
            d->sensor=SDL_GamepadHasSensor(p,SDL_SENSOR_GYRO) &&
                SDL_SetGamepadSensorEnabled(p,SDL_SENSOR_GYRO,true);
            unsigned hash=(unsigned(SDL_GetGamepadVendor(p))<<16)|SDL_GetGamepadProduct(p);
            const char* text=SDL_GetGamepadSerial(p);
            if(!text||!*text)text=SDL_GetGamepadName(p);
            if(text)while(*text)hash=(hash^unsigned((unsigned char)*text++))*16777619u;
            d->identity=hash?hash:1;
        }
        SDL_free(ids);
    }
    void pump(Uint64 now){
        if(!open() || (now==lastPump && !rescan))return;
        bool stale=now-lastPump>125;
        lastPump=now;
        SDL_Event e;
        while(SDL_PollEvent(&e)){
            if(e.type==SDL_EVENT_GAMEPAD_ADDED || e.type==SDL_EVENT_GAMEPAD_REMOVED)rescan=true;
            if(stale || e.type!=SDL_EVENT_GAMEPAD_SENSOR_UPDATE || e.gsensor.sensor!=SDL_SENSOR_GYRO)continue;
            for(auto& seat:seats)if(seat.slot>=0 && seat.previous>0){
                auto& d=pads[seat.slot];
                if(d.id==e.gsensor.which && d.sensor)
                    seat.sample(d,e.gsensor.data,e.gsensor.sensor_timestamp?e.gsensor.sensor_timestamp:e.common.timestamp,now);
            }
        }
        if(rescan || now-lastScan>=1000){scan();rescan=false;lastScan=now;}
        if(stale)for(auto& d:pads){d.dx=d.dy=0;d.last=0;}
    }
};
static Hub& hub(){static Hub data;return data;}
static XINPUT_GAMEPAD translate(SDL_Gamepad* p){
    XINPUT_GAMEPAD g{};
    auto axis=[&](SDL_GamepadAxis a){return SDL_GetGamepadAxis(p,a);};
    auto invert=[](int v){return SHORT(std::min(32767,-v));};
    g.sThumbLX=axis(SDL_GAMEPAD_AXIS_LEFTX);g.sThumbLY=invert(axis(SDL_GAMEPAD_AXIS_LEFTY));
    g.sThumbRX=axis(SDL_GAMEPAD_AXIS_RIGHTX);g.sThumbRY=invert(axis(SDL_GAMEPAD_AXIS_RIGHTY));
    g.bLeftTrigger=BYTE(std::max(0,int(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER)))/128);
    g.bRightTrigger=BYTE(std::max(0,int(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)))/128);
    constexpr WORD mapping[]={XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_B,XINPUT_GAMEPAD_X,XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_BACK,0,XINPUT_GAMEPAD_START,XINPUT_GAMEPAD_LEFT_THUMB,XINPUT_GAMEPAD_RIGHT_THUMB,
        XINPUT_GAMEPAD_LEFT_SHOULDER,XINPUT_GAMEPAD_RIGHT_SHOULDER,1,2,4,8};
    for(int i=0;i<15;i++)if(mapping[i] && SDL_GetGamepadButton(p,SDL_GamepadButton(i)))g.wButtons|=mapping[i];
    return g;
}
}
extern "C" __declspec(dllexport) void tc4gyro(int index,int action,TC4Gyro* state){
    auto& h=motion::hub();
    if(action==GyroStop){h.shutdown();return;}
    if(unsigned(index)>1)return;
    auto& seat=h.seats[index];
    auto& v=seat.config.view;
    if(action==GyroConfigure && state){
        v.enabled=!!state->enabled;
        v.hold=std::clamp(state->hold,0,2);
        v.sensitivity=std::clamp(state->sensitivity,25,300);
        v.center=state->center==14?17:std::clamp(state->center,0,17);
        v.status=GyroIdle;
        seat.save();
    }
    if(action==GyroCalibrate)seat.calibrate(SDL_GetTicks());
    if(state)*state=v;
}
