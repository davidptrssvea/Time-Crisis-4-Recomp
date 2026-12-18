// Optional high resolution HUD. No changes to GS memory or game state.
#define NOMINMAX
#include "tc4_ui.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <list>
#include <future>
#include <chrono>
#include <memory>
#include <native/deps/kzgs-deps/deps/include/png.h>
#include <unordered_map>
#include <unordered_set>

namespace tc4ui {
using Microsoft::WRL::ComPtr;
struct Sheet {
    uint32_t hash;
    int width,height;
    uint32_t sample;
    ComPtr<ID3D11ShaderResourceView> view;
    bool reported=false;
    bool exported=false;
    // Keep one original per recognized hash for live HD and dump toggles.
    std::vector<unsigned char> original;
};
static Sheet sheets[]={
#include "tc4_ui_ids.inl"
};
// Both the upload callback and the resource binding run on the GS thread.
static std::unordered_map<const void*,Sheet*> bindings;

// Unknown uploads are only candidates. Confirm a fixed-UV draw before
// exporting or replacing one, and never apply the automatic HUD scaler.
using Id = uint64_t;
static Id sheetId(uint32_t hash,int w,int h) {
    return (Id(hash)<<32) | (Id(w)<<16) | Id(h);
}
static std::unordered_map<Id,Sheet> overrides;
static std::unordered_map<const void*,Sheet> candidates;
static std::unordered_set<Id> captured;
static std::vector<Sheet> queue;
static size_t stagedBytes=0;
static constexpr size_t stagingLimit=64*1024*1024;
static bool warned=false;
static void forgetCandidate(const void* key) {
    auto entry=candidates.find(key);
    if(entry!=candidates.end()){
        stagedBytes-=entry->second.original.size();
        candidates.erase(entry);
    }
}
// Subtitles are streamed as white glyphs in the alpha channel. Small
// indexed labels also vary by scene and language. Defer reconstruction
// until a fixed-UV draw actually uses the texture. Never replace a partial
// upload, frame buffer or a large photographic atlas.
struct Label {
    int w,h;
    std::vector<unsigned char> data;
    ComPtr<ID3D11ShaderResourceView> view;
    bool attempted=false;
};
static std::unordered_map<const void*,Label> labels;
static size_t budget=0;
// A streamed subtitle can come back under a different texture key on
// every field. Share only exact RGBA matches within one device lifetime.
static std::list<Label> recent;
static size_t recentBytes=0;
static unsigned cacheHits=0, cacheBuilds=0;
void invalidate(const void* key) {
    bindings.erase(key);
    if(!candidates.empty())forgetCandidate(key);
    auto it=labels.find(key);
    if(it!=labels.end()){
        budget-=size_t(it->second.w)*it->second.h*4*26;
        labels.erase(it);
    }
}
static void rememberLabel(const void* key,int w,int h,const unsigned char* pixels,int pitch){
    size_t cost=size_t(w)*h*4*26;
    if(budget+cost>96*1024*1024 || w<64 || h<16)return;
    // A small palette on a transparent ground, plus bright lettering.
    // Test sparsely first: most uploads are opaque world textures.
    int empty=0,ink=0;
    for(int y=0;y<h;y+=4)
        for(int x=0;x<w;x+=4){
            auto p=pixels+y*pitch+4*x;
            empty+=p[3]<=4;
            ink+=p[3]>=88 && p[0]>175 && p[1]>175 && p[2]>175;
        }
    if(empty<w*h/60 || ink<2)return;
    unsigned colors[32]={};int used=0;
    for(int y=0;y<h;++y)
        for(int x=0;x<w;++x){
            unsigned v;memcpy(&v,pixels+y*pitch+4*x,4);
            if((v>>24)>128)return;
            if((v>>24)==0)continue;
            v&=0xffffff;
            if(std::find(colors,colors+used,v)==colors+used){
                if(used==32)return;
                colors[used++]=v;
            }
        }
    auto& t=labels[key];t.w=w;t.h=h;t.data.resize(w*h*4);
    for(int y=0;y<h;y++)memcpy(t.data.data()+4*w*y,pixels+pitch*y,4*w);
    budget+=cost;
}
// Reconstruct from the player's current texture on the GS thread. No
// decoded pixels are written to the installation or to the shader cache.
static bool upscale(ID3D11Device* device,const std::vector<unsigned char>& data,
                    int w,int h,bool sharpenAlpha,ComPtr<ID3D11ShaderResourceView>& view){
    const int W=5*w,H=5*h;
    // Interpolate at pixel centres so that the original atlas UVs stay
    // valid. Clamp the cubic to its inner pair to avoid ringing in the
    // transparent gap between neighbouring letters.
    auto sample=[](float a,float b,float c,float d,float u){
        float v=b+.5f*u*(c-a+u*(2*a-5*b+4*c-d+u*(3*(b-c)+d-a)));
        return std::clamp(v,std::min(b,c),std::max(b,c));
    };
    std::vector<float> rows(W*h*4);
    for(int y=0;y<h;y++)for(int x=0;x<W;x++){
        int i=(x+3)/5-1;
        float u=((x+3)%5)*.2f;
        for(int k=0;k<4;k++){
            auto a=[&](int j){return float(data[4*(y*w+std::clamp(i+j,0,w-1))+k]);};
            rows[4*(y*W+x)+k]=sample(a(-1),a(0),a(1),a(2),u);
        }
    }
    std::vector<unsigned char> out(W*H*4);
    for(int y=0;y<H;y++){
        int i=(y+3)/5-1;
        float u=((y+3)%5)*.2f;
        for(int x=0;x<4*W;x++){
            auto a=[&](int j){return rows[4*W*std::clamp(i+j,0,h-1)+x];};
            float v=sample(a(-1),a(0),a(1),a(2),u);
            if((x&3)==3 && sharpenAlpha && w==512 && h==32)
                v=std::clamp(64.f+(v-64.f)*1.32f,0.f,128.f);
            out[4*W*y+x]=static_cast<unsigned char>(v+.5f);
        }
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=W;desc.Height=H;desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.Usage=D3D11_USAGE_IMMUTABLE;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{out.data(),UINT(W*4),0};
    ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&desc,&init,&texture)) &&
        SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,view.ReleaseAndGetAddressOf()));
}
static ID3D11ShaderResourceView* drawLabel(const void* key,ID3D11Device* device){
    auto it=labels.find(key);if(it==labels.end())return nullptr;
    auto& t=it->second;
    if(t.attempted)return t.view.Get();
    t.attempted=true;
    const int w=t.w,h=t.h,W=5*w,H=5*h;
    for(auto cached=recent.begin();cached!=recent.end();++cached){
        if(cached->w!=w || cached->h!=h || cached->data!=t.data)continue;
        t.view=cached->view;
        recent.splice(recent.begin(),recent,cached);
        t.data.clear();
        ++cacheHits;
        return t.view.Get();
    }
    if(upscale(device,t.data,w,h,true,t.view)){
        constexpr size_t cacheLimit=32u*1024*1024;
        const size_t cost=t.data.size()*26;
        while(!recent.empty() && (recentBytes+cost>cacheLimit || recent.size()>=64)){
            recentBytes-=recent.back().data.size()*26;
            recent.pop_back();
        }
        if(cost<=cacheLimit){
            recent.push_front({w,h,std::move(t.data),t.view,true});
            recentBytes+=cost;
        }
        ++cacheBuilds;
        static int reports=0;
        if(++reports<=32)fprintf(stderr,"[TC4 label] %dx%d -> %dx%d\n",w,h,W,H);
    }
    return t.view.Get();
}

void uploaded(const void* key,int w,int h,int x,int y,int right,int bottom,const void* src,int pitch) {
    invalidate(key);
    if(w<8 || h<8 || w>1024 || h>1024 || !src || pitch<w*4) return;
    if(x||y||right!=w||bottom!=h) return;
    const auto* pixels=static_cast<const unsigned char*>(src);
    const bool standardSize=w>=64 && h>=16 && w<=512 && h<=128;
    const bool discover=dumpAllHud.load(std::memory_order_relaxed);
    if(!standardSize && !discover && overrides.empty())return;
    uint32_t sample=0;
    if(standardSize)memcpy(&sample,pixels+pitch*9+4*9,4);
    for(auto& sheet:sheets) {
        if(w!=sheet.width || h!=sheet.height || sample!=sheet.sample) continue;
        uint32_t hash=2166136261u;
        for(int row=0; row<h; ++row)
            for(int j=0;j<w*4;++j) hash=(hash^pixels[row*pitch+j])*16777619u;
        for(auto& candidate:sheets) {
            if(hash==candidate.hash && w==candidate.width && h==candidate.height) {
                if(candidate.original.empty()){
                    candidate.original.resize(size_t(w)*h*4);
                    for(int row=0;row<h;++row)
                        memcpy(candidate.original.data()+row*w*4,pixels+row*pitch,4*w);
                }
                bindings[key]=&candidate;
                return;
            }
        }
        break;
    }
    if(discover || !overrides.empty()){
        uint32_t hash=2166136261u;
        for(int row=0;row<h;++row)
            for(int j=0;j<w*4;++j)hash=(hash^pixels[row*pitch+j])*16777619u;
        const auto id=sheetId(hash,w,h);
        auto replacement=overrides.find(id);
        if(replacement!=overrides.end())bindings[key]=&replacement->second;
        if(discover && !captured.contains(id)){
            const size_t bytes=size_t(w)*h*4;
            if(stagedBytes+bytes<=stagingLimit){
                auto& sheet=candidates[key];
                sheet.hash=hash; sheet.width=w; sheet.height=h;
                sheet.original.resize(bytes);
                for(int row=0;row<h;++row)
                    memcpy(sheet.original.data()+row*w*4,pixels+row*pitch,4*w);
                stagedBytes+=bytes;
            }else if(!warned){
                warned=true;
                fprintf(stderr,"[TC4 HUD] staging limit reached, skipping extra uploads\n");
            }
        }
    }
    if(standardSize)rememberLabel(key,w,h,pixels,pitch);
}
static std::filesystem::path hudFolder() {
    wchar_t file[MAX_PATH];
    const auto n=GetModuleFileNameW(nullptr,file,MAX_PATH);
    if(!n || n>=MAX_PATH) throw std::runtime_error("Cannot locate HUD folder");
    return std::filesystem::path(file).parent_path() / "system256" / "hd-ui";
}
static std::filesystem::path sheetPath(uint32_t hash) {
    char name[16];
    snprintf(name,sizeof(name),"%08x.png",hash);
    return name;
}

// Decode to straight RGBA8. Keep the original GS alpha bytes intact on a
// dump/load round trip, including transparent texels with nonzero RGB.
bool readPng(const std::filesystem::path& path, unsigned& w, unsigned& h,
             std::vector<unsigned char>& data) {
    std::unique_ptr<FILE,decltype(&fclose)> file(_wfopen(path.c_str(),L"rb"),fclose);
    if(!file) return false;
    struct Image : png_image {
        Image():png_image{} { version=PNG_IMAGE_VERSION; }
        ~Image(){png_image_free(this);}
    } image;
    if(!png_image_begin_read_from_stdio(&image,file.get()) ||
       !image.width || !image.height || image.width>4096 || image.height>4096 ||
       image.width*h!=image.height*w) {
        fprintf(stderr,"[TC4 HUD] invalid PNG or wrong aspect ratio: %ls\n",path.c_str());
        return false;
    }
    image.format=PNG_FORMAT_RGBA;
    data.resize(PNG_IMAGE_SIZE(image));
    if(!png_image_finish_read(&image,nullptr,data.data(),0,nullptr)){
        fprintf(stderr,"[TC4 HUD] PNG decode failed: %ls\n",path.c_str());
        return false;
    }
    w=image.width; h=image.height;
    return true;
}

static std::filesystem::path extraPath(const Sheet& sheet){
    char name[48];
    snprintf(name,sizeof(name),"%08x-%dx%d.png",sheet.hash,sheet.width,sheet.height);
    return name;
}
static bool load(Sheet& sheet,ID3D11Device* device,bool extra=false) {
    auto path=hudFolder()/(extra?extraPath(sheet):sheetPath(sheet.hash));
    UINT w=sheet.width,h=sheet.height;
    std::vector<unsigned char> data;
    if(!readPng(path,w,h,data)){
        if(extra)return false;
        w*=5; h*=5;
        std::ifstream input(path.replace_extension(".rgba"),std::ios::binary|std::ios::ate);
        if(!input || input.tellg()!=std::streamoff(w*h*4))return false;
        data.resize(w*h*4);
        if(!input.seekg(0).read(reinterpret_cast<char*>(data.data()),data.size()))return false;
    }
    D3D11_TEXTURE2D_DESC t{};
    t.Width=w;t.Height=h;t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;
    t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.Usage=D3D11_USAGE_IMMUTABLE;
    t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{data.data(),w*4,0};
    ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&t,&init,&texture)) &&
        SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,&sheet.view));
}
// One background batch at a time. Originals stay alive until release()
// joins the last batch. The render thread never waits for disk during play.
static std::future<void> writer;
static void exportSheet(const Sheet& sheet,bool extra=false) {
    auto dir=hudFolder()/"dumps";
    std::filesystem::create_directories(dir);
    auto path=dir/(extra?extraPath(sheet):sheetPath(sheet.hash));
    if(std::filesystem::exists(path))return;
    auto tmp=path;
    tmp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    png_image image{};
    image.version=PNG_IMAGE_VERSION;
    image.width=sheet.width; image.height=sheet.height;
    image.format=PNG_FORMAT_RGBA;
    FILE* file=_wfopen(tmp.c_str(),L"wbx");
    if(!file)throw std::runtime_error("Cannot open dump file");
    bool ok=png_image_write_to_stdio(&image,file,0,sheet.original.data(),0,nullptr)!=0;
    png_image_free(&image);
    ok=fclose(file)==0 && ok;
    // Two local players may encounter the same sheet simultaneously.
    if(ok && MoveFileW(tmp.c_str(),path.c_str()))return;
    DeleteFileW(tmp.c_str());
    if(!std::filesystem::exists(path))throw std::runtime_error("Cannot save dump file");
}
static void exportPending(){
    if(writer.valid() && writer.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
    std::vector<Sheet*> pending;
    for(auto& sheet:sheets)
        if(!sheet.exported && !sheet.original.empty())pending.push_back(&sheet);
    if(pending.empty() && queue.empty())return;
    for(const auto& sheet:queue)stagedBytes-=sheet.original.size();
    try {
        writer=std::async(std::launch::async,[pending,extra=std::move(queue)]{
            for(const auto& sheet:extra){
                try { exportSheet(sheet,true); }
                catch(const std::exception& e){fprintf(stderr,"[TC4 HUD] %08x: %s\n",sheet.hash,e.what());}
            }
            for(auto* sheet:pending){
                try { exportSheet(*sheet); }
                catch(const std::exception& e){fprintf(stderr,"[TC4 HUD] %08x: %s\n",sheet->hash,e.what());}
            }
        });
        for(auto* sheet:pending)sheet->exported=true;
    } catch(const std::exception& e){
        fprintf(stderr,"[TC4 HUD] %s\n",e.what());
        dumpHud.store(false);
        dumpAllHud.store(false);
    }
}
// Read the pack during startup or the paused frame on a live change.
// Never perform file I/O in the GS draw callback.
static bool prepared=false;
void prepare(ID3D11Device* device) {
    if(dumpHud.load(std::memory_order_relaxed) || dumpAllHud.load(std::memory_order_relaxed) || !queue.empty())exportPending();
    if(prepared || !enabled.load(std::memory_order_relaxed)) return;
    prepared=true;
    try {
        const auto folder=hudFolder();
        if(std::filesystem::exists(folder)){
            for(const auto& file:std::filesystem::directory_iterator(folder)){
                const auto name=file.path().filename().wstring();
                Sheet sheet{};
                if(swscanf_s(name.c_str(),L"%8x-%4dx%4d",&sheet.hash,&sheet.width,&sheet.height)!=3 ||
                   sheet.width<8 || sheet.height<8 || sheet.width>1024 || sheet.height>1024 ||
                   extraPath(sheet)!=file.path().filename() || !file.is_regular_file())continue;
                if(load(sheet,device,true))
                    overrides.emplace(sheetId(sheet.hash,sheet.width,sheet.height),std::move(sheet));
            }
        }
    } catch(const std::exception& e){fprintf(stderr,"[TC4 HUD] overrides: %s\n",e.what());}
    unsigned count=0;
    for(auto& sheet:sheets) {
        try {
            if(load(sheet,device)){
                ++count;
            }
        } catch(const std::exception&) {
            sheet.view.Reset();
        }
    }
    fprintf(stderr,"[TC4 HUD] prepared %u/%zu sheets before draw\n",count,std::size(sheets));
}
ID3D11ShaderResourceView* lookup(const void* key,ID3D11Device* device,bool fixedUV) {
    if(!fixedUV)return nullptr;
    if(!candidates.empty() && dumpAllHud.load(std::memory_order_relaxed)){
        auto entry=candidates.find(key);
        if(entry!=candidates.end()){
            auto& sheet=entry->second;
            if(captured.insert(sheetId(sheet.hash,sheet.width,sheet.height)).second){
                queue.push_back(std::move(sheet));
                candidates.erase(entry);
            }else forgetCandidate(key);
        }
    }
    if(!prepared || !enabled.load(std::memory_order_relaxed)) return nullptr;
    auto it=bindings.find(key);
    if(it==bindings.end())return drawLabel(key,device);
    auto& sheet=*it->second;
    if(!sheet.reported) {
        sheet.reported=true;
        const bool local=sheet.view.Get()!=nullptr;
        if(!local && !sheet.original.empty()){
            try { upscale(device,sheet.original,sheet.width,sheet.height,false,sheet.view); }
            catch(const std::exception&) { sheet.view.Reset(); }
        }
        fprintf(stderr,"[TC4 UI] %08x %s\n",sheet.hash,
            local?"local override":sheet.view?"generated locally":"original fallback");
    }
    return sheet.view.Get();
}
void release(){
    if(writer.valid())writer.get();
    if(!queue.empty() || dumpHud.load() || dumpAllHud.load()){
        exportPending();
        if(writer.valid())writer.get();
    }
    candidates.clear(); captured.clear(); overrides.clear(); queue.clear();
    stagedBytes=0; warned=false;
    prepared=false;
    bindings.clear();labels.clear();budget=0;
    recent.clear();recentBytes=0;
    if(cacheBuilds)fprintf(stderr,"[TC4 label cache] builds=%u reused=%u\n",cacheBuilds,cacheHits);
    cacheHits=cacheBuilds=0;
    for(auto& s:sheets){s.view.Reset();s.reported=false;s.exported=false;s.original.clear();}
}
}
