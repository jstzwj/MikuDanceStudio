// material_bind.cpp - see material_bind.h
#include "material_bind.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>

#include "MMDExport.h"   // ExpGetPmdMaterial / ExpGetAcsMaterial
#include "mmhack_api.h"  // GetBlendMode / GetCurrentEffect

#include "effect_engine.h"
#include "emm_manager.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"       // MmeLogWrite (the name-table shape-error report)
#include "model_data.h"
#include "sas_exec.h"     // SasEffect/SasTechnique + the control list

namespace mme {

namespace {

// [0x18005ee60] FUN_18005ee60 - fixed-function edge-color read: requires the
// current FVF to be exactly 66 (D3DFVF_XYZ | D3DFVF_DIFFUSE), then walks
// index[start_index] of the bound index buffer and reads the DWORD at vertex
// offset +12 (the diffuse slot of that 16-byte XYZ+DIFFUSE layout). Ported
// with the standard device calls (GetIndices/GetStreamSource + Lock with
// D3DLOCK_READONLY|NOSYSLOCK = 0x1010, matching big-C 76042-76067). Returns
// 0 when the read is impossible.
unsigned int MmeReadVertexDiffuseColor(IDirect3DDevice9* device, int baseVertexIndex,
                                       int startIndex)
{
    if (device == nullptr) {
        return 0;
    }
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) ||
        fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE)) {   // [big-C 76036-76038] FVF != 66
        return 0;
    }
    IDirect3DIndexBuffer9* indexBuffer = nullptr;
    if (FAILED(device->GetIndices(&indexBuffer)) || indexBuffer == nullptr) {
        return 0;
    }
    D3DINDEXBUFFER_DESC indexDesc;
    memset(&indexDesc, 0, sizeof(indexDesc));
    indexBuffer->GetDesc(&indexDesc);            // buffer slot 0x68 [big-C 76046]
    if (indexDesc.Format != D3DFMT_INDEX16 && indexDesc.Format != D3DFMT_INDEX32) {
        indexBuffer->Release();
        return 0;
    }
    unsigned int indexStride =
        (indexDesc.Format == D3DFMT_INDEX32) ? 4u : 2u;   // [big-C 76047-76050]

    unsigned int vertexIndex = 0;
    {
        void* locked = nullptr;
        // Lock(start_index * stride, stride, &ptr, 0x1010) [big-C 76051-76052]
        if (FAILED(indexBuffer->Lock(static_cast<UINT>(startIndex) * indexStride,
                                     indexStride, &locked, 0x1010)) || locked == nullptr) {
            indexBuffer->Release();
            return 0;
        }
        if (indexStride == 4u) {
            vertexIndex = *static_cast<unsigned int*>(locked);       // [big-C 76055]
        } else {
            vertexIndex = *static_cast<unsigned short*>(locked);     // [big-C 76058]
        }
        indexBuffer->Unlock();                                       // [big-C 76060]
        indexBuffer->Release();
        indexBuffer = nullptr;
    }

    IDirect3DVertexBuffer9* vertexBuffer = nullptr;
    UINT streamOffset = 0;
    UINT streamStride = 0;
    if (FAILED(device->GetStreamSource(0, &vertexBuffer, &streamOffset, &streamStride)) ||
        vertexBuffer == nullptr || streamStride == 0) {
        if (vertexBuffer != nullptr) {
            vertexBuffer->Release();
        }
        return 0;
    }
    unsigned int value = 0;
    {
        void* locked = nullptr;
        // Lock(stride*vertex + base_vertex_index + offset, stride, 0x1010)
        // [big-C 76063-76066; the original adds base_vertex_index raw].
        UINT offset = streamOffset + streamStride * vertexIndex +
                      static_cast<UINT>(baseVertexIndex);
        if (FAILED(vertexBuffer->Lock(offset, streamStride, &locked, 0x1010)) ||
            locked == nullptr) {
            vertexBuffer->Release();
            return 0;
        }
        // [big-C 76067] v12[3]: the DWORD at vertex offset +12, the diffuse
        // slot of the FVF-66 (XYZ + DIFFUSE) vertex layout.
        value = static_cast<unsigned int*>(locked)[3];
        vertexBuffer->Unlock();
        vertexBuffer->Release();
    }
    return value;
}

void MmeD3DColorToFloat4(float out[4], unsigned int color)
{
    // D3DCOLOR (ARGB) -> (r, g, b, a) * 1/255 [DAT_1800b5af0].
    const float scale = 0.003921569f;
    out[0] = static_cast<float>(color & 0xff) * scale;
    out[1] = static_cast<float>((color >> 8) & 0xff) * scale;
    out[2] = static_cast<float>((color >> 16) & 0xff) * scale;
    out[3] = static_cast<float>((color >> 24) & 0xff) * scale;
}

// The fixed-function material composition of MME_BindMaterialParameter's
// default branch. Writes the requested 16-byte slice of the composed
// D3DMATERIAL9 into `out` (float4) and the Power into `power`.
void MmeComposeMaterialColor(ModelData* model, const RenderSnapshot& snap, int semantic,
                             float out[4], float* power)
{
    D3DMATERIAL9 material;
    memset(&material, 0, sizeof(material));

    int drawType = snap.draw_type;                       // snapshot+0x2c (raw)
    if (drawType == 1 || drawType == 3) {
        // device slot 400 = GetMaterial [big-C 74844]
        IDirect3DDevice9* device = model != nullptr ? model->device() : nullptr;
        if (device != nullptr) {
            device->GetMaterial(&material);
        }
        // [big-C 147-153] semantic 0x18 (Diffuse) on a kind==0 (accessory)
        // object during the draw-type-1 pass scales floats 0..2 (r,g,b) by
        // DAT_1800b5c20 (= 10.0f); the alpha is NOT scaled. UNCERTAIN
        // rationale; ported verbatim.
        if (semantic == 0x18 && model != nullptr && model->kind() == 0 &&
            drawType == 1) {
            material.Diffuse.r *= 10.0f;
            material.Diffuse.g *= 10.0f;
            material.Diffuse.b *= 10.0f;
        }
    } else if (drawType == 4) {
        // [big-C 156-160] the edge pass zeroes the material (0x44 memset)
        // then sets the Diffuse.a and Ambient.a slots to 1.0f.
        memset(&material, 0, sizeof(material));
        material.Diffuse.a = 1.0f;
        material.Ambient.a = 1.0f;
    } else {
        // [big-C 161-188] ExpGetAcsMaterial / ExpGetPmdMaterial(hostIndex,
        // subsetIndex). hostIndex lives at ModelData+0xf0 (the passKey
        // scratch, filled by MmeRefreshObjectPlan), subset at snapshot+0x28.
        int hostIndex = model != nullptr ? model->passPlanScratch().passKey : -1;
        int subset = snap.subset_index;
        if (model != nullptr && model->kind() == 0) {
            material = ExpGetAcsMaterial(hostIndex, subset);
            // [big-C 190-198] the accessory (kind==0) ExpGet path also scales
            // the Diffuse r,g,b by 10.0f for semantic 0x18, with no draw-type
            // restriction (the PMD path never scales).
            if (semantic == 0x18) {
                material.Diffuse.r *= 10.0f;
                material.Diffuse.g *= 10.0f;
                material.Diffuse.b *= 10.0f;
            }
        } else {
            material = ExpGetPmdMaterial(hostIndex, subset);
        }
    }

    // [big-C 189-218] slice selection:
    //   0x18 -> +0x00 Diffuse, 0x19 -> +0x10 Ambient, 0x1A -> +0x30 Emissive,
    //   0x1B -> +0x20 Specular (the switch's third block is +0x30, fourth
    //   is +0x20 - swapped relative to the D3DMATERIAL9 field order).
    switch (semantic) {
    case 0x18:
        out[0] = material.Diffuse.r; out[1] = material.Diffuse.g;
        out[2] = material.Diffuse.b; out[3] = material.Diffuse.a;
        break;
    case 0x19:
        out[0] = material.Ambient.r; out[1] = material.Ambient.g;
        out[2] = material.Ambient.b; out[3] = material.Ambient.a;
        break;
    case 0x1A:
        out[0] = material.Emissive.r; out[1] = material.Emissive.g;
        out[2] = material.Emissive.b; out[3] = material.Emissive.a;
        break;
    case 0x1B:
        out[0] = material.Specular.r; out[1] = material.Specular.g;
        out[2] = material.Specular.b; out[3] = material.Specular.a;
        break;
    default:
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        break;
    }
    *power = material.Power;
}

// [0x1800B2550] QI target in sub_180056C30: IID_IDirect3DTexture9 (same bytes as
// sas_exec.cpp's kIidD3DTexture9). Defined locally to avoid a dxguid.lib link dependency.
static const GUID kToonIidD3DTexture9 = {
    0x85c31227, 0x3de5, 0x4f00, {0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5}};

// [sub_180056C30 0x180056c30] FUN_180056c30 - TOONCOLOR sampling in the fixed-function path.
// First look up the texture pointer in a static memoization hash table (the original starts with 16 buckets and uses singly
// linked intrusive nodes caching a mixed 64-bit hash; insertion sub_180061780, growth sub_1800622D0,
// bulk release at atexit(sub_1800A3A10 -> sub_180062000)). All cross-references to the table globals
// belong to this function family: no clearing/invalidation occurs during process lifetime, even on device Reset.
// Correctness relies entirely on pointer identity; new textures get new pointers after Reset, while old entries merely
// remain in memory. The port expresses this with unordered_map (the hash function does not affect semantics and is not replicated).
// On a miss, sample the texture contents:
//   QueryInterface(IID_IDirect3DTexture9) -> GetSurfaceLevel(0) (highest-resolution
//   level, vtable+0x90) -> GetDesc (vtable+0x60); Format accepts only D3DFMT_R8G8B8
//   (20) / D3DFMT_A8R8G8B8 (21) / D3DFMT_X8R8G8B8 (22) [0x180056e53]；
//   LockRect(RECT{0, Height-1, 1, Height}, D3DLOCK_READONLY=0x10) [vtable+0x68]
//   locks only the bottom-row pixel in column 0 (the brightest end of the toon ramp), then
//   UnlockRect [vtable+0x70]. Memory byte order is B,G,R(,A): r=pBits[2], g=pBits[1],
//   b=pBits[0], each /255 [0x180056ea6-0x180056ecd]; alpha uses pBits[3]/255 only for A8R8G8B8
//   [0x180056ed6-0x180056ee7], and is fixed at 1.0 for R8G8B8/X8R8G8B8.
// Any failure (QI, GetSurfaceLevel, unsupported format, LockRect) retains fallback
// (1,1,1,1) (initial value at 0x180056dac). Failures are memoized too, except for a null texture
// (null returns before insertion at 0x180056dc3).
void MmeComputeFixedFunctionToonColor(float out[4], IDirect3DBaseTexture9* texture)
{
    struct ToonColorEntry { float c[4]; };
    static std::unordered_map<IDirect3DBaseTexture9*, ToonColorEntry> cache;

    std::unordered_map<IDirect3DBaseTexture9*, ToonColorEntry>::const_iterator it =
        cache.find(texture);
    if (it != cache.end()) {                          // Hit: return the cached value directly
        out[0] = it->second.c[0];
        out[1] = it->second.c[1];
        out[2] = it->second.c[2];
        out[3] = it->second.c[3];
        return;
    }

    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;     // Initial fallback value [0x180056dac]
    if (texture != nullptr) {
        IDirect3DTexture9* tex9 = nullptr;
        if (SUCCEEDED(texture->QueryInterface(kToonIidD3DTexture9,
                                              reinterpret_cast<void**>(&tex9))) &&
            tex9 != nullptr) {
            IDirect3DSurface9* surface = nullptr;
            if (SUCCEEDED(tex9->GetSurfaceLevel(0, &surface)) &&
                surface != nullptr) {
                D3DSURFACE_DESC desc;
                memset(&desc, 0, sizeof(desc));
                surface->GetDesc(&desc);
                if (desc.Format == D3DFMT_R8G8B8 ||     // 20 [0x180056e53]
                    desc.Format == D3DFMT_A8R8G8B8 ||   // 21
                    desc.Format == D3DFMT_X8R8G8B8) {   // 22
                    // Lock only pixel (0, Height-1): left=0, top=H-1, right=1,
                    // bottom=H [0x180056e59-0x180056e6c]。
                    RECT rc;
                    rc.left = 0;
                    rc.top = static_cast<LONG>(desc.Height) - 1;
                    rc.right = 1;
                    rc.bottom = static_cast<LONG>(desc.Height);
                    D3DLOCKED_RECT locked;
                    memset(&locked, 0, sizeof(locked));
                    if (SUCCEEDED(surface->LockRect(&locked, &rc,
                                                    D3DLOCK_READONLY)) &&
                        locked.pBits != nullptr) {
                        const unsigned char* bits =
                            static_cast<const unsigned char*>(locked.pBits);
                        r = static_cast<float>(bits[2]) / 255.0f;  // [0x180056ea6]
                        g = static_cast<float>(bits[1]) / 255.0f;  // [0x180056eba]
                        b = static_cast<float>(bits[0]) / 255.0f;  // [0x180056ecd]
                        a = (desc.Format == D3DFMT_A8R8G8B8)
                                ? static_cast<float>(bits[3]) / 255.0f  // [0x180056ee7]
                                : 1.0f;                                  // [0x180056eee]
                        surface->UnlockRect();                          // [0x180056efa]
                    }
                }
                surface->Release();                   // [0x180056f09]
            }
            tex9->Release();                          // [0x180056f4a]
        }
        // Cache failure fallbacks too (original insertion is unconditional after the null check).
        ToonColorEntry entry = { { r, g, b, a } };
        cache[texture] = entry;
    }
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = a;
}

} // namespace

// ---------------------------------------------------------------------------
// Effect-owner manager map (DAT_1800d9a40 + 0xa0)
// ---------------------------------------------------------------------------

MaterialBinding* MmeFindMaterialBinding(unsigned int turnId, ModelData* model,
                                        int subsetIndex, bool allowWholeObject)
{
    // [0x18002d910] FUN_18002d910: exact (count, model, subset) lookup; when
    // missing, subset >= 0 and the flag is set, retry once with subset = -1.
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr || model == nullptr) {
        return nullptr;
    }
    // Nonzero turn IDs resolve the turn's own DefaultEffect assignments.
    // Declaring its OFFSCREENRENDERTARGET only registers a render target;
    // it does not copy the declaring object's root effect into that turn.
    if (turnId == 0 && MmeInOffscreenRenderTurn()) {
        return MmeResolveOffscreenDefaultBinding(model, subsetIndex);
    }
    int subset = subsetIndex < 0 ? -1 : subsetIndex;
    bool retry = true;
    while (true) {
        std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::const_iterator it =
            manager->bindings.find(
                EffectOwnerManager::BindingKey(turnId, model, subset));
        if (it != manager->bindings.end()) {
            return it->second;
        }
        // [big-C 36951-36956] `if ((param_4 < 0) || (param_5 == 0)) return 0;`
        if (subset < 0 || !retry || !allowWholeObject) {
            return nullptr;
        }
        retry = false;   // [big-C 36955] param_5 = 1; param_4 = -1
        subset = -1;
    }
}

MaterialBinding* MmeEnsureMaterialBinding(unsigned int turnId, ModelData* model,
                                          int subsetIndex, ID3DXEffect* effect,
                                          const std::string& effectPath,
                                          const std::shared_ptr<LoadedEffect>& owner)
{
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr || model == nullptr) {
        return nullptr;
    }
    int subset = subsetIndex < 0 ? -1 : subsetIndex;
    EffectOwnerManager::BindingKey key(turnId, model, subset);
    auto it = manager->bindings.find(key);
    if (it != manager->bindings.end() && it->second &&
        it->second->owner == owner && it->second->effectPath == effectPath &&
        (owner || it->second->effect == effect)) {
        return it->second;
    }
    auto binding = std::make_unique<MaterialBinding>();
    binding->owner = owner;
    binding->effectPath = effectPath;
    if (!turnId && !effectPath.empty()) {
        binding->fileStamp = owner ? owner->fileStamp : MmeEngineQueryFileStamp(effectPath);
        binding->lastFileCheck = GetTickCount();
    }
    if (owner) {
        binding->instance = MmeEngineCreateEffectInstance(
            g_context ? g_context->device : nullptr, owner);
        if (!binding->instance) return nullptr;
        binding->effect = binding->instance->effect;
        binding->sas = binding->instance->sas;
    } else {
        binding->effect = effect;
    }
    MaterialBinding*& slot = manager->bindings[key];
    if (slot) binding->offscreenTurns = std::move(slot->offscreenTurns);
    delete slot;
    slot = binding.release();
    return slot;
}

void MmeDropMaterialBindings(ModelData* model)
{
    // [0x18002a430 / FUN_180058740] erase every binding of the model; a
    // scene-effect carrier also loses its SAS class flags (the planner must
    // drop it from passPlanA/B/renderPassList).
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr || model == nullptr) {
        return;
    }
    std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::iterator it =
        manager->bindings.begin();
    while (it != manager->bindings.end()) {
        if (it->first.model == model) {
            delete it->second;
            it = manager->bindings.erase(it);
        } else {
            ++it;
        }
    }
    model->ClearSasBinding();
}

// ---------------------------------------------------------------------------
// Technique selection [sub_18001DB50 / sub_18001DD20 / FUN_18001b940].
//
// The original precomputes five per-MmdPass handle vectors on the SAS object
// at effect load (sub_18001DD20, driven from sub_18000BC90 with the model's
// material count) and the per-draw apply (FUN_18001b940, called from
// MME_ApplyModelRenderSnapshot) only INDEXES them: modes 0/1 (object,
// object_ss) with subset*8 + (useTexture | useSpheremap<<1 | useToon<<2),
// modes 2/3/4 (shadow, edge, zplot) with the bare subset (their table was
// selected with every Use* state false). The port keeps the same two steps
// on the binding: the table below (built once per effect assignment) and the
// per-draw refresh (MmeRefreshDrawTechnique).
// ---------------------------------------------------------------------------

// Pass count of a technique handle (the table's per-entry pass count; the
// original reads it from the effect's technique map record).
static unsigned int MmeTechniquePassCount(const SasEffect* sas, D3DXHANDLE handle)
{
    if (sas == nullptr || handle == nullptr) {
        return 0;
    }
    for (size_t i = 0; i < sas->techniques.size(); ++i) {
        if (sas->techniques[i].handle == handle) {
            return static_cast<unsigned int>(sas->techniques[i].passes.size());
        }
    }
    return 0;
}

// [sub_18001DD20] the load-time selection-table precompute. Scene-class
// effects (ScriptClass scene) and any pre/post-process order clamp the
// subset count to one, and pre/post effects build ONLY the object-mode
// table [0x18001ddab-0x18001ddbe / 0x18001de1d]. The engine validates the
// selections before returning an effect for this model. The native error
// report is reachable: its local counter is the invalid-handle set's size,
// incremented by sub_18003BF10 (x86 sub_10003590).
static void MmeBuildDrawTechniqueTable(MaterialBinding* binding, SasEffect* sas,
                                       ModelData* model)
{
    for (int i = 0; i < 5; ++i) {
        binding->drawTechniques[i].clear();
    }
    binding->drawTableBuilt = true;
    if (binding->effect == nullptr || sas == nullptr) {
        return;   // [!*a1] no effect: the empty table selects nothing
    }
    int materialCount = (model != nullptr) ? model->materialCount() : 0;
    if (materialCount <= 0) {
        return;   // [a2 <= 0] every lookup misses -> the raw host draw
    }
    if (sas->scriptClass == kSasClassScene ||
        sas->scriptOrder != kSasOrderStandard) {
        materialCount = 1;
    }
    for (int mode = 0; mode < 5; ++mode) {
        if (mode != 0 && sas->scriptOrder != kSasOrderStandard) {
            continue;   // pre/post effects never draw the other four modes
        }
        for (int subset = 0; subset < materialCount; ++subset) {
            if (mode <= 1) {
                // [0x18001df12-0x18001df40] the eight Use* states: combo bit
                // 0 = useTexture, bit 1 = useSpheremap, bit 2 = useToon.
                for (int combo = 0; combo < 8; ++combo) {
                    D3DXHANDLE handle = SasSelectTechnique(
                        sas, mode, subset, (combo & 1) != 0, (combo & 2) != 0,
                        (combo & 4) != 0, nullptr);
                    binding->drawTechniques[mode].push_back(std::make_pair(
                        handle, MmeTechniquePassCount(sas, handle)));
                }
            } else {
                // [0x18001de40-0x18001de5c] shadow/edge/zplot select with
                // every Use* state false.
                D3DXHANDLE handle =
                    SasSelectTechnique(sas, mode, subset, false, false, false,
                                       nullptr);
                binding->drawTechniques[mode].push_back(std::make_pair(
                    handle, MmeTechniquePassCount(sas, handle)));
            }
        }
    }
}

// [FUN_18001b940 0x18001b955-0x18001b978] the per-draw table lookup. A
// negative subset or an out-of-range index resolves to the null technique
// (the original leaves v8 = 0 and forwards the raw draw); the selected
// entry (a null handle included) is installed into the slot the draw
// wrapper reads (host draw type 1..5 = mode 0..4 + 1).
static void MmeRefreshDrawTechnique(MaterialBinding* binding,
                                    const RenderSnapshot& snap)
{
    if (binding == nullptr) {
        return;
    }
    const int mode = snap.draw_type_index;   // snapshot+0x30, normalized 0..4
    if (mode < 0 || mode > 4) {
        return;
    }
    D3DXHANDLE technique = nullptr;
    unsigned int passes = 0;
    int index = snap.subset_index;           // snapshot+0x28
    if (index >= 0) {
        if (mode <= 1) {
            // object/object_ss fold the material state into the index:
            // base_texture_present (+0x56), 0 < sphere_mode (+0x50),
            // toon_used (+0x54).
            index = index * 8
                  | ((snap.base_texture_present != 0) ? 1 : 0)
                  | ((snap.sphere_mode > 0) ? 2 : 0)
                  | ((snap.toon_used != 0) ? 4 : 0);
        }
        const std::vector<std::pair<D3DXHANDLE, unsigned int> >& table =
            binding->drawTechniques[mode];
        if (index < static_cast<int>(table.size())) {
            technique = table[static_cast<size_t>(index)].first;
            passes = table[static_cast<size_t>(index)].second;
        }
    }
    binding->techniques[mode + 1] = technique;
    binding->passCounts[mode + 1] = passes;
}

// ---------------------------------------------------------------------------
// MME_SelectMaterialEffectBinding [0x18005a020]
// ---------------------------------------------------------------------------

void MmeSelectMaterialEffectBinding(ModelData* model, void* bindingContext,
                                    const RenderSnapshot& snap)
{
    // The original stores &ModelData+0x138 (the cached snapshot) at
    // ModelData+0xe0 [kit L23]; the port reads the snapshot through the model.
    (void)bindingContext;
    if (model == nullptr) {
        return;
    }

    // [kit L25-27 / 0x18005a252] count = bindingContext ?
    // *(u32*)(bindingContext+0x38) : 0 - original bindingContext is a 0x48-byte turn
    // wrapper; +0x38 (=56) is the current turn ID, not materialCount:
    // base-turn wrapper == null -> 0 (scene key 0), offscreen turn -> its owner ID
    // (the model's own (0, model, *) entries are invisible to it). This port has no numeric turn IDs,
    // and MmeFindMaterialBinding's offscreen shortcut already handles lookups within offscreen turns
    // (carrier / DefaultEffect rows), leaving only the base-turn component in manager-map keys: always 0.
    // The old implementation treated bindingContext as ModelData* and read materialCount();
    // when the carrier's materialCount != 0 during a ScriptExternal suspension window, this looked up
    // the wrong (materialCount, model, subset) key (missing or colliding with an unrelated owner entry),
    // violating original (turnId, model, subset) semantics; corrected in 2026-09.
    const unsigned int count = 0;

    // [kit L56-58] re-apply the existing binding for the snapshot subset.
    MaterialBinding* binding = MmeFindMaterialBinding(count, model, snap.subset_index, true);
    if (binding != nullptr) {
        MmeBindStandardParameters(model, binding, snap);
    }

    // [kit L59-100] renderClass == 0 with materialCount > 0: walk the subsets
    // and re-apply each per-material binding.
    if (model->renderClass() == 0 && model->materialCount() > 0) {
        for (int i = 0; i < model->materialCount(); ++i) {
            MaterialBinding* subsetBinding = MmeFindMaterialBinding(count, model, i, true);
            if (subsetBinding != nullptr) {
                MmeBindStandardParameters(model, subsetBinding, snap);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// MME_ApplyModelRenderSnapshot [0x18005a1e0]
// ---------------------------------------------------------------------------

void MmeApplyModelRenderSnapshot(ModelData* model, void* bindingContext,
                                 const RenderSnapshot& snap)
{
    if (model == nullptr) {
        return;
    }

    // [kit L14-15] memcpy(ModelData+0x138, snapshot, 0x220).
    int drawTypeIndex = snap.draw_type_index;            // snapshot+0x30 [kit L14]
    model->snapshot() = snap;

    // [kit L16-24] technique (re)selection when the draw-type index changed.
    if (model->drawTypeIndex() != drawTypeIndex) {
        model->setDrawTypeIndex(drawTypeIndex);
        MmeSelectMaterialEffectBinding(model, bindingContext, model->snapshot());
    }

    // [kit L25-33] count from the binding context (+0x38, 0 when null).
    // Same key-semantics verification as MmeSelectMaterialEffectBinding: original wrapper+0x38 is
    // turn ID (base turn 0), not materialCount. MmeFindMaterialBinding's offscreen shortcut handles
    // offscreen owner-key lookups (carrier / DefaultEffect row expansion),
    // leaving only base-turn scene key 0 here. The old implementation keyed by the carrier's
    // materialCount(), producing incorrect keys during ScriptExternal suspension windows (P2, corrected).
    (void)bindingContext;
    const unsigned int count = 0;

    // [kit L31-37] FUN_18002d910 + FUN_18001b940(binding, draw_type_index,
    // subset, base_texture_present, 0 < sphere_mode, toon_used, model+0x08).
    MaterialBinding* binding = MmeFindMaterialBinding(count, model, snap.subset_index, true);
    if (binding == nullptr) {
        // [offscreen DefaultEffect window; sub_18005A1E0] Inside the window
        // a null resolution is the original's EMPTY binding (an unlisted or
        // "none" row) - the lazy creation of the model's own binding must
        // not run: the owner-keyed entry exists as a null/empty binding and
        // the draw replays through the host pipeline (the draw wrapper's
        // raw forward), never through the main effect.
        // [2026-09 P1] Also expand the window test to "offscreen render turn" (original wrapper non-
        // null): turns without DefaultEffect rows also miss the owner key (original
        // sub_18002D910 returns 0; sub_18005A1E0 does not call FUN_18001b940). The model's
        // own (0, model, -1) binding is invisible, so lazy resolve must not run either
        // (or it would apply the model's own effect to the offscreen target). Carrier-window lookup in
        // MmeFindMaterialBinding's shortcut already returns its binding and never reaches this point.
        MmeContext* windowCtx = g_context;
        if (windowCtx != nullptr && MmeInOffscreenRenderTurn()) {
            return;
        }
        // The Phase 2 binding creation: resolve the model's assigned effect
        // through the engine cache and create the whole-object binding (the
        // original's FUN_18001b7b0/binding-ctor work at assign time). Without
        // this the map stays empty and no effect ever reaches the device.
        binding = MmeResolveModelEffectBinding(model);
        if (binding != nullptr) {
            binding = MmeFindMaterialBinding(count, model, snap.subset_index, true);
        }
    }
    if (binding != nullptr) {
        // [kit L31-37 / FUN_18001b940 0x18001b955-0x18001b978] the per-draw
        // technique table lookup: index the precomputed per-MmdPass table
        // with the snapshot's subset and material Use* state (mode 0/1 fold
        // them into subset*8 + tex | sph<<1 | toon<<2) and install the
        // selected technique/pass count into the slot the draw wrapper
        // reads. A miss installs null - the wrapper then forwards the raw
        // host draw, the original's v8 == 0 path.
        MmeRefreshDrawTechnique(binding, snap);
        // FUN_18001b940's op walk reduces to the standard parameter set in
        // Phase 2; the technique/pass state itself is executed by the object
        // draw's SAS walk in callbacks.cpp (SasExecuteTechnique - the walk
        // runs the technique/pass Script annotations and replays the
        // recorded draw per pass through the host kind-0 callback
        // FUN_18005a740: Begin/BeginPass/DIP/EndPass/End, the observable
        // equivalent of the original's op array).
        MmeBindStandardParameters(model, binding, snap);

    }
}

// ---------------------------------------------------------------------------
// MmeResolveModelEffectBinding - the binding creation. The original builds
// the binding (and its per-technique op arrays) when an effect is assigned to
// an object [FUN_18002ca80]; the port resolves lazily on the first draw.
// Technique selection runs through the per-MmdPass selector table
// (sub_18001DB50/sub_18001DD20 - MmdPass + Subset + UseTexture/UseSpheremap/
// UseToon against the material state); there is NO name-based fallback: a
// mode/subset/state combination that matches nothing draws through the host
// pipeline (FUN_18001b940's null-technique forward; the "MainTec0" convention
// does not exist in the binary). A scene/sceneorobject-class effect
// additionally writes its scriptClass/scriptOrder into the ModelData
// (+0x360/+0x364/+0x368) - the pass planner then routes the object through
// passPlanA/B and renderPassList [FUN_18002ca80 L292-320].
// ---------------------------------------------------------------------------
static int MmeFirstSceneTechnique(SasEffect* sas) {
    if (sas == nullptr || sas->scriptClass == kSasClassObject) return -1;
    for (D3DXHANDLE handle : sas->techniqueOrder) {
        for (size_t index = 0; index < sas->techniques.size(); ++index) {
            const SasTechnique& technique = sas->techniques[index];
            if (technique.handle == handle && !technique.empty && technique.hardwareOk)
                return static_cast<int>(index);
        }
    }
    return -1;
}

MaterialBinding* MmeResolveModelEffectBinding(ModelData* model)
{
    if (model == nullptr) {
        return nullptr;
    }
    const std::string& path = model->effectFile();
    if (path.empty()) {
        return nullptr;
    }
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, path, model->materialCount());
    if (loaded == nullptr || loaded->effect == nullptr) {
        return nullptr;
    }
    // The draw path looks the binding up with count = 0 (null binding
    // context) and the whole-object subset (-1).
    MaterialBinding* binding = MmeEnsureMaterialBinding(0, model, -1,
                                                        loaded->effect, path,
                                                        loaded);
    if (binding == nullptr || binding->effect == nullptr) {
        return binding;
    }
    if (!binding->drawTableBuilt) {
        MmeBuildDrawTechniqueTable(binding, binding->sas, model);
    }

    // Scene-class wiring: the planner picks the object up as a pass record.
    if (binding->sas != nullptr &&
        binding->sas->scriptClass != kSasClassObject) {
        model->setScriptClass(
            binding->sas->scriptClass);
        model->setRenderClass(binding->sas->scriptOrder == kSasOrderPreprocess ? 1
                          : binding->sas->scriptOrder == kSasOrderPostprocess ? 2
                          : 0);
        model->setDrawsGeometry(binding->sas->drawsGeometry);
        // The stepped/resumed scene technique: the first hardware-valid
        // technique in the MME order.
        binding->sceneTechIndex = MmeFirstSceneTechnique(binding->sas);
    } else {
        model->ClearSasBinding();
    }
    return binding;
}

MaterialBinding* MmeActiveModelBinding(ModelData* model)
{
    if (model == nullptr) {
        return nullptr;
    }
    // Explicit root-binding lookup, independent of the active offscreen turn.
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr) {
        return nullptr;
    }
    std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::const_iterator it =
        manager->bindings.find(EffectOwnerManager::BindingKey(0, model, -1));
    if (it != manager->bindings.end()) {
        return it->second;
    }
    return nullptr;
}

bool MmeInOffscreenRenderTurn()
{
    // [sub_18005A1E0 0x18005a24c-0x18005a268 / FUN_18005d130 L74740-74745]
    // Original offscreen-turn detection checks whether ctx+0x168's 0x48-byte turn wrapper is non-null:
    // wrapper+0x38 is the owner turn ID for draw lookups (base-turn wrapper == null ->
    // key 0). The port's ctx->currentBindingOffscreen represents the wrapper's resource identity:
    // pass_planner sets it when applying a turn from
    // renderPassList[lastRepeatCount-1]; base turns (lastRepeatCount < 1)
    // and turn-switch clearing points set null. Non-null means inside the window. Row staging
    // (ctx->offscreenDefaultEffect) covers only the subset where a row exists, so it no longer determines the window:
    // offscreen targets without DefaultEffect rows are inside the window too.
    MmeContext* ctx = g_context;
    return ctx != nullptr && ctx->currentBindingOffscreen != nullptr;
}

MaterialBinding* MmeResolveSubsetEffectBinding(ModelData* model, int subsetIndex,
                                                const std::string& effectPath)
{
    if (model == nullptr || subsetIndex < 0) {
        return nullptr;
    }
    // FUN_18002CA80 retains an explicit subset record for "none". A null
    // effect draws with the standard shader and blocks whole-object fallback.
    if (effectPath.empty()) {
        return MmeEnsureMaterialBinding(0, model, subsetIndex, nullptr,
                                        std::string(), nullptr);
    }
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = ctx != nullptr ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded =
        MmeEngineLoadEffectFile(device, effectPath, model->materialCount());
    if (loaded == nullptr || loaded->effect == nullptr) {
        return nullptr;
    }
    MaterialBinding* binding = MmeEnsureMaterialBinding(
        0, model, subsetIndex, loaded->effect, effectPath, loaded);
    if (binding == nullptr) {
        return nullptr;
    }
    if (!binding->drawTableBuilt) {
        // [sub_18001DD20] same per-MmdPass selection table as the whole-object
        // binding; the per-draw apply indexes it (FUN_18001b940). No
        // name-based fallback (see MmeResolveModelEffectBinding).
        MmeBuildDrawTechniqueTable(binding, binding->sas, model);
    }
    return binding;
}

// ---------------------------------------------------------------------------
// Offscreen DefaultEffect (sub_180011960 offscreen record +0x78 rows). While
// a suspended scene technique renders into the offscreen target, EVERY model
// draw consults the staged rows: the FIRST row whose key matches the model
// wins (annotation order - the original's vector append order).
//
// Key matching [VERIFIED, sub_18002ACE0 0x18002b7c5-0x18002b981] per row:
//   - key == "self" (std::string::compare vs the 4-char literal = memcmp,
//     CASE-SENSITIVE): the row matches iff the drawn ModelData POINTER equals
//     the offscreen owner (the model the scene-class effect declaring this
//     OFFSCREENRENDERTARGET is assigned to; the original reads it from the
//     scene-effect assignment context, map entry +32 -> +48). "self" never
//     goes through the wildcard matcher, and the wildcard branch never
//     matches the owner by name - only this pointer compare.
//   - every other key: sub_1800676F0(name, nameLen, key, keyLen, 1) - the
//     self-written recursive wildcard matcher (the DLL imports no
//     PathMatchSpec), applied to the model's BASENAME+EXTENSION ONLY
//     (ModelData+0x48). The full path is never compared by the original.
// The port keeps its earlier exact full-path stricmp as an additional branch
// so pre-wildcard scenes with absolute-path keys do not regress.
// ---------------------------------------------------------------------------

// [sub_1800676F0] the original's wildcard matcher, ported 1:1. (name,nameLen)
// and (pat,patLen) are length-delimited (the caller feeds std::string data,
// which is NUL-terminated at [len] - the original's star-skip relies on that
// terminator; the port bounds-checks instead, which is equivalent because
// '\0' can never equal '*'). Semantics:
//   - pattern empty: match iff name is empty;
//   - '?': eats exactly one character (any);
//   - '*': collapses consecutive stars; an all-star remainder matches
//     anything, otherwise the first following pattern char is scanned
//     forward in the name (raw or tolower equality) and the tail is matched
//     recursively - the scan is skipped for a '?'/'\\' first char, the
//     recursion then tries every position;
//   - '\\' ESCAPES the next pattern character ('\*' matches a literal
//     asterisk); a trailing lone backslash fails the match;
//   - literal characters compare through tolower() on both sides when
//     ignoreCase is set (the DefaultEffect caller passes 1).
static bool MmeWildcardMatch(const char* name, size_t nameLen,
                             const char* pat, size_t patLen, bool ignoreCase)
{
    const char* np = name;
    const char* const nend = name + nameLen;
    const char* pp = pat;
    const char* const pend = pat + patLen;
    if (pp == pend) {
        return np == nend;
    }
    char pc = *pp;
    while (true) {
        pc = *pp;
        if (np == nend) {
            break;
        }
        if (pc == '*') {
            goto star;
        }
        if (pc == '?') {
            ++pp;
            ++np;
        } else {
            if (pc == '\\' && ++pp == pend) {
                return false;
            }
            if (ignoreCase) {
                if (tolower(static_cast<unsigned char>(*np)) !=
                    tolower(static_cast<unsigned char>(*pp))) {
                    return false;
                }
            } else if (*np != *pp) {
                return false;
            }
            ++np;
            ++pp;
        }
        if (pp == pend) {
            return np == nend;
        }
    }
    if (pc != '*') {
        return false;
    }
star:
    do {
        ++pp;
    } while (pp != pend && *pp == '*');
    if (pp == pend) {
        return true;
    }
    char first = *pp;
    if (ignoreCase) {
        first = static_cast<char>(
            tolower(static_cast<unsigned char>(first)));
    }
    const size_t tailLen = static_cast<size_t>(pend - pp);
    while (true) {
        if (first != '?' && first != '\\') {
            for (; np < nend; ++np) {
                if (first == *np) {
                    break;
                }
                if (ignoreCase &&
                    first ==
                        static_cast<char>(
                            tolower(static_cast<unsigned char>(*np)))) {
                    break;
                }
            }
        }
        if (MmeWildcardMatch(np, static_cast<size_t>(nend - np), pp, tailLen,
                             ignoreCase)) {
            return true;
        }
        if (np == nend) {
            return false;
        }
        ++np;
    }
}

// [sub_18002ACE0 0x18002b890] the "self" target: the owner of the effect
// that declares this OFFSCREENRENDERTARGET (the scene carrier whose
// technique is suspended and rendering into the target). The original reads
// the pointer from its scene-effect assignment context; the port recovers
// it from the staged rows pointer instead: the whole-object binding whose
// SAS model contains the 0x2E resource owning the staged vector. A
// scene-class carrier is required (sceneTechIndex >= 0 - the planner's
// stepped/resumed records); an OBJECT-class assignment of the same .fx
// shares the engine-cached SasEffect and must not win. Returns null when
// no carrier is bound (a "self" row then matches nothing - the original's
// missing-map-entry path behaves the same).
static ModelData* MmeOffscreenDefaultEffectOwner(MmeContext* ctx)
{
    if (ctx != nullptr && ctx->currentBindingOffscreen != nullptr)
        return ctx->currentBindingObject;
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr) {
        return nullptr;
    }
    ModelData* fallback = nullptr;
    for (std::map<EffectOwnerManager::BindingKey,
                  MaterialBinding*>::const_iterator it =
             manager->bindings.begin();
         it != manager->bindings.end(); ++it) {
        MaterialBinding* binding = it->second;
        if (binding == nullptr || binding->sas == nullptr) {
            continue;
        }
        SasEffect* sas = binding->sas;
        for (size_t r = 0; r < sas->resources.size(); ++r) {
            if (sas->resources[r].semanticId == 0x2E &&
                &sas->resources[r].defaultEffectMap ==
                    ctx->offscreenDefaultEffect) {
                if (binding->sceneTechIndex >= 0) {
                    return it->first.model;
                }
                if (fallback == nullptr) {
                    fallback = it->first.model;
                }
            }
        }
    }
    return fallback;
}

const std::pair<std::string, std::string>* MmeFindDefaultEffectRow(
    const std::vector<std::pair<std::string, std::string>>& rows,
    ModelData* model, ModelData* owner)
{
    if (model == nullptr) return nullptr;
    const std::string& name = model->name();
    for (size_t i = 0; i < rows.size(); ++i) {
        const std::string& key = rows[i].first;
        if (key.empty()) {
            continue;
        }
        // [sub_18002ACE0 0x18002b880] "self": exact case-sensitive keyword,
        // then a POINTER comparison against the offscreen owner.
        if (key == "self") {
            if (model == owner) {
                return &rows[i];
            }
            continue;
        }
        // [sub_18002ACE0 0x18002b899-0x18002b8c5] wildcard row: glob against
        // the basename+extension, case-insensitive ("sky*box*.*",
        // "GroundFog*.*", "*.pmx" ...). An exact key is the degenerate
        // pattern, so precise rows (e.g. "DirectionalLight.pmx") keep
        // matching exactly like the previous stricmp port.
        if (MmeWildcardMatch(name.c_str(), name.size(), key.c_str(),
                             key.size(), true)) {
            return &rows[i];
        }

    }
    return nullptr;
}

bool MmeDefaultEffectRowShown(const std::pair<std::string, std::string>* row)
{
    return row == nullptr || row->second != "hide";
}

const std::string* MmeOffscreenEffectValue(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex)
{
    if (!model) return nullptr;
    auto it = resource.effectOverrides.find({model->objectId(), subsetIndex});
    if (it == resource.effectOverrides.end() && subsetIndex >= 0)
        it = resource.effectOverrides.find({model->objectId(), -1});
    if (it != resource.effectOverrides.end()) return &it->second;
    const auto* row = MmeFindDefaultEffectRow(resource.defaultEffectMap, model, owner);
    return row ? &row->second : nullptr;
}

bool MmeOffscreenObjectShown(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex)
{
    if (!model) return true;
    auto it = resource.shownOverrides.find({model->objectId(), subsetIndex});
    if (it == resource.shownOverrides.end() && subsetIndex >= 0)
        it = resource.shownOverrides.find({model->objectId(), -1});
    if (it != resource.shownOverrides.end()) return it->second;
    // Scene carriers are hidden by default outside the base scene.
    if (model->renderClass() != 0) return false;
    const auto* value = MmeOffscreenEffectValue(resource, model, owner, subsetIndex);
    if (value && *value == "main_default")
        return MmeEmmEffectiveSubsetShown(model, subsetIndex);
    return !value || *value != "hide";
}

// The value of the first staged row whose key matches the model (null when
// no rows are staged or none match). Keep turn/owner discovery separate from
// the shared query so the mapping UI can inspect any target without changing
// the active render turn or loading an effect.
static const std::string* MmeOffscreenDefaultEffectRow(ModelData* model, int subsetIndex = -1)
{
    MmeContext* ctx = g_context;
    if (model == nullptr || ctx == nullptr) return nullptr;
    if (ctx->currentBindingOffscreen)
        return MmeOffscreenEffectValue(*ctx->currentBindingOffscreen, model,
                                      ctx->currentBindingObject, subsetIndex);
    const auto* rowSource = ctx->currentBindingOffscreen != nullptr
        ? &ctx->currentBindingOffscreen->defaultEffectMap : ctx->offscreenDefaultEffect;
    if (rowSource == nullptr) return nullptr;
    ModelData* owner = nullptr;
    for (const auto& row : *rowSource) {
        if (row.first == "self") {
            owner = MmeOffscreenDefaultEffectOwner(ctx);
            break;
        }
    }
    const auto* row = MmeFindDefaultEffectRow(*rowSource, model, owner);
    return row != nullptr ? &row->second : nullptr;
}

MaterialBinding* MmeResolveTurnEffectBinding(unsigned int turnId,
    SasResource& resource, ModelData* offscreenOwner, ModelData* model, int subsetIndex)
{
    if (!model || !g_ownerManager || !MmeOffscreenObjectShown(
            resource, model, offscreenOwner, subsetIndex)) return nullptr;
    const std::string* value = MmeOffscreenEffectValue(
        resource, model, offscreenOwner, subsetIndex);
    if (!value || *value == "none" || *value == "hide") return nullptr;

    const bool explicitSubset = resource.effectOverrides.find(
        {model->objectId(), subsetIndex}) != resource.effectOverrides.end();
    // Ordinary annotation rows assign the whole object; material rows inherit
    // it. main_default separately resolves the base scene's material mapping.
    if (subsetIndex >= 0 && !explicitSubset && *value != "main_default")
        return MmeResolveTurnEffectBinding(turnId, resource, offscreenOwner, model, -1);

    std::string path = *value;
    if (path == "main_default") {
        auto assigned = model->subsetEffects().find(subsetIndex);
        if (subsetIndex >= 0 && assigned != model->subsetEffects().end()) {
            path = assigned->second;
        } else if (subsetIndex >= 0) {
            return MmeResolveTurnEffectBinding(turnId, resource, offscreenOwner, model, -1);
        } else {
            path = model->effectFile();
        }
        if (path.empty()) return nullptr;
    }
    auto loaded = MmeEngineLoadEffectFile(g_context ? g_context->device : nullptr, path,
                                         model->materialCount());
    if (!loaded || !loaded->effect) return nullptr;
    auto* binding = MmeEnsureMaterialBinding(turnId, model, subsetIndex,
        loaded->effect, path, loaded);
    if (!binding) return nullptr;
    binding->sceneTechIndex = MmeFirstSceneTechnique(binding->sas);
    if (!binding->drawTableBuilt) MmeBuildDrawTechniqueTable(binding, binding->sas, model);
    return binding;
}

MaterialBinding* MmeResolveOffscreenDefaultBinding(ModelData* model, int subsetIndex)
{
    MmeContext* ctx = g_context;
    if (!ctx || !ctx->currentBindingOffscreen) return nullptr;
    return MmeResolveTurnEffectBinding(ctx->currentBindingTurnId,
        *ctx->currentBindingOffscreen, ctx->currentBindingObject, model, subsetIndex);
}

bool MmeHasOffscreenDefaultEffectRow(ModelData* model, int subsetIndex)
{
    return MmeOffscreenDefaultEffectRow(model, subsetIndex) != nullptr;
}

bool MmeOffscreenDefaultEffectHides(ModelData* model, int subsetIndex)
{
    if (g_context && g_context->currentBindingOffscreen)
        return !MmeOffscreenObjectShown(*g_context->currentBindingOffscreen,
            model, g_context->currentBindingObject, subsetIndex);
    const std::string* value = MmeOffscreenDefaultEffectRow(model, subsetIndex);
    return value != nullptr && *value == "hide";
}



// ---------------------------------------------------------------------------
// MME_BindMaterialParameter [0x18005eff0]
// ---------------------------------------------------------------------------

void MmeBindMaterialParameter(ModelData* model, ID3DXEffect* effect, int semantic,
                              D3DXHANDLE handle, int count)
{
    if (model == nullptr || effect == nullptr || handle == nullptr) {
        return;
    }
    (void)count;   // the wrapper's SetVector count; the standard interface
                   // writes what the declared parameter type consumes.
    const RenderSnapshot& snap = model->snapshot();   // ModelData+0xe0 target

    float value[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    switch (semantic) {
    case 0x1C: {
        // ToonColor [big-C 53-79]. Effect path: snapshot+0x1a8 when the model
        // is a PMD/PMX model (kind 1) in the draw-type-2 pass; otherwise the
        // all-1.0 fallback (DAT_1800b5b28). Fixed-function path
        // [0x18005f069-0x18005f0ae]: only for a kind-1 model in the
        // draw-type-1 pass - GetTexture(0) (device slot 0x200) feeds
        // FUN_180056c30 (ported as MmeComputeFixedFunctionToonColor), which
        // memoizes per texture pointer and derives the color from the
        // bottom-left pixel of the level-0 surface; everything else falls
        // back to the all-1.0 vector.
        if (snap.effect_file_used != 0) {
            if (model->kind() == 1 && snap.draw_type == 2) {
                value[0] = snap.toon_color.r;
                value[1] = snap.toon_color.g;
                value[2] = snap.toon_color.b;
                value[3] = snap.toon_color.a;
            } else {
                value[0] = value[1] = value[2] = value[3] = 1.0f;
            }
        } else if (model->kind() == 1 && snap.draw_type == 1) {
            // [0x18005f069-0x18005f0ae] Fixed-function branch without a host .fx: sample the stage-0
            // texture through the port of FUN_180056c30, then Release it.
            IDirect3DDevice9* device = model->device();
            IDirect3DBaseTexture9* texture = nullptr;
            if (device != nullptr) {
                device->GetTexture(0, &texture);
            }
            MmeComputeFixedFunctionToonColor(value, texture);
            if (texture != nullptr) {
                texture->Release();               // [0x18005f0a6]
            }
        } else {
            value[0] = value[1] = value[2] = value[3] = 1.0f;
        }
        break;
    }
    case 0x1D: {
        // EdgeColor [big-C 80-99]. Only during the edge pass (raw draw
        // type 4); effect path = snapshot+0x198, fixed-function = the drawn
        // vertex diffuse (FUN_18005ee60 port) scaled by 1/255.
        if (snap.draw_type != 4) {
            return;
        }
        if (snap.effect_file_used != 0) {
            value[0] = snap.edge_color.r;
            value[1] = snap.edge_color.g;
            value[2] = snap.edge_color.b;
            value[3] = snap.edge_color.a;
        } else {
            IDirect3DDevice9* device = model->device();
            unsigned int color = MmeReadVertexDiffuseColor(
                device, snap.base_vertex_index, static_cast<int>(snap.start_index));
            MmeD3DColorToFloat4(value, color);
        }
        break;
    }
    case 0x4E: {
        // GroundShadowColor [big-C 100-141; 0x18005eff0 case 78]. Only during
        // the shadow pass (raw draw type 3). The rgb base is the Ambient
        // slice of the CURRENT device material (GetMaterial - draw type 3
        // routes through that branch here), multiplied by light0's Ambient
        // rgb (GetLight(0), D3DLIGHT9 +0x24). kind==1 alpha = the fixed-
        // function vertex diffuse alpha (FUN_18005ee60, snapshot+0x08 /
        // snapshot+0x14) scaled 1/255 then by DAT_1800b68b8 (= 0.65f);
        // kind==0 alpha = the material Diffuse.a - the light alpha never
        // enters the composition.
        if (snap.draw_type != 3) {
            return;
        }
        float ambientValue[4];
        float diffuseValue[4];
        float power = 0.0f;
        MmeComposeMaterialColor(model, snap, 0x19, ambientValue, &power);
        MmeComposeMaterialColor(model, snap, 0x18, diffuseValue, &power);
        if (model->kind() == 1) {
            IDirect3DDevice9* device = model->device();
            unsigned int color = MmeReadVertexDiffuseColor(
                device, snap.base_vertex_index, static_cast<int>(snap.start_index));
            value[3] = static_cast<float>((color >> 24) & 0xff) * 0.0039215689f;
            value[3] *= 0.64999998f;                        // [0x1800b68b8]
        } else {
            value[3] = diffuseValue[3];                     // material Diffuse.a
        }
        D3DLIGHT9 light;
        memset(&light, 0, sizeof(light));
        IDirect3DDevice9* device = model->device();
        if (device == nullptr || FAILED(device->GetLight(0, &light))) {
            light = g_cachedLight;                          // DAT_1800d9890
        }
        value[0] = ambientValue[0] * light.Ambient.r;
        value[1] = ambientValue[1] * light.Ambient.g;
        value[2] = ambientValue[2] * light.Ambient.b;
        break;
    }
    case 0x18:
    case 0x19:
    case 0x1A:
    case 0x1B: {
        // Diffuse / Ambient / Emissive / Specular (Geometry) [big-C 142-218;
        // 0x1A is the Emissive id, 0x1B the Specular id - see the slice
        // switch in MmeComposeMaterialColor].
        float power = 0.0f;
        MmeComposeMaterialColor(model, snap, semantic, value, &power);
        break;
    }
    case 0x1E: {
        // SpecularPower [big-C 202-215]: the material Power; 0.0f -> 0.1f
        // [DAT_1800b5c1c/DAT_1800b5c18]; count 1 = scalar, else splat. The
        // standard ID3DXEffect::SetVector writes what the declared parameter
        // type consumes (a float1 parameter takes the x component), so the
        // scalar case is served by the same splat.
        float power = 0.0f;
        float unused[4];
        MmeComposeMaterialColor(model, snap, 0x18, unused, &power);
        (void)unused;
        if (power == 0.0f) {
            power = 0.1f;
        }
        value[0] = value[1] = value[2] = value[3] = power;
        break;
    }
    default:
        return;
    }

    effect->SetFloatArray(handle, value, (std::min)(count, 4));
}

// ---------------------------------------------------------------------------
// MME_BindBooleanParameter [0x18005fb40]
// ---------------------------------------------------------------------------

void MmeBindBooleanParameter(ModelData* model, ID3DXEffect* effect, int semantic,
                             D3DXHANDLE handle)
{
    if (model == nullptr || effect == nullptr || handle == nullptr) {
        return;
    }
    const RenderSnapshot& snap = model->snapshot();   // lVar1 = ModelData+0xe0

    BOOL value = FALSE;
    switch (semantic) {
    case 0x3C: {
        // parthf [big-C 19-23]: read the CURRENT effect's parthf handle and
        // forward it (the pool shares the value; the copy keeps pool-less
        // effects correct).
        ID3DXEffect* current = static_cast<ID3DXEffect*>(GetCurrentEffect());
        BOOL parthf = FALSE;
        if (current != nullptr) {
            current->GetBool(g_paramHandles[kParamParthf], &parthf);
        }
        value = parthf;
        break;
    }
    case 0x3D:
        value = (snap.sphere_mode == 2) ? TRUE : FALSE;    // spadd [big-C 25]
        break;
    case 0x3E:
        value = snap.transparent != 0 ? TRUE : FALSE;      // transp [big-C 30]
        break;
    case 0x3F:
        value = snap.base_texture_present != 0 ? TRUE : FALSE;   // use_texture [L35]
        break;
    case 0x40:
        value = (static_cast<int>(snap.sphere_mode) > 0) ? TRUE : FALSE;  // use_spheremap [L40]
        break;
    case 0x41:
        value = (snap.sphere_mode == 3) ? TRUE : FALSE;    // use_subtexture [L43]
        break;
    case 0x42:
        value = snap.toon_used != 0 ? TRUE : FALSE;        // use_toon [L46]
        break;
    case 0x45: {
        // opadd [big-C 50-54]: GetBlendMode() == 1.
        int blendMode = GetBlendMode();
        value = (blendMode == 1) ? TRUE : FALSE;
        break;
    }
    default:
        return;
    }

    // [big-C 22/30/58] the SetBool tail (**(effect+0xb0))(effect, handle, v).
    effect->SetBool(handle, value);
}

namespace {

void ResolveParameters(MaterialBinding& binding)
{
    ID3DXEffect* effect = binding.effect;
    D3DXEFFECT_DESC desc{};
    if (FAILED(effect->GetDesc(&desc)))
        return;

    for (UINT i = 0; i < desc.Parameters; ++i) {
        auto handle = effect->GetParameter(nullptr, i);
        D3DXPARAMETER_DESC pd{};
        if (!handle || FAILED(effect->GetParameterDesc(handle, &pd)))
            continue;
        const auto semantic = SasParameterSemantic(pd);
        if (semantic == kSasUnknownSemantic) {
            if (const char* name = SasNamedParameter(pd))
                binding.namedHandles[name] = handle;
            continue;
        }

        LPCSTR object = nullptr;
        auto annotation = effect->GetAnnotationByName(handle, "Object");
        if (annotation)
            effect->GetString(annotation, &object);
        const bool light = object && (!_stricmp(object, "Light") || !_stricmp(object, "Light0"));
        binding.parameters.push_back({handle, semantic, pd.Columns, light});
    }
    binding.parametersResolved = true;
}

}  // namespace

void MmeBindStandardParameters(ModelData* model, MaterialBinding* binding,
                               const RenderSnapshot& snap)
{
    if (model == nullptr || binding == nullptr || binding->effect == nullptr) {
        return;
    }
    ID3DXEffect* effect = binding->effect;
    if (!binding->parametersResolved)
        ResolveParameters(*binding);

    auto named = [&](const char* name) {
        const auto it = binding->namedHandles.find(name);
        return it != binding->namedHandles.end() ? it->second : nullptr;
    };
    effect->SetMatrix(named("matWorld"),
                      reinterpret_cast<const D3DXMATRIX*>(&snap.effect_world));
    effect->SetMatrix(named("matWorldViewProj"),
                      reinterpret_cast<const D3DXMATRIX*>(&snap.world_view_projection));
    effect->SetMatrix(named("matLightViewProj"),
                      reinterpret_cast<const D3DXMATRIX*>(&snap.light_view_projection));
    effect->SetMatrix(named("matRotate"),
                      reinterpret_cast<const D3DXMATRIX*>(&snap.rotation));

    if (snap.effect_file_used != 0) {
        effect->SetVector(named("EgColor"),
                          reinterpret_cast<const D3DXVECTOR4*>(&snap.edge_color));
        effect->SetVector(named("SpcColor"),
                          reinterpret_cast<const D3DXVECTOR4*>(&snap.specular_color));
        effect->SetVector(named("DifColor"),
                          reinterpret_cast<const D3DXVECTOR4*>(&snap.diffuse_color));
    } else {
        IDirect3DDevice9* bindDevice = nullptr;
        if (SUCCEEDED(effect->GetDevice(&bindDevice)) && bindDevice != nullptr) {
            D3DMATERIAL9 mat;
            D3DLIGHT9 light;
            memset(&mat, 0, sizeof(mat));
            memset(&light, 0, sizeof(light));
            bindDevice->GetMaterial(&mat);
            bindDevice->GetLight(0, &light);
            float eg[4];
            float spc[4];
            float dif[4];
            if (model->kind() == 1) {
                eg[0] = light.Ambient.r * mat.Diffuse.r + mat.Emissive.r;
                eg[1] = light.Ambient.g * mat.Diffuse.g + mat.Emissive.g;
                eg[2] = light.Ambient.b * mat.Diffuse.b + mat.Emissive.b;
            } else {
                eg[0] = mat.Ambient.r * light.Ambient.r + mat.Emissive.r;
                eg[1] = mat.Ambient.g * light.Ambient.g + mat.Emissive.g;
                eg[2] = mat.Ambient.b * light.Ambient.b + mat.Emissive.b;
            }
            eg[3] = mat.Diffuse.a;
            spc[0] = light.Specular.r * mat.Specular.r;
            spc[1] = light.Specular.g * mat.Specular.g;
            spc[2] = light.Specular.b * mat.Specular.b;
            spc[3] = (mat.Power == 0.0f) ? 0.1f : mat.Power;
            dif[0] = light.Diffuse.r * mat.Diffuse.r;
            dif[1] = light.Diffuse.g * mat.Diffuse.g;
            dif[2] = light.Diffuse.b * mat.Diffuse.b;
            dif[3] = 1.0f;
            effect->SetVector(named("EgColor"),
                              reinterpret_cast<const D3DXVECTOR4*>(eg));
            effect->SetVector(named("SpcColor"),
                              reinterpret_cast<const D3DXVECTOR4*>(spc));
            effect->SetVector(named("DifColor"),
                              reinterpret_cast<const D3DXVECTOR4*>(dif));
            bindDevice->Release();
        }
    }

    MmeBindMaterialParameter(model, effect, 0x1C, named("ToonColor"), 4);
    {
        float lightDir[4];
        lightDir[0] = g_cachedLight.Direction.x;
        lightDir[1] = g_cachedLight.Direction.y;
        lightDir[2] = g_cachedLight.Direction.z;
        lightDir[3] = 0.0f;
        effect->SetVector(named("LightDir"),
                          reinterpret_cast<const D3DXVECTOR4*>(lightDir));
    }
    effect->SetVector(named("TexCAdd"),
                      reinterpret_cast<const D3DXVECTOR4*>(&snap.texture_add));
    effect->SetVector(named("TexCMul"),
                      reinterpret_cast<const D3DXVECTOR4*>(&snap.texture_multiply));
    effect->SetVector(named("SphCAdd"),
                      reinterpret_cast<const D3DXVECTOR4*>(&snap.sphere_add));
    effect->SetVector(named("SphCMul"),
                      reinterpret_cast<const D3DXVECTOR4*>(&snap.sphere_multiply));
    MmeBindBooleanParameter(model, effect, 0x3C, named("parthf"));
    MmeBindBooleanParameter(model, effect, 0x3D, named("spadd"));
    MmeBindBooleanParameter(model, effect, 0x3E, named("transp"));
    MmeBindBooleanParameter(model, effect, 0x3F, named("use_texture"));
    MmeBindBooleanParameter(model, effect, 0x40, named("use_spheremap"));
    MmeBindBooleanParameter(model, effect, 0x41, named("use_subtexture"));
    MmeBindBooleanParameter(model, effect, 0x42, named("use_toon"));
    MmeBindBooleanParameter(model, effect, 0x45, named("opadd"));
    D3DXHANDLE handle = named("VertexCount");
    if (handle != nullptr) {
        effect->SetInt(handle, model->cachedPerVertexValue() >= 0
                                   ? model->cachedPerVertexValue() : 0);
    }
    handle = named("SubsetCount");
    if (handle != nullptr) {
        effect->SetInt(handle, model->materialCount());
    }

    MmeBindSemanticParameters(model, binding, snap);
}

namespace {

D3DXMATRIX ParameterMatrix(const MaterialBinding::Parameter& param, const RenderSnapshot& snap)
{
    // Each matrix occupies four consecutive semantics: plain, inverse,
    // transpose and inverse transpose.
    const int transform = param.semantic & 3;
    const int base = param.semantic - transform;
    const auto& view = param.light ? g_lightViewMatrix : g_worldViewMatrix;
    const auto& projection = param.light ? g_lightProjMatrix : g_projMatrix;
    const auto& viewProjection = param.light ? g_lightViewProjMatrix : g_viewProjMatrix;
    D3DXMATRIX value(snap.model_world);
    switch (base) {
    case kSasView:
        value = view;
        break;
    case kSasProjection:
        value = projection;
        break;
    case kSasWorldView: {
        const D3DXMATRIX matrix(view);
        D3DXMatrixMultiply(&value, &value, &matrix);
        break;
    }
    case kSasViewProjection:
        value = viewProjection;
        break;
    case kSasWorldViewProjection:
        if (param.light)
            value = snap.light_view_projection;
        else {
            const D3DXMATRIX matrix(viewProjection);
            D3DXMatrixMultiply(&value, &value, &matrix);
        }
        break;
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

D3DCOLORVALUE LightColor(ModelData* model, int drawType, SasSemanticId semantic)
{
    D3DLIGHT9 light = g_cachedLight;
    const bool accessory = model && model->kind() == 0;
    if (drawType == 1 || drawType == 3) {
        auto* device = model ? model->device() : nullptr;
        if (device && FAILED(device->GetLight(0, &light)))
            light = g_cachedLight;
        if (accessory && drawType == 1) {
            light.Diffuse.r /= 10.0f;
            light.Diffuse.g /= 10.0f;
            light.Diffuse.b /= 10.0f;
        }
    } else if (accessory && drawType != 4) {
        light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
        light.Ambient.r -= 0.3f;
        light.Ambient.g -= 0.3f;
        light.Ambient.b -= 0.3f;
    }
    if (semantic == kSasDiffuse)
        return light.Diffuse;
    if (semantic == kSasAmbient)
        return light.Ambient;
    return light.Specular;
}

}  // namespace

void MmeBindSemanticParameters(ModelData* model, MaterialBinding* binding,
                               const RenderSnapshot& snap)
{
    if (!binding || !binding->effect)
        return;
    if (!binding->parametersResolved)
        ResolveParameters(*binding);

    auto* effect = binding->effect;
    for (const auto& param : binding->parameters) {
        const auto h = param.handle;
        const auto semantic = param.semantic;
        if (semantic >= kSasWorld && semantic <= kSasWorldViewProjectionInverseTranspose) {
            const auto matrix = ParameterMatrix(param, snap);
            effect->SetMatrix(h, &matrix);
            continue;
        }

        auto setVector = [&](float x, float y, float z, float w) {
            const float values[] = {x, y, z, w};
            effect->SetFloatArray(h, values, (std::min)(param.columns, 4u));
        };
        switch (semantic) {
        case kSasPosition:
        case kSasDirection: {
            const auto v = SceneVector(param.light, semantic == kSasPosition);
            setVector(v.x, v.y, v.z, v.w);
            break;
        }
        case kSasDiffuse:
        case kSasAmbient:
        case kSasSpecular:
            if (param.light) {
                const auto color = LightColor(model, snap.draw_type, semantic);
                setVector(color.r, color.g, color.b, 1.0f);
                break;
            }
            [[fallthrough]];
        case kSasEmissive:
        case kSasToonColor:
        case kSasEdgeColor:
        case kSasSpecularPower:
        case kSasGroundShadowColor:
            MmeBindMaterialParameter(model, effect, semantic, h, param.columns);
            break;
        case kSasTime:         effect->SetFloat(h, g_effectTime.time); break;
        case kSasElapsedTime:  effect->SetFloat(h, g_effectTime.elapsed); break;
        case kSasTime2:        effect->SetFloat(h, g_effectTime.timeline); break;
        case kSasElapsedTime2: effect->SetFloat(h, g_effectTime.timelineDelta); break;
        case kSasMaterialTexture:     effect->SetTexture(h, snap.base_texture); break;
        case kSasMaterialSphereMap:   effect->SetTexture(h, snap.sphere_texture); break;
        case kSasMaterialToonTexture: effect->SetTexture(h, snap.toon_texture); break;
        case kSasLeftMouseDown:
        case kSasRightMouseDown:
        case kSasMiddleMouseDown: {
            const int button = semantic == kSasLeftMouseDown ? 0 :
                               semantic == kSasRightMouseDown ? 1 : 2;
            setVector(g_mouseClickPos[button][0], g_mouseClickPos[button][1],
                      g_mouseClickZ[button], g_mouseClickTime[button]);
            break;
        }
        case kSasAddingTexture:
        case kSasMultiplyingTexture:
        case kSasAddingSphereTexture:
        case kSasMultiplyingSphereTexture: {
            const bool multiply = semantic == kSasMultiplyingTexture ||
                                  semantic == kSasMultiplyingSphereTexture;
            const bool sphere = semantic == kSasAddingSphereTexture ||
                                semantic == kSasMultiplyingSphereTexture;
            if (snap.effect_file_used && model && model->kind() == 1) {
                const auto& color = sphere
                    ? (multiply ? snap.sphere_multiply : snap.sphere_add)
                    : (multiply ? snap.texture_multiply : snap.texture_add);
                setVector(color.r, color.g, color.b, color.a);
            } else {
                const float value = multiply ? 1.0f : 0.0f;
                setVector(value, value, value, value);
            }
            break;
        }
        case kSasViewportPixelSize: {
            // [sub_18005EDD0 0x18005edf8-0x18005ee35] this semantic is
            // the BeginScene size, or the CURRENT OFFSCREEN TURN's size
            // (wrapper+0x40/+0x44), never the live device viewport. A script
            // may redirect to smaller intermediate targets; Ray explicitly
            // scales offsets from this stable size for those targets.
            UINT width = g_beginViewport.Width;
            UINT height = g_beginViewport.Height;
            const SasResource* offscreen = g_context != nullptr
                ? g_context->currentBindingOffscreen : nullptr;
            if (offscreen != nullptr) {
                // [0x18002d41c-0x18002d43b] the wrapper starts with zero
                // dimensions and receives the offscreen surface descriptor.
                // Re-query the same source, as MmeApplyPassRecord does, so
                // a replacement surface after reset supplies its new size.
                D3DSURFACE_DESC desc{};
                if (offscreen->surface != nullptr) {
                    offscreen->surface->GetDesc(&desc);
                }
                width = desc.Width;
                height = desc.Height;
            }
            setVector(static_cast<float>(width), static_cast<float>(height), 0, 0);
            continue;
        }
        case kSasMousePosition: {
            // [0x180055b10 mouse tail] the live cursor in NDC.
            D3DVIEWPORT9 vp{}; POINT pt{};
            if (model && model->device()) model->device()->GetViewport(&vp);
            GetCursorPos(&pt); if (g_mainWindow) ScreenToClient(g_mainWindow, &pt);
            const float x = vp.Width ? 2.0f * (pt.x - static_cast<float>(vp.X)) / vp.Width - 1.0f : 0.0f;
            const float y = vp.Height ? 1.0f - 2.0f * (pt.y - static_cast<float>(vp.Y)) / vp.Height : 0.0f;
            setVector(x, y, 0, 0);
            continue;
        }
        default:
            break;
        }
    }
}

void MmeResolveAccessoryAttach(ModelData* model, unsigned long long accessoryId)
{
    // [mmhack GetAcsAttachedPmd] which PMD (and bone) the accessory is
    // attached to; "(self)" / "(AttachedModel)" / "(AttachedBone)" CONTROLOBJECT
    // naming in Phase 3 keys off this state (strings 0x1800b580c/18/28).
    if (model == nullptr || model->kind() == 1) {
        return;   // PMD/PMX models are never attached accessories
    }
    unsigned long long attachedModelId = 0;
    int attachedBoneIndex = -1;
    BOOL attached = GetAcsAttachedPmd(accessoryId, &attachedModelId, &attachedBoneIndex);
    model->setAttachInfo(attached != FALSE, attachedModelId, attachedBoneIndex);
}

namespace {

// Resolve duplicate names relative to the owner's current draw order.
ModelData* FindModelByName(const std::string& objectName, ModelData* owner)
{
    if (g_context == nullptr || owner == nullptr)
        return nullptr;
    return g_context->modelsByName.Find(objectName, owner->passPlanScratch().renderOrder);
}

int KindGuessForName(const std::string& objectName)
{
    if (g_context != nullptr) {
        ModelData* first = g_context->modelsByName.First(objectName);
        if (first != nullptr)
            return first->kind();
    }
    const size_t len = objectName.size();
    if (len >= 2 && (objectName[len - 1] == 'x' || objectName[len - 1] == 'X') &&
        objectName[len - 2] == '.') {
        return 0;   // accessory file extension
    }
    return 1;
}

ModelData* FindModelById(unsigned long long objectId)
{
    MmeContext* ctx = g_context;
    if (ctx == nullptr || objectId == 0) {
        return nullptr;
    }
    const auto it = ctx->modelRegistry.find(objectId);
    return (it != ctx->modelRegistry.end()) ? it->second : nullptr;
}

struct ControlTarget {
    ModelData* model = nullptr;
    int attachedBone = -1;
};

ControlTarget ResolveControlTarget(const SasControlObject& control,
                                   ModelData* owner, ModelData* offscreenOwner)
{
    auto* model = FindModelByName(control.objectName, owner);
    if (!model && control.objectName == "(self)")
        model = owner;
    if (!model && control.objectName == "(OffscreenOwner)")
        model = offscreenOwner;

    const bool needsParent = !model && control.objectName == "(AttachedModel)";
    const bool needsBone = control.itemName == "(AttachedBone)";
    if (!owner || owner->kind() != 0 || (!needsParent && !needsBone))
        return {model};

    unsigned long long id = 0;
    int bone = -1;
    if (!GetAcsAttachedPmd(owner->objectId(), &id, &bone))
        return {model};
    auto* attached = FindModelById(id);
    if (needsParent)
        model = attached;
    return {model, model == attached ? bone : -1};
}

void ReadAccessoryItem(D3DXMATRIX& value, int index, int item)
{
    switch (item) {
    case 0: value._41 = ExpGetAcsX(index); break;
    case 1: value._41 = ExpGetAcsY(index); break;
    case 2: value._41 = ExpGetAcsZ(index); break;
    case 3:
        value._41 = ExpGetAcsX(index);
        value._42 = ExpGetAcsY(index);
        value._43 = ExpGetAcsZ(index);
        break;
    case 4: value._41 = ExpGetAcsRx(index); break;
    case 5: value._41 = ExpGetAcsRy(index); break;
    case 6: value._41 = ExpGetAcsRz(index); break;
    case 7:
        value._41 = ExpGetAcsRx(index);
        value._42 = ExpGetAcsRy(index);
        value._43 = ExpGetAcsRz(index);
        break;
    case 8: value._41 = ExpGetAcsSi(index); break;
    case 9: value._41 = ExpGetAcsTr(index); break;
    }
}

void ResolveOneControl(ID3DXEffect* effect, const SasControlObject& control,
                       ModelData* owner, ModelData* offscreenOwner)
{
    const auto target = ResolveControlTarget(control, owner, offscreenOwner);
    auto* model = target.model;
    if (control.output == ControlOutput::Visibility) {
        effect->SetBool(control.param, model && model->passPlanScratch().flag);
        return;
    }

    D3DXMATRIX value;
    D3DXMatrixIdentity(&value);
    bool useScale = false;
    if (!model) {
        if (KindGuessForName(control.objectName) == 0)
            D3DXMatrixScaling(&value, 10.0f, 10.0f, 10.0f);
        useScale = control.itemName.empty();
    } else if (control.itemName.empty()) {
        value = model->planMatrix();
        useScale = true;
    } else if (const int host = model->passPlanScratch().passKey; host >= 0) {
        if (owner && owner->kind() == 0 && control.itemName == "(AttachedBone)") {
            if (target.attachedBone >= 0) {
                value = ExpGetPmdBoneWorldMat(host, target.attachedBone);
                useScale = true;
            }
        } else if (const int* item = model->findNameIndex(control.itemName)) {
            if (model->kind() == 0) {
                ReadAccessoryItem(value, host, *item);
            } else if (*item < 0) {
                value._41 = ExpGetPmdMorphValue(host, -1 - *item);
            } else {
                value = ExpGetPmdBoneWorldMat(host, *item);
                useScale = true;
            }
        }
    }

    switch (control.output) {
    case ControlOutput::Scalar: {
        const float scalar = useScale
            ? sqrtf(value._11 * value._11 + value._12 * value._12 + value._13 * value._13)
            : value._41;
        effect->SetFloat(control.param, scalar);
        break;
    }
    case ControlOutput::Vector3:
    case ControlOutput::Vector4:
        effect->SetFloatArray(control.param, value.m[3],
                              control.output == ControlOutput::Vector3 ? 3 : 4);
        break;
    case ControlOutput::Matrix:
        effect->SetMatrix(control.param, &value);
        break;
    case ControlOutput::Visibility:
        break;
    }
}

}  // namespace

// Evaluated once per assignment in the planner's traversal order. CloneEffect
// preserves private state; explicitly shared parameters still follow pool order.
void MmeUpdateControlObjects(ModelData* model, MaterialBinding* binding,
                             ModelData* offscreenOwner)
{
    if (!binding || !binding->sas || !binding->sas->effect)
        return;
    for (const auto& control : binding->sas->controls)
        ResolveOneControl(binding->sas->effect, control, model, offscreenOwner);
}

} // namespace mme
