// One raw receiver per desktop session. Only the first local cabinet registers
// with Windows. Each consumer drains its own edges and motion, never its peer's.
#include <commctrl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#pragma comment(lib,"cfgmgr32.lib")
#include <unordered_map>
#include <utility>
#pragma comment(lib,"comctl32.lib")
namespace {
// Constrain only the Windows pointer. The gun's absolute reports still come
// directly from WM_INPUT, including coordinates beyond the playable area.
struct GunPointer {
    HWND window = nullptr;
    RECT bounds{};
    bool owned = false, moving = false;
    void release() {
        RECT current{};
        if (owned && GetClipCursor(&current) && EqualRect(&current, &bounds))
            ClipCursor(nullptr);
        owned = false;
    }
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<GunPointer*>(data);
        switch (msg) {
        case WM_ENTERSIZEMOVE: self.moving = true; self.release(); break;
        case WM_EXITSIZEMOVE: self.moving = false; break;
        case WM_KILLFOCUS: case WM_CANCELMODE: case WM_WINDOWPOSCHANGING:
            self.release(); break;
        case WM_ACTIVATEAPP: if (!w) self.release(); break;
        case WM_NCDESTROY:
            self.release();
            self.window = nullptr;
            RemoveWindowSubclass(hwnd, proc, id);
            break;
        }
        return DefSubclassProc(hwnd, msg, w, l);
    }
    void update(HWND hwnd, bool enabled) {
        if (!enabled || !hwnd || hwnd != GetForegroundWindow() || IsIconic(hwnd) ||
            !IsWindowVisible(hwnd) || moving) {
            release();
            return;
        }
        if (window != hwnd) {
            release();
            if (window) RemoveWindowSubclass(window, proc, 43);
            window = nullptr;
            if (!SetWindowSubclass(hwnd, proc, 43, reinterpret_cast<DWORD_PTR>(this))) return;
            window = hwnd;
        }
        RECT r{};
        if (!GetClientRect(hwnd, &r) || r.right < 2 || r.bottom < 2) {
            release();
            return;
        }
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
        if (owned && EqualRect(&r, &bounds)) return;
        release();
        if (hwnd == GetForegroundWindow() && ClipCursor(&r)) {
            bounds = r;
            owned = true;
        }
    }
};
static GunPointer gunPointer;

struct RawSeat {
    volatile LONG held, pressed, dx, dy, x, y, absolute, paired;
    void reset() {
        InterlockedExchange(&paired,0);
        InterlockedExchange(&held,0);
        InterlockedExchange(&pressed,0);
        InterlockedExchange(&dx,0);
        InterlockedExchange(&dy,0);
        InterlockedExchange(&absolute,0);
    }
    void packet(const RAWMOUSE& m,bool join) {
        if(m.usFlags & MOUSE_MOVE_ABSOLUTE){
            InterlockedExchange(&x,m.lLastX);
            InterlockedExchange(&y,m.lLastY);
            InterlockedExchange(&absolute,(m.usFlags&MOUSE_VIRTUAL_DESKTOP)?2:1);
        } else if(!absolute){
            InterlockedExchangeAdd(&dx,m.lLastX);
            InterlockedExchangeAdd(&dy,m.lLastY);
        }
        if(join){InterlockedExchange(&paired,1);return;}
        for(unsigned b=0;b<5;++b){
            if(m.usButtonFlags & (1u<<(2*b))){
                InterlockedOr(&held,1u<<b);
                InterlockedOr(&pressed,1u<<b);
            }
            if(m.usButtonFlags & (2u<<(2*b)))InterlockedAnd(&held,~(1u<<b));
        }
    }
};
struct RawShared { volatile LONG ready; RawSeat seat[2]; volatile LONG peerShots, peerTelemetry; };
static_assert(sizeof(RawShared)<=96);
bool inSession(){
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    auto &link=session();
    const DWORD peer=link.owners?DWORD(link.owners[1-link.role]):0;
    if(!pid || (pid!=GetCurrentProcessId() && pid!=peer))return false;
    return true;
}
// Composite USB devices may expose movement and buttons as two HID
// collections. Only merge interfaces when Windows identifies one physical
// container. VID/PID alone would merge two identical guns.
static GUID deviceContainer(HANDLE device){
    WCHAR path[1024]{},instance[MAX_DEVICE_ID_LEN]{};
    UINT chars=1024;
    if(GetRawInputDeviceInfoW(device,RIDI_DEVICENAME,path,&chars)==UINT(-1))return {};
    DEVPROPTYPE type=0;
    ULONG size=sizeof(instance);
    if(CM_Get_Device_Interface_PropertyW(path,&DEVPKEY_Device_InstanceId,&type,
        reinterpret_cast<PBYTE>(instance),&size,0)!=CR_SUCCESS || type!=DEVPROP_TYPE_STRING)return {};
    DEVINST node=0;
    if(CM_Locate_DevNodeW(&node,instance,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS)return {};
    GUID id{};
    size=sizeof(id);
    if(CM_Get_DevNode_PropertyW(node,&DEVPKEY_Device_ContainerId,&type,
        reinterpret_cast<PBYTE>(&id),&size,0)!=CR_SUCCESS || type!=DEVPROP_TYPE_GUID)return {};
    // The shared system container cannot distinguish physical devices.
    constexpr GUID systemId={0,0,0,{0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}};
    return id==systemId?GUID{}:id;
}

struct Receiver {
    RawShared solo{}, *bus=nullptr;
    HANDLE devices[2]{};
    struct Identity { GUID container; HANDLE primary; };
    std::unordered_map<HANDLE,Identity> identities;
    bool sinden=false;
    // Without a saved pair, hovering must not reserve the Solo seat.
    bool soloGun=false;
    // Keep only local fingerprints. Device handles change on every reconnect.
    uint64_t saved[2]{};
    const char* profile=nullptr;
    static uint64_t fingerprint(const void* ptr,size_t count){
        auto bytes=static_cast<const unsigned char*>(ptr);
        uint64_t h=14695981039346656037ull;
        for(size_t n=0;n<count;++n)h=(h^bytes[n])*1099511628211ull;
        return h;
    }
    uint64_t key(HANDLE device){
        if(auto it=identities.find(device);it!=identities.end() && it->second.container!=GUID{})
            return fingerprint(&it->second.container,sizeof(GUID));
        WCHAR path[1024]{};
        UINT chars=1024;
        if(GetRawInputDeviceInfoW(device,RIDI_DEVICENAME,path,&chars)==UINT(-1) || !path[0])return 0;
        return fingerprint(path,wcslen(path)*sizeof(WCHAR));
    }
    void loadPair(const char* file){
        profile=file;
        saved[0]=saved[1]=0;
        if(!profile)return;
        if(auto f=std::fopen(profile,"rb")){
            if(std::fread(saved,sizeof(saved),1,f)!=1 || !saved[0] || !saved[1] ||
               saved[0]==saved[1] || std::fgetc(f)!=EOF)saved[0]=saved[1]=0;
            std::fclose(f);
        }
    }
    void remember(){
        if(!profile || saved[0] || !devices[0] || !devices[1])return;
        uint64_t ids[]={key(devices[0]),key(devices[1])};
        if(!ids[0] || !ids[1] || ids[0]==ids[1])return;
        if(auto f=std::fopen(profile,"wb")){
            bool ok=std::fwrite(ids,sizeof(ids),1,f)==1;
            if(std::fclose(f)==0 && ok)std::copy_n(ids,2,saved);
        }
    }
    HANDLE source(HANDLE device){
        if(!sinden)return device;
        if(auto it=identities.find(device);it!=identities.end())return it->second.primary;
        const auto id=deviceContainer(device);
        HANDLE primary=device;
        if(id!=GUID{})for(const auto& item:identities)
            if(item.second.container==id){primary=item.second.primary;break;}
        identities.emplace(device,Identity{id,primary});
        return primary;
    }
    std::unordered_map<HANDLE,RAWMOUSE> absolute;
    std::unordered_map<HANDLE,ULONGLONG> pending;
    HWND window=nullptr;
    bool localTest=false, pair=false, enabled=false, paused=false, guns=false;
    void remove(HANDLE device){
        if(auto it=identities.find(device);it!=identities.end()){
            device=it->second.primary;
            std::erase_if(identities,[&](const auto& entry){return entry.second.primary==device;});
        }
        absolute.erase(device);
        pending.erase(device);
        for(unsigned i=0;i<2;++i)if(device && devices[i]==device){
            devices[i]=nullptr;bus->seat[i].reset();
        }
    }
    void receive(HANDLE device,const RAWMOUSE& m){
        if(!device)return;
        device=source(device);
        if(m.usFlags&MOUSE_MOVE_ABSOLUTE)absolute[device]=m;
        for(unsigned i=0;i<(pair?2:1);++i){
            if(devices[i]==device){bus->seat[i].packet(m,false);return;}
        }
        if(paused)return;
        const bool click=(m.usButtonFlags&RI_MOUSE_LEFT_BUTTON_DOWN)!=0;
        // A button packet may precede the first optical update. Never join
        // another gun or an ordinary mouse on the strength of that click.
        if(guns && !absolute.contains(device)){
            if(pair && click)pending[device]=GetTickCount64();
            return;
        }
        if(soloGun && !pair && !saved[0] && !click){
            if(m.usFlags&MOUSE_MOVE_ABSOLUTE){
                auto& preview=bus->seat[0];
                preview.reset();
                preview.packet(m,true);
            }
            return;
        }
        if(pair && !click){
            auto it=pending.find(device);
            if(it==pending.end() || GetTickCount64()-it->second>1200)return;
        }
        pending.erase(device);
        unsigned begin=0;
        if(profile && saved[0]){
            const auto id=key(device);
            if(id!=saved[0] && id!=saved[1])return;
            begin=id==saved[1];
            if(devices[begin])return;
        }else if(pair && guns && !devices[0] && !devices[1]){
            // Preserve first-click order when optical and button packets arrive separately.
            const auto now=GetTickCount64();
            for(auto& entry:pending)if(now-entry.second<=1200){begin=1;break;}
        }
        for(unsigned i=begin;i<(pair?2:1);++i)if(!devices[i]){
            devices[i]=device;
            auto& seat=bus->seat[i];
            seat.reset();
            // Some guns send coordinate and button reports separately.
            if(!(m.usFlags&MOUSE_MOVE_ABSOLUTE) && absolute.contains(device))
                seat.packet(absolute.at(device),true);
            seat.packet(m,pair);
            if(!pair)InterlockedExchange(&seat.paired,1);
            remember();
            return;
        }
    }
    static LRESULT CALLBACK proc(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR user){
        auto &r=*reinterpret_cast<Receiver*>(user);
        if(message==WM_INPUT_DEVICE_CHANGE && wp==GIDC_REMOVAL)r.remove(reinterpret_cast<HANDLE>(lp));
        if(message==WM_INPUT && r.enabled && inSession()){
            RAWINPUT packet{};UINT size=sizeof(packet);
            if(GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,&packet,&size,sizeof(RAWINPUTHEADER))!=UINT(-1)
               && packet.header.dwType==RIM_TYPEMOUSE)
                r.receive(packet.header.hDevice,packet.data.mouse);
        }
        if(message==WM_NCDESTROY)RemoveWindowSubclass(window,proc,id);
        return DefSubclassProc(window,message,wp,lp);
    }
    void init(HWND hwnd,int raw,bool twoHere){
        const bool gunMode=raw!=2;
        const char* soloProfile=std::getenv("TC4_SOLO_PAIR");
        const bool useSinden=raw==3 || (gunMode && !twoHere && soloProfile && *soloProfile=='s');
        if(enabled && guns==gunMode && sinden==useSinden && localTest==twoHere)return;
        sinden=useSinden;
        identities.clear();
        localTest=twoHere;
        auto& link=session();
        pair=twoHere || link.owners!=nullptr;
        guns=gunMode;
        bus=link.owners?reinterpret_cast<RawShared*>(const_cast<LONG*>(link.owners+2)):&solo;
        enabled=true;
        if(link.owners && link.role)return;
        soloGun=soloProfile && guns && !link.owners;
        const char* file=nullptr;
        if(soloGun)
            file=sinden?"../link-local-1/sinden-pair.bin":"../link-local-1/raw-pair.bin";
        else if(link.owners && guns && std::getenv("TC4_LINK_LOCAL"))
            file=sinden?"sinden-pair.bin":"raw-pair.bin";
        loadPair(file);
        devices[0]=devices[1]=nullptr;
        absolute.clear();
        pending.clear();
        for(auto& seat:bus->seat)seat.reset();
        if(window){InterlockedExchange(&bus->ready,1);return;}
        RAWINPUTDEVICE rid{1,2,DWORD(RIDEV_DEVNOTIFY | (link.owners?RIDEV_INPUTSINK:0)),hwnd};
        if(!SetWindowSubclass(hwnd,proc,42,reinterpret_cast<DWORD_PTR>(this)) ||
           !RegisterRawInputDevices(&rid,1,sizeof(rid))){
            RemoveWindowSubclass(hwnd,proc,42);
            InterlockedExchange(&bus->ready,-1);
            return;
        }
        window=hwnd;
        InterlockedExchange(&bus->ready,1);
    }
};
int virtualKey(int key){
    if(key>=290 && key<=301)return VK_F1+key-290;
    if(key>=257 && key<=269){
        constexpr int table[]={VK_RETURN,VK_TAB,VK_BACK,VK_INSERT,VK_DELETE,VK_RIGHT,VK_LEFT,VK_DOWN,VK_UP,VK_PRIOR,VK_NEXT,VK_HOME,VK_END};
        return table[key-257];
    }
    if(key>=340 && key<=346){
        constexpr int mods[]={VK_LSHIFT,VK_LCONTROL,VK_LMENU,0,VK_RSHIFT,VK_RCONTROL,VK_RMENU};
        return mods[key-340];
    }
    return key>0 && key<128?key:0;
}
unsigned physicalButtons(const XINPUT_GAMEPAD& g){
    constexpr WORD bits[]={0,1,8,2,4,XINPUT_GAMEPAD_Y,XINPUT_GAMEPAD_B,XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_X,
        XINPUT_GAMEPAD_LEFT_SHOULDER,0,XINPUT_GAMEPAD_RIGHT_SHOULDER,0,XINPUT_GAMEPAD_BACK,0,
        XINPUT_GAMEPAD_START,XINPUT_GAMEPAD_LEFT_THUMB,XINPUT_GAMEPAD_RIGHT_THUMB};
    unsigned buttons=0;
    for(unsigned i=1;i<18;++i)if(g.wButtons&bits[i])buttons|=1u<<i;
    if(g.bLeftTrigger>42)buttons|=1u<<10;
    if(g.bRightTrigger>42)buttons|=1u<<12;
    return buttons;
}
void padSample(const XINPUT_GAMEPAD& g,const unsigned* masks,TC4Input& out){
    out.connected=true;
    out.physical|=physicalButtons(g);
    unsigned used=0;
    for(unsigned i=0;i<6;++i){
        used|=masks[i];
        if(out.physical&masks[i])out.held|=1u<<(i==5?7:i);
    }
    if(out.x || out.y)return;
    const auto mag=[](double x,double y){return x*x+y*y;};
    const bool right=mag(g.sThumbRX,g.sThumbRY)>mag(g.sThumbLX,g.sThumbLY);
    out.x=(right?g.sThumbRX:g.sThumbLX)/32768.;
    out.y=-(right?g.sThumbRY:g.sThumbLY)/32768.;
    const unsigned d=out.physical & ~used & 30;
    if(d){
        out.x=(int(bool(d&4))-int(bool(d&16)))*.68;
        out.y=(int(bool(d&8))-int(bool(d&2)))*.68;
    }
}
void readActions(const int* keys,unsigned held,unsigned pressed,TC4Input& out){
    auto down=[](int key){return GetAsyncKeyState(key)<0;};
    // Fullscreen and screenshot are window shortcuts. Bit 4 belongs to pad pause.
    for(unsigned i : {0u,1u,2u,3u,7u}){
        const int binding=keys[i==7?6:i];
        if(binding<0 && binding>=-5){
            unsigned bit=1u<<(-1-binding);
            if(held&bit)out.held|=1u<<i;
            if(pressed&bit)out.pressed|=1u<<i;
        }else if(int key=virtualKey(binding);key && down(key))out.held|=1u<<i;
    }
}
}
namespace {
// SDL and XInput can enumerate the same physical pad at different indices.
// Use a single device list for both local seats, including Input Test.
static bool localPadPair(char mode,int testSeat){
    return (mode=='1' || mode=='2') && (testSeat>=0 || std::getenv("TC4_LINK_LOCAL"));
}
// Resolve the controller from the input layout, not the LAN role. The
// joining PC and the second player in a mouse/pad pair both use pad 0.
static bool sampleMotion(char mode,int index,int testSeat,int paused,bool focused,
                         XINPUT_GAMEPAD& gamepad,TC4Input& out){
    auto& h=motion::hub();
    auto& seat=h.seats[index];
    auto& v=seat.config.view;
    bool testing=paused==2;
    const int slot=mode=='2'?1:0;
    bool paired=testSeat>=0 || std::getenv("TC4_LINK_LOCAL");
    if(paired && testSeat<0 && seat.previous>=0 && seat.previous!=1 && !paused)
        h.seats[1-index].load(1-index); // local peer may have just calibrated
    bool need=localPadPair(mode,testSeat) || v.enabled || testing || (paired && h.seats[1-index].config.view.enabled);
    if(!need && !h.active)return false;
    if(!h.open())return false;
    Uint64 now=SDL_GetTicks();
    const int phase=!focused || paused==1 ? 0 : testing ? 2 : 1;
    const bool reset=seat.previous!=phase || seat.slot!=slot;
    if(reset){
        seat.previous=phase;
        seat.slot=slot;
        seat.center=false;
        if(seat.calibrating())v.status=GyroIdle;
        for(auto& other:h.seats)if(&other!=&seat && other.slot==slot)other.slot=-1;
    }
    h.pump(now);
    auto& d=h.pads[slot];
    if(reset || !phase || !need){d.dx=d.dy=0;d.last=0;}
    v.sensor=d.sensor && d.pad;
    if(seat.lastId!=d.id){
        v.status=seat.calibrating()?GyroLost:GyroIdle;
        v.calibrated=d.id && d.identity==seat.config.identity;
        seat.lastId=d.id;
        seat.buttons=0;seat.center=false;
        const char* name=d.pad?SDL_GetGamepadName(d.pad):nullptr;
        SDL_strlcpy(v.name,name?name:"",sizeof(v.name));
    }
    if(seat.calibrating() && (now-seat.lastSample>900 || now-seat.begin>6000))v.status=GyroLost;
    // A linked pair shares keyboard focus. Route the shortcut to its seat,
    // including when the other window is in the foreground.
    const bool key=testing && focused && (GetAsyncKeyState(VK_F5+index)&0x8000);
    const bool shortcut=key && !seat.keyDown;
    seat.keyDown=key;
    if(!need || !d.pad || !focused)return false;
    if(!d.sensor && !paired && !mode)return false;
    gamepad=motion::translate(d.pad);
    const auto held=physicalButtons(gamepad);
    const auto pressed=held&~seat.buttons;
    seat.buttons=held;
    if(testing && v.sensor && (shortcut || (!reset && (pressed&(1u<<16)))))seat.calibrate(now);
    out.motion=v.sensor && v.enabled;
    if(out.motion && phase && !seat.calibrating()){
        out.turnX=d.dx;out.turnY=d.dy;
        out.center=seat.center || (v.center && (pressed&(1u<<v.center)));
        seat.center=false;
    }
    d.dx=d.dy=0;
    return true;
}

struct PollHistory {
    unsigned previous=0;
    double x=.5,y=.5;
};
void sampleCabinet(void* handle,int raw,int paused,const int* keys,const unsigned* masks,
                   int sensitivity,TC4Input* result,char mode,int testSeat,bool opening){
    static Receiver receiver;
    static PollHistory history[3]; // gameplay and two independent test seats
    auto& state=history[testSeat+1];
    if(opening)state={};
    auto& [previous,x,y]=state;
    auto& out=*result;
    out={};
    const HWND hwnd=static_cast<HWND>(handle);
    gunPointer.update(hwnd, raw != 0 && !paused && testSeat < 0);
    if(!raw && receiver.enabled){
        receiver.enabled=false;
        if(receiver.window){
            RAWINPUTDEVICE rid{1,2,RIDEV_REMOVE,nullptr};
            RegisterRawInputDevices(&rid,1,sizeof(rid));
            RemoveWindowSubclass(receiver.window,Receiver::proc,42);
            receiver.window=nullptr;
        }
    }
    if(!raw && mode=='m'){previous=0;return;}
    bool focused=inSession();
    auto& link=session();
    XINPUT_GAMEPAD motionPad{};
    const int player=testSeat>=0?testSeat:int(link.role);
    bool fromSDL=!raw && mode!='K' && sampleMotion(mode,player,testSeat,paused,focused,motionPad,out);
    if(!raw && !mode && (!fromSDL || !out.motion)){previous=0;return;}
    if(raw){
        receiver.init(hwnd,raw,testSeat>=0);
        receiver.paused=paused==1 || (!paused && link.rx && link.rx->ready>=2);
        out.pointer=true;
        auto& bus=*receiver.bus;
        auto& seat=bus.seat[testSeat>=0?unsigned(testSeat):receiver.pair?link.role:0];
        if(bus.ready<0)out.setup=-1;
        else if(receiver.pair)out.setup=!bus.seat[0].paired?1:!bus.seat[1].paired?2:0;
        const auto pressed=InterlockedExchange(&seat.pressed,0);
        const auto dx=InterlockedExchange(&seat.dx,0),dy=InterlockedExchange(&seat.dy,0);
        if(!focused || !seat.paired || bus.ready!=1){
            if(!seat.paired)x=y=.5;
            InterlockedExchange(&seat.held,0);
            previous=0;
            return;
        }
        RECT r{};
        if(!GetClientRect(hwnd,&r) || r.right<1 || r.bottom<1)return;
        LONG ax=seat.x,ay=seat.y;
        if(seat.absolute && link.owners){
            static const auto axes=std::getenv("TC4_GUN_AXES");
            if(axes && *axes>='0' && *axes<='7'){
                const int flags=*axes-'0';
                if(flags&1)std::swap(ax,ay);
                if(flags&2)ax=65535-std::clamp<LONG>(ax,0,65535);
                if(flags&4)ay=65535-std::clamp<LONG>(ay,0,65535);
            }
        }
        if(raw==3 && seat.absolute){
            // Sinden normalizes each gun against its own white frame.
            x=std::clamp(double(ax)/65535.,0.,1.);
            y=std::clamp(double(ay)/65535.,0.,1.);
        }else if(int absolute=seat.absolute){
            auto axis=[&](LONG v,int origin,int size,int single){
                return (absolute==2?GetSystemMetrics(origin):0)+MulDiv(std::clamp<LONG>(v,0,65535),
                    GetSystemMetrics(absolute==2?size:single)-1,65535);
            };
            POINT pos{axis(ax,SM_XVIRTUALSCREEN,SM_CXVIRTUALSCREEN,SM_CXSCREEN),
                      axis(ay,SM_YVIRTUALSCREEN,SM_CYVIRTUALSCREEN,SM_CYSCREEN)};
            if(!ScreenToClient(hwnd,&pos))return;
            x=double(pos.x)/r.right;
            y=double(pos.y)/r.bottom;
        }else{
            x=std::clamp(x+double(dx)*sensitivity/(100.*r.right),0.,1.-1./r.right);
            y=std::clamp(y+double(dy)*sensitivity/(100.*r.bottom),0.,1.-1./r.bottom);
        }
        out.x=x;out.y=y;out.active=true;out.rawPressed=pressed;
        out.physical=seat.held;
        readActions(keys,out.physical,pressed,out);
    }else if(focused){
        if(mode=='k' || mode=='K'){
            // Direction bindings follow the seven action keys, in diagnostic order.
            auto down=[&](int direction){return GetAsyncKeyState(virtualKey(keys[7+direction]))<0;};
            const int left=down(0),up=down(1),bottom=down(2),right=down(3);
            out.x=(right-left)*.68;
            out.y=(bottom-up)*.68;
            out.physical|=unsigned(left | up<<1 | bottom<<2 | right<<3)<<18;
            readActions(keys,0,0,out);
            out.active=true;
        }
        XINPUT_STATE state{};
        // A missing SDL slot stays disconnected. Falling back per seat can
        // route one controller's pedal to both cabinets after a disconnect.
        const bool allowXInput=!localPadPair(mode,testSeat) || !motion::hub().active;
        if(mode!='K' && (fromSDL || (allowXInput && XInputGetState(mode=='2'?1:0,&state)==ERROR_SUCCESS))){
            padSample(fromSDL?motionPad:state.Gamepad,masks,out);
            out.active=true;
        }
    }
    out.pressed|=out.held&~previous;
    previous=out.held;
}
}
extern "C" __declspec(dllexport) void tc4poll(void* handle,int raw,int paused,const int* keys,const unsigned* masks,int sensitivity,TC4Input* result){
    const auto input=getenv("TC4_LINK_INPUT");
    const char mode=input?*input:0;
    sampleCabinet(handle,raw,paused,keys,masks,sensitivity,result,mode,-1,false);
}

// No Link mapping or environment changes. Both seats use the same local
// receiver, but consume independent motion, button edges and XInput slots.
extern "C" __declspec(dllexport) void tc4testpoll(void* handle,int layout,int seat,int opening,
        const int* keys,const unsigned* masks,int sensitivity,TC4Input* result){
    if(unsigned(seat)>1 || layout<1 || layout>6 || session().owners){*result={};return;}
    const char mode=layout==6?'K':layout==1?(seat?'k':'m'):(seat?'2':'1');
    sampleCabinet(handle,layout>=3 && layout<=5?layout-2:0,2,keys,masks,sensitivity,result,mode,seat,opening!=0);
}

// One loopback publisher for both local cabinets. The peer counter is
// independent of Raw Input registration and survives device re-pairing.
extern "C" __declspec(dllexport) unsigned tc4PeerTelemetry(unsigned sample){
    auto &link=session();
    if(!link.owners)return 0;
    auto* bus=reinterpret_cast<RawShared*>(const_cast<LONG*>(link.owners+2));
    if(link.role)InterlockedExchange(&bus->peerTelemetry,LONG(sample));
    return unsigned(InterlockedCompareExchange(&bus->peerTelemetry,0,0));
}

extern "C" __declspec(dllexport) unsigned tc4ShotEvent(bool fired){
    auto &link=session();
    if(!link.owners)return 0;
    auto* bus=reinterpret_cast<RawShared*>(const_cast<LONG*>(link.owners+2));
    if(link.role && fired)InterlockedIncrement(&bus->peerShots);
    return unsigned(InterlockedCompareExchange(&bus->peerShots,0,0));
}
