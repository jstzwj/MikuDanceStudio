#pragma once

#include <cstddef>
#include <d3d9.h>
#include "mmhack_api.h"

namespace mme {

struct RenderSnapshot {
    bool indexed;
    D3DPRIMITIVETYPE primitive_type;
    INT base_vertex_index;
    UINT min_vertex_index;
    UINT vertex_count;
    UINT start_index;
    UINT primitive_count;

    // Borrowed for this frame. Both builds use eight-byte pointer slots.
    alignas(8) IDirect3DStateBlock9* binding_context;
    alignas(8) int subset_index;
    int draw_type;
    int draw_type_index;

    alignas(8) IDirect3DBaseTexture9* base_texture;
    alignas(8) IDirect3DBaseTexture9* toon_texture;
    alignas(8) IDirect3DBaseTexture9* sphere_texture;
    alignas(8) MMH_SPHERE_MAP_MODE sphere_mode;
    bool toon_used;
    bool effect_file_used;
    bool base_texture_present;

    D3DMATRIX model_world;
    D3DMATRIX effect_world;
    D3DMATRIX rotation;
    D3DMATRIX world_view_projection;
    D3DMATRIX light_view_projection;

    D3DCOLORVALUE edge_color;
    D3DCOLORVALUE toon_color;
    D3DCOLORVALUE specular_color;
    D3DCOLORVALUE diffuse_color;
    D3DCOLORVALUE texture_add;
    D3DCOLORVALUE texture_multiply;
    D3DCOLORVALUE sphere_add;
    D3DCOLORVALUE sphere_multiply;
    BOOL transparent;

    HRESULT draw(IDirect3DDevice9* device) const
    {
        if (indexed)
            return drawIndexed(device);
        if (!device)
            return E_POINTER;
        return device->DrawPrimitive(primitive_type, start_index, primitive_count);
    }

    HRESULT drawIndexed(IDirect3DDevice9* device) const
    {
        if (!device)
            return E_POINTER;
        return device->DrawIndexedPrimitive(primitive_type,
            base_vertex_index, min_vertex_index, vertex_count, start_index, primitive_count);
    }
};

static_assert(sizeof(RenderSnapshot) == 0x220);
static_assert(offsetof(RenderSnapshot, primitive_type) == 0x04);
static_assert(offsetof(RenderSnapshot, binding_context) == 0x20);
static_assert(offsetof(RenderSnapshot, subset_index) == 0x28);
static_assert(offsetof(RenderSnapshot, draw_type) == 0x2c);
static_assert(offsetof(RenderSnapshot, draw_type_index) == 0x30);
static_assert(offsetof(RenderSnapshot, base_texture) == 0x38);
static_assert(offsetof(RenderSnapshot, toon_texture) == 0x40);
static_assert(offsetof(RenderSnapshot, sphere_texture) == 0x48);
static_assert(offsetof(RenderSnapshot, sphere_mode) == 0x50);
static_assert(offsetof(RenderSnapshot, toon_used) == 0x54);
static_assert(offsetof(RenderSnapshot, effect_file_used) == 0x55);
static_assert(offsetof(RenderSnapshot, base_texture_present) == 0x56);
static_assert(offsetof(RenderSnapshot, model_world) == 0x58);
static_assert(offsetof(RenderSnapshot, effect_world) == 0x98);
static_assert(offsetof(RenderSnapshot, rotation) == 0xd8);
static_assert(offsetof(RenderSnapshot, world_view_projection) == 0x118);
static_assert(offsetof(RenderSnapshot, light_view_projection) == 0x158);
static_assert(offsetof(RenderSnapshot, edge_color) == 0x198);
static_assert(offsetof(RenderSnapshot, toon_color) == 0x1a8);
static_assert(offsetof(RenderSnapshot, specular_color) == 0x1b8);
static_assert(offsetof(RenderSnapshot, diffuse_color) == 0x1c8);
static_assert(offsetof(RenderSnapshot, texture_add) == 0x1d8);
static_assert(offsetof(RenderSnapshot, texture_multiply) == 0x1e8);
static_assert(offsetof(RenderSnapshot, sphere_add) == 0x1f8);
static_assert(offsetof(RenderSnapshot, sphere_multiply) == 0x208);
static_assert(offsetof(RenderSnapshot, transparent) == 0x218);

class ModelData;
void MmeUpdateModelRenderSnapshot(ModelData& model, RenderSnapshot& snap);

} // namespace mme
