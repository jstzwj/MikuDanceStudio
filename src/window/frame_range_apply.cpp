#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <type_traits>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/selected_keys.hpp"
#include "model_frame_records.hpp"

namespace mikudancestudio {
namespace {
using editor::ClipboardBuffer;

#ifdef MIKUDANCESTUDIO_DIAG
void TraceRange(const char* stage, int value = -1) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\frame_range_trace.log", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    if (value >= 0)
        std::fprintf(stream, "%s=%d\n", stage, value);
    else
        std::fprintf(stream, "%s\n", stage);
    std::fclose(stream);
}
#else
inline void TraceRange(const char*, int = -1) {
}
#endif

struct FrameRange {
    std::uint32_t start;
    std::uint32_t end;
    float scale;

    std::uint32_t RelativeFrame(std::uint32_t frame) const {
        // Keys after the interval move by the change in its length.
        const auto anchor = std::min(frame, end);
        const auto distance = static_cast<std::int32_t>(anchor - start);
        const float scaled = static_cast<float>(distance) * scale;
        // Integer conversion on overflow produces INT_MIN on both Windows targets.
        constexpr auto minFrame = std::numeric_limits<std::int32_t>::min();
        const auto offset =
            scaled >= static_cast<float>(minFrame) && scaled < -static_cast<float>(minFrame)
                ? static_cast<std::int32_t>(scaled)
                : minFrame;
        return static_cast<std::uint32_t>(offset) + (frame - anchor);
    }
};

void Reinsert(MMDApp& app, mdl::ModelRecord& model, ClipboardBuffer<mdl::BoneClipboardRecord>& keys,
              int start) {
    BeginRangeScaleBoneUndo(&model, app.CurrentFrame(), static_cast<int>(keys.size()));
    ResetBoneKeyCursor(&model);
    for (std::uint32_t i = 0; i < keys.size(); ++i) {
        if (!RegisterBoneKey(&model, keys[i], start, 0))
            break;
    }
}

void Reinsert(MMDApp&, mdl::ModelRecord& model, ClipboardBuffer<mdl::MorphClipboardRecord>& keys,
              int start) {
    ResetMorphKeyCursor(&model);
    for (std::uint32_t i = 0; i < keys.size(); ++i) {
        if (!RegisterMorphKeyFromRecord(&model, keys[i], start))
            break;
    }
}

void Reinsert(MMDApp&, mdl::ModelRecord& model, ClipboardBuffer<mdl::DisplayClipboardRecord>& keys,
              int start) {
    ResetDisplayKeyCursor(&model);
    for (std::uint32_t i = 0; i < keys.size(); ++i) {
        if (!editor::RegisterFrame(model, keys[i], start))
            break;
    }
}

template <class Record, class Key>
void ScaleTrack(MMDApp& app, mdl::ModelRecord& model, Key* keys, std::size_t capacity,
                std::uint32_t roots, const FrameRange& range) {
    mdl::KeySlots slots;
    for (std::uint32_t i = 0; i < capacity; ++i) {
        auto& key = keys[i];
        key.allocated = (i < roots || key.frame != 0) && key.frame >= range.start;
        if (key.allocated)
            slots.push_back(i);
    }
    if (slots.empty())
        return;

    // Delete only this family. A subsequent pass must see the original keys of the others.
    if constexpr (!std::is_same_v<Key, mdl::BoneKey>)
        mdl::ClearModelKeyMarks(model.boneKeys, mdl::kBoneKeyCapacity);
    if constexpr (!std::is_same_v<Key, mdl::MorphKey>)
        mdl::ClearModelKeyMarks(model.morphKeys, mdl::kMorphKeyCapacity);
    if constexpr (!std::is_same_v<Key, mdl::DisplayKey>)
        mdl::ClearModelKeyMarks(model.displayKeys, mdl::kDisplayKeyCapacity);

    ClipboardBuffer<Record> copies(slots.size());
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto slot = slots[i];
        if (!editor::CopyFrame(copies[i], model, slot, range.RelativeFrame(keys[slot].frame)))
            return;
    }

    DeleteMarkedKeyframes(&app);
    Reinsert(app, model, copies, static_cast<int>(range.start));
}
} // namespace

void ApplyFrameRangeScale(HWND hDlg) {
    TraceRange("entered");
    MMDApp* const app = g_Block;
    if (app == nullptr)
        return;
    mdl::ModelRecord* const model = app->SelectedModel();
    if (model == nullptr)
        return;

    char text[8]{};
    GetWindowTextA(GetDlgItem(hDlg, panel::kScaleFromEdit), text, 8);
    const std::int32_t startSigned = std::atol(text);
    GetWindowTextA(GetDlgItem(hDlg, panel::kScaleToEdit), text, 8);
    const std::int32_t endSigned = std::atol(text);
    TraceRange("start", startSigned);
    TraceRange("end", endSigned);
    if (endSigned <= startSigned)
        return;

    app->FrameRangeStartFrame() = startSigned;
    GetWindowTextA(GetDlgItem(hDlg, panel::kScaleRateEdit), text, 8);
    const float scale = static_cast<float>(std::atof(text));
    if (!(scale >= 0.00001f) || scale == 1.0f)
        return;

    const FrameRange range{static_cast<std::uint32_t>(startSigned),
                           static_cast<std::uint32_t>(endSigned), scale};
    TraceRange("begin");
    if (IsDlgButtonChecked(hDlg, panel::kScaleBoneCheckbox) == BST_CHECKED)
        ScaleTrack<mdl::BoneClipboardRecord>(*app, *model, model->boneKeys, mdl::kBoneKeyCapacity,
                                             model->boneCount, range);
    if (IsDlgButtonChecked(hDlg, panel::kScaleMorphCheckbox) == BST_CHECKED)
        ScaleTrack<mdl::MorphClipboardRecord>(*app, *model, model->morphKeys,
                                              mdl::kMorphKeyCapacity, model->morphCount, range);
    if (IsDlgButtonChecked(hDlg, panel::kScaleDispIkCheckbox) == BST_CHECKED)
        ScaleTrack<mdl::DisplayClipboardRecord>(*app, *model, model->displayKeys,
                                                mdl::kDisplayKeyCapacity, 0, range);
    TraceRange("families_done");

    const std::uint32_t modelMax = model->maxFrame;
    if (app->LastRegisteredFrame() < modelMax)
        app->LastRegisteredFrame() = modelMax;
    SeekModelFrame(*model, app->CurrentFrame(), app->PlaybackPhysicsMode());
    PanelPaint(app);
    SelectionReeval(app);
    app->SceneModified() = 1;
    TraceRange("done");
}

} // namespace mikudancestudio
