// Standalone test. Run in an empty scratch directory, never in the game folder.
// Include the implementation to exercise the exact upload, cache and dump paths.
#include "tc4_ui.cpp"
#include <cassert>
#include <iostream>

int main(){
    using namespace tc4ui;
    const auto folder=hudFolder();
    if(std::filesystem::exists(folder))return 2;
    ComPtr<ID3D11Device> device;
    assert(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,nullptr)));
    auto& sheet=sheets[0];
    const unsigned w=sheet.width,h=sheet.height,pitch=w*4+16;
    std::vector<unsigned char> original(w*h*4),padded(h*pitch,0xee);
    for(size_t i=0;i<original.size();++i)original[i]=(i*71+i/7)%256;
    original[3]=0;
    uint32_t hash=2166136261u;
    for(auto byte:original)hash=(hash^byte)*16777619u;
    sheet.hash=hash;
    memcpy(&sheet.sample,original.data()+4*(9*w+9),4);
    for(unsigned y=0;y<h;++y)memcpy(padded.data()+pitch*y,original.data()+4*w*y,w*4);
    auto upload=[&]{uploaded(&sheet,w,h,0,0,w,h,padded.data(),pitch);};
    auto path=folder/sheetPath(hash);
    auto dump=folder/"dumps"/path.filename();
    upload();
    prepare(device.Get());
    assert(!std::filesystem::exists(folder));
    dumpHud=true;
    prepare(device.Get());
    release();
    unsigned W=w,H=h;
    std::vector<unsigned char> pixels;
    assert(readPng(dump,W,H,pixels) && W==w && H==h && pixels==original);
    auto stamp=std::filesystem::last_write_time(dump);
    auto raw=path;
    raw.replace_extension(".rgba");
    std::vector<char> legacy(w*h*4*25,42);
    std::ofstream(raw,std::ios::binary).write(legacy.data(),legacy.size());
    auto check=[&](unsigned scale){
        enabled=true;
        prepare(device.Get());
        upload();
        prepare(device.Get());
        auto view=lookup(&sheet,device.Get(),true);
        assert(view && sheet.original==original);
        ComPtr<ID3D11Resource> res;
        view->GetResource(&res);
        D3D11_TEXTURE2D_DESC desc{};
        static_cast<ID3D11Texture2D*>(res.Get())->GetDesc(&desc);
        assert(desc.Width==w*scale && desc.Height==h*scale);
        release();
        assert(std::filesystem::last_write_time(dump)==stamp);
    };
    check(5);
    std::ofstream(path)<<"broken";
    check(5);
    std::filesystem::copy_file(dump,path,std::filesystem::copy_options::overwrite_existing);
    check(1);
    W=2;H=1;
    assert(!readPng(path,W,H,pixels));
    std::filesystem::remove(raw);
    std::filesystem::remove(path);
    check(5);
    // A P2 variant can match the dimensions and sample but differ elsewhere.
    enabled=false;
    dumpHud=false;
    dumpAllHud=true;
    original[0]^=1; padded[0]^=1;
    uint32_t variant=2166136261u;
    for(auto byte:original)variant=(variant^byte)*16777619u;
    assert(variant!=hash);
    auto name=extraPath(Sheet{variant,int(w),int(h)});
    auto extra=folder/"dumps"/name;
    upload();
    lookup(&sheet,device.Get(),false);
    release();
    assert(!std::filesystem::exists(extra));
    uploaded(&sheet,w,h,0,0,w-1,h,padded.data(),pitch);
    lookup(&sheet,device.Get(),true);
    release();
    assert(!std::filesystem::exists(extra));
    upload();
    lookup(&sheet,device.Get(),true);
    invalidate(&sheet);
    release();
    W=w; H=h;
    assert(readPng(extra,W,H,pixels) && pixels==original);
    const auto saved=std::filesystem::last_write_time(extra);
    std::filesystem::copy_file(extra,folder/name);
    dumpAllHud=false;
    enabled=true;
    prepare(device.Get());
    upload();
    assert(!lookup(&sheet,device.Get(),false));
    assert(lookup(&sheet,device.Get(),true));
    release();
    assert(std::filesystem::last_write_time(extra)==saved);
    std::cout<<"PASS: extra variant, draw filtering, flush and override\n";
    std::cout<<"PASS: original bytes, padded pitch, toggles, no overwrite, PNG priority, RGBA and generated fallbacks\n";
}
