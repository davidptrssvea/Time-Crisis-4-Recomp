// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d11.h>
#include <memory>
#include <ostream>

// Original D3D11 implementation inspired by CRT-Royale's separation of beam,
// phosphor mask, bloom and diffusion. No Royale source or textures are embedded.
class CrtEmission {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    CrtEmission();~CrtEmission();
    void open(ID3D11Device* device);
    void resize(float tubeWidth);
    void draw(ID3D11DeviceContext* context,ID3D11ShaderResourceView* game);
    ID3D11ShaderResourceView* emission()const;
    ID3D11ShaderResourceView* bloom()const;
    ID3D11ShaderResourceView* diffusion()const;
    void present(ID3D11DeviceContext*,ID3D11ShaderResourceView*,ID3D11RenderTargetView*,const float*,const float*,int);
};
