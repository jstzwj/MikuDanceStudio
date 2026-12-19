#include "mme_resources.h"
#include "mme_dlg.h"

#include <commdlg.h>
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

// Control IDs from the original template (dialog 108).
const int kDlgListView   = 1003;
const int kDlgTab        = 1002;
const int kDlgTabCaption = 1004;
const int kBtnSetFile    = 1007;   // 0x3ef
const int kBtnRemove     = 1008;   // 0x3f0
const int kBtnHideShow   = 1011;   // 0x3f3
const int kBtnGroup      = 1006;   // 0x3ee - the "Selected Items" group box
const int kBtnRefresh    = 1005;   // 0x3ed - Apply

const int kColObject = 0;
const int kColEffect = 1;

// A null model is the default row. A subset of -1 denotes the whole object.
struct RowRef {
    ModelData* model;
    int subset;
    bool noEffect = false;
};
std::vector<RowRef> g_rows;

std::set<ModelData*> g_expanded;

struct OffscreenTab {
    unsigned id;
    std::string name;

    bool operator==(const OffscreenTab& other) const {
        return id == other.id && name == other.name;
    }
};
std::vector<OffscreenTab> g_offscreenTabs;

HWND g_dlgWindow = nullptr;      // the modeless dialog handle (DAT_1800d9a48)
std::vector<ModelData*> g_lastModelOrder;
bool g_clickLatch = false;       // DAT_1800d9f4b (swallow the post-checkbox click)
bool g_rebuilding = false;       // DAT_1800d99db (suppress LVN_ITEMCHANGED while rebuilding)
bool g_subsetCheck = false;
std::string g_lastFxDir;
std::string g_lastUserFileDir;
std::string g_lastEmmDir;
std::shared_ptr<MmeAssignmentSnapshot> g_appliedAssignments;

// The WH_GETMESSAGE keyboard router state (DAT_1800d9a50 / DAT_1800d9a48 /
// DAT_1800d99dc).
HHOOK g_getMessageHook = nullptr;
HWND g_hookDialogHwnd = nullptr;
unsigned char g_sizingFlag = 0;  // DAT_1800d99dc (WM_ENTERSIZEMOVE/EXIT)

// DAT_1800d9f50..DAT_1800d9f5c - the saved window rect restored on open.
RECT g_savedWindowRect = { 0, 0, 0, 0 };
bool g_hasSavedWindowRect = false;

// DAT_1800da1a0/1a8 - the fractional column widths for WM_SIZE scaling.
double g_colFraction[2] = { 0.0, 0.0 };

HWND DlgList()
{
    return GetDlgItem(g_dlgWindow, kDlgListView);
}

// The client-anchored WM_SIZE table entry modes (DAT_1800d7788).
enum AnchorMode {
    kAnchorGrowBoth = 0,    // 1002/1003: right += dw, bottom += dh
    kAnchorGrowRight,       // 1004: right += dw
    kAnchorStickBottom,     // 1006/1007/1008/1011: top += dh, bottom += dh
    kAnchorStickBottomRight // 1/2/1005: all four += dw/dh
};
struct AnchorEntry {
    int id;
    AnchorMode mode;
};
const AnchorEntry kAnchors[] = {
    { kDlgTabCaption, kAnchorGrowRight },
    { kDlgListView,   kAnchorGrowBoth },
    { kDlgTab,        kAnchorGrowBoth },
    { kBtnSetFile,    kAnchorStickBottom },
    { kBtnRemove,     kAnchorStickBottom },
    { kBtnHideShow,   kAnchorStickBottom },
    { kBtnGroup,      kAnchorStickBottom },
    { 1,              kAnchorStickBottomRight },
    { 2,              kAnchorStickBottomRight },
    { kBtnRefresh,    kAnchorStickBottomRight },
};
RECT g_anchorRects[sizeof(kAnchors) / sizeof(kAnchors[0])];

LONG_PTR DlgTabSelParamGate();

// A pass list may still describe the last frame during a reload. Keep its
// order, but obtain resources only from the current assignment instances.
std::vector<OffscreenTab> DlgCollectOffscreenTabs()
{
    std::vector<OffscreenTab> tabs;
    const auto* ctx = MmeGetContext();
    if (!ctx || !g_ownerManager || ctx->renderPassList.empty())
        return tabs;

    std::map<unsigned, std::string> names;
    for (const auto& entry : g_ownerManager->bindings) {
        auto* binding = entry.second;
        if (!binding || !binding->sas || binding->offscreenTurns.empty())
            continue;
        for (const auto& resource : binding->sas->resources) {
            if (resource.semanticId != kSasOffScreenRenderTarget)
                continue;
            const auto turn = binding->offscreenTurns.find(resource.name);
            if (turn != binding->offscreenTurns.end() && turn->second)
                names.emplace(turn->second, resource.name);
        }
    }
    for (const auto& pass : ctx->renderPassList) {
        const auto it = names.find(pass.turnId);
        if (it != names.end()) {
            tabs.push_back({it->first, std::move(it->second)});
            names.erase(it);
        }
    }
    return tabs;
}

std::optional<MmeAssignmentTarget> DlgCurrentTarget()
{
    const auto turn = static_cast<unsigned>(DlgTabSelParamGate());
    if (!turn)
        return MmeAssignmentTarget{};
    if (!g_ownerManager)
        return std::nullopt;

    const auto tab = std::find_if(g_offscreenTabs.begin(), g_offscreenTabs.end(),
                                  [turn](const OffscreenTab& t) { return t.id == turn; });
    if (tab == g_offscreenTabs.end())
        return std::nullopt;
    for (const auto& entry : g_ownerManager->bindings) {
        auto* binding = entry.second;
        if (!binding || !binding->sas)
            continue;
        const auto it = binding->offscreenTurns.find(tab->name);
        if (it == binding->offscreenTurns.end() || it->second != turn)
            continue;
        for (auto& resource : binding->sas->resources)
            if (resource.semanticId == kSasOffScreenRenderTarget && resource.name == tab->name)
                return MmeAssignmentTarget{entry.first.model, &resource};
    }
    return std::nullopt;
}

bool DlgSyncTabs()
{
    HWND tab = GetDlgItem(g_dlgWindow, kDlgTab);
    if (!tab)
        return false;
    auto tabs = DlgCollectOffscreenTabs();
    if (tabs == g_offscreenTabs)
        return false;

    const auto wanted = DlgTabSelParamGate();
    for (int i = TabCtrl_GetItemCount(tab) - 1; i > 0; --i)
        TabCtrl_DeleteItem(tab, i);

    g_offscreenTabs = std::move(tabs);
    int restore = 0;
    int index = 1;
    for (const auto& target : g_offscreenTabs) {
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

std::string DlgDefaultRowText(const MmeAssignmentTarget& target)
{
    if (!target.resource) {
        const auto& path = MmeEmmDefaultEffect();
        return path.empty() ? "(none)" : path;
    }
    std::string text;
    for (const auto& rule : target.resource->defaultEffectMap)
        text += rule.first + "=" + rule.second + "; ";
    return text.empty() ? "*=none;" : text;
}

void DlgInsertColumn(HWND list, int index, const char* title, int width)
{
    LVCOLUMNA column;
    memset(&column, 0, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<LPSTR>(title);
    column.cx = width;
    column.iSubItem = index;
    SendMessageA(list, LVM_INSERTCOLUMNA, (WPARAM)index, (LPARAM)&column);
}

void DlgSetRowText(HWND list, int index, int subItem, const char* text)
{
    LVITEMA item;
    memset(&item, 0, sizeof(item));
    item.mask = LVIF_TEXT;
    item.iItem = index;
    item.iSubItem = subItem;
    item.pszText = const_cast<LPSTR>(text);
    if (subItem == 0) {
        SendMessageA(list, LVM_INSERTITEMA, 0, (LPARAM)&item);
    } else {
        SendMessageA(list, LVM_SETITEMTEXTA, (WPARAM)index, (LPARAM)&item);
    }
}

void DlgSetRowCheck(HWND list, int index, int stateImage)
{
    // LVM_SETITEMSTATE with the 0xf000 state-image mask (FUN_18003fff0's
    // 0x102b calls). stateImage 0 = no checkbox (the "(default)" row),
    // 1 = unchecked, 2 = checked. Skipped when the image already matches so
    // the refresh does not repaint the whole control (flicker audit).
    LVITEMA state;
    memset(&state, 0, sizeof(state));
    state.mask = LVIF_STATE;
    state.stateMask = LVIS_STATEIMAGEMASK;
    state.state = INDEXTOSTATEIMAGEMASK(stateImage);
    LRESULT current = SendMessageA(list, LVM_GETITEMSTATE, (WPARAM)index,
                                   LVIS_STATEIMAGEMASK);
    if ((UINT)current == state.state) {
        return;
    }
    state.iItem = index;
    SendMessageA(list, LVM_SETITEMSTATE, (WPARAM)index, (LPARAM)&state);
}

LONG_PTR DlgTabSelParamGate()
{
    HWND tab = GetDlgItem(g_dlgWindow, kDlgTab);
    if (tab == nullptr) {
        return 0;
    }
    LRESULT cursel = SendMessageA(tab, TCM_GETCURSEL, 0, 0);
    TCITEMA item;
    memset(&item, 0, sizeof(item));
    item.mask = TCIF_PARAM;
    if (SendMessageA(tab, TCM_GETITEMA, (WPARAM)cursel, (LPARAM)&item) == 0) {
        return 0;
    }
    return item.lParam;
}

bool DlgCollectSelected(bool onlyNormalObject, bool onlyWholeObjectRows,
                        std::vector<RowRef>& out)
{
    out.clear();
    HWND list = DlgList();
    if (list == nullptr) {
        return false;
    }
    bool defaultRowLive = DlgTabSelParamGate() == 0;
    int index = (int)SendMessageA(list, LVM_GETNEXTITEM, (WPARAM)-1,
                                  MAKELPARAM(LVNI_SELECTED, 0));
    while (index != -1) {
        if (index >= 0 && index < (int)g_rows.size()) {
            const RowRef& row = g_rows[index];
            if (!row.model) {
                if (defaultRowLive && !onlyWholeObjectRows)
                    out.push_back(row);
            } else if ((!onlyNormalObject || row.model->renderClass() == 0) &&
                       (!onlyWholeObjectRows || row.subset < 0)) {
                out.push_back(row);
            }
        }
        index = (int)SendMessageA(list, LVM_GETNEXTITEM, (WPARAM)index,
                                  MAKELPARAM(LVNI_SELECTED, 0));
    }
    return !out.empty();
}

// [FUN_180041aa0] the selection probe used by the menu/button sync: true when
// at least one row survived the filter (vector begin != end).
bool DlgHasSelection(bool onlyNormalObject)
{
    std::vector<RowRef> unused;
    return DlgCollectSelected(onlyNormalObject, false, unused);
}

std::string DlgSelectedEffectPath()
{
    const auto target = DlgCurrentTarget();
    std::vector<RowRef> rows;
    if (!target || !DlgCollectSelected(false, false, rows))
        return {};
    const auto& row = rows.front();
    return target->effectPath(row.model, row.subset);
}

// [FUN_1800429a0] the Subset-Extract checkmark: every selected row's object
// is in the expanded set. A null (default-row) entry is SKIPPED by the
// original's loop - only a collection holding the lone "(default)" row
// (single entry, null object) or an unexpanded object leaves it off.
bool DlgExpandedProbe()
{
    std::vector<RowRef> refs;
    DlgCollectSelected(true, false, refs);
    if (refs.empty()) {
        return false;
    }
    if (refs.size() == 1 && refs[0].model == nullptr) {
        return false;
    }
    for (size_t i = 0; i < refs.size(); ++i) {
        if (refs[i].model == nullptr) {
            continue;
        }
        if (g_expanded.find(refs[i].model) == g_expanded.end()) {
            return false;
        }
    }
    return true;
}

void DlgRebuildList(bool preserveSelection = false);
void DlgRefreshTexts();
void DlgSyncSelectionState();

// [FUN_180041b00 / FUN_180042610 tail] after every edit: enable Apply,
// refresh the row texts and repaint the main window so the change shows on
// the next frame. The original repaint is the 1x1 rectangle at (0,0)
// (InvalidateRect(main, {0,0,1,1}, FALSE)) - a full-window invalidate makes
// every MMD control flicker.
void DlgAfterEdit()
{
    if (g_dlgWindow != nullptr) {
        HWND apply = GetDlgItem(g_dlgWindow, kBtnRefresh);
        if (apply != nullptr) {
            EnableWindow(apply, TRUE);
        }
        DlgRefreshTexts();
        DlgSyncSelectionState();
    }
    if (g_mainWindow != nullptr) {
        const RECT rect = {0, 0, 1, 1};
        InvalidateRect(g_mainWindow, &rect, FALSE);
    }
}

void DlgWriteEffectForSelection(const std::string& path)
{
    auto target = DlgCurrentTarget();
    std::vector<RowRef> rows;
    if (!target || !DlgCollectSelected(false, false, rows))
        return;
    for (const auto& row : rows)
        target->assign(row.model, row.subset, path);
    DlgAfterEdit();
}

// --- the list construction [FUN_18003fff0] -----------------------------------

void DlgAddDefaultRow(HWND list)
{
    RowRef row;
    row.model = nullptr;
    row.subset = -1;

    LVITEMA item;
    memset(&item, 0, sizeof(item));
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = 0;
    item.pszText = const_cast<LPSTR>("(default)");
    item.lParam = (LPARAM)g_rows.size();
    int index = (int)SendMessageA(list, LVM_INSERTITEMA, 0, (LPARAM)&item);
    if (index < 0) {
        return;
    }
    g_rows.push_back(row);
}

void DlgAddObjectRow(HWND list, ModelData* model)
{
    RowRef row;
    row.model = model;
    row.subset = -1;

    std::wstring display = model->displayFilename().empty()
        ? MmeAnsiToWide(model->filename()) : model->displayFilename();
    const auto slash = display.find_last_of(L"\\/");
    if (slash != std::wstring::npos) display.erase(0, slash + 1);
    LVITEMW item = {};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = (int)g_rows.size();
    item.pszText = const_cast<LPWSTR>(display.c_str());
    item.lParam = (LPARAM)g_rows.size();
    int index = (int)SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    if (index < 0) {
        return;
    }
    g_rows.push_back(row);

    // The expanded-object rows (DAT_1800d9cc8): per-material entries follow.
    if (g_expanded.find(model) != g_expanded.end()) {
        int matCount = model->materialCount();
        for (int m = 0; m < matCount; ++m) {
            RowRef sub;
            sub.model = model;
            sub.subset = m;
            std::wstring label = MmeDlgSubsetRowLabel(*model, m, MmeIsEnglishUiMode());
            LVITEMW subItem;
            memset(&subItem, 0, sizeof(subItem));
            subItem.mask = LVIF_TEXT | LVIF_PARAM;
            subItem.iItem = (int)g_rows.size();
            subItem.pszText = const_cast<LPWSTR>(label.c_str());
            subItem.lParam = (LPARAM)g_rows.size();
            int subIndex = (int)SendMessageW(list, LVM_INSERTITEMW, 0,
                                             (LPARAM)&subItem);
            if (subIndex < 0) {
                break;
            }
            g_rows.push_back(sub);
        }
    }
}

std::vector<ModelData*> DlgOrderedModels()
{
    MmeContext* ctx = MmeGetContext();
    if (ctx == nullptr) return {};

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
    for (ModelData* model : ctx->models) {
        if (model != nullptr) models.push_back(model);
    }
    std::stable_sort(models.begin(), models.end(), [&drawOrders](ModelData* left, ModelData* right) {
        if (left->renderClass() != right->renderClass()) {
            return left->renderClass() < right->renderClass();
        }
        const auto leftOrder = drawOrders.find(left->objectId());
        const auto rightOrder = drawOrders.find(right->objectId());
        if (leftOrder == drawOrders.end()) return false;
        if (rightOrder == drawOrders.end()) return true;
        return leftOrder->second < rightOrder->second;
    });
    return models;
}

void DlgRebuildList(bool preserveSelection)
{
    HWND list = DlgList();
    if (list == nullptr) {
        return;
    }
    std::vector<RowRef> selected;
    if (preserveSelection) {
        int index = (int)SendMessageA(list, LVM_GETNEXTITEM, (WPARAM)-1,
                                      MAKELPARAM(LVNI_SELECTED, 0));
        while (index != -1) {
            if (index >= 0 && index < (int)g_rows.size()) selected.push_back(g_rows[index]);
            index = (int)SendMessageA(list, LVM_GETNEXTITEM, (WPARAM)index,
                                      MAKELPARAM(LVNI_SELECTED, 0));
        }
    }
    g_rebuilding = true;   // DAT_1800d99db
    SendMessageA(list, WM_SETREDRAW, FALSE, 0);
    SendMessageA(list, LVM_DELETEALLITEMS, 0, 0);
    g_rows.clear();

    // The "(default)" row is always row 0 (the original lists it first).
    DlgAddDefaultRow(list);
    g_lastModelOrder = DlgOrderedModels();
    for (auto it = g_expanded.begin(); it != g_expanded.end();) {
        if (std::find(g_lastModelOrder.begin(), g_lastModelOrder.end(), *it) == g_lastModelOrder.end())
            it = g_expanded.erase(it);
        else
            ++it;
    }
    for (auto* model : g_lastModelOrder)
        DlgAddObjectRow(list, model);
    DlgRefreshTexts();
    for (size_t index = 0; index < g_rows.size(); ++index) {
        const RowRef& row = g_rows[index];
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
    g_rebuilding = false;
    if (preserveSelection) DlgSyncSelectionState();
}

void DlgRefreshTexts()
{
    HWND list = DlgList();
    const auto target = DlgCurrentTarget();
    if (!list || !target)
        return;
    const bool rebuilding = g_rebuilding;
    g_rebuilding = true;
    SetDlgItemTextA(g_dlgWindow, kDlgTabCaption,
                    target->resource ? target->resource->description.c_str() : "Main Render Target");
    for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) {
        auto& row = g_rows[i];
        if (!row.model) {
            DlgSetRowText(list, i, kColEffect, DlgDefaultRowText(*target).c_str());
            DlgSetRowCheck(list, i, 0);
            continue;
        }
        const bool shown = target->shown(row.model, row.subset);
        const auto& path = target->effectPath(row.model, row.subset);
        row.noEffect = shown && path.empty();
        DlgSetRowText(list, i, kColEffect, !shown ? "(hide)" : path.empty() ? "(none)" : path.c_str());
        DlgSetRowCheck(list, i, shown ? 2 : 1);
    }
    g_rebuilding = rebuilding;
}

// [FUN_180044080 -101] the selection-driven menu/button sync. The dialog
// menu resource pre-marks the Edit items INACTIVE; the runtime
// EnableMenuItem(MF_ENABLED) overrides the preset (resource audit: menus
// 109/110 mark 40007/40012/40013/40008/40006 INACTIVE and 40016/40017
// INACTIVE; 40014/40028 start enabled).
void DlgSyncSelectionState()
{
    if (g_dlgWindow == nullptr) {
        return;
    }
    // [FUN_180041aa0(1) @0x180044707] the "(default)" row counts toward the
    // same probe as the normal-object rows (FUN_180041620's param_4 filter
    // never applies to row 0), so selecting it while Main is selected
    // enables 40006/40007/40012/40008 + buttons 1007/1008 together.
    bool hasObject = DlgHasSelection(true);
    bool hasAny = DlgHasSelection(false);

    HMENU menu = GetMenu(g_dlgWindow);
    if (menu != nullptr) {
        UINT objectState = hasObject ? MF_ENABLED : MF_DISABLED;
        EnableMenuItem(menu, 40006, objectState);    // Subset-Extract
        EnableMenuItem(menu, 40007, objectState);    // Set Effect File
        EnableMenuItem(menu, 40012, objectState);    // Remove Effect
        EnableMenuItem(menu, 40008, objectState);    // Reset with default
        UINT anyState = hasAny ? MF_ENABLED : MF_DISABLED;
        EnableMenuItem(menu, 40013, anyState);       // Hide/Show
        // [-101 tail] 40016/40017 count the selected whole-object normal
        // rows (0x364 == 0 && subset < 0): 40016 when any, 40017 when one.
        std::vector<RowRef> wholeRows;
        DlgCollectSelected(true, true, wholeRows);
        EnableMenuItem(menu, 40016, !wholeRows.empty() ? MF_ENABLED : MF_DISABLED);
        EnableMenuItem(menu, 40017, wholeRows.size() == 1 ? MF_ENABLED : MF_DISABLED);
        // [FUN_1800429a0] the Subset-Extract checkmark follows the expanded
        // state of the selection (latched in DAT_1800d9f4a).
        g_subsetCheck = DlgExpandedProbe();
        CheckMenuItem(menu, 40006,
                      g_subsetCheck ? MF_CHECKED : MF_UNCHECKED);
        // [FUN_180043fd0] Disassemble is enabled only when the FIRST
        // selected row carries an effect path (the "(default)" row -> off).
        std::string path = DlgSelectedEffectPath();
        EnableMenuItem(menu, 40014, path.empty() ? MF_DISABLED : MF_ENABLED);
    }
    HWND button = GetDlgItem(g_dlgWindow, kBtnSetFile);
    if (button != nullptr) EnableWindow(button, hasObject);
    button = GetDlgItem(g_dlgWindow, kBtnRemove);
    if (button != nullptr) EnableWindow(button, hasObject);
    button = GetDlgItem(g_dlgWindow, kBtnHideShow);
    if (button != nullptr) EnableWindow(button, hasAny);
}

// --- file dialogs -----------------------------------------------------------

const char* DlgMappingDirectory(std::string& directory)
{
    if (directory.empty())
        directory = g_exeDir + "UserFile";
    return directory.c_str();
}

static void DlgRememberPickDir(const char* path, std::string& dir)
{
    char drive[3] = { 0 };
    char dirBuf[0x100] = { 0 };
    if (_splitpath_s(path, drive, sizeof(drive), dirBuf, sizeof(dirBuf),
                     nullptr, 0, nullptr, 0) == 0) {
        char full[0x104];
        if (_makepath_s(full, sizeof(full), drive, dirBuf,
                        nullptr, nullptr) == 0) {
            dir = full;
        }
    }
}

bool DlgOpenFileDialog(const char* filter, const char* title, char* out, DWORD outLen,
                       const char* initialDir = nullptr)
{
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_dlgWindow;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = out;
    ofn.nMaxFile = outLen;
    ofn.lpstrTitle = title;
    ofn.lpstrInitialDir = initialDir;
    // [FUN_180041D10 @0x18004212F / FUN_180042F60 @0x18004310C /
    // FUN_180043420 @0x18004382D] Flags = 0x1004 with NO OFN_NOCHANGEDIR:
    // the original lets the open dialog move the process CWD to the picked
    // folder, and that side effect feeds every later relative-path
    // resolution (MmeEmmSave's _fullpath absolutization included).
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameA(&ofn) != FALSE;
}

bool DlgSaveFileDialog(const char* filter, const char* title, const char* defExt,
                       char* out, DWORD outLen, const char* initialDir = nullptr)
{
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    out[0] = '\0';
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_dlgWindow;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = out;
    ofn.nMaxFile = outLen;
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = defExt;
    ofn.lpstrInitialDir = initialDir;
    // [FUN_1800431E0 @0x180043380 / FUN_180043B00 @0x180043F1D] Flags =
    // 0x80A = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST:
    // the original save dialogs DO carry OFN_NOCHANGEDIR (they never touch
    // the CWD) and have no OFN_HIDEREADONLY.
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    return GetSaveFileNameA(&ofn) != FALSE;
}

// [FUN_18001e4e0 + FUN_180041d10] load the effect through the engine (the
// SkipValidation gate lives inside the engine); the failure path reports and
// the assignment is not written. A load that SUCCEEDS but whose
// ScriptOrder is not "standard" (the loader's +0x34 kind: 0 = object-
// assignable, 1 = preprocess, 2 = postprocess) is REJECTED with the
// "Pre/Post Effect cannot be specified: <path>" MessageBox (0x180041d10
// @0x180042330-0x180042415): MessageBoxA(dlg, msg, "MikuMikuEffect",
// MB_ICONERROR); the label is "Post " for kind 2 and "Pre" otherwise
// (0x1800b4f90/0x1800b4f98; Japanese "ポスト"/"プリ" 0x1800b4f60/f68 and
// JP "Cannot assign effect: " 0x1800b4f70).
bool DlgValidateEffectPath(const char* path)
{
    MmeContext* ctx = MmeGetContext();
    IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, path);
    if (loaded != nullptr && loaded->effect != nullptr) {
        int scriptOrder = SasGetScriptOrder(loaded->sas);
        if (scriptOrder != kSasOrderStandard) {
            std::string message;
            if (MmeIsEnglishUiMode()) {
                message = (scriptOrder == kSasOrderPostprocess) ? "Post " : "Pre";
                message += "Effect cannot be specified: ";
            } else {
                // Shift-JIS: "Post" / "Pre" + "effect cannot be assigned: "
                message = (scriptOrder == kSasOrderPostprocess)
                              ? "\x83\x7C\x83\x58\x83\x67"
                              : "\x83\x76\x83\x8A";
                message += "\x83\x47\x83\x74\x83\x46\x83\x4E\x83\x67\x82\xCD"
                           "\x8E\x77\x92\xE8\x82\xC5\x82\xAB\x82\xDC\x82\xB9"
                           "\x82\xF1\x3A\x20";
            }
            message += path;
            MessageBoxA(g_dlgWindow, message.c_str(), "MikuMikuEffect",
                        MB_ICONERROR);
            return false;
        }
        return true;
    }
    const std::string& errors =
        (loaded != nullptr) ? loaded->errorText : std::string();
    // [FUN_180041d10 validate tail / 0x18000baac] prefix + path are directly
    // concatenated (no newline after "Failed to load effect file:"), then
    // "\n\n" + the error text.
    std::string message = "Failed to load effect file:";
    message += path;
    message += "\n\n";
    message += errors;
    MmeLogWrite(message.c_str(), 1);
    return false;
}

void DlgAssignEffectFileDirect(const char* path)
{
    if (!DlgHasSelection(false))
        return;
    if (!DlgValidateEffectPath(path)) {
        EnableWindow(GetDlgItem(g_dlgWindow, kBtnRefresh), TRUE);
        return;
    }
    DlgWriteEffectForSelection(path);
}

void DlgSetEffectFlow()
{
    if (!DlgHasSelection(false))
        return;
    const auto turn = DlgTabSelParamGate();
    char path[MAX_PATH] = {};
    strncpy_s(path, DlgSelectedEffectPath().c_str(), _TRUNCATE);
    if (!DlgOpenFileDialog("fx files(*.fx)\0*.fx\0All Files (*.*)\0*.*\0",
                           nullptr, path, MAX_PATH, g_lastFxDir.empty() ? nullptr : g_lastFxDir.c_str()))
        return;
    DlgRememberPickDir(path, g_lastFxDir);
    if (turn == DlgTabSelParamGate())
        DlgAssignEffectFileDirect(path);
}

void DlgRemoveEffectFlow()
{
    DlgWriteEffectForSelection("");
}

void DlgToggleHideShowFlow()
{
    auto target = DlgCurrentTarget();
    std::vector<RowRef> rows;
    if (!target || !DlgCollectSelected(false, false, rows))
        return;

    const bool anyShown = std::any_of(rows.begin(), rows.end(), [&](const RowRef& row) {
        return row.model && target->shown(row.model, row.subset);
    });
    for (const auto& row : rows)
        target->setShown(row.model, row.subset, !anyShown);
    DlgAfterEdit();
}

void DlgLoadSceneMapping(const char* path)
{
    if (!MmeEmmLoad(path))
        return;
    DlgSyncTabs();
    DlgAfterEdit();
}

void DlgObjectMapping(bool save)
{
    std::vector<RowRef> rows;
    if (!DlgCollectSelected(true, true, rows) || (save && rows.size() != 1))
        return;

    const auto turn = DlgTabSelParamGate();
    const char filter[] = "emd files(*.emd)\0*.emd\0All files(*.*)\0*.*\0";
    char path[MAX_PATH] = {};
    const auto* dir = DlgMappingDirectory(g_lastUserFileDir);
    // MMEffect uses the EMD filter with "emm" as the save dialog extension.
    const bool picked = save ? DlgSaveFileDialog(filter, nullptr, "emm", path, MAX_PATH, dir)
                             : DlgOpenFileDialog(filter, nullptr, path, MAX_PATH, dir);
    if (!picked)
        return;
    DlgRememberPickDir(path, g_lastUserFileDir);
    if (turn != DlgTabSelParamGate() || !DlgCollectSelected(true, true, rows))
        return;
    const auto target = DlgCurrentTarget();
    if (!target)
        return;
    if (save) {
        if (rows.size() == 1)
            MmeEmdSave(path, rows.front().model, *target);
        return;
    }

    std::vector<ModelData*> models;
    for (const auto& row : rows)
        models.push_back(row.model);
    if (MmeEmdLoad(path, models, *target))
        DlgAfterEdit();
}

// [40006 Subset-Extract / FUN_180042a80] the toggle over the selected rows'
// objects: unchecked -> expand into per-material rows, checked -> collapse
// back. The checkmark state (FUN_1800429a0) drives the direction; a subset
// row selection toggles its whole object.
void DlgSubsetExtractFlow()
{
    bool collapse = g_subsetCheck;
    std::vector<RowRef> refs;
    DlgCollectSelected(true, false, refs);
    std::set<ModelData*> targets;
    for (size_t i = 0; i < refs.size(); ++i) {
        if (refs[i].model != nullptr) {
            targets.insert(refs[i].model);
        }
    }
    bool changed = false;
    for (std::set<ModelData*>::const_iterator it = targets.begin();
         it != targets.end(); ++it) {
        ModelData* model = *it;
        bool isExpanded = g_expanded.find(model) != g_expanded.end();
        if (!collapse && !isExpanded) {
            g_expanded.insert(model);
            changed = true;
        } else if (collapse && isExpanded) {
            g_expanded.erase(model);
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    // Both directions rebuild the rows through FUN_18003fff0 and repaint.
    DlgRebuildList();
    DlgAfterEdit();
}

void DlgResetWithDefaultFlow()
{
    const auto target = DlgCurrentTarget();
    std::vector<RowRef> rows;
    if (!target || !DlgCollectSelected(true, false, rows))
        return;
    for (const auto& row : rows)
        target->reset(row.model, row.subset);
    DlgAfterEdit();
}

// [FUN_180063730] the disassemble result window. The original normalizes the
// text's line breaks to "\r\n" (EDIT control format), builds the parameter
// block {text, title} and shows a MODAL dialog reusing the log template
// (DialogBoxParamA(g_hInst, 0x69, owner, proc, (LPARAM)&strings[0])). The
// proc fills edit 1001 and captions the window with the title; the Close
// button (IDOK/IDCANCEL) ends the dialog.
void DlgDisassembleNormalizeLineEnds(const std::string& input, std::string& out)
{
    out.clear();
    std::string line;
    for (std::string::const_iterator it = input.begin(); it != input.end(); ++it) {
        char c = *it;
        if (c == '\n' || c == '\r') {
            out += line;
            out += "\r\n";
            line.clear();
            if (c == '\r' && (it + 1) != input.end() && *(it + 1) == '\n') {
                ++it;
            }
        } else if (c != '\0') {
            line += c;
        }
    }
    if (!line.empty()) {
        out += line;
        out += "\r\n";
    }
}

struct DisassembleDialogParams {
    std::string text;    // [0]
    std::string title;   // [1]
};

INT_PTR CALLBACK MmeDisassembleDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    DisassembleDialogParams* params =
        reinterpret_cast<DisassembleDialogParams*>(
            GetWindowLongPtrA(dlg, GWLP_USERDATA));
    switch (msg) {
    case WM_INITDIALOG:
        params = reinterpret_cast<DisassembleDialogParams*>(lParam);
        SetWindowLongPtrA(dlg, GWLP_USERDATA, (LONG_PTR)params);
        if (params != nullptr) {
            SetWindowTextA(dlg, params->title.c_str());
            SetDlgItemTextA(dlg, 1001, params->text.c_str());
        }
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, LOWORD(wParam));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// [40014 Disassemble Effect / the 0x9c4e case + FUN_180063730 presentation]
void DlgDisassembleFlow()
{
    std::string path = DlgSelectedEffectPath();
    // [0x9c4e] the dialog is shown even when the disassembly produced no
    // text (the original calls FUN_180063730 unconditionally after probing
    // the selection); only the selection probe gates the flow.
    std::string text;
    if (!path.empty()) {
        MmeContext* ctx = MmeGetContext();
        IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device : nullptr;
        std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, path);
        if (loaded != nullptr && loaded->effect != nullptr) {
            ID3DXBuffer* disassembly = nullptr;
            if (SUCCEEDED(D3DXDisassembleEffect(loaded->effect, FALSE,
                                                &disassembly)) &&
                disassembly != nullptr) {
                std::string raw((const char*)disassembly->GetBufferPointer(),
                                disassembly->GetBufferSize());
                disassembly->Release();
                DlgDisassembleNormalizeLineEnds(raw, text);
            }
        }
    }
    DisassembleDialogParams params;
    params.text = text;
    params.title = "Disassemble Effect";
    DialogBoxParamA(g_hInst, MAKEINTRESOURCEA(IDD_MME_LOG), g_dlgWindow,
                    MmeDisassembleDlgProc, (LPARAM)&params);
}

// [40028 Skip Device Validation / the 0x9c5c case]
void DlgToggleSkipValidation(HWND dlg)
{
    HMENU menu = GetMenu(dlg);
    const auto previous = g_skipValidation;
    const UINT state = GetMenuState(menu, 40028, MF_BYCOMMAND);
    g_skipValidation = (state & MF_CHECKED) == 0;
    CheckMenuItem(menu, 40028, g_skipValidation ? MF_CHECKED : MF_UNCHECKED);
    if (previous != g_skipValidation && !g_iniPath.empty()) {
        WritePrivateProfileStringA("System", "SkipValidation",
                                   g_skipValidation ? "true" : "false",
                                   g_iniPath.c_str());
    }
}

// --- the WM_SIZE anchor table [DAT_1800d7788] -------------------------------

void DlgBuildAnchors(HWND dlg)
{
    RECT client;
    GetClientRect(dlg, &client);
    for (size_t i = 0; i < sizeof(kAnchors) / sizeof(kAnchors[0]); ++i) {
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
        // Store the rect relative to the initial client size (the original
        // subtracts the client extents per the anchor mode).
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
        g_anchorRects[i] = rect;
    }
}

void DlgApplyAnchors(HWND dlg)
{
    RECT client;
    GetClientRect(dlg, &client);
    HWND list = DlgList();
    LONG oldListWidth = 0;
    if (list != nullptr) {
        RECT listRect;
        GetClientRect(list, &listRect);
        oldListWidth = listRect.right - listRect.left;
    }
    for (size_t i = 0; i < sizeof(kAnchors) / sizeof(kAnchors[0]); ++i) {
        HWND control = GetDlgItem(dlg, kAnchors[i].id);
        if (control == nullptr) {
            continue;
        }
        RECT rect = g_anchorRects[i];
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
        MoveWindow(control, rect.left, rect.top,
                   rect.right - rect.left, rect.bottom - rect.top, FALSE);
        // [WM_SIZE 0x3eb case] scale the two list columns with the list
        // width, keeping the fractional accumulators so rounding does not
        // drift (DAT_1800da1a0/1a8).
        if (kAnchors[i].id == kDlgListView && list != nullptr &&
            oldListWidth > 0) {
            LONG newListWidth = rect.right - rect.left;
            if (newListWidth > 0 && newListWidth != oldListWidth) {
                for (int col = 0; col < 2; ++col) {
                    LRESULT width = SendMessageA(list, LVM_GETCOLUMNWIDTH,
                                                 (WPARAM)col, 0);
                    double exact = (double)width;
                    if (g_colFraction[col] != 0.0 &&
                        (LONG)width == (LONG)(g_colFraction[col] + 0.5)) {
                        exact = g_colFraction[col];
                    }
                    double scaled = exact * (double)newListWidth /
                                    (double)oldListWidth;
                    g_colFraction[col] = scaled;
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

// --- the WH_GETMESSAGE keyboard router [FUN_18003fb70] ----------------------

LRESULT CALLBACK MmeAssignmentGetMessageProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code >= 0 && wParam == 1 /*PM_REMOVE*/ && g_hookDialogHwnd != nullptr &&
        g_sizingFlag == 0) {
        MSG* message = reinterpret_cast<MSG*>(lParam);
        if (message != nullptr && message->message >= 0x100 &&
            message->message <= 0x109) {
            if (IsDialogMessageA(g_hookDialogHwnd, message)) {
                message->message = 0;
                message->lParam = 0;
                message->wParam = 0;
            }
        }
    }
    return CallNextHookEx(g_getMessageHook, code, wParam, lParam);
}

// --- WndProc [FUN_180044080] ------------------------------------------------

INT_PTR CALLBACK MmeAssignmentDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        g_dlgWindow = dlg;
        g_hookDialogHwnd = dlg;
        g_getMessageHook = SetWindowsHookExA(WH_GETMESSAGE,
                                             MmeAssignmentGetMessageProc,
                                             nullptr, GetCurrentThreadId());
        DragAcceptFiles(dlg, TRUE);
        bool japanese = !MmeIsEnglishUiMode();
        if (!japanese) {
            SetWindowTextA(dlg, "Map Effect File");
            SetWindowTextA(GetDlgItem(dlg, 1), "OK");          // IDOK: the resource template contains Japanese text
            SetWindowTextA(GetDlgItem(dlg, 2), "Cancel");
            SetWindowTextA(GetDlgItem(dlg, kBtnRefresh), "Apply");
            SetWindowTextA(GetDlgItem(dlg, kBtnGroup), "Selected Items");
            SetWindowTextA(GetDlgItem(dlg, kBtnSetFile), "Set Effect");
            SetWindowTextA(GetDlgItem(dlg, kBtnRemove), "Remove Effect");
            SetWindowTextA(GetDlgItem(dlg, kBtnHideShow), "Hide/Show");
        }
        HWND tab = GetDlgItem(dlg, kDlgTab);
        if (tab != nullptr) {
            // [FUN_180044080 @0x180044266-0x1800442ac] the sole fixed item,
            // mask TCIF_TEXT only, lParam 0 (the TCITEM is zeroed first).
            // The stored lParam 0 IS the collection gate's Main value - it is
            // what DlgTabSelParamGate reads back via TCM_GETITEM(TCIF_PARAM).
            // [sub_18003FFF0 0x180040350-0x180040424] Object tabs (mask 9 =
            // TCIF_TEXT|TCIF_PARAM, lParam = the stable offscreen id, text =
            // the resource name) are appended by the rebuild below; the port
            // now carries the live offscreen set, so they appear here.
            TCITEMA tabItem;
            memset(&tabItem, 0, sizeof(tabItem));
            tabItem.mask = TCIF_TEXT;
            tabItem.pszText = const_cast<LPSTR>("Main");
            tabItem.lParam = 0;
            SendMessageA(tab, TCM_INSERTITEMA, 0, (LPARAM)&tabItem);
        }
        HWND list = DlgList();
        if (list != nullptr) {
            LRESULT old = SendMessageA(list, LVM_GETEXTENDEDLISTVIEWSTYLE, 0, 0);
            SendMessageA(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                         (LPARAM)(((DWORD)old & 0xffffffff) | 0x25));
        }
        DlgInsertColumn(list, kColObject, "Object", 150);
        DlgInsertColumn(list, kColEffect, "Effect File", 345);
        HMENU menu = LoadMenuA(g_hInst, MAKEINTRESOURCEA(japanese ? IDR_MME_MAPPING_MENU_JP : IDR_MME_MAPPING_MENU_EN));
        if (menu != nullptr) {
            CheckMenuItem(menu, 40028, g_skipValidation ? MF_CHECKED : MF_UNCHECKED);
            SetMenu(dlg, menu);
        }
        HICON icon = LoadIconA(g_hInst, MAKEINTRESOURCEA(IDI_MME_APP));
        if (icon != nullptr) {
            SendMessageA(dlg, WM_SETICON, 0, (LPARAM)icon);
            SendMessageA(dlg, WM_SETICON, 1, (LPARAM)icon);
        }
        // [FUN_180022ab0(0x1800d9cc8)] the expanded-subset set is cleared at
        // every dialog open (each open starts collapsed), and the WM_SIZE
        // column-fraction accumulators restart from the fresh layout.
        g_expanded.clear();
        g_colFraction[0] = 0.0;
        g_colFraction[1] = 0.0;
        // [sub_18003FFF0 opening path after 0x180044625] On opening, populate missing tabs from the current offscreen set
        // and refresh description control 1004.
        DlgSyncTabs();
        // The DAT_1800d7788 anchor table is built from the template layout.
        DlgBuildAnchors(dlg);
        if (g_hasSavedWindowRect &&
            (g_savedWindowRect.right != g_savedWindowRect.left ||
             g_savedWindowRect.bottom != g_savedWindowRect.top)) {
            MoveWindow(dlg, g_savedWindowRect.left, g_savedWindowRect.top,
                       g_savedWindowRect.right - g_savedWindowRect.left,
                       g_savedWindowRect.bottom - g_savedWindowRect.top, FALSE);
        }
        g_appliedAssignments = MmeCaptureAssignments();
        g_subsetCheck = false;
        g_clickLatch = false;
        g_rebuilding = false;
        DlgRebuildList();
        DlgSyncSelectionState();
        // Nothing pending at open: the Apply button starts disabled (the
        // original re-disables it in the 1005 handler after committing).
        HWND apply = GetDlgItem(dlg, kBtnRefresh);
        if (apply != nullptr) {
            EnableWindow(apply, FALSE);
        }
        return TRUE;
    }
    case WM_ENTERSIZEMOVE:   // 0x211: DAT_1800d99dc = 1
        g_sizingFlag = 1;
        return TRUE;
    case WM_EXITSIZEMOVE:    // 0x212: DAT_1800d99dc = 0
        g_sizingFlag = 0;
        return TRUE;
    case WM_SIZE: {
        DlgApplyAnchors(dlg);
        return TRUE;
    }
    case WM_NOTIFY: {
        NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
        if (header != nullptr && header->idFrom == kDlgTab &&
            header->code == TCN_SELCHANGE) {
            // [-551 from the 0x3ea tab control, 0x180044b70-0x180044b99]
            // DAT_1800d9f44 = TCM_GETCURSEL result + sub_18003FFF0(dlg,0): switching tabs
            // leaves the row set unchanged (sub_18002E5F0 does not filter by target), but reissues
            // LVM_SETITEMTEXT for each existing item to refresh effect columns/checkboxes and resets description 1004.
            DlgRefreshTexts();
            DlgSyncSelectionState();
            return TRUE;
        }
        if (header != nullptr && header->idFrom == kDlgListView) {
            switch (header->code) {
            case LVN_ITEMCHANGED: {
                // [FUN_180044080 -101] the rebuild guard (DAT_1800d99db)
                // drops everything while FUN_18003fff0 runs.
                if (g_rebuilding) {
                    return TRUE;
                }
                NMLISTVIEW* info = reinterpret_cast<NMLISTVIEW*>(lParam);
                unsigned int changed = info->uNewState ^ info->uOldState;
                if ((changed & LVIS_STATEIMAGEMASK) != 0) {
                    // The checkbox toggle runs the shown write
                    // (FUN_180042610) and latches the click latch.
                    unsigned int newState = info->uNewState & LVIS_STATEIMAGEMASK;
                    if (newState != 0 && info->iItem >= 0 &&
                        info->iItem < (int)g_rows.size() &&
                        g_rows[info->iItem].model != nullptr) {
                        bool shown = (newState >> 12) == 2;
                        g_clickLatch = true;   // DAT_1800d9f4b
                        if (const auto target = DlgCurrentTarget()) {
                            const auto& row = g_rows[info->iItem];
                            target->setShown(row.model, row.subset, shown);
                            DlgAfterEdit();
                        }
                    }
                }
                if ((changed & 3) != 0) {
                    // Selection/focus bits changed: the menu/button sync.
                    DlgSyncSelectionState();
                }
                return TRUE;
            }
            case NM_CLICK:            // -2: clear the checkbox latch
                g_clickLatch = false;
                return TRUE;
            case NM_DBLCLK: {         // -3: the Set Effect flow
                if (!g_clickLatch) {
                    DlgSetEffectFlow();
                }
                g_clickLatch = false;
                return TRUE;
            }
            case NM_RCLICK: {         // -5: the Edit submenu (GetSubMenu 1)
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
            case NM_CUSTOMDRAW: {     // -12: the hidden-row gray paint
                NMLVCUSTOMDRAW* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
                    SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
                    return TRUE;
                }
                if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    int item = (int)draw->nmcd.dwItemSpec;
                    if (item == 0) {
                        // The "(default)" row is always gray (informational).
                        draw->clrText = GetSysColor(COLOR_GRAYTEXT);
                        draw->clrTextBk = GetSysColor(COLOR_BTNFACE);
                        SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_NEWFONT);
                        return TRUE;
                    }
                    if (item >= 0 && item < (int)g_rows.size() &&
                        g_rows[item].model != nullptr &&
                        g_rows[item].noEffect) {
                        SetWindowLongPtrA(dlg, DWLP_MSGRESULT,
                                          CDRF_NOTIFYITEMDRAW);
                        return TRUE;
                    }
                    SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_DODEFAULT);
                    return TRUE;
                }
                if (draw->nmcd.dwDrawStage ==
                    (CDDS_SUBITEM | CDDS_ITEMPREPAINT)) {
                    int item = (int)draw->nmcd.dwItemSpec;
                    if (draw->iSubItem == kColEffect && item > 0 &&
                        item < (int)g_rows.size() &&
                        g_rows[item].model != nullptr &&
                        g_rows[item].noEffect) {
                        // "(none)" rows gray the Effect File text.
                        draw->clrText = GetSysColor(COLOR_GRAYTEXT);
                        SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_NEWFONT);
                        return TRUE;
                    }
                    SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_DODEFAULT);
                    return TRUE;
                }
                SetWindowLongPtrA(dlg, DWLP_MSGRESULT, CDRF_DODEFAULT);
                return TRUE;
            }
            default:
                break;
            }
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        switch (id) {
        case 40006: DlgSubsetExtractFlow(); return TRUE;
        case 40007:
        case kBtnSetFile:
            DlgSetEffectFlow();
            return TRUE;
        case 40012:
        case kBtnRemove:
            DlgRemoveEffectFlow();
            return TRUE;
        case 40013:
        case kBtnHideShow:
            DlgToggleHideShowFlow();
            return TRUE;
        case 40008:
            DlgResetWithDefaultFlow();
            return TRUE;
        case 40009: {   // [FUN_180042f60]
            char path[MAX_PATH] = {};
            // English filter blob 0x1800b4ff8 ("emm files(*.emm)"); no
            // lpstrTitle in the original OFN; InitialDir = the D7500 global
            // (one-shot "<exedir>\UserFile" seed, then the last pick's dir).
            if (DlgOpenFileDialog("emm files(*.emm)\0*.emm\0All files(*.*)\0*.*\0",
                                  nullptr, path, MAX_PATH, DlgMappingDirectory(g_lastEmmDir))) {
                DlgRememberPickDir(path, g_lastEmmDir);
                DlgLoadSceneMapping(path);
            }
            return TRUE;
        }
        case 40010: {   // [FUN_1800431e0]
            char path[MAX_PATH];
            // Same filter blob / no title / shared D7500 InitialDir as the
            // open side; lpstrDefExt "emm" (0x1800b5024), Flags 0x80A.
            if (DlgSaveFileDialog("emm files(*.emm)\0*.emm\0All files(*.*)\0*.*\0",
                                  nullptr, "emm", path, MAX_PATH,
                                  DlgMappingDirectory(g_lastEmmDir))) {
                DlgRememberPickDir(path, g_lastEmmDir);
                MmeEmmSave(path);
            }
            return TRUE;
        }
        case 40016:
        case 40017:
            DlgObjectMapping(id == 40017);
            return TRUE;
        case IDCANCEL:
            if (g_appliedAssignments) {
                MmeRestoreAssignments(*g_appliedAssignments);
                if (g_mainWindow) {
                    const RECT rect = {0, 0, 1, 1};
                    InvalidateRect(g_mainWindow, &rect, FALSE);
                }
            }
            [[fallthrough]];
        case 40011:
        case IDOK:
            MmeDlgCloseAssignmentDialog();
            return TRUE;
        case 40014:
            DlgDisassembleFlow();
            return TRUE;
        case 40028:
            DlgToggleSkipValidation(dlg);
            return TRUE;
        case kBtnRefresh:
            g_appliedAssignments = MmeCaptureAssignments();
            EnableWindow(GetDlgItem(dlg, kBtnRefresh), FALSE);
            return TRUE;
        default:
            break;
        }
        return TRUE;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wParam;
        UINT count = DragQueryFileA(drop, 0xFFFFFFFF, nullptr, 0);
        if (count != 1) {
            DragFinish(drop);
            MessageBoxA(dlg, "Two or more files cannot be specified.",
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
            DlgLoadSceneMapping(path);
        } else if (_stricmp(ext, ".fx") == 0 || _stricmp(ext, ".fxm") == 0 ||
                   _stricmp(ext, ".fxsub") == 0) {
            DlgAssignEffectFileDirect(path);
        } else {
            MessageBoxA(dlg, "Please specify .fx file or .emm file.",
                        "MikuMikuEffect", MB_ICONERROR);
        }
        return TRUE;
    }
    case WM_DESTROY: {
        DragAcceptFiles(dlg, FALSE);
        if (g_getMessageHook != nullptr) {
            UnhookWindowsHookEx(g_getMessageHook);
            g_getMessageHook = nullptr;
        }
        g_hookDialogHwnd = nullptr;
        if (g_dlgWindow == dlg) {
            g_dlgWindow = nullptr;
        }
        g_appliedAssignments.reset();
        g_rows.clear();
        g_expanded.clear();
        g_lastModelOrder.clear();
        g_offscreenTabs.clear();
        return 0;
    }
    default:
        break;
    }
    // Unhandled messages return FALSE so the dialog manager performs its
    // default processing (nonclient hit-testing, the menu bar, navigation).
    return 0;
}

} // namespace

std::wstring MmeDlgSubsetRowLabel(const ModelData& model, int subset, bool english)
{
    // FUN_18003FFF0: use the constructor's +0xa0/+0xc0 name
    // vectors, prepend the subset index, and insert with LVM_INSERTITEMW.
    const auto& names = english ? model.materialNamesEn() : model.materialNamesJp();
    const std::wstring index = std::to_wstring(subset);
    const std::wstring& name = names.at(static_cast<size_t>(subset));
    std::wstring label = subset == model.materialCount() - 1 ? L"  `-- " : L"  |-- ";
    label += index + L": ";
    label += name.empty() ? (english ? L"subset" : L"\u6750\u8cea") + index : name;
    return label;
}

HWND MmeDlgCreateAssignmentDialog(HINSTANCE instance, HWND owner)
{
    if (!g_dlgWindow)
        g_dlgWindow = CreateDialogParamA(instance, MAKEINTRESOURCEA(IDD_MME_MAPPING), owner,
                                         MmeAssignmentDlgProc, 0);
    return g_dlgWindow;
}

void MmeDlgOpenAssignmentDialog()
{
    if (HWND dialog = MmeDlgCreateAssignmentDialog(g_hInst, GetMMDMainWindow())) {
        ShowWindow(dialog, SW_SHOW);
        UpdateWindow(dialog);
        SetFocus(dialog);
    }
}

void MmeDlgCloseAssignmentDialog()
{
    if (g_dlgWindow != nullptr) {
        HWND dlg = g_dlgWindow;
        g_dlgWindow = nullptr;
        g_hookDialogHwnd = nullptr;
        DestroyWindow(dlg);
    }
}

void MmeDlgForgetModel(ModelData* model)
{
    if (!g_dlgWindow || !model)
        return;
    if (g_appliedAssignments)
        MmeForgetAssignments(*g_appliedAssignments, model->objectId());
    g_expanded.erase(model);
    DlgSyncTabs();
    DlgRebuildList(true);
}

void MmeDlgRefreshAssignments(bool refreshEffects)
{
    if (g_dlgWindow == nullptr) {
        return;
    }
    const bool tabsChanged = DlgSyncTabs();
    if (DlgOrderedModels() != g_lastModelOrder) {
        DlgRebuildList(true);
    } else if (tabsChanged || refreshEffects) {
        DlgRefreshTexts();
        DlgSyncSelectionState();
    }
}

} // namespace mme
