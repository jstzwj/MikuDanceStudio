#include "mme_resources.h"
#include "mme_dlg.h"

#include <commdlg.h>
#include <wrl/client.h>
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "effect_engine.h"
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "ini_file.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_ui.h"
#include "mme_util.h"
#include "model_data.h"
#include "sas_exec.h"
#include "sas_interpreter.h"

#include "mmhack_api.h"
#include "MMDExport.h"

namespace mme {

namespace {

const int kDlgListView = 1003;
const int kDlgTab = 1002;
const int kDlgTabCaption = 1004;
const int kBtnSetFile = 1007;
const int kBtnRemove = 1008;
const int kBtnHideShow = 1011;
const int kBtnGroup = 1006;
const int kBtnApply = 1005;

const int kColObject = 0;
const int kColEffect = 1;

enum class EffectStyle {
    Normal,
    Missing,
    Scene,
    ReadOnly
};

// The default row has no model. A whole object has subset -1.
struct RowRef {
    ModelData* model = nullptr;
    int subset = -1;
    EffectStyle style = EffectStyle::Normal;
};

struct OffscreenTab {
    unsigned id;
    std::string name;

    bool operator==(const OffscreenTab& other) const {
        return id == other.id && name == other.name;
    }
};

ThreadHook g_getMessageHook;
RECT g_savedWindowRect{};
bool g_hasSavedWindowRect = false;

enum MappingCommand {
    ToggleMaterials = 40006,
    SetEffect = 40007,
    ResetEffect = 40008,
    LoadScene = 40009,
    SaveScene = 40010,
    CloseMapping = 40011,
    RemoveEffect = 40012,
    ToggleVisibility = 40013,
    Disassemble = 40014,
    LoadPreset = 40016,
    SavePreset = 40017,
    SkipValidation = 40028
};

enum AnchorMode {
    kAnchorGrowBoth = 0,
    kAnchorGrowRight,
    kAnchorStickBottom,
    kAnchorStickBottomRight
};
struct AnchorEntry {
    int id;
    AnchorMode mode;
};
const AnchorEntry kAnchors[] = {
    {kDlgTabCaption, kAnchorGrowRight}, {kDlgListView, kAnchorGrowBoth},
    {kDlgTab, kAnchorGrowBoth},         {kBtnSetFile, kAnchorStickBottom},
    {kBtnRemove, kAnchorStickBottom},   {kBtnHideShow, kAnchorStickBottom},
    {kBtnGroup, kAnchorStickBottom},    {1, kAnchorStickBottomRight},
    {2, kAnchorStickBottomRight},       {kBtnApply, kAnchorStickBottomRight},
};
struct AssignmentDialog {
    HWND window = nullptr;
    std::shared_ptr<MmeAssignmentSnapshot> applied;
    std::vector<RowRef> rows;
    std::vector<OffscreenTab> tabs;
    std::vector<ModelData*> order;
    std::set<ModelData*> expanded;
    bool checkboxClick = false;
    bool rebuilding = false;
    bool resizing = false;
    double columnWidths[2]{};
    RECT anchors[std::size(kAnchors)]{};
};

AssignmentDialog editor;

HWND DlgList() {
    return GetDlgItem(editor.window, kDlgListView);
}

LONG_PTR SelectedTurn();

std::vector<OffscreenTab> DlgCollectOffscreenTabs() {
    std::vector<OffscreenTab> tabs;
    const auto* ctx = MmeGetContext();
    if (!ctx || ctx->renderPassList.empty())
        return tabs;

    for (const auto& pass : ctx->renderPassList) {
        if (pass.offscreen)
            tabs.push_back({pass.turnId, pass.offscreen->name});
    }
    return tabs;
}

std::optional<MmeAssignmentTarget> DlgCurrentTarget() {
    const auto turn = static_cast<unsigned>(SelectedTurn());
    if (!turn)
        return MmeAssignmentTarget{};
    const auto* ctx = MmeGetContext();
    if (ctx) {
        for (const auto& pass : ctx->renderPassList)
            if (pass.turnId == turn && pass.offscreen)
                return MmeAssignmentTarget{pass.carrier, pass.offscreen};
    }
    return std::nullopt;
}

bool DlgSyncTabs() {
    HWND tab = GetDlgItem(editor.window, kDlgTab);
    if (!tab)
        return false;
    auto tabs = DlgCollectOffscreenTabs();
    if (tabs == editor.tabs)
        return false;

    const auto wanted = SelectedTurn();
    for (int i = TabCtrl_GetItemCount(tab) - 1; i > 0; --i)
        TabCtrl_DeleteItem(tab, i);

    editor.tabs = std::move(tabs);
    int restore = 0;
    int index = 1;
    for (const auto& target : editor.tabs) {
        TCITEMA item = {};
        item.mask = TCIF_TEXT | TCIF_PARAM;
        item.pszText = const_cast<LPSTR>(target.name.c_str());
        item.lParam = target.id;
        SendMessageA(tab, TCM_INSERTITEMA, index, reinterpret_cast<LPARAM>(&item));
        if (item.lParam == wanted)
            restore = index;
        ++index;
    }
    TabCtrl_SetCurSel(tab, restore);
    return true;
}

std::string DlgDefaultRowText(const MmeAssignmentTarget& target) {
    if (!target.resource) {
        const auto& path = MmeEmmDefaultEffect();
        return path.empty() ? "(none)" : path;
    }
    std::string text;
    for (const auto& rule : target.resource->defaultEffectMap)
        text += rule.first + "=" + rule.second + "; ";
    return text.empty() ? "*=none;" : text;
}

void DlgInsertColumn(HWND list, int index, const char* title, int width) {
    LVCOLUMNA column{};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<LPSTR>(title);
    column.cx = width;
    column.iSubItem = index;
    SendMessageA(list, LVM_INSERTCOLUMNA, (WPARAM)index, (LPARAM)&column);
}

void SetEffectText(HWND list, int index, const char* text) {
    LVITEMA item{};
    item.iSubItem = kColEffect;
    item.pszText = const_cast<char*>(text);
    SendMessageA(list, LVM_SETITEMTEXTA, index, reinterpret_cast<LPARAM>(&item));
}

void DlgSetRowCheck(HWND list, int index, int stateImage) {
    const UINT state = INDEXTOSTATEIMAGEMASK(stateImage);
    if (ListView_GetItemState(list, index, LVIS_STATEIMAGEMASK) != state)
        ListView_SetItemState(list, index, state, LVIS_STATEIMAGEMASK);
}

LONG_PTR SelectedTurn() {
    HWND tab = GetDlgItem(editor.window, kDlgTab);
    if (tab == nullptr) {
        return 0;
    }
    LRESULT cursel = SendMessageA(tab, TCM_GETCURSEL, 0, 0);
    TCITEMA item{};
    item.mask = TCIF_PARAM;
    if (SendMessageA(tab, TCM_GETITEMA, (WPARAM)cursel, (LPARAM)&item) == 0) {
        return 0;
    }
    return item.lParam;
}

enum class Selection {
    All,
    Editable,
    Objects
};

std::vector<RowRef> SelectedRows(Selection filter = Selection::All) {
    std::vector<RowRef> rows;
    const auto list = DlgList();
    if (!list)
        return rows;
    for (int index = ListView_GetNextItem(list, -1, LVNI_SELECTED); index >= 0;
         index = ListView_GetNextItem(list, index, LVNI_SELECTED)) {
        if (static_cast<size_t>(index) >= editor.rows.size())
            continue;
        const auto& row = editor.rows[index];
        if (!row.model) {
            if (filter == Selection::Objects || SelectedTurn())
                continue;
        } else if (filter != Selection::All && row.model->renderClass() != kSasOrderStandard) {
            continue;
        } else if (filter == Selection::Objects && row.subset >= 0) {
            continue;
        }
        rows.push_back(row);
    }
    return rows;
}

bool MaterialsExpanded(const std::vector<RowRef>& rows) {
    bool found = false;
    for (const auto& row : rows) {
        if (!row.model || row.model->renderClass() != kSasOrderStandard)
            continue;
        if (!editor.expanded.count(row.model))
            return false;
        found = true;
    }
    return found;
}

ID3DXEffect* RowEffect(const RowRef& row, unsigned turn) {
    const auto* ctx = MmeGetContext();
    if (!ctx || !row.model)
        return nullptr;
    auto* binding = ctx->effects.find({turn, row.model, row.subset}, true);
    return binding ? binding->effect : nullptr;
}

ID3DXEffect* SelectedEffect(const std::vector<RowRef>& rows) {
    return rows.empty() ? nullptr : RowEffect(rows.front(), static_cast<unsigned>(SelectedTurn()));
}

void DlgRebuildList(bool preserveSelection = false);
void DlgRefreshTexts();
void DlgSyncSelectionState();

void RepaintScene() {
    if (g_mainWindow) {
        const RECT rect{0, 0, 1, 1};
        InvalidateRect(g_mainWindow, &rect, FALSE);
    }
}

void DlgAfterEdit() {
    if (editor.window) {
        EnableWindow(GetDlgItem(editor.window, kBtnApply), TRUE);
        MmeDlgRefreshAssignments(true);
    }
    RepaintScene();
}

void DlgWriteEffectForSelection(const std::string& path) {
    const auto target = DlgCurrentTarget();
    const auto rows = SelectedRows(Selection::Editable);
    if (!target || rows.empty())
        return;
    for (const auto& row : rows)
        target->assign(row.model, row.subset, path);
    DlgAfterEdit();
}

bool AddRow(HWND list, RowRef row, const std::wstring& label) {
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = static_cast<int>(editor.rows.size());
    item.pszText = const_cast<wchar_t*>(label.c_str());
    item.lParam = item.iItem;
    if (SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item)) < 0)
        return false;
    editor.rows.push_back(row);
    return true;
}

void DlgAddObjectRow(HWND list, ModelData* model) {
    std::wstring display = model->displayFilename().empty() ? MmeAnsiToWide(model->filename())
                                                            : model->displayFilename();
    const auto slash = display.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        display.erase(0, slash + 1);
    if (!AddRow(list, {model}, display) || !editor.expanded.count(model))
        return;
    const auto english = MmeIsEnglishUiMode();
    for (int i = 0; i < model->materialCount(); ++i) {
        if (!AddRow(list, {model, i}, MmeDlgSubsetRowLabel(*model, i, english)))
            break;
    }
}

std::vector<ModelData*> DlgOrderedModels() {
    MmeContext* ctx = MmeGetContext();
    if (ctx == nullptr)
        return {};

    std::map<unsigned long long, int> drawOrders;
    for (int index = 0; index < ExpGetPmdNum(); ++index) {
        drawOrders[reinterpret_cast<unsigned long long>(ExpGetPmdID(index))] =
            ExpGetPmdOrder(index);
    }
    for (int index = 0; index < ExpGetAcsNum(); ++index) {
        const int order = ExpGetAcsOrder(index);
        drawOrders[reinterpret_cast<unsigned long long>(ExpGetAcsID(index))] =
            order < 0 ? -order : order;
    }

    std::vector<ModelData*> models;
    models.reserve(ctx->models().size());
    for (const auto& model : ctx->models())
        models.push_back(model.get());
    std::stable_sort(models.begin(), models.end(),
                     [&drawOrders](ModelData* left, ModelData* right) {
                         if (left->renderClass() != right->renderClass()) {
                             return left->renderClass() < right->renderClass();
                         }
                         const auto leftOrder = drawOrders.find(left->objectId());
                         const auto rightOrder = drawOrders.find(right->objectId());
                         if (leftOrder == drawOrders.end())
                             return false;
                         if (rightOrder == drawOrders.end())
                             return true;
                         return leftOrder->second < rightOrder->second;
                     });
    return models;
}

bool HasMaterialRows(ModelData* model) {
    if (!model->subsetEffects().empty() || !model->subsetShows().empty())
        return true;
    if (const auto* context = MmeGetContext())
        for (const auto& pass : context->renderPassList)
            if (pass.offscreen && pass.offscreen->hasMaterials(model->objectId()))
                return true;
    return false;
}

void DlgRebuildList(bool preserveSelection) {
    HWND list = DlgList();
    if (list == nullptr) {
        return;
    }
    const auto selected = preserveSelection ? SelectedRows() : std::vector<RowRef>{};
    editor.rebuilding = true;
    SendMessageA(list, WM_SETREDRAW, FALSE, 0);
    SendMessageA(list, LVM_DELETEALLITEMS, 0, 0);
    editor.rows.clear();

    AddRow(list, {}, L"(default)");
    editor.order = DlgOrderedModels();
    for (auto it = editor.expanded.begin(); it != editor.expanded.end();) {
        if (std::find(editor.order.begin(), editor.order.end(), *it) == editor.order.end())
            it = editor.expanded.erase(it);
        else
            ++it;
    }
    for (auto* model : editor.order) {
        if (HasMaterialRows(model))
            editor.expanded.insert(model);
        DlgAddObjectRow(list, model);
    }
    DlgRefreshTexts();
    for (size_t index = 0; index < editor.rows.size(); ++index) {
        const RowRef& row = editor.rows[index];
        if (std::find_if(selected.begin(), selected.end(), [&row](const RowRef& old) {
                return old.model == row.model && old.subset == row.subset;
            }) != selected.end()) {
            LVITEMA item = {};
            item.stateMask = LVIS_SELECTED;
            item.state = LVIS_SELECTED;
            SendMessageA(list, LVM_SETITEMSTATE, index, (LPARAM)&item);
        }
    }
    SendMessageA(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, FALSE);
    editor.rebuilding = false;
    if (preserveSelection)
        DlgSyncSelectionState();
}

void DlgRefreshTexts() {
    HWND list = DlgList();
    const auto target = DlgCurrentTarget();
    if (!list || !target)
        return;
    const bool rebuilding = editor.rebuilding;
    editor.rebuilding = true;
    SetDlgItemTextA(editor.window, kDlgTabCaption,
                    target->resource ? target->resource->description.c_str()
                                     : "Main Render Target");
    const auto turn = static_cast<unsigned>(SelectedTurn());
    for (int i = 0; i < static_cast<int>(editor.rows.size()); ++i) {
        auto& row = editor.rows[i];
        if (!row.model) {
            row.style = turn ? EffectStyle::ReadOnly : EffectStyle::Normal;
            SetEffectText(list, i, DlgDefaultRowText(*target).c_str());
            DlgSetRowCheck(list, i, 0);
            continue;
        }
        const bool shown = target->shown(row.model, row.subset);
        const auto& path = target->effectPath(row.model, row.subset);
        row.style = EffectStyle::Normal;
        if (!path.empty()) {
            if (row.model->renderClass() != kSasOrderStandard)
                row.style = EffectStyle::Scene;
            else if (!RowEffect(row, turn))
                row.style = EffectStyle::Missing;
        }
        SetEffectText(list, i, !shown ? "(hide)" : path.empty() ? "(none)" : path.c_str());
        DlgSetRowCheck(list, i, shown ? 2 : 1);
    }
    editor.rebuilding = rebuilding;
}

void DlgSyncSelectionState() {
    const auto rows = SelectedRows();
    bool editable = false;
    unsigned objects = 0;
    for (const auto& row : rows) {
        if (row.model && row.model->renderClass() != kSasOrderStandard)
            continue;
        editable = true;
        if (row.model && row.subset < 0)
            ++objects;
    }
    if (HMENU menu = GetMenu(editor.window)) {
        auto enable = [menu](MappingCommand id, bool enabled) {
            EnableMenuItem(menu, id, enabled ? MF_ENABLED : MF_DISABLED);
        };
        for (auto command : {ToggleMaterials, SetEffect, RemoveEffect, ResetEffect})
            enable(command, editable);
        enable(ToggleVisibility, !rows.empty());
        enable(LoadPreset, objects > 0);
        enable(SavePreset, objects == 1);
        enable(Disassemble, SelectedEffect(rows) != nullptr);
        CheckMenuItem(menu, ToggleMaterials, MaterialsExpanded(rows) ? MF_CHECKED : MF_UNCHECKED);
    }
    EnableWindow(GetDlgItem(editor.window, kBtnSetFile), editable);
    EnableWindow(GetDlgItem(editor.window, kBtnRemove), editable);
    EnableWindow(GetDlgItem(editor.window, kBtnHideShow), !rows.empty());
}

struct FilePicker {
    const char* english;
    const char* japanese;
    std::string directory;

    std::optional<std::string> pick(bool save, const std::string& current = {}) {
        if (directory.empty())
            directory = g_exeDir + "UserFile";
        char path[MAX_PATH]{};
        strncpy_s(path, current.c_str(), _TRUNCATE);
        OPENFILENAMEA request{};
        request.lStructSize = sizeof(request);
        request.hwndOwner = editor.window;
        request.lpstrFilter = MmeIsEnglishUiMode() ? english : japanese;
        request.lpstrFile = path;
        request.nMaxFile = MAX_PATH;
        request.lpstrInitialDir = current.empty() ? directory.c_str() : nullptr;
        if (save) {
            // The original also defaults to .emm for the EMD filter.
            request.lpstrDefExt = "emm";
            request.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
            if (!GetSaveFileNameA(&request))
                return {};
        } else {
            request.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (!GetOpenFileNameA(&request))
                return {};
        }
        directory.assign(path, request.nFileOffset);
        return path;
    }
};

FilePicker effects{
    "fx files(*.fx)\0*.fx\0All files(*.*)\0*.*\0",
    "fx\x83\x74\x83\x40\x83\x43\x83\x8b(*.fx)\0*.fx\0\x91\x53\x82\xc4\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b(*.*)\0*.*\0"};
FilePicker scenes{
    "emm files(*.emm)\0*.emm\0All files(*.*)\0*.*\0",
    "emm\x83\x74\x83\x40\x83\x43\x83\x8b(*.emm)\0*.emm\0\x91\x53\x82\xc4\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b(*.*)\0*.*\0"};
FilePicker presets{
    "emd files(*.emd)\0*.emd\0All files(*.*)\0*.*\0",
    "emd\x83\x74\x83\x40\x83\x43\x83\x8b(*.emd)\0*.emd\0\x91\x53\x82\xc4\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b(*.*)\0*.*\0"};

bool DlgValidateEffectPath(const char* path) {
    MmeContext* ctx = MmeGetContext();
    IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device() : nullptr;
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, path);
    if (loaded != nullptr && loaded->effect != nullptr) {
        int scriptOrder = SasGetScriptOrder(loaded->sas);
        if (scriptOrder != kSasOrderStandard) {
            std::string message;
            if (MmeIsEnglishUiMode()) {
                message = (scriptOrder == kSasOrderPostprocess) ? "Post " : "Pre";
                message += "Effect cannot be specified: ";
            } else {
                message = (scriptOrder == kSasOrderPostprocess) ? "\x83\x7C\x83\x58\x83\x67"
                                                                : "\x83\x76\x83\x8A";
                message += "\x83\x47\x83\x74\x83\x46\x83\x4E\x83\x67\x82\xCD"
                           "\x8E\x77\x92\xE8\x82\xC5\x82\xAB\x82\xDC\x82\xB9"
                           "\x82\xF1\x3A\x20";
            }
            message += path;
            MessageBoxA(editor.window, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
            return false;
        }
        return true;
    }
    if (loaded) {
        MmeEngineUnloadEffectFile(path, loaded);
        MmeLogEffectError(path, loaded->errorText);
    }
    return false;
}

void DlgAssignEffectFileDirect(const char* path) {
    if (SelectedRows(Selection::Editable).empty())
        return;
    if (!DlgValidateEffectPath(path)) {
        EnableWindow(GetDlgItem(editor.window, kBtnApply), TRUE);
        return;
    }
    DlgWriteEffectForSelection(path);
}

void DlgSetEffectFlow() {
    const auto rows = SelectedRows(Selection::Editable);
    const auto target = DlgCurrentTarget();
    if (!target || rows.empty())
        return;
    const auto pathOf = [&](const RowRef& row) -> const std::string& {
        return row.model ? target->effectPath(row.model, row.subset) : MmeEmmDefaultEffect();
    };
    std::string current = pathOf(rows.front());
    for (const auto& row : rows) {
        if (pathOf(row) != current) {
            current.clear();
            break;
        }
    }
    const auto turn = SelectedTurn();
    const auto path = effects.pick(false, current);
    if (path && editor.window && turn == SelectedTurn())
        DlgAssignEffectFileDirect(path->c_str());
}

void SetVisibility(int clicked = -1, bool shown = false) {
    const auto target = DlgCurrentTarget();
    if (!target)
        return;
    auto rows = SelectedRows();
    if (clicked < 0) {
        shown = std::none_of(rows.begin(), rows.end(), [&](const auto& row) {
            return row.model && target->shown(row.model, row.subset);
        });
    } else if (!ListView_GetItemState(DlgList(), clicked, LVIS_SELECTED)) {
        rows = {editor.rows[clicked]};
    }
    for (const auto& row : rows)
        target->setShown(row.model, row.subset, shown);
    if (!rows.empty())
        DlgAfterEdit();
}

void DlgObjectMapping(bool save) {
    auto rows = SelectedRows(Selection::Objects);
    if (rows.empty() || (save && rows.size() != 1))
        return;
    const auto turn = SelectedTurn();
    const auto path = presets.pick(save);
    if (!path || !editor.window || turn != SelectedTurn())
        return;
    rows = SelectedRows(Selection::Objects);
    const auto target = DlgCurrentTarget();
    if (!target || rows.empty())
        return;
    if (save) {
        if (rows.size() == 1)
            MmeEmdSave(path->c_str(), rows.front().model, *target);
        return;
    }
    std::vector<ModelData*> models;
    for (const auto& row : rows)
        models.push_back(row.model);
    MmeEmdLoad(path->c_str(), models, *target);
    DlgRebuildList(true);
    DlgAfterEdit();
}

void ToggleMaterialRows() {
    const auto rows = SelectedRows(Selection::Editable);
    const bool collapse = MaterialsExpanded(rows);
    bool changed = false;
    for (const auto& row : rows) {
        if (!row.model)
            continue;
        if (collapse) {
            if (editor.expanded.erase(row.model)) {
                if (auto* ctx = MmeGetContext())
                    ctx->effects.resetMaterials(row.model);
                changed = true;
            }
        } else if (editor.expanded.insert(row.model).second) {
            changed = true;
        }
    }
    if (changed) {
        DlgRebuildList();
        DlgSyncSelectionState();
        if (collapse)
            DlgAfterEdit();
    }
}

void DlgResetWithDefaultFlow() {
    const auto target = DlgCurrentTarget();
    const auto rows = SelectedRows(Selection::Editable);
    if (!target || rows.empty())
        return;
    for (const auto& row : rows)
        target->reset(row.model, row.subset);
    DlgAfterEdit();
}

INT_PTR CALLBACK MmeDisassembleDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_INITDIALOG) {
        SetWindowTextA(dlg, "Disassemble Effect");
        SetDlgItemTextA(dlg, 1001, reinterpret_cast<const char*>(lParam));
        return TRUE;
    }
    if (msg == WM_COMMAND && (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)) {
        EndDialog(dlg, LOWORD(wParam));
        return TRUE;
    }
    return FALSE;
}

void DlgDisassembleFlow() {
    auto* effect = SelectedEffect(SelectedRows());
    if (!effect)
        return;
    Microsoft::WRL::ComPtr<ID3DXBuffer> code;
    std::string text;
    if (SUCCEEDED(D3DXDisassembleEffect(effect, FALSE, &code)) && code)
        text = MmeDialogText(static_cast<const char*>(code->GetBufferPointer()));
    DialogBoxParamA(g_hInst, MAKEINTRESOURCEA(IDD_MME_LOG), editor.window, MmeDisassembleDlgProc,
                    reinterpret_cast<LPARAM>(text.c_str()));
}

void DlgToggleSkipValidation(HWND dlg) {
    HMENU menu = GetMenu(dlg);
    const bool enabled = !(GetMenuState(menu, SkipValidation, MF_BYCOMMAND) & MF_CHECKED);
    CheckMenuItem(menu, SkipValidation, enabled ? MF_CHECKED : MF_UNCHECKED);
    MmeSetSkipValidation(enabled);
}

void DlgBuildAnchors(HWND dlg) {
    RECT client;
    GetClientRect(dlg, &client);
    for (size_t i = 0; i < std::size(kAnchors); ++i) {
        HWND control = GetDlgItem(dlg, kAnchors[i].id);
        RECT rect;
        rect.left = 0;
        rect.top = 0;
        rect.right = 0;
        rect.bottom = 0;
        if (control != nullptr) {
            GetWindowRect(control, &rect);
            MapWindowPoints(nullptr, dlg, (LPPOINT)&rect, 2);
        }
        switch (kAnchors[i].mode) {
        case kAnchorGrowBoth:
            rect.right -= client.right;
            rect.bottom -= client.bottom;
            break;
        case kAnchorGrowRight:
            rect.right -= client.right;
            break;
        case kAnchorStickBottom:
            rect.top -= client.bottom;
            rect.bottom -= client.bottom;
            break;
        case kAnchorStickBottomRight:
            rect.left -= client.right;
            rect.top -= client.bottom;
            rect.right -= client.right;
            rect.bottom -= client.bottom;
            break;
        }
        editor.anchors[i] = rect;
    }
}

void DlgApplyAnchors(HWND dlg) {
    RECT client;
    GetClientRect(dlg, &client);
    HWND list = DlgList();
    LONG oldListWidth = 0;
    if (list != nullptr) {
        RECT listRect;
        GetClientRect(list, &listRect);
        oldListWidth = listRect.right - listRect.left;
    }
    for (size_t i = 0; i < std::size(kAnchors); ++i) {
        HWND control = GetDlgItem(dlg, kAnchors[i].id);
        if (control == nullptr) {
            continue;
        }
        RECT rect = editor.anchors[i];
        switch (kAnchors[i].mode) {
        case kAnchorGrowBoth:
            rect.right += client.right;
            rect.bottom += client.bottom;
            break;
        case kAnchorGrowRight:
            rect.right += client.right;
            break;
        case kAnchorStickBottom:
            rect.top += client.bottom;
            rect.bottom += client.bottom;
            break;
        case kAnchorStickBottomRight:
            rect.left += client.right;
            rect.top += client.bottom;
            rect.right += client.right;
            rect.bottom += client.bottom;
            break;
        }
        MoveWindow(control, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                   FALSE);
        if (kAnchors[i].id == kDlgListView && list != nullptr && oldListWidth > 0) {
            LONG newListWidth = rect.right - rect.left;
            if (newListWidth > 0 && newListWidth != oldListWidth) {
                for (int col = 0; col < 2; ++col) {
                    LRESULT width = SendMessageA(list, LVM_GETCOLUMNWIDTH, (WPARAM)col, 0);
                    double exact = (double)width;
                    if (editor.columnWidths[col] != 0.0 &&
                        (LONG)width == (LONG)(editor.columnWidths[col] + 0.5)) {
                        exact = editor.columnWidths[col];
                    }
                    double scaled = exact * (double)newListWidth / (double)oldListWidth;
                    editor.columnWidths[col] = scaled;
                    SendMessageA(list, LVM_SETCOLUMNWIDTH, (WPARAM)col,
                                 MAKELPARAM((short)(int)scaled, 0));
                }
            }
        }
    }
    InvalidateRect(dlg, nullptr, TRUE);
    if (IsIconic(dlg)) {
        return;
    }
    if (IsZoomed(dlg)) {
        return;
    }
    GetWindowRect(dlg, &g_savedWindowRect);
    g_hasSavedWindowRect = true;
}

LRESULT CALLBACK MmeAssignmentGetMessageProc(int code, WPARAM wParam, LPARAM lParam) {
    return g_getMessageHook.routeDialog(editor.resizing ? nullptr : editor.window, code, wParam,
                                        lParam);
}

INT_PTR InitMappingDialog(HWND dlg) {
    editor.window = dlg;
    g_getMessageHook.install(WH_GETMESSAGE, MmeAssignmentGetMessageProc);
    DragAcceptFiles(dlg, TRUE);
    bool japanese = !MmeIsEnglishUiMode();
    if (!japanese) {
        SetWindowTextA(dlg, "Map Effect File");
        SetWindowTextA(GetDlgItem(dlg, IDOK), "OK");
        SetWindowTextA(GetDlgItem(dlg, IDCANCEL), "Cancel");
        SetWindowTextA(GetDlgItem(dlg, kBtnApply), "Apply");
        SetWindowTextA(GetDlgItem(dlg, kBtnGroup), "Selected Items");
        SetWindowTextA(GetDlgItem(dlg, kBtnSetFile), "Set Effect");
        SetWindowTextA(GetDlgItem(dlg, kBtnRemove), "Remove Effect");
        SetWindowTextA(GetDlgItem(dlg, kBtnHideShow), "Hide/Show");
    }
    HWND tab = GetDlgItem(dlg, kDlgTab);
    if (tab != nullptr) {
        TCITEMA tabItem{};
        tabItem.mask = TCIF_TEXT;
        tabItem.pszText = const_cast<LPSTR>("Main");
        tabItem.lParam = 0;
        SendMessageA(tab, TCM_INSERTITEMA, 0, (LPARAM)&tabItem);
    }
    HWND list = DlgList();
    if (list != nullptr) {
        LRESULT old = SendMessageA(list, LVM_GETEXTENDEDLISTVIEWSTYLE, 0, 0);
        SendMessageA(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                     (LPARAM)(old | LVS_EX_GRIDLINES | LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT));
    }
    DlgInsertColumn(list, kColObject, "Object", 150);
    DlgInsertColumn(list, kColEffect, "Effect File", 345);
    HMENU menu = LoadMenuA(
        g_hInst, MAKEINTRESOURCEA(japanese ? IDR_MME_MAPPING_MENU_JP : IDR_MME_MAPPING_MENU_EN));
    if (menu != nullptr) {
        CheckMenuItem(menu, SkipValidation, g_skipValidation ? MF_CHECKED : MF_UNCHECKED);
        SetMenu(dlg, menu);
    }
    HICON icon = LoadIconA(g_hInst, MAKEINTRESOURCEA(IDI_MME_APP));
    if (icon != nullptr) {
        SendMessageA(dlg, WM_SETICON, 0, (LPARAM)icon);
        SendMessageA(dlg, WM_SETICON, 1, (LPARAM)icon);
    }
    DlgSyncTabs();
    DlgBuildAnchors(dlg);
    if (g_hasSavedWindowRect && (g_savedWindowRect.right != g_savedWindowRect.left ||
                                 g_savedWindowRect.bottom != g_savedWindowRect.top)) {
        MoveWindow(dlg, g_savedWindowRect.left, g_savedWindowRect.top,
                   g_savedWindowRect.right - g_savedWindowRect.left,
                   g_savedWindowRect.bottom - g_savedWindowRect.top, FALSE);
    }
    editor.applied = MmeCaptureAssignments();
    DlgRebuildList();
    DlgSyncSelectionState();
    HWND apply = GetDlgItem(dlg, kBtnApply);
    if (apply != nullptr) {
        EnableWindow(apply, FALSE);
    }
    return TRUE;
}

LRESULT DrawMappingRow(NMLVCUSTOMDRAW& draw) {
    if (draw.nmcd.dwDrawStage == CDDS_PREPAINT)
        return CDRF_NOTIFYITEMDRAW;
    const auto item = draw.nmcd.dwItemSpec;
    if (item >= editor.rows.size())
        return CDRF_DODEFAULT;
    const auto style = editor.rows[item].style;
    if (style == EffectStyle::Normal)
        return CDRF_DODEFAULT;
    if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT && style != EffectStyle::ReadOnly)
        return CDRF_NOTIFYSUBITEMDRAW;
    if (draw.nmcd.dwDrawStage != CDDS_ITEMPREPAINT &&
        (draw.nmcd.dwDrawStage != (CDDS_SUBITEM | CDDS_ITEMPREPAINT) ||
         draw.iSubItem != kColEffect))
        return CDRF_DODEFAULT;
    draw.clrText = GetSysColor(COLOR_GRAYTEXT);
    if (style != EffectStyle::Missing)
        draw.clrTextBk = GetSysColor(COLOR_BTNFACE);
    return CDRF_NEWFONT;
}

INT_PTR HandleNotification(HWND dlg, LPARAM lParam) {
    NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
    if (header != nullptr && header->idFrom == kDlgTab && header->code == TCN_SELCHANGE) {
        DlgRefreshTexts();
        DlgSyncSelectionState();
        return TRUE;
    }
    if (header != nullptr && header->idFrom == kDlgListView) {
        switch (header->code) {
        case LVN_ITEMCHANGING: {
            const auto& info = *reinterpret_cast<NMLISTVIEW*>(lParam);
            if (!editor.rebuilding && info.iItem == 0 &&
                ((info.uNewState ^ info.uOldState) & LVIS_STATEIMAGEMASK))
                SetWindowLongPtrA(dlg, DWLP_MSGRESULT, TRUE);
            return TRUE;
        }
        case LVN_ITEMCHANGED: {
            if (editor.rebuilding) {
                return TRUE;
            }
            NMLISTVIEW* info = reinterpret_cast<NMLISTVIEW*>(lParam);
            unsigned int changed = info->uNewState ^ info->uOldState;
            if ((changed & LVIS_STATEIMAGEMASK) && info->iItem >= 0 &&
                info->iItem < static_cast<int>(editor.rows.size()) &&
                editor.rows[info->iItem].model) {
                editor.checkboxClick = true;
                SetVisibility(info->iItem,
                              (info->uNewState & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2));
            }
            if ((changed & (LVIS_SELECTED | LVIS_FOCUSED)) != 0) {
                DlgSyncSelectionState();
            }
            return TRUE;
        }
        case NM_CLICK:
            editor.checkboxClick = false;
            return TRUE;
        case NM_DBLCLK: {
            if (!editor.checkboxClick) {
                DlgSetEffectFlow();
            }
            editor.checkboxClick = false;
            return TRUE;
        }
        case NM_RCLICK: {
            POINT cursor;
            GetCursorPos(&cursor);
            HMENU menu = GetMenu(dlg);
            if (menu != nullptr) {
                HMENU popup = GetSubMenu(menu, 1);
                if (popup != nullptr) {
                    TrackPopupMenu(popup, 0, cursor.x, cursor.y, 0, dlg, nullptr);
                }
            }
            return TRUE;
        }
        case NM_CUSTOMDRAW:
            SetWindowLongPtrA(dlg, DWLP_MSGRESULT,
                              DrawMappingRow(*reinterpret_cast<NMLVCUSTOMDRAW*>(lParam)));
            return TRUE;
        default:
            break;
        }
    }
    return FALSE;
}

INT_PTR HandleCommand(HWND dlg, int id) {
    switch (id) {
    case ToggleMaterials:
        ToggleMaterialRows();
        return TRUE;
    case SetEffect:
    case kBtnSetFile:
        DlgSetEffectFlow();
        return TRUE;
    case RemoveEffect:
    case kBtnRemove:
        DlgWriteEffectForSelection({});
        return TRUE;
    case ToggleVisibility:
    case kBtnHideShow:
        SetVisibility();
        return TRUE;
    case ResetEffect:
        DlgResetWithDefaultFlow();
        return TRUE;
    case LoadScene:
        if (const auto path = scenes.pick(false))
            MmeDlgLoadSceneMapping(path->c_str());
        return TRUE;
    case SaveScene:
        if (const auto path = scenes.pick(true))
            MmeEmmSave(path->c_str());
        return TRUE;
    case LoadPreset:
    case SavePreset:
        DlgObjectMapping(id == SavePreset);
        return TRUE;
    case IDCANCEL:
        if (editor.applied) {
            MmeRestoreAssignments(*editor.applied);
            RepaintScene();
        }
        [[fallthrough]];
    case CloseMapping:
    case IDOK:
        MmeDlgCloseAssignmentDialog();
        return TRUE;
    case Disassemble:
        DlgDisassembleFlow();
        return TRUE;
    case SkipValidation:
        DlgToggleSkipValidation(dlg);
        return TRUE;
    case kBtnApply:
        editor.applied = MmeCaptureAssignments();
        EnableWindow(GetDlgItem(dlg, kBtnApply), FALSE);
        return TRUE;
    default:
        return FALSE;
    }
}

INT_PTR HandleDrop(HWND dlg, HDROP drop) {
    UINT count = DragQueryFileA(drop, 0xFFFFFFFF, nullptr, 0);
    if (count != 1) {
        DragFinish(drop);
        MessageBoxA(dlg,
                    MmeIsEnglishUiMode()
                        ? "Two or more files cannot be specified."
                        : "2ÂÈãÌt@CÍwèÅ«Ü¹ñB",
                    "MikuMikuEffect", MB_ICONERROR);
        return TRUE;
    }
    char path[MAX_PATH];
    path[0] = '\0';
    DragQueryFileA(drop, 0, path, MAX_PATH);
    DragFinish(drop);
    const char* ext = std::strrchr(path, '.');
    if (!ext)
        ext = "";
    if (_stricmp(ext, ".emm") == 0) {
        MmeDlgLoadSceneMapping(path);
    } else if (_stricmp(ext, ".fx") == 0 || _stricmp(ext, ".fxm") == 0 ||
               _stricmp(ext, ".fxsub") == 0) {
        DlgAssignEffectFileDirect(path);
    } else {
        MessageBoxA(
            dlg,
            MmeIsEnglishUiMode()
                ? "Please specify .fx file or .emm file."
                : ".fxt@CÜ½Í.emmt@CðwèµÄ­¾³¢B",
            "MikuMikuEffect", MB_ICONERROR);
    }
    return TRUE;
}

INT_PTR CALLBACK MmeAssignmentDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        return InitMappingDialog(dlg);
    case WM_ENTERSIZEMOVE:
    case WM_EXITSIZEMOVE:
        editor.resizing = msg == WM_ENTERSIZEMOVE;
        return TRUE;
    case WM_SIZE:
        DlgApplyAnchors(dlg);
        return TRUE;
    case WM_NOTIFY:
        return HandleNotification(dlg, lParam);
    case WM_COMMAND:
        return HandleCommand(dlg, LOWORD(wParam));
    case WM_DROPFILES:
        return HandleDrop(dlg, reinterpret_cast<HDROP>(wParam));
    case WM_DESTROY:
        DragAcceptFiles(dlg, FALSE);
        g_getMessageHook.reset();
        editor = {};
        break;
    }
    return FALSE;
}

} // namespace

void MmeDlgLoadSceneMapping(const char* path) {
    MmeEmmLoad(path);
    MmeDlgSceneMappingLoaded();
}

void MmeDlgSceneMappingLoaded() {
    if (editor.window) {
        DlgSyncTabs();
        DlgRebuildList(true);
    }
    DlgAfterEdit();
}

std::wstring MmeDlgSubsetRowLabel(const ModelData& model, int subset, bool english) {
    const auto& names = model.materialNames(english);
    const std::wstring index = std::to_wstring(subset);
    const std::wstring& name = names.at(static_cast<size_t>(subset));
    std::wstring label = subset == model.materialCount() - 1 ? L"  `-- " : L"  |-- ";
    label += index + L": ";
    label += name.empty() ? (english ? L"subset" : L"\u6750\u8cea") + index : name;
    return label;
}

HWND MmeDlgCreateAssignmentDialog(HINSTANCE instance, HWND owner) {
    if (!editor.window)
        editor.window = CreateDialogParamA(instance, MAKEINTRESOURCEA(IDD_MME_MAPPING), owner,
                                           MmeAssignmentDlgProc, 0);
    return editor.window;
}

void MmeDlgOpenAssignmentDialog() {
    if (!editor.window) {
        if (!MmeDlgCreateAssignmentDialog(g_hInst, g_mainWindow))
            return;
        ShowWindow(editor.window, SW_SHOW);
        UpdateWindow(editor.window);
    }
    SetFocus(editor.window);
}

void MmeDlgCloseAssignmentDialog() {
    if (editor.window != nullptr) {
        DestroyWindow(editor.window);
    }
}

void MmeDlgForgetModel(ModelData* model) {
    if (!editor.window || !model)
        return;
    if (editor.applied)
        MmeForgetAssignments(*editor.applied, model->objectId());
    editor.expanded.erase(model);
    DlgSyncTabs();
    DlgRebuildList(true);
}

void MmeDlgRefreshAssignments(bool refreshEffects) {
    if (editor.window == nullptr) {
        return;
    }
    const bool tabsChanged = DlgSyncTabs();
    if (DlgOrderedModels() != editor.order) {
        DlgRebuildList(true);
    } else if (tabsChanged || refreshEffects) {
        DlgRefreshTexts();
        DlgSyncSelectionState();
    }
}

} // namespace mme
