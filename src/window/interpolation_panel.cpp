#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "interpolation_panel.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/interpolation_curve.hpp"

namespace mikudancestudio {
namespace {

constexpr int kMax = kCurvePanelSize - 1;

int ChannelSelection(HWND window) {
    const HWND combo = GetDlgItem(window, panel::kInterpCurveCombo);
    return combo ? static_cast<int>(SendMessageA(combo, CB_GETCURSEL, 0, 0)) : CB_ERR;
}

struct Channels {
    int first, end;

    Channels(int selected, int count)
        : first(selected < count ? selected : 0), end(selected < count ? selected + 1 : count) {}

    bool All() const { return end - first > 1; }
};

// The clipboard takes the first marked key in storage order. Writes and
// repainting use the same order but visit the entire selection.
template <class Key, class Visit>
void VisitKeys(Key* keys, std::size_t count, std::uint8_t Key::* mark, Channels channels,
               Visit visit, bool firstOnly) {
    if (!keys)
        return;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(keys[i].*mark))
            continue;
        visit(keys[i], channels);
        if (firstOnly)
            break;
    }
}

template <class Visit>
void VisitSelection(MMDApp& app, int selected, Visit visit, bool firstOnly = false) {
    if (selected < 0)
        return;
    if (app.CameraMode()) {
        VisitKeys(app.CameraKeys(), mdl::kTimelineKeyCapacity, &mdl::CameraKey::selected,
                  {selected, 6}, visit, firstOnly);
    } else if (auto* model = app.SelectedModel()) {
        VisitKeys(model->boneKeys, mdl::kBoneKeyCapacity, &mdl::BoneKey::allocated, {selected, 4},
                  visit, firstOnly);
    }
}

template <class Key> InterpolationCurve PreviewWithoutChannel(const Key& key) {
    // Switching modes can remove the selected combo item. MMD then previews the byte
    // immediately before each interpolation row, all within the same key record.
    constexpr auto stride = sizeof(key.interpolation) / 4;
    const auto* bytes = reinterpret_cast<const unsigned char*>(&key);
    const auto* first = bytes + offsetof(Key, interpolation) - 1;
    return {{first[0], first[stride]}, {first[2 * stride], first[3 * stride]}};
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
    MoveToEx(dc, 0, 126, nullptr);
    for (int step = 1; step < 100; ++step) {
        const float t = step / 100.0f;
        const int x = SampleAxis(Coordinate(curve.first.x), Coordinate(curve.second.x), t);
        const int y = SampleAxis(Coordinate(curve.first.y), Coordinate(curve.second.y), t);
        LineTo(dc, x, 126 - y);
    }
    SelectObject(dc, previous);
    DeleteObject(pen);
}

void DrawHandles(MMDApp& app, InterpolationCurve curve) {
    HDC dc = app.CurveDC();
    const POINT points[] = {{Coordinate(curve.first.x), kMax - Coordinate(curve.first.y)},
                            {Coordinate(curve.second.x), kMax - Coordinate(curve.second.y)}};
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
    MoveToEx(dc, 0, kMax, nullptr);
    LineTo(dc, points[0].x, points[0].y);
    MoveToEx(dc, kMax, 0, nullptr);
    LineTo(dc, points[1].x, points[1].y);
    SelectObject(dc, previous);
    DeleteObject(pen);
}

} // namespace

void SelectionReeval(MMDApp* app) {
    const HWND window = app->MainWindow();
    const HDC dc = app->CurveDC();
    ClearPanel(dc);
    app->state.curveHandlesVisible = 0;

    std::array<InterpolationCurve, 6> firstKey{};
    InterpolationCurve baseline{};
    bool found = false;
    const int selected = ChannelSelection(window);
    const bool noChannel = selected == CB_ERR;
    bool matchingChannels = true;
    VisitSelection(*app, noChannel ? 0 : selected, [&](auto& key, Channels channels) {
        for (int c = channels.first; c < channels.end; ++c) {
            const auto curve = noChannel ? PreviewWithoutChannel(key) : mdl::CurveAt(key, c).Read();
            if (!found)
                firstKey[c] = curve;
            else if (curve != firstKey[c])
                matchingChannels = false;

            if (!found && c == channels.first) {
                baseline = curve;
                DrawCurve(dc, curve);
                app->state.curveHandlesVisible = 1;
            } else if (curve != baseline) {
                DrawCurve(dc, curve);
                app->state.curveHandlesVisible = 0;
            }
        }
        found = true;
    });

    // Different channels can be copied together even when they cannot
    // be edited with a single pair of handles.
    if (app->state.curveHandlesVisible)
        DrawHandles(*app, baseline);
    EnableWindow(GetDlgItem(window, panel::kCurveCopyButton), matchingChannels);
    EnableWindow(GetDlgItem(window, panel::kCurveLinearButton), found);
    EnableWindow(GetDlgItem(window, panel::kCurvePasteButton),
                 found && app->state.curveClipboard.HasCurve());
    InvalidatePanel(window);
}

void BeginInterpolationDrag(MMDApp& app, int x, int y, int bottom) {
    if (!(app.state.curveHandlesVisible & 1) || app.PlaybackActive())
        return;
    const auto panel = CurvePanelRect(bottom);
    const int left = x - panel.left;
    const int top = y - panel.top;
    for (int i = 0; i < 2; ++i) {
        const auto handle = app.state.curveHandles[i];
        if (std::abs(left - Coordinate(handle.x)) >= 5 || std::abs(top - Coordinate(handle.y)) >= 5)
            continue;
        if (auto* model = app.SelectedModel())
            SnapshotSelectedKeysForUndo(model, app.CurrentFrame());
        app.DraggedInterpolationPoint() =
            i == 0 ? InterpolationControlPoint::First : InterpolationControlPoint::Second;
        return;
    }
}

void DragInterpolationControlPoint(MMDApp* app) {
    const auto handle = app->DraggedInterpolationPoint();
    if (handle == InterpolationControlPoint::None)
        return;
    const HWND window = app->MainWindow();
    RECT client{};
    GetClientRect(window, &client);
    const auto clamp = [](int value) {
        return static_cast<std::uint8_t>(std::clamp(value, 0, kMax));
    };
    const auto panel = CurvePanelRect(client.bottom);
    const CurvePoint point{clamp(app->MouseX() - panel.left),
                           clamp(panel.bottom - 1 - app->MouseY())};
    InterpolationCurve preview{};
    bool found = false;
    VisitSelection(*app, ChannelSelection(window), [&](auto& key, Channels channels) {
        for (int c = channels.first; c < channels.end; ++c) {
            auto curve = mdl::CurveAt(key, c);
            if (handle == InterpolationControlPoint::First)
                curve.SetFirst(point);
            else
                curve.SetSecond(point);
        }
        preview = mdl::CurveAt(key, channels.first).Read();
        found = true;
    });
    if (found) {
        ClearPanel(app->CurveDC());
        DrawCurve(app->CurveDC(), preview);
        DrawHandles(*app, preview);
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
    VisitSelection(app, ChannelSelection(app.MainWindow()), copy, true);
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
