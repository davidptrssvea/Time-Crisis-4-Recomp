// Local overrides are per binding group. Do not copy display/audio settings,
// controller selection, or the cabinet identity across windows or into LAN.
#include <charconv>
#include <tuple>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <chrono>
#include <algorithm>

namespace tc4bindings {
using Values = std::map<std::string,int>;
inline Values read(const std::filesystem::path& path) {
    Values values;
    std::ifstream in(path);
    for (std::string line; std::getline(in,line);) {
        if (line.starts_with("\xef\xbb\xbf")) line.erase(0,3);
        auto sep=line.find('=');
        if (sep==std::string::npos) continue;
        int n=0;
        auto end=line.data()+line.size();
        auto result=std::from_chars(line.data()+sep+1,end,n);
        if(result.ec==std::errc{} && result.ptr==end) values[line.substr(0,sep)]=n;
    }
    return values;
}
template<class Keys>
void loadGroup(const Values& v,const std::string& prefix,Keys& keys,bool pad=false,bool keyboard=false) {
    auto next=keys;
    for(size_t i=0;i<next.size();++i) {
        auto it=v.find(prefix+(pad?vpn3::padBindings[i].id+3:vpn3::controlBindings[i].id));
        if(it!=v.end()) next[i]=it->second;
        int key=next[i];
        if(pad) {
            if(key<0 || key>=vpn3::padButtonCount || key==14) return;
            if(!key) continue;
        } else if(!key && (i==vpn3::NextWeapon || (!keyboard && i>=vpn3::AimLeft))) continue;
        else if(!vpn3::validBinding(key) || (keyboard && key<0)) return;
        if(std::find(next.begin(),next.begin()+i,key)!=next.begin()+i) return;
    }
    keys=next;
}
inline void refresh(KzgsPauseSettings& s) {
    if(!s.localProfiles) return;
    auto values=read(std::getenv("TC4_LOCAL_BINDINGS"));
    for (int seat=0; seat<2; ++seat) {
        auto speed=values.find(seat ? "p2.sensitivity" : "p1.sensitivity");
        if(speed!=values.end())s.sensitivity[seat]=std::clamp(speed->second,10,300);
        auto it=values.find(seat ? "p2.sight" : "p1.sight");
        if(it!=values.end() && unsigned(it->second)<vpn3::sights.size())
            (seat==int(s.secondCabinet) ? s.sight : s.p2Sight)=it->second;
    }
    loadGroup(values,"p1.mouse.",s.keysFor(false,false));
    loadGroup(values,"p2.mouse.",s.keysFor(true,false));
    loadGroup(values,"p1.keyboard.",s.keysFor(false,true),false,true);
    loadGroup(values,"p2.keyboard.",s.keysFor(true,true),false,true);
    loadGroup(values,"p1.pad.",s.p1Buttons,true);
    loadGroup(values,"p2.pad.",s.p2Buttons,true);
}
inline void init(KzgsPauseSettings& s) {
    const char* file=std::getenv("TC4_LOCAL_BINDINGS");
    if(!file || !*file || (std::getenv("TC4_LINK_ID") && !std::getenv("TC4_LINK_LOCAL"))) return;
    s.localProfiles=true;
    const auto base=std::filesystem::path(file).parent_path();
    const auto other=base/(s.secondCabinet?"link-local-1":"link-local-2")/"tc4-settings.ini";
    auto values=read(other);
    if(s.secondCabinet && values.empty()) values=read(base/"local-play"/"tc4-settings.ini");
    if(!s.secondCabinet) {
        // Match the launcher's migration of the old shared coin/start keys.
        if(!values.contains("keys_start")) {
            for(auto [name,oldKey,newKey]: {std::tuple{"coin",53,54},std::tuple{"start",257,50}}) {
                if(values.contains(name) && values[name]!=oldKey) continue;
                bool taken=false;
                for(auto& action:vpn3::controlBindings)
                    if(values.contains(action.id) && values[action.id]==newKey) taken=true;
                if(!taken) values[name]=newKey;
            }
        }
        loadGroup(values,"keys_",s.peerKeyboard,false,true);
        loadGroup(values,"p2_",s.p2Buttons,true);
    } else {
        s.peerKeyboard=KzgsPauseSettings::firstKeyboard;
        loadGroup(values,"p1_",s.p1Buttons,true);
    }
    loadGroup(values,"",s.peerPointer);
    refresh(s);
}
inline bool save(KzgsPauseSettings& current, KzgsPauseSettings& saved) {
    if(!current.localProfiles) return true;
    const std::filesystem::path file(std::getenv("TC4_LOCAL_BINDINGS"));
    Values values;
    bool changed=false;
    auto group=[&](const std::string& prefix,const auto& now,const auto& old,bool pad=false) {
        if(now==old) return;
        if(!changed) values=read(file);
        changed=true;
        for(size_t i=0;i<now.size();++i)
            values[prefix+(pad?vpn3::padBindings[i].id+3:vpn3::controlBindings[i].id)]=now[i];
    };
    group("p1.mouse.",current.keysFor(false,false),saved.keysFor(false,false));
    group("p2.mouse.",current.keysFor(true,false),saved.keysFor(true,false));
    group("p1.keyboard.",current.keysFor(false,true),saved.keysFor(false,true));
    group("p2.keyboard.",current.keysFor(true,true),saved.keysFor(true,true));
    group("p1.pad.",current.p1Buttons,saved.p1Buttons,true);
    group("p2.pad.",current.p2Buttons,saved.p2Buttons,true);
    for (int seat=0; seat<2; ++seat) {
        if(current.sensitivity[seat]!=saved.sensitivity[seat]){
            if(!changed)values=read(file);
            changed=true;
            values[seat ? "p2.sensitivity" : "p1.sensitivity"]=current.sensitivity[seat];
        }
        const bool currentSeat = seat==int(current.secondCabinet);
        const int style = currentSeat ? current.sight : current.p2Sight;
        if(style == (currentSeat ? saved.sight : saved.p2Sight))continue;
        if(!changed)values=read(file);
        changed=true;
        values[seat ? "p2.sight" : "p1.sight"]=style;
    }
    if(!changed) return true;
    auto tmp=file;
    tmp+="."+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".tmp";
    std::ofstream out(tmp);
    for(auto& [key,value]:values) out<<key<<'='<<value<<'\n';
    out.close();
    std::error_code ec;
    if(out) std::filesystem::rename(tmp,file,ec);
    if(!out || ec) {
        std::filesystem::remove(tmp,ec);
        std::fprintf(stderr,"[TC4] Could not save local controls\n");
        return false;
    }
    saved=current;
    return true;
}
}

namespace tc4bindings {
// In Link each cabinet stores its own sight as the primary one.
// Read P2's visual calibration once per test without touching the Solo profile.
struct TestSight {
    int style=vpn3::RedSquareSight,size=100,thickness=100,dx=0,dy=0;
    void load(const KzgsPauseSettings& s){
        style=s.p2Sight; size=s.sightSize[1]; thickness=s.sightThickness[1];
        if(!s.localProfiles)return;
        auto path=std::filesystem::path(std::getenv("TC4_LOCAL_BINDINGS")).parent_path()/"link-local-2"/"tc4-settings.ini";
        auto values=read(path);
        auto get=[&](const char* key,int fallback,int lo,int hi){
            auto it=values.find(key);
            return it==values.end()?fallback:std::clamp(it->second,lo,hi);
        };
        size=get("sight_size",size,50,vpn3::maxSightSize);
        thickness=get("sight_thickness",thickness,50,vpn3::maxSightThickness);
        dx=get("mouse_aim_offset_x",0,-vpn3::maxMouseAimOffset,vpn3::maxMouseAimOffset);
        dy=get("mouse_aim_offset_y",0,-vpn3::maxMouseAimOffset,vpn3::maxMouseAimOffset);
        if(read(std::getenv("TC4_LOCAL_BINDINGS")).contains("p2.sight")) return;
        std::ifstream input(path);
        for(std::string line;std::getline(input,line);)
            if(line.starts_with("sight="))
                for(int i=0;i<int(vpn3::sights.size());++i)
                    if(vpn3::sights[i]==std::string_view(line).substr(6))style=i;
    }
};
}
