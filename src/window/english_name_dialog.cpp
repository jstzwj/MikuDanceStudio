#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstring>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "enhanced_model_messages.hpp"

namespace mikudancestudio {
namespace {

enum class NameList {
    Bone,
    Morph,
    Group
};

struct NameControls {
    NameList list;
    int combo;
    int edit;
    int previous;
    int next;
};

constexpr NameControls kLists[] = {
    {NameList::Bone, panel::kBoneNameCombo, panel::kBoneNameEnEdit, panel::kBonePrevButton,
     panel::kBoneNextButton},
    {NameList::Morph, panel::kMorphNameCombo, panel::kMorphNameEnEdit, panel::kMorphPrevButton,
     panel::kMorphNextButton},
    {NameList::Group, panel::kGroupNameCombo, panel::kGroupNameEnEdit, panel::kGroupPrevButton,
     panel::kGroupNextButton},
};

int& Cursor(MMDApp& app, NameList list) {
    return app.EnglishNameComboCursor(static_cast<int>(list));
}

int FirstGroup(const mdl::ModelRecord& model) {
    return model.facialFrameCount ? 3 : 2;
}

char* CurrentName(MMDApp& app, NameList list) {
    const int selected = Cursor(app, list);
    if (selected < 0)
        return nullptr;
    auto& model = *app.SelectedModel();
    const auto index = static_cast<std::uint32_t>(selected);
    switch (list) {
    case NameList::Bone:
        return index < model.boneCount ? model.boneTable[index].nameEn : nullptr;
    case NameList::Morph:
        return model.facialFrameCount && index + 1 < model.morphCount
                   ? model.morphs[index + 1].nameEn
                   : nullptr;
    case NameList::Group: {
        const auto group = FirstGroup(model) + index;
        return group < model.groupCount ? model.displayGroups[group].nameEn : nullptr;
    }
    }
    return nullptr;
}

template <class Record>
void UpdateLabels(mdl::FrameGroup* frames, std::uint32_t count, const Record* records,
                  std::uint32_t size) {
    for (std::uint32_t i = 0; i < count; ++i) {
        auto& frame = frames[i];
        if (frame.targetIndex < size)
            strcpy_s(frame.nameEn, records[frame.targetIndex].nameEn);
    }
}

void ReadName(HWND edit, char* destination, std::size_t capacity) {
    char text[256]{};
    GetWindowTextA(edit, text, sizeof text);
    text[capacity - 1] = '\0';
    strcpy_s(destination, capacity, text);
}

void CommitName(MMDApp& app, HWND dialog, const NameControls& controls) {
    auto* name = CurrentName(app, controls.list);
    if (!name)
        return;
    auto& model = *app.SelectedModel();
    ReadName(GetDlgItem(dialog, controls.edit), name,
             controls.list == NameList::Group ? sizeof(mdl::DisplayGroup::nameEn)
                                              : sizeof(mdl::BoneRecord::nameEn));
    if (controls.list == NameList::Bone) {
        UpdateLabels(model.displayBones, model.displayBoneCount, model.boneTable, model.boneCount);
    } else if (controls.list == NameList::Morph) {
        RebuildTimelineTrackPanel(&app);
        UpdateLabels(model.displayFrames, model.facialFrameCount, model.morphs, model.morphCount);
        PostLoadInit(&model);
    }
}

void CommitModelName(MMDApp& app, HWND dialog) {
    // The PMD name field is shorter than the runtime model name buffer.
    ReadName(GetDlgItem(dialog, panel::kModelNameEnEdit), app.SelectedModel()->nameEn, 20);
    if (!app.EnglishUI())
        return;

    struct ModelList {
        int id;
        const char* first;
        int selection = 0;
    };
    ModelList lists[] = {{panel::kMainComboModel, "camera/light/accessory"},
                         {panel::kMainComboGround, "ground"},
                         {panel::kMainComboNormal, "normal"}};
    const auto main = app.MainWindow();
    for (auto& list : lists)
        list.selection = static_cast<int>(SendDlgItemMessageA(main, list.id, CB_GETCURSEL, 0, 0));
    for (const auto& list : lists)
        SendDlgItemMessageA(main, list.id, CB_RESETCONTENT, 0, 0);
    for (const auto& list : lists)
        SendDlgItemMessageA(main, list.id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(list.first));

    const char* names[kModelSlotCount]{};
    for (int i = 0; i < kModelSlotCount; ++i) {
        const auto* model = app.ModelSlot(i);
        if (model && model->comboSelIndex < kModelSlotCount && !names[model->comboSelIndex])
            names[model->comboSelIndex] = model->nameEn;
    }
    for (int i = 1; i < kModelSlotCount; ++i)
        if (names[i])
            for (const auto& list : lists)
                SendDlgItemMessageA(main, list.id, CB_ADDSTRING, 0,
                                    reinterpret_cast<LPARAM>(names[i]));
    for (const auto& list : lists)
        SendDlgItemMessageA(main, list.id, CB_SETCURSEL, list.selection, 0);
}

void SelectBone(mdl::ModelRecord& model, int index) {
    std::fill_n(model.boneSelection, model.boneCount, 0);
    const auto type = model.boneTable[index].type;
    if (type == mdl::BoneType::Effector || type == mdl::BoneType::InertTip ||
        type == mdl::BoneType::CoRotate) {
        model.selectedBone = -1;
        return;
    }
    model.boneSelection[index] = 1;
    model.selectedBone = index;
}

void ChangeSelection(MMDApp& app, HWND dialog, const NameControls& controls, int step) {
    const HWND combo = GetDlgItem(dialog, controls.combo);
    const auto count = static_cast<int>(SendMessageA(combo, CB_GETCOUNT, 0, 0));
    if (count <= 0 || (controls.list == NameList::Morph && !app.SelectedModel()->facialFrameCount))
        return;
    auto& cursor = Cursor(app, controls.list);
    if (step)
        SendMessageA(combo, CB_SETCURSEL, (cursor + count + step) % count, 0);

    CommitName(app, dialog, controls);
    const auto selected = SendMessageA(combo, CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR)
        return;
    cursor = static_cast<int>(selected);
    auto* text = CurrentName(app, controls.list);
    if (!text)
        return;
    if (controls.list == NameList::Bone)
        SelectBone(*app.SelectedModel(), cursor);
    RebuildTimelineTrackPanel(&app);
    const auto edit = GetDlgItem(dialog, controls.edit);
    SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
    SetFocus(edit);
}

LRESULT CALLBACK NameEditProc(HWND edit, UINT msg, WPARAM key, LPARAM data) {
    auto& app = *g_Block;
    if (msg == WM_KEYDOWN && key == VK_RETURN) {
        app.MessageSeen() = 1;
        const HWND dialog = app.EnglishNameDialog();
        if (edit == GetDlgItem(dialog, panel::kModelNameEnEdit)) {
            CommitModelName(app, dialog);
            return 0;
        }
        for (const auto& controls : kLists) {
            if (edit != GetDlgItem(dialog, controls.edit))
                continue;
            CommitName(app, dialog, controls);
            if (controls.list == NameList::Bone)
                RebuildTimelineTrackPanel(&app);
            return 0;
        }
    }
    return CallWindowProcA(app.EnglishNameEditProc(), edit, msg, key, data);
}

void InitNames(MMDApp& app, HWND dialog) {
    auto& model = *app.SelectedModel();
    const HWND name = GetDlgItem(dialog, panel::kModelNameEnEdit);
    app.EnglishNameEditProc() = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(name, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(NameEditProc)));
    for (const auto& controls : kLists)
        SetWindowLongPtrA(GetDlgItem(dialog, controls.edit), GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(NameEditProc));
    SendMessageA(name, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(model.nameEn));

    char comment[2 * sizeof model.commentEn + 1]{};
    auto* next = comment;
    for (std::size_t i = 0; i < sizeof model.commentEn && model.commentEn[i]; ++i) {
        const char c = model.commentEn[i];
        if (c == '\r' || c == '\n') {
            *next++ = '\r';
            *next++ = '\n';
            if (c == '\r' && i + 1 < sizeof model.commentEn && model.commentEn[i + 1])
                ++i;
        } else {
            *next++ = c;
        }
    }
    SendDlgItemMessageA(dialog, panel::kModelCommentEnEdit, EM_REPLACESEL, 0,
                        reinterpret_cast<LPARAM>(comment));

    for (const auto& controls : kLists) {
        const HWND combo = GetDlgItem(dialog, controls.combo);
        SendMessageA(combo, CB_RESETCONTENT, 0, 0);
        auto fill = [&](const auto* records, std::uint32_t first, std::uint32_t count) {
            for (std::uint32_t i = first; i < count; ++i)
                SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(records[i].nameEn));
        };
        switch (controls.list) {
        case NameList::Bone:
            fill(model.boneTable, 0, model.boneCount);
            break;
        case NameList::Morph:
            fill(model.morphs, 1, model.morphCount);
            break;
        case NameList::Group:
            fill(model.displayGroups, FirstGroup(model), model.groupCount);
            break;
        }
        Cursor(app, controls.list) = 0;
        SendMessageA(combo, CB_SETCURSEL, 0, 0);
        if (const auto* text = CurrentName(app, controls.list))
            SendDlgItemMessageA(dialog, controls.edit, EM_REPLACESEL, 0,
                                reinterpret_cast<LPARAM>(text));
    }

    EnableWindow(GetDlgItem(app.MainWindow(), panel::kMainComboModel), FALSE);
    for (int id : {panel::kBoxSelectRadio, panel::kBoneMoveRadio, panel::kBoneRotateRadio})
        CheckDlgButton(app.MainWindow(), id, BST_UNCHECKED);
    CheckDlgButton(app.MainWindow(), panel::kBoneSelectRadio, BST_CHECKED);
    app.EditMode() = ViewportEditMode::Bone;
    if (model.boneCount) {
        std::fill_n(model.boneSelection, model.boneCount, 0);
        model.boneSelection[0] = 1;
        model.selectedBone = 0;
    }
    RebuildTimelineTrackPanel(&app);
}

void ApplyNames(MMDApp& app, HWND dialog) {
    auto& model = *app.SelectedModel();
    char text[sizeof model.commentEn]{};
    GetDlgItemTextA(dialog, panel::kModelCommentEnEdit, text, sizeof text);
    auto* end = std::remove_copy(text, text + std::strlen(text), model.commentEn, '\r');
    *end = '\0';
    CommitModelName(app, dialog);
    for (const auto& controls : kLists)
        CommitName(app, dialog, controls);
    UpdateLabels(model.displayFrames, model.facialFrameCount, model.morphs, model.morphCount);
    UpdateLabels(model.displayBones, model.displayBoneCount, model.boneTable, model.boneCount);
    RebuildTimelineTrackPanel(&app);
    PostLoadInit(&model);
    InvalidateSelectionReadouts(&app);
}
} // namespace

INT_PTR CALLBACK EnglishNameDlgProc(HWND dialog, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto& app = *g_Block;
    if (msg == WM_INITDIALOG) {
        InitNames(app, dialog);
        return FALSE;
    }
    if (msg != WM_COMMAND)
        return FALSE;
    app.MessageSeen() = 1;
    const int id = LOWORD(wParam);
    if (id == IDOK || id == IDCANCEL) {
        // Both exits finish pending edits. Only OK requests an enhanced model save.
        ApplyNames(app, dialog);
        DestroyWindow(dialog);
        app.EnglishNameDialog() = nullptr;
        EnableWindow(GetDlgItem(app.MainWindow(), panel::kMainComboModel), TRUE);
        if (id == IDOK) {
            if (app.EnglishUI())
                MessageBoxA(
                    app.MainWindow(),
                    "Please preserve the edit result as a new model by 'save enhanced model'.",
                    "enhance model", MB_OK);
            else
                MessageBoxA(app.MainWindow(), kMsgEnhanceModelJp, kCaptionEnhanceModelJp, MB_OK);
            app.EnhancedModelDirty() = 1;
        }
        return TRUE;
    }
    for (const auto& controls : kLists) {
        if (id == controls.previous || id == controls.next)
            ChangeSelection(app, dialog, controls, id == controls.previous ? -1 : 1);
        else if (HIWORD(wParam) == CBN_SELCHANGE &&
                 reinterpret_cast<HWND>(lParam) == GetDlgItem(dialog, controls.combo))
            ChangeSelection(app, dialog, controls, 0);
    }
    return FALSE;
}

} // namespace mikudancestudio
