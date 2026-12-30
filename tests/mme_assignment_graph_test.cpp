#include "effect_engine.h"
#include "emm_manager.h"
#include "ini_file.h"
#include "mme_test_runtime.hpp"
#include "mme_message_fixture.hpp"
#include "mme_globals.h"
#include "mme_ui.h"
#include "mme_dlg.h"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include <commctrl.h>
#include <shlobj.h>
#include "pass_planner.h"
#include "sas_exec.h"
#include "material_bind.h"
#include "model_data.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
template<class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};
struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"MME Ray script smoke test", WS_OVERLAPPED,
        0, 0, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};
}

int main() {
    Window window;
    Com<IDirect3D9> d3d;
    d3d.p = Direct3DCreate9(D3D_SDK_VERSION);
    if (!window.handle || !d3d.p) return 77;
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window.handle;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    Com<IDirect3DDevice9> device;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.handle,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device.p))) return 77;
    MmeTestRuntime runtime(device.p);
    auto* ctx = mme::g_context;
    auto directory = std::filesystem::temp_directory_path() /
        ("mme_assignment_test_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    struct Files {
        std::filesystem::path directory;
        ~Files() {
            std::filesystem::remove(directory / "scene.emm");
            std::filesystem::remove(directory / "parent.fx");
            std::filesystem::remove(directory / "child.fx");
            std::filesystem::remove(directory / "prepare.fx");
            std::filesystem::remove(directory / "MMEffect.ini");
            std::filesystem::remove(directory);
        }
    } files{directory};
    auto writeEffect = [&](const char* file, const char* mapping) {
        std::ofstream out(directory / file);
        out << "float4x4 Self : CONTROLOBJECT < string name=\"(self)\"; >;\n"
            << "float4x4 Owner : CONTROLOBJECT < string name=\"(OffscreenOwner)\"; >;\n"
            << "texture SceneColor : OFFSCREENRENDERTARGET < int Width=16; int Height=16;"
            << " string Format=\"A8R8G8B8\"; string DefaultEffect=\"" << mapping << "\"; >;\n"
            << "technique T < string MMDPass=\"object\"; string Script=\"ClEaR=Color;Pass=P;\"; >"
            << " { pass P {} }\n";
        return (directory / file).string();
    };
    const auto childPath = writeEffect("child.fx", "*=none;");
    const auto parentPath = writeEffect("parent.fx", "leaf.pmx=child.fx;*=none;");
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) { ++failures; std::fprintf(stderr, "%s\n", message); }
    };
    // A preprocess technique may consist entirely of a script, with no D3DX passes.
    const auto prepare = (directory / "prepare.x").string();
    std::ofstream(directory / "prepare.fx") << R"FX(
        float Script : STANDARDSGLOBAL < string ScriptClass="scene";
            string ScriptOrder="preprocess"; string ScriptOutput="color"; > = 0.8;
        float4 Tint = float4(1,0,1,1);
        technique Prepare < string Script="ClearSetColor=Tint;Clear=Color;"; > {}
    )FX";
    mme::MmeRegisterModelData(4, prepare.c_str(), 0, 1, nullptr);
    auto* carrier = ctx->findModel(4);
    carrier->setPlan({1});
    mme::MmeBuildRenderPlan(ctx, {{1, carrier}});
    mme::MmeBeginSceneEffects(ctx);
    Com<IDirect3DSurface9> target, pixels;
    D3DLOCKED_RECT lock{};
    if (FAILED(device->GetRenderTarget(0, &target.p)) ||
        FAILED(device->CreateOffscreenPlainSurface(64, 64, D3DFMT_A8R8G8B8,
                                                   D3DPOOL_SYSTEMMEM, &pixels.p, nullptr)) ||
        FAILED(device->GetRenderTargetData(target.p, pixels.p)) ||
        FAILED(pixels->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return 1;
    check(*static_cast<const DWORD*>(lock.pBits) == 0xFFFF00FF,
          "A script-only scene technique clears the target before geometry");
    pixels->UnlockRect();
    mme::MmeUnregisterModelData(4);
    mme::MmeResetRenderPass(ctx);

    const auto file = (directory / "child.pmx").string();
    for (int cycle = 0; cycle < 2; ++cycle) {
        mme::MmeRegisterModelData(5, file.c_str(), 0, 2, nullptr);
        mme::MmeRegisterModelData(6, file.c_str(), 0, 2, nullptr);
        auto* first = ctx->findModel(6);
        auto* second = ctx->findModel(5);
        first->setPlan({1});
        second->setPlan({2});
        check(!mme::MmeActiveModelBinding(first) && !mme::MmeActiveModelBinding(second),
              "Registration must wait for PMM mapping before allocating targets");
        mme::MmeAssignEffect(6, 1, "none");
        mme::MmeBuildRenderPlan(ctx, {{1, first}, {2, second}});
        auto* base = mme::MmeActiveModelBinding(first);
        auto* clone = mme::MmeActiveModelBinding(second);
        if (!base || !clone) return 1;
        check(base->instance == base->owner && clone->owner == base->owner &&
              clone->instance != base->instance,
              "Render order determines the first instance of a shared effect");
        check(first->subsetEffects().count(1) == 1,
              "Default effect discovery preserves explicit subset assignments");
        // Re-resolving an existing object binding can retire a previous scene order.
        first->setRenderClass(mme::kSasOrderPreprocess);
        second->setRenderClass(mme::kSasOrderPostprocess);
        mme::MmeBuildRenderPlan(ctx, {{1, first}, {2, second}});
        check(ctx->preprocess.empty() && ctx->postprocess.empty() &&
              !first->renderClass() && !second->renderClass(),
              "Scene order must reflect the newly resolved assignments on the same frame");
        std::weak_ptr<mme::LoadedEffect> source = base->owner;
        mme::MmeUnregisterModelData(6);
        check(!source.expired() && clone->sas->resources.front().surface,
              "Removing the first model preserves the second model's target");
        mme::MmeUnregisterModelData(5);
        check(source.expired(), "The last model releases its scene's cached targets");
    }

    mme::MmeRegisterModelData(7, file.c_str(), 0, 2, nullptr);
    auto* watched = ctx->findModel(7);
    watched->setPlan({1, 0, true});
    mme::MmeBuildRenderPlan(ctx, {{1, watched}});
    auto current = [&] { return mme::MmeActiveModelBinding(watched); };
    if (!current() || !current()->instance) return 1;
    // Exercise the actual modeless dialog without displaying it or stealing focus.
    auto app = std::make_unique<mikudancestudio::MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    auto* oldApp = mikudancestudio::g_Block;
    mikudancestudio::g_Block = app.get();
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&controls);
    const auto oldValidation = mme::g_skipValidation;
    const auto ini = (directory / "MMEffect.ini").string();
    std::ofstream(ini) << "[System]\nSkipValidation=true\nEMMAutoSave=true\n";
    mme::MmeLoadSettings(ini);
    HWND dialog = mme::MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), window.handle);
    HWND list = GetDlgItem(dialog, 1003);
    HWND tabs = GetDlgItem(dialog, 1002);
    check(dialog && TabCtrl_GetItemCount(tabs) == 2 && ListView_GetItemCount(list) == 2,
          "The dialog lists the main tab, the offscreen target and the model");
    check((GetMenuState(GetMenu(dialog), 40028, MF_BYCOMMAND) & MF_CHECKED) != 0,
          "The menu starts with the engine's validation policy");
    SendMessageW(dialog, WM_COMMAND, 40028, 0);
    check(!mme::g_skipValidation, "Skip Validation changes the policy used by the compiler");
    std::ifstream saved(ini, std::ios::binary);
    check(std::string(std::istreambuf_iterator<char>(saved), {}) ==
              "[System]\r\nSkipValidation = false\r\nEMMAutoSave = true\r\n\r\n",
          "The dialog persists the changed compiler policy and retains auto save");
    saved.close();
    mme::MmeLoadSettings({});
    mme::g_skipValidation = oldValidation;
    ListView_SetCheckState(list, 0, TRUE);
    check(!ListView_GetItemState(list, 0, LVIS_STATEIMAGEMASK),
          "The default row never accepts a visibility checkbox");
    ListView_SetItemState(list, 1, LVIS_SELECTED, LVIS_SELECTED);
    SendMessageW(dialog, WM_COMMAND, 40006, 0);
    check(!IsWindowEnabled(GetDlgItem(dialog, 1005)), "Expansion is not an edit");
    check(ListView_GetItemCount(list) == 4, "Expand the selected model's two materials");
    TabCtrl_SetCurSel(tabs, 1);
    NMHDR changed = {tabs, 1002, TCN_SELCHANGE};
    SendMessageW(dialog, WM_NOTIFY, changed.idFrom, reinterpret_cast<LPARAM>(&changed));
    ListView_SetCheckState(list, 2, FALSE);
    auto& initialTarget = current()->sas->resources.front();
    check(initialTarget.shownOverrides.count({7, 0}) && watched->subsetShows().empty(),
          "The checkbox updates the selected offscreen material only");
    ListView_SetCheckState(list, 2, TRUE);
    check(initialTarget.shownOverrides.empty(), "A matching checkbox inherits the object again");
    ListView_SetItemState(list, 2, LVIS_SELECTED, LVIS_SELECTED);
    HGLOBAL drop = GlobalAlloc(GHND, sizeof(DROPFILES) + childPath.size() + 2);
    auto* header = static_cast<DROPFILES*>(GlobalLock(drop));
    if (!header) return 1;
    header->pFiles = sizeof(DROPFILES);
    std::memcpy(header + 1, childPath.data(), childPath.size());
    GlobalUnlock(drop);
    SendMessageW(dialog, WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0);
    check(initialTarget.effectOverrides[{7, 0}] == childPath && watched->subsetEffects().empty(),
          "Dropping a .fx file edits the active target and selected material");
    SendMessageW(dialog, WM_COMMAND, 40008, 0);
    check(initialTarget.effectOverrides.empty(), "Reset returns the selected row to its default");
    initialTarget.effectOverrides[{7, 0}] = "special.fx";
    initialTarget.shownOverrides[{7, -1}] = false;
    auto retained = [&] {
        if (!current() || !current()->sas || current()->sas->resources.empty())
            return false;
        const auto& target = current()->sas->resources.front();
        const auto effect = target.effectOverrides.find({7, 0});
        const auto shown = target.shownOverrides.find({7, -1});
        return effect != target.effectOverrides.end() && effect->second == "special.fx" &&
               shown != target.shownOverrides.end() && !shown->second;
    };
    SendMessageW(dialog, WM_COMMAND, 1005, 0);
    check(!IsWindowEnabled(GetDlgItem(dialog, 1005)), "Apply marks the current state as saved");
    const auto oldReload = mme::g_autoReload;
    mme::g_autoReload = 1;
    auto tick = [&] {
        current()->lastFileCheck = GetTickCount() - 101;
        mme::MmeBuildRenderPlan(ctx, {{1, watched}});
    };
    std::weak_ptr<mme::LoadedEffect> beforeEdit = current()->instance;
    const auto oldTime = std::filesystem::last_write_time(childPath);
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(2));
    mme::g_autoReload = false;
    tick();
    check(!beforeEdit.expired() && mme::MmeResolveModelEffectBinding(watched) == current(),
          "An ordinary frame must respect disabled auto reload");
    mme::g_autoReload = true;
    tick();
    check(beforeEdit.expired() && current()->effect, "A change before the first poll reloads");
    check(retained(), "A changed file keeps both offscreen assignments and visibility");
    check(ctx->renderPassList.size() == 1 && ctx->renderPassList.front().assignment == current() &&
          ctx->renderPassList.front().offscreen == &current()->sas->resources.front(),
          "The existing render plan refers to the replacement effect and target");
    check(TabCtrl_GetCurSel(tabs) == 1 && ListView_GetItemCount(list) == 4 &&
          !ListView_GetCheckState(list, 2), "Reload preserves the tab, expanded rows and visibility");
    const auto locked = CreateFileA(childPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (locked == INVALID_HANDLE_VALUE) return 1;
    tick();
    check(current()->effect && current()->missingOnce, "An exclusive writer does not unload a live effect");
    CloseHandle(locked);
    tick();
    check(current()->effect && current()->missingOnce, "An unchanged timestamp keeps the previous miss");
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(3));
    tick();
    check(current()->effect && !current()->missingOnce, "A replacement clears the miss");
    std::filesystem::remove(childPath);
    tick();
    check(current()->effect && current()->missingOnce, "One missing poll preserves the effect");
    tick();
    check(!current()->effect && watched->effectFile() == childPath, "Deletion retains the assignment");
    writeEffect("child.fx", "*=none;");
    tick();
    check(current()->effect && !current()->missingOnce, "A restored effect automatically rebinds");
    check(retained(), "Restoring a deleted file restores offscreen edits");
    const auto errors = messages.size();
    std::ofstream(childPath) << "technique Broken { pass P { syntax error }";
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(4));
    tick();
    check(!current()->effect && messages.size() == errors + 1 && ctx->renderPassList.empty(),
          "Compiler errors retire stale draws and report one diagnostic");
    tick();
    check(!current()->effect && messages.size() == errors + 1,
          "An unchanged broken source cannot trigger repeated compiler dialogs");
    writeEffect("child.fx", "*=none;");
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(5));
    tick();
    check(retained() && ctx->renderPassList.size() == 1, "Repair restores offscreen assignments");
    auto& targetToResize = current()->sas->resources.front();
    targetToResize.viewportRatio = std::array<float, 2>{1, 1};
    targetToResize.format = D3DFMT_D24S8;
    targetToResize.mipLevels = 0;
    std::weak_ptr<mme::LoadedEffect> beforeResize = current()->instance;
    const auto resizeErrors = messages.size();
    const D3DVIEWPORT9 smaller{0, 0, 32, 32, 0, 1};
    check(SUCCEEDED(device->SetViewport(&smaller)), "Resize with an unsupported color format");
    tick();
    check(beforeResize.expired() && !current()->effect && ctx->renderPassList.empty() &&
          messages.size() == resizeErrors + 1, "A failed resize retires the partial effect");
    tick();
    check(!current()->effect && messages.size() == resizeErrors + 1,
          "A failed resize stays suspended until reload");
    const D3DVIEWPORT9 restored{0, 0, 64, 64, 0, 1};
    check(SUCCEEDED(device->SetViewport(&restored)), "Restore the viewport");
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(6));
    tick();
    check(retained() && ctx->renderPassList.size() == 1, "Reload after resize restores target edits");
    mme::g_autoReload = false;
    std::weak_ptr<mme::LoadedEffect> beforeManual = current()->instance;
    mme::MmeUiReloadAllEffects();
    check(beforeManual.expired(), "Manual reload works while polling is disabled");
    check(retained(), "Reload All preserves the selected target's overrides");
    const auto originalDefault = mme::MmeEmmDefaultEffect();
    mme::MmeEmmSetDefaultEffect("temporary.fx");
    watched->setShown(false);
    watched->setSubsetShown(1, false);
    mme::MmeAssignEffect(7, 0, "");
    current()->sas->resources.front().effectOverrides.clear();
    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    check(!IsWindow(dialog) && retained() && mme::MmeEmmDefaultEffect() == originalDefault &&
          !watched->shownRecorded() && watched->subsetShows().empty() &&
          watched->subsetEffects().empty() && !mme::MmeFindMaterialBinding(0, watched, 0, false),
          "Cancel restores all rows to the last Apply even across a source reload");

    dialog = mme::MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), window.handle);
    mme::MmeAssignEffect(7, -1, "");
    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    check(watched->effectFile() == childPath && retained(),
          "Cancel recreates a removed owner and restores its offscreen assignments");
    dialog = mme::MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), window.handle);
    watched->setShown(false);
    SendMessageW(dialog, WM_COMMAND, IDOK, 0);
    check(watched->shownRecorded() && !watched->shown(), "OK keeps live edits");
    dialog = mme::MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), window.handle);
    mme::MmeUnregisterModelData(7);
    check(ListView_GetItemCount(GetDlgItem(dialog, 1003)) == 1 &&
          TabCtrl_GetItemCount(GetDlgItem(dialog, 1002)) == 1,
          "Removing an owner retires its rows and tabs before the next frame");
    mme::MmeRegisterModelData(7, file.c_str(), 0, 2, nullptr);
    mme::MmeDlgRefreshAssignments();
    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    check(!ctx->findModel(7)->shownRecorded() && ctx->findModel(7)->shown(),
          "Cancel cannot transfer a deleted model's state to a reused host ID");
    mikudancestudio::g_Block = oldApp;
    mme::g_autoReload = oldReload;
    mme::MmeUnregisterModelData(7);

    auto addModel = [&](unsigned id, const char* name, float x) {
        auto* model = ctx->addModel(id, name, 0, 2);
        mme::ObjectPlanState plan{static_cast<int>(id), 0, true};
        plan.world.m[3][0] = x;
        model->setPlan(plan);
        model->resetPass();
        check(model->snapshot().model_world.m[3][0] == x && model->snapshot().subset_index == -1,
              "Scene parameters start with the carrier world before its first draw");
        return model;
    };
    auto* a = addModel(1, "a.pmx", 11);
    auto* b = addModel(2, "b.pmx", 22);
    auto* c = addModel(3, "c.pmx", 33);
    auto* leaf = addModel(4, "leaf.pmx", 44);
    // The second object owns the first named EMM section. It must still
    // clone the first object's effect, even though its target is named first.
    std::ofstream(directory / "scene.emm")
        << "[Info]\nVersion=3\n[Object]\nAcs1=a.pmx\nAcs2=b.pmx\nAcs3=c.pmx\nAcs4=leaf.pmx\n"
        << "[Effect]\nDefault=none\nAcs1=parent.fx\nAcs2=parent.fx\nAcs3[1]=parent.fx\n"
        << "[Effect@SceneColor]\nOwner=Acs2\nAcs1.show=false\n";
    auto mapping = mme::MmeAutoLoadEmmForPmm((directory / "scene.pmm").c_str());
    if (!mapping) return 1;
    check(!mme::MmeActiveModelBinding(b), "Reading a project does not compile an offscreen owner early");
    mme::MmeBuildRenderPlan(ctx, {{1,a},{2,b},{3,c},{4,leaf}}, mapping.get());
    mapping.reset();
    check(ctx->renderPassList.size() == 6,
        "Three assignments and their three recursively discovered child targets must render");
    if (ctx->renderPassList.size() != 6) return 1;
    const auto& second = ctx->renderPassList[1];
    check(second.carrier == b && !mme::MmeAssignmentTarget{b, second.offscreen}.shown(a) && a->shown(),
          "Project overrides apply to the named target before its first draw");
    std::set<unsigned int> ids;
    std::set<IDirect3DSurface9*> surfaces;
    std::vector<unsigned int> originalIds;
    auto selfX = [](mme::MaterialBinding* binding, const char* name) {
        D3DXMATRIX value{};
        binding->effect->GetMatrix(binding->effect->GetParameterByName(nullptr, name), &value);
        return value.m[3][0];
    };
    for (const auto& turn : ctx->renderPassList) {
        ids.insert(turn.turnId);
        originalIds.push_back(turn.turnId);
        surfaces.insert(turn.offscreen->surface.Get());
        check(turn.assignment && turn.assignment->sas && !mme::SasHadErrors(turn.assignment->sas),
            "Mixed-case SAS commands must parse on every instance");
        check(turn.offscreen->name == "SceneColor", "Same-name targets must keep distinct identities");
    }
    check(ids.size() == 6 && surfaces.size() == 6, "Private targets must not alias across assignments");
    auto* ba = mme::MmeActiveModelBinding(a);
    auto* bb = mme::MmeActiveModelBinding(b);
    auto* bc = mme::MmeFindMaterialBinding(0,c,1,false);
    check(ba && bb && bc && ba->owner == bb->owner && bb->owner == bc->owner,
        "Assignments reuse one compiled-file cache entry");
    check(ba->effect != bb->effect && bb->effect != bc->effect,
        "D3DX effect instances must be independent");
    check(selfX(ba,"Self") == 11 && selfX(bb,"Self") == 22 && selfX(bc,"Self") == 33,
        "Base whole-object and subset self values must come from their assigned owner");
    for (size_t i=0; i<3; ++i) {
        const auto& parent = ctx->renderPassList[i];
        auto* child = mme::MmeResolveTurnEffectBinding(parent.turnId,
            *parent.offscreen, parent.carrier, leaf);
        check(child && selfX(child,"Self") == 44 &&
            selfX(child,"Owner") == parent.carrier->plan().world.m[3][0],
            "Recursive assignments must carry their own self and OffscreenOwner");
    }
    mme::MmeBuildRenderPlan(ctx, {{1,a},{2,b},{3,c},{4,leaf}});
    check(ctx->renderPassList.size() == originalIds.size(), "Rebuild must retain the complete graph");
    for (size_t i=0; i<ctx->renderPassList.size(); ++i)
        check(ctx->renderPassList[i].turnId == originalIds[i], "Assignment resource IDs must remain stable");
    // Refreshing a turn must not overwrite another assignment's controls.
    check(selfX(ba,"Self") == 11 && selfX(bb,"Self") == 22 && selfX(bc,"Self") == 33,
        "Offscreen resolution must preserve base assignment parameters");

    auto rebuild = [&] { mme::MmeBuildRenderPlan(ctx, {{1,a},{2,b},{3,c},{4,leaf}}); };
    // The original compile branch supplies the first assignment directly.
    check(ba->instance == bb->owner && bb->instance != bb->owner,
        "Only the first assignment may use the compiled source instance");
    auto childBinding = [&] { return ctx->effects.find({originalIds.front(), leaf, -1}); };
    if (!childBinding()) return 1;
    auto* lastChild = ctx->effects.find({originalIds[2], leaf, -1});
    if (!lastChild) return 1;
    std::weak_ptr<mme::LoadedEffect> clone = lastChild->instance;
    check(childBinding()->sas->viewport.width == 16 && childBinding()->sas->viewport.height == 16,
          "The child inherits the fixed parent surface size");
    const D3DVIEWPORT9 reduced{0, 0, 32, 24, 0, 1};
    const D3DVIEWPORT9 full{0, 0, 64, 64, 0, 1};
    if (FAILED(device->SetViewport(&reduced))) return 1;
    rebuild();
    check(clone.expired() && mme::MmeActiveModelBinding(a) == ba &&
          childBinding()->sas->viewport.width == 16 && childBinding()->sas->viewport.height == 16,
          "A resized carrier rebuilds its children even when its target is fixed");
    if (FAILED(device->SetViewport(&full))) return 1;
    rebuild();
    std::weak_ptr<mme::LoadedEffect> onlyOffscreen = childBinding()->instance;
    std::filesystem::last_write_time(childPath, oldTime + std::chrono::seconds(7));
    mme::g_autoReload = false;
    rebuild();
    check(!onlyOffscreen.expired(), "Offscreen resolution respects the reload switch");
    mme::g_autoReload = true;
    for (const auto& [key, binding] : ctx->effects.bindings())
        if (key.turnId)
            binding->lastFileCheck = GetTickCount() - 101;
    rebuild();
    check(onlyOffscreen.expired() && childBinding() && childBinding()->effect &&
          ctx->renderPassList.size() == originalIds.size() && ctx->renderPassList[3].turnId == originalIds[3],
          "A file used only in nested turns reloads in place before the next draw");
    // Simulate a failed parent compile without changing the other owners of parent.fx.
    mme::g_autoReload = false;
    auto* nested = childBinding();
    nested->sas->resources.front().shownOverrides[{leaf->objectId(), 0}] = false;
    mme::MmeEnsureMaterialBinding(0, a, -1, nullptr, parentPath, nullptr);
    rebuild();
    check(ctx->renderPassList.size() == 4 && childBinding() == nested,
          "A failed parent suspends only its own branch");
    ctx->effects.load({0, a, -1}, parentPath);
    rebuild();
    check(ctx->renderPassList.size() == 6 && childBinding() == nested &&
          nested->sas->resources.front().shownOverrides.count({leaf->objectId(), 0}),
          "Repair retains nested overrides and resource identities");
    mme::g_autoReload = oldReload;
    auto& first = *ctx->renderPassList.front().offscreen;
    first.shownOverrides[{leaf->objectId(), -1}] = false;
    first.shownOverrides[{leaf->objectId(), 1}] = true;
    check(!mme::MmeResolveTurnEffectBinding(originalIds[0], first, a, leaf, 0) &&
           mme::MmeResolveTurnEffectBinding(originalIds[0], first, a, leaf, 1),
        "A shown subset inherits the hidden object's effect without inheriting its visibility");
    rebuild();
    check(ctx->renderPassList.size() == 6, "A shown subset keeps the inherited target alive");
    first.shownOverrides.erase({leaf->objectId(), 1});
    rebuild();
    check(ctx->renderPassList.size() == 5, "Hiding an object removes only its own child turn");
    first.shownOverrides.clear();
    rebuild();
    check(ctx->renderPassList.size() == 6, "Restoring visibility restores the child turn");

    auto& childTarget = *ctx->renderPassList[3].offscreen;
    childTarget.effectOverrides[{a->objectId(), -1}] = "main_default";
    rebuild();
    check(ctx->renderPassList.size() == 6, "A nested reference back to its parent ends the branch");
    childTarget.effectOverrides.clear();
    c->clearSubsetEffects();
    mme::MmeDropMaterialBindings(c);
    check(ctx->renderPassList.size() == 4 && !ctx->effects.find({originalIds[2], leaf, -1}),
          "Dropping a subset releases its child binding without waiting for a rebuild");
    mme::MmeBuildRenderPlan(ctx, {{1,a},{2,b},{3,c},{4,leaf}});
    check(ctx->renderPassList.size() == 4, "Removing a subset retires its target and its recursive child");
    auto previousSource = bb->owner;
    mme::MmeDropMaterialBindings(a);
    auto* rebound = mme::MmeResolveModelEffectBinding(a);
    check(rebound && rebound->owner == previousSource &&
        rebound->instance != previousSource && rebound->effect != bb->effect,
        "Reassignment after releasing the first binding must own a fresh instance");
    std::weak_ptr<mme::LoadedEffect> releasedClone = rebound->instance;
    mme::MmeDropMaterialBindings(a);
    check(releasedClone.expired(), "The instance registry must not retain released assignments");
    mme::MmeEngineClearCaches();
    auto* reloaded = mme::MmeResolveModelEffectBinding(a);
    check(reloaded && reloaded->owner != previousSource && selfX(bb,"Self") == 22,
        "Cache invalidation must not destroy still-bound instances");
    mme::MmeEngineOnLostDevice();
    check(previousSource->sas->resources.front().surface == nullptr,
        "Cache-retired sources must release their default-pool resources too");
    check(SUCCEEDED(mme::MmeEngineOnResetDevice(device.p)), "Instance device-resource recreation");
    check(bb->sas->resources.front().surface != nullptr,
        "An old source retained by a binding survives lost/reset after cache invalidation");
    std::weak_ptr<mme::LoadedEffect> finalSource = reloaded->owner;
    std::weak_ptr<mme::LoadedEffect> finalClone = bb->instance;
    previousSource.reset();
    mme::MmeEngineClearCaches();
    runtime.closeContext();
    check(finalSource.expired() && finalClone.expired(),
        "Source/instance ownership must not form a reference cycle");
    std::printf("Assignment graph/control isolation: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
