#include "material_bind.h"

#include <algorithm>
#include <optional>
#include <wrl/client.h>

#include "MMDExport.h"
#include "mmhack_api.h"
#include "control_object.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"
#include "sas_parameters.h"

namespace mme {
namespace {

using Microsoft::WRL::ComPtr;

const SasBindings& Parameters(MaterialBinding& binding)
{
    if (binding.sas)
        return binding.sas->bindings;
    if (!binding.standaloneBindings)
        binding.standaloneBindings = SasResolveBindings(binding.effect);
    return *binding.standaloneBindings;
}

D3DXVECTOR4 Color(const D3DCOLORVALUE& color)
{
    return {color.r, color.g, color.b, color.a};
}

void SetVector(ID3DXEffect& effect, const SasRuntimeParameter& param, const D3DXVECTOR4& value)
{
    effect.SetFloatArray(param.handle, &value.x, (std::min)(4u, param.columns));
}

D3DXMATRIX ParameterMatrix(const SasRuntimeParameter& param, const RenderSnapshot& snap)
{
    if (param.semantic == kSasEffectWorld)
        return D3DXMATRIX(snap.effect_world);
    if (param.semantic == kSasRotation)
        return D3DXMATRIX(snap.rotation);

    // Each matrix occupies four consecutive semantics: plain, inverse,
    // transpose and inverse transpose.
    const int transform = param.semantic & 3;
    const int base = param.semantic - transform;
    const auto& view = param.light ? g_lightViewMatrix : g_worldViewMatrix;
    const auto& projection = param.light ? g_lightProjMatrix : g_projMatrix;
    const auto& viewProjection = param.light ? g_lightViewProjMatrix : g_viewProjMatrix;
    D3DXMATRIX value;
    switch (base) {
    case kSasWorld:
        value = snap.model_world;
        break;
    case kSasView:
        value = view;
        break;
    case kSasProjection:
        value = projection;
        break;
    case kSasViewProjection:
        value = viewProjection;
        break;
    case kSasWorldViewProjection:
        if (param.light) {
            value = snap.light_view_projection;
            break;
        }
        [[fallthrough]];
    case kSasWorldView: {
        const D3DXMATRIX world(snap.model_world);
        const D3DXMATRIX camera(base == kSasWorldView ? view : viewProjection);
        D3DXMatrixMultiply(&value, &world, &camera);
        break;
    }
    default:
        return D3DXMATRIX(snap.model_world);
    }
    if (transform & 1)
        D3DXMatrixInverse(&value, nullptr, &value);
    if (transform & 2)
        D3DXMatrixTranspose(&value, &value);
    return value;
}

D3DXVECTOR4 SceneVector(bool light, bool position)
{
    if (light) {
        D3DXVECTOR3 direction(g_cachedLight.Direction.x, g_cachedLight.Direction.y,
                              g_cachedLight.Direction.z);
        const D3DXMATRIX inverseWorld(g_invWorldAtBegin);
        D3DXVec3TransformNormal(&direction, &direction, &inverseWorld);
        if (position)
            return D3DXVECTOR4(-direction.x, -direction.y, -direction.z, 0.0f);
        D3DXVec3Normalize(&direction, &direction);
        return D3DXVECTOR4(direction.x, direction.y, direction.z, 0.0f);
    }
    D3DXMATRIX camera(g_worldViewMatrix);
    D3DXMatrixInverse(&camera, nullptr, &camera);
    if (position)
        return D3DXVECTOR4(camera._41, camera._42, camera._43, 1.0f);
    D3DXVECTOR3 direction(camera._31, camera._32, camera._33);
    D3DXVec3Normalize(&direction, &direction);
    return D3DXVECTOR4(direction.x, direction.y, direction.z, 0.0f);
}

D3DLIGHT9 DeviceLight(IDirect3DDevice9* device)
{
    D3DLIGHT9 light{};
    return device && SUCCEEDED(device->GetLight(0, &light)) ? light : g_cachedLight;
}

D3DLIGHT9 DrawLight(const ModelData& model, int drawType)
{
    const bool accessory = model.kind() == 0;
    D3DLIGHT9 light = g_cachedLight;
    if (drawType == MMH_DRAW_NORMAL_NOSELFSHADOW || drawType == MMH_DRAW_SHADOW) {
        light = DeviceLight(model.device());
        if (accessory && drawType == MMH_DRAW_NORMAL_NOSELFSHADOW) {
            light.Diffuse.r /= 10.0f;
            light.Diffuse.g /= 10.0f;
            light.Diffuse.b /= 10.0f;
        }
    } else if (accessory && drawType != MMH_DRAW_EDGE) {
        light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
        light.Ambient.r -= 0.3f;
        light.Ambient.g -= 0.3f;
        light.Ambient.b -= 0.3f;
    }
    return light;
}

D3DXVECTOR4 LightColor(const D3DLIGHT9& light, SasSemanticId semantic)
{
    const auto& color = semantic == kSasDiffuse ? light.Diffuse :
                        semantic == kSasAmbient ? light.Ambient : light.Specular;
    return {color.r, color.g, color.b, 1.0f};
}

D3DXVECTOR4 ViewportSize()
{
    const auto* offscreen = g_context ? g_context->currentBindingOffscreen : nullptr;
    if (!offscreen)
        return {float(g_beginViewport.Width), float(g_beginViewport.Height), 0, 0};

    D3DSURFACE_DESC desc{};
    if (offscreen->surface)
        offscreen->surface->GetDesc(&desc);
    return {float(desc.Width), float(desc.Height), 0, 0};
}

DWORD ReadVertexDiffuseColor(IDirect3DDevice9* device, int baseVertexIndex, UINT startIndex)
{
    DWORD fvf = 0;
    if (!device || FAILED(device->GetFVF(&fvf)) || fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE))
        return 0;

    ComPtr<IDirect3DIndexBuffer9> indices;
    D3DINDEXBUFFER_DESC desc{};
    if (FAILED(device->GetIndices(&indices)) || !indices || FAILED(indices->GetDesc(&desc)))
        return 0;
    const UINT size = desc.Format == D3DFMT_INDEX32 ? sizeof(DWORD) : sizeof(WORD);
    constexpr DWORD flags = D3DLOCK_READONLY | D3DLOCK_NOOVERWRITE;
    void* data = nullptr;
    if (FAILED(indices->Lock(startIndex * size, size, &data, flags)))
        return 0;
    const UINT index = size == sizeof(DWORD) ? *static_cast<DWORD*>(data) : *static_cast<WORD*>(data);
    indices->Unlock();

    ComPtr<IDirect3DVertexBuffer9> vertices;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &vertices, &offset, &stride)) || !vertices ||
        stride < 3 * sizeof(float) + sizeof(DWORD))
        return 0;
    // MME adds the base vertex directly to the byte offset for this FVF.
    if (FAILED(vertices->Lock(offset + baseVertexIndex + index * stride, stride, &data, flags)))
        return 0;
    const DWORD color = static_cast<DWORD*>(data)[3];
    vertices->Unlock();
    return color;
}

D3DXVECTOR4 UnpackColor(DWORD color)
{
    constexpr float scale = 1.0f / 255.0f;
    return {((color >> 16) & 0xff) * scale, ((color >> 8) & 0xff) * scale,
            (color & 0xff) * scale, (color >> 24) * scale};
}

D3DXVECTOR4 ReadToonColor(IDirect3DBaseTexture9* texture)
{
    const D3DXVECTOR4 white(1, 1, 1, 1);
    ComPtr<IDirect3DTexture9> image;
    ComPtr<IDirect3DSurface9> surface;
    D3DSURFACE_DESC desc{};
    if (!texture || FAILED(texture->QueryInterface(IID_PPV_ARGS(image.GetAddressOf()))) ||
        FAILED(image->GetSurfaceLevel(0, &surface)) || FAILED(surface->GetDesc(&desc)))
        return white;
    if (desc.Format != D3DFMT_R8G8B8 && desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
        return white;

    const auto height = static_cast<LONG>(desc.Height);
    const RECT bottomLeft{0, height - 1, 1, height};
    D3DLOCKED_RECT locked{};
    if (FAILED(surface->LockRect(&locked, &bottomLeft, D3DLOCK_READONLY)))
        return white;
    const auto* rgb = static_cast<const BYTE*>(locked.pBits);
    const D3DXVECTOR4 color(rgb[2] / 255.0f, rgb[1] / 255.0f, rgb[0] / 255.0f,
                            desc.Format == D3DFMT_A8R8G8B8 ? rgb[3] / 255.0f : 1.0f);
    surface->UnlockRect();
    return color;
}

D3DXVECTOR4 FixedFunctionToonColor(IDirect3DDevice9* device)
{
    ComPtr<IDirect3DBaseTexture9> texture;
    if (device)
        device->GetTexture(0, &texture);
    if (!texture)
        return {1, 1, 1, 1};

    // Managed textures keep the sample across Reset. Private data disappears
    // with the resource, so a recycled COM address cannot inherit an old color.
    static constexpr GUID sampleId = {0x5b73c59f, 0xa4ff, 0x41b2,
                                      {0x80, 0x3a, 0xd0, 0x97, 0xea, 0xaa, 0xc7, 0x11}};
    D3DXVECTOR4 color;
    DWORD size = sizeof(color);
    if (FAILED(texture->GetPrivateData(sampleId, &color, &size)) || size != sizeof(color)) {
        color = ReadToonColor(texture.Get());
        texture->SetPrivateData(sampleId, &color, sizeof(color), 0);
    }
    return color;
}

constexpr D3DCOLORVALUE white{1, 1, 1, 1};
constexpr D3DCOLORVALUE black{0, 0, 0, 0};

float SpecularPower(const D3DMATERIAL9& material)
{
    return material.Power == 0.0f ? 0.1f : material.Power;
}

// Device state is shared by all parameters in this pass. The exported PMD
// and accessory materials can differ from the fixed-function material.
class MaterialSource {
public:
    MaterialSource(const ModelData& model, const RenderSnapshot& snap)
        : model_(model), snap_(snap) {}

    const D3DMATERIAL9& deviceMaterial()
    {
        if (!deviceMaterial_) {
            auto& value = deviceMaterial_.emplace();
            if (auto* device = model_.device())
                device->GetMaterial(&value);
        }
        return *deviceMaterial_;
    }

    const D3DLIGHT9& light()
    {
        if (!light_)
            light_ = DeviceLight(model_.device());
        return *light_;
    }

    const D3DMATERIAL9& material()
    {
        if (snap_.draw_type == MMH_DRAW_NORMAL_NOSELFSHADOW || snap_.draw_type == MMH_DRAW_SHADOW)
            return deviceMaterial();
        if (!material_) {
            auto& value = material_.emplace();
            const int host = model_.plan().hostIndex;
            if (snap_.draw_type == MMH_DRAW_EDGE)
                value.Diffuse.a = value.Ambient.a = 1.0f;
            else if (model_.kind() == 0)
                value = ExpGetAcsMaterial(host, snap_.subset_index);
            else
                value = ExpGetPmdMaterial(host, snap_.subset_index);
        }
        return *material_;
    }

    D3DXVECTOR4 diffuse()
    {
        auto value = Color(material().Diffuse);
        if (model_.kind() == 0 && snap_.draw_type != MMH_DRAW_SHADOW && snap_.draw_type != MMH_DRAW_EDGE) {
            value.x *= 10.0f;
            value.y *= 10.0f;
            value.z *= 10.0f;
        }
        return value;
    }

    D3DXVECTOR4 lighting(SasSemanticId id)
    {
        if (snap_.effect_file_used) {
            if (id == kSasEdgeLighting)
                return Color(snap_.edge_color);
            return Color(id == kSasSpecularLighting ? snap_.specular_color : snap_.diffuse_color);
        }
        const auto& mat = deviceMaterial();
        const auto& source = light();
        if (id == kSasEdgeLighting) {
            const auto& ambient = model_.kind() == 1 ? mat.Diffuse : mat.Ambient;
            return {ambient.r * source.Ambient.r + mat.Emissive.r,
                    ambient.g * source.Ambient.g + mat.Emissive.g,
                    ambient.b * source.Ambient.b + mat.Emissive.b, mat.Diffuse.a};
        }
        if (id == kSasSpecularLighting)
            return {source.Specular.r * mat.Specular.r, source.Specular.g * mat.Specular.g,
                    source.Specular.b * mat.Specular.b, SpecularPower(mat)};
        return {source.Diffuse.r * mat.Diffuse.r, source.Diffuse.g * mat.Diffuse.g,
                source.Diffuse.b * mat.Diffuse.b, 1.0f};
    }

    D3DXVECTOR4 toon() const
    {
        if (model_.kind() == 1) {
            if (snap_.effect_file_used && snap_.draw_type == MMH_DRAW_NORMAL_SELFSHADOW)
                return Color(snap_.toon_color);
            if (!snap_.effect_file_used && snap_.draw_type == MMH_DRAW_NORMAL_NOSELFSHADOW)
                return FixedFunctionToonColor(model_.device());
        }
        return Color(white);
    }

    D3DXVECTOR4 vertexColor() const
    {
        return UnpackColor(ReadVertexDiffuseColor(model_.device(), snap_.base_vertex_index,
                                                   snap_.start_index));
    }

    D3DXVECTOR4 shadow()
    {
        const auto& mat = material();
        const auto& ambient = light().Ambient;
        const float alpha = model_.kind() == 1 ? vertexColor().w * 0.65f : mat.Diffuse.a;
        return {mat.Ambient.r * ambient.r, mat.Ambient.g * ambient.g,
                mat.Ambient.b * ambient.b, alpha};
    }

    D3DXVECTOR4 textureColor(const D3DCOLORVALUE& value, const D3DCOLORVALUE& fallback) const
    {
        return Color(snap_.effect_file_used && model_.kind() == 1 ? value : fallback);
    }

private:
    const ModelData& model_;
    const RenderSnapshot& snap_;
    std::optional<D3DMATERIAL9> deviceMaterial_;
    std::optional<D3DMATERIAL9> material_;
    std::optional<D3DLIGHT9> light_;
};

} // namespace

void MmeBindFrameParameters(ModelData* model, MaterialBinding* binding, ModelData* offscreenOwner)
{
    if (!model || !binding || !binding->effect)
        return;
    auto& effect = *binding->effect;
    ControlObjects controls(*model, offscreenOwner);
    for (const auto& param : Parameters(*binding).frame) {
        const auto h = param.handle;
        const auto id = param.semantic;
        switch (id) {
        case kSasControlObject:
            controls.bind(effect, binding->sas->controls[param.resourceIndex]);
            break;
        case kSasTextureValue:
            binding->sas->textureValues[param.resourceIndex].update(binding->sas->device, &effect);
            break;
        case kSasPosition:
        case kSasDirection:
            SetVector(effect, param, SceneVector(param.light, id == kSasPosition));
            break;
        case kSasDiffuse:
        case kSasAmbient:
        case kSasSpecular:
            SetVector(effect, param, LightColor(g_cachedLight, id));
            break;
        case kSasTime:         effect.SetFloat(h, g_effectTime.time); break;
        case kSasElapsedTime:  effect.SetFloat(h, g_effectTime.elapsed); break;
        case kSasTime2:        effect.SetFloat(h, g_effectTime.timeline); break;
        case kSasElapsedTime2: effect.SetFloat(h, g_effectTime.timelineDelta); break;
        case kSasMousePosition:
            SetVector(effect, param, {g_mouseX, g_mouseY, 0, 0});
            break;
        case kSasLeftMouseDown:
        case kSasRightMouseDown:
        case kSasMiddleMouseDown: {
            const int button = id == kSasLeftMouseDown ? 0 : id == kSasRightMouseDown ? 1 : 2;
            SetVector(effect, param, {g_mouseClickPos[button][0], g_mouseClickPos[button][1],
                                      g_mouseClickZ[button], g_mouseClickTime[button]});
            break;
        }
        default: {
            const auto matrix = ParameterMatrix(param, model->snapshot());
            effect.SetMatrix(h, &matrix);
            break;
        }
        }
    }
}

void MmeBindModelParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap)
{
    if (!model || !binding || !binding->effect)
        return;
    auto& effect = *binding->effect;
    std::optional<D3DLIGHT9> light;
    for (const auto& param : Parameters(*binding).model) {
        const auto h = param.handle;
        switch (param.semantic) {
        case kSasDiffuse:
        case kSasAmbient:
        case kSasSpecular:
            if (!light)
                light = DrawLight(*model, snap.draw_type);
            SetVector(effect, param, LightColor(*light, param.semantic));
            break;
        case kSasViewportPixelSize:
            SetVector(effect, param, ViewportSize());
            break;
        case kSasParthf: {
            BOOL value = FALSE;
            if (auto* current = static_cast<ID3DXEffect*>(GetCurrentEffect()))
                current->GetBool(g_paramHandles[kParamParthf], &value);
            effect.SetBool(h, value);
            break;
        }
        case kSasTransparent:   effect.SetBool(h, snap.transparent); break;
        case kSasAdditiveBlend: effect.SetBool(h, GetBlendMode() == 1); break;
        case kSasVertexCount:   effect.SetInt(h, model->vertexCount()); break;
        case kSasSubsetCount:   effect.SetInt(h, model->materialCount()); break;
        default: {
            const auto matrix = ParameterMatrix(param, snap);
            effect.SetMatrix(h, &matrix);
            break;
        }
        }
    }
}

void MmeBindPassParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap)
{
    if (!model || !binding || !binding->effect)
        return;
    auto& effect = *binding->effect;
    MaterialSource source(*model, snap);
    for (const auto& param : Parameters(*binding).material) {
        const auto h = param.handle;
        const auto set = [&](const D3DXVECTOR4& value) { SetVector(effect, param, value); };
        switch (param.semantic) {
        case kSasDiffuse:       set(source.diffuse()); break;
        case kSasAmbient:       set(Color(source.material().Ambient)); break;
        case kSasEmissive:      set(Color(source.material().Emissive)); break;
        case kSasSpecular:      set(Color(source.material().Specular)); break;
        case kSasSpecularPower: {
            const float power = SpecularPower(source.material());
            set({power, power, power, power});
            break;
        }
        case kSasToonColor:     set(source.toon()); break;
        case kSasEdgeColor:
            if (snap.draw_type == MMH_DRAW_EDGE)
                set(snap.effect_file_used ? Color(snap.edge_color) : source.vertexColor());
            break;
        case kSasGroundShadowColor:
            if (snap.draw_type == MMH_DRAW_SHADOW)
                set(source.shadow());
            break;
        case kSasEdgeLighting:
        case kSasSpecularLighting:
        case kSasDiffuseLighting:
            set(source.lighting(param.semantic));
            break;
        case kSasAddingTexture:             set(source.textureColor(snap.texture_add, black)); break;
        case kSasMultiplyingTexture:        set(source.textureColor(snap.texture_multiply, white)); break;
        case kSasAddingSphereTexture:       set(source.textureColor(snap.sphere_add, black)); break;
        case kSasMultiplyingSphereTexture:  set(source.textureColor(snap.sphere_multiply, white)); break;
        case kSasMaterialTexture:     effect.SetTexture(h, snap.base_texture); break;
        case kSasMaterialSphereMap:   effect.SetTexture(h, snap.sphere_texture); break;
        case kSasMaterialToonTexture: effect.SetTexture(h, snap.toon_texture); break;
        case kSasSphereAdd:     effect.SetBool(h, snap.sphere_mode == MMH_SPHERE_ADD); break;
        case kSasUseTexture:    effect.SetBool(h, snap.base_texture_present); break;
        case kSasUseSphereMap:  effect.SetBool(h, snap.sphere_mode != MMH_SPHERE_NONE); break;
        case kSasUseSubtexture: effect.SetBool(h, snap.sphere_mode == MMH_SPHERE_SUBTEXTURE); break;
        case kSasUseToon:       effect.SetBool(h, snap.toon_used); break;
        case kSasAnimatedTexture:
            binding->sas->animations[param.resourceIndex].bind(&effect, g_effectTime.timeline);
            break;
        }
    }
}

} // namespace mme
