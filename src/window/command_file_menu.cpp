#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"
#include "window_commands.hpp"
#include "mikudancestudio/version.hpp"
#include "mikudancestudio/dialog_resources.h"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

#include "dialog_scaffold.hpp"
#include "frame_clipboard.hpp"
#include "panel_input.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio {

// ---------------------------------------------------------------------------
// No offset-style app-state accesses remain in this file.  The one
// file-local offset below is a MODEL-object field (not app state),
// reached through model pointer arithmetic.
// ---------------------------------------------------------------------------
// D3D wrapper fields (the 0x1D574 render subsystem object reached via
// app->Renderer(); layout in d3d_wrapper.hpp): stereoEnabled (+0x1D566,
// stereo-3D gate byte), maxTextureWidth/maxTextureHeight (+0x1D568/+0x1D56C,
// D3DCAPS9 caps).

// ---------------------------------------------------------------------------
// Japanese strings, byte-exact Shift-JIS as in the binary.
// ---------------------------------------------------------------------------
// 0x52FC88: "Delete unused points" (delete-unused-frame caption, 0xDE)
static const char kCaptionDelUnusedJp[] = "\x95\x73\x97\x76"                 // unused
                                          "\x83\x7C\x83\x43\x83\x93\x83\x67" // ポイント
                                          "\x82\xCC\x8D\xED\x8F\x9C";        // delete
// 0x52FB60: "Delete lip frames" (delete-lip-frame caption, 0xE2)
static const char kCaptionDelLipJp[] =
    "\x83\x8A\x83\x62\x83\x76\x83\x74\x83\x8C\x81\x5B\x83\x80" // リップフレーム
    "\x8D\xED\x8F\x9C";                                        // delete
// 0x52FB08: "Delete all lip frames.\nMorph-frame changes cannot be undone.\n\nAre you sure?"
static const char kMsgDelLipJp[] =
    "\x83\x8A\x83\x62\x83\x76\x82\xCC"                                  // リップの
    "\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"                          // フレームを
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"        // delete all
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"                  // morph frames
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"                                  // changes
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"      // cannot be undone
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48"; // よろしいですか？
// 0x52FA58: "Delete all eye frames.\nMorph-frame changes cannot be undone.\n\nAre you sure?"
static const char kMsgDelEyesJp[] =
    "\x96\xDA\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"          // eye frames
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"        // delete all
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"                  // morph frames
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"                                  // changes
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"      // cannot be undone
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48"; // よろしいですか？
// 0x52F9A8: "Delete all eyebrow frames.\nMorph-frame changes cannot be undone.\n\nAre you sure?"
static const char kMsgDelEyebrowJp[] =
    "\x82\xDC\x82\xE4\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"  // まゆのフレームを
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"        // delete all
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"                  // morph frames
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"                                  // changes
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"      // cannot be undone
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48"; // よろしいですか？
// 0x52FAAC: "New" - the original reuses this string as the JP caption
// of the delete-eyes / delete-eyebrow confirmations (shared constant).
static const char kCaptionNewJp[] = "\x90\x56\x8B\x4B\x8D\xEC\x90\xAC"; // New
// 0x52F900: "This model has no 'blink' morph, so\nautomatic blinking is unavailable"
static const char kMsgNoBlinkMorphJp[] =
    "\x82\xB1\x82\xCC\x83\x82\x83\x66\x83\x8B\x82\xCC\x95\x5C\x8F\xEE\x82\xC9"
    "\x81\x68\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x81\x68\x82\xAA\x82\xC8\x82\xA2"
    "\x88\xD7\n\x8E\xA9\x93\xAE\x83\x8A\x83\x62\x83\x76\x83\x56\x83\x93\x83\x4E"
    "\x82\xCD\x82\xC5\x82\xAB\x82\xDC\x82\xB9\x82\xF1";
// 0x52A570: "Register random blinks"
static const char kCaptionRegBlinkJp[] =
    "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x83\x89\x83\x93\x83\x5F\x83\x80\x93\x6F\x98\x5E";
// 0x52F8A0: "Add blinks" (blink-count report caption)
static const char kCaptionBlinkCntJp[] = "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x92\xC7\x89\xC1";
// x64 0x7FF7CB54EB38 (x86 0x52FC9C): "Deleted %d points" - the
// delete-unused-frames report format (case 222, JP branch of
// "%d point was deleted.").
static const char kFmtPointsDeletedJp[] = "%d"
                                          "\x8C\xC2"                          // item count
                                          "\x82\xCC"                          // の
                                          "\x83\x7C\x83\x43\x83\x93\x83\x67"  // ポイント
                                          "\x82\xF0"                          // を
                                          "\x8D\xED\x8F\x9C"                  // deleted
                                          "\x82\xB5\x82\xDC\x82\xB5\x82\xBD"; // しました
// x64 0x7FF7CB54EF80 (x86 0x52F8B0): "Added %d blinks" - the
// random-blink-registration report format (case 227, JP branch of
// "%d blinking is registerd").
static const char kFmtBlinksAddedJp[] = "%d"
                                        "\x89\xF1"                          // occurrence count
                                        "\x82\xCC"                          // の
                                        "\x82\xDC\x82\xCE\x82\xBD\x82\xAB"  // まばたき
                                        "\x82\xF0"                          // を
                                        "\x92\xC7\x89\xC1"                  // added
                                        "\x82\xB5\x82\xDC\x82\xB5\x82\xBD"; // しました
// 0x52F99C: "まばたき" + NULs - the blink-morph name compared by 9 bytes.
static const char kNameMabataki[] = "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x00\x00\x00\x00";
// 0x530A88: "Paste to another copy destination" (case 250 caption)
static const char kCaptionPasteJp[] = "\x95\xCA\xCC\xDA\xB0\xD1\x82\xD6\xCD\xDF\xB0\xBD\xC4";
// 0x5309A0: accessary paste confirmation (case 250)
static const char kMsgPasteAccJp[] =
    "\x8C\xBB\x8D\xDD\x83\x52\x83\x73\x81\x5B\x97\xCC\x88\xE6\x82\xC9"
    "\x8A\x69\x94\x5B\x82\xB3\x82\xEA\x82\xC4\x82\xA2\x82\xE9"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xF0\n"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x96\xBC\x82\xF0\x96\xB3"
    "\x8E\x8B\x82\xB5\x82\xC4\x91\x80\x8D\xEC\x91\xCE\x8F\xDB"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n\n"
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";
// 0x5308C8: bone paste confirmation (case 250)
static const char kMsgPasteBoneJp[] =
    "\x8C\xBB\x8D\xDD\x83\x52\x83\x73\x81\x5B\x97\xCC\x88\xE6\x82\xC9"
    "\x8A\x69\x94\x5B\x82\xB3\x82\xEA\x82\xC4\x82\xA2\x82\xE9"
    "\x83\x74\x83\x8C\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xF0"
    "\x83\x7B\x81\x5B\x83\x93\x96\xBC\x82\xF0\x96\xB3\x8E\x8B\x82\xB5"
    "\x82\xC4\n\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x7B\x81\x5B\x83\x93"
    "\x28\x89\xE6\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6\x29"
    "\x82\xF0\x91\x49\x91\xF0\x82\xB5\x82\xC4\n\x8D\xED\x8F\x9C\x82\xB5"
    "\x82\xDC\x82\xB7\n\n\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7"
    "\x82\xA9\x81\x48";
// 0x530878 / 0x530834: "Select the target accessory/bone (shown at the upper left of the screen)"
static const char kMsgSelectAccJp[] =
    "\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x41\x83\x4E\x83\x5A\x83\x54"
    "\x83\x8A\x28\x89\xE6\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6"
    "\x29\x82\xF0\x91\x49\x91\xF0\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";
static const char kMsgSelectBoneJp[] =
    "\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x7B\x81\x5B\x83\x93\x28\x89\xE6"
    "\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6\x29\x82\xF0\x91\x49"
    "\x91\xF0\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";

// 0x52B834: "The size exceeds what this PC can handle" (canvas-size dialog
// "too big for your PC!" JP text, 0x40ECE0; x64 0x7FF7CB54F9E8 is
// byte-identical)
static const char kMsgCanvasTooBigJp[] = "\x82\xB1\x82\xCC\x50\x43\x82\xC5" // このPCで
                                         "\x8F\x88\x97\x9D\x82\xC5\x82\xAB" // can handle
                                         "\x82\xE9\x91\xE5\x82\xAB\x82\xB3" // size
                                         "\x82\xF0\x92\xB4\x82\xA6\x82\xC4" // exceeds
                                         "\x82\xA2\x82\xDC\x82\xB7";        // います
// 0x52B884: "End frame is smaller than start frame" (AVI end<start JP
// text, 0x40F2F0).  The bytes mix SJIS kanji with half-width katakana
// (ﾌﾚｰﾑ = CC DA B0 D1) exactly as stored in the binary - copied verbatim.
static const char kMsgEndLessJp[] = "\x98\x5E\x89\xE6"         // end
                                    "\x8F\x49\x97\xB9"         // ﾌﾚｰﾑ (JIS X 0212 form of フレーム)
                                    "\xCC\xDA\xB0\xD1"         // ﾌﾚｰﾑ (half-width)
                                    "\x82\xAA"                 // が
                                    "\x98\x5E\x89\xE6"         // end
                                    "\x8A\x4A\x8E\x6E"         // start
                                    "\xCC\xDA\xB0\xD1"         // ﾌﾚｰﾑ (half-width)
                                    "\x82\xE6\x82\xE8\x82\xE0" // よりも
                                    "\x8F\xAC\x82\xB3\x82\xA2\x82\xC5\x82\xB7"; // is smaller
// 0x52B784: "Camera" / 0x52D390: "Lighting" / 0x52D398: "Self-shadow" /
// 0x52D3A4: "Gravity" - accessory-type combo entries of the modal dialog
// (0x44CA40), sent as wide strings (SendMessageW).
static const wchar_t kAccTypeCameraJp[] = L"\x30AB\x30E1\x30E9";           // カメラ
static const wchar_t kAccTypeLightJp[] = L"\x7167\x660E";                  // lighting
static const wchar_t kAccTypeSelfShadowJp[] = L"\x30BB\x30EB\x30D5\x5F71"; // self-shadow
static const wchar_t kAccTypeGravityJp[] = L"\x91CD\x529B";                // gravity

// 0x529679: the original's "Locale" label - a zero-initialised string blob,
// so the canvas "too big" MessageBox caption is EMPTY (the original pushes
// this address directly as lpCaption).
static const char kEmptyCaption[] = "";

void LayoutViewportPanels(MMDApp* app);

namespace {

void RefreshMorphFrames(MMDApp& app, mdl::ModelRecord& model) {
    SeekModelFrame(model, app.CurrentFrame(), app.PlaybackPhysicsMode());
    RefreshFrameSelection(app);
    app.SceneModified() = 1;
}

void ClearMorphKey(mdl::MorphKey& key) {
    key.frame = 0;
    key.previous = 0;
    key.next = 0;
    key.value = 0.0f;
    key.allocated = 0;
}

void ShiftMouthFrames(mdl::ModelRecord& model, std::int32_t offset) {
    for (std::uint32_t morph = 0; morph < model.morphCount; ++morph) {
        if (model.morphs[morph].panel != mdl::MorphPanel::mouth)
            continue;

        auto& head = model.morphKeys[morph];
        auto next = head.next;
        while (next != 0) {
            auto& key = model.morphKeys[next];
            next = key.next;
            if (&key == &head)
                continue;
            key.frame += static_cast<std::uint32_t>(offset);
            if (static_cast<std::int32_t>(key.frame) <= 0) {
                head.next = next;
                ClearMorphKey(key);
            }
        }
    }
}

void PurgeMorphFrames(mdl::ModelRecord& model, mdl::MorphPanel panel) {
    for (std::uint32_t morph = 0; morph < model.morphCount; ++morph) {
        if (model.morphs[morph].panel != panel)
            continue;

        std::uint32_t slot = morph;
        do {
            auto& key = model.morphKeys[slot];
            slot = key.next;
            ClearMorphKey(key);
        } while (slot != 0);
    }
}

} // namespace

void ApplyCameraFrameScaleAdd(MMDApp* app, HWND hDlg);          // VA 0x0043DAD0 (misc_dialogs.cpp)
void BuildAccessoryOrderArray(MMDApp* app, int count);          // VA 0x00439C90
void ApplyAccessorySettingsDialog(MMDApp* app, int count, HWND hDlg);            // VA 0x00439D00
LRESULT __stdcall GroundShadowColorEditSubclassProc(HWND, UINT, WPARAM, LPARAM); // VA 0x0040F730

// VA 0x0040ECE0 - screen-size dialog proc (template caption "screen size" /
// change output image size; case 212, tpl 0x28D/0x25F).
// WM_INITDIALOG: topmost, edits 0x26D/0x26E pre-filled with "%3d" of
// app+0xA08D4/0xA08D8 (render w/h), focus + select-all on 0x26D.  OK: atol
// both edits; when either exceeds the D3D wrapper caps (maxTextureWidth/
// maxTextureHeight, +0x1D568/+0x1D56C) a "too big for your PC!" MessageBox (EN/JP) with an
// EMPTY caption (the original pushes the zero-initialised blob at
// 0x529679) is shown; otherwise the values land in app+0xA08D4/0xA08D8 and
// EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall ScreenSizeDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                    LPARAM lParam) { // VA 0x0040ECE0
    MMDApp* app = g_Block;
    (void)lParam;
    char text[0x100];
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        sprintf_s(text, 0x100, "%3d", app->RenderWidth());
        PrefillEdit(hDlg, panel::kScreenWidthEdit, text);
        sprintf_s(text, 0x100, "%3d", app->RenderHeight());
        PrefillEdit(hDlg, panel::kScreenHeightEdit, text);
        SelectAllEdit(hDlg, panel::kScreenWidthEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) { // IDOK
            const int w = ReadIntFromEdit(hDlg, panel::kScreenWidthEdit);
            const int h = ReadIntFromEdit(hDlg, panel::kScreenHeightEdit);
            const D3DRenderer* sub = app->Renderer();
            if (w > sub->maxTextureWidth ||  // 0x1D568
                h > sub->maxTextureHeight) { // 0x1D56C
                MessageBoxA(hDlg,
                            app->EnglishUI() != 0 ? "too big for your PC!" : kMsgCanvasTooBigJp,
                            kEmptyCaption, 0);
            } else {
                app->RenderWidth() = w;
                app->RenderHeight() = h;
                EndDialog(hDlg, IDOK);
            }
        } else if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
        }
    }
    return 0;
}

// VA 0x0040EEF0 - model-offset dialog proc (case 219, tpl 0x28B/0x258).
// WM_INITDIALOG: topmost, edits 0x259/0x25A/0x25B pre-filled "0.0", focus +
// select-all on 0x259.  OK: atof each edit into the model-offset floats
// app+0xA08E4/0xA08E8/0xA08EC and EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall ModelOffsetDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                     LPARAM lParam) { // VA 0x0040EEF0
    MMDApp* app = g_Block;
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        PrefillEdit(hDlg, panel::kBiasXEdit, "0.0");
        PrefillEdit(hDlg, panel::kBiasYEdit, "0.0");
        PrefillEdit(hDlg, panel::kBiasZEdit, "0.0");
        SelectAllEdit(hDlg, panel::kBiasXEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) { // IDOK
            app->state.modelOffsetX = ReadFloatFromEdit(hDlg, panel::kBiasXEdit);
            app->state.modelOffsetY = ReadFloatFromEdit(hDlg, panel::kBiasYEdit);
            app->state.modelOffsetZ = ReadFloatFromEdit(hDlg, panel::kBiasZEdit);
            EndDialog(hDlg, IDOK);
        } else if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
        }
    }
    return 0;
}

// VA 0x0040F0B0 - frame-shift dialog proc (template caption "frame number
// to shift" / number of frames to shift; case 225, tpl 0x28F/
// 0x267).  WM_INITDIALOG: topmost, edit 0x268 pre-filled "0", focus +
// select-all.  OK: app+0xA08F4 = atol(edit 0x268) and EndDialog(1).
// Cancel: EndDialog(2).
INT_PTR __stdcall FrameShiftDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                    LPARAM lParam) { // VA 0x0040F0B0
    MMDApp* app = g_Block;
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        PrefillEdit(hDlg, panel::kShiftFramesEdit, "0");
        SelectAllEdit(hDlg, panel::kShiftFramesEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) { // IDOK
            app->MorphFrameShift() = ReadIntFromEdit(hDlg, panel::kShiftFramesEdit);
            EndDialog(hDlg, IDOK);
        } else if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
        }
    }
    return 0;
}

// VA 0x0040F1E0 - blink-register dialog proc (case 227, tpl 0x290/0x269).
// WM_INITDIALOG: topmost only.  OK: app+0xA08F8/0xA08FC = atol(edits
// 0x26A/0x26B) and EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall BlinkRegisterDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                       LPARAM lParam) { // VA 0x0040F1E0
    MMDApp* app = g_Block;
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) { // IDOK
            app->BlinkStartFrame() = ReadIntFromEdit(hDlg, panel::kBlinkStartEdit);
            app->BlinkEndFrame() = ReadIntFromEdit(hDlg, panel::kBlinkEndEdit);
            EndDialog(hDlg, IDOK);
        } else if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
        }
    }
    return 0;
}

// VA 0x0040F2F0 - AVI-output options dialog proc (case 223, tpl 0x28E/
// 0x260).  WM_INITDIALOG: topmost; edits 0x261/0x262 copy the main-window
// frame edits (0x199/0x19A), 0x263 gets "30", 0x264/0x265 show the render
// size "%5d" and are disabled; checkbox 0x266 is checked when app+0xA06CC
// (else disabled); 0x326/0x327 disabled when the D3D wrapper stereo byte
// (stereoEnabled, +0x1D566) is clear; FillCodecCombo (method of the 0xA06C0 codec obj) fills
// the codec combo 0x274 and the selection is saved to app+0xA0CD8; the
// "test" button 0x2D4 starts disabled.  OK: start/end/fps edits ->
// app+0xA0B00/0xA0B04/0xA0B08, checkboxes -> app+0xA0B0C (0x266),
// app+0xA0D61 (0x326) and app+0xA0D64 (0x327, 1..2); EndDialog(1) only
// when end >= start, else a "WARNING" MessageBox (EN/JP).  Cancel:
// EndDialog(2).  CBN_SELCHANGE on 0x274 -> RebindCodecOnComboChange (codec
// bind) + app+0xA0CD8 update; button 0x2D4 -> ShowCodecConfigDialog (the
// codec's own config dialog + state capture).
INT_PTR __stdcall AviOutDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                LPARAM lParam) { // VA 0x0040F2F0
    MMDApp* app = g_Block;
    char text[0x100];
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        const HWND main = app->MainWindow();
        GetWindowTextA(GetDlgItem(main, panel::kPlayStartFrameEdit), text, 8);
        PrefillEdit(hDlg, panel::kAviStartFrameEdit, text);
        GetWindowTextA(GetDlgItem(main, panel::kPlayStopFrameEdit), text, 8);
        PrefillEdit(hDlg, panel::kAviEndFrameEdit, text);
        PrefillEdit(hDlg, panel::kAviFpsEdit, "30");
        sprintf_s(text, 0x100, "%5d", app->RenderWidth());
        PrefillEdit(hDlg, panel::kAviWidthEdit, text);
        sprintf_s(text, 0x100, "%5d", app->RenderHeight());
        PrefillEdit(hDlg, panel::kAviHeightEdit, text);
        EnableWindow(GetDlgItem(hDlg, panel::kAviWidthEdit), FALSE);
        EnableWindow(GetDlgItem(hDlg, panel::kAviHeightEdit), FALSE);
        if (app->state.waveEnabled != 0) {
            SendMessageA(GetDlgItem(hDlg, panel::kAviWaveCheckbox), BM_SETCHECK, 1, 0);
        } else {
            EnableWindow(GetDlgItem(hDlg, panel::kAviWaveCheckbox), FALSE);
        }
        const D3DRenderer* sub = app->Renderer();
        if (sub->stereoEnabled == 0) { // 0x1D566
            EnableWindow(GetDlgItem(hDlg, panel::kAvi3dVisionCheckbox), FALSE);
            EnableWindow(GetDlgItem(hDlg, panel::kAviLeftHalfCheckbox), FALSE);
        }
        app->AviCodecSelection() = FillCodecCombo(
            app->Recorder(), GetDlgItem(hDlg, panel::kAviCodecCombo), app->EnglishUI());
        EnableWindow(GetDlgItem(hDlg, panel::kAviSettingsButton), FALSE);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) { // IDOK
            app->AviRecordStartFrame() = ReadIntFromEdit(hDlg, panel::kAviStartFrameEdit);
            app->AviRecordEndFrame() = ReadIntFromEdit(hDlg, panel::kAviEndFrameEdit);
            app->AviRecordFps() = ReadFloatFromEdit(hDlg, panel::kAviFpsEdit);
            app->AviIncludeWave() = IsDlgButtonChecked(hDlg, panel::kAviWaveCheckbox) == 1 ? 1 : 0;
            app->AviStereoOutput() =
                IsDlgButtonChecked(hDlg, panel::kAvi3dVisionCheckbox) == 1 ? 1 : 0;
            app->AviStereoWidthMultiplier() =
                (IsDlgButtonChecked(hDlg, panel::kAviLeftHalfCheckbox) != 1) + 1;
            if (!ValidRecordingRate(app->AviRecordFps())) {
                SendDlgItemMessageA(hDlg, panel::kAviFpsEdit, EM_SETSEL, 0, -1);
                SetFocus(GetDlgItem(hDlg, panel::kAviFpsEdit));
                MessageBeep(MB_ICONWARNING);
            } else if (app->AviRecordEndFrame() >= app->AviRecordStartFrame()) {
                EndDialog(hDlg, IDOK);
            } else if (app->EnglishUI() != 0) {
                MessageBoxA(hDlg, "End frame is less than start frame!", "WARNING", 0);
            } else {
                MessageBoxA(hDlg, kMsgEndLessJp, "WARNING", 0);
            }
        } else if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            TeardownDShowGraph(app->Recorder());
            EndDialog(hDlg, IDCANCEL);
        } else if (HIWORD(wParam) == CBN_SELCHANGE) {
            if (reinterpret_cast<HWND>(lParam) == GetDlgItem(hDlg, panel::kAviCodecCombo)) {
                const LRESULT sel =
                    SendMessageA(GetDlgItem(hDlg, panel::kAviCodecCombo), CB_GETCURSEL, 0, 0);
                if (app->AviCodecSelection() != sel) {
                    const auto codec = SendDlgItemMessageA(hDlg, panel::kAviCodecCombo,
                                                           CB_GETITEMDATA, sel, 0);
                    RebindCodecOnComboChange(app->Recorder(), static_cast<int>(codec),
                                             GetDlgItem(hDlg, panel::kAviSettingsButton),
                                             app->EnglishUI());
                    app->AviCodecSelection() = static_cast<std::int32_t>(sel);
                }
            }
        } else if (LOWORD(wParam) == panel::kAviSettingsButton) {
            ShowCodecConfigDialog(app->Recorder(), hDlg);
        }
    }
    return 0;
}

// VA 0x0044D2D0 - camera-frame multiply dialog proc (template caption
// "multiply of camera frame position-angle" / camera-frame position/angle correction; case 242,
// tpl 0x291/0x26F).
// WM_INITDIALOG: topmost; the 8 scale/edit pairs 0x2AE..0x2BD are
// pre-filled ("1.0" on the even ids, "0.0" on the odd ids), focus +
// select-all on 0x2AE.  OK: ApplyCameraFrameScaleAdd (0x43DAD0, in
// misc_dialogs.cpp; reads the 16 edits into the camera frame transform
// scale/offset) then EndDialog(1).
// Cancel: EndDialog(2).
INT_PTR __stdcall CameraFrameMultiplyDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                             LPARAM lParam) { // VA 0x0044D2D0
    MMDApp* app = g_Block;
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        for (int i = 0; i < 16; i += 2) {
            PrefillEdit(hDlg, panel::kCamMulPosXScaleEdit + i, "1.0");
        }
        for (int j = 0; j < 16; j += 2) {
            PrefillEdit(hDlg, panel::kCamMulPosXOffsetEdit + j, "0.0");
        }
        SelectAllEdit(hDlg, panel::kCamMulPosXScaleEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) {            // IDOK
            ApplyCameraFrameScaleAdd(app, hDlg); // 0x43DAD0
            EndDialog(hDlg, IDOK);
            return 0;
        }
        if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
            return 0;
        }
    }
    return 0;
}

int GroundShadowSliderPosition(float intensity) {
#if defined(_M_X64)
    return static_cast<int>(intensity * 100.0f);
#else
    return static_cast<int>(intensity * 100.0);
#endif
}

// VA 0x0042DFF0 - modeless ground-shadow-color dialog proc (template caption
// "ground shadow color" / ground shadow color settings; case 248, tpl 0x292/
// 0x270).  WM_INITDIALOG: topmost; the value edit 0x272 is subclassed
// (old wndproc saved to app+0xA0B18, new proc sub_40F730) and filled with
// "%3.2f" of the scale float app+0xA0BF0; the trackbar 0x271 gets range
// 0..200, a tic every 100 and position (int)(value*100).  WM_COMMAND
// IDCANCEL: DestroyWindow + app+0xA0B14=0 (returns 1).  WM_HSCROLL:
// app+0xA0D6C=1, the four app+0xA0BF0..0xA0BFC floats take
// TBM_GETPOS/100.0 and the edit is refreshed (returns 1).
INT_PTR __stdcall GroundShadowColorDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                           LPARAM lParam) { // VA 0x0042DFF0
    MMDApp* app = g_Block;
    (void)lParam;
    char text[0x100];
    switch (msg) {
    case WM_INITDIALOG:
        MakeDialogTopmostIfRequested(app, hDlg);
        app->GroundShadowColorEditProc() = reinterpret_cast<WNDPROC>(
            GetWindowLongPtrA(GetDlgItem(hDlg, panel::kGroundShadowEdit), GWLP_WNDPROC));
        SetWindowLongPtrA(GetDlgItem(hDlg, panel::kGroundShadowEdit), GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(GroundShadowColorEditSubclassProc));
        sprintf_s(text, 0x100, "%3.2f", app->ProjectedShadowAmbientIntensity());
        PrefillEdit(hDlg, panel::kGroundShadowEdit, text);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETRANGEMIN, 0, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETRANGEMAX, 0, 200);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETTICFREQ, 0x64, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETPOS, 1,
                     static_cast<LPARAM>(GroundShadowSliderPosition(app->ProjectedShadowAmbientIntensity())));
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL) { // IDCANCEL
            DestroyWindow(hDlg);
            app->GroundShadowColorDialog() = 0;
            return 1;
        }
        break;
    case WM_HSCROLL: {
        app->state.messageSeen = 1; // flag set first
        const int position = static_cast<int>(
            SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_GETPOS, 0, 0));
#if defined(_M_X64)
        const float intensity = static_cast<float>(position) / 100.0f;
#else
        const float intensity = static_cast<float>(position / 100.0);
#endif
        app->SetProjectedShadowAmbient(intensity);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowEdit), EM_SETSEL, 0,
                     GetWindowTextLengthA(GetDlgItem(hDlg, panel::kGroundShadowEdit)));
        sprintf_s(text, 0x100, "%3.2f", intensity);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowEdit), EM_REPLACESEL, 0, (LPARAM)text);
        return 1;
    }
    }
    return 0;
}

// Port of the original file-scope global at 0x545934: accessory/effect list
// count captured at WM_INITDIALOG (CB_GETCOUNT of the main combo 0x1D7).
// The original global is only ever touched by sub_44CA40, so a file-local
// static is behaviourally identical.
static int g_accOrderCount = 0;

// VA 0x0044CA40 - modal accessory-order dialog proc (case 249, tpl 0x293/
// 0x273).  WM_INITDIALOG: topmost; the main-window accessory combo 0x1D7
// is copied into the dialog list 0x274 (CB_GETCOUNT/CB_GETLBTEXT ->
// LB_ADDSTRING), BuildAccessoryOrderArray rebuilds the 32-bit slot-index array
// (4*count bytes on both architectures), the count edit 0x27B shows app+0xA0B20 ("%d") and the list
// selection is cleared (-1).
//   0x276/0x277 (up/down): the selected item is swapped with its neighbour
//      in the listbox AND the order array.
//   0x278 (OK): count edit -> app+0xA0B20, ApplyAccessorySettingsDialog commits the reorder,
//      the main combo 0x1D7 is rebuilt from the list, the type combo 0x1B2
//      gets the four fixed entries ("camera"/"light"/"s shadow"/"grav" EN,
//      wide JP equivalents) plus every item of 0x1D7, EndDialog(1) and the
//      order array is freed.  IDCANCEL(2): EndDialog(2) + free.
//   633: rename - when the focus is not on edit 0x27B, the text of edit
//      0x275 replaces the selected list item (cancelled when the selection
//      is out of range or the edit is empty).
//   CBN_SELCHANGE on 0x274: edit 0x275 shows the selected item's text.
//   EN_CHANGE on 0x27B: the count is clamped to [0..count] (text rewritten
//      only when clamped) and the list selection reflects it (-1 when out
//      of range).
INT_PTR __stdcall AccessorySettingsDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                           LPARAM lParam) { // VA 0x0044CA40
    MMDApp* app = g_Block;
    char text[0x100];
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        const HWND main = app->MainWindow();
        g_accOrderCount = static_cast<int>(
            SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0));
        app->DialogOrders().accessoryIndices.reset(
            new std::int32_t[static_cast<std::size_t>(g_accOrderCount)]);
        for (int i = 0; i < g_accOrderCount; ++i) {
            SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT, i, (LPARAM)text);
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_ADDSTRING, 0, (LPARAM)text);
        }
        BuildAccessoryOrderArray(app, g_accOrderCount);
        sprintf_s(text, 0x64, "%d", app->state.accessoryRenderSplitOrder);
        SetWindowTextA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text);
        SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL, 0xFFFFFFFF, 0);
        return 0;
    }
    if (msg != WM_COMMAND) {
        return 0;
    }
    if (LOWORD(wParam) != panel::kAccessoryRenameButton) {
        switch (LOWORD(wParam)) {
        case panel::kOrderUpButton: { // move up
            const LRESULT sel =
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETCURSEL, 0, 0);
            if (sel >= 1) {
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, sel, (LPARAM)text);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_DELETESTRING, sel, 0);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_INSERTSTRING, sel - 1,
                             (LPARAM)text);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL, sel - 1, 0);
                app->DialogOrders().SwapAccessories(sel - 1, sel);
            }
            return 0;
        }
        case panel::kOrderDownButton: { // move down
            const LRESULT sel =
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETCURSEL, 0, 0);
            if (sel != -1 && sel < g_accOrderCount - 1) {
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, sel, (LPARAM)text);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_DELETESTRING, sel, 0);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_INSERTSTRING, sel + 1,
                             (LPARAM)text);
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL, sel + 1, 0);
                app->DialogOrders().SwapAccessories(sel + 1, sel);
            }
            return 0;
        }
        case panel::kDialogOkButton: { // OK: commit the new order
            app->state.accessoryRenderSplitOrder =
                ReadIntFromEdit(hDlg, panel::kAccessoryOrderEdit, 256);
            ApplyAccessorySettingsDialog(app, g_accOrderCount, hDlg);
            const HWND main = app->MainWindow();
            SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_RESETCONTENT, 0, 0);
            for (int j = 0; j < g_accOrderCount; ++j) {
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, j, (LPARAM)text);
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_ADDSTRING, 0,
                             (LPARAM)text);
            }
            SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_SETCURSEL, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_RESETCONTENT, 0, 0);
            if (app->EnglishUI() != 0) {
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM) "camera");
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM) "light");
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM) "s shadow");
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM) "grav");
            } else {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeCameraJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeLightJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeSelfShadowJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeGravityJp);
            }
            char buf[100];
            const LRESULT n =
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0);
            for (LRESULT k = 0; k < n; ++k) {
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT, k,
                             (LPARAM)buf);
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)buf);
            }
            SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_SETCURSEL, 0, 0);
            EndDialog(hDlg, IDOK);
            app->DialogOrders().accessoryIndices.reset();
            return 0;
        }
        case IDCANCEL: // IDCANCEL
            EndDialog(hDlg, IDCANCEL);
            app->DialogOrders().accessoryIndices.reset();
            return 0;
        }
        if (HIWORD(wParam) == LBN_SELCHANGE) {
            const LRESULT sel =
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETCURSEL, 0, 0);
            if (sel >= 0) {
                SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, sel, (LPARAM)text);
                SendMessageA(GetDlgItem(hDlg, panel::kAccessoryNameEdit), EM_SETSEL, 0,
                             GetWindowTextLengthA(GetDlgItem(hDlg, panel::kAccessoryNameEdit)));
                SendMessageA(GetDlgItem(hDlg, panel::kAccessoryNameEdit), EM_REPLACESEL, 0,
                             (LPARAM)text);
            }
            return 0;
        }
        if (reinterpret_cast<HWND>(lParam) != GetDlgItem(hDlg, panel::kAccessoryOrderEdit) ||
            HIWORD(wParam) != EN_CHANGE) {
            return 0;
        }
        {
            GetWindowTextA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text, 256);
            int orderIdx = atol(text);
            if (orderIdx > 0) {
                if (orderIdx > g_accOrderCount) {
                    orderIdx = g_accOrderCount;
                    sprintf_s(text, 0x64, "%d", g_accOrderCount);
                    SetWindowTextA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text);
                    SendMessageA(
                        GetDlgItem(hDlg, panel::kAccessoryOrderEdit), EM_SETSEL, 0,
                        GetWindowTextLengthA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit)));
                }
            } else {
                orderIdx = 0;
                sprintf_s(text, 0x64, "%d", 0);
                SetWindowTextA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text);
                SendMessageA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), EM_SETSEL, 0,
                             GetWindowTextLengthA(GetDlgItem(hDlg, panel::kAccessoryOrderEdit)));
            }
            const bool below = orderIdx < g_accOrderCount;
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL,
                         below ? static_cast<WPARAM>(orderIdx) : static_cast<WPARAM>(0xFFFFFFFF),
                         0);
        }
        return 0;
    }
    // LOWORD == 633: rename the selected list item from edit 0x275 (the
    // original's IDCANCEL id - the dialog never closes on it).
    if (GetFocus() != GetDlgItem(hDlg, panel::kAccessoryOrderEdit)) {
        const LRESULT sel =
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETCURSEL, 0, 0);
        GetWindowTextA(GetDlgItem(hDlg, panel::kAccessoryNameEdit), text, 256);
        if (text[0] != 0 && sel < g_accOrderCount && sel >= 0) {
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_DELETESTRING, sel, 0);
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_INSERTSTRING, sel,
                         (LPARAM)text);
            SendMessageA(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL, sel, 0);
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// New unported dependencies of the dialog procs above - kept as in-file
// external-linkage stubs with the call sites intact (stubs.cpp must not be
// touched).  TODO(port): replace with real bodies as the corresponding
// functions are ported.
// ---------------------------------------------------------------------------
// 0x408F20 / 0x409730 / 0x4092A0 (AVI codec combo fill / bind / test) now
// have real bodies in src/app/dshow_record_graph.cpp; the forward
// declarations above are their only in-file reference.
// VA 0x0043DAD0 (camera frame-scale apply) now lives in misc_dialogs.cpp as
// ApplyCameraFrameScaleAdd (x64 sub_7FF7CB4BC330 semantics: float math and
// a kTimelineKeyCapacity-wide scan); the forward declaration above is its
// only in-file reference.
// VA 0x00439C90 - thiscall app method (this = Block): rebuilds the
// accessory order index array (app+0xA0B1C) from the 255 accessory
// objects (table at app+0x9DD70, order byte at obj+1181), then
// 0x42F1E0 + 0x40D070.
void BuildAccessoryOrderArray(MMDApp* app, int count) { // VA 0x00439C90
    // x64 sub_7FF7CB4A96E0 stores DWORD slot indices, not object pointers.
    BuildAccessoryOrderIndices(app->DialogOrders().accessoryIndices.get(), count,
                               [app](int slot) { return app->AccessorySlot(slot); });
    RebuildTimelineTrackPanel(app);   // 0x42F1E0
    InvalidateSelectionReadouts(app); // 0x40D070
}
// VA 0x00439D00 - thiscall app method (this = Block): commits the reorder
// - order byte (obj+1181) and name (obj+568) updated from the dialog list
// 0x274 (LB_GETTEXT per row), the selected-index byte (app+0x9E170) set
// from order[0], SyncAccessoryEditPanel, per-object show-flag sweep (+1196) over the
// 255 accessory slots (51 x 5 unrolled in the original), 0x42F1E0 +
// 0x40D070.
void ApplyAccessorySettingsDialog(MMDApp* app, int count, HWND hDlg) { // VA 0x00439D00
    auto& s = *app;
    const std::int32_t* order = app->DialogOrders().accessoryIndices.get();
    char text[100];
    const HWND list = GetDlgItem(hDlg, panel::kOrderListBox);
    // x64 sub_7FF7CB4A9760 resolves each slot through the accessory table;
    // the selected object is the first slot, never a byte of the object.
    s.SelectedAccessorySlot() = ApplyAccessoryOrderIndices(
        order, count, [app](int slot) { return app->AccessorySlot(slot); },
        [&](int index, mdl::AccessoryRecord& accessory) {
            SendMessageA(list, LB_GETTEXT, index, reinterpret_cast<LPARAM>(text));
            strcpy_s(accessory.name, sizeof(accessory.name), text);
        });
    SyncAccessoryEditPanel(app); // 0x4134E0
    for (int j = 0; j < 255; ++j) {
        mdl::AccessoryRecord* acc = app->AccessorySlot(j);
        if (acc != nullptr)
            acc->rowSelected = 0; // 0x439DC7
    }
    {
        mdl::AccessoryRecord* selected = app->AccessorySlot(s.SelectedAccessorySlot());
        if (selected != nullptr)
            selected->rowSelected = 1; // 0x439E34
    }
    RebuildTimelineTrackPanel(app);   // 0x42F1E0
    InvalidateSelectionReadouts(app); // 0x40D070
}
// VA 0x0040F730 (x64 sub_7FF7CB476D30) - value-edit (0x272) subclass wndproc
// installed by sub_42DFF0's WM_INITDIALOG (SetWindowLongPtrA GWLP_WNDPROC;
// the original proc is first saved to app+0xA0B18).  Only WM_KEYDOWN
// wParam==13 (VK_RETURN) arriving on the edit of the live dialog (guard:
// hWnd == GetDlgItem(app dialog handle, 0x272)) takes the apply path;
// everything else goes to CallWindowProcA with the saved proc.
//   Apply path (disassembly verified):
//     GetWindowTextA(hWnd, buf, 8)  // nMaxCount 8 (lea r8d,[rbx-5] with 13)
//     -> atof -> float v -> the SAME v written to all four RGBA slots
//     (x64 app+0xA1D88..0xA1D94 = the 4-float shadow colour, grayscale
//     brightness, NOT four distinct semantic slots)
//     -> SendMessageA(GetDlgItem(dialog, 0x1CA), TBM_SETPOS, 1,
//                     (int)(v*100.0f))  // constant 0x42C80000 = 100.0f
//     -> return 0 (Enter swallowed).
//   Quirk kept 1:1: the trackbar message targets control 0x1CA (458),
//   which does NOT exist in template 0x292/0x270 (controls are only two
//   statics, edit 0x272 and trackbar 0x271 - verified against the original
//   PE's DLGTEMPLATEEX resources).  GetDlgItem returns NULL and the
//   SendMessage is a no-op: in the original, pressing Enter applies the
//   four floats immediately but does NOT snap the trackbar back; the
//   port's identical templates (res/templates/dialog/dialogs.rc 624/658)
//   reproduce this behaviour exactly.
LRESULT __stdcall GroundShadowColorEditSubclassProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                                    LPARAM lParam) { // VA 0x0040F730
    MMDApp* app = g_Block;
    if (uMsg != WM_KEYDOWN || wParam != 13 || // VK_RETURN
        hWnd != GetDlgItem(app->GroundShadowColorDialog(), panel::kGroundShadowEdit)) {
        return CallWindowProcA(app->GroundShadowColorEditProc(), hWnd, uMsg, wParam, lParam);
    }
    char text[16]; // original stack buffer CHAR[16]
    GetWindowTextA(hWnd, text, 8);
    const float v = static_cast<float>(atof(text));
    app->SetProjectedShadowAmbient(v);
    SendMessageA(GetDlgItem(app->GroundShadowColorDialog(), 0x1CA), TBM_SETPOS, 1,
                 static_cast<LPARAM>(GroundShadowSliderPosition(v)));
    return 0;
}

namespace {

void OffsetRootBones(MMDApp& app) {
    if (app.CameraMode())
        return;
    app.LetterKeyState(LetterKey::B) = 1;
    app.state.enterKeyState = 1;
    const int dialog =
        app.EnglishUI() ? MDS_DLG_CENTER_POSITION_BIAS_EN : MDS_DLG_CENTER_POSITION_BIAS_JP;
    if (DialogBoxParamA(static_cast<HINSTANCE>(app.HInstance()), MAKEINTRESOURCEA(dialog),
                        app.MainWindow(), ModelOffsetDlgProc, 0) == IDCANCEL)
        return;

    auto* model = app.SelectedModel();
    if (!model)
        return;
    SnapshotSelectedKeysForUndo(model, app.CurrentFrame());
    for (std::uint32_t slot = 0; slot < mdl::kBoneKeyCapacity; ++slot) {
        auto& key = model->boneKeys[slot];
        if (!key.allocated)
            continue;
        const auto bone =
            mdl::TrackRoot(model->boneKeys, slot, model->boneCount, mdl::kBoneKeyCapacity);
        if (bone >= model->boneCount || model->boneTable[bone].parent != -1)
            continue;
        key.position[0] += app.state.modelOffsetX;
        key.position[1] += app.state.modelOffsetY;
        key.position[2] += app.state.modelOffsetZ;
    }
    RefreshFrameSelection(app);
    SeekModelFrame(*model, app.CurrentFrame(), app.PlaybackPhysicsMode());
    app.SceneModified() = 1;
    app.PhysicsResetPending() = 1;
}

void DeleteMorphFrames(MMDApp& app, mdl::MorphPanel panel, const char* message,
                       const char* japanese) {
    if (app.CameraMode())
        return;
    app.state.enterKeyState = 1;
    const char* caption = panel == mdl::MorphPanel::mouth ? kCaptionDelLipJp : kCaptionNewJp;
    if (MessageBoxA(app.MainWindow(), app.EnglishUI() ? message : japanese,
                    app.EnglishUI() ? "delete lip frame" : caption,
                    MB_OKCANCEL | MB_TOPMOST) != IDOK)
        return;
    if (auto* model = app.SelectedModel()) {
        PurgeMorphFrames(*model, panel);
        RefreshMorphFrames(app, *model);
    }
}

void RegisterBlinking(MMDApp& app) {
    if (app.CameraMode())
        return;
    auto* model = app.SelectedModel();
    if (!model)
        return;
    std::uint32_t blink = 0;
    while (blink < model->morphCount && std::memcmp(model->morphs[blink].name, kNameMabataki, 9))
        ++blink;
    app.state.enterKeyState = 1;
    if (blink == model->morphCount) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "You cannot register blinking because this model has "
                                      "not facial motion of 'blink'."
                                    : kMsgNoBlinkMorphJp,
                    app.EnglishUI() ? "randomly register blinking" : kCaptionRegBlinkJp,
                    MB_TOPMOST);
        return;
    }
    const int dialog =
        app.EnglishUI() ? MDS_DLG_REGISTER_BLINKING_EN : MDS_DLG_REGISTER_BLINKING_JP;
    if (DialogBoxParamA(static_cast<HINSTANCE>(app.HInstance()), MAKEINTRESOURCEA(dialog),
                        app.MainWindow(), BlinkRegisterDlgProc, 0) == IDCANCEL)
        return;

    model = app.SelectedModel();
    if (!model || blink >= model->morphCount)
        return;
    const auto registerKey = [&](std::uint32_t frame, float weight) {
        model->morphs[blink].value = weight;
        RegisterMorphKeyCurrent(model, blink, frame);
    };
    auto frame = static_cast<std::uint32_t>(app.BlinkStartFrame());
    int count = 0;
    while (frame < static_cast<std::uint32_t>(app.BlinkEndFrame())) {
        const int interval = std::rand() * 230 / RAND_MAX;
        const auto phase = static_cast<std::int8_t>(app.state.blinkPhase);
        if (interval < 90 && phase <= 0) {
            frame += 7;
            app.state.blinkPhase = 3;
        } else if (interval > 50) {
            frame += interval;
            app.state.blinkPhase = static_cast<std::uint8_t>(phase - 1);
        } else {
            continue;
        }
        registerKey(frame, 0.0f);
        registerKey(frame + 2, 1.0f);
        registerKey(frame + 3, 1.0f);
        registerKey(frame + 6, 0.0f);
        ++count;
    }
    if (app.LastRegisteredFrame() < model->maxFrame)
        app.LastRegisteredFrame() = model->maxFrame;
    app.state.enterKeyState = 1;
    char text[256];
    sprintf_s(text, app.EnglishUI() ? "%d blinking is registerd" : kFmtBlinksAddedJp, count);
    MessageBoxA(app.MainWindow(), text, app.EnglishUI() ? "register blinking" : kCaptionBlinkCntJp,
                MB_TOPMOST);
    app.SceneModified() = 1;
}

void RegisterAllMorphFrames(MMDApp& app) {
    if (app.CameraMode())
        return;
    auto* model = app.SelectedModel();
    if (!model)
        return;
    app.SceneModified() = 1;
    mdl::ClearModelKeySelection(*model);
    for (std::uint32_t i = 0; i < model->morphCount; ++i) {
        RegisterMorphKeyCurrent(model, i, app.CurrentFrame());
        if (app.LastRegisteredFrame() < model->maxFrame)
            app.LastRegisteredFrame() = model->maxFrame;
    }
    RefreshMorphFrames(app, *model);
}

void ResetMorphWeights(MMDApp& app) {
    if (app.CameraMode())
        return;
    auto* model = app.SelectedModel();
    if (!model)
        return;
    if (model->morphs) {
        for (std::uint32_t i = 0; i < model->morphCount; ++i)
            model->morphs[i].value = 0.0f;
    }
    for (const auto& row : panel::kMorphRows)
        SetDlgItemTextA(app.MainWindow(), row.weight.edit, "0.00000");
    for (const auto& row : panel::kMorphRows)
        SendDlgItemMessageA(app.MainWindow(), row.weight.slider, TBM_SETPOS, TRUE, 0);
}

void PasteToDifferentTarget(MMDApp& app) {
    app.LetterKeyState(LetterKey::F) = 1;
    const bool accessory = app.CameraMode() != 0;
    const auto& copied = app.ClipboardCounts();
    if (accessory ? !copied.accessories : !copied.bones)
        return;

    const char* message = accessory ? kMsgPasteAccJp : kMsgPasteBoneJp;
    if (app.EnglishUI()) {
        message = accessory ? "Trying to paste accessary flame data to difference accessary\n"
                              "which is selected for manipulate.\n\nAre you ok?"
                            : "Trying to paste flame data to difference bone\n"
                              "which is selected for manipulate.\n\nAre you ok?";
    }
    const char* caption = app.EnglishUI() ? "paste to difference flame" : kCaptionPasteJp;
    const UINT flags = app.FloatingWindow() ? MB_TOPMOST : 0;
    if (MessageBoxA(app.MainWindow(), message, caption, MB_OKCANCEL | flags) != IDOK)
        return;

    if (accessory) {
        if (!app.AccessorySlot(app.SelectedAccessorySlot())) {
            MessageBoxA(app.MainWindow(),
                        app.EnglishUI() ? "Please select accessary." : kMsgSelectAccJp, caption,
                        flags);
            return;
        }
    } else {
        const auto* model = app.SelectedModel();
        if (!model || model->selectedBone == -1) {
            MessageBoxA(app.MainWindow(),
                        app.EnglishUI() ? "Please select bone." : kMsgSelectBoneJp, caption, flags);
            return;
        }
    }
    PasteKeyframesToSelectedTarget(&app, app.MainWindow());
}

} // namespace

bool CmdFileMenu(MMDApp* app, HWND hwnd, std::uint16_t id) {
    const auto instance = static_cast<HINSTANCE>(app->HInstance());
    const bool english = app->EnglishUI() != 0;
    switch (id) {
    case MDS_CMD_EXIT:
        app->LetterKeyState(LetterKey::X) = 1;
        SendMessageA(hwnd, WM_CLOSE, 0, 0);
        break;

    case MDS_CMD_ABOUT: {
        app->LetterKeyState(LetterKey::I) = 1;
        app->state.enterKeyState = 1;
        char text[256];
#if defined(_M_X64)
        constexpr auto arch = "(64bitOS Version)";
#else
        constexpr auto arch = "(DirectX9 Version)";
#endif
        const char* author = english ? "Yu Higuchi" : "\x94\xF3\x8C\xFB\x97\x44";
        sprintf_s(text, "MikuDanceStudio Ver.%s\n  %s\n\nprogrammed by %s", kVersion, arch, author);
        const HWND owner = app->FloatingWindow() ? app->FloatingWindow() : hwnd;
        MessageBoxA(owner, text, "About", MB_OK);
        break;
    }

    case MDS_CMD_LOAD_POSE:
        app->LetterKeyState(LetterKey::P) = 1;
        app->state.enterKeyState = 1;
        if (!app->CameraMode())
            files::Open(*app, files::Type::Pose);
        break;
    case MDS_CMD_SAVE_POSE:
        files::SavePose(*app);
        break;
    case MDS_CMD_NEW_PROJECT:
        files::NewProject(*app);
        break;
    case MDS_CMD_OPEN_PROJECT:
        files::OpenProject(*app);
        break;
    case MDS_CMD_LOAD_WAVE:
        app->state.enterKeyState = 1;
        if (CheckDirectSound(*app))
            files::Open(*app, files::Type::Wave);
        break;
    case MDS_CMD_SAVE_PROJECT:
        files::SaveProject(*app);
        break;
    case MDS_CMD_SAVE_PROJECT_AS:
        files::SaveProjectAs(*app);
        break;
    case MDS_CMD_LOAD_MOTION:
        app->state.enterKeyState = 1;
        files::Open(*app, files::Type::Motion);
        break;
    case MDS_CMD_SAVE_MOTION:
        files::SaveMotion(*app);
        break;
    case MDS_CMD_LOAD_BACKGROUND_VIDEO:
        app->LetterKeyState(LetterKey::L) = 1;
        app->state.enterKeyState = 1;
        files::Open(*app, files::Type::Video);
        break;
    case MDS_CMD_LOAD_BACKGROUND_IMAGE:
        app->state.enterKeyState = 1;
        files::Open(*app, files::Type::Picture);
        break;
    case MDS_CMD_SCREEN_SIZE: {
        app->state.enterKeyState = 1;
        const std::intptr_t result = DialogBoxParamA(
            instance, MAKEINTRESOURCEA(english ? MDS_DLG_SCREEN_SIZE_EN : MDS_DLG_SCREEN_SIZE_JP),
            hwnd, ScreenSizeDlgProc, 0);
        if (result == IDCANCEL) {
            break;
        }
        app->SceneModified() = 1;
        RefreshMainWindowViewport(app);
        if (app->state.aviBackgroundEnabled == 1) {
            AviBgOverlayRefresh(app);
        }
        if (app->state.pictureBackgroundEnabled != 0) {
            PicBgOverlayRefresh(app);
        }
        LayoutViewportPanels(app);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    case MDS_CMD_CENTER_POSITION_BIAS:
        OffsetRootBones(*app);
        break;
    case MDS_CMD_DELETE_UNUSED_FRAMES: {
        app->LetterKeyState(LetterKey::D) = 1;
        if (app->CameraMode())
            break;
        auto* model = app->SelectedModel();
        if (!model)
            break;
        const auto deleted = mdl::MarkRedundantModelKeys(*model);

        DeleteMarkedKeyframes(app);
        app->state.enterKeyState = 1;
        char text[256];
        sprintf_s(text, english ? "%d point was deleted." : kFmtPointsDeletedJp, deleted);
        MessageBoxA(hwnd, text, english ? "delete unused frame" : kCaptionDelUnusedJp, MB_TOPMOST);
        app->SceneModified() = 1;
        break;
    }
    case MDS_CMD_LOAD_LIP_SYNC:
        files::Open(*app, files::Type::LipSync);
        break;

    case MDS_CMD_RENDER_VIDEO: {
        app->LetterKeyState(LetterKey::V) = 1;
        app->state.enterKeyState = 1;
        files::Path path;
        if (!files::ChooseOutput(*app, files::Output::Video, path))
            break;
        wcscpy_s(app->AviOutputPath(), _countof(path), path);
        app->state.enterKeyState = 1;
        const std::intptr_t r = DialogBoxParamA(
            instance, MAKEINTRESOURCEA(english ? MDS_DLG_AVI_OUTPUT_EN : MDS_DLG_AVI_OUTPUT_JP),
            hwnd, AviOutDlgProc, 0);
        if (r == IDCANCEL) {
            break;
        }
        if (app->AviStereoOutput() != 0) {
            StartAviRecordFullscreen(app);
        } else {
            StartAviRecordWindow(app);
        }
        break;
    }
    case MDS_CMD_SHIFT_MOUTH_FRAMES: {
        if (app->CameraMode() != 0) {
            break;
        }
        app->state.enterKeyState = 1;
        const std::intptr_t r = DialogBoxParamA(
            instance, MAKEINTRESOURCEA(english ? MDS_DLG_FRAME_SHIFT_EN : MDS_DLG_FRAME_SHIFT_JP),
            hwnd, FrameShiftDlgProc, 0);
        if (r == IDCANCEL) {
            break;
        }
        if (auto* model = app->SelectedModel()) {
            ShiftMouthFrames(*model, app->MorphFrameShift());
            RefreshMorphFrames(*app, *model);
        }
        break;
    }
    case MDS_CMD_DELETE_MOUTH_FRAMES:
        DeleteMorphFrames(
            *app, mdl::MorphPanel::mouth,
            "Trying to delete all lip frame.\nYou cannot undo this oparation.\n\nAre you OK?",
            kMsgDelLipJp);
        break;
    case MDS_CMD_DELETE_EYE_FRAMES:
        DeleteMorphFrames(
            *app, mdl::MorphPanel::eye,
            "Trying to delete all eyes frame.\nYou cannot undo this oparation.\n\nAre you OK?",
            kMsgDelEyesJp);
        break;
    case MDS_CMD_DELETE_EYEBROW_FRAMES:
        DeleteMorphFrames(
            *app, mdl::MorphPanel::eyebrow,
            "Trying to delete all eyebrow frame.\nYou cannot undo this oparation.\n\nAre you OK?",
            kMsgDelEyebrowJp);
        break;
    case MDS_CMD_REGISTER_BLINKING:
        RegisterBlinking(*app);
        break;
    case MDS_CMD_REGISTER_ALL_MORPH_FRAMES:
        RegisterAllMorphFrames(*app);
        break;
    case MDS_CMD_RESET_MORPHS:
        ResetMorphWeights(*app);
        break;
    case MDS_CMD_PASTE_AT_DIFFERENT_FRAME:
        PasteToDifferentTarget(*app);
        break;
    case MDS_CMD_MULTIPLY_CAMERA_FRAMES: {
        app->LetterKeyState(LetterKey::G) = 1;
        if (app->CameraMode() == 0) {
            break;
        }
        app->state.enterKeyState = 1;
        DialogBoxParamA(instance,
                        MAKEINTRESOURCEA(english ? MDS_DLG_CAMERA_FRAME_MULTIPLY_EN
                                                 : MDS_DLG_CAMERA_FRAME_MULTIPLY_JP),
                        hwnd, CameraFrameMultiplyDlgProc, 0);
        break;
    }
    case MDS_CMD_GROUND_SHADOW_COLOR: {
        app->LetterKeyState(LetterKey::X) = 1;
        if (app->GroundShadowColorDialog() != 0) {
            break;
        }
        HWND dlg = CreateDialogParamA(instance,
                                      MAKEINTRESOURCEA(english ? MDS_DLG_GROUND_SHADOW_COLOR_EN
                                                               : MDS_DLG_GROUND_SHADOW_COLOR_JP),
                                      hwnd, GroundShadowColorDlgProc, 0);
        app->GroundShadowColorDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }

    case MDS_CMD_ACCESSORY_SETTINGS: {
        app->LetterKeyState(LetterKey::S) = 1;
        app->state.enterKeyState = 1;
        DialogBoxParamA(
            instance,
            MAKEINTRESOURCEA(english ? MDS_DLG_ACCESSORY_ORDER_EN : MDS_DLG_ACCESSORY_ORDER_JP),
            hwnd, AccessorySettingsDlgProc, 0);
        break;
    }

    default:
        return false;
    }
    return true;
}

} // namespace mikudancestudio
