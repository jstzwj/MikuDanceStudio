#pragma once

#include <array>
#include <string>

#include <windows.h>
#include <d3d9.h>
#include <d3dx9.h>

#include "../scene_transforms.h"

namespace mme {

class MmeContext;

enum MmeParamIndex {
    kParamMatWorld,
    kParamMatWorldViewProj,
    kParamMatLightViewProj,
    kParamMatRotate,
    kParamEgColor,
    kParamToonColor,
    kParamLightDir,
    kParamSpcColor,
    kParamPlace,
    kParamDifColor,
    kParamParthf,
    kParamSpadd,
    kParamTransp,
    kParamTexCAdd,
    kParamTexCMul,
    kParamSphCAdd,
    kParamSphCMul,
    kParamCount,
};

// The host owns the standard effect. Its handles are valid for that instance only.
struct StandardEffect {
    ID3DXEffect* effect = nullptr;
    std::array<D3DXHANDLE, kParamCount> handles{};

    void bind(ID3DXEffect& source);
};

extern StandardEffect g_standardEffect;
extern MmeContext* g_context;
extern SceneTransforms g_sceneTransforms;

extern std::string g_exeDir;
extern std::string g_iniPath;
extern bool g_emmAutoSave;
extern bool g_skipValidation;
extern bool g_debugMode;
extern bool g_autoReload;
extern bool g_engineMipFilterOk;

extern HWND g_mainWindow;
extern bool g_uiJapaneseFlag;
bool MmeIsEnglishUiMode();

// TIME follows the edit clock or playback. TIME2 always follows the timeline.
struct EffectTime {
    float time = 0.0f;
    float elapsed = 0.0f;
    float timeline = 0.0f;
    float timelineDelta = 0.0f;

    void advance(DWORD tick, float frameTime, bool editing);

private:
    DWORD editStart = 0;
    DWORD previousTick = 0;
    bool initialized = false;
    bool wasEditing = false;
};

extern EffectTime g_effectTime;

// SAS mouse parameters use viewport coordinates and the time of the last press.
struct EffectMouse {
    float x = 0;
    float y = 0;
    std::array<D3DXVECTOR4, 3> buttons{{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}};

    void update(UINT message, LPARAM position);
};

extern EffectMouse g_mouse;
extern D3DVIEWPORT9 g_beginViewport;
void MmeCaptureViewport(IDirect3DDevice9* device);
void MmeUpdateFrameTime();

} // namespace mme
