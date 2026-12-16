#pragma once
#include "tc4_wide.h"
#include "tc4_ui.h"
#include <filesystem>
#include <wrl/client.h>
namespace tc4solo {
using Microsoft::WRL::ComPtr;
static ComPtr<ID3D11ShaderResourceView> portrait;
static bool binding=false;

// The source is straight RGBA. Retain the game's native normal and selected
// UV regions and PS2 alpha range so both states use the same new portrait.
static bool prepare(ID3D11Device* device) {
    wchar_t file[MAX_PATH];
    const auto len=GetModuleFileNameW(nullptr,file,MAX_PATH);
    if(!len || len>=MAX_PATH)return false;
    auto base=std::filesystem::path(file).parent_path()/"system256";
    constexpr int k=4, atlas=512*k, w=200*k, h=296*k;
    unsigned side=1254, height=side;
    std::vector<unsigned char> source;
    if(!tc4ui::readPng(base/"hd-ui"/"solo.png",side,height,source)){
        auto path=base/"hd-ui"/"solo.rgba";
        if(!std::filesystem::exists(path))path=base/"arcade-safe-r12"/"solo.rgba";
        std::ifstream input(path,std::ios::binary|std::ios::ate);
        if(!input || input.tellg()!=std::streamoff(side*side*4))return false;
        source.resize(side*side*4);
        if(!input.seekg(0).read(reinterpret_cast<char*>(source.data()),source.size()))return false;
    }
    std::vector<unsigned char> pixels(atlas*atlas*4);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        float u=(x+.5f)/w, v=(y+.5f)/h;
        // The PS2 has non-square pixels. Sample the centre of the square
        // bust so the on-screen head stays round at the new panel width.
        int sx=int((.5f+(u-.5f)*.7883f)*side);
        int sy=int(v*side);
        const auto* p=&source[4*(sy*side+sx)];
        auto* out=&pixels[4*((24*k+y)*atlas+x)];
        float edge=std::clamp((1.f-u)/.21f,0.f,1.f)*std::clamp((1.f-v)/.18f,0.f,1.f);
        out[0]=p[0];out[1]=p[1];out[2]=p[2];out[3]=static_cast<unsigned char>(.5f+p[3]*edge*(128.f/255.f));
        auto* lit=out+4*w;
        lit[0]=static_cast<unsigned char>(p[0]*.43f+145);
        lit[1]=static_cast<unsigned char>(p[1]*.43f+42);
        lit[2]=static_cast<unsigned char>(p[2]*.43f+15);
        lit[3]=out[3];
    }
    D3D11_TEXTURE2D_DESC t{};
    t.Width=t.Height=atlas;t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;
    t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.Usage=D3D11_USAGE_IMMUTABLE;
    t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{pixels.data(),atlas*4,0};
    ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&t,&init,&texture)) &&
        SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,portrait.ReleaseAndGetAddressOf()));
}
static bool attempted=false;
static void prepareIfEnabled(ID3D11Device* device) {
    const bool enabled=tc4ui::enabled.load(std::memory_order_relaxed);
    if(enabled && !attempted){
        attempted=true;
        try { prepare(device); } catch(const std::exception&) { portrait.Reset(); }
    }
    tc4wide::hasSolo.store(enabled && portrait.Get()!=nullptr);
}
static void open(ID3D11Device* device) {
    portrait.Reset();
    attempted=false;
    prepareIfEnabled(device);
}
static void close() {
    tc4wide::hasSolo.store(false);
    portrait.Reset();
}
}
