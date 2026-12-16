#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <cstdint>
#include <cstdio>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "panel_input.hpp"
#include "panel_number.hpp"

namespace mikudancestudio {
namespace {

void HandleMorphSlider(MMDApp& app, const panel::SliderBinding& binding, int position) {
    auto* model = app.SelectedModel();
    if (!model)
        return;
    const int index = model->selectedMorphs[binding.morphLane];
    if (index < 0 || (index == 0 && model->physicsMode != 2))
        return;
    const float weight = position / 100.0f;
    if (model->morphs)
        model->morphs[index].value = weight;
    char text[32];
    sprintf_s(text, "%5.4f", weight);
    SetDlgItemTextA(app.MainWindow(), binding.edit, text);
}

void HandleLightSlider(MMDApp& app, const panel::SliderBinding& binding, int position) {
    const int id = binding.slider;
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
        panel::ReplaceEditText(app.MainWindow(), binding.edit, text);
    } else {
        constexpr float D3DVECTOR::* directions[] = {&D3DVECTOR::x, &D3DVECTOR::y, &D3DVECTOR::z};
        const int axis = id - panel::kLightDirSliderX;
        float& value = app.LightDirection()[axis];
        value = position / 100.0f;
        sprintf_s(text, "%+3.1f", PanelDecimal(value));
        panel::ReplaceEditText(app.MainWindow(), binding.edit, text);
        light.Direction.*directions[axis] = value;
        app.Renderer()->device->SetLight(0, &light);
    }
    SelectTimelineTrack(GlobalTimelineTrack::Light);
}

} // namespace

void ApplyPanelFov(MMDApp& app) {
    auto& renderer = *app.Renderer();
    constexpr float radiansPerDegree = 0.01745329238474369f;
    d3dx::D3DXMATRIXF projection;
    d3dx::Api::perspectiveFovLH(&projection, app.CameraFov() * radiansPerDegree,
                                renderer.aspectRatio, 1.0f, 100000.0f);
    renderer.device->SetTransform(D3DTS_PROJECTION,
                                  reinterpret_cast<const D3DMATRIX*>(&projection));
    SelectTimelineTrack(GlobalTimelineTrack::Camera);
}

void HandleHScroll(HWND ctrl, WPARAM wParam) {
    auto* app = g_Block;
    const HWND hwnd = app->MainWindow();
    const int id = GetDlgCtrlID(ctrl);
    if (!ctrl || ctrl != GetDlgItem(hwnd, id))
        return;
    if (id == panel::kTimelineHScroll) {
        const auto code = LOWORD(wParam);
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
            app->state.timelineStartFrame -= app->state.timelineScrollNPage;
            break;
        case SB_PAGERIGHT:
            app->state.timelineStartFrame += app->state.timelineScrollNPage;
            break;
        case SB_THUMBTRACK:
            app->state.timelineStartFrame +=
                static_cast<std::int32_t>(HIWORD(wParam)) - app->state.timelineScrollNPos;
            break;
        default:
            break;
        }
        if (static_cast<std::uint32_t>(app->state.timelineStartFrame) > 0xFFFEF920u) {
            app->state.timelineStartFrame = 0;
        }
        PanelPaint(app);
        if (app->state.waveEnabled != 0) {
            TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
            RECT rc;
            rc.left = 6;
            rc.top = 95;
            rc.right = app->SidebarWidth() - 3;
            rc.bottom = 146;
            InvalidateRect(hwnd, &rc, FALSE);
        }
        return;
    }

    const auto* binding = panel::FindSlider(id);
    if (!binding || binding->slider != id || !binding->edit)
        return;
    const int position = static_cast<int>(SendMessageA(ctrl, TBM_GETPOS, 0, 0));
    char text[32];
    if (id == panel::kFovSlider) {
        app->CameraFov() = static_cast<float>(position);
        sprintf_s(text, "%3d", position);
        panel::ReplaceEditText(hwnd, binding->edit, text);
        ApplyPanelFov(*app);
    } else if (id == panel::kSelfShadowRangeSlider) {
        app->ShadowDistance() = static_cast<float>(10000 - position) / 100000.0f;
        sprintf_s(text, "%d", position);
        SetDlgItemTextA(hwnd, binding->edit, text);
        app->SceneModified() = 1;
        SelectTimelineTrack(GlobalTimelineTrack::SelfShadow);
    } else if (id >= panel::kLightColorSliderR && id <= panel::kLightDirSliderZ) {
        HandleLightSlider(*app, *binding, position);
    } else if (binding->morphLane >= 0) {
        HandleMorphSlider(*app, *binding, position);
    }
}

} // namespace mikudancestudio
