// Real original MikuDanceStudio + MMEffect + real ~/Public/ray-mmd (ray.x + ray.fx +
// Main/main.fx + Materials/material_2.0.fx + Sky Hemisphere) renderer under Wine/DX9
// for true cross-engine A/B comparison against MikuDanceStudio-NG.

#include "scene_effect_fixture.hpp"
#include "mmhack_api.h"
#include "MMDExport.h"
#include "mme_log.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void WriteRgba(const std::filesystem::path& path, const std::vector<DWORD>& bgra) {
    std::vector<unsigned char> rgba(bgra.size() * 4);
    for (std::size_t i = 0; i < bgra.size(); ++i) {
        const DWORD p = bgra[i];
        rgba[i * 4 + 0] = static_cast<unsigned char>((p >> 16) & 0xFF);
        rgba[i * 4 + 1] = static_cast<unsigned char>((p >> 8) & 0xFF);
        rgba[i * 4 + 2] = static_cast<unsigned char>(p & 0xFF);
        rgba[i * 4 + 3] = static_cast<unsigned char>((p >> 24) & 0xFF);
    }
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
}

int Run(const std::filesystem::path& modelPath, const std::filesystem::path& rayDir,
        const std::filesystem::path& outDir) {
    Fixture f;
    if (!f.ready) {
        std::fprintf(stderr, "D3D9 HAL device unavailable\n");
        return 77;
    }
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "caps");
    if (caps.DeviceType == D3DDEVTYPE_NULLREF || ((caps.PixelShaderVersion >> 8) & 255) < 3)
        return 77;

    MmeRecordingDevice recording(f.device);
    recording.capturePasses = true;
    f.device = &recording;
    f.renderer->device = &recording;
    struct DeviceLifetime {
        Fixture& fixture;
        ~DeviceLifetime() {
            auto* dev = static_cast<MmeRecordingDevice*>(fixture.device);
            fixture.device = dev->real;
            fixture.renderer->device = fixture.device;
        }
    } deviceLifetime{f};

    SharedToons toons(f);
    auto& app = *f.app;
    app.ResetSceneLight();
    app.CameraMode() = 1;
    app.PlaybackActive() = 1;
    app.CameraFov() = 30;
    app.ShadowDistance() = 0.01125f;
    app.ShadowMode() = 2;
    app.state.selfShadowEnabled = 1;
    app.GroundGridEnabled() = 0;
    app.GroundShadowEnabled() = 0;
    f.renderer->shaderModelCaps = caps.MaxAnisotropy;

    // 1. Load Sour Miku (slot 0), Ray-MMD Sky Hemisphere (slot 1), ray_controller.pmx (slot 2)
    auto& miku = f.LoadModelFile(modelPath, 0, 1);
    const auto skyPmx = rayDir / "Skybox" / "Sky Hemisphere" / "Sky with box.pmx";
    const auto ctrlPmx = rayDir / "ray_controller.pmx";
    mdl::ModelRecord* skyModel = nullptr;
    mdl::ModelRecord* ctrlModel = nullptr;
    if (std::filesystem::is_regular_file(skyPmx))
        skyModel = &f.LoadModelFile(skyPmx, 1, 2);
    if (std::filesystem::is_regular_file(ctrlPmx))
        ctrlModel = &f.LoadModelFile(ctrlPmx, 2, 3);

    D3DXMATRIX world, view, projection;
    D3DXMatrixIdentity(&world);
    std::memcpy(&app.ViewRotationTransform(), &world, sizeof(world));
    const D3DXVECTOR3 center(0.0f, 10.0f, 0.0f);
    const D3DXVECTOR3 eye(0.0f, 10.0f, -45.0f);
    const D3DXVECTOR3 up(0.0f, 1.0f, 0.0f);
    app.ViewOffsetX() = eye.x;
    app.ViewOffsetY() = center.y;
    std::memcpy(app.CameraPosition(), &center, sizeof(center));
    app.CameraDistance() = eye.z;
    D3DXMatrixLookAtLH(&view, &eye, &center, &up);
    D3DXMatrixPerspectiveFovLH(&projection, 3.14159265358979323846f / 6.0f, 1.0f, 0.5f, 50000.0f);

    auto prepModel = [&](mdl::ModelRecord& m) {
        SeekModelFrame(m, 0, 0);
        ModelApplyMorphs(&m);
        SetPhysicsMode(&m, 0, app.ModelSlots(), 0);
        SetPhysicsMode(&m, 1, app.ModelSlots(), 0);
        m.toonFlag = 1;
        UpdateModelVertexBuffers(&app, &m, &world._11);
    };
    prepModel(miku);
    if (skyModel)
        prepModel(*skyModel);
    if (ctrlModel)
        prepModel(*ctrlModel);
    app.SetSelectedModelSlot(0);

    // 2. Load real ray.x accessory into slot 0
    const auto rayX = rayDir / "ray.x";
    Check(std::filesystem::is_regular_file(rayX), "ray.x must exist");
    auto* acs = static_cast<mdl::AccessoryRecord*>(::operator new(sizeof(mdl::AccessoryRecord)));
    std::memset(acs, 0, sizeof(*acs));
    InitAccessoryRecord(acs);
    app.AccessorySlot(0) = acs;
    {
        const auto prevCwd = std::filesystem::current_path();
        const bool ok = LoadAccessoryObject(&app, acs, rayX.c_str());
        std::filesystem::current_path(prevCwd);
        Check(ok, "LoadAccessoryObject(ray.x)");
    }
    acs->order = 0;
    acs->scale = 1.0f;
    acs->opacity = 1.0f;
    acs->visible = 1;
    acs->shadowEnabled = 1;
    app.AccessoryRenderSplitOrder() = 1;

    StandardEffect effect(*f.renderer, f.device, 3);
    std::filesystem::create_directories(outDir);

    // 3. Render standard MMD Legacy baseline (before MMEffect)
    const auto legacyImg = Draw(f, effect, view, projection, world, outDir, "mmd_legacy_512x512");
    WriteRgba(outDir / "mmd_legacy_512x512.rgba", legacyImg.color);

    // 4. Initialize MMEffect and assign real Ray-MMD effects via EMM
    EnableWindow(GetDlgItem(f.window, panel::kCurrentFrameEdit), FALSE);
    MmeHostInitializeRuntime(GetModuleHandleW(nullptr));
    mikudancestudio::mme::OnDeviceCreated(&app, f.window);
    struct HostLifetime {
        MMDApp& app;
        ~HostLifetime() {
            mikudancestudio::mme::OnDeviceDestroyed(&app);
            MmeHostShutdownRuntime();
        }
    } host{app};

    const auto emmPath = f.directory / "ray_real_ab.emm";
    {
        const auto mainFx = (rayDir / "Main" / "main.fx").string();
        const auto rayFx = (rayDir / "ray.fx").string();
        const auto matFx = (rayDir / "Materials" / "material_2.0.fx").string();
        const auto skyBoxFx = (rayDir / "Skybox" / "Sky Hemisphere" / "Sky with box.fx").string();
        const auto skyLightFx =
            (rayDir / "Skybox" / "Sky Hemisphere" / "Sky with lighting.fx").string();

        std::ofstream ef(emmPath);
        ef << "[Info]\nVersion=3\n";
        ef << "[Object]\n";
        ef << "Pmd0=" << ExpGetPmdFilename(0) << "\n";
        if (skyModel)
            ef << "Pmd1=" << ExpGetPmdFilename(1) << "\n";
        if (ctrlModel)
            ef << "Pmd2=" << ExpGetPmdFilename(2) << "\n";
        ef << "Acs0=" << ExpGetAcsFilename(0) << "\n";

        ef << "[Effect]\n";
        ef << "Default=none\n";
        ef << "Pmd0=" << mainFx << "\n";
        if (skyModel)
            ef << "Pmd1=" << skyBoxFx << "\n";
        if (ctrlModel)
            ef << "Pmd2=none\n";
        ef << "Acs0.show=true\n";
        ef << "Acs0=" << rayFx << "\n";

        ef << "[Effect@MaterialMap]\n";
        ef << "Owner=Acs0\n";
        ef << "Pmd0=" << matFx << "\n";
        if (skyModel)
            ef << "Pmd1=hide\n";
        if (ctrlModel)
            ef << "Pmd2=hide\n";

        if (skyModel) {
            ef << "[Effect@EnvLightMap]\n";
            ef << "Owner=Acs0\n";
            ef << "Pmd1=" << skyLightFx << "\n";
        }
        ef << "[Effect@SSAOMap]\n";
        ef << "Owner=Acs0\n";
        ef << "Pmd0=" << (rayDir / "Shadow" / "SSAO visibility 1.0.fx").string() << "\n";
        if (skyModel) ef << "Pmd1=hide\n";
        if (ctrlModel) ef << "Pmd2=hide\n";
        for (int c = 1; c <= 4; ++c) {
            ef << "[Effect@PSSM" << c << "]\n";
            ef << "Owner=Acs0\n";
            ef << "Pmd0=" << (rayDir / "Shadow" / ("PSSM" + std::to_string(c) + ".fx")).string() << "\n";
            if (skyModel) ef << "Pmd1=hide\n";
            if (ctrlModel) ef << "Pmd2=hide\n";
        }
    }

    // Run one unassigned frame so MMEffect completes device/default-effect initialization
    // before MmeEmmLoad binds Ray-MMD effects.
    (void)Draw(f, effect, view, projection, world, outDir, "mmd_mme_init");
    if (const char* logText = ::mme::MmeGetLogDialogText(); logText && *logText)
        std::printf("=== MME LOG AFTER INIT ===\n%s\n=== END MME LOG ===\n", logText);

    const bool emmLoaded = ::mme::MmeEmmLoad(emmPath.string().c_str());
    std::printf("MmeEmmLoad(%s) = %d\n", emmPath.string().c_str(), int(emmLoaded));
    if (const char* logText = ::mme::MmeGetLogDialogText(); logText && *logText)
        std::printf("=== MME LOG ===\n%s\n=== END MME LOG ===\n", logText);
    Check(emmLoaded, "MmeEmmLoad real ray-mmd");

    // 5. Render warm-up frame + final frame through real Ray-MMD!
    recording.draws.clear();
    recording.screenDraws = 0;
    (void)Draw(f, effect, view, projection, world, outDir, "mmd_real_raymmd_warmup");
    std::printf("warmup: totalDraws=%zu screenDraws=%u acsOrder=%d acsDisp=%d\n",
                recording.draws.size(), recording.screenDraws, ExpGetAcsOrder(0), int(ExpGetAcsDisp(0)));
    if (const char* logText = ::mme::MmeGetLogDialogText(); logText && *logText)
        std::printf("=== MME LOG AFTER WARMUP ===\n%s\n=== END MME LOG ===\n", logText);
    recording.draws.clear();
    recording.screenDraws = 0;
    const auto rayImg = Draw(f, effect, view, projection, world, outDir, "mmd_real_raymmd_512x512");
    std::printf("final: totalDraws=%zu screenDraws=%u\n", recording.draws.size(), recording.screenDraws);
    if (const char* logText = ::mme::MmeGetLogDialogText(); logText && *logText)
        std::printf("=== MME LOG AFTER FINAL ===\n%s\n=== END MME LOG ===\n", logText);
    WriteRgba(outDir / "mmd_real_raymmd_512x512.rgba", rayImg.color);

    Check(rayImg.color != legacyImg.color, "Real Ray-MMD must differ from Legacy MMD");
    std::printf("SUCCESS: Real MikuDanceStudio + Ray-MMD rendered 512x512 (legacy=%016llX ray=%016llX)\n",
                Digest(legacyImg.color), Digest(rayImg.color));
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetEnvironmentVariableA("OMP_NUM_THREADS", "1");
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const auto hook =
        SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    int rc = 1;
    try {
        std::filesystem::path modelPath, rayDir, outDir;
        for (int i = 1; i + 1 < argc; i += 2) {
            const std::wstring opt(argv[i]);
            if (opt == L"--model")
                modelPath = std::filesystem::absolute(argv[i + 1]);
            else if (opt == L"--ray-dir")
                rayDir = std::filesystem::absolute(argv[i + 1]);
            else if (opt == L"--output")
                outDir = std::filesystem::absolute(argv[i + 1]);
        }
        Check(!modelPath.empty() && !rayDir.empty() && !outDir.empty(),
              "Usage: --model <pmx> --ray-dir <ray-mmd> --output <dir>");
        rc = Run(modelPath, rayDir, outDir);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ray_mmd_real_ab_runner error: %s\n", e.what());
    }
    UnhookWindowsHookEx(hook);
    return rc;
}
