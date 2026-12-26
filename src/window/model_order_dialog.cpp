// Model calculation/draw-order dialogs and their private workspace helpers.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <string>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/model_order.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "dialog_scaffold.hpp"

namespace mikudancestudio {
namespace {

std::string RowText(HWND control, int row, UINT lengthMessage, UINT textMessage) {
    const auto length = SendMessageA(control, lengthMessage, row, 0);
    if (length < 0)
        return {};
    std::string text(static_cast<std::size_t>(length) + 1, '\0');
    SendMessageA(control, textMessage, row, reinterpret_cast<LPARAM>(text.data()));
    text.resize(length);
    return text;
}

void FillOrderList(MMDApp& app, HWND list, ModelOrder order) {
    const auto add = [list](int slot, const char* name) {
        const auto row = SendMessageA(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        if (row >= 0)
            SendMessageA(list, LB_SETITEMDATA, row, slot);
    };
    if (order == ModelOrder::Calculation) {
        ForEachOrderedModel(app, order, [&](int slot, const mdl::ModelRecord& model) {
            add(slot, app.EnglishUI() ? model.nameEn : model.name);
        });
        return;
    }

    const HWND combo = GetDlgItem(app.MainWindow(), panel::kMainComboModel);
    const int count = static_cast<int>(SendMessageA(combo, CB_GETCOUNT, 0, 0));
    for (int i = 1; i < count; ++i) {
        const int slot = FindOrderedModel(app, order, i);
        if (slot >= 0)
            add(slot, RowText(combo, i, CB_GETLBTEXTLEN, CB_GETLBTEXT).c_str());
    }
}

void MoveModel(HWND list, int direction) {
    const int row = static_cast<int>(SendMessageA(list, LB_GETCURSEL, 0, 0));
    const int next = row + direction;
    if (row < 0 || next < 0 || next >= SendMessageA(list, LB_GETCOUNT, 0, 0))
        return;
    const auto slot = SendMessageA(list, LB_GETITEMDATA, row, 0);
    const auto text = RowText(list, row, LB_GETTEXTLEN, LB_GETTEXT);
    SendMessageA(list, LB_DELETESTRING, row, 0);
    SendMessageA(list, LB_INSERTSTRING, next, reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageA(list, LB_SETCURSEL, next, 0);
    SendMessageA(list, LB_SETITEMDATA, next, slot);
}

void RebuildModelCombos(MMDApp& app, HWND list, int count) {
    const HWND models = GetDlgItem(app.MainWindow(), panel::kMainComboModel);
    const HWND ground = GetDlgItem(app.MainWindow(), panel::kMainComboGround);
    const HWND normal = GetDlgItem(app.MainWindow(), panel::kMainComboNormal);
    for (auto combo : {models, ground, normal})
        SendMessageA(combo, CB_RESETCONTENT, 0, 0);

    const auto insert = [&](HWND combo, const char* english, const wchar_t* japanese) {
        if (app.EnglishUI())
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(english));
        else
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(japanese));
    };
    insert(models, "camera/light/accessory", L"ｶﾒﾗ･照明･ｱｸｾｻﾘ");
    insert(ground, "ground", L"地面");
    insert(normal, "non", L"なし");
    for (int row = 0; row < count; ++row) {
        const auto name = RowText(list, row, LB_GETTEXTLEN, LB_GETTEXT);
        for (auto combo : {models, ground, normal})
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    SendMessageA(models, CB_SETCURSEL, 0, 0);
}

void ApplyOrder(MMDApp& app, HWND list, ModelOrder order) {
    const int count = static_cast<int>(SendMessageA(list, LB_GETCOUNT, 0, 0));
    if (order == ModelOrder::Draw)
        RebuildModelCombos(app, list, count);
    for (int row = 0; row < count; ++row) {
        const auto slot = SendMessageA(list, LB_GETITEMDATA, row, 0);
        if (slot < 0 || slot >= kModelSlotCount)
            continue;
        auto* model = app.ModelSlot(static_cast<int>(slot));
        if (!model)
            continue;
        if (order == ModelOrder::Draw)
            model->comboSelIndex = static_cast<unsigned char>(row + 1);
        else
            model->comboSelIndex2 = static_cast<unsigned char>(row);
    }
    if (order == ModelOrder::Draw)
        ApplyModelComboSelection(&app);
}

INT_PTR OrderDialog(HWND dialog, UINT message, WPARAM command, ModelOrder order) {
    if (message != WM_INITDIALOG && message != WM_COMMAND)
        return FALSE;
    auto& app = *g_Block;
    const HWND list = GetDlgItem(dialog, panel::kOrderListBox);
    if (message == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(&app, dialog);
        FillOrderList(app, list, order);
        return FALSE;
    }
    switch (LOWORD(command)) {
    case panel::kOrderUpButton:
        MoveModel(list, -1);
        break;
    case panel::kOrderDownButton:
        MoveModel(list, 1);
        break;
    case panel::kDialogOkButton:
        ApplyOrder(app, list, order);
        EndDialog(dialog, IDOK);
        break;
    case IDCANCEL:
        EndDialog(dialog, IDCANCEL);
        break;
    }
    return FALSE;
}

} // namespace

INT_PTR CALLBACK ModelCalculateOrderDlgProc(HWND dialog, UINT message, WPARAM command, LPARAM) {
    return OrderDialog(dialog, message, command, ModelOrder::Calculation);
}

INT_PTR CALLBACK ModelDisplayOrderDlgProc(HWND dialog, UINT message, WPARAM command, LPARAM) {
    return OrderDialog(dialog, message, command, ModelOrder::Draw);
}

} // namespace mikudancestudio
