// SPDX-License-Identifier: GPL-3.0-or-later
#define NOMINMAX
#include "tc4_emission.h"
#include <cstdio>
#include "tc4_royale.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr,const char* why){if(FAILED(hr))throw std::runtime_error(why);}
const char* source=R"HLSL(
Texture2D inputImage:register(t0);SamplerState linearClamp:register(s0);
cbuffer EmissionSettings:register(b0){float4 size;float4 filter;float4 src;}
struct V{float4 pos:SV_POSITION;float2 uv:TEXCOORD;};
V vs(uint id:SV_VertexID){V v;v.uv=float2((id<<1)&2,id&2);v.pos=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
float4 horizontal(V i):SV_TARGET{
    // Decode BEFORE reconstruction. Half-texel centers match the source raster.
    float x=i.uv.x*640-.5;int base=(int)floor(x),row=clamp((int)(i.uv.y*448),0,447);
    float3 light=0;float total=0;
    [unroll]for(int k=-1;k<=2;k++){
        // Analogue horizontal bandwidth and projection optics.
        float d=x-(base+k),w=exp2(-4.99*d*d);
        float2 p=(float2(clamp(base+k,0,639),row)+.5)/float2(640,448);
        float3 c=inputImage.SampleLevel(linearClamp,lerp(src.xy,src.zw,p),0).rgb;
        light+=pow(max(c,0),2.35)*w;total+=w;
    }
    return float4(light/total,1);
}
float integratedPulse(float x,float footprint,float duty){
    float a=x-footprint*.5,b=x+footprint*.5;
    float ia=floor(a)*duty+min(frac(a),duty);
    float ib=floor(b)*duty+min(frac(b),duty);
    return saturate((ib-ia)/max(footprint,1e-5));
}
// Cabinet profiles sample the full-resolution image continuously. Beam and
// mask pitch affect only the light pattern, never the source coordinates.
float3 cabinetLight(float2 uv, float2 lo, float2 hi) {
    float3 c=inputImage.SampleLevel(linearClamp,clamp(uv,lo,hi),0).rgb;
    return c*c;
}
float4 cabinet(V i):SV_TARGET {
    bool dx=size.z>5.5;
    float2 g=i.uv*2-1;
    float2 warp=dx ? float2(0,0) : float2(.006,.009);
    float2 uv=.5+.5*g*(1+warp*g.yx*g.yx);
    float falloff=saturate(dot(g,g)*.5);
    float2 span=src.zw-src.xy;
    float2 center=src.xy+uv*span;
    float2 pixel=span/size.xy;
    uint tw,th;
    inputImage.GetDimensions(tw,th);
    float2 halfTexel=.5/float2(tw,th);
    float2 lo=min(src.xy,src.zw)+halfTexel, hi=max(src.xy,src.zw)-halfTexel;
    float3 direct=cabinetLight(center,lo,hi);
    if(dx) {
        // Slight projection misalignment at the perimeter in output pixels.
        float2 offset=float2(.34,.20)*pixel*g*falloff;
        direct.r=cabinetLight(center+offset,lo,hi).r;
        direct.b=cabinetLight(center-offset,lo,hi).b;
    }
    float2 x=float2(pixel.x,0), y=float2(0,pixel.y);
    float3 nearLight=.25*(cabinetLight(center+x,lo,hi)+cabinetLight(center-x,lo,hi)
                        +cabinetLight(center+y,lo,hi)+cabinetLight(center-y,lo,hi));
    float2 a=1.75*(x+y), b=1.75*(x-y);
    float3 scatter=.25*(cabinetLight(center+a,lo,hi)+cabinetLight(center-a,lo,hi)
                      +cabinetLight(center+b,lo,hi)+cabinetLight(center-b,lo,hi));
    float3 light=lerp(direct,nearLight,dx ? .19 : .075);
    light=lerp(light,scatter,dx ? .065 : .023);
    float level=sqrt(saturate(dot(light,float3(.2126,.7152,.0722))));
    // 448 active lines, with a smooth fade as pitch approaches Nyquist.
    float phase=uv.y*448;
    float coverage=1-smoothstep(.22,.50,fwidth(phase));
    float beam=(dx ? .045 : .205)*(1-.55*level);
    light*=1-beam*coverage*cos(6.2831853*phase);
    if(!dx) {
        float row=uv.y*224;
        float fw=fwidth(uv.x)*512;
        float slot=integratedPulse(row,fwidth(row),.86);
        float t=uv.x*512+.5*fmod(floor(row),2);
        float3 rgb=float3(integratedPulse(t,fw,.26),integratedPulse(t-1./3.,fw,.26),
                          integratedPulse(t-2./3.,fw,.26));
        float3 mask=(.5+1.5*rgb*slot)/(.5+1.5*.26*.86);
        float strength=.24*(1-.4*level)*(1-smoothstep(.22,.48,fw));
        light*=lerp(1,mask,strength);
    }
    light*=1-(dx ? .165 : .06655)*falloff;
    light=(dx ? .97 : 1.05)*light/(1+(dx ? .21 : .25)*light);
    float2 edge=saturate(min(uv,1-uv)/max(fwidth(uv),1e-6)+.5);
    return float4(sqrt(saturate(light))*edge.x*edge.y,1);
}

float4 phosphor(V i):SV_TARGET{
    float y=i.uv.y*448-.5;int base=(int)floor(y);
    float3 light=0;
    [unroll]for(int k=-1;k<=2;k++){
        int row=base+k;
        float3 c=inputImage.SampleLevel(linearClamp,float2(i.uv.x,(clamp(row,0,447)+.5)/448),0).rgb;
        if(row<0||row>=448)c=0;
        // The game supplies the active 448 rows of its reconstructed
        // interlaced picture. Blend adjacent fields spatially, never strobe.
        float3 level=pow(saturate(c),1./3.);
        float3 sigma=.18+.16*level;
        // Pixel-footprint variance limits scanline aliasing at smaller sizes.
        sigma=sqrt(sigma*sigma+(448/size.y)*(448/size.y)/12);
        float3 d=abs(y-row)/sigma;
        float3 gaussian=exp2(-.72134752*d*d)/(2.50662827*sigma);
        float3 plateau=exp2(-.72134752*d*d*d*d)/(2.15580055*sigma);
        light+=c*lerp(gaussian,plateau,.30*saturate(c));
    }
    // Fixed triad count on the PHOSPHOR surface, never in desktop coordinates.
    // Analytic box coverage plus generated mipmaps suppress subpixel moire.
    float row=i.uv.y*224,stagger=fmod(floor(row),2)*.5;
    float x=i.uv.x*512+stagger,fw=512/size.x;
    float3 stripes=float3(integratedPulse(x,fw,.26),integratedPulse(x-1./3.,fw,.26),integratedPulse(x-2./3.,fw,.26));
    float slots=integratedPulse(row,224/size.y,.86);
    float3 mask=(.50+1.50*stripes*slots)/(.50+1.50*.26*.86);
    // Bright phosphors spread: reduce deep mask gaps before the bloom passes.
    float strength=1-.40*saturate(max(light.r,max(light.g,light.b)));
    return float4(light*lerp(1,mask,strength),1);
}
float4 blur(V i):SV_TARGET{
    float2 step=filter.xy;
    float3 c=inputImage.SampleLevel(linearClamp,i.uv,0).rgb*.227027027;
    c+=(inputImage.SampleLevel(linearClamp,i.uv+step*1.384615385,0).rgb+inputImage.SampleLevel(linearClamp,i.uv-step*1.384615385,0).rgb)*.316216216;
    c+=(inputImage.SampleLevel(linearClamp,i.uv+step*3.230769231,0).rgb+inputImage.SampleLevel(linearClamp,i.uv-step*3.230769231,0).rgb)*.070270270;
    return float4(c,1);
}
Texture2D crtBloom:register(t1);
Texture2D crtDiffuse:register(t2);
float4 combine(V i):SV_TARGET {
    float2 g=i.uv*2-1;
    // Identical to the TC4 cursor mapping, evaluated only here.
    float2 uv=.5+.5*g*(1+float2(.016,.024)*g.yx*g.yx);
    float falloff=saturate(dot(g,g)*.5);
    float3 direct=inputImage.Sample(linearClamp,uv).rgb;
    float3 light=.84*direct+.12*crtBloom.Sample(linearClamp,uv).rgb
                +.04*crtDiffuse.Sample(linearClamp,uv).rgb;
    light*=1-.06655*falloff;
    light=1.05*light/(1+.25*light);
    float2 edge=saturate(min(uv,1-uv)/max(fwidth(uv),1e-6)+.5);
    return float4(pow(saturate(light),1/2.2)*edge.x*edge.y,1);
}
)HLSL";
struct Layer {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT w=0,h=0;bool mips=false;
    void create(ID3D11Device* device,UINT width,UINT height,bool mip=false){
        w=width;h=height;mips=mip;target.Reset();view.Reset();texture.Reset();
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=mip?0:1;d.ArraySize=1;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=mip?D3D11_RESOURCE_MISC_GENERATE_MIPS:0;
        check(device->CreateTexture2D(&d,nullptr,&texture),"Create CRT light texture");
        D3D11_RENDER_TARGET_VIEW_DESC rt{};rt.Format=d.Format;rt.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
        check(device->CreateRenderTargetView(texture.Get(),&rt,&target),"Create CRT light target");
        check(device->CreateShaderResourceView(texture.Get(),nullptr,&view),"Create CRT light view");
    }
};
}
struct CrtEmission::Impl {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> horizontal,phosphor,blur,cabinet;
    ComPtr<ID3D11Buffer> constants;ComPtr<ID3D11RasterizerState> raster;
    float rect[4]{};
    ComPtr<ID3D11PixelShader> composite;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11DeviceContext> deferred;
    Layer linear,screen,bloomX,bloomY,diffuseX,diffuseY;
    void pass(ID3D11DeviceContext* ctx,Layer& out,ID3D11ShaderResourceView* input,ID3D11PixelShader* pixel,float dx=0,float dy=0){
        ID3D11ShaderResourceView* nulls[9]={};ctx->PSSetShaderResources(0,9,nulls);
        ctx->OMSetRenderTargets(1,out.target.GetAddressOf(),nullptr);
        D3D11_VIEWPORT vp{0,0,(float)out.w,(float)out.h,0,1};ctx->RSSetViewports(1,&vp);
        float settings[12]={(float)out.w,(float)out.h,4,0,dx,dy,0,0,rect[0],rect[1],rect[2],rect[3]};ctx->UpdateSubresource(constants.Get(),0,nullptr,settings,0,0);
        ctx->PSSetShader(pixel,nullptr,0);ctx->PSSetShaderResources(0,1,&input);ctx->Draw(3,0);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);ctx->PSSetShaderResources(0,1,nulls);
        if(out.mips)ctx->GenerateMips(out.view.Get());
    }
};
CrtEmission::CrtEmission():impl(new Impl){}CrtEmission::~CrtEmission()=default;
void CrtEmission::open(ID3D11Device* device){
    auto& p=*impl;p.device=device;
    auto compile=[&](const char* entry,const char* model){ComPtr<ID3DBlob> code,errors;
        auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,entry,model,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
        if(FAILED(hr))throw std::runtime_error(errors?(char*)errors->GetBufferPointer():"CRT emission shader compilation failed");return code;};
    auto v=compile("vs","vs_4_0");check(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&p.vertex),"Create CRT light vertex shader");
    for(auto entry:{std::pair<const char*,ComPtr<ID3D11PixelShader>*>{"horizontal",&p.horizontal},{"phosphor",&p.phosphor},{"blur",&p.blur},{"cabinet",&p.cabinet}}){
        auto code=compile(entry.first,"ps_4_0");check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,entry.second->GetAddressOf()),"Create CRT light shader");
    }
    D3D11_BUFFER_DESC cb{};cb.ByteWidth=48;cb.Usage=D3D11_USAGE_DEFAULT;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&cb,nullptr,&p.constants),"Create CRT light constants");
    D3D11_RASTERIZER_DESC rs{};rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_NONE;rs.DepthClipEnable=TRUE;check(device->CreateRasterizerState(&rs,&p.raster),"Create CRT light rasterizer");
    auto finalCode=compile("combine","ps_4_0");
    check(device->CreatePixelShader(finalCode->GetBufferPointer(),finalCode->GetBufferSize(),nullptr,&p.composite),"CRT composite");
    D3D11_SAMPLER_DESC sm{};
    sm.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sm.MaxLOD=D3D11_FLOAT32_MAX; sm.ComparisonFunc=D3D11_COMPARISON_NEVER;
    check(device->CreateSamplerState(&sm,&p.sampler),"CRT filter");
    check(device->CreateDeferredContext(0,&p.deferred),"CRT deferred context");
}
void CrtEmission::resize(float tubeWidth){
    auto& p=*impl;UINT w=640*std::clamp((int)std::ceil(tubeWidth/640),2,4),h=w*448/640;
    if(p.screen.w==w)return;
    if(!p.linear.texture){
        p.linear.create(p.device.Get(),1280,448);
        p.diffuseX.create(p.device.Get(),640,448);
        p.diffuseY.create(p.device.Get(),640,448);
    }
    p.screen.create(p.device.Get(),w,h,true);p.bloomX.create(p.device.Get(),w/2,h/2);p.bloomY.create(p.device.Get(),w/2,h/2,true);
}
void CrtEmission::draw(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* game){
    auto& p=*impl;
    p.pass(ctx,p.linear,game,p.horizontal.Get());
    p.pass(ctx,p.screen,p.linear.view.Get(),p.phosphor.Get());
    p.pass(ctx,p.bloomX,p.screen.view.Get(),p.blur.Get(),2.f/p.screen.w,0);
    p.pass(ctx,p.bloomY,p.bloomX.view.Get(),p.blur.Get(),0,1.f/p.bloomX.h);
    p.pass(ctx,p.diffuseX,p.linear.view.Get(),p.blur.Get(),1.f/640,0);
    p.pass(ctx,p.diffuseY,p.diffuseX.view.Get(),p.blur.Get(),0,1.f/448);
}
ID3D11ShaderResourceView* CrtEmission::emission()const{return impl->screen.view.Get();}
ID3D11ShaderResourceView* CrtEmission::bloom()const{return impl->bloomY.view.Get();}
ID3D11ShaderResourceView* CrtEmission::diffusion()const{return impl->diffuseY.view.Get();}

// Record in isolation and restore the shared renderer state after presentation.
void CrtEmission::present(ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *game,
                          ID3D11RenderTargetView *target, const float *sourceUV, const float *destination, int profile)
{
    auto &p = *impl;
    const float w = destination[2]-destination[0], h = destination[3]-destination[1];
    if (w <= 0 || h <= 0) return;
    auto *cmd = p.deferred.Get();
    cmd->RSSetState(p.raster.Get());cmd->OMSetBlendState(nullptr,nullptr,0xffffffff);cmd->OMSetDepthStencilState(nullptr,0);
    cmd->IASetInputLayout(nullptr);cmd->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->VSSetShader(p.vertex.Get(),nullptr,0);cmd->PSSetConstantBuffers(0,1,p.constants.GetAddressOf());cmd->PSSetSamplers(0,1,p.sampler.GetAddressOf());
    if (profile == 4) {
        resize(w);
        std::copy_n(sourceUV, 4, p.rect);
        draw(cmd, game);
        ID3D11ShaderResourceView *views[]{emission(),bloom(),diffusion()};
        cmd->PSSetShaderResources(0,3,views);
        cmd->PSSetShader(p.composite.Get(),nullptr,0);
    } else {
        const float settings[12]={w,h,float(profile),0, 0,0,0,0,
                                  sourceUV[0],sourceUV[1],sourceUV[2],sourceUV[3]};
        cmd->UpdateSubresource(p.constants.Get(),0,nullptr,settings,0,0);
        cmd->PSSetShaderResources(0,1,&game);
        cmd->PSSetShader(p.cabinet.Get(),nullptr,0);
    }
    D3D11_VIEWPORT viewport{destination[0],destination[1],w,h,0,1};
    cmd->RSSetViewports(1,&viewport);
    cmd->OMSetRenderTargets(1,&target,nullptr);
    cmd->Draw(3,0);
    ComPtr<ID3D11CommandList> list;
    check(cmd->FinishCommandList(FALSE,&list),"Finish CRT commands");
    ctx->ExecuteCommandList(list.Get(),TRUE);
}

namespace tc4 {
static std::unique_ptr<CrtEmission> pipeline;
static bool failed = false;
void closeRoyale() { pipeline.reset(); failed = false; }
void openRoyale(ID3D11Device *device)
{
    if (failed || pipeline) return;
    try {
        auto prepared = std::make_unique<CrtEmission>();
        prepared->open(device);
        pipeline = std::move(prepared);
        std::fprintf(stderr,"[TC4 CRT] Royale ready, SD/DX full-resolution\n");
    } catch (const std::exception &error) {
        failed = true;
        std::fprintf(stderr,"[TC4 CRT] Royale unavailable: %s\n",error.what());
    }
}
bool presentRoyale(ID3D11Device *device, ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *game,
                   ID3D11RenderTargetView *target, const float *src, const float *dst, int profile)
{
    openRoyale(device);
    if (!pipeline || !game || !target) return false;
    try {
        static int logged = -1;
        if (logged != profile) {
            logged = profile;
            ComPtr<ID3D11Resource> res;
            ComPtr<ID3D11Texture2D> tex;
            game->GetResource(&res);
            D3D11_TEXTURE2D_DESC desc{};
            if(SUCCEEDED(res.As(&tex))) tex->GetDesc(&desc);
            std::fprintf(stderr,"[TC4 CRT] active=%d target=%.0fx%.0f source=%.0fx%.0f path=%s\n",
                         profile,dst[2]-dst[0],dst[3]-dst[1],desc.Width*std::abs(src[2]-src[0]),
                         desc.Height*std::abs(src[3]-src[1]),profile==4?"royale":"native");
        }
        pipeline->present(ctx,game,target,src,dst,profile);
        return true;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"[TC4 CRT] Royale disabled: %s\n",error.what());
        pipeline.reset();
        failed = true;
        return false;
    }
}
}
