#include <omp.h>
#include "native_host_fixture.hpp"
#include "original_camera.hpp"
#include <commctrl.h>
#include "mme_dlg.h"

#include "reference_import.hpp"

namespace {
struct FileChoice {
    const char* filter;
    std::string path;
    std::string initialName;
    std::string initialDirectory;
    bool reached = false;
};
FileChoice choice;
} // namespace

BOOL WINAPI PickMappingFile(OPENFILENAMEA* dialog) {
    const bool save = (dialog->Flags & OFN_OVERWRITEPROMPT) != 0;
    if (!choice.filter || !dialog->lpstrFilter || !std::strstr(dialog->lpstrFilter, choice.filter) ||
        dialog->nMaxFile != MAX_PATH || !dialog->hwndOwner ||
        (save ? dialog->Flags != (OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST) ||
                    !dialog->lpstrDefExt || std::strcmp(dialog->lpstrDefExt, "emm")
              : dialog->Flags != (OFN_FILEMUSTEXIST | OFN_HIDEREADONLY)))
        return FALSE;
    choice.reached = true;
    choice.initialName = dialog->lpstrFile;
    choice.initialDirectory = dialog->lpstrInitialDir ? dialog->lpstrInitialDir : "";
    if (choice.path.empty())
        return FALSE;
    strcpy_s(dialog->lpstrFile, dialog->nMaxFile, choice.path.c_str());
    dialog->nFileOffset = static_cast<WORD>(choice.path.find_last_of("\\/") + 1);
    return TRUE;
}

namespace {
void CheckAssignmentEditor(HWND owner, NativeMmeOracle* engine, const std::filesystem::path& directory) {
    const auto dialog = engine ? engine->CreateAssignmentDialog(owner)
                               : ::mme::MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), owner);
    Check(dialog != nullptr, "create hidden assignment dialog");
    const auto list = GetDlgItem(dialog, 1003);
    Check(ListView_GetItemCount(list) == 7, "open with material overrides expanded");
    auto cancel = [&](UINT id, const char* filter) {
        choice = {filter};
        SendMessageW(dialog, WM_COMMAND, id, 0);
        Check(choice.reached, "open and cancel assignment picker");
    };
    cancel(40009, "*.emm");
    Check(!choice.initialDirectory.empty() && choice.initialName.empty(), "initial scene directory");
    cancel(40010, "*.emm");
    Check(!choice.initialDirectory.empty(), "save scene directory");
    ListView_SetItemState(list, 2, LVIS_SELECTED, LVIS_SELECTED);
    cancel(40007, "*.fx");
    Check(choice.initialDirectory.empty() &&
              std::filesystem::path(choice.initialName).filename() == "scene.fx",
          "single selection starts from its effect file");
    ListView_SetItemState(list, 3, LVIS_SELECTED, LVIS_SELECTED);
    cancel(40007, "*.fx");
    Check(!choice.initialDirectory.empty() && choice.initialName.empty(), "mixed effects start with a blank name");
    ListView_SetItemState(list, 3, 0, LVIS_SELECTED);
    std::string previous;
    auto command = [&](UINT id, const char* name, const std::filesystem::path& folder = {}) {
        const auto prefix = engine ? std::string("native_") : std::string("port_");
        choice = {"*.emd", (directory / folder / (prefix + name)).string()};
        SendMessageW(dialog, WM_COMMAND, id, 0);
        Check(choice.reached && !choice.initialDirectory.empty(), "EMD menu item reached its file picker");
        Check(previous.empty() || previous == choice.initialDirectory, "the previous preset directory is retained");
        previous = choice.path.substr(0, choice.path.find_last_of("\\/") + 1);
    };
    command(40017, "model.emd");
    std::filesystem::create_directories(directory / "presets");
    command(40017, "neighbour.emd", "presets");
    ListView_SetItemState(list, 2, 0, LVIS_SELECTED);
    ListView_SetItemState(list, 4, LVIS_SELECTED, LVIS_SELECTED);
    command(40017, "accessory.emd");
    command(40016, "model.emd");
    command(40017, "imported.emd");
    ListView_SetItemState(list, 2, LVIS_SELECTED, LVIS_SELECTED);
    ListView_SetCheckState(list, 2, FALSE);
    Check(!ListView_GetCheckState(list, 4), "visibility follows selected objects");
    SendMessageW(dialog, WM_COMMAND, 40006, 0);
    Check(ListView_GetItemCount(list) == 4, "collapse both material lists");
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
    ListView_SetItemState(list, 2, LVIS_SELECTED, LVIS_SELECTED);
    command(40017, "collapsed.emd");
    choice = {};
    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    Check(!IsWindow(dialog), "cancel preset edits");
}

struct NativeAccessories {
    OriginalModel& original;
    std::array<std::unique_ptr<mdl::AccessoryRecord>, 2> objects;
    explicit NativeAccessories(OriginalModel& value) : original(value) {}
    void Free(void* memory) {
        if (memory)
            original.module.Function<void(__cdecl*)(void*)>(sizeof(void*) == 8 ? 0x11A39C
                                                                               : 0x104E31)(memory);
    }
    void ClearRecord(mdl::AccessoryRecord& a) {
        if (a.mesh)
            static_cast<ID3DXMesh*>(a.mesh)->Release();
        Free(a.materials);
        Free(a.textureTypes);
        Free(a.texturePaths);
        a = {};
    }
    void Clear(int index) {
        if (objects[index])
            ClearRecord(*objects[index]);
        objects[index].reset();
    }
    void Load(Fixture& f, int index, const std::filesystem::path& path) {
        objects[index] = std::make_unique<mdl::AccessoryRecord>();
        auto& a = *objects[index];
        InitAccessoryRecord(&a);
        std::array<wchar_t, 32768> paths{};
        const auto cwd = std::filesystem::current_path();
#if defined(_M_X64)
        using Load =
            bool (*)(mdl::AccessoryRecord*, HWND, D3DRenderer*, const wchar_t*, char, void*);
        const auto address = 0xDC560;
#else
        using Load = bool(__thiscall*)(mdl::AccessoryRecord*, HWND, D3DRenderer*, const wchar_t*,
                                       char, void*);
        const auto address = 0xC5F40;
#endif
        const bool loaded = original.module.Function<Load>(address)(
            &a, f.window, original.renderer.get(), path.c_str(), 1, paths.data());
        std::filesystem::current_path(cwd);
        Check(loaded, "native accessory loader");
    }
    ~NativeAccessories() {
        for (int i = 0; i < 2; ++i)
            Clear(i);
        for (auto& resource : original.renderer->resourcePool) {
            if (resource.texture)
                resource.texture->Release();
            Free(resource.path);
            resource = {};
        }
    }
};

// Keep the original scene's ownership while replacing its renderable record.
// Restore it before either original scene destroys its own model and physics.
struct NativeModelReload {
    OriginalModel& active;
    std::unique_ptr<OriginalModel> loaded;
    std::unique_ptr<NativeAccessories> resources;
    bool exchanged = false;
    explicit NativeModelReload(OriginalModel& original) : active(original) {}
    void Load(Fixture& f, const std::filesystem::path& path) {
        loaded = std::make_unique<OriginalModel>(active.module, f, path);
        resources = std::make_unique<NativeAccessories>(*loaded);
        active.model.swap(loaded->model);
        exchanged = true;
    }
    void Clear() {
        if (exchanged)
            active.model.swap(loaded->model);
        exchanged = false;
        resources.reset();
        loaded.reset();
    }
    ~NativeModelReload() { Clear(); }
};

void SeedRenderMorphs(mdl::ModelRecord& model) {
    if (model.physicsMode != 2)
        return;
    std::array<bool, 11> seeded{};
    for (unsigned i = 0; i < model.morphCount; ++i) {
        const auto type = model.morphs[i].type;
        const auto index = static_cast<unsigned>(type);
        if (index < seeded.size() && !seeded[index] &&
            (type == mdl::PmxMorphType::group || type == mdl::PmxMorphType::vertex ||
             type == mdl::PmxMorphType::additionalUv1)) {
            seeded[index] = true;
            model.morphKeys[i].value = .35f;
        }
    }
}

void CopyAccessorySettings(mdl::AccessoryRecord& target, const mdl::AccessoryRecord& source) {
    auto* mesh = target.mesh;
    auto* materials = target.materials;
    auto* paths = target.texturePaths;
    auto* types = target.textureTypes;
    target = source;
    target.mesh = mesh;
    target.materials = materials;
    target.texturePaths = paths;
    target.textureTypes = types;
}

void WriteSceneMesh(Fixture& f, const std::filesystem::path& path) {
    Com<IDirect3DTexture9> texture;
    Hr(f.device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, texture.Out(),
                               nullptr),
       "accessory fixture texture");
    D3DLOCKED_RECT lock{};
    Hr(texture->LockRect(0, &lock, nullptr, 0), "fixture texture lock");
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + y * lock.Pitch)[x] =
                (x + y) % 2 ? 0xFF40D080 : 0xFFB060C0;
    Hr(texture->UnlockRect(0), "fixture texture unlock");
    Com<IDirect3DSurface9> surface;
    Hr(texture->GetSurfaceLevel(0, surface.Out()), "fixture texture surface");
    for (const wchar_t* name : {L"sample.png", L"multiply.sph", L"add.spa"})
        Hr(D3DXSaveSurfaceToFileW((f.directory / name).c_str(), kPngFormat, surface.p, nullptr,
                                  nullptr),
           "save accessory texture");
    std::ofstream(path) << R"X(xof 0303txt 0032
Mesh {6;
 0.0;0.0;0.0;,4.0;0.0;0.0;,0.0;4.0;0.0;,
 4.0;0.0;0.0;,8.0;0.0;0.0;,4.0;4.0;0.0;;
 2;3;0,2,1;,3;3,5,4;;
 MeshNormals {1;0.0;0.0;-1.0;;2;3;0,0,0;,3;0,0,0;;}
 MeshTextureCoords {6;0.0;0.0;,1.0;0.0;,0.0;1.0;,0.0;0.0;,1.0;0.0;,0.0;1.0;;}
 MeshMaterialList {2;2;0,1;;
  Material {1.0;0.3;0.1;1.0;;4.0;0.0;0.0;0.0;;0.1;0.1;0.1;;
   TextureFilename {"sample.png*multiply.sph";}}
  Material {0.2;0.7;0.5;0.4;;8.0;0.1;0.2;0.3;;0.1;0.1;0.1;;
   TextureFilename {"sample.png*add.spa";}}
 }
})X";
}
void SceneMapping(Fixture& f, NativeMmeOracle* engine, const std::filesystem::path& effect,
                  const std::filesystem::path& accessoryEffect = {}, int variant = 0,
                  const std::filesystem::path& distinctEffect = {}) {
    const auto path = f.directory / "scene.emm";
    std::ofstream file(path);
    file << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0);
    for (int i = 0; i < 2; ++i)
        if (f.app->AccessorySlot(i))
            file << "\nAcs" << i << '='
                 << (variant == 3 && i == 0 ? "C:\\moved\\multi.x" : ExpGetAcsFilename(i));
    file << "\n[Effect]\nDefault=none\nPmd0=" << (effect.empty() ? "none" : effect.string());
    for (int i = 0; i < 2; ++i)
        if (f.app->AccessorySlot(i))
            file << "\nAcs" << i << '='
                 << (i == 1 && variant >= 2               ? distinctEffect.string()
                     : i == 0 && !accessoryEffect.empty() ? accessoryEffect.string()
                     : effect.empty()                     ? "none"
                                                          : effect.string());
    file << '\n';
    if (variant == 1)
        file << "Pmd0[0]=none\nAcs1[1]=none\nAcs1[0].show=false\nAcs1.show=true\n";
    file.close();
    if (engine)
        engine->LoadMapping(path, f.window);
    else
        Check(::mme::MmeEmmLoad(path.string().c_str()), "scene EMM load");
}

// EMM object keys are local labels: native writers can use global render-order
// numbers. Resolve them through [Object] before comparing assignment fields.
std::vector<std::string> MappingRows(const std::filesystem::path& path) {
    ::mme::EmmFile file;
    Check(file.Load(path.string().c_str()), "parse saved native mapping");
    std::map<std::string, std::string> identities;
    std::map<std::string, unsigned> occurrence;
    std::vector<std::string> rows;
    for (const auto& object : file.objectRecords()) {
        const auto prefix = std::string(object.isModel ? "Pmd" : "Acs");
        const auto base = prefix + ":" + object.objectPath;
        const auto identity = base + "#" + std::to_string(occurrence[base]++);
        identities[object.key] = identity;
        rows.push_back("object:" + identity);
    }
    for (const auto& section : file.effectSections()) {
        const auto name = section.name + ":";
        rows.push_back(name + "default=" + section.defaultPath);
        if (!section.ownerKey.empty())
            rows.push_back(name + "owner=" + identities.at(section.ownerKey) + ":" +
                           std::to_string(section.ownerSubsetIndex) + ":" +
                           section.ownerMaterialName);
        for (const auto& entry : section.entries) {
            const auto key = name + identities.at(entry.key);
            if (!entry.effectPath.empty())
                rows.push_back(key + "=" + entry.effectPath);
            if (entry.hasShow)
                rows.push_back(key + ".show=" + std::to_string(entry.shown));
            for (const auto& subset : entry.subsetPaths)
                rows.push_back(key + "[" + std::to_string(subset.first) + "]=" + subset.second);
            for (const auto& subset : entry.subsetShows)
                rows.push_back(key + "[" + std::to_string(subset.first) +
                               "].show=" + std::to_string(subset.second));
        }
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

std::filesystem::path WriteLightingEffect(Fixture& f) {
    const auto path = f.directory / "lighting.fx";
    std::ofstream file(path);
    file << R"FX(
float4x4 WVP : WORLDVIEWPROJECTION;
float4x4 LightView : VIEW < string Object = "Light"; >;
float4x4 LightProjection : PROJECTION < string Object = "Light"; >;
float4x4 LightVP : VIEWPROJECTION < string Object = "Light"; >;
float4x4 LightWVP : WORLDVIEWPROJECTION < string Object = "Light"; >;
float4 Direction : DIRECTION < string Object = "Light"; >;
float4 LightPosition : POSITION < string Object = "Light"; >;
float4 Ambient : AMBIENT < string Object = "Light"; >;
bool parthf;
struct Output { float4 position : POSITION; float3 color : TEXCOORD0; };
Output VS(float4 p : POSITION) {
    Output o;
    o.position = mul(p, WVP);
    float3 projected = mul(mul(p, LightView), LightProjection).xyz;
    float3 light = mul(p, LightVP).xyz + mul(p, LightWVP).xyz;
    o.color = abs(Direction.xyz) * 0.35 + LightPosition.xyz * 0.1 + Ambient.rgb * 0.4
              + (projected + light) * 0.05 + (parthf ? 0.2 : 0.0);
    return o;
}
float4 PS(float3 color : TEXCOORD0) : COLOR { return float4(color, 1); }
technique Main < string MMDPass="object"; > {
 pass P { CullMode=None; VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS(); }
}
technique Shadowed < string MMDPass="object_ss"; > {
 pass P { CullMode=None; VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS(); }
}
)FX";
    file.close();
    Check(file.good(), "write lighting effect");
    return path;
}

void StartLightingTracks(MMDApp& app) {
    auto* lights = app.LightKeys();
    lights[0] = {0, 0, 1, {-.5f, -1, .5f}, {.4f, .7f, .6f}};
    lights[1] = {5, 0, 2, {-.375f, -.875f, .75f}, {.75f, .25f, .5f}};
    lights[2] = {8, 1, 3, {-.375f, -.875f, .75f}, {.75f, .25f, .5f}};
    lights[3] = {12, 2, 0, {-.125f, -.25f, 1}, {.25f, .5f, .875f}};
    auto* shadows = app.ShadowKeys();
    shadows[0] = {0, 0, 1, 1, {}, .01125f};
    shadows[1] = {6, 0, 2, 2, {}, .01875f};
    shadows[2] = {9, 1, 3, 0, {}, .01875f};
    shadows[3] = {12, 2, 0, 1, {}, .015625f};
    app.LightTrackCursor() = app.ShadowTrackCursor() = 0;
    app.LightTrackActive() = app.ShadowTrackActive() = 1;
    app.CameraYaw() = .175f;
    app.CameraPitch() = -.105f;
    app.CameraRoll() = .046f;
    app.ViewOffsetX() = app.ViewOffsetY() = 0;
}

void AdvanceOriginalLighting(OriginalPhysicsModule& image, MMDApp& app) {
    // The original keeps its D3DLIGHT9 inside the serialized application layout.
    auto* light = reinterpret_cast<unsigned char*>(&app.state) + offsetof(MMDAppState, pad118);
    std::memcpy(light, &app.SceneLight(), sizeof(D3DLIGHT9));
    using Advance = void(__thiscall*)(MMDAppState*, int);
    image.Function<Advance>(sizeof(void*) == 8 ? 0x69A20 : 0x175A0)(&app.state, 0);
    std::memcpy(&app.SceneLight(), light, sizeof(D3DLIGHT9));
    std::memcpy(app.LightDirection(), app.state.reservedLightDirection, 3 * sizeof(float));
    ApplyOriginalCamera(image, app);
}

void CheckStandardLight(ID3DXEffect& effect, MMDApp& app) {
    BOOL perspective = FALSE;
    Hr(effect.GetBool("parthf", &perspective), "read shadow mode");
    Check(perspective == (app.SelfShadowMode() != 1), "standard shadow mode");
    const float* key = app.LightDirection();
    D3DXVECTOR3 direction(key[0], key[1], key[2]);
    D3DXVec3Normalize(&direction, &direction);
    float value[4];
    Hr(effect.GetFloatArray("LightDir", value, 4), "read standard direction");
    Check(!std::memcmp(value, &direction, sizeof direction) && value[3] == 1.0f,
          "standard light uses the world direction");
}

int RunScene(const std::filesystem::path& executable, const std::filesystem::path& hack,
             const std::filesystem::path& enginePath, const std::filesystem::path& output,
             const std::filesystem::path& modelPath, const std::filesystem::path& modelEffect,
             const std::filesystem::path& sceneEffect, const std::filesystem::path& crossMapping,
             bool renderFeatures, bool hardwareVp) {
    omp_set_dynamic(0);
    omp_set_num_threads(4);
    // Keep fixture assets so saved mappings remain loadable by the next run.
    referenceDirectory = output;
    Fixture f(false, hardwareVp ? D3DCREATE_HARDWARE_VERTEXPROCESSING
                                : D3DCREATE_SOFTWARE_VERTEXPROCESSING);
    if (!f.ready)
        return 77;
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "native scene caps");
    if (caps.DeviceType == D3DDEVTYPE_NULLREF || (caps.PixelShaderVersion >> 8 & 255) < 3)
        return 77;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    Hr(f.device->GetCreationParameters(&creation), "native scene creation flags");
    Check(!hardwareVp || (creation.BehaviorFlags & D3DCREATE_HARDWARE_VERTEXPROCESSING),
          "requested hardware vertex processing");
    const auto rawDevice = f.device;
    RenderNumericTrace trace(rawDevice);
    trace.capturePasses = !modelEffect.empty() || !sceneEffect.empty();
    std::filesystem::create_directories(output);
    trace.shaderDirectory = output / "shaders";
    std::filesystem::create_directories(trace.shaderDirectory);
    OriginalPhysicsModule image(executable);
    NativeMmdQueries queries(image);
    auto mmh = std::make_unique<NativeMmhOracle>(hack, queries);
    NativeMmeOracle engine(enginePath, [&](const char* library, const char* symbol) {
        return _stricmp(library, "MMHack.dll") == 0 ? mmh->Export<FARPROC>(symbol)
                                                    : queries.Export(symbol);
    }, PickMappingFile);
    BindEngine(*mmh, static_cast<HMODULE>(engine.Module()), f.window);
    auto* wrapped = mmh->Device(&trace);
    NativeHostDevice device(f, queries, wrapped);
    device.real = &trace;
    f.device = f.renderer->device = &device;
    struct Restore {
        Fixture& f;
        IDirect3DDevice9* device;
        mdl::ModelRecord* model = nullptr;
        std::array<mdl::AccessoryRecord*, 2> accessories{};
        ~Restore() {
            f.device = f.renderer->device = device;
            if (model)
                f.app->ModelSlot(0) = model;
            for (int i = 0; i < 2; ++i)
                f.app->AccessorySlot(i) = accessories[i];
        }
    } restore{f, rawDevice};
#if defined(_M_IX86)
    // Loading the mapped VC9 CRT after CreateDevice resets x87 precision.
    // Restore the original D3D9 main-thread mode before loading/posing models,
    // rather than only before drawing: morph accumulation depends on it too.
    unsigned control;
    _controlfp_s(&control, 0, 0);
    const auto importedPrecision = control & _MCW_PC;
    _controlfp_s(&control, _PC_24, _MCW_PC);
    std::printf("x86 x87 precision: mapped libraries=%08X D3D9=%08X\n", importedPrecision,
                control & _MCW_PC);
#endif
    auto path = modelPath;
    if (renderFeatures) {
        Check(path.empty(), "feature fixture does not modify external models");
        path = f.directory / "features.pmx";
        WriteComplexModel(path, false, true);
    }
    auto& model = path.empty() ? f.LoadModel(0, 1) : f.LoadModelFile(path, 0, 1);
    const std::filesystem::path sourcePath(model.path);
    auto* activePortModel = &model;
    restore.model = &model;
    SharedToons toons(f);
    auto& app = *f.app;
    Check(MakeLineGeometry(&app), "scene ground geometry");
    struct GroundLifetime {
        MMDApp& app;
        ~GroundLifetime() {
            for (auto** slot : {&app.GroundGridVertices(), &app.GroundPlaneVertices()}) {
                if (*slot)
                    (*slot)->Release();
                *slot = nullptr;
            }
            if (app.GroundGridIndices())
                app.GroundGridIndices()->Release();
            app.GroundGridIndices() = nullptr;
        }
    } groundLifetime{app};
    app.ResetSceneLight();
    app.CameraMode() = app.PlaybackActive() = 1;
    app.CameraFov() = 30;
    app.ShadowDistance() = .01125f;
    app.SelfShadowMode() = 2;
    f.renderer->maxAnisotropy = caps.MaxAnisotropy;
    app.CameraDistance() = 0;
    const bool pmx = model.physicsMode == 2;
    app.ViewOffsetX() = pmx ? 0.0f : 1.0f;
    app.ViewOffsetY() = pmx ? 10.0f : .5f;
    app.state.selfShadowEnabled = 1;
    app.GroundShadowEnabled() = 1;
    EnableWindow(GetDlgItem(f.window, panel::kCurrentFrameEdit), FALSE);
    D3DXMATRIX world, view, projection;
    D3DXMatrixIdentity(&world);
    std::memcpy(&app.ViewRotationTransform(), &world, sizeof world);
    const D3DXVECTOR3 center(app.ViewOffsetX(), app.ViewOffsetY(), 0);
    const D3DXVECTOR3 eye(center.x, center.y, pmx ? -45.0f : -5.0f), up(0, 1, 0);
    std::memcpy(app.CameraPosition(), &center, sizeof center);
    app.CameraDistance() = eye.z;
    D3DXMatrixLookAtLH(&view, &eye, &center, &up);
    D3DXMatrixPerspectiveFovLH(&projection, 3.14159265358979323846f / 6, 1, .1f, 1000);
    OriginalModel original(image, f, model.path);
    SeedRenderMorphs(model);
    SeedRenderMorphs(*original.model);
    SeekModelFrame(model, 0, 0);
    ModelApplyMorphs(&model);
    SetPhysicsMode(&model, 0, app.ModelSlots(), 0);
    SetPhysicsMode(&model, 1, app.ModelSlots(), 0);
    model.shadowEnabled = 1;
    UpdateModelVertexBuffers(&app, &model, &world._11);
    original.Pose();
    original.model->comboSelIndex = original.model->comboSelIndex2 = 1;
    original.model->shadowEnabled = 1;
    original.Skin(app, world);
    SameRenderModel(model, *original.model);
    if (pmx) {
        std::array<unsigned, 5> weights{};
        for (unsigned i = 0; i < model.vertexCount; ++i)
            ++weights[static_cast<unsigned>(model.pmxVertices[i].weightType)];
        std::printf("PMX: vertices=%u materials=%u morphs=%u extra_uv=%u SDEF=%u\n",
                    model.vertexCount, model.materialCount, model.morphCount,
                    model.pmxAdditionalUvCount, weights[3]);
    }
    for (auto member : {&mdl::ModelRecord::vertexBuffer, &mdl::ModelRecord::vertexBuffer2}) {
        const auto port = Buffer(model.*member);
        const auto reference = Buffer(original.model.get()->*member);
        const std::string kind = member == &mdl::ModelRecord::vertexBuffer ? ".main" : ".edge";
        SaveRenderBytes(output, "port" + kind, port.data(), port.size());
        SaveRenderBytes(output, "native" + kind, reference.data(), reference.size());
        Check(port == reference, "original skinned vertex buffer");
    }
    mmh->RegisterModel(*original.model);
    StandardEffect portEffect(*f.renderer, &device, 3);
    StandardEffect nativeEffect(*original.renderer, &device, 3);
    supplied = nativeEffect.effect.p;
    mmh->ReplaceImport("D3DXCreateEffectFromResourceA",
                       reinterpret_cast<FARPROC>(SupplyStandardEffect));
    using Create =
        HRESULT(WINAPI*)(IDirect3DDevice9*, HMODULE, const char*, const D3DXMACRO*, ID3DXInclude*,
                         DWORD, ID3DXEffectPool*, ID3DXEffect**, ID3DXBuffer**);
    Com<ID3DXEffect> registered;
    Hr(mmh->At<Create>(sizeof(void*) == 8 ? 0x4440 : 0x40D0)(
           wrapped, nullptr, nullptr, nullptr, nullptr, 0, nullptr, registered.Out(), nullptr),
       "scene standard FX registration");
    struct NativeLifetime {
        std::unique_ptr<NativeMmhOracle>& mmh;
        ~NativeLifetime() { mmh.reset(); }
    } nativeLifetime{mmh};
    NativeAccessories accessories(original);
    NativeModelReload reloadedModel(original);
    ReferenceImport meshHook(image, "D3DXLoadMeshFromXW",
                             mmh->At<FARPROC>(sizeof(void*) == 8 ? 0x43B0 : 0x4050));
    ReferenceImport textureHook(image, "D3DXCreateTextureFromFileExW",
                                mmh->At<FARPROC>(sizeof(void*) == 8 ? 0x4670 : 0x4240));
    const auto meshPath = f.directory / "multi.x";
    WriteSceneMesh(f, meshPath);
    for (int i = 0; i < 2; ++i) {
        // Repeated instances of one .x file must consume distinct EMM rows.
        const auto objectPath = meshPath;
        auto* a = static_cast<mdl::AccessoryRecord*>(::operator new(sizeof(mdl::AccessoryRecord)));
        *a = {};
        InitAccessoryRecord(a);
        app.AccessorySlot(i) = restore.accessories[i] = a;
        const auto cwd = std::filesystem::current_path();
        Check(LoadAccessoryObject(&app, a, objectPath.c_str()), "port multi-material accessory");
        std::filesystem::current_path(cwd);
        a->order = static_cast<unsigned char>(i);
        a->position[0] = i ? .8f : -.2f;
        a->position[1] = .15f;
        a->position[2] = -1;
        a->scale = .06f;
        a->opacity = i ? .4f : 1;
        a->visible = a->shadowEnabled = 1;
        accessories.Load(f, i, objectPath);
        auto& n = *accessories.objects[i];
        Check(n.materialCount == 2 && a->materialCount == 2, "two accessory subsets");
        Check(std::memcmp(a->materials, n.materials, 2 * sizeof(D3DMATERIAL9)) == 0 &&
                  std::memcmp(a->textureTypes, n.textureTypes, 2) == 0,
              "native accessory parsed materials/textures");
        CopyAccessorySettings(n, *a);
        mmh->RegisterObject(&n.mesh, n.sourcePath);
    }
    app.AccessoryRenderSplitOrder() = 1;
    std::map<std::string, Image> images;
    std::map<std::string, std::vector<std::array<DWORD, 16>>> calls;
    std::map<std::string, std::vector<std::string>> passes;
    bool native = true;
    bool secondVisible = true;
    bool modelVisible = true;
    auto select = [&] {
        app.ModelSlot(0) = !modelVisible ? nullptr
                           : native      ? original.model.get()
                                         : activePortModel;
        for (int i = 0; i < 2; ++i)
            app.AccessorySlot(i) = i == 1 && !secondVisible ? nullptr
                                   : native                 ? accessories.objects[i].get()
                                                            : restore.accessories[i];
    };
    auto draw = [&](const std::string& stage, UINT size = kSize) {
        select();
        const auto name = std::string(native ? "native_" : "port_") + stage;
        trace.captureContext = name;
        images[name] = Draw(
            f, native ? nativeEffect : portEffect, view, projection, world, output, name,
            native ? &original : nullptr, size, &trace,
            native ? std::function<void(MMDAppState*)>([&](MMDAppState* s) { queries.Bind(s); })
                   : std::function<void(MMDAppState*)>());
        if (trace.capturePasses) {
            std::ifstream file(output / (name + ".passes"));
            std::string row;
            while (std::getline(file, row))
                passes[name].push_back(row);
            Check(!passes[name].empty(), "scene pass readbacks");
        }
        std::ifstream input(output / (name + ".draws"), std::ios::binary);
        Check(input.good(), "scene draw capture opened");
        std::array<DWORD, 272> row;
        while (input.read(reinterpret_cast<char*>(row.data()), sizeof row)) {
            std::array<DWORD, 16> call;
            std::copy_n(row.begin(), call.size(), call.begin());
            calls[name].push_back(call);
        }
        Check(input.eof() && input.gcount() == 0 && !calls[name].empty(),
              "complete nonempty scene draw capture");
    };
    const auto simple = f.directory / "scene.fx";
    std::ofstream(simple) << R"FX(
float4x4 WVP : WORLDVIEWPROJECTION;
float4 VS(float4 p:POSITION):POSITION { return mul(p,WVP); }
float4 PS():COLOR { return float4(0.2,0.7,0.3,0.6); }
technique Main < string MMDPass="object"; > {
 pass P { CullMode=None; VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
}
technique Shadowed < string MMDPass="object_ss"; > {
 pass P { CullMode=None; VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
}
)FX";
    const auto replacement = f.directory / "replacement.fx";
    {
        std::ifstream input(simple);
        std::string text((std::istreambuf_iterator<char>(input)), {});
        const auto offset = text.find("0.2,0.7,0.3");
        Check(offset != std::string::npos, "scene replacement effect");
        text.replace(offset, std::strlen("0.2,0.7,0.3"), "0.8,0.1,0.2");
        std::ofstream(replacement) << text;
    }
    auto mapping = [&](const std::filesystem::path& path, int variant = 0) {
        select();
        if (native)
            queries.Sync(app);
        SceneMapping(f, native ? &engine : nullptr, path,
                     path == modelEffect ? sceneEffect : std::filesystem::path(), variant,
                     replacement);
    };
    const auto assignedEffect = modelEffect.empty() ? simple : modelEffect;
    std::vector<std::string> stageNames;
    auto sample = [&](const std::string& stage, UINT size = kSize) {
        if (native)
            stageNames.push_back(stage);
        draw(stage, size);
    };
    auto loadMapping = [&](const std::filesystem::path& path) {
        select();
        if (native) {
            queries.Sync(app);
            engine.LoadMapping(path, f.window);
        } else
            Check(::mme::MmeEmmLoad(path.string().c_str()), "scene cross EMM load");
    };
    auto saveMapping = [&](const std::string& name) {
        select();
        const auto path = output / ((native ? "native_" : "port_") + name + ".emm");
        if (native) {
            queries.Sync(app);
            engine.SaveMapping(path);
        } else
            Check(::mme::MmeEmmSave(path.string().c_str()), "scene EMM save");
    };
    auto lightingStages = [&] {
        if (!modelPath.empty() || !modelEffect.empty() || !crossMapping.empty())
            return;
        const auto skin = [&] {
            if (native)
                original.Skin(app, world);
            else
                UpdateModelVertexBuffers(&app, activePortModel, &world._11);
        };
        StartLightingTracks(app);
        auto& standard = native ? nativeEffect : portEffect;
        const std::string prefix = native ? "native_light_" : "port_light_";
        for (int tick : {0, 7, 11, 12, 17, 18, 24}) {
            // Freeze the model pose while the two scene tracks advance at half frames.
            app.ModelSlot(0) = nullptr;
            app.PlaybackCursorSeconds() = tick / 60.0f;
            if (native)
                AdvanceOriginalLighting(image, app);
            else {
                PlaybackPoseAdvance(&app, 0);
                SetupFrameWorldTransform(&app);
            }
            select();
            Hr(f.device->GetTransform(D3DTS_WORLD, &world), "animated world");
            Hr(f.device->GetTransform(D3DTS_VIEW, &view), "animated view");
            skin();
            if (tick == 0) {
                sample("light_standard");
                mapping(WriteLightingEffect(f));
            }
            sample("light_" + std::to_string(tick));
            if (app.SelfShadowMode() > 0)
                CheckStandardLight(*standard.effect.p, app);
        }
        Check(images.at(prefix + "standard").color != images.at(prefix + "0").color,
              "lighting effect must change the frame");
        Check(images.at(prefix + "0").color != images.at(prefix + "7").color,
              "interpolated light must reach the shader");
        Check(images.at(prefix + "11").shadow != images.at(prefix + "12").shadow,
              "mode change must update the depth map");
        const auto& before = images.at(prefix + "17");
        const auto& disabled = images.at(prefix + "18");
        Check(before.shadow == disabled.shadow &&
                  !std::memcmp(&before.light, &disabled.light, sizeof before.light) &&
                  disabled.shadow != images.at(prefix + "24").shadow,
              "disabled shadows skip the depth pass until the next enabled key");
        mapping({});
        app.ResetSceneLight();
        app.PlaybackCursorSeconds() = 0;
        app.LightTrackActive() = app.ShadowTrackActive() = 0;
        app.SelfShadowMode() = 2;
        app.ShadowDistance() = .01125f;
        app.CameraYaw() = app.CameraPitch() = app.CameraRoll() = 0;
        app.ViewOffsetX() = eye.x;
        app.ViewOffsetY() = eye.y;
        D3DXMatrixIdentity(&world);
        app.ViewRotationTransform() = world;
        D3DXMatrixLookAtLH(&view, &eye, &center, &up);
        skin();
    };
    auto stages = [&] {
        secondVisible = true;
        for (int i = 0; i < 2; ++i) {
            auto& a = native ? *accessories.objects[i] : *restore.accessories[i];
            a.parentModel = -1;
            a.parentBone = 0;
        }
        sample("unassigned");
        mapping(assignedEffect);
        sample("assigned");
        Check(images.at(native ? "native_assigned" : "port_assigned").color !=
                  images.at(native ? "native_unassigned" : "port_unassigned").color,
              "assigned scene effect must change pixels");
        saveMapping("assigned");
        mapping(assignedEffect, 1);
        sample("subset_none");
        saveMapping("subset_none");
        if (modelPath.empty())
            CheckAssignmentEditor(f.window, native ? &engine : nullptr, output);
        mapping(assignedEffect, 2);
        sample("duplicate_assignments");
        mapping(assignedEffect, 3);
        sample("path_fallback");
        for (int i = 0; i < 2; ++i) {
            auto& a = native ? *accessories.objects[i] : *restore.accessories[i];
            a.order = static_cast<unsigned char>(1 - i);
        }
        sample("reordered");
        mapping(assignedEffect, 2);
        sample("reordered_assignment");
        for (int i = 0; i < 2; ++i) {
            auto& a = native ? *accessories.objects[i] : *restore.accessories[i];
            a.order = static_cast<unsigned char>(i);
        }
        mapping(assignedEffect);
        mapping({});
        loadMapping(output / "native_assigned.emm");
        sample("emm_reload");
        if (!crossMapping.empty()) {
            mapping({});
            loadMapping(crossMapping);
            sample("emm_cross_load");
        }
        mapping(replacement);
        sample("replaced");
        mapping(assignedEffect);
        auto& attached = native ? *accessories.objects[1] : *restore.accessories[1];
        attached.parentModel = 0;
        attached.parentBone = 1;
        sample("bound");
        secondVisible = false;
        sample("unloaded");
        if (native) {
            auto previous = std::move(accessories.objects[1]);
            accessories.Load(f, 1, meshPath);
            CopyAccessorySettings(*accessories.objects[1], *previous);
            Check(accessories.objects[1].get() != previous.get(),
                  "native reloaded accessory identity");
            mmh->RegisterObject(&accessories.objects[1]->mesh, accessories.objects[1]->sourcePath);
            accessories.ClearRecord(*previous);
        } else {
            auto* previous = restore.accessories[1];
            auto* loaded =
                static_cast<mdl::AccessoryRecord*>(::operator new(sizeof(mdl::AccessoryRecord)));
            *loaded = {};
            InitAccessoryRecord(loaded);
            const auto cwd = std::filesystem::current_path();
            Check(LoadAccessoryObject(&app, loaded, meshPath.c_str()), "reloaded port accessory");
            std::filesystem::current_path(cwd);
            CopyAccessorySettings(*loaded, *previous);
            restore.accessories[1] = loaded;
            DisposeAccessory(previous);
            ::operator delete(previous);
        }
        secondVisible = true;
        sample("reload_before_assignment");
        mapping(assignedEffect);
        sample("reloaded");
        (native ? *accessories.objects[1] : *restore.accessories[1]).parentModel = -1;
        modelVisible = false;
        sample("model_unloaded");
        if (native) {
            auto* previous = original.model.get();
            reloadedModel.Load(f, sourcePath);
            Check(original.model.get() != previous, "native reloaded model identity");
            SeedRenderMorphs(*original.model);
            original.Pose();
            original.model->comboSelIndex = original.model->comboSelIndex2 = 1;
            original.model->shadowEnabled = 1;
            original.Skin(app, world);
            mmh->RegisterModel(*original.model);
        } else {
            auto* previous = activePortModel;
            auto& loaded = f.LoadModelFile(sourcePath, 0, 1);
            Check(&loaded != previous, "port reloaded model identity");
            SeedRenderMorphs(loaded);
            SeekModelFrame(loaded, 0, 0);
            ModelApplyMorphs(&loaded);
            SetPhysicsMode(&loaded, 0, app.ModelSlots(), 0);
            SetPhysicsMode(&loaded, 1, app.ModelSlots(), 0);
            loaded.shadowEnabled = 1;
            UpdateModelVertexBuffers(&app, &loaded, &world._11);
            activePortModel = restore.model = &loaded;
            ModelDispose(previous);
            ::operator delete(previous);
        }
        modelVisible = true;
        sample("model_reload_before_assignment");
        mapping(assignedEffect);
        sample("model_reloaded");
        sample("resized", 384);
        mapping({});
        sample("detached");
        // End both runs with the same device reset, independent of the last animated draw.
        lightingStages();
        nativeEffect.ReleaseTargets();
        portEffect.ReleaseTargets();
        Hr(nativeEffect.effect->OnLostDevice(), "native standard FX lost");
        Hr(portEffect.effect->OnLostDevice(), "port standard FX lost");
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = f.window;
        pp.BackBufferWidth = pp.BackBufferHeight = 900;
        pp.BackBufferFormat = D3DFMT_A8R8G8B8;
        if (native)
            queries.Sync(app);
        else
            MmeHostOnLostDevice(&device);
        Hr(device.Reset(&pp), "scene real Reset");
        if (!native)
            MmeHostOnResetDevice(&device);
        Hr(nativeEffect.effect->OnResetDevice(), "native standard FX reset");
        Hr(portEffect.effect->OnResetDevice(), "port standard FX reset");
        sample("reset");
    };
    device.enabled = true;
    device.synchronizeQueries = false;
    stages();
    // Flush deletions before releasing original mesh wrappers or their DLL.
    app.ModelSlot(0) = nullptr;
    app.AccessorySlot(0) = app.AccessorySlot(1) = nullptr;
    app.ActiveRenderObject() = nullptr;
    queries.Sync(app);
    Hr(wrapped->BeginScene(), "empty native scene begin");
    Hr(wrapped->EndScene(), "empty native scene end");
    reloadedModel.Clear();
    for (int i = 0; i < 2; ++i)
        accessories.Clear(i);
    textureHook.Restore();
    meshHook.Restore();
    mmh.reset();
    device.enabled = device.trackCreation = false;
    native = false;
    select();
    MmeHostInitializeRuntime(GetModuleHandleW(nullptr));
    mikudancestudio::mme::OnDeviceCreated(&app, f.window);
    struct PortLifetime {
        MMDApp& app;
        ~PortLifetime() {
            mikudancestudio::mme::OnDeviceDestroyed(&app);
            MmeHostShutdownRuntime();
        }
    } portLifetime{app};
    stages();
    for (const std::string name : {"assigned.emm", "subset_none.emm"}) {
        const auto reference = output / ("native_" + name);
        const auto saved = output / ("port_" + name);
        Check(MappingRows(reference) == MappingRows(saved), "saved EMM assignment fields");
        // The built-in scene fixes both display order and paths, so key spelling,
        // row order and line endings must also agree with the original writer.
        if (modelPath.empty()) {
            auto bytes = [](const std::filesystem::path& file) {
                std::ifstream input(file, std::ios::binary);
                Check(input.good(), "open saved EMM");
                return std::string(std::istreambuf_iterator<char>(input), {});
            };
            Check(bytes(reference) == bytes(saved), "saved EMM bytes");
        }
    }
    if (modelPath.empty()) {
        for (const std::string name : {"model.emd", "accessory.emd", "imported.emd", "collapsed.emd", "presets/neighbour.emd"}) {
            const std::filesystem::path preset(name);
            const auto root = output / preset.parent_path();
            std::ifstream original(root / ("native_" + preset.filename().string()), std::ios::binary);
            std::ifstream embedded(root / ("port_" + preset.filename().string()), std::ios::binary);
            Check(original && embedded && std::string(std::istreambuf_iterator<char>(original), {}) ==
                  std::string(std::istreambuf_iterator<char>(embedded), {}), "saved EMD bytes");
        }
    }
    std::ofstream report(output / "report.json");
    report
        << "{\"architecture_bits\":" << sizeof(void*) * 8
        << ",\"hardware_vp\":" << (hardwareVp ? "true" : "false")
        << ",\"native_draw_source\":\"original MMD\",\"native_mesh_loader\":\"original MMD + MMHack\",\"pairs\":[";
    bool comma = false;
    for (const auto& stage : stageNames) {
        const auto& n = images.at(std::string("native_") + stage);
        const auto& p = images.at(std::string("port_") + stage);
        const Difference color(n.color, p.color);
        const ShadowDifference shadow(n.shadow, p.shadow);
        std::printf("compare %s: color=%u shadow=%u states=%d constants=%d\n", stage.c_str(),
                    color.pixels, shadow.pixels, n.states == p.states, n.constants == p.constants);
        // Compare pass records first to locate a divergence before final pixels.
        MmeRecordingDevice::RequireSamePasses(stage, passes[std::string("native_") + stage],
                                              passes[std::string("port_") + stage], n.passTargets,
                                              p.passTargets);
        SameImage(n, p, "original draw/MMHack/MMEffect scene image");
        Check(n.states == p.states && n.constants == p.constants &&
                  calls.at(std::string("native_") + stage) ==
                      calls.at(std::string("port_") + stage),
              "original native scene draw state/geometry");
        std::map<unsigned, unsigned> formats;
        for (const auto& pass : n.passTargets)
            for (const auto& target : pass)
                if (target.present)
                    ++formats[static_cast<unsigned>(target.desc.Format)];
        report << (comma ? "," : "") << "{\"stage\":\"" << stage
               << "\",\"color_differences\":" << color.pixels
               << ",\"shadow_differences\":" << shadow.pixels
               << ",\"draws\":" << calls.at(std::string("native_") + stage).size()
               << ",\"matrix_equal\":true,\"draw_state_equal\":true,"
                  "\"geometry_equal\":true,\"shader_constants_equal\":true,\"passes\":"
               << n.passTargets.size() << ",\"target_readbacks_by_format\":{";
        bool firstFormat = true;
        for (const auto& format : formats) {
            report << (firstFormat ? "" : ",") << '"' << format.first << "\":" << format.second;
            firstFormat = false;
        }
        report << "}}";
        comma = true;
    }
    report << "],\"failures\":0}\n";
    Check(report.good(), "native scene parity report");
    return 0;
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    try {
        Check(argc >= 9 && argc % 2 == 1 && std::wstring(argv[1]) == L"--original" &&
                  std::wstring(argv[3]) == L"--mmhack" && std::wstring(argv[5]) == L"--mme" &&
                  std::wstring(argv[7]) == L"--output",
              "expected native scene arguments");
        std::filesystem::path model, modelEffect, sceneEffect, crossMapping;
        bool renderFeatures = false, hardwareVp = false;
        for (int i = 9; i < argc; i += 2) {
            const std::wstring option(argv[i]);
            auto path = std::filesystem::absolute(argv[i + 1]);
            if (option == L"--model")
                model = path;
            else if (option == L"--model-effect")
                modelEffect = path;
            else if (option == L"--scene-effect")
                sceneEffect = path;
            else if (option == L"--cross-load")
                crossMapping = path;
            else if (option == L"--features") {
                Check(std::wstring(argv[i + 1]) == L"1", "features 1");
                renderFeatures = true;
            } else if (option == L"--hardware-vp") {
                Check(std::wstring(argv[i + 1]) == L"1", "hardware-vp 1");
                hardwareVp = true;
            } else
                Check(false, "unknown native scene option");
        }
        return RunScene(std::filesystem::absolute(argv[2]), std::filesystem::absolute(argv[4]),
                        std::filesystem::absolute(argv[6]), std::filesystem::absolute(argv[8]),
                        model, modelEffect, sceneEffect, crossMapping, renderFeatures, hardwareVp);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
