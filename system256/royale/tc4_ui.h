#pragma once
#include <atomic>
#include <filesystem>
#include <vector>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
namespace tc4ui {
    inline std::atomic<bool> enabled{false};
    inline std::atomic<bool> dumpHud{false};
    inline std::atomic<bool> dumpAllHud{false};
    bool readPng(const std::filesystem::path&, unsigned& width, unsigned& height, std::vector<unsigned char>& pixels);
    void invalidate(const void* key);
    void uploaded(const void* key,int w,int h,int x,int y,int right,int bottom,const void* src,int pitch);
    ID3D11ShaderResourceView* lookup(const void* key,ID3D11Device* device,bool fixedUV);
    void prepare(ID3D11Device* device);
    void release();
}