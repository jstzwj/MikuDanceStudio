#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "fx_slots.hpp"
#include "model_materials.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/vertex_layout.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "shadow_resources.hpp"
#include "texture_sample.hpp"

namespace mikudancestudio {
namespace {

using Matrix = d3dx::D3DXMATRIXF;

// Porting-era material-state capture under MIKUDANCESTUDIO_VB_DUMP_DIR
// (CMake option MIKUDANCESTUDIO_DIAG, default OFF); the OFF stubs below
// keep the call sites valid and inline away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
struct MaterialStateCapture {
    FILE* stream = nullptr;
    bool first = true;
    unsigned sequence = 0;
};

MaterialStateCapture g_materialCapture;

bool IsRegularCaptureFile(const char* path) {
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void WriteWideHex(FILE* stream, const wchar_t* value, std::size_t limit) {
    std::fputc('"', stream);
    if (value != nullptr) {
        for (std::size_t i = 0; i < limit && value[i] != L'\0'; ++i)
            std::fprintf(stream, "%04X", static_cast<unsigned>(value[i]));
    }
    std::fputc('"', stream);
}

bool BeginMaterialStateCapture() {
    static LONG captured = 0;
    if (InterlockedCompareExchange(&captured, 0, 0) != 0)
        return false;

    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return false;

    char stable[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stable, sizeof(stable)) == 1 &&
        stable[0] == '1') {
        char requireLine[2]{};
        const bool refreshed = GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_REQUIRE_LINE",
                                                       requireLine, sizeof(requireLine)) == 1 &&
                               requireLine[0] == '1';
        char gate[MAX_PATH]{};
        std::snprintf(gate, sizeof(gate), "%s\\%s", directory,
                      refreshed ? "vb.capture.active" : "vb.capture.ready");
        if (!IsRegularCaptureFile(gate))
            return false;
    }
    if (InterlockedCompareExchange(&captured, 1, 0) != 0)
        return false;

    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\material_states.json", directory);
    g_materialCapture.stream = std::fopen(path, "wb");
    if (g_materialCapture.stream == nullptr)
        return false;
    g_materialCapture.first = true;
    g_materialCapture.sequence = 0;
    std::fputs("{\"schema\":1,\"renderer\":\"fixed\",\"materials\":[\n", g_materialCapture.stream);
    return true;
}

DWORD TextureStageState(IDirect3DDevice9* device, DWORD stage, D3DTEXTURESTAGESTATETYPE type) {
    DWORD value = 0;
    device->GetTextureStageState(stage, type, &value);
    return value;
}

DWORD SamplerState(IDirect3DDevice9* device, DWORD stage, D3DSAMPLERSTATETYPE type) {
    DWORD value = 0;
    device->GetSamplerState(stage, type, &value);
    return value;
}

DWORD RenderState(IDirect3DDevice9* device, D3DRENDERSTATETYPE type) {
    DWORD value = 0;
    device->GetRenderState(type, &value);
    return value;
}

void DumpMaterialState(MMDApp* app, IDirect3DDevice9* device, const mdl::ModelRecord* model,
                       const mdl::ModelMaterialRecord& record, UINT materialIndex,
                       UINT firstIndex) {
    FILE* stream = g_materialCapture.stream;
    if (stream == nullptr)
        return;

    int slot = -1;
    // port diagnostic: bound = model-slot capacity (kModelSlotCount)
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (app->ModelSlot(i) == model) {
            slot = i;
            break;
        }
    }
    DWORD alphaBits = 0;
    std::memcpy(&alphaBits, &record.diffuse[3], sizeof(alphaBits));
    std::fprintf(stream,
                 "%s{\"sequence\":%u,\"model_slot\":%d,\"model_order\":%u,"
                 "\"material\":%u,\"first_index\":%u,\"index_count\":%u,"
                 "\"model_format\":%u,\"alpha_bits\":\"%08X\","
                 "\"toon_index\":%d,\"edge_flag\":%u,\"pmx_flags\":%u,"
                 "\"sphere_mode\":%u,\"main_path_utf16\":",
                 g_materialCapture.first ? "" : ",\n", g_materialCapture.sequence++, slot,
                 static_cast<unsigned>(model->comboSelIndex), materialIndex, firstIndex,
                 record.faceVertexCount, static_cast<unsigned>(model->physicsMode), alphaBits,
                 static_cast<int>(static_cast<std::int8_t>(record.toonReference)),
                 static_cast<unsigned>(record.doubleSided), static_cast<unsigned>(record.flags),
                 static_cast<unsigned>(record.sphereMode));
    WriteWideHex(stream, record.texturePath, 280);
    std::fputs(",\"sphere_path_utf16\":", stream);
    WriteWideHex(stream, record.spherePath, 280);
    std::fputs(",\"stages\":[", stream);

    for (DWORD stage = 0; stage < 3; ++stage) {
        IDirect3DBaseTexture9* texture = nullptr;
        const HRESULT textureResult = device->GetTexture(stage, &texture);
        const bool bound = SUCCEEDED(textureResult) && texture != nullptr;
        if (texture != nullptr)
            texture->Release();
        D3DMATRIX transform{};
        device->GetTransform(static_cast<D3DTRANSFORMSTATETYPE>(D3DTS_TEXTURE0 + stage),
                             &transform);
        DWORD matrixBits[16]{};
        std::memcpy(matrixBits, &transform, sizeof(matrixBits));
        std::fprintf(stream,
                     "%s{\"stage\":%u,\"role\":\"%s\",\"bound\":%s,"
                     "\"color_op\":%u,\"color_arg1\":%u,\"color_arg2\":%u,"
                     "\"alpha_op\":%u,\"alpha_arg1\":%u,\"alpha_arg2\":%u,"
                     "\"texcoord_index\":%u,\"transform_flags\":%u,"
                     "\"address_u\":%u,\"address_v\":%u,\"mag_filter\":%u,"
                     "\"min_filter\":%u,\"mip_filter\":%u,\"transform_bits\":[",
                     stage == 0 ? "" : ",", stage,
                     stage == 0   ? "toon"
                     : stage == 1 ? "cascade1"
                                  : "cascade2",
                     bound ? "true" : "false", TextureStageState(device, stage, D3DTSS_COLOROP),
                     TextureStageState(device, stage, D3DTSS_COLORARG1),
                     TextureStageState(device, stage, D3DTSS_COLORARG2),
                     TextureStageState(device, stage, D3DTSS_ALPHAOP),
                     TextureStageState(device, stage, D3DTSS_ALPHAARG1),
                     TextureStageState(device, stage, D3DTSS_ALPHAARG2),
                     TextureStageState(device, stage, D3DTSS_TEXCOORDINDEX),
                     TextureStageState(device, stage, D3DTSS_TEXTURETRANSFORMFLAGS),
                     SamplerState(device, stage, D3DSAMP_ADDRESSU),
                     SamplerState(device, stage, D3DSAMP_ADDRESSV),
                     SamplerState(device, stage, D3DSAMP_MAGFILTER),
                     SamplerState(device, stage, D3DSAMP_MINFILTER),
                     SamplerState(device, stage, D3DSAMP_MIPFILTER));
        for (int word = 0; word < 16; ++word)
            std::fprintf(stream, "%s\"%08X\"", word == 0 ? "" : ",", matrixBits[word]);
        std::fputs("]}", stream);
    }
    std::fprintf(stream,
                 "],\"render_states\":{\"cull_mode\":%u,\"z_func\":%u,"
                 "\"alpha_blend\":%u,\"alpha_test\":%u,\"src_blend\":%u,"
                 "\"dest_blend\":%u,\"lighting\":%u},"
                 "\"light_bits\":[",
                 RenderState(device, D3DRS_CULLMODE), RenderState(device, D3DRS_ZFUNC),
                 RenderState(device, D3DRS_ALPHABLENDENABLE),
                 RenderState(device, D3DRS_ALPHATESTENABLE), RenderState(device, D3DRS_SRCBLEND),
                 RenderState(device, D3DRS_DESTBLEND), RenderState(device, D3DRS_LIGHTING));
    // Emit the actual typed light record.  Reading this as independent x86
    // dwords bypassed the x64 state-layout translation and made the capture
    // itself report unrelated values.
    DWORD lightBits[sizeof(D3DLIGHT9) / sizeof(DWORD)]{};
    const D3DLIGHT9& sceneLight = app->SceneLight();
    std::memcpy(lightBits, &sceneLight, sizeof(lightBits));
    for (int word = 0; word < 24; ++word) {
        std::fprintf(stream, "%s\"%08X\"", word == 0 ? "" : ",", lightBits[word]);
    }
    std::fputs("],\"toon_ptrs\":[", stream);
    for (int slot = 0; slot < 11; ++slot) {
        std::fprintf(
            stream, "%s\"%08X\"", slot == 0 ? "" : ",",
            static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(app->ToonTexture(slot))));
    }
    std::fputs("]}", stream);
    g_materialCapture.first = false;
}

void EndMaterialStateCapture() {
    if (g_materialCapture.stream == nullptr)
        return;
    std::fputs("\n]}\n", g_materialCapture.stream);
    std::fclose(g_materialCapture.stream);
    g_materialCapture.stream = nullptr;
}
#else
inline bool BeginMaterialStateCapture() {
    return false;
}
inline void DumpMaterialState(MMDApp*, IDirect3DDevice9*, const mdl::ModelRecord*,
                              const mdl::ModelMaterialRecord&, UINT, UINT) {
}
inline void EndMaterialStateCapture() {
}
#endif

// Effect calls go through the shared slot-numbered helpers in
// fx_slots.hpp; the old byte-offset spells (232/88/128/152/252/256/264/268)
// were x86-only and silently landed on halved slots on x64.

void Identity(Matrix* out) {
    std::memset(out, 0, sizeof(*out));
    out->m[0][0] = out->m[1][1] = out->m[2][2] = out->m[3][3] = 1.0f;
}

// The half-texel matrix the original loads from flt_7FF7CB54A4F0..A520
// ([0.5,0,0,0 / 0,-0.5,0,0 / 0,0,0,0 / 0.5,0.5,0,1]).  sub_7FF7CB4D6D70
// binds it to D3DTS_TEXTURE1 once per model at the loop head
// (0x7FF7CB4D6E0A) and re-reads the same stack copy for every sphere
// cascade that leaves the transform flags in COUNT2 mode.
Matrix HalfTexelMatrix() {
    Matrix m;
    Identity(&m);
    m.m[0][0] = 0.5f;
    m.m[1][1] = -0.5f;
    m.m[2][2] = 0.0f;
    m.m[3][0] = 0.5f;
    m.m[3][1] = 0.5f;
    return m;
}

IDirect3DTexture9* ToonTexture(MMDApp* app, D3DRenderer* renderer, const mdl::ModelRecord* model,
                               const mdl::ModelMaterialRecord& material, float* color = nullptr) {
    static constexpr const char* shared[] = {
        "toon01.bmp", "toon02.bmp", "toon03.bmp", "toon04.bmp", "toon05.bmp",
        "toon06.bmp", "toon07.bmp", "toon08.bmp", "toon09.bmp", "toon10.bmp",
    };
    const int index = static_cast<std::int8_t>(material.toonReference);
    if (index == -1)
        return app->ToonTexture(0);
    const bool indexed = index >= 0 && index < 10;
    if (indexed && strcmp(model->pmdToonFileNames[index], shared[index]) == 0) {
        if (color)
            std::copy_n(app->state.toonEdgeTable + 3 * index, 3, color);
        return app->ToonTexture(index + 1);
    }

    const wchar_t* path = material.toonPath;
    wchar_t fullPath[256];
    if (model->physicsMode != 2) {
        if (!indexed)
            return app->ToonTexture(0);
        wchar_t name[256]{};
        ConvertAnsiToWide(renderer, model->pmdToonFileNames[index], name, 256);
        swprintf_s(fullPath, L"%s%s", model->modelDirectory, name);
        path = fullPath;
    }
    const auto* entry = renderer->FindTextureEntry(path);
    if (!entry)
        return nullptr;
    if (color)
        SetToonColor(color, entry->rgb);
    return entry->texture;
}

bool ContainsTextureMarker(const wchar_t* value, const wchar_t* lower, const wchar_t* upper);

void Cross3(float out[3], const float left[3], const float right[3]) {
#if defined(_M_IX86)
    mikudancestudio::mmd_math::cross3(out, left, right);
#else
    out[0] = static_cast<float>(static_cast<double>(left[1]) * right[2] -
                                static_cast<double>(left[2]) * right[1]);
    out[1] = static_cast<float>(static_cast<double>(left[2]) * right[0] -
                                static_cast<double>(left[0]) * right[2]);
    out[2] = static_cast<float>(static_cast<double>(left[0]) * right[1] -
                                static_cast<double>(left[1]) * right[0]);
#endif
}

void BuildToonTransform(MMDApp* app, Matrix* result) {
    const D3DVECTOR& lightDirection = app->SceneLight().Direction;
    float direction[3] = {-lightDirection.x, -lightDirection.y, -lightDirection.z};
    d3dx::Api::vec3Normalize(direction, direction);

    const float vertical[3] = {0.0f, direction[0] == 0.0f && direction[2] == 0.0f ? 0.0f : 1.0f,
                               direction[0] == 0.0f && direction[2] == 0.0f ? -1.0f : 0.0f};
    float horizontal[3]{};
    Cross3(horizontal, vertical, direction);
    d3dx::Api::vec3Normalize(horizontal, horizontal);
    float correctedVertical[3]{};
    Cross3(correctedVertical, direction, horizontal);
    d3dx::Api::vec3Normalize(correctedVertical, correctedVertical);

    Matrix basis{};
    for (int row = 0; row < 3; ++row) {
        basis.m[row][0] = horizontal[row];
        basis.m[row][1] = correctedVertical[row];
        basis.m[row][2] = direction[row];
    }
    basis.m[3][3] = 1.0f;

    Matrix rotation;
    Matrix scaling;
    Matrix translation;
    Matrix temporary;
    Matrix projected;
    // flt_530E00 = -(3.141592f * 0.5f) (pi/2 in the original's float
    // precision).  C++17 has no std::bit_cast; MSVC's __builtin_bit_cast
    // is accepted in constant expressions, so the static_assert pins the
    // literal to the original .rdata bit pattern.
    constexpr float kRotationAngle = -(3.141592f * 0.5f);
    static_assert(__builtin_bit_cast(std::uint32_t, kRotationAngle) == 0xBFC90FD8u,
                  "flt_530E00 bit-exact");
    float rotationAngle = kRotationAngle; // 0x530E00
    d3dx::Api::rotX(&rotation, rotationAngle);
    d3dx::Api::scaling(&scaling, 0.5f, -0.5f, 1.0f);
    d3dx::Api::translation(&translation, 0.5f, 0.5f, 0.0f);
    d3dx::Api::multiply(&temporary, &basis, &rotation);
    d3dx::Api::multiply(&projected, &temporary, &scaling);
    d3dx::Api::multiply(result, &projected, &translation);
}

// Faithful transcription of sub_4912F0's per-material texture-cascade setup
// (0x491470..0x491B38 + LABEL_46 0x491E41..0x492163).  The original only
// ever touches COLOROP/TEXCOORDINDEX/TEXTURETRANSFORMFLAGS inside the model
// loop; ARG1/ARG2/ALPHAOP keep the InitRenderStates values (0x406E90) and
// bound textures persist across materials - unbinding stage 1 or overriding
// ALPHAOP here would deviate (the shadow/live capture diffs of 2026-08-25
// traced back to exactly that).
// All sphere/toon TCI writes below use the literal 0x10000 - the exact
// immediate of the original's four physical call sites (0x7FF7CB4D70C9 /
// 0x4D7283 / 0x4D75E4 / 0x4D795C, shared tails of the eight logical branches
// transcribed here); the binary contains no 0x30000 (SPHEREMAP) TCI immediate.
void DisableSphereTextureStage(IDirect3DDevice9* device) {
    // Stage 2 is a per-material sphere-map cascade, and the original closes
    // an inactive cascade with a SINGLE call: every no-sphere path
    // converges on TSS(2, COLOROP, DISABLE) - LABEL_45 0x7FF7CB4D767B
    // (mov r9d,1 / lea edx,[r9+1] / mov r8d,r9d / call [rax+218h]) for the
    // PMX textured / PMD empty-main / PMD suffix paths and the stage-1
    // promoted twin at 0x7FF7CB4D73D8 (LABEL_29).  The stage-2 texture
    // binding, TEXTURETRANSFORMFLAGS and TEXCOORDINDEX keep whatever the
    // previous material left behind (InitRenderStates 0x406E90 values at
    // frame start); the stale binding is inert under the disabled COLOROP.
    // Unbinding stage 2 or rewriting TTF/TCI here would emit device calls
    // the original never makes (2026-09-14 verdict; the earlier claim that
    // the original also unbinds/UV-2/disables the transform misread the
    // LABEL_45 tail).
    device->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
}

void ConfigureMaterialStages(MMDApp* app, D3DRenderer* sub, IDirect3DDevice9* device,
                             const mdl::ModelRecord* model,
                             const mdl::ModelMaterialRecord& record) {
    const wchar_t* mainPath = record.texturePath;
    const wchar_t* spherePath = record.spherePath;
    DisableSphereTextureStage(device);

    if (model->physicsMode == 2) {
        // half-texel / identity stage transforms (v103 / v79 at 0x491353..)
        const Matrix halfTexel = HalfTexelMatrix();
        Matrix identityTexel;
        Identity(&identityTexel);
        const auto setStageTransform = [&](DWORD stage, const Matrix& m) {
            device->SetTransform(static_cast<D3DTRANSFORMSTATETYPE>(D3DTS_TEXTURE0 + stage),
                                 reinterpret_cast<const D3DMATRIX*>(&m));
        };
        if (mainPath[0] != L'\0') {
            // PMX main texture: 0x4914D2..0x49152B
            device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
            device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
            device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
            device->SetTexture(1, sub->FindTexture(mainPath));
            // PMX sphere map on stage 2: 0x491530..0x4916B3
            const unsigned char sphereMode = record.sphereMode;
            if (spherePath[0] != L'\0' && sphereMode != 0) {
                switch (sphereMode) {
                case 1:
                    setStageTransform(2, halfTexel);
                    device->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_MODULATE);
                    device->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 0x10000);
                    break;
                case 2:
                    setStageTransform(2, halfTexel);
                    device->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_ADD);
                    device->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 0x10000);
                    break;
                case 3:
                    setStageTransform(2, identityTexel);
                    device->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_MODULATE);
                    device->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 1);
                    break;
                default:
                    break; // 0x491558 default: bind only, no stage change
                }
                device->SetTexture(2, sub->FindTexture(spherePath));
            }
        } else if (spherePath[0] != L'\0' && record.sphereMode != 0) {
            // PMX sphere map promoted to stage 1: 0x4916DC..0x491835
            const unsigned char sphereMode = record.sphereMode;
            switch (sphereMode) {
            case 1:
                setStageTransform(1, halfTexel);
                device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
                device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0x10000);
                break;
            case 2:
                setStageTransform(1, halfTexel);
                device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_ADD);
                device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0x10000);
                break;
            case 3:
                setStageTransform(1, identityTexel);
                device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
                device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
                break;
            default:
                break;
            }
            device->SetTexture(1, sub->FindTexture(spherePath));
        } else {
            device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        }
    } else if (mainPath[0] == L'\0') {
        // PMD empty main path: 0x491A78 disables stage 1 and keeps whatever
        // texture is still bound (stale binding, inert under COLOROP).
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    } else if (ContainsTextureMarker(mainPath, L".sph", L".SPH")) {
        // 0x4919BC + common tail 0x4919D3..0x4918C0
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0x10000);
        device->SetTexture(1, sub->FindTexture(mainPath));
    } else if (ContainsTextureMarker(mainPath, L".spa", L".SPA")) {
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_ADD);
        device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0x10000);
        device->SetTexture(1, sub->FindTexture(mainPath));
    } else {
        // Generic texture (incl. the ".tga"/toon check that lands here too):
        // 0x49189C..0x4918FC
        device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTexture(1, sub->FindTexture(mainPath));
    }

    // Sphere field (PMD): 0x7FF7CB4D74CB..0x7FF7CB4D755C + shared tail
    // LABEL_11 (0x7FF7CB4D70AD).  The COLOROP test at 0x7FF7CB4D750F..0x7FF7CB4D753D
    // keeps MODULATE(4) only when the path contains ".sph"/".SPH" (setnz on
    // both wcsstr results, or'd, jnz skips the lea r9d,[rdx+5]=7) and selects
    // ADD(7) otherwise - ".spa" and every other suffix alike.  0x7FF7CB4D7556
    // then binds the half-texel matrix to TEXTURE2 ahead of the COUNT2/TCI
    // tail.  With no sphere texture the original ONLY disables stage 2
    // COLOROP - TCI/TF keep their InitRenderStates values.
    if (model->physicsMode != 2) {
        if (spherePath[0] != L'\0') {
            device->SetTextureStageState(
                2, D3DTSS_COLOROP,
                ContainsTextureMarker(spherePath, L".sph", L".SPH") ? D3DTOP_MODULATE : D3DTOP_ADD);
            const Matrix halfTexel = HalfTexelMatrix();
            device->SetTransform(D3DTS_TEXTURE2, reinterpret_cast<const D3DMATRIX*>(&halfTexel));
            device->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
            device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 0x10000);
            device->SetTexture(2, sub->FindTexture(spherePath));
        }
    }

    // Toon stage 0 (LABEL_46): 0x491E41..0x492163
    Matrix toonTransform;
    BuildToonTransform(app, &toonTransform);
    device->SetTransform(D3DTS_TEXTURE0, reinterpret_cast<const D3DMATRIX*>(&toonTransform));
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0x10000);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTexture(0, ToonTexture(app, sub, model, record));
}

// Loop-tail stage-1 reset for ".sp*" main paths: 0x4925CE..0x4925E5.
void ResetSphereStageAfterDraw(IDirect3DDevice9* device, const mdl::ModelMaterialRecord& record) {
    const wchar_t* mainPath = record.texturePath;
    if (ContainsTextureMarker(mainPath, L".sp", L".SP")) {
        device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
    }
}

bool ContainsTextureMarker(const wchar_t* value, const wchar_t* lower, const wchar_t* upper) {
    return value != nullptr && (wcsstr(value, lower) != nullptr || wcsstr(value, upper) != nullptr);
}

void SetEffectColor(ID3DXEffect* effect, const char* name, const float source[4]) {
    float value[4] = {source[0], source[1], source[2], source[3]};
    for (float& channel : value)
        channel = std::min(channel, 1.0f);
    fx::SetFloatArray(effect, name, value, 4);
}

void SelectPmxTechnique(D3DRenderer* sub, IDirect3DDevice9* device, ID3DXEffect* effect,
                        const mdl::ModelMaterialRecord& record) {
    const wchar_t* mainPath = record.texturePath;
    const wchar_t* spherePath = record.spherePath;
    IDirect3DTexture9* mainTexture = sub->FindTexture(mainPath);
    const unsigned char sphereMode = record.sphereMode;

    device->SetTexture(1, mainTexture);
    device->SetTexture(2, nullptr);
    if (mainTexture != nullptr) {
        IDirect3DTexture9* sphereTexture = sphereMode != 0 && spherePath[0] != L'\0'
                                               ? sub->FindTexture(spherePath)
                                               : nullptr;
        if (sphereTexture != nullptr) {
            device->SetTexture(2, sphereTexture);
            if (sphereMode == 1 || sphereMode == 2) {
                fx::SetTechnique(effect, "BShadowSphiaTextureTec");
                fx::SetBool(effect, "spadd", sphereMode == 2);
            } else if (sphereMode == 3) {
                fx::SetTechnique(effect, "BShadowTextureTexCd2Tec");
            } else {
                fx::SetTechnique(effect, "BShadowTextureTec");
            }
        } else {
            fx::SetTechnique(effect, "BShadowTextureTec");
        }
        return;
    }

    IDirect3DTexture9* sphereTexture =
        sphereMode != 0 && spherePath[0] != L'\0' ? sub->FindTexture(spherePath) : nullptr;
    if (sphereTexture == nullptr) {
        fx::SetTechnique(effect, "BufferShadowTec");
        return;
    }
    device->SetTexture(1, sphereTexture);
    if (sphereMode == 1 || sphereMode == 2) {
        fx::SetTechnique(effect, "BShadowSphiaTec");
        fx::SetBool(effect, "spadd", sphereMode == 2);
    } else if (sphereMode == 3) {
        fx::SetTechnique(effect, "BShadowTexCd2Tec");
    } else {
        fx::SetTechnique(effect, "BufferShadowTec");
    }
}

void SelectPmdTechnique(D3DRenderer* sub, IDirect3DDevice9* device, ID3DXEffect* effect,
                        const mdl::ModelMaterialRecord& record) {
    const wchar_t* mainPath = record.texturePath;
    const wchar_t* spherePath = record.spherePath;
    if (mainPath[0] == L'\0') {
        device->SetTexture(1, nullptr);
        device->SetTexture(2, nullptr);
        fx::SetTechnique(effect, "BufferShadowTec");
        return;
    }

    if (ContainsTextureMarker(mainPath, L".sph", L".SPH") ||
        ContainsTextureMarker(mainPath, L".spa", L".SPA")) {
        IDirect3DTexture9* sphereTexture = sub->FindTexture(mainPath);
        device->SetTexture(1, sphereTexture);
        device->SetTexture(2, nullptr);
        if (sphereTexture != nullptr) {
            fx::SetTechnique(effect, "BShadowSphiaTec");
            fx::SetBool(effect, "spadd", ContainsTextureMarker(mainPath, L".spa", L".SPA") ? 1 : 0);
        } else {
            fx::SetTechnique(effect, "BufferShadowTec");
        }
        return;
    }

    IDirect3DTexture9* mainTexture = sub->FindTexture(mainPath);
    device->SetTexture(1, mainTexture);
    device->SetTexture(2, nullptr);
    if (mainTexture == nullptr) {
        fx::SetTechnique(effect, "BufferShadowTec");
        return;
    }
    IDirect3DTexture9* sphereTexture =
        spherePath[0] != L'\0' ? sub->FindTexture(spherePath) : nullptr;
    if (sphereTexture != nullptr) {
        device->SetTexture(2, sphereTexture);
        fx::SetTechnique(effect, "BShadowSphiaTextureTec");
        fx::SetBool(effect, "spadd", ContainsTextureMarker(spherePath, L".spa", L".SPA") ? 1 : 0);
    } else {
        fx::SetTechnique(effect, "BShadowTextureTec");
    }
}

void ConfigureEffectMaterial(MMDApp* app, D3DRenderer* sub, IDirect3DDevice9* device,
                             ID3DXEffect* effect, const mdl::ModelRecord* model,
                             const mdl::ModelMaterialRecord& record, UINT materialIndex) {
    const float alpha = record.diffuse[3];
    const float diffuse[4] = {record.diffuse[0], record.diffuse[1], record.diffuse[2], alpha};
    const float ambient[4] = {record.diffuseMirror[0], record.diffuseMirror[1],
                              record.diffuseMirror[2], alpha};
    const float emissive[4] = {record.ambient[0], record.ambient[1], record.ambient[2], alpha};
    const float specular[4] = {record.specular[0], record.specular[1], record.specular[2], alpha};
    const D3DCOLORVALUE& lightAmbient = app->SceneLight().Ambient;
    const float edge[4] = {ambient[0] * lightAmbient.r + emissive[0],
                           ambient[1] * lightAmbient.g + emissive[1],
                           ambient[2] * lightAmbient.b + emissive[2], alpha};
    SetEffectColor(effect, "EgColor", edge);
    SetEffectColor(effect, "MatDifColor", diffuse);
    SetEffectColor(effect, "MatAmbColor", ambient);
    SetEffectColor(effect, "MatEmsColor", emissive);
    SetEffectColor(effect, "MatSpcColor", specular);

    float toon[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ToonTexture(app, sub, model, record, toon);
    if (model->physicsMode == 2) {
        const mdl::MaterialMorphChannels& add =
            model->materialMorphPools.additive[materialIndex].channels;
        const mdl::MaterialMorphChannels& mul =
            model->materialMorphPools.multiplicative[materialIndex].channels;
        for (int i = 0; i < 3; ++i)
            toon[i] = toon[i] * mul.toonTint[i] + add.toonTint[i];
        toon[3] = add.toonTint[3] + mul.toonTint[3];
    }
    fx::SetFloatArray(effect, "ToonColor", toon, 4);

    const D3DCOLORVALUE& lightSpecular = app->SceneLight().Specular;
    float litSpecular[4] = {specular[0] * lightSpecular.r, specular[1] * lightSpecular.g,
                            specular[2] * lightSpecular.b, record.specularPower};
    if (litSpecular[3] == 0.0f)
        litSpecular[3] = 0.1f;
    fx::SetFloatArray(effect, "SpcColor", litSpecular, 4);

    const float one[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (model->physicsMode == 2) {
        const mdl::MaterialMorphChannels& add =
            model->materialMorphPools.additive[materialIndex].channels;
        const mdl::MaterialMorphChannels& mul =
            model->materialMorphPools.multiplicative[materialIndex].channels;
        fx::SetFloatArray(effect, "TexCAdd", add.textureTint, 4);
        fx::SetFloatArray(effect, "TexCMul", mul.textureTint, 4);
        fx::SetFloatArray(effect, "SphCAdd", add.sphereTint, 4);
        fx::SetFloatArray(effect, "SphCMul", mul.sphereTint, 4);
        SelectPmxTechnique(sub, device, effect, record);
    } else {
        fx::SetFloatArray(effect, "TexCAdd", zero, 4);
        fx::SetFloatArray(effect, "TexCMul", one, 4);
        fx::SetFloatArray(effect, "SphCAdd", zero, 4);
        fx::SetFloatArray(effect, "SphCMul", one, 4);
        SelectPmdTechnique(sub, device, effect, record);
    }
}

bool HasModelGeometry(const mdl::ModelRecord* model) {
    return model && model->loadComplete && model->materials && model->vertexBuffer &&
           model->indexBuffer;
}

template <typename Draw> void ForEachMaterial(mdl::ModelRecord& model, Draw draw) {
    UINT firstIndex = 0;
    for (UINT i = 0; i < model.materialCount; ++i) {
        const auto& material = model.materials[i];
        const UINT count = material.faceVertexCount;
        model.currentMaterial = i;
        if (count != 0)
            draw(material, firstIndex, count / 3);
        firstIndex += count;
    }
    model.currentMaterial = UINT32_MAX;
}

void DrawSurface(IDirect3DDevice9* device, const mdl::ModelRecord& model, UINT firstIndex,
                 UINT primitiveCount) {
    const auto format = mdl::ModelVertexFormat(model.pmxAdditionalUvCount);
    device->SetFVF(format.fvf);
    device->SetStreamSource(0, model.vertexBuffer, 0, format.stride);
    device->SetIndices(model.indexBuffer);
    mme::DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, model.vertexCount, firstIndex,
                              primitiveCount);
}

void SetAlphaBlend(IDirect3DDevice9* device) {
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
}

} // namespace

void DrawModelMaterials(MMDApp* app, mdl::ModelRecord* model) {
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    if (!device || !HasModelGeometry(model))
        return;

    const auto format = mdl::ModelVertexFormat(model->pmxAdditionalUvCount);
    device->SetRenderState(D3DRS_LIGHTING, TRUE);
    const Matrix halfTexel = HalfTexelMatrix();
    device->SetTransform(D3DTS_TEXTURE1, reinterpret_cast<const D3DMATRIX*>(&halfTexel));

    ForEachMaterial(*model, [&](const mdl::ModelMaterialRecord& record, UINT firstIndex,
                                UINT primitiveCount) {
        D3DMATERIAL9 material;
        std::memcpy(&material, &record, sizeof(material));
        if (model->displayState != 0)
            material.Diffuse.a = 0.5f;

        SetAlphaBlend(device);
        ConfigureMaterialStages(app, renderer, device, model, record);
        device->SetFVF(format.fvf);
        bool captured = false;
        const auto draw = [&]() {
            device->SetStreamSource(0, model->vertexBuffer, 0, format.stride);
            device->SetIndices(model->indexBuffer);
            if (!captured) {
                DumpMaterialState(app, device, model, record, model->currentMaterial, firstIndex);
                captured = true;
            }
            mme::DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, model->vertexCount,
                                      firstIndex, primitiveCount);
        };

        const bool transparent = material.Diffuse.a < 1.0f;
        if (model->additiveBlend != 0) {
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            device->SetMaterial(&material);
            if (transparent) {
                device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
                draw();
                device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
            }
            draw();
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        } else if (transparent || (model->physicsMode == 2 && (record.flags & 1) != 0)) {
            SetAlphaBlend(device);
            device->SetMaterial(&material);
            device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            draw();
            device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        } else {
            device->SetMaterial(&material);
            draw();
        }
        ResetSphereStageAfterDraw(device, record);
    });
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
}

void DrawModelEffectMaterials(MMDApp* app, mdl::ModelRecord* model) {
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    auto* effect = renderer->effect;
    if (!device || !effect || !HasModelGeometry(model))
        return;

    const bool pmx = model->physicsMode == 2;
    ForEachMaterial(
        *model, [&](const mdl::ModelMaterialRecord& record, UINT firstIndex, UINT primitiveCount) {
            const bool doubleSided = pmx && (record.flags & 1) != 0;
            device->SetRenderState(D3DRS_CULLMODE,
                                   record.diffuse[3] >= 1.0f || pmx ? D3DCULL_CCW : D3DCULL_NONE);
            device->SetRenderState(D3DRS_DESTBLEND,
                                   model->additiveBlend ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
            if (doubleSided)
                device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);

            // MME reads the last fixed-function material while the effect supplies its own colors.
            ConfigureEffectMaterial(app, renderer, device, effect, model, record,
                                    model->currentMaterial);
            UINT passes = 0;
            fx::Begin(effect, &passes);
            const bool receivesShadow = !pmx || (record.flags & 8) != 0;
            device->SetTexture(0, receivesShadow ? renderer->hdrTexture : renderer->spriteTexture);
            fx::BeginPass(effect, 0);
            DrawSurface(device, *model, firstIndex, primitiveCount);
            fx::EndPass(effect);
            fx::End(effect);
            if (doubleSided)
                device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        });
}

void DrawModelShadowCasters(MMDApp* app, mdl::ModelRecord* model) {
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    auto* effect = renderer->effect;
    if (!device || !effect || !HasModelGeometry(model))
        return;

    const bool pmx = model->physicsMode == 2;
    ForEachMaterial(
        *model, [&](const mdl::ModelMaterialRecord& record, UINT firstIndex, UINT primitiveCount) {
            if (pmx && (record.edgeColor[3] <= 0.0f || (record.flags & 4) == 0))
                return;
            if (record.diffuse[3] == 0.98f)
                return;

            device->SetRenderState(D3DRS_CULLMODE, record.doubleSided ? D3DCULL_NONE : D3DCULL_CCW);
            fx::BeginPass(effect, 0);
            DrawSurface(device, *model, firstIndex, primitiveCount);
            fx::EndPass(effect);
        });
}

void DrawModelEdgeGeometry(MMDApp* app, mdl::ModelRecord* model, bool projectedShadow) {
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    if (!device || !model || !model->loadComplete || model->displayState != 0 ||
        !model->vertexBuffer2 || !model->indexBuffer || !model->materials)
        return;

    const bool pmx = model->physicsMode == 2;
    const bool useEdgeColor = pmx && renderer->postProcessEnabled;
    ForEachMaterial(
        *model, [&](const mdl::ModelMaterialRecord& record, UINT firstIndex, UINT primitiveCount) {
            if (projectedShadow) {
                if (pmx && (record.flags & 2) == 0)
                    return;
                if (useEdgeColor && record.edgeColor[3] <= 0.0f)
                    return;
            } else {
                if (!record.doubleSided)
                    return;
                if (useEdgeColor) {
                    fx::EndPass(renderer->effect);
                    fx::SetFloatArray(renderer->effect, "EgColor", record.edgeColor, 4);
                    fx::BeginPass(renderer->effect, 0);
                }
            }
            device->SetFVF(mdl::kEdgeFormat.fvf);
            device->SetStreamSource(0, model->vertexBuffer2, 0, mdl::kEdgeFormat.stride);
            device->SetIndices(model->indexBuffer);
            mme::DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, model->vertexCount,
                                      firstIndex, primitiveCount);
        });
}

namespace {

mdl::ModelRecord* ModelInDrawOrder(MMDApp* app, int order) {
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app->ModelSlot(slot);
        if (model && model->comboSelIndex == order)
            return model;
    }
    return nullptr;
}

void DrawModelsProjectedShadow(MMDApp* app) {
    for (int order = 0; order < kModelSlotCount; ++order) {
        auto* model = ModelInDrawOrder(app, order);
        if (!model)
            continue;
        app->ActiveRenderObject() = model;
        DrawModelEdgeGeometry(app, model, true);
        app->ActiveRenderObject() = nullptr;
    }
}

void RenderProjectedGroundShadowPass(MMDApp* app, IDirect3DDevice9* device,
                                     const D3DXMATRIX& frameWorld) {
    const float* light = app->LightDirection();
    if (!app->GroundShadowEnabled() || (!app->PlaybackActive() && !app->UsesViewportTool()) ||
        light[1] >= 0.0f)
        return;

    // Project onto y = 0.1 in scene coordinates before applying the camera.
    D3DXMATRIX projected(D3DMATRIX{});
    projected._11 = projected._33 = projected._44 = 1.0f;
    projected._21 = -(light[0] / light[1]);
    projected._23 = -(light[2] / light[1]);
    projected._42 = 0.1f;
    D3DXMatrixMultiply(&projected, &projected, &frameWorld);
    device->SetTransform(D3DTS_WORLD, &projected);
    app->ActiveRenderPass() = AccessoryRenderPass::ProjectedGroundShadow;
    RenderAccessoriesProjectedGroundShadowGeometry(app);
    DrawModelsProjectedShadow(app);
    device->SetTransform(D3DTS_WORLD, &frameWorld);
}

void SetProjectedStencil(D3DRenderer* sub, IDirect3DDevice9* device, bool projectedPass) {
    if (sub->d3dInitialized == 0)
        return;
    device->SetRenderState(D3DRS_STENCILFUNC, projectedPass ? D3DCMP_GREATER : D3DCMP_ALWAYS);
    device->SetRenderState(D3DRS_STENCILREF, projectedPass ? 2 : 1);
    device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
}

void BeginProjectedShadowPass(D3DRenderer* sub, IDirect3DDevice9* device) {
    // Original frame trace: NORMALIZENORMALS is cleared by the preceding
    // accessory pass, then the projected geometry uses stencil value 2,
    // no culling, and strict depth comparison. The x64 pass preamble
    // (0x7FF7CB4C0319..0x7FF7CB4C0402) does not write ALPHABLENDENABLE: the accessory
    // projection loop rewrites blending per accessory, then its tail rewrites it from the transparent-ground-shadow toggle.
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    SetProjectedStencil(sub, device, true);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS);
    device->SetTexture(0, nullptr);
}

void RestoreModelMaterialPass(MMDApp* app, D3DRenderer* sub, IDirect3DDevice9* device) {
    // Fixed-frame restore, x64 sub_7FF7CB4BFB20 @0x7FF7CB4C07B0..0x7FF7CB4C0875
    // (FILLMODE -> stencil trio -> CULLMODE -> ZFUNC; port collapses the
    // FILLMODE/stencil order).  The effect frame no longer routes through
    // here: sub_7FF7CB4C1E60 defers CULLMODE/ZFUNC past the fx::Set block and
    // adds ALPHABLENDENABLE, so RenderModelsEffect spells its restore inline.
    SetProjectedStencil(sub, device, false);
    device->SetRenderState(
        D3DRS_FILLMODE, app->WireframeRenderingEnabled() == 0 ? D3DFILL_SOLID : D3DFILL_WIREFRAME);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
}

void DrawModelOutlines(MMDApp* app, bool effectEdge) {
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    ID3DXEffect* effect = sub->effect;
    UINT passes = 0;
    if (effectEdge) {
        if (effect == nullptr)
            return;
        fx::SetTechnique(effect, "ColorRenderTec");
        fx::Begin(effect, &passes);
    }
    for (int order = 0; order < kModelSlotCount; ++order) {
        auto* model = ModelInDrawOrder(app, order);
        if (!model || model->edgeScale <= 0.0f || model->additiveBlend != 0)
            continue;
        if (!app->PlaybackActive() && !app->UsesViewportTool())
            continue;
        if (effectEdge && app->ModelNonDisplayMode() != 0)
            continue;
        app->ActiveRenderObject() = model;
        if (effectEdge) {
            const float edge[4] = {app->ModelOutlineColorRed() * (1.0f / 256.0f),
                                   app->ModelOutlineColorGreen() * (1.0f / 256.0f),
                                   app->ModelOutlineColorBlue() * (1.0f / 256.0f), 1.0f};
            fx::SetFloatArray(effect, "EgColor", edge, 4);
            fx::BeginPass(effect, 0);
        }
        DrawModelEdgeGeometry(app, model, false);
        if (effectEdge)
            fx::EndPass(effect);
        app->ActiveRenderObject() = nullptr;
    }
    if (effectEdge) {
        fx::End(effect);
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
    }
}

void DrawGroundGeometry(MMDApp* app, IDirect3DDevice9* device) {
    if (app->GroundGridEnabled() == 0)
        return;
    auto* vb = app->GroundGridVertices();
    auto* ib = app->GroundGridIndices();
    if (vb != nullptr && ib != nullptr) {
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetTexture(0, nullptr);
        device->SetFVF(mdl::kEdgeFormat.fvf);
        device->SetStreamSource(0, vb, 0, mdl::kEdgeFormat.stride);
        device->SetIndices(ib);
        mme::DrawIndexedPrimitive(device, D3DPT_LINELIST, 0, 0, 90, 0, 45);
    }

    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    D3DRenderer* sub = app->Renderer();
    const bool stencil = sub != nullptr && sub->d3dInitialized != 0;
    if (stencil)
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    auto* plane = app->GroundPlaneVertices();
    if (plane != nullptr) {
        device->SetStreamSource(0, plane, 0, 16);
        device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        mme::DrawPrimitive(device, D3DPT_TRIANGLELIST, 0, 2);
    }
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    if (stencil)
        device->SetRenderState(D3DRS_STENCILENABLE, TRUE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
}

void DrawPreModelQuad(IDirect3DDevice9* device, IDirect3DTexture9* texture,
                      IDirect3DVertexBuffer9* vertices) {
    if (texture == nullptr || vertices == nullptr)
        return;
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetTexture(0, texture);
    device->SetStreamSource(0, vertices, 0, 28);
    device->SetFVF(324);
    // Both original background quads use DrawPrimitive(TRIANGLELIST, 0, 2) (image
    // 0x7FF7CB4BFD24 / AVI 0x7FF7CB4BFDFA: edx=4, r8d=0, r9d=2, six-vertex LIST
    // layout); STRIP consumes only four vertices and misses half the image.
    mme::DrawPrimitive(device, D3DPT_TRIANGLELIST, 0, 2);
    device->SetRenderState(D3DRS_ZENABLE, TRUE);
}

void DrawPreModelQuads(MMDApp* app, IDirect3DDevice9* device) {
    if (app->PictureBackgroundEnabled() != 0) {
        DrawPreModelQuad(device, app->PictureBackgroundTexture(), app->PictureOverlayVertices());
    }
    if (app->AviBackgroundEnabled() == 1) {
        DrawPreModelQuad(device, app->AviBackgroundTexture(), app->AviOverlayVertices());
    }
}

} // namespace

bool UseEffectModelRenderer(MMDApp* app) {
    return (app->PlaybackActive() || app->UsesViewportTool()) &&
           app->state.selfShadowMode > 0 && app->state.selfShadowEnabled;
}

void RenderModelsFixed(MMDApp* app, const D3DMATRIX& frameWorld) {
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    // x64 frame head 0x7FF7CB4BFC08 issues only SetTextureStageState(2, TEXCOORDINDEX,
    // 0x10000) (= D3DTSS_TCI_CAMERASPACENORMAL, the original immediate, written literally as in accessory.cpp):
    // it does not unbind texture 2 or write COLOROP/TTF. Full sphere-map stage teardown
    // remains inside ConfigureMaterialStages' per-material loop (per-material behavior at 0x491470..).
    //
    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 0x10000);
    if (sub->d3dInitialized != 0) {
        device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
        device->SetRenderState(D3DRS_STENCILREF, 1);
        device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
    }
    DrawPreModelQuads(app, device);
    DrawGroundGeometry(app, device);
    // FILLMODE follows the background image/AVI quads and ground: x64 sub_7FF7CB4BFB20 first draws
    // the background quads (0x7FF7CB4BFC74 image / 0x7FF7CB4BFD4A AVI), then ground
    // (0x7FF7CB4BFE20), then writes RS(8) according to the wireframe toggle at 0x7FF7CB4BFE88..0x7FF7CB4BFEA8,
    // immediately followed by RS(137)=1; backgrounds and ground remain solid in wireframe mode.
    device->SetRenderState(
        D3DRS_FILLMODE, app->WireframeRenderingEnabled() == 0 ? D3DFILL_SOLID : D3DFILL_WIREFRAME);
    device->SetRenderState(D3DRS_LIGHTING, TRUE);

    const int accessorySplit = std::max(0, std::min(app->AccessoryRenderSplitOrder(), 255));
    RenderAccessoriesFixedRange(app, 0, accessorySplit);
    BeginProjectedShadowPass(sub, device);
    RenderProjectedGroundShadowPass(app, device, frameWorld);
    RestoreModelMaterialPass(app, sub, device);

    const bool materialCapture = BeginMaterialStateCapture();
    for (int order = 0; order < kModelSlotCount; ++order) {
        auto* model = ModelInDrawOrder(app, order);
        if (!model)
            continue;
        app->ActiveRenderObject() = model;
        app->ActiveRenderPass() = AccessoryRenderPass::FixedFunction;
        DrawModelMaterials(app, model);
        app->ActiveRenderObject() = nullptr;
    }
    if (materialCapture)
        EndMaterialStateCapture();

    // Edge preamble, x64 sub_7FF7CB4BFB20 @0x7FF7CB4C0930..0x7FF7CB4C09C8
    // (inside the wireframe gate): pass=4, SetTexture(0,null),
    // LIGHTING(137)=FALSE, ALPHABLENDENABLE(27)=TRUE, CULLMODE(22)=CW(2),
    // ZFUNC(23)=LESS(2); then the model walk.
    if (app->WireframeRenderingEnabled() == 0) {
        app->ActiveRenderPass() = AccessoryRenderPass::ModelOutline;
        device->SetTexture(0, nullptr);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
        device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS);
        DrawModelOutlines(app, false);
    }
    // Second accessory range preamble, x64 0x7FF7CB4C0A87..0x7FF7CB4C0B89 -
    // runs unconditionally (wireframe-on jumps straight here from the gate):
    // pass=1, CULLMODE=CCW(3), ZFUNC=LESSEQUAL(4), LIGHTING=TRUE,
    // stage-0 passthrough reset, wrap samplers, then ALPHABLENDENABLE=TRUE.
    app->ActiveRenderPass() = AccessoryRenderPass::FixedFunction;
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_LIGHTING, TRUE);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    RenderAccessoriesFixedRange(app, accessorySplit, 255);
    // Frame tail, x64 sub_7FF7CB4BFB20 @0x7FF7CB4C0FC3/0x7FF7CB4C0FE3:
    // DESTBLEND(20)=INVSRCALPHA then FILLMODE(8)=SOLID.  No ZENABLE write
    // here in the original.
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    app->ActiveRenderPass() = AccessoryRenderPass::None;
}

namespace {

void BindModelProjections(ID3DXEffect& effect, const MMDApp& app) {
    effect.SetMatrix("matWorldViewProj", &app.WorldViewProjection());
    effect.SetMatrix("matLightViewProj", &app.LightViewProjection());
}

void BindSceneParameters(ID3DXEffect& effect, MMDApp& app, const D3DXMATRIX& frameWorld) {
    const float* direction = app.LightDirection();
    D3DXVECTOR3 light(direction[0], direction[1], direction[2]);
    D3DXVec3Normalize(&light, &light);
    const float lightDir[] = {light.x, light.y, light.z, 1.0f};

    D3DXMATRIX inverse(frameWorld);
    D3DXMatrixInverse(&inverse, nullptr, &inverse);
    const D3DXVECTOR3 eye(app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance());
    D3DXVECTOR4 place;
    D3DXVec3Transform(&place, &eye, &inverse);
    place.w = 1.0f;
    effect.SetFloatArray("LightDir", lightDir, 4);
    effect.SetFloatArray("Place", &place.x, 4);
    BindModelProjections(effect, app);
    effect.SetMatrix("matRotate", &app.ViewRotationTransform());
}

} // namespace

void RenderModelsEffect(MMDApp* app, const D3DMATRIX& frameWorld) {
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    ID3DXEffect* effect = sub->effect;
    if (!effect) {
        RenderModelsFixed(app, frameWorld);
        return;
    }

    DrawPreModelQuads(app, device);
    DrawGroundGeometry(app, device);
    BindSceneParameters(*effect, *app, frameWorld);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(
        D3DRS_FILLMODE, app->WireframeRenderingEnabled() == 0 ? D3DFILL_SOLID : D3DFILL_WIREFRAME);
    device->SetRenderState(D3DRS_LIGHTING, TRUE);

    const int accessorySplit = std::max(0, std::min(app->AccessoryRenderSplitOrder(), 255));
    RenderAccessoriesEffectRange(app, 0, accessorySplit);
    BeginProjectedShadowPass(sub, device);
    RenderProjectedGroundShadowPass(app, device, frameWorld);
    SetProjectedStencil(sub, device, false);
    device->SetRenderState(
        D3DRS_FILLMODE, app->WireframeRenderingEnabled() == 0 ? D3DFILL_SOLID : D3DFILL_WIREFRAME);
    device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
    device->SetTexture(0, sub->hdrTexture);
    // The leading accessories leave their local projections in the effect.
    BindModelProjections(*effect, *app);
    fx::SetBool(effect, "transp", app->state.characterTransparentMode != 0);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);

    for (int order = 0; order < kModelSlotCount; ++order) {
        auto* model = ModelInDrawOrder(app, order);
        if (!model || app->ModelNonDisplayMode() != 0)
            continue;
        app->ActiveRenderObject() = model;
        if (model->shadowEnabled) {
            app->ActiveRenderPass() = AccessoryRenderPass::Effect;
            DrawModelEffectMaterials(app, model);
        } else {
            app->ActiveRenderPass() = AccessoryRenderPass::FixedFunction;
            DrawModelMaterials(app, model);
        }
        app->ActiveRenderObject() = nullptr;
    }
    fx::SetBool(effect, "transp", 0);
    // x64 sub_7FF7CB4C1E60 @0x7FF7CB4C3711: ALPHABLENDENABLE=TRUE is set
    // before the wireframe gate, so blending stays on when the edge pass
    // is skipped.  The gate jumps straight to the restore sequence
    // (@0x7FF7CB4C395D); this preamble has no ZFUNC write - the edge
    // geometry keeps the LESSEQUAL comparison restored earlier, and the
    // edge draw itself (sub_7FF7CB4D82A0) sets no comparison state.
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    if (app->WireframeRenderingEnabled() == 0) {
        app->ActiveRenderPass() = AccessoryRenderPass::ModelOutline;
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
        DrawModelOutlines(app, true);
    }
    // Restore sequence, x64 0x7FF7CB4C395D..0x7FF7CB4C3A3C (unconditional;
    // the wireframe gate enters here directly): CULLMODE=CCW(3),
    // ZFUNC=LESSEQUAL(4), LIGHTING=TRUE, then the same stage-0 passthrough
    // reset and wrap samplers as the fixed frame.  No trailing
    // ALPHABLENDENABLE here - it was already set before the gate.
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_LIGHTING, TRUE);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    RenderAccessoriesEffectRange(app, accessorySplit, 255);
    // Frame tail, x64 sub_7FF7CB4C1E60 @0x7FF7CB4C461F/0x7FF7CB4C463D (after
    // the accessory-light restore SetLight at 0x7FF7CB4C4601):
    // DESTBLEND(20)=INVSRCALPHA then FILLMODE(8)=SOLID - the same closing
    // pair as the fixed frame (0x7FF7CB4C0FC3/0x7FF7CB4C0FE3) - and nothing
    // else.  The accessory loop (cmp r12d,0FFh @0x7FF7CB4C458C) drops
    // straight into the light update and the two render states; there is no
    // trailing shader clear, no SetTexture(0,null) and no texture-stage
    // teardown anywhere in the tail (2026-09-14 verdict).  The only
    // SetVertexShader/SetPixelShader(nullptr) pairs of this frame live in
    // DrawModelOutlines' wireframe-gated fx::End block and the per-accessory
    // effect tails; the previous port-only cascade teardown is removed.
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    app->ActiveRenderPass() = AccessoryRenderPass::None;
}

namespace {

D3DXMATRIX WorldViewProjection(const D3DXMATRIX& world, const D3DXMATRIX& view,
                               const D3DXMATRIX& projection) {
    D3DXMATRIX worldView, result;
    D3DXMatrixMultiply(&worldView, &world, &view);
    D3DXMatrixMultiply(&result, &worldView, &projection);
    return result;
}

struct ShadowProjection {
    float scale;
    float perspective;
    float offset;
};

ShadowProjection ShadowProfile(float slope, float distance, bool modeOne) {
    // Both shadow modes taper the projection as the light approaches the view axis.
    if (slope < -0.9f || slope > 0.9f) {
        const float edge = 1.0f - std::fabs(slope);
        return {distance, edge, -edge};
    }
    if (slope < -0.8f) {
        const float offset = slope * -9.0f - 8.2f;
        if (modeOne)
            return {((slope - 0.1f) * 10.0f + 10.0f) * distance + distance,
                    slope * 4.0f + 3.7f, offset};
        return {(slope * 20.0f + 19.0f) * distance, slope * 9.0f + 8.2f, offset};
    }
    if (slope > 0.8f) {
        const float offset = slope * 9.0f - 8.2f;
        if (modeOne)
            return {(10.0f - (slope + 0.1f) * 10.0f) * distance + distance,
                    3.7f - slope * 4.0f, offset};
        return {(19.0f - slope * 20.0f) * distance, 8.2f - slope * 9.0f, offset};
    }
    return {modeOne ? distance + distance : distance * 3.0f, modeOne ? 0.5f : 1.0f, -1.0f};
}

D3DXMATRIX BuildLightViewProjection(MMDApp& app, const D3DXMATRIX& world, ID3DXEffect& effect) {
    const D3DXVECTOR3 target(app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance());
    const auto& light = app.SceneLight().Direction;
    const D3DXVECTOR3 eye(target.x - light.x * 50.0f, target.y - light.y * 50.0f,
                          target.z - light.z * 50.0f);
    const D3DXVECTOR3 up(0.0f, 0.0f, 1.0f);
    D3DXMATRIX view;
    D3DXMatrixLookAtLH(&view, &eye, &target, &up);

    D3DXVECTOR3 direction(light.x, light.y, light.z);
    D3DXVec3Normalize(&direction, &direction);
    // Dot product with the camera's negative Z axis in view space.
    const float slope = (direction.y * up.y + direction.x * up.x) - direction.z * up.z;
    const float distance = app.ShadowDistance();
    const bool modeOne = app.SelfShadowMode() == 1;
    const auto profile = ShadowProfile(slope, distance, modeOne);
    effect.SetBool("parthf", !modeOne);

    D3DXMATRIX projection(D3DMATRIX{});
    projection._11 = projection._22 = profile.scale;
    projection._33 = distance * 0.15f;
    projection._44 = 1.0f;
    D3DXMATRIX shadow = WorldViewProjection(world, view, projection);

    // Apply the perspective warp in [-1, 1] depth and return to D3D depth in [0, 1].
    D3DXMATRIX transform;
    D3DXMatrixScaling(&transform, 1.0f, 1.0f, 2.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixTranslation(&transform, 0.0f, 0.0f, -1.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixIdentity(&transform);
    transform._24 = profile.perspective;
    transform._42 = profile.offset;
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixTranslation(&transform, 0.0f, 0.0f, 1.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixScaling(&transform, 1.0f, 1.0f, 0.5f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    return shadow;
}

bool PrepareShadowTargets(D3DRenderer& renderer) {
    if (!EnsureShadowTexture(renderer) || !EnsureShadowSurfaces(renderer))
        return false;
    auto* device = renderer.device;
    if (!renderer.backbufferSurface &&
        FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &renderer.backbufferSurface)))
        return false;
    if (!renderer.depthStencilSurface &&
        FAILED(device->GetDepthStencilSurface(&renderer.depthStencilSurface)))
        return false;
    return true;
}

} // namespace

void RenderShadowMap(MMDApp* app, const FrameTransforms& frame) {
    auto* sub = app->Renderer();
    auto* device = sub->device;
    auto* effect = sub->effect;
    if (!device || !effect || !PrepareShadowTargets(*sub))
        return;

    D3DVIEWPORT9 oldViewport;
    if (FAILED(device->GetViewport(&oldViewport)))
        return;
    const UINT width = sub->renderTargetWidth;
    const UINT height = sub->renderTargetHeight;
    fx::SetTechnique(effect, "ZValuePlotTec");
    device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 2);
    if (FAILED(device->SetRenderTarget(0, sub->shadowSurface)))
        return;
    if (FAILED(device->SetDepthStencilSurface(sub->shadowDepthSurface))) {
        device->SetRenderTarget(0, sub->backbufferSurface);
        device->SetViewport(&oldViewport);
        return;
    }
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFFu, 1.0f, 0);
    device->SetTexture(0, nullptr);
    D3DVIEWPORT9 shadowViewport{0, 0, width, height, 0.0f, 1.0f};
    device->SetViewport(&shadowViewport);

    D3DXMATRIX projection(D3DMATRIX{});
    device->GetTransform(D3DTS_PROJECTION, &projection);
    app->LightViewProjection() = BuildLightViewProjection(*app, frame.world, *effect);

    UINT passes = 0;
    app->ActiveRenderPass() = AccessoryRenderPass::ModelEffect;
    if (SUCCEEDED(fx::Begin(effect, &passes))) {
        RenderAccessoriesShadow(app);
        effect->SetMatrix("matLightViewProj", &app->LightViewProjection());
        app->WorldViewProjection() = WorldViewProjection(frame.world, frame.view, projection);
        effect->SetMatrix("matWorldViewProj", &app->WorldViewProjection());
        // Shadow casters follow slot order, including models with duplicate display indices.
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            auto* model = app->ModelSlot(slot);
            if (model == nullptr || model->shadowEnabled == 0)
                continue;
            app->ActiveRenderObject() = model;
            DrawModelShadowCasters(app, model);
            app->ActiveRenderObject() = nullptr;
        }
        fx::End(effect);
    }
    app->ActiveRenderPass() = AccessoryRenderPass::None;
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    IDirect3DSurface9* targetSurface =
        sub->multisampleAvailable == 0 && app->RecordingWindow() != nullptr
            ? sub->captureSurface
            : sub->backbufferSurface;
    device->SetRenderTarget(0, targetSurface);
    device->SetDepthStencilSurface(sub->depthStencilSurface);
    device->SetViewport(&oldViewport);
    device->SetTransform(D3DTS_PROJECTION, &projection);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
}

} // namespace mikudancestudio
