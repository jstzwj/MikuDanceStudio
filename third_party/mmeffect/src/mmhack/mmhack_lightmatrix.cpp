#include "mmhack_state.h"

namespace {

D3DXMATRIX LightViewProjection(ID3DXEffect& effect)
{
    D3DXMATRIX combined;
    if (FAILED(effect.GetMatrix("matLightViewProj", &combined)))
        return D3DMATRIX{};

    // The accessory Z pass includes the object's world transform.
    if (g_mmh.currentDrawType != MMH_DRAW_ZPLOT || g_mmh.currentObjectKind != 0)
        return combined;

    const int order = ExpGetCurrentObject();
    const int count = ExpGetAcsNum();
    for (int i = 0; i < count; ++i) {
        if (ExpGetAcsOrder(i) != order)
            continue;
        const D3DXMATRIX world(ExpGetAcsWorldMat(i));
        D3DXMATRIX inverse;
        if (D3DXMatrixInverse(&inverse, nullptr, &world))
            D3DXMatrixMultiply(&combined, &inverse, &combined);
        break;
    }
    return combined;
}

D3DXMATRIX LightView(ID3DXEffect& effect)
{
    D3DLIGHT9 light{};
    D3DXMATRIX camera;
    D3DXMatrixIdentity(&camera);
    {
        Microsoft::WRL::ComPtr<IDirect3DDevice9> device;
        if (SUCCEEDED(effect.GetDevice(&device)) && device) {
            device->GetLight(0, &light);
            device->GetTransform(D3DTS_VIEW, &camera);
        }
    }

    // In-place inversion preserves the camera if the view is singular.
    D3DXMatrixInverse(&camera, nullptr, &camera);
    const D3DXVECTOR3 eye(camera._41, camera._42, camera._43);
    const D3DXVECTOR3 origin(eye.x - light.Direction.x * 50.0f,
                             eye.y - light.Direction.y * 50.0f,
                             eye.z - light.Direction.z * 50.0f);
    const D3DXVECTOR3 up(0.0f, 0.0f, 1.0f);
    D3DXMATRIX lookAt, view;
    const D3DXMATRIX world(g_mmh.worldMatrix);
    D3DXMatrixLookAtLH(&lookAt, &origin, &eye, &up);
    D3DXMatrixMultiply(&view, &world, &lookAt);
    return view;
}

D3DXMATRIX LightProjection(const D3DXMATRIX& view, const D3DXMATRIX& combined)
{
    D3DXMATRIX inverse;
    if (!D3DXMatrixInverse(&inverse, nullptr, &view)) {
        // Keep the explicit fallback when the light has no usable basis.
        D3DMATRIX fallback{};
        fallback._42 = -1.0f;
        fallback._44 = 1.0f;
        return fallback;
    }
    D3DXMATRIX projection;
    D3DXMatrixMultiply(&projection, &inverse, &combined);
    return projection;
}

} // namespace

void MmhComputeLightViewProjMatrix(D3DMATRIX* outView, D3DMATRIX* outProj,
                                   D3DMATRIX* outViewProj)
{
    auto* effect = g_mmh.currentEffect;
    if (!effect) {
        if (outView)     *outView = {};
        if (outProj)     *outProj = {};
        if (outViewProj) *outViewProj = {};
        return;
    }
    const auto combined = LightViewProjection(*effect);
    const auto view = LightView(*effect);
    if (outViewProj)
        *outViewProj = combined;
    if (outProj)
        *outProj = LightProjection(view, combined);
    if (outView)
        *outView = view;
}
