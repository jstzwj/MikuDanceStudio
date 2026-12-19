// Real D3D surfaces through the production snapshot and lifetime entry points.
// The forwarding device injects only creation results; the host edit-mode
// query is controlled so the real OnEndScene callback can cover both modes.
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <vector>
#include <stdexcept>
#include "d3d9_device_fixture.hpp"
#include "../third_party/mmeffect/src/mmeffect/sas_exec.h"
#include "../third_party/mmeffect/src/mmeffect/model_data.h"
static BOOL fixtureEditMode = TRUE;
extern "C" BOOL __cdecl SnapshotFixtureIsEditMode() { return fixtureEditMode; }
#define IsEditMode SnapshotFixtureIsEditMode
#include "../third_party/mmeffect/src/mmeffect/callbacks.cpp"
#undef IsEditMode

namespace {
using Surface = mme::MmeSnapshotCache::Surface;
void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void Hr(HRESULT hr, const char* message) { Check(SUCCEEDED(hr), message); }
struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"Snapshot cache fixture", WS_OVERLAPPED,
        0, 0, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};
template<class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};
Surface Color(IDirect3DDevice9* device, D3DFORMAT format) {
    IDirect3DSurface9* surface = nullptr;
    Hr(device->CreateRenderTarget(128, 128, format, D3DMULTISAMPLE_NONE, 0,
        FALSE, &surface, nullptr), "create fixture color");
    return Surface(surface);
}
Surface Depth(IDirect3DDevice9* device, D3DFORMAT format) {
    IDirect3DSurface9* surface = nullptr;
    Hr(device->CreateDepthStencilSurface(128, 128, format, D3DMULTISAMPLE_NONE,
        0, FALSE, &surface, nullptr), "create fixture depth");
    return Surface(surface);
}
struct Output { Surface color0, color1, depth; };
Output Bound(IDirect3DDevice9* device) {
    IDirect3DSurface9 *c0 = nullptr, *c1 = nullptr, *d = nullptr;
    Hr(device->GetRenderTarget(0, &c0), "read output color0");
    Hr(device->GetRenderTarget(1, &c1), "read output color1");
    Hr(device->GetDepthStencilSurface(&d), "read output depth");
    return {Surface(c0), Surface(c1), Surface(d)};
}
bool Empty(const mme::MmeSnapshotCache& cache) {
    for (const auto& slot : cache.colors)
        if (!slot.exactSize.empty() || !slot.atLeastSize.empty()) return false;
    return cache.depth.exactSize.empty() && cache.depth.atLeastSize.empty();
}
struct ContextScope {
    explicit ContextScope(mme::MmeContext* ctx) { mme::g_context = ctx; }
    ~ContextScope() { mme::g_context = nullptr; }
};

struct TurnDevice : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    DWORD flags = 0;
    int clears = 0;
    bool failSecondTarget = false;
    std::vector<DWORD> targetCalls;

    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD slot, IDirect3DSurface9* surface) override {
        targetCalls.push_back(slot);
        if (slot == 1 && failSecondTarget) {
            failSecondTarget = false;
            return D3DERR_INVALIDCALL;
        }
        return real->SetRenderTarget(slot, surface);
    }
    HRESULT STDMETHODCALLTYPE Clear(DWORD count, const D3DRECT* rects, DWORD mask,
                                    D3DCOLOR color, float depth, DWORD stencil) override {
        ++clears;
        flags = mask;
        return real->Clear(count, rects, mask, color, depth, stencil);
    }
};

void CheckOffscreenTurns(IDirect3DDevice9* real) {
    TurnDevice device(real);
    mme::MmeContext ctx(&device);
    ContextScope scope(&ctx);
    mme::ModelData carrier(real, 1, "post.x", 0, 0, nullptr);
    auto main = Color(real, D3DFMT_A8R8G8B8);
    auto second = Color(real, D3DFMT_A8R8G8B8);
    auto depth = Depth(real, D3DFMT_D24S8);
    auto target = Color(real, D3DFMT_A8R8G8B8);
    auto targetDepth = Depth(real, D3DFMT_D24S8);
    Hr(real->SetRenderTarget(0, main.get()), "bind main color");
    Hr(real->SetRenderTarget(1, second.get()), "bind main MRT");
    Hr(real->SetDepthStencilSurface(depth.get()), "bind main depth");
    const D3DVIEWPORT9 view{3, 5, 80, 60, 0.1f, 0.9f};
    Hr(real->SetViewport(&view), "set main viewport");
    mme::SasResource offscreen;
    offscreen.surface = target.get();
    offscreen.offscreenDepth = targetDepth.get();
    offscreen.clearColorArgb = 0xff334455;
    offscreen.clearDepth = 0.25f;
    ctx.effectEnabled = 1;
    ctx.renderPassList.emplace_back(&carrier, &offscreen, 7);
    Hr(real->BeginScene(), "start turn test");
    for (unsigned bits = 0; bits < 4; ++bits) {
        offscreen.hasClearColor = (bits & 1) != 0;
        offscreen.hasClearDepth = (bits & 2) != 0;
        ctx.lastRepeatCount = 2;
        mme::MmeAdvanceRenderPass(ctx, 1);
        Check(ctx.currentBindingTurnId == 7 && ctx.currentBindingObject == &carrier &&
              ctx.currentBindingOffscreen == &offscreen, "active turn");
        mme::MmeAdvanceRenderPass(ctx, 1);
        auto active = Bound(real);
        Check(active.color0.get() == target.get() && active.color1.get() == second.get() &&
              active.depth.get() == targetDepth.get(), "offscreen preserves secondary MRT");
        Check(device.clears == int(bits + 1) && device.flags == (D3DCLEAR_STENCIL | bits),
              "offscreen clears stencil and only annotated color/depth");
        Check(ctx.clearColorMap.size() == (offscreen.hasClearColor ? 2u : 0u) &&
              ctx.clearDepthMap.size() == (offscreen.hasClearDepth ? 1u : 0u),
              "only explicit clears enter the snapshot history");
        ctx.sceneStage = mme::SceneStage::Finished;
        mme::MmeAdvanceRenderPass(ctx, 0);
        D3DVIEWPORT9 restored{};
        Hr(real->GetViewport(&restored), "read main viewport");
        auto after = Bound(real);
        Check(!ctx.currentBindingTurnId && !ctx.currentBindingOffscreen &&
              !ctx.currentBindingObject && after.color0.get() == main.get() &&
              after.color1.get() == second.get() && after.depth.get() == depth.get() &&
              std::memcmp(&restored, &view, sizeof view) == 0, "restore main targets and viewport");
    }

    ctx.SetCurrentTurn(&ctx.renderPassList.front());
    mme::RenderSnapshot indexed{};
    indexed.indexed = true;
    DrawBackground(ctx, &device, indexed);
    Check(ctx.pendingSnapshots.empty(), "offscreen turns skip indexed backgrounds");
    MmeHandleDrawPrimitive(&device, D3DPT_TRIANGLELIST, 0, 2);
    Check(ctx.pendingSnapshots.size() == 1 && !ctx.pendingSnapshots.front().indexed,
          "offscreen turns still capture non-indexed backgrounds");
    ctx.SetCurrentTurn(nullptr);

    ctx.renderPassList.emplace_back(&carrier, &offscreen, 8);
    ctx.lastRepeatCount = 3;
    mme::MmeAdvanceRenderPass(ctx, 2);
    Check(ctx.currentBindingTurnId == 8, "start with the last scheduled turn");
    auto* firstCapture = ctx.stateBlocks.capture();
    mme::MmeAdvanceRenderPass(ctx, 1);
    Check(ctx.currentBindingTurnId == 7 && ctx.stateBlocks.capture() != firstCapture,
          "advance without overwriting state captured by the preceding turn");
    mme::MmeAdvanceRenderPass(ctx, 0);
    mme::MmeAdvanceRenderPass(ctx, 2);
    Check(ctx.lastRepeatCount == 0 && !ctx.currentBindingObject &&
          ctx.clearColorMap.count(main.get()) && ctx.clearDepthMap.at(depth.get()) == 1.0f,
          "the main scene is terminal and stages the restored targets");

    carrier.beginSceneRun(&device);
    carrier.runState()->suspended = true;
    carrier.runState()->redirectedMask = mme::MmeTargetSet::colorBit(0) | mme::MmeTargetSet::depthBit;
    Hr(real->SetRenderTarget(0, target.get()), "redirect suspended target");
    Hr(real->SetDepthStencilSurface(targetDepth.get()), "redirect suspended depth");
    ctx.postprocess.push_back(&carrier);
    ctx.sceneStage = mme::SceneStage::Drawing;
    mme::MmeRunPostEffect(&ctx);
    auto afterAbort = Bound(real);
    D3DVIEWPORT9 restored{};
    Hr(real->GetViewport(&restored), "read viewport after interruption");
    Check(!carrier.runState() && afterAbort.color0.get() == main.get() &&
          afterAbort.color1.get() == second.get() && afterAbort.depth.get() == depth.get() &&
          std::memcmp(&restored, &view, sizeof view) == 0,
          "losing the binding at ScriptExternal restores targets and drops the suspended run");

    D3DCAPS9 caps{};
    Hr(real->GetDeviceCaps(&caps), "read MRT support");
    const DWORD slots = (std::min)(caps.NumSimultaneousRTs, 4ul);
    mme::SasRunState run(&device);
    std::vector<Surface> replacements;
    for (DWORD slot = 0; slot < slots; ++slot) {
        replacements.push_back(Color(real, D3DFMT_A8R8G8B8));
        Hr(real->SetRenderTarget(slot, replacements.back().get()), "redirect MRT");
        run.redirectedMask |= mme::MmeTargetSet::colorBit(slot);
    }
    mme::SasEffect effect;
    mme::SasTechnique script;
    script.script = mme::SasScript{{mme::SasOp::RenderColorTarget0},
                                    {mme::SasOp::RenderColorTarget1},
                                    {mme::SasOp::ClearColor}};
    device.targetCalls.clear();
    device.failSecondTarget = true;
    const int clears = device.clears;
    const HRESULT failure = mme::SasRunTechnique(effect, script, &device, run);
    Check(failure == D3DERR_INVALIDCALL && effect.runFailed && !run.redirectedMask &&
          clears == device.clears, "a rejected MRT switch stops the script before the clear");
    std::vector<DWORD> expected{0, 1};
    for (DWORD slot = 1; slot < slots; ++slot)
        expected.push_back(slot);
    Check(device.targetCalls == expected, "restore only outstanding slots in ascending order");
    mme::MmeTargetSet afterFailure(real);
    for (DWORD slot = 0; slot < slots; ++slot)
        Check(afterFailure.targets[slot] == run.saved.targets[slot], "restore MRT after failure");
    Check(std::memcmp(&afterFailure.viewport, &view, sizeof view) == 0,
          "restore viewport after partial MRT switch");
    Hr(real->EndScene(), "finish turn test");
}

void CheckBackgroundReplay(IDirect3DDevice9* real) {
    TurnDevice device(real);
    mme::MmeContext ctx(&device);
    ContextScope scope(&ctx);

    struct Vertex { float x, y, z, rhw; DWORD color; };
    constexpr DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
    const Vertex vertices[] = {
        {1, 3, 0, 1, 1}, {82, 3, 0, 1, 2}, {82, 64, 0, 1, 3},
        {1, 3, 0, 1, 4}, {82, 64, 0, 1, 5}, {1, 64, 0, 1, 6}
    };
    Com<IDirect3DVertexBuffer9> stream;
    Hr(real->CreateVertexBuffer(sizeof(vertices), 0, fvf, D3DPOOL_MANAGED,
                                &stream.p, nullptr), "create background stream");
    void* data = nullptr;
    Hr(stream->Lock(0, 0, &data, 0), "write background");
    std::memcpy(data, vertices, sizeof(vertices));
    Hr(stream->Unlock(), "unlock background");
    Hr(real->SetFVF(fvf), "set background FVF");
    Hr(real->SetStreamSource(0, stream.p, 0, sizeof(Vertex)), "bind background");
    Hr(real->BeginScene(), "begin background");
    ctx.lastPlanViewport = {2, 4, 80, 60, 0, 1};
    const D3DVIEWPORT9 viewport = {0, 0, 40, 30, 0, 1};
    IDirect3DStateBlock9* firstCapture = nullptr;
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> previousCopy;
    for (int frame = 0; frame < 3; ++frame) {
        ctx.stateBlocks.beginFrame();
        mme::MmeResetRenderPass(&ctx);
        Hr(real->SetViewport(&ctx.lastPlanViewport), "set host viewport");
        MmeHandleDrawPrimitive(&device, D3DPT_TRIANGLELIST, 0, 2);
        Check(ctx.pendingSnapshots.size() == 1 && ctx.pendingSnapshots.front().binding_context,
              "capture non-indexed background before the first model");
        auto* capture = ctx.pendingSnapshots.front().binding_context;
        Hr(real->SetViewport(&viewport), "set redirected viewport");
        mme::MmeRunPostEffect(&ctx);
        mme::MmeRunPostEffect(&ctx);
        Check(ctx.sceneStage == mme::SceneStage::Finished && device.clears == frame + 1,
              "a model-free scene begins and finishes only once");
        Check(ctx.backgroundFixedVbs.size() == 1, "two triangles trigger background correction");
        auto* copy = ctx.backgroundFixedVbs.at(stream.p).Get();
        if (frame == 0)
            firstCapture = capture;
        if (frame == 1)
            Check(copy != previousCopy.Get(), "refresh the first cached copy after a resize");
        if (frame == 2)
            Check(copy == previousCopy.Get(), "reuse the refreshed background copy");
        previousCopy = copy;
        Check(capture == firstCapture, "reuse state blocks across frames");
        Hr(copy->Lock(0, 0, &data, D3DLOCK_READONLY), "inspect corrected background");
        const auto* fixed = static_cast<const Vertex*>(data);
        const bool correct = fixed[0].x == -1 && fixed[0].y == -1 &&
            fixed[2].x == 40 && fixed[2].y == 30 && fixed[5].y == 30 &&
            fixed[5].rhw == 1 && fixed[5].color == 6;
        Hr(copy->Unlock(), "unlock corrected background");
        Check(correct, "scale nonnegative XY and preserve the full vertex stride");
        D3DVIEWPORT9 live{};
        Hr(real->GetViewport(&live), "check replay viewport");
        Check(!std::memcmp(&viewport, &live, sizeof(live)), "state restore retains viewport");
    }
    Hr(real->EndScene(), "end background");
    ctx.ReleaseDeviceResources();
    Check(ctx.backgroundFixedVbs.empty() && ctx.pendingSnapshots.empty() && !ctx.sceneState,
          "device loss invalidates borrowed background state");
    Hr(real->SetStreamSource(0, nullptr, 0, 0), "unbind background");
}

void Run(IDirect3DDevice9* real, D3DPRESENT_PARAMETERS& pp) {
    CheckBackgroundReplay(real);
    CheckOffscreenTurns(real);
    SnapshotDeviceFixture device(real);
    mme::MmeContext ctx(&device);
    ContextScope scope(&ctx);
    ctx.effectEnabled = 0; // EndScene tests maintenance, not unrelated effects.
    auto color0 = Color(real, D3DFMT_A8R8G8B8);
    auto color1 = Color(real, D3DFMT_A8R8G8B8);
    auto other0 = Color(real, D3DFMT_X8R8G8B8);
    auto other1 = Color(real, D3DFMT_X8R8G8B8);
    auto depth = Depth(real, D3DFMT_D24S8);
    auto otherDepth = Depth(real, D3DFMT_D16);
    auto bind = [&](UINT size, bool other = false) {
        Hr(real->SetDepthStencilSurface(nullptr), "unbind depth");
        Hr(real->SetRenderTarget(1, nullptr), "unbind MRT");
        Hr(real->SetRenderTarget(0, other ? other0.get() : color0.get()), "bind color0");
        Hr(real->SetRenderTarget(1, other ? other1.get() : color1.get()), "bind color1");
        Hr(real->SetDepthStencilSurface(other ? otherDepth.get() : depth.get()), "bind depth");
        D3DVIEWPORT9 vp = {0, 0, size, size, 0.0f, 1.0f};
        Hr(real->SetViewport(&vp), "set viewport");
        ctx.persistentTargetSet.capture(&device);
        ctx.persistentLayerEligible = 0;
    };
    auto snapshot = [&](UINT size, bool special, bool other = false) {
        bind(size, other);
        ctx.allowLargerTargets = special;
        Check(mme::MmeSnapshotMainTargets(&ctx, true, true, 0xff123456, 1.0f) == S_OK,
              "production snapshot failed");
        return Bound(real);
    };
    auto a = snapshot(32, false);
    auto b = snapshot(64, false);
    auto again = snapshot(32, false);
    Check(a.color0 == again.color0 && a.color1 == again.color1 && a.depth == again.depth,
          "family A must retain and reuse each slot's A/B/A identity");
    Check(a.color0 != b.color0 && a.color1 != b.color1 && a.depth != b.depth,
          "family A exact-size keys must be distinct");
    Check(device.colorCreates == 4 && device.depthCreates == 2, "family A creation count");
    Check(ctx.snapshotCache.active.size() == 6, "all acquired identities become active");

    // A non-boundary repeat must not clear active; ==N must clear it.
    ctx.renderPassList.resize(2);
    ctx.lastRepeatCount = 1;
    mme::MmeResetRenderPass(&ctx);
    Check(ctx.snapshotCache.active.size() == 6, "non-boundary repeat keeps active");
    ctx.snapshotError = E_FAIL;
    ctx.lastRepeatCount = 2;
    mme::MmeResetRenderPass(&ctx);
    Check(ctx.snapshotCache.active.empty() && ctx.snapshotError == S_OK,
          "first turn resets active identities and the preceding frame's snapshot error");
    again = snapshot(32, false);
    OnEndScene(&device);
    Check(ctx.mainTargetSet.mask == 0 && ctx.persistentTargetSet.mask == 0,
          "EndScene releases both saved sets");
    Check(ctx.snapshotCache.colors[0].exactSize.size() == 1 &&
          ctx.snapshotCache.colors[1].exactSize.size() == 1 &&
          ctx.snapshotCache.depth.exactSize.size() == 1, "edit mode prunes inactive B");
    const auto colorCreates = device.colorCreates, depthCreates = device.depthCreates;
    again = snapshot(32, false);
    Check(device.colorCreates == colorCreates && device.depthCreates == depthCreates,
          "active A survives EndScene");
    b = snapshot(64, false);
    ctx.lastRepeatCount = 2;
    mme::MmeResetRenderPass(&ctx);
    fixtureEditMode = FALSE;
    OnEndScene(&device);
    Check(ctx.snapshotCache.colors[0].exactSize.size() == 2 &&
          ctx.snapshotCache.depth.exactSize.size() == 2, "playback retains inactive entries");
    fixtureEditMode = TRUE;
    OnEndScene(&device);
    Check(Empty(ctx.snapshotCache), "edit mode with empty active set evicts all entries");

    a = snapshot(32, true);
    b = snapshot(32, true, true);
    again = snapshot(16, true);
    Check(a.color0 == again.color0 && a.color1 == again.color1 && a.depth == again.depth,
          "family B retains formats and reuses larger surfaces");
    Check(ctx.snapshotCache.colors[0].atLeastSize.size() == 2 &&
          ctx.snapshotCache.depth.atLeastSize.size() == 2, "family B format keys coexist");
    auto larger = snapshot(64, true);
    Check(larger.color0 != a.color0 && larger.depth != a.depth,
          "family B replaces undersized format only");
    again = snapshot(32, true, true);
    Check(again.color0 == b.color0 && again.depth == b.depth, "other format survives growth");
    again = snapshot(32, false);
    Check(ctx.snapshotCache.colors[0].atLeastSize.empty() &&
          ctx.snapshotCache.depth.atLeastSize.empty(), "switch to A drops B");
    again = snapshot(32, true);
    Check(ctx.snapshotCache.colors[0].exactSize.empty() &&
          ctx.snapshotCache.depth.exactSize.empty(), "switch to B drops A");

    // Too-small family-B nodes become empty before persistent borrowing.
    bind(64);
    ctx.persistentLayerEligible = 1;
    ctx.persistentClearUsed = 0;
    const size_t activeBeforeBorrow = ctx.snapshotCache.active.size();
    Check(mme::MmeSnapshotMainTargets(&ctx, true, true, 0, 1) == S_OK, "persistent snapshot");
    auto borrowed = Bound(real);
    Check(borrowed.color0 == color0 && borrowed.color1 == color1 && borrowed.depth == depth,
          "persistent surfaces returned directly");
    Check(ctx.persistentClearUsed == 1 && ctx.snapshotCache.active.size() == activeBeforeBorrow,
          "persistent hit does not mark active");
    Check(ctx.snapshotCache.colors[0].atLeastSize.size() == 1 &&
          !ctx.snapshotCache.colors[0].atLeastSize.begin()->second &&
          !ctx.snapshotCache.depth.atLeastSize.begin()->second,
          "persistent hit retains existing empty format nodes");

    // Inject two distinct failures into real device creation boundaries.
    bind(48);
    ctx.allowLargerTargets = 0;
    device.colorResults = {E_OUTOFMEMORY, D3DERR_INVALIDCALL};
    device.depthResults = {D3DERR_NOTAVAILABLE};
    Check(mme::MmeSnapshotMainTargets(&ctx, true, true, 0, 1) == E_OUTOFMEMORY,
          "snapshot returns first creation failure");
    Check(ctx.snapshotError == D3DERR_NOTAVAILABLE,
          "manager retains latest creation failure");
    Check(Empty(ctx.snapshotCache) && ctx.mainTargetSet.mask == 0 &&
          ctx.persistentTargetSet.mask == 0, "failure clears both families and saved sets");
    again = Bound(real);
    Check(again.color0 == color0 && again.color1 == color1 && again.depth == depth,
          "failure restores the input bindings");

    // A successful earlier slot must survive working-set cleanup after a
    // later failure; also exercise the original hr!=0 test with S_FALSE.
    bind(48);
    device.colorResults = {S_OK, S_FALSE};
    Check(mme::MmeSnapshotMainTargets(&ctx, true, true, 0, 1) == S_FALSE,
          "positive nonzero creation result is a snapshot failure");
    Check(Empty(ctx.snapshotCache), "partial success is released on failure");
    again = snapshot(32, false);
    const size_t activeBeforeReset = ctx.snapshotCache.active.size();
    OnLostDevice(&device);
    std::printf("after device loss: cache empty=%d, main mask=%u, persistent mask=%u\n",
        Empty(ctx.snapshotCache), ctx.mainTargetSet.mask, ctx.persistentTargetSet.mask);
    Check(Empty(ctx.snapshotCache) && ctx.mainTargetSet.mask == 0 &&
          ctx.persistentTargetSet.mask == 0, "device-loss entry clears caches and saved sets");
    Check(ctx.snapshotCache.active.size() == activeBeforeReset,
          "reset cleanup preserves non-owning active identities until repeat boundary");

    // Remove every external/default-pool reference and actually reset D3D.
    a = {}; b = {}; again = {}; larger = {}; borrowed = {};
    Hr(real->SetRenderTarget(1, nullptr), "unbind MRT before reset");
    Hr(real->SetDepthStencilSurface(nullptr), "unbind depth before reset");
    IDirect3DSurface9* backBuffer = nullptr;
    Hr(real->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer), "get backbuffer");
    Hr(real->SetRenderTarget(0, backBuffer), "restore backbuffer");
    backBuffer->Release();
    color0.reset(); color1.reset(); other0.reset(); other1.reset(); depth.reset(); otherDepth.reset();
    Hr(real->Reset(&pp), "real Reset after cache release");
    std::puts("snapshot cache: A/B/A, MRT/depth, family switch/growth, repeat boundary, edit/playback, persistent borrow, failures and real Reset passed");
}
}

int main() {
    Window window;
    Com<IDirect3D9> d3d;
    d3d.p = Direct3DCreate9(D3D_SDK_VERSION);
    if (!window.handle || !d3d.p) {
        std::puts("SKIP: window creation or Direct3DCreate9 unavailable"); return 77;
    }
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window.handle; pp.BackBufferWidth = pp.BackBufferHeight = 128;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    Com<IDirect3DDevice9> device;
    const HRESULT created = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window.handle,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device.p);
    if (FAILED(created)) {
        std::printf("SKIP: HAL CreateDevice failed: %08lx\n", created); return 77;
    }
    D3DCAPS9 caps = {};
    device->GetDeviceCaps(&caps);
    if (caps.NumSimultaneousRTs < 2) {
        std::puts("SKIP: device supports fewer than two simultaneous render targets"); return 77;
    }
    try { Run(device.p, pp); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
    return 0;
}
