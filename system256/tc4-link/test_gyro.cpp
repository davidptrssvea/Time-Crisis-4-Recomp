// Standalone SDL integration test. Build and run in an empty test directory.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
static int keyHeld;
static SHORT testKey(int key){return keyHeld==key?SHORT(0x8000):0;}
#define GetAsyncKeyState testKey
#include "transport.cpp"
#undef GetAsyncKeyState
#include "runtime/vpn3_aim.h"
#include <cassert>
#include <chrono>
#include <thread>
#undef assert
#define assert(x) do{if(!(x)){fprintf(stderr,"%d %s\n",__LINE__,#x);exit(7);}}while(0)
struct Fake {
    SDL_JoystickID id;
    SDL_Joystick* stick;
    explicit Fake(int n) {
        SDL_VirtualJoystickSensorDesc sensor{SDL_SENSOR_GYRO,250};
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.name=n?"Virtual Motion Two":"Virtual Motion One";
        desc.vendor_id=0xdead;desc.product_id=0x90+n;
        desc.naxes=SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
        desc.nsensors=1;desc.sensors=&sensor;
        id=SDL_AttachVirtualJoystick(&desc);
        stick=SDL_OpenJoystick(id);
        assert(stick && id);
    }
    void send(float x,float y,float z=0){
        float angles[]={x,y,z};
        assert(SDL_SendJoystickVirtualSensorData(stick,SDL_SENSOR_GYRO,SDL_GetTicksNS(),angles,3));
    }
    void button(SDL_GamepadButton b,bool down){
        assert(SDL_SetJoystickVirtualButton(stick,b,down));
    }
    void unplug(){SDL_CloseJoystick(stick);assert(SDL_DetachVirtualJoystick(id));}
};
int main(){
    std::filesystem::create_directories(motion::file(0).parent_path());
    assert(!std::filesystem::exists(motion::file(0)) && !std::filesystem::exists(motion::file(1)));
    auto& h=motion::hub();
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI,"0");
    assert(h.open());
    Fake one(0),two(1);
    SDL_PumpEvents();
    h.scan();
    printf("ids %u %u got %u %u names %s / %s error %s\n",one.id,two.id,h.pads[0].id,h.pads[1].id,SDL_GetGamepadName(h.pads[0].pad),SDL_GetGamepadName(h.pads[1].pad),SDL_GetError());
    assert(h.pads[0].id==one.id && h.pads[1].id==two.id);
    TC4Input input[2];
    XINPUT_GAMEPAD pad[2];
    auto tick=[&](int phase=2,bool focus=true){
        SDL_Delay(6);
        for(int i=0;i<2;++i){
            input[i]={};
            sampleMotion(i?'2':'1',i,i,phase,focus,pad[i],input[i]);
        }
    };
    tick();
    TC4Gyro g[2];
    for(int i=0;i<2;++i){
        tc4gyro(i,GyroRead,g+i);
        std::printf("P%d %s sensor=%d\n",i+1,g[i].name,g[i].sensor);
        assert(g[i].sensor && !g[i].enabled);
    }
    keyHeld=VK_F5;tick();keyHeld=0;
    assert(h.seats[0].config.view.status==GyroWaiting && h.seats[1].config.view.status==GyroIdle);
    tick(1);tick();
    assert(h.seats[0].config.view.status==GyroIdle);
    one.button(SDL_GAMEPAD_BUTTON_LEFT_STICK,true);
    tick();
    one.button(SDL_GAMEPAD_BUTTON_LEFT_STICK,false);
    tc4gyro(0,GyroRead,g);
    assert(g[0].status==GyroWaiting);
    keyHeld=VK_F6;tick();keyHeld=0;
    assert(h.seats[1].config.view.status==GyroWaiting);
    auto until=SDL_GetTicks()+2450;
    while(SDL_GetTicks()<until){
        one.send(.028f,-.031f);
        two.send(-.017f,.014f);
        tick();
    }
    for(int i=0;i<2;++i){
        tc4gyro(i,GyroRead,g+i);
        std::printf("P%d samples %u state %d saved %d\n",i+1,h.seats[i].samples,g[i].status,!g[i].saveFailed);
        assert(g[i].status==GyroReady && g[i].enabled && !g[i].saveFailed && g[i].calibrated);
        motion::Seat persisted;persisted.load(i);
        assert(persisted.config.identity==h.pads[i].identity);
    }
    for(int i=0;i<5;i++){
        one.send(.028f,-.031f);two.send(-.017f,.014f);tick(0);
        assert(input[0].turnX==0 && input[1].turnY==0);
    }
    one.send(.028f,-.431f);two.send(.383f,.014f);tick(0);
    assert(input[0].turnX>0 && input[0].turnY==0 && input[1].turnY<0 && input[1].turnX==0);
    one.button(SDL_GAMEPAD_BUTTON_RIGHT_STICK,true);
    two.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
    tick(0);
    assert(input[0].center && !input[1].center);
    assert(pad[1].wButtons&XINPUT_GAMEPAD_A);
    assert(!(pad[0].wButtons&XINPUT_GAMEPAD_A));
    one.button(SDL_GAMEPAD_BUTTON_RIGHT_STICK,false);two.button(SDL_GAMEPAD_BUTTON_SOUTH,false);
    g[1].sensitivity=170;g[1].hold=2;g[1].center=8;
    tc4gyro(1,GyroConfigure,g+1);
    motion::Seat p2;p2.load(1);
    assert(p2.config.view.center==8 && p2.config.view.sensitivity==170 && p2.config.view.hold==2);
    two.send(.383f,.014f);tick(0);
    assert(input[1].turnX>0 && input[1].turnY==0);
    auto point=vpn3::gyro_aim({.5,.5},.4,.15,false,true);
    assert(std::abs(point.x-.725)<1e-6 && std::abs(point.y-.65)<1e-6);
    point=vpn3::gyro_aim(point,.2,-.4,true,false);
    assert(point.x==.5 && point.y==.5);
    two.button(SDL_GAMEPAD_BUTTON_WEST,true);tick(0);
    assert(!input[0].center && input[1].center);
    tick(1);one.send(.028f,-.7f);tick(1);tick(0);
    assert(input[0].turnX==0);
    tick(0,false);one.send(.028f,-.7f);tick(0);
    assert(input[0].turnX==0);
    tick();
    tc4gyro(1,GyroCalibrate,nullptr);
    const auto old=h.seats[1].config.bias;
    until=SDL_GetTicks()+750;
    while(SDL_GetTicks()<until){two.send(.6f,0);tick();}
    assert(h.seats[1].config.view.status==GyroMoving && h.seats[1].config.bias==old);
    one.unplug();h.rescan=true;tick();
    assert(!h.seats[0].config.view.sensor && h.seats[1].config.view.sensor);
    two.unplug();tc4gyro(0,GyroStop,nullptr);
    puts("PASS SDL3 virtual gyro pair: calibration, drift, button edges, recenter, persistence, rejection, focus and disconnect");
}
