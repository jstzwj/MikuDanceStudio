#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>
#include <cmath>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "panel_number.hpp"

namespace mikudancestudio {
namespace {

// One of the four morph sliders. Each panel keeps its own selected morph
// index on the current model and echoes the value into its paired edit.
void HandleMorphSlider(MMDApp* app, HWND hwnd, int sliderId, std::size_t lane, int echoId) {
    mdl::ModelRecord* model = app->SelectedModel();
    const std::int32_t morphIndex = model->selectedMorphs[lane];
    // Gate (0x44AF11): proceed iff (physics == 2 || morphIndex > 0) &&
    // morphIndex >= 0 - the original ORs the physics byte with a positive
    // index; only a negative index unconditionally skips.
    if (morphIndex < 0 || (morphIndex <= 0 && model->physicsMode != 2)) {
        return;
    }

    const LRESULT pos = SendMessageA(GetDlgItem(hwnd, sliderId), TBM_GETPOS, 0, 0);
    const double scaled = static_cast<double>(pos) / 100.0;

    model = app->SelectedModel();
    mdl::MorphRecord* records = model->morphs;
    if (records != nullptr) {
        const std::int32_t idx = model->selectedMorphs[lane];
        records[static_cast<std::size_t>(idx)].value = static_cast<float>(scaled);
    }

    char buf[256];
    sprintf_s(buf, 0x100, "%5.4f", scaled);
    SetWindowTextA(GetDlgItem(hwnd, echoId), buf);
}

void EchoEditText(HWND hwnd, int id, const char* text) {
    HWND edit = GetDlgItem(hwnd, id);
    SendMessageA(edit, EM_SETSEL, 0, static_cast<LPARAM>(GetWindowTextLengthA(edit)));
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
}

void HandleLightSlider(MMDApp& app, HWND slider, int id) {
    const int position = static_cast<int>(SendMessageA(slider, TBM_GETPOS, 0, 0));
    auto& light = app.SceneLight();
    char text[32];
    if (id < panel::kLightDirSliderX) {
        constexpr float D3DCOLORVALUE::* colors[] = {&D3DCOLORVALUE::r, &D3DCOLORVALUE::g,
                                                     &D3DCOLORVALUE::b};
        const int channel = id - panel::kLightColorSliderR;
        const auto component = colors[channel];
        const float value = position / 256.0f;
        light.Ambient.*component = value;
        light.Specular.*component = value;
        sprintf_s(text, "%3d", position);
        EchoEditText(app.MainWindow(), panel::kLightColorEditR + channel, text);
    } else {
        constexpr float D3DVECTOR::* directions[] = {&D3DVECTOR::x, &D3DVECTOR::y, &D3DVECTOR::z};
        const int axis = id - panel::kLightDirSliderX;
        float& value = app.LightDirection()[axis];
        value = position / 100.0f;
        sprintf_s(text, "%+3.1f", PanelDecimal(value));
        EchoEditText(app.MainWindow(), panel::kLightDirEditX + axis, text);
        light.Direction.*directions[axis] = value;
        app.Renderer()->device->SetLight(0, &light);
    }
    SelectTimelineTrack(GlobalTimelineTrack::Light);
}

} // namespace

void HandleHScroll(LPARAM lParam, WPARAM wParam) {
    MMDApp* app = g_Block;
    HWND hwnd = app->MainWindow();
    const HWND ctrl = reinterpret_cast<HWND>(lParam);
    const std::uint32_t code = LOWORD(wParam);
    const int id = GetDlgCtrlID(ctrl);
    if (id >= panel::kLightColorSliderR && id <= panel::kLightDirSliderZ &&
        ctrl == GetDlgItem(hwnd, id)) {
        HandleLightSlider(*app, ctrl, id);
        return;
    }

    // ---- 505/510/515/520: morph sliders -------------------------
    if (ctrl == GetDlgItem(hwnd, panel::kMorphSlider0)) {
        HandleMorphSlider(app, hwnd, panel::kMorphSlider0, 0, panel::kMorphEdit0);
    } else if (ctrl == GetDlgItem(hwnd, panel::kMorphSlider1)) {
        HandleMorphSlider(app, hwnd, panel::kMorphSlider1, 1, panel::kMorphEdit1);
    } else if (ctrl == GetDlgItem(hwnd, panel::kMorphSlider2)) {
        HandleMorphSlider(app, hwnd, panel::kMorphSlider2, 2, panel::kMorphEdit2);
    } else if (ctrl == GetDlgItem(hwnd, panel::kMorphSlider3)) {
        HandleMorphSlider(app, hwnd, panel::kMorphSlider3, 3, panel::kMorphEdit3);
    } else if (ctrl == GetDlgItem(hwnd, panel::kFovSlider)) {
        const LRESULT pos = SendMessageA(GetDlgItem(hwnd, panel::kFovSlider), TBM_GETPOS, 0, 0);
        app->CameraFov() = static_cast<float>(pos);
        char buf[256];
        sprintf_s(buf, 0x100, "%3d", static_cast<int>(app->CameraFov()));
        EchoEditText(hwnd, panel::kFovEdit, buf);

        auto& renderer = *app->Renderer();
        constexpr float radiansPerDegree = 0.01745329238474369f;
        d3dx::D3DXMATRIXF projection;
        d3dx::Api::perspectiveFovLH(&projection, app->CameraFov() * radiansPerDegree,
                                    renderer.aspectRatio, 1.0f, 100000.0f);
        renderer.device->SetTransform(D3DTS_PROJECTION,
                                      reinterpret_cast<const D3DMATRIX*>(&projection));
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
    }
    // Self-shadow range
    else if (ctrl == GetDlgItem(hwnd, panel::kSelfShadowRangeSlider)) {
        const int range = static_cast<int>(SendMessageA(ctrl, TBM_GETPOS, 0, 0));
        app->ShadowDistance() = static_cast<float>(10000 - range) / 100000.0f;
        char text[16];
        sprintf_s(text, sizeof text, "%d", range);
        SetWindowTextA(GetDlgItem(hwnd, panel::kSelfShadowRangeEdit), text);
        app->SceneModified() = 1;
        SelectTimelineTrack(GlobalTimelineTrack::SelfShadow);
    }
    // ---- 428: timeline strip ------------------------------------------------
    else if (ctrl == GetDlgItem(hwnd, panel::kTimelineHScroll)) {
        switch (code) {
        case SB_LINELEFT:
            if (app->FloatingWindow() != nullptr || app->MouseX() <= app->state.hideRight) {
                --app->state.timelineStartFrame;
            } else {
                app->CameraDistance() =
                    static_cast<float>(static_cast<double>(app->CameraDistance()) + 1.0);
            }
            break;
        case SB_LINERIGHT:
            if (app->FloatingWindow() != nullptr || app->MouseX() <= app->state.hideRight) {
                ++app->state.timelineStartFrame;
            } else {
                app->CameraDistance() =
                    static_cast<float>(static_cast<double>(app->CameraDistance()) - 1.0);
            }
            break;
        case SB_PAGELEFT:
            app->state.timelineStartFrame -=
                app->state.timelineScrollNPage; // timeline SCROLLINFO nPage
            break;
        case SB_PAGERIGHT:
            app->state.timelineStartFrame += app->state.timelineScrollNPage;
            break;
        case SB_THUMBTRACK:
            // x64 0x7FF7CB45EF76: reads the embedded SCROLLINFO's nPos (app+0x1444),
            // not nMin; dragging the thumb moves by the delta between the absolute new and previous positions.
            app->state.timelineStartFrame +=
                static_cast<std::int32_t>(HIWORD(wParam)) -
                app->state.timelineScrollNPos; // timeline SCROLLINFO nPos
            break;
        default:
            break;
        }
        // unsigned wrap (asm: cmp/jbe against 0xFFFEF920)
        if (static_cast<std::uint32_t>(app->state.timelineStartFrame) > 0xFFFEF920u) {
            app->state.timelineStartFrame = 0;
        }
        PanelPaint(app); // 0x414610
        if (app->state.waveEnabled != 0) {
            TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
            RECT rc;
            rc.left = 6;
            rc.top = 95;
            rc.right = app->SidebarWidth() - 3;
            rc.bottom = 146;
            InvalidateRect(hwnd, &rc, FALSE);
        }
    }
}

} // namespace mikudancestudio
