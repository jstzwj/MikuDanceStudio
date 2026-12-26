#pragma once

#include "scene_render_fixture.hpp"

namespace {

// The original sets the view last, immediately before preparing its draw batches.
// Stop at that device call so the rest of the frame can be tested independently.
struct CameraDevice : SnapshotDeviceFixture {
    static constexpr DWORD viewReady = 0xE0010001;
    MMDApp& app;
    HRESULT result = E_FAIL;

    explicit CameraDevice(MMDApp& scene)
        : SnapshotDeviceFixture(scene.Renderer()->device), app(scene) {}

    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9* light) override {
        app.SceneLight().Direction = light->Direction;
        return real->SetLight(index, &app.SceneLight());
    }

    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE kind,
                                           const D3DMATRIX* matrix) override {
        result = real->SetTransform(kind, matrix);
        if (kind == D3DTS_VIEW || FAILED(result))
            RaiseException(viewReady, 0, 0, nullptr);
        return result;
    }

    using Render = void(__thiscall*)(MMDAppState*);
    void Capture(Render render) {
        __try {
            render(&app.state);
        } __except (GetExceptionCode() == viewReady ? EXCEPTION_EXECUTE_HANDLER
                                                    : EXCEPTION_CONTINUE_SEARCH) {}
    }
};

void ApplyOriginalCamera(OriginalPhysicsModule& image, MMDApp& app) {
    CameraDevice capture(app);
    app.Renderer()->device = &capture;
    capture.Capture(image.Function<CameraDevice::Render>(sizeof(void*) == 8 ? 0x274F0 : 0x6B090));
    app.Renderer()->device = capture.real;
    Hr(capture.result, "original camera");
    std::memcpy(&app.ViewRotationTransform(), app.state.reservedViewRotationTransform,
                sizeof(D3DMATRIX));
}

void CompareCamera(Fixture& port, Fixture& original) {
    for (auto kind : {D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION}) {
        D3DMATRIX a{}, b{};
        Hr(port.device->GetTransform(kind, &a), "camera transform");
        Hr(original.device->GetTransform(kind, &b), "reference camera transform");
        if (std::memcmp(&a, &b, sizeof a)) {
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    if (a.m[i][j] != b.m[i][j])
                        std::fprintf(stderr, "transform %d [%d,%d] %.9g vs %.9g\n", kind, i, j,
                                     a.m[i][j], b.m[i][j]);
            Check(false, "camera transform differs from MMD");
        }
    }
    auto& a = *port.app;
    auto& b = *original.app;
    Check(a.ViewOffsetX() == b.ViewOffsetX() && a.ViewOffsetY() == b.ViewOffsetY() &&
              a.CameraDistance() == b.CameraDistance(),
          "camera eye differs from MMD");
    Check(!std::memcmp(&a.CameraAttachmentBasis(), &b.CameraAttachmentBasis(), sizeof(D3DMATRIX)),
          "saved camera basis differs from MMD");
    Check(!std::memcmp(&a.ViewRotationTransform(), &b.ViewRotationTransform(), sizeof(D3DMATRIX)),
          "camera rotation differs from MMD");
    Check(!std::memcmp(&a.SceneLight().Direction, &b.SceneLight().Direction, sizeof(D3DVECTOR)),
          "rotated light differs from MMD");
}

} // namespace
