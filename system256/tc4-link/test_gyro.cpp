// Standalone SDL integration test. Build and run in an empty test directory.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
static int keyHeld;
static SHORT testKey(int key){return keyHeld==key?SHORT(0x8000):0;}
#define GetAsyncKeyState testKey
#include <Xinput.h>
// Simulate a foreground game window and an XInput device which SDL has
// already enumerated in another slot. Never poll a real pad in this test.
static DWORD testWindowPid(HWND,DWORD* pid){*pid=GetCurrentProcessId();return 1;}
static DWORD testPad(DWORD slot,XINPUT_STATE* state){
    *state={};
    if(slot!=1)return ERROR_DEVICE_NOT_CONNECTED;
    state->Gamepad.wButtons=XINPUT_GAMEPAD_B;
    return ERROR_SUCCESS;
}
#define GetWindowThreadProcessId testWindowPid
#define XInputGetState testPad
#include "transport.cpp"
#undef XInputGetState
#undef GetWindowThreadProcessId
#include "../royale/tc4_pause.h"
#include "campaign_input.h"
#undef GetAsyncKeyState
#include "../arcade-safe-r13/tc4_aim.h"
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
static TC4Input pollPad(int seat,int binding,bool test=false){
    std::array<int,vpn3::PadActionCount> buttons{};
    buttons[vpn3::PadReload]=binding;
    unsigned masks[vpn3::PadActionCount]{};
    for(int i=0;i<vpn3::PadActionCount;i++)
        masks[i]=vpn3::padActionMask(buttons,static_cast<vpn3::PadAction>(i));
    TC4Input result{};
    sampleCabinet(nullptr,0,test?2:0,nullptr,masks,100,&result,seat?'2':'1',seat,false);
    return result;
}

static void testPedals(Fake& one,Fake& two){
    Fake* pads[]={&one,&two};
    for(int seat=0;seat<2;seat++){
        auto& pad=*pads[seat];
        for(auto button:{SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_EAST,SDL_GAMEPAD_BUTTON_WEST,
                         SDL_GAMEPAD_BUTTON_NORTH,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
                         SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,SDL_GAMEPAD_BUTTON_BACK,
                         SDL_GAMEPAD_BUTTON_START,SDL_GAMEPAD_BUTTON_LEFT_STICK,SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                         SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,
                         SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT}){
            pad.button(button,true);
            SDL_Delay(3);
            auto first=pollPad(seat,0);
            assert(first.connected && first.physical);
            assert(bool(first.held&2)==(button==SDL_GAMEPAD_BUTTON_EAST));
            assert(bool(pollPad(seat,9).held&2)==(button==SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
            assert(!pollPad(1-seat,0).held);
            pad.button(button,false);
            SDL_Delay(3);
            assert(!pollPad(seat,0).held);
        }
        for(auto axis:{SDL_GAMEPAD_AXIS_LEFT_TRIGGER,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}){
            assert(SDL_SetJoystickVirtualAxis(pad.stick,axis,32767));
            SDL_Delay(3);
            assert((pollPad(seat,0).held&3)==(axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER?2u:1u));
            assert(!(pollPad(seat,9).held&2) && !pollPad(1-seat,0).held);
            assert(SDL_SetJoystickVirtualAxis(pad.stick,axis,-32768));
            SDL_Delay(3);
            assert(!pollPad(seat,0).held);
        }
    }
    one.button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
    two.button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    SDL_Delay(3);
    assert(pollPad(0,9).pressed==2 && pollPad(1,11).pressed==2);
    assert(pollPad(0,9).held==2 && !pollPad(1,11).pressed);
    one.button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
    SDL_Delay(3);
    assert(!pollPad(0,9).held && pollPad(1,11).held==2);
    two.button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
    SDL_Delay(3);
    assert(!pollPad(1,11).held);
    puts("PASS independent default and custom pedals, both triggers and 14 buttons per seat");
}

static void testLateGun(){
    // Synthetic A49 input banks. No dump or graphics device required.
    static unsigned ram[0xc20000/4]{};
    auto data=reinterpret_cast<unsigned char*>(ram);
    tc4::LateGun gun;
    constexpr uint64_t shot=(1ull<<63)|(0x8008ull<<32)|(5678ull<<16)|1234;
    ram[0xc1e12c/4]=0x78000;
    gun.sample(data,shot,true);
    assert(!gun.valid && ram[0xc1e12c/4]==0x78000);
    ram[0x347010/4]=0x8c47e12c;
    ram[0x347014/4]=0xaca7e11c;
    ram[0x343234/4]=0x8ca40038;
    ram[0xc1dfd4/4]=1;
    gun.sample(data,shot,false);
    assert(!gun.valid && ram[0xc1e12c/4]==0x78000);
    gun.sample(data,shot,true);
    assert(gun.valid && ram[0xc1e128/4]==0x880 && ram[0xc1e12c/4]==0x78880);
    for(unsigned i=0;i<4;i++){
        assert(ram[0xc1e008/4+2*i]==5678 && ram[0xc1e00c/4+2*i]==1234);
    }
    gun.sample(data,shot,true);
    assert(!ram[0xc1e128/4] && ram[0xc1e130/4]==0x880);
    gun.sample(data,(1ull<<63)|(4ull<<32),true);
    assert(ram[0xc1e134/4]==0x880 && ram[0xc1e128/4]==0x400 && ram[0xc1e008/4]==5678);
    gun.sample(data,0,true);
    assert(!gun.valid);
    puts("PASS late gun press, hold, release, pedal, offscreen and compatibility guards");
}

static void testCabinetInput(){
    testLateGun();
    Receiver r;
    r.pair=r.guns=r.sinden=true;
    r.bus=&r.solo;
    HANDLE first=(HANDLE)uintptr_t(1),second=(HANDLE)uintptr_t(2),buttons=(HANDLE)uintptr_t(3);
    r.identities.emplace(first,Receiver::Identity{GUID{1},first});
    r.identities.emplace(second,Receiver::Identity{GUID{2},second});
    r.identities.emplace(buttons,Receiver::Identity{GUID{2},second});
    RAWMOUSE click{},pos{};
    click.usButtonFlags=RI_MOUSE_LEFT_BUTTON_DOWN;
    pos.usFlags=MOUSE_MOVE_ABSOLUTE;
    pos.lLastX=16384;
    r.receive(first,click);
    r.receive(first,pos);
    pos.lLastX=49152;
    r.receive(second,pos);
    r.receive(buttons,click);
    assert(r.devices[0]==first && r.devices[1]==second);
    assert(!r.solo.seat[0].pressed && !r.solo.seat[1].pressed);
    assert(r.solo.seat[0].x==16384 && r.solo.seat[1].x==49152);
    click.usButtonFlags=RI_MOUSE_MIDDLE_BUTTON_DOWN;
    r.receive(buttons,click);
    assert(!r.solo.seat[0].pressed && r.solo.seat[1].pressed==4);
    int keys[]={-1,-2,53,257,300,301,-3};
    TC4Input input{};
    readActions(keys,4,4,input);
    assert(input.pressed==128 && input.held==128);
    r.remove(buttons);
    assert(r.solo.seat[0].paired && !r.solo.seat[1].paired);

    r.remove(first);
    r.loadPair("test-pair.bin");
    r.identities.emplace(first,Receiver::Identity{GUID{1},first});
    r.identities.emplace(second,Receiver::Identity{GUID{2},second});
    click.usButtonFlags=RI_MOUSE_LEFT_BUTTON_DOWN;
    r.receive(first,click);
    r.receive(second,pos);
    r.receive(second,click);
    r.receive(first,pos);
    assert(r.devices[0]==first && r.devices[1]==second && r.saved[0] && r.saved[1]);
    r.remove(first);r.remove(second);
    r.loadPair("test-pair.bin");
    r.identities.emplace(first,Receiver::Identity{GUID{2},first});
    r.identities.emplace(second,Receiver::Identity{GUID{1},second});
    r.receive(first,pos);r.receive(first,click);
    r.receive(second,pos);r.receive(second,click);
    assert(r.devices[0]==second && r.devices[1]==first);
    // Return to Solo after Input Test. Reversed handles and a P2 trigger
    // must not steal P1, even if P2 reports the first absolute position.
    r.remove(first);r.remove(second);
    r.pair=false;r.soloGun=true;
    r.loadPair("test-pair.bin");
    r.identities.emplace(first,Receiver::Identity{GUID{2},first});
    r.identities.emplace(second,Receiver::Identity{GUID{1},second});
    r.receive(first,pos);r.receive(first,click);
    assert(!r.devices[0] && !r.solo.seat[0].pressed);
    r.receive(second,pos);r.receive(second,click);
    assert(r.devices[0]==second && r.solo.seat[0].pressed==1);
    r.remove(second);
    r.loadPair(nullptr);
    r.receive(first,pos);
    assert(!r.devices[0] && r.solo.seat[0].paired);
    r.receive(second,pos);r.receive(second,click);
    assert(r.devices[0]==second && r.solo.seat[0].pressed==1);
    std::remove("test-pair.bin");

    unsigned player[128]={};
    auto refill=[&]{return tc4::refillPracticeAmmo(reinterpret_cast<unsigned char*>(player));};
    player[0x44/4]=3;
    assert(!refill());
    player[0x18c/4]=0x100000;
    player[0x1e0/4]=17;
    assert(refill()==15 && !refill());
    for(unsigned slot=0;slot<4;slot++){
        player[0x1d4/4]=slot;
        player[0x18c/4]=(slot+1)<<20;
        --player[0x1b4/4+slot];
        assert(refill()==(1u<<slot) && player[0x1e0/4]==17);
    }
    player[0x1b8/4]=250;
    assert(!refill() && player[0x1b8/4]==250);
    player[0x1c0/4]=0;
    player[0x1d4/4]=4;
    assert(!refill());
    player[0x1d4/4]=0;
    player[0x44/4]=0;
    assert(!refill());
    tc4::CampaignInput campaign;
    unsigned ram[2400]={},*s=ram+1;
    auto update=[&](int chapter,bool next){return campaign.tick((unsigned char*)ram,4,chapter,next);};
    s[0x18c/4]=0x100000;s[0x44/4]=2;s[0x1bc/4]=30;
    assert(!update(0,true) && s[0x1d4/4]==0);
    assert(!update(1,true) && s[0x1d4/4]==2);
    assert(!update(1,true) && s[0x1d4/4]==0);
    s[0x18c/4]=0x100045;s[0x1ac/4]=0x4001;
    s[0x1b8/4]=150;s[0x1c0/4]=2;
    for(unsigned n=1;n<=4;++n){
        const unsigned slot=n%4;
        assert(!update(1,true));
        assert(s[0x1d4/4]==slot && s[0x1d8/4]==30);
        assert(s[0x18c/4]==(0x45|((slot+1)<<20)));
        assert(s[0x1ac/4]==(0x4001|(slot<<3)));
    }
    assert(!update(0,true) && !update(1,false) && s[0x1d4/4]==0);
    s[0x18c/4]=0x500000;assert(!update(1,true) && s[0x1d4/4]==0);
    s[0x18c/4]=0x100000;
    s[0x1d4/4]=5;assert(!update(1,true) && s[0x1d4/4]==5);
    ++s[0x1e0/4];
    assert(update(1,false) && !update(1,false));
    s[0x21f0/4]=0x282470;s[0x2260/4]=1;s[0x2264/4]=0;s[0x2268/4]=0;
    assert(!update(0,false));
    s[0x2268/4]=1;s[0x1d4/4]=0;
    assert(!update(0,false));
    ++s[0x1e0/4];
    assert(update(0,true) && s[0x1d4/4]==1 && !update(0,false));
    s[0x2278/4]=5;
    assert(!update(0,true) && s[0x1d4/4]==1);
    s[0x2278/4]=4;
    assert(tc4::playable(1,0,1,4) && !tc4::playable(1,0,1,5) && !tc4::playable(1,0,0,3));
    for(bool pressed:{false,true}){
        assert(tc4::pedalState(pressed,true,true,true)!=pressed);
        assert(tc4::pedalState(pressed,false,true,true)==pressed);
        assert(tc4::pedalState(pressed,true,false,true)==pressed);
        assert(!tc4::pedalState(pressed,true,true,false));
    }
    s[0x1d4/4]=0;
    s[0x1e0/4]+=11;
    assert(!update(0,false));
    s[0x1d4/4]=2;s[0x1e0/4]+=11;
    assert(update(0,false) && !update(0,false));
    s[0x1e0/4]=0;assert(!update(0,false));
    s[0x2260/4]=2;++s[0x1e0/4];assert(!update(0,false));
    puts("PASS paired HID reports, optional bindings, shot events and slot guards");
}

static void testViewSwitch(){
    for(double width : {640.,1280.,1920.,3840.}){
        const vpn3::Viewport view{80.,0.,width,width*9/16};
        auto aim=[&](double x,bool wide=true){
            return tc4wide::sample({view.x+x,view.height/2},view,{},{8,0},wide);
        };
        assert(!aim(0).on_screen && !aim(width-1).on_screen);
        assert(aim(0).normalized.x==0 && aim(width-1).normalized.x==1);
        assert(aim(width*.01).on_screen && aim(width*.99).on_screen);
        assert(aim(0,false).on_screen && !aim(-1,false).on_screen);
        assert(tc4wide::sample({view.x+width*.5,0},view,{},{},true).on_screen);
        assert(vpn3::move_pad_aim({.98,.5},{1,0},.05,true).x==1);
        assert(vpn3::gyro_aim({.02,.5},-.2,0,false,true).x==0);
    }
    puts("PASS horizontal view switching and 4:3 bounds");
}

int main(){
    testViewSwitch();
    testCabinetInput();
    std::filesystem::create_directories(motion::file(0).parent_path());
    assert(!std::filesystem::exists(motion::file(0)) && !std::filesystem::exists(motion::file(1)));
    auto& h=motion::hub();
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI,"0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI,"0");
    assert(h.open());
    Fake one(0);
    one.button(SDL_GAMEPAD_BUTTON_EAST,true);
    SDL_Delay(6);
    auto p1=pollPad(0,0,true),missing=pollPad(1,0,true);
    assert(p1.connected && (p1.held&2));
    assert(!missing.connected && !missing.held && !missing.pressed);
    // Exercise gameplay with gyro off as well as the two-seat diagnostic.
    assert(_putenv_s("TC4_LINK_LOCAL","1")==0);
    unsigned masks[vpn3::PadActionCount]{};
    masks[vpn3::PadReload]=vpn3::padButtonMask(6);
    auto play=[&](int side){
        session().role=side;
        TC4Input result{};
        sampleCabinet(nullptr,0,0,nullptr,masks,100,&result,side?'2':'1',-1,false);
        return result;
    };
    assert(play(0).held==2);
    assert(!play(1).connected);
    session().role=0;
    assert(_putenv_s("TC4_LINK_LOCAL","")==0);
    one.button(SDL_GAMEPAD_BUTTON_EAST,false);
    Fake two(1);
    SDL_PumpEvents();
    h.scan();
    printf("ids %u %u got %u %u names %s / %s error %s\n",one.id,two.id,h.pads[0].id,h.pads[1].id,SDL_GetGamepadName(h.pads[0].pad),SDL_GetGamepadName(h.pads[1].pad),SDL_GetError());
    assert(h.pads[0].id==one.id && h.pads[1].id==two.id);
    testPedals(one,two);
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
