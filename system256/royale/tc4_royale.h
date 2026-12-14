#pragma once
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11ShaderResourceView;
namespace tc4 {
void closeRoyale();
void openRoyale(ID3D11Device *device);
bool presentRoyale(ID3D11Device *, ID3D11DeviceContext *, ID3D11ShaderResourceView *,
                   ID3D11RenderTargetView *, const float *source, const float *target, int profile);
}
