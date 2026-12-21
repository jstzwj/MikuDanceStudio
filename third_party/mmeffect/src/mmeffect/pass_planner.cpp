#include "pass_planner.h"

#include <algorithm>
#include <cstdint>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

#include "mmhack_api.h"

#include "effect_engine.h"
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"
#include "model_data.h"
#include "sas_interpreter.h"
#include "sas_exec.h"

namespace mme {

namespace {

struct SasQuadVertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;
};

} // namespace

HRESULT SasDefaultDrawBufferPass(ID3DXEffect* effect, IDirect3DDevice9* device, int passIndex)
{
    if (device == nullptr) {
        return E_POINTER;
    }
    D3DVIEWPORT9 vp;
    memset(&vp, 0, sizeof(vp));
    device->GetViewport(&vp);
    if (effect == nullptr) {
        return S_OK;
    }
    auto* walkCtx = g_context;
    auto* walkCarrier = walkCtx ? walkCtx->activeDraw.model : nullptr;
    if (walkCarrier && walkCarrier->renderClass() == kSasOrderPostprocess)
        MmeEraseStagedClearColor(walkCtx);

    Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> savedDecl;
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> savedStreamVb;
    UINT savedStreamOffset = 0;
    UINT savedStreamStride = 0;
    Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> savedIndices;
    device->GetVertexDeclaration(&savedDecl);
    device->GetStreamSource(0, &savedStreamVb, &savedStreamOffset,
                            &savedStreamStride);
    device->GetIndices(&savedIndices);
    DWORD rsZEnable = 0;
    DWORD rsLighting = 0;
    DWORD rsStencil = 0;
    DWORD rsMultisample = 0;
    device->GetRenderState(D3DRS_ZENABLE, &rsZEnable);
    device->GetRenderState(D3DRS_LIGHTING, &rsLighting);
    device->GetRenderState(D3DRS_STENCILENABLE, &rsStencil);
    device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &rsMultisample);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, 0);
    device->SetRenderState(D3DRS_STENCILENABLE, 0);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
    UINT passes = 0;
    HRESULT hr = effect->Begin(&passes, 0);
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line), "QuadPass: Begin FAILED hr=0x%08X\n",
                      static_cast<unsigned int>(hr));
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    if (walkCarrier)
        MmeBindPassParameters(walkCarrier, walkCtx->activeDraw.binding, walkCarrier->snapshot());
    const float w = static_cast<float>(vp.Width);
    const float h = static_cast<float>(vp.Height);
    const float xLeft = -1.0f - (1.0f / w) * 2.0f;
    const float yTop = (1.0f / h) * 2.0f + 1.0f;
    const float uLeft = -(1.0f / w);
    const float vTop = -(1.0f / h);
    SasQuadVertex quad[4] = {
        { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f },
        { xLeft, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, uLeft, 1.0f },
        { xLeft, yTop, 0.0f, 0.0f, 0.0f, 0.0f, uLeft, vTop },
        { 1.0f, yTop, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, vTop },
    };
    device->SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
    hr = effect->BeginPass(static_cast<UINT>(passIndex));
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line), "QuadPass: BeginPass(%d) FAILED hr=0x%08X\n",
                      passIndex, static_cast<unsigned int>(hr));
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    hr = device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, quad,
                                 sizeof(SasQuadVertex));
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line),
                      "QuadPass: DrawPrimitiveUP FAILED hr=0x%08X (vp=%ux%u)\n",
                      static_cast<unsigned int>(hr), vp.Width, vp.Height);
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    hr = effect->EndPass();
    if (FAILED(hr)) {
        return hr;
    }
    hr = effect->End();
    if (FAILED(hr)) {
        return hr;
    }
    device->SetRenderState(D3DRS_ZENABLE, rsZEnable);
    device->SetRenderState(D3DRS_LIGHTING, rsLighting);
    device->SetRenderState(D3DRS_STENCILENABLE, rsStencil);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, rsMultisample);
    device->SetVertexDeclaration(savedDecl.Get());
    device->SetStreamSource(0, savedStreamVb.Get(), savedStreamOffset,
                            savedStreamStride);
    device->SetIndices(savedIndices.Get());
    return hr;
}

namespace {

class DrawScope {
public:
    DrawScope(MmeContext& ctx, ModelData* model, MaterialBinding* binding, SasTechnique* technique)
        : current_(ctx.activeDraw), previous_(current_)
    {
        current_ = {model, binding, technique};
    }

    ~DrawScope() { current_ = previous_; }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;

private:
    MmeDrawContext& current_;
    MmeDrawContext previous_;
};

class VertexIndexStream {
public:
    explicit VertexIndexStream(IDirect3DDevice9* device) : device_(device) {}
    VertexIndexStream(const VertexIndexStream&) = delete;
    VertexIndexStream& operator=(const VertexIndexStream&) = delete;

    ~VertexIndexStream()
    {
        if (saved_) {
            device_->SetVertexDeclaration(saved_.Get());
            device_->SetStreamSource(1, nullptr, 0, 0);
        }
    }

    void bind(MmeVertexIndices& cache, int vertexCount)
    {
        if (vertexCount <= 0 || static_cast<UINT>(vertexCount) > UINT_MAX / sizeof(float))
            return;
        DWORD fvf = 0;
        Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> original;
        if (device_->GetFVF(&fvf) != S_OK || !fvf ||
            device_->GetVertexDeclaration(&original) != S_OK || !original)
            return;

        auto& declaration = cache.declarations[fvf];
        if (!declaration) {
            D3DVERTEXELEMENT9 elements[256]{};
            UINT count = 256;
            if (original->GetDeclaration(elements, &count) != S_OK || count < 2 || count >= 256)
                return;
            elements[count] = D3DDECL_END();
            elements[count - 1] = {1, 0, D3DDECLTYPE_FLOAT1, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_PSIZE, 15};
            if (device_->CreateVertexDeclaration(elements, &declaration) != S_OK)
                return;
        }

        const UINT count = static_cast<UINT>(vertexCount);
        if (cache.capacity < count) {
            Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> buffer;
            if (device_->CreateVertexBuffer(count * sizeof(float), D3DUSAGE_WRITEONLY, D3DFVF_PSIZE,
                                            D3DPOOL_MANAGED, &buffer, nullptr) != S_OK)
                return;
            void* data = nullptr;
            if (buffer->Lock(0, 0, &data, D3DLOCK_NOSYSLOCK) != S_OK)
                return;
            auto* indices = static_cast<float*>(data);
            for (UINT i = 0; i < count; ++i)
                indices[i] = static_cast<float>(i);
            buffer->Unlock();
            cache.buffer = std::move(buffer);
            cache.capacity = count;
        }
        if (device_->SetVertexDeclaration(declaration.Get()) != S_OK)
            return;
        if (device_->SetStreamSource(1, cache.buffer.Get(), 0, sizeof(float)) != S_OK) {
            device_->SetVertexDeclaration(original.Get());
            return;
        }
        saved_ = std::move(original);
    }

private:
    IDirect3DDevice9* device_;
    Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> saved_;
};

HRESULT DrawGeometryPass(MmeContext& ctx, ID3DXEffect* effect, int passIndex)
{
    const auto& draw = ctx.activeDraw;
    if (!draw.model)
        return S_OK;
    const auto& snap = draw.model->snapshot();
    if (snap.subset_index < 0)
        return S_OK;
    if (draw.model->renderClass() == kSasOrderPostprocess)
        MmeEraseStagedClearColor(&ctx);
    if (!effect)
        return snap.drawIndexed(ctx.device());

    VertexIndexStream indices(ctx.device());
    if (draw.technique && passIndex >= 0 &&
        static_cast<size_t>(passIndex) < draw.technique->passes.size() &&
        draw.technique->passes[passIndex].needsPsize15)
        indices.bind(ctx.vertexIndices, draw.model->vertexCount());

    UINT passes = 0;
    HRESULT hr = effect->Begin(&passes, 0);
    if (hr != S_OK)
        return hr;
    MmeBindPassParameters(draw.model, draw.binding, snap);
    hr = effect->BeginPass(static_cast<UINT>(passIndex));
    if (hr != S_OK)
        return hr;
    hr = snap.drawIndexed(ctx.device());
    if (hr != S_OK)
        return hr;
    hr = effect->EndPass();
    if (hr != S_OK)
        return hr;
    hr = effect->End();
    if (hr == S_OK && snap.draw_type == 4 && snap.effect_file_used && g_standardEffect.effect) {
        g_standardEffect.effect->EndPass();
        g_standardEffect.effect->BeginPass(0);
    }
    return hr;
}

long SasHostRunPass(void*, SasEffect* sas, SasDraw kind, int passIndex)
{
    auto* ctx = g_context;
    if (!ctx || !ctx->device())
        return E_POINTER;
    auto* effect = sas ? sas->effect : nullptr;
    if (kind == SasDraw::Buffer)
        return SasDefaultDrawBufferPass(effect, ctx->device(), passIndex);
    return DrawGeometryPass(*ctx, effect, passIndex);
}

unsigned long SasHostGetClearColor(void* /*ctx*/)
{
    return static_cast<unsigned long>(GetClearColor());
}

static MaterialBinding* SceneBinding(ModelData* record)
{
    if (record == nullptr) {
        return nullptr;
    }
    MaterialBinding* binding = MmeFindMaterialBinding(0, record, -1, true);
    if (binding == nullptr && !MmeInOffscreenRenderTurn()) {
        binding = MmeResolveModelEffectBinding(record);
    }
    return binding;
}

void ApplyStateBlock(IDirect3DDevice9* device, IDirect3DStateBlock9* block)
{
    if (!block || !device)
        return;
    D3DVIEWPORT9 viewport{};
    device->GetViewport(&viewport);
    block->Apply();
    device->SetViewport(&viewport);
}

class SceneStateScope {
public:
    explicit SceneStateScope(MmeContext* ctx) : ctx_(ctx)
    {
        if (ctx_->sceneState)
            return;
        block_ = ctx_->stateBlocks.capture();
        ctx_->sceneState = block_;
    }

    ~SceneStateScope()
    {
        if (block_) {
            ApplyStateBlock(ctx_->device(), block_);
            ctx_->sceneState = nullptr;
        }
    }

    SceneStateScope(const SceneStateScope&) = delete;
    SceneStateScope& operator=(const SceneStateScope&) = delete;

private:
    MmeContext* ctx_;
    IDirect3DStateBlock9* block_ = nullptr;
};

enum class ScenePhase { BeforeScene, AfterScene, Full };

static void RunSceneEffect(MmeContext* ctx, ModelData* record, ScenePhase phase)
{
    if (!ctx || !ctx->device() || !record)
        return;
    if (phase == ScenePhase::AfterScene && !record->runState())
        return;

    auto* device = ctx->device();
    auto* binding = SceneBinding(record);
    auto* sas = binding ? binding->sas : nullptr;
    const int techIndex = binding ? binding->sceneTechIndex : -1;
    if (!sas || sas->runFailed || techIndex < 0 || techIndex >= static_cast<int>(sas->techniques.size())) {
        if (phase == ScenePhase::AfterScene) {
            record->runState()->restore(device);
            record->endSceneRun();
        }
        return;
    }

    ApplyStateBlock(device, record->snapshot().binding_context);
    if (phase == ScenePhase::BeforeScene) {
        record->beginSceneRun(device);
    }
    if (phase != ScenePhase::AfterScene) {
        record->setDrawTypeIndex(record->snapshot().draw_type_index);
        MmeBindModelParameters(record, binding, record->snapshot());
    }

    auto& tech = sas->techniques[techIndex];
    DrawScope scope(*ctx, record, binding, &tech);
    switch (phase) {
        case ScenePhase::BeforeScene:
            SasRunTechnique(*sas, tech, device, *record->runState(), SasRunMode::ToExternal);
            break;
        case ScenePhase::AfterScene:
            SasRunTechnique(*sas, tech, device, *record->runState());
            break;
        case ScenePhase::Full: {
            SasRunState state(device);
            SasRunTechnique(*sas, tech, device, state);
            break;
        }
    }
    if (phase == ScenePhase::AfterScene) {
        record->endSceneRun();
    }
}

} // namespace

void SasEnsureHostCallbacksInstalled()
{
    static bool installed = false;
    if (installed) {
        return;
    }
    SasHostCallbacks callbacks{};
    callbacks.ctx = nullptr;
    callbacks.RunPass = &SasHostRunPass;
    callbacks.GetClearColor = &SasHostGetClearColor;
    SasSetHostCallbacks(callbacks);
    installed = true;
}

void MmeDrawModel(ModelData* model, const RenderSnapshot& snap)
{
    auto* ctx = g_context;
    if (!model || !ctx || !ctx->device() || snap.subset_index < 0)
        return;

    if (MmeInOffscreenRenderTurn()) {
        if (!MmeHasOffscreenDefaultEffectRow(model, snap.subset_index) ||
            MmeOffscreenDefaultEffectHides(model, snap.subset_index))
            return;
    } else if (!MmeEmmEffectiveSubsetShown(model, snap.subset_index)) {
        return;
    }

    auto* binding = MmePrepareModelDraw(model, snap);
    auto* sas = binding ? binding->sas : nullptr;
    const int index = sas ? binding->drawTechniques.select(snap.draw_type_index, snap.subset_index,
        snap.base_texture_present != 0, static_cast<int>(snap.sphere_mode) > 0, snap.toon_used != 0) : -1;
    if (!sas || !sas->effect || sas->runFailed || index < 0) {
        snap.drawIndexed(ctx->device());
        return;
    }

    auto& technique = sas->techniques[index];
    DrawScope scope(*ctx, model, binding, &technique);
    SasRunState state(ctx->device());
    SasRunTechnique(*sas, technique, ctx->device(), state);
}

void MmeResetRenderPass(MmeContext* ctx)
{
    if (!ctx)
        return;
    for (const auto& model : ctx->models())
        model->resetPass();
    ctx->pendingSnapshots.clear();
    ctx->clearColorMap.clear();
    ctx->clearDepthMap.clear();
    ctx->modelDrawStarted = false;
    ctx->lastDrawnModel = nullptr;
    ctx->sceneState = nullptr;
    ctx->sceneStage = SceneStage::Pending;

    if (ctx->lastRepeatCount == static_cast<int>(ctx->renderPassList.size())) {
        ctx->cachedTargetSet.capture(ctx->device());
        ctx->persistentTargetSet.capture(ctx->device());
        ctx->mainTargetSet.reset();
        ctx->persistentClearUsed = false;
        ctx->persistentLayerEligible = true;
        ctx->snapshotCache.active.clear();
        ctx->snapshotError = S_OK;
        ctx->allowLargerTargets = std::none_of(ctx->postprocess.begin(), ctx->postprocess.end(),
            [](const ModelData* model) {
                return model && model->scriptClass() != kSasClassScene && model->drawsGeometry();
            });
    }
    if (ctx->lastRepeatCount == 0) {
        ctx->postClearColor = GetClearColor();
        MmeStageClearColor(ctx, ctx->postClearColor);
        MmeStageClearDepth(ctx, 1.0f);
    }
}

struct StagedClear {
    D3DCOLOR color = GetClearColor();
    float depth = 1.0f;
    bool colorsValid = false;
    bool depthStaged = false;
};

static StagedClear ReadStagedClear(const MmeContext& ctx, const MmeTargetSet& current)
{
    StagedClear clear;
    auto depth = ctx.clearDepthMap.find(current.depth);
    if (current.depth && depth != ctx.clearDepthMap.end()) {
        clear.depth = depth->second;
        clear.depthStaged = true;
    }

    if (!current.targets[0])
        return clear;
    for (int i = 0; i < 4; ++i) {
        auto* target = current.targets[i];
        if (!target)
            continue;
        auto staged = ctx.clearColorMap.find(target);
        if (staged == ctx.clearColorMap.end() || (i && staged->second != clear.color))
            return clear;
        clear.color = staged->second;
    }
    clear.colorsValid = true;
    return clear;
}

static void MmeReportPostEffectFailure(unsigned long hr)
{
    const char* desc = MmeDxErrDescription(hr);
    char hex[16];
    sprintf_s(hex, sizeof(hex), "%08X", static_cast<unsigned int>(hr));
    std::string errorLine = "DirectX Error: ";
    errorLine += (desc != nullptr ? desc : "");
    errorLine += " [";
    errorLine += hex;
    errorLine += "]\n";
    MmeLogWrite(errorLine.c_str(), 0);                          // [L75294]
    std::string message;
    if (MmeIsEnglishUiMode()) {
        message = "Failed to process post effect:\n";           // 0x1800b5988
    } else {
        // Original Japanese prefix in Shift-JIS, including its trailing LF.
        // Explicit bytes preserve the MessageBoxA payload on every build host.
        message = "\x83\x7C\x83\x58\x83\x67\x83\x47\x83\x74\x83\x46"
                  "\x83\x4E\x83\x67\x8F\x88\x97\x9D\x92\x86\x82\xC9"
                  "\x83\x47\x83\x89\x81\x5B\x82\xAA\x94\xAD\x90\xB6"
                  "\x82\xB5\x82\xDC\x82\xB5\x82\xBD:\n";
    }
    message += errorLine;
    if (MmeLogShouldShowMessageBox(message.c_str())) {
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect",
                    MB_ICONERROR);                              // [L75346]
    }
}

static bool FitsSnapshot(IDirect3DSurface9* surface, const MmeSnapshotCache::Key& key)
{
    D3DSURFACE_DESC desc{};
    return surface && SUCCEEDED(surface->GetDesc(&desc)) &&
           key.width <= desc.Width && key.height <= desc.Height &&
           (key.format == D3DFMT_UNKNOWN || key.format == desc.Format);
}

static IDirect3DSurface9* AcquireSnapshot(MmeContext& ctx, MmeSnapshotCache::Slot& slot,
                                         IDirect3DSurface9* persistent, D3DFORMAT format)
{
    auto& cache = ctx.snapshotCache;
    auto* device = cache.device.Get();
    const bool depth = &slot == &cache.depth;
    const bool allowLarger = ctx.allowLargerTargets;
    const D3DVIEWPORT9& vp = ctx.mainTargetSet.viewport;
    const MmeSnapshotCache::Key key = {vp.Width, vp.Height, format};
    if (IDirect3DSurface9* cached = slot.Find(key, allowLarger)) {
        cache.active.insert(cached);
        return cached;
    }
    if (allowLarger && ctx.persistentLayerEligible &&
        FitsSnapshot(persistent, key)) {
        ctx.persistentClearUsed = true;
        return persistent;
    }

    D3DSURFACE_DESC sampleDesc{};
    auto* multisampleSource = depth ? persistent : ctx.persistentTargetSet.targets[0];
    if (multisampleSource == nullptr) {
        multisampleSource = ctx.mainTargetSet.targets[0];
    }
    if (multisampleSource != nullptr) multisampleSource->GetDesc(&sampleDesc);

    IDirect3DSurface9* created = nullptr;
    const HRESULT hr = depth
        ? device->CreateDepthStencilSurface(
              vp.Width, vp.Height, format, sampleDesc.MultiSampleType,
              sampleDesc.MultiSampleQuality, FALSE, &created, nullptr)
        : device->CreateRenderTarget(
              vp.Width, vp.Height, format, sampleDesc.MultiSampleType,
              sampleDesc.MultiSampleQuality, FALSE, &created, nullptr);
    MmeSnapshotCache::Surface owner(created);
    if (hr != S_OK || created == nullptr) {
        ctx.snapshotError = hr != S_OK ? hr : E_FAIL;
        return nullptr;
    }
    slot.Store(key, allowLarger, std::move(owner));
    cache.active.insert(created);
    return created;
}

HRESULT MmeSnapshotMainTargets(MmeContext* ctx, bool clearColorsValid,
                               bool depthStaged, D3DCOLOR clearColor,
                               float clearDepth)
{
    auto* device = ctx ? ctx->device() : nullptr;
    if (!device)
        return E_POINTER;

    auto& mgr = ctx->mainTargetSet;
    const bool allowLarger = ctx->allowLargerTargets;
    ctx->snapshotCache.DiscardInactiveFamily(allowLarger);
    mgr.capture(device);
    MmeTargetSet work(device);

    HRESULT firstError = S_OK;
    auto acquire = [&](IDirect3DSurface9*& slot, IDirect3DSurface9* replacement) {
        if (replacement)
            MmeTargetSet::replace(slot, replacement);
        else if (firstError == S_OK)
            firstError = ctx->snapshotError;
    };
    for (int i = 0; i < 4; ++i) {
        if (!mgr.targets[i])
            continue;
        D3DSURFACE_DESC desc{};
        mgr.targets[i]->GetDesc(&desc);
        acquire(work.targets[i], AcquireSnapshot(*ctx, ctx->snapshotCache.colors[i],
                                                 ctx->persistentTargetSet.targets[i], desc.Format));
    }
    if (mgr.depth) {
        D3DSURFACE_DESC desc{};
        mgr.depth->GetDesc(&desc);
        acquire(work.depth, AcquireSnapshot(*ctx, ctx->snapshotCache.depth,
                                           ctx->persistentTargetSet.depth, desc.Format));
    }
    if (firstError != S_OK) {
        mgr.restore(device);
        ctx->ReleaseMainSnapshotCache();
        return firstError;
    }

    const RECT area{0, 0, static_cast<LONG>(mgr.viewport.Width),
                    static_cast<LONG>(mgr.viewport.Height)};
    const RECT* dest = allowLarger ? &area : nullptr;
    bool clearColorNow = clearColorsValid;
    for (int i = 0; !clearColorNow && i < 4; ++i) {
        if (work.targets[i])
            clearColorNow = FAILED(device->StretchRect(mgr.targets[i], nullptr,
                                                       work.targets[i], dest, D3DTEXF_NONE));
    }
    const bool clearDepthNow = work.depth && (depthStaged || allowLarger ||
        FAILED(device->StretchRect(mgr.depth, nullptr, work.depth, nullptr, D3DTEXF_NONE)));

    work.restore(device);
    DWORD clearFlags = (clearColorNow ? D3DCLEAR_TARGET : 0u) |
                       (clearDepthNow ? (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)
                                      : 0u);
    if (clearFlags != 0) {
        device->Clear(0, nullptr, clearFlags, clearColor, clearDepth, 0);
    }

    return S_OK;
}

static void BeginOffscreenTurn(MmeContext* ctx)
{
    auto* device = ctx->device();
    auto* offscreen = ctx->currentBindingOffscreen;
    if (!device || !ctx->currentBindingObject || !offscreen)
        return;

    DWORD multisample = FALSE;
    device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &multisample);
    offscreen->passSnapshotGate = multisample && offscreen->antiAlias && !offscreen->passSnapshotFailed;

    device->SetRenderTarget(0, offscreen->surface.Get());
    device->SetDepthStencilSurface(offscreen->offscreenDepth.Get());
    D3DVIEWPORT9 viewport{};
    device->GetViewport(&viewport);
    viewport.X = 0;
    viewport.Y = 0;
    D3DSURFACE_DESC desc{};
    if (offscreen->surface && SUCCEEDED(offscreen->surface->GetDesc(&desc))) {
        viewport.Width = desc.Width;
        viewport.Height = desc.Height;
    }
    device->SetViewport(&viewport);

    DWORD flags = D3DCLEAR_STENCIL;
    if (offscreen->hasClearColor)
        flags |= D3DCLEAR_TARGET;
    if (offscreen->hasClearDepth)
        flags |= D3DCLEAR_ZBUFFER;
    device->Clear(0, nullptr, flags, offscreen->clearColorArgb, offscreen->clearDepth, 0);

    if (offscreen->hasClearColor)
        MmeStageClearColor(ctx, offscreen->clearColorArgb);
    if (offscreen->hasClearDepth)
        MmeStageClearDepth(ctx, offscreen->clearDepth);
}

static void FixupBackgroundQuad(MmeContext& ctx, const D3DVIEWPORT9& viewport)
{
    const auto& original = ctx.lastPlanViewport;
    if (viewport.X || viewport.Y || !original.Width || !original.Height ||
        (!original.X && !original.Y && viewport.Width == original.Width && viewport.Height == original.Height))
        return;

    auto* device = ctx.device();
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) || !(fvf & D3DFVF_XYZRHW))
        return;

    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> stream;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &stream, &offset, &stride)) || !stream)
        return;
    auto cached = ctx.backgroundFixedVbs.find(stream.Get());
    if (cached != ctx.backgroundFixedVbs.end() && !ctx.refreshBackground) {
        device->SetStreamSource(0, cached->second.Get(), offset, stride);
        return;
    }

    constexpr UINT vertices = 6;
    constexpr UINT positionSize = 4 * sizeof(float);
    D3DVERTEXBUFFER_DESC desc{};
    if (FAILED(stream->GetDesc(&desc)) || stride < positionSize || desc.Size < positionSize ||
        stride > (desc.Size - positionSize) / (vertices - 1))
        return;

    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> copy;
    void* src = nullptr;
    if (FAILED(stream->Lock(0, 0, &src, D3DLOCK_READONLY)))
        return;
    void* dst = nullptr;
    if (FAILED(device->CreateVertexBuffer(desc.Size, 0, fvf, D3DPOOL_MANAGED, &copy, nullptr)) ||
        !copy || FAILED(copy->Lock(0, 0, &dst, D3DLOCK_DISCARD))) {
        stream->Unlock();
        return;
    }

    std::memcpy(dst, src, desc.Size);
    stream->Unlock();
    for (UINT i = 0; i < vertices; ++i) {
        auto* vertex = static_cast<unsigned char*>(dst) + i * stride;
        float xy[2];
        std::memcpy(xy, vertex, sizeof(xy));
        xy[0] -= static_cast<float>(original.X);
        xy[1] -= static_cast<float>(original.Y);
        if (xy[0] >= 0.0f)
            xy[0] = viewport.Width * xy[0] / original.Width;
        if (xy[1] >= 0.0f)
            xy[1] = viewport.Height * xy[1] / original.Height;
        std::memcpy(vertex, xy, sizeof(xy));
    }
    copy->Unlock();
    device->SetStreamSource(0, copy.Get(), offset, stride);
    // Refresh once more on the first cache hit after a viewport change.
    ctx.refreshBackground = cached == ctx.backgroundFixedVbs.end();
    ctx.backgroundFixedVbs.insert_or_assign(stream.Get(), std::move(copy));
}

static void ReplayBackground(MmeContext* ctx)
{
    auto* device = ctx->device();
    if (!device)
        return;
    D3DVIEWPORT9 viewport{};
    device->GetViewport(&viewport);
    for (const auto& snap : ctx->pendingSnapshots) {
        if (snap.binding_context)
            snap.binding_context->Apply();
        device->SetViewport(&viewport);
        if (!snap.indexed && snap.primitive_type == D3DPT_TRIANGLELIST && snap.primitive_count == 2)
            FixupBackgroundQuad(*ctx, viewport);
        snap.draw(device);
    }
}

void MmeAdvanceRenderPass(MmeContext& ctx, int remaining)
{
    if (ctx.lastRepeatCount == 0 || remaining == ctx.lastRepeatCount)
        return;
    const int count = static_cast<int>(ctx.renderPassList.size());
    if (remaining < 0 || remaining > count)
        return;

    ctx.lastRepeatCount = remaining;
    const bool offscreen = ctx.effectEnabled && count > 0;
    if (offscreen && remaining < count) {
        MmeRunPostEffect(&ctx);
        auto* completed = ctx.renderPassList[remaining].offscreen;
        if (completed && completed->texture)
            completed->texture->GenerateMipSubLevels();
        if (remaining == 0)
            ctx.cachedTargetSet.restore(ctx.device());
    }

    ctx.SetCurrentTurn(nullptr);
    MmeResetRenderPass(&ctx);
    if (!offscreen)
        return;

    if (ctx.device())
        ctx.device()->EndScene();
    if (remaining > 0) {
        ctx.SetCurrentTurn(&ctx.renderPassList[remaining - 1]);
        BeginOffscreenTurn(&ctx);
    }
    if (ctx.device())
        ctx.device()->BeginScene();
}

static void ResolveSceneTargets(MmeContext* ctx)
{
    auto* device = ctx->device();
    auto& saved = ctx->mainTargetSet;
    if (!device || !saved.mask)
        return;

    MmeTargetSet live(device);
    const RECT area{0, 0, static_cast<LONG>(saved.viewport.Width),
                    static_cast<LONG>(saved.viewport.Height)};
    const RECT* source = ctx->allowLargerTargets ? &area : nullptr;
    for (int slot = 0; slot < 4; ++slot) {
        if (live.targets[slot] && saved.targets[slot])
            device->StretchRect(live.targets[slot], source, saved.targets[slot], nullptr, D3DTEXF_NONE);
    }
    if (!ctx->allowLargerTargets && live.depth && saved.depth)
        device->StretchRect(live.depth, nullptr, saved.depth, nullptr, D3DTEXF_NONE);

    saved.restore(device);
    saved.reset();
}

static void ClearMainTargets(MmeContext* ctx)
{
    ctx->postClearColor = GetClearColor();
    const auto color = ctx->clearColorMap.find(ctx->cachedTargetSet.targets[0]);
    const auto depth = ctx->clearDepthMap.find(ctx->cachedTargetSet.depth);
    MmeTargetSet current(ctx->device());
    ctx->cachedTargetSet.restore(ctx->device());
    ctx->device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                       color == ctx->clearColorMap.end() ? ctx->postClearColor : color->second,
                       depth == ctx->clearDepthMap.end() ? 1.0f : depth->second, 0);
    current.restore(ctx->device());
}

void MmeRunPostEffect(MmeContext* ctx)
{
    if (!ctx || ctx->sceneStage == SceneStage::Finished)
        return;

    SceneStateScope scene(ctx);
    MmeBeginSceneEffects(ctx);
    ctx->sceneStage = SceneStage::Finished;

    auto* device = ctx->device();
    const bool main = !ctx->currentBindingObject;
    const bool resolve = main ? ctx->snapshotReady
                              : ctx->currentBindingOffscreen && ctx->currentBindingOffscreen->passSnapshotGate;
    if (device && resolve) {
        device->EndScene();
        ResolveSceneTargets(ctx);
        if (main && ctx->persistentClearUsed)
            ClearMainTargets(ctx);
        device->BeginScene();
    }

    for (auto* record : ctx->postprocess)
        RunSceneEffect(ctx, record, ScenePhase::AfterScene);
}

static void SnapshotSceneTargets(MmeContext& ctx, unsigned mask, SasResource* offscreen)
{
    auto* device = ctx.device();
    device->EndScene();
    MmeTargetSet current(device, mask);
    const auto clear = ReadStagedClear(ctx, current);
    if (!offscreen && (!ctx.clearColorMap.count(ctx.cachedTargetSet.targets[0]) ||
                       !ctx.clearDepthMap.count(ctx.cachedTargetSet.depth)))
        ctx.persistentLayerEligible = false;

    const HRESULT hr = MmeSnapshotMainTargets(&ctx, clear.colorsValid, clear.depthStaged,
                                              clear.color, clear.depth);
    if (hr != S_OK) {
        if (offscreen) {
            offscreen->passSnapshotGate = false;
            offscreen->passSnapshotFailed = true;
        } else {
            ctx.snapshotFailed = true;
        }
        MmeReportPostEffectFailure(hr);
    } else if (!offscreen) {
        ctx.snapshotReady = true;
    }
    device->BeginScene();
}

void MmeBeginSceneEffects(MmeContext* ctx)
{
    if (!ctx || ctx->sceneStage != SceneStage::Pending)
        return;
    ctx->sceneStage = SceneStage::Drawing;
    SceneStateScope scene(ctx);
    auto* device = ctx->device();
    DWORD multisample = FALSE;
    if (device)
        device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &multisample);

    // ScriptExternal opens the scene effects in reverse order and resumes them in order.
    unsigned redirected = 0;
    for (auto it = ctx->postprocess.rbegin(); it != ctx->postprocess.rend(); ++it) {
        auto* record = *it;
        RunSceneEffect(ctx, record, ScenePhase::BeforeScene);
        if (record && record->runState())
            redirected |= record->runState()->redirectedMask;
    }

    if (ctx->currentBindingObject) {
        auto* offscreen = ctx->currentBindingOffscreen;
        if (device && offscreen && offscreen->passSnapshotGate)
            SnapshotSceneTargets(*ctx, MmeTargetSet::all, offscreen);
    } else {
        ctx->snapshotReady = false;
        if (device && multisample && redirected && !ctx->snapshotFailed)
            SnapshotSceneTargets(*ctx, redirected, nullptr);
        if (device && !ctx->snapshotReady)
            device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                          GetClearColor(), 1.0f, 0);
    }

    for (auto* record : ctx->preprocess)
        RunSceneEffect(ctx, record, ScenePhase::Full);
    if (!ctx->currentBindingObject)
        ReplayBackground(ctx);
}

} // namespace mme
