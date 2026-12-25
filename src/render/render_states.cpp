#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void InitRenderStates(MMDApp* app) {
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device)
        return;
    auto* dev = renderer->device;
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->LightEnable(0, TRUE);
    dev->SetRenderState(D3DRS_LIGHTING, TRUE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, TRUE);

    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);

    const bool anisotropic = renderer->anisotropicFiltering != 0;
    const DWORD filter = anisotropic ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR;
    const auto setSamplers = [dev](D3DSAMPLERSTATETYPE state, DWORD value) {
        for (DWORD sampler = 0; sampler < 3; ++sampler)
            dev->SetSamplerState(sampler, state, value);
    };
    setSamplers(D3DSAMP_MINFILTER, filter);
    setSamplers(D3DSAMP_MAGFILTER, filter);
    setSamplers(D3DSAMP_MIPFILTER, anisotropic ? D3DTEXF_ANISOTROPIC : D3DTEXF_NONE);
    setSamplers(D3DSAMP_MAXANISOTROPY, anisotropic ? renderer->maxAnisotropy : 1);

    D3DMATRIX halfTexel = {
        0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f,  0.0f, 1.0f,
    };
    dev->SetTransform(D3DTS_TEXTURE1, &halfTexel);
    dev->SetTextureStageState(2, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(2, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(2, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(2, D3DTSS_COLORARG2, D3DTA_CURRENT);
    dev->SetTransform(D3DTS_TEXTURE2, &halfTexel);
    dev->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    dev->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL);

    if (renderer->stencilAvailable != 0) {
        dev->SetRenderState(D3DRS_STENCILENABLE, TRUE);
        dev->SetRenderState(D3DRS_STENCILMASK, 255);
    }
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_MAX);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

    D3DCAPS9 caps{};
    dev->GetDeviceCaps(&caps);
    if (caps.AlphaCmpCaps & D3DPCMPCAPS_GREATEREQUAL) {
        dev->SetRenderState(D3DRS_ALPHAREF, 1);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
        dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    }
}

} // namespace mikudancestudio
