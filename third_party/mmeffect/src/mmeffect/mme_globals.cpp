#include "mme_globals.h"

#include <mmsystem.h>
#include "mmhack_api.h"

namespace mme {

std::string g_exeDir;
std::string g_iniPath;
bool g_emmAutoSave = true;
bool g_skipValidation = false;
bool g_debugMode = false;
bool g_autoReload = true;
bool g_engineMipFilterOk = false;

HWND g_mainWindow = nullptr;
bool g_uiJapaneseFlag = true;
MmeContext* g_context = nullptr;
StandardEffect g_standardEffect;

void StandardEffect::bind(ID3DXEffect& source)
{
    static constexpr const char* names[] = {
        "matWorld", "matWorldViewProj", "matLightViewProj", "matRotate",
        "EgColor", "ToonColor", "LightDir", "SpcColor", "Place", "DifColor",
        "parthf", "spadd", "transp", "TexCAdd", "TexCMul", "SphCAdd", "SphCMul"
    };
    static_assert(std::size(names) == kParamCount);
    for (size_t i = 0; i < handles.size(); ++i)
        handles[i] = source.GetParameterByName(nullptr, names[i]);
    effect = &source;
}

SceneTransforms g_sceneTransforms;

void SceneTransforms::captureCamera(IDirect3DDevice9& device)
{
    world.capture(device);
    device.GetTransform(D3DTS_VIEW, &camera.view);
    // MMD puts the camera rotation and focus translation in D3DTS_WORLD.
    D3DXMatrixMultiply(&camera.view, &world.matrix, &camera.view);
    device.GetTransform(D3DTS_PROJECTION, &camera.projection);
    D3DXMatrixMultiply(&camera.viewProjection, &camera.view, &camera.projection);
    device.GetLight(0, &deviceLight);
}

void SceneTransforms::captureLightOnFirstDraw()
{
    if (lightCaptured || GetCurrentDrawType() == 0)
        return;
    lightCaptured = true;
    GetLightViewProjMatrix(&light.view, &light.projection, &light.viewProjection);
}

EffectTime g_effectTime;

EffectMouse g_mouse;
D3DVIEWPORT9 g_beginViewport{0, 0, 1, 1, 0, 0};

void MmeCaptureViewport(IDirect3DDevice9* device)
{
    if (device)
        device->GetViewport(&g_beginViewport);
    if (!g_beginViewport.Width)
        g_beginViewport.Width = 1;
    if (!g_beginViewport.Height)
        g_beginViewport.Height = 1;
}

void EffectMouse::update(UINT message, LPARAM position)
{
    // Button-up keeps both the press location and its timestamp.
    int button = -1;
    switch (message) {
    case WM_LBUTTONUP: buttons[0].z = 0; return;
    case WM_RBUTTONUP: buttons[1].z = 0; return;
    case WM_MBUTTONUP: buttons[2].z = 0; return;
    case WM_LBUTTONDOWN: button = 0; break;
    case WM_RBUTTONDOWN: button = 1; break;
    case WM_MBUTTONDOWN: button = 2; break;
    case WM_MOUSEMOVE: break;
    default: return;
    }

    const auto& viewport = g_beginViewport;
    const int px = LOWORD(position) - static_cast<int>(viewport.X);
    const int py = HIWORD(position) - static_cast<int>(viewport.Y);
    x = static_cast<float>(px * 2.0 / viewport.Width - 1.0);
    y = -static_cast<float>(py * 2.0 / viewport.Height - 1.0);
    if (button >= 0)
        buttons[button] = {x, y, 1.0f, g_effectTime.time};
}

static float SecondsSince(DWORD tick, DWORD start)
{
    const DWORD milliseconds = tick - start;
#ifdef _WIN64
    return static_cast<float>(milliseconds) / 1000.0f;
#else
    return static_cast<float>(static_cast<double>(milliseconds) / 1000.0);
#endif
}

void EffectTime::advance(DWORD tick, float frameTime, bool editing)
{
    if (!initialized || (editing && !wasEditing))
        editStart = tick;

    if (!initialized) {
        elapsed = 1.0f / 30.0f;
        timelineDelta = 0.0f;
    } else {
        timelineDelta = frameTime - timeline;
        elapsed = editing || wasEditing ? SecondsSince(tick, previousTick) : timelineDelta;
    }

    time = editing ? SecondsSince(tick, editStart) : frameTime;
    timeline = frameTime;
    wasEditing = editing;
    previousTick = tick;
    initialized = true;
}

void MmeUpdateFrameTime()
{
    const DWORD tick = timeGetTime();
    const float frameTime = GetCurrentFrameTime();
    g_effectTime.advance(tick, frameTime, IsEditMode() != 0);
}

} // namespace mme
