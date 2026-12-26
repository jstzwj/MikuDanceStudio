#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <cstring>

#include "interpolation_panel.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/interpolation_curve.hpp"

namespace mikudancestudio {
namespace {

constexpr int kHandleMax = kCurvePanelSize - 1;
constexpr int kCurveBaseline = kHandleMax - 1;
constexpr int kHandleTolerance = 5;
constexpr int kCurveSteps = 100;

int ChannelSelection(HWND window) {
    const HWND combo = GetDlgItem(window, panel::kInterpCurveCombo);
    return combo ? static_cast<int>(SendMessageA(combo, CB_GETCURSEL, 0, 0)) : CB_ERR;
}

struct Channels {
    int first, end;

    bool All() const { return end - first > 1; }
};

enum class KeyScope {
    Selection,
    FirstSelected
};

template <class Key, class Visit>
void VisitKeys(Key* keys, std::size_t count, std::uint8_t Key::* mark, int selected, Visit visit,
               KeyScope scope) {
    if (!keys)
        return;
    constexpr int channelCount = sizeof(Key::interpolation) / 4;
    const Channels channels =
        selected < channelCount ? Channels{selected, selected + 1} : Channels{0, channelCount};
    for (std::size_t i = 0; i < count; ++i) {
        if (!(keys[i].*mark))
            continue;
        visit(keys[i], channels);
        if (scope == KeyScope::FirstSelected)
            break;
    }
}

template <class Visit>
void VisitSelection(MMDApp& app, int selected, Visit visit, KeyScope scope = KeyScope::Selection) {
    if (selected < 0)
        return;
    if (app.CameraMode()) {
        VisitKeys(app.CameraKeys(), mdl::kTimelineKeyCapacity, &mdl::CameraKey::selected, selected,
                  visit, scope);
    } else if (auto* model = app.SelectedModel()) {
        VisitKeys(model->boneKeys, mdl::kBoneKeyCapacity, &mdl::BoneKey::allocated, selected, visit,
                  scope);
    }
}

// A mode switch can remove the active combo item. MMD then previews the byte preceding
// each row. The first belongs to the previous field, the other three to the last channel.
InterpolationCurve PreviewWithoutChannel(mdl::BoneKey& key) {
    const auto last = mdl::CurveAt(key, 3).Read();
    return {{static_cast<std::uint8_t>(key.next >> 24), last.first.x},
            {last.first.y, last.second.x}};
}

InterpolationCurve PreviewWithoutChannel(mdl::CameraKey& key) {
    std::uint32_t targetZ;
    std::memcpy(&targetZ, &key.target[2], sizeof(targetZ));
    const auto last = mdl::CurveAt(key, 5).Read();
    return {{static_cast<std::uint8_t>(targetZ >> 24), last.first.x},
            {last.first.y, last.second.x}};
}

void ClearPanel(HDC dc) {
    if (!dc)
        return;
    RECT bounds{0, 0, kCurvePanelSize, kCurvePanelSize};
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
}

void InvalidatePanel(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    auto area = CurvePanelRect(client.bottom);
    ++area.right;
    ++area.bottom;
    InvalidateRect(window, &area, FALSE);
}

int Coordinate(std::uint8_t value) {
    return static_cast<std::int8_t>(value);
}

// de Casteljau interpolation. Keep the intermediate points in single
// precision and truncate only after the final interpolation.
int SampleAxis(int first, int second, float t) {
    const float a = first * t;
    const float b = first + (second - first) * t;
    const float c = second + (kCurvePanelSize - second) * t;
    const float d = a + (b - a) * t;
    const float e = b + (c - b) * t;
    return static_cast<int>(d + (e - d) * t);
}

void DrawCurve(HDC dc, InterpolationCurve curve) {
    if (!dc)
        return;
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 255));
    HGDIOBJ previous = SelectObject(dc, pen);
    // MMD draws the curve one pixel above its control handles.
    MoveToEx(dc, 0, kCurveBaseline, nullptr);
    for (int step = 1; step < kCurveSteps; ++step) {
        const float t = static_cast<float>(step) / kCurveSteps;
        const int x = SampleAxis(Coordinate(curve.first.x), Coordinate(curve.second.x), t);
        const int y = SampleAxis(Coordinate(curve.first.y), Coordinate(curve.second.y), t);
        LineTo(dc, x, kCurveBaseline - y);
    }
    SelectObject(dc, previous);
    DeleteObject(pen);
}

POINT HandlePosition(CurvePoint point) {
    return {Coordinate(point.x), kHandleMax - Coordinate(point.y)};
}

CurvePoint DragPosition(int x, int y, int bottom) {
    const auto panel = CurvePanelRect(bottom);
    const auto clamp = [](int value) {
        return static_cast<std::uint8_t>(std::clamp(value, 0, kHandleMax));
    };
    return {clamp(x - panel.left), clamp(panel.bottom - 1 - y)};
}

InterpolationControlPoint HitHandle(const MMDAppState& state, int x, int y, int bottom) {
    const auto panel = CurvePanelRect(bottom);
    const auto hit = [&](CurvePoint handle) {
        return std::abs(x - panel.left - Coordinate(handle.x)) < kHandleTolerance &&
               std::abs(y - panel.top - Coordinate(handle.y)) < kHandleTolerance;
    };
    if (hit(state.curveHandles[0]))
        return InterpolationControlPoint::First;
    if (hit(state.curveHandles[1]))
        return InterpolationControlPoint::Second;
    return InterpolationControlPoint::None;
}

void DrawHandles(MMDApp& app, InterpolationCurve curve) {
    HDC dc = app.CurveDC();
    const POINT points[] = {HandlePosition(curve.first), HandlePosition(curve.second)};
    for (int i = 0; i < 2; ++i)
        app.state.curveHandles[i] = {static_cast<std::uint8_t>(points[i].x),
                                     static_cast<std::uint8_t>(points[i].y)};
    if (!dc)
        return;
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 0, 0));
    HGDIOBJ previous = SelectObject(dc, pen);
    for (const auto& point : points) {
        MoveToEx(dc, point.x - 3, point.y - 3, nullptr);
        LineTo(dc, point.x + 3, point.y + 3);
        MoveToEx(dc, point.x + 3, point.y - 3, nullptr);
        LineTo(dc, point.x - 3, point.y + 3);
    }
    SelectObject(dc, GetStockObject(BLACK_PEN));
    MoveToEx(dc, 0, kHandleMax, nullptr);
    LineTo(dc, points[0].x, points[0].y);
    MoveToEx(dc, kHandleMax, 0, nullptr);
    LineTo(dc, points[1].x, points[1].y);
    SelectObject(dc, previous);
    DeleteObject(pen);
}

// Copy compares each channel with its counterpart on the first key. Shared handles
// require a single curve across every selected channel and key.
struct CurvePreview {
    std::array<InterpolationCurve, 6> firstKey{};
    InterpolationCurve baseline{};
    bool found = false;
    bool matchingChannels = true;
    bool sharedHandles = false;

    template <class Key> void DrawKey(HDC dc, Key& key, Channels channels, bool noChannel) {
        for (int c = channels.first; c < channels.end; ++c) {
            const auto curve = noChannel ? PreviewWithoutChannel(key) : mdl::CurveAt(key, c).Read();
            if (!found)
                firstKey[c] = curve;
            else if (curve != firstKey[c])
                matchingChannels = false;

            if (!found && c == channels.first) {
                baseline = curve;
                DrawCurve(dc, curve);
                sharedHandles = true;
            } else if (curve != baseline) {
                DrawCurve(dc, curve);
                sharedHandles = false;
            }
        }
        found = true;
    }
};

} // namespace

void SelectionReeval(MMDApp* app) {
    const HWND window = app->MainWindow();
    HDC dc = app->CurveDC();
    ClearPanel(dc);
    const int selected = ChannelSelection(window);
    const bool noChannel = selected == CB_ERR;
    CurvePreview preview;
    VisitSelection(*app, noChannel ? 0 : selected, [&](auto& key, Channels channels) {
        preview.DrawKey(dc, key, channels, noChannel);
    });

    app->state.curveHandlesVisible = preview.sharedHandles;
    if (preview.sharedHandles)
        DrawHandles(*app, preview.baseline);
    EnableWindow(GetDlgItem(window, panel::kCurveCopyButton), preview.matchingChannels);
    EnableWindow(GetDlgItem(window, panel::kCurveLinearButton), preview.found);
    EnableWindow(GetDlgItem(window, panel::kCurvePasteButton),
                 preview.found && app->state.curveClipboard.HasCurve());
    InvalidatePanel(window);
}

void BeginInterpolationDrag(MMDApp& app, int x, int y, int bottom) {
    if (!(app.state.curveHandlesVisible & 1) || app.PlaybackActive())
        return;
    const auto handle = HitHandle(app.state, x, y, bottom);
    if (handle == InterpolationControlPoint::None)
        return;
    if (auto* model = app.SelectedModel())
        SnapshotSelectedKeysForUndo(model, app.CurrentFrame());
    app.DraggedInterpolationPoint() = handle;
}

void DragInterpolationControlPoint(MMDApp* app) {
    const auto handle = app->DraggedInterpolationPoint();
    if (handle == InterpolationControlPoint::None)
        return;
    const HWND window = app->MainWindow();
    RECT client{};
    GetClientRect(window, &client);
    const auto point = DragPosition(app->MouseX(), app->MouseY(), client.bottom);
    std::optional<InterpolationCurve> preview;
    VisitSelection(*app, ChannelSelection(window), [&](auto& key, Channels channels) {
        for (int c = channels.first; c < channels.end; ++c) {
            auto curve = mdl::CurveAt(key, c);
            if (handle == InterpolationControlPoint::First)
                curve.SetFirst(point);
            else
                curve.SetSecond(point);
        }
        preview = mdl::CurveAt(key, channels.first).Read();
    });
    if (preview) {
        ClearPanel(app->CurveDC());
        DrawCurve(app->CurveDC(), *preview);
        DrawHandles(*app, *preview);
        InvalidatePanel(window);
    }
}

void CopyInterpolationCurve(MMDApp& app) {
    auto& clipboard = app.state.curveClipboard;
    const auto copy = [&](auto& key, Channels channels) {
        EnableWindow(GetDlgItem(app.MainWindow(), panel::kCurvePasteButton), TRUE);
        if (channels.All()) {
            // A bone has no distance or FOV channel. Leave those two slots intact.
            for (int c = 0; c < channels.end; ++c)
                mdl::CurveAt(clipboard, c).Set(mdl::CurveAt(key, c).Read());
        } else {
            const auto curve = mdl::CurveAt(key, channels.first).Read();
            for (std::size_t c = 0; c < std::size(clipboard.x1); ++c)
                mdl::CurveAt(clipboard, c).Set(curve);
        }
    };
    VisitSelection(app, ChannelSelection(app.MainWindow()), copy, KeyScope::FirstSelected);
    SetFocus(app.MainWindow());
}

void ApplyInterpolationCurve(MMDApp& app, CurveSource source) {
    const int selected = ChannelSelection(app.MainWindow());
    if (selected < 0)
        return;
    app.SceneModified() = 1;
    if (!app.CameraMode() && app.SelectedModel())
        SnapshotSelectedKeysForUndo(app.SelectedModel(), app.CurrentFrame());
    VisitSelection(app, selected, [&](auto& key, Channels channels) {
        for (int c = channels.first; c < channels.end; ++c) {
            const auto curve = source == CurveSource::Linear
                                   ? kLinearCurve
                                   : mdl::CurveAt(app.state.curveClipboard, c).Read();
            mdl::CurveAt(key, c).Set(curve);
        }
    });
    SelectionReeval(&app);
    SetFocus(app.MainWindow());
}

} // namespace mikudancestudio
