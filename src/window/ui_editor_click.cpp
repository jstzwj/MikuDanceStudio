// Timeline, track list and interpolation curve mouse input.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../model/bone_edit_history.hpp"

#include "timeline_selection.hpp"
#include "slider_position.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

static int FrameColumnFromDelta(int v) {
    return v / kTimelineFrameColumnWidth;
}

static int TrackRowFromDelta(int v) {
    return v / kTimelineTrackRowHeight;
}

static mdl::ModelRecord* ActiveModel(MMDApp* app) {
    return app->SelectedModel();
}

static mdl::ModelRecord* ModelAtSlot(MMDApp* app, std::size_t slot) {
    return app->ModelSlot(static_cast<int>(slot));
}

static void BeginTimelineDrag(MMDApp* app, int x, int y, HWND hwnd) {
    app->SelectionBoxDragging() = 1;
    app->SelectionBoxAnchorX() = x - 6;
    app->SelectionBoxAnchorY() = y - 145;
    if (app->TimelineSelectionChanged()) {
        app->ReleaseTimelineSelectionRecords();
        if (app->CameraMode()) {
            CollectGlobalTimelineSelection(*app);
        } else if (auto* model = app->SelectedModel()) {
            const mdl::ModelKeySelection selection(*model);
            SnapshotBoneKeys(*model, app->CurrentFrame(), selection.bones, hwnd);
            CollectModelTimelineSelection(*app, selection);
        }
    }

    PanelPaint(app);
    app->ClearTimelineRange();
    SelectionReeval(app);
}

// ---- HandleLButtonDown region helpers ------------------------------------

// One S5a display-mode cell toggle - the 15-line branch body that the four
// per-band blocks (0x4473DA-0x4479BB: rigid/joint/IK/morph) repeat
// verbatim.  selected != 0: shift clears it, a plain click only marks the
// stats dirty; selected == 0: a plain click first clears all selection
// bitmaps, a shift-click sets it without the clear.
static void ToggleTimelineCell(MMDApp* app, bool shiftActive, std::uint8_t& selected) {
    if (selected != 0) {
        if (shiftActive)
            selected = 0;
        else
            app->TimelineSelectionChanged() = 1;
    } else if (!shiftActive) {
        ClearGlobalTimelineKeySelection(*app);
        selected = 1;
    } else {
        selected = 1;
    }
}

// S5a band table: the four structurally identical band toggles differ only
// in {y-range, row-hit table, track array}, so they collapse into the
// bands[] loop in HandleLButtonDown_TimelineAreaHit.  The y-ranges are
// disjoint and contiguous ([0xA0, 0xD8) in 14px steps), so at most one
// entry matches - the same one-block-executes invariant as the original
// if-chain.  The fifth band (accessory 2D grid, y >= 0xD8) has its own
// index math and stays separate.
struct TimelineBandHit {
    int yMin;
    int yMax;
    const std::int32_t* rowHits; // state.rowHitBand0..3
    std::uint8_t& (*keySelected)(MMDApp*, int);
};

static std::uint8_t& CameraKeySelected(MMDApp* app, int i) {
    return app->CameraKeys()[i].selected;
}
static std::uint8_t& LightKeySelected(MMDApp* app, int i) {
    return app->LightKeys()[i].selected;
}
static std::uint8_t& ShadowKeySelected(MMDApp* app, int i) {
    return app->ShadowKeys()[i].selected;
}
static std::uint8_t& GravityKeySelected(MMDApp* app, int i) {
    return app->GravityKeys()[i].selected;
}

// S6 stage-toggle helpers.  The three edit-mode stages (display/morph/bone
// keys, loc_447A4D-0x448EEB) repeat two branch shapes over three key
// families:
//   type > 0 / type == -10 : the allocated-toggle below (6 copies in the
//                            original, differing only in key family/index)
//   type == -1 / type == -2: the timeline-range rows below (4 copies,
//                            morph/bone stages only)
// Both range rows address [type*sizeof(Key), +1] in the key array; -1
// marks the range apply-enabled under shift (else just stats-dirty), -2
// always sets the range and clears the model flags unless shift is held.
// NOTE: unlike the original, the non-shift -1 row evaluates the key-array
// pointer (a pure read of the active-slot table) before branching -
// behaviour is identical.
template <typename KeyT>
static void ToggleModelKeyAllocated(MMDApp* app, KeyT& key, bool shiftActive) {
    if (key.allocated != 0) {
        if (shiftActive)
            key.allocated = 0;
        else
            app->TimelineSelectionChanged() = 1;
    } else if (shiftActive) {
        key.allocated = 1;
    } else {
        ClearModelTimelineKeySelection(*app);
        key.allocated = 1;
    }
}

// ---- S2 (VA 0x446B01-0x446B9C): margin column (X in (4,20)) ---------------
// Row-type display toggle, edit mode only; entered with the row gates
// already checked.  Row index = (y-0xA0)/14 (magic 0x92492493, sar 3); row
// type byte at model+0x2DC0 indexes a 0x65-stride table (model+0x26D0)
// whose flag at +0x64 is toggled.
static void HandleLButtonDown_MarginColumnToggle(MMDApp* app, std::int32_t y) {
    if (app->CameraMode() == 0) { // 760 (0x2F8)
        mdl::ModelRecord* model = app->SelectedModel();
        if (model == nullptr)
            return;
        const std::int32_t type =
            static_cast<std::int8_t>(model->boneListRowType[TrackRowFromDelta(y - 0xA0)]);
        if (type > 0) {
            mdl::DisplayGroup& frame = model->displayGroups[type];
            frame.flags = (frame.flags == 0) ? 1 : 0; // cmp/setz toggle
            RebuildTimelineTrackPanel(app);           // 0x42F1E0
        }
    }
    return;
}

// ---- S3+S4 (VA 0x446BA1-0x44738F): name column (X in (20,95]) --------------
// Bone/morph row selection; entered with the row gates already checked.
// Edit mode selects the clicked row (row table model+0x2E88, morph
// rows encoded as -1-index, -999 = empty row) and dispatches the
// row-type handlers (model+0x2DC0 byte); display mode goes to the S4
// sub-branch below.
static void HandleLButtonDown_NameColumnHit(MMDApp* app, HWND hwnd, std::int32_t y) {
    if (app->CameraMode() != 0) { // 760 (0x2F8)
        // ---- S4: display-mode name column sub-branch (loc_44719F) ---
        if (!app->ShiftModifierActive()) {
            // clear the accessory-row selection flag of all 255 accessory
            // slots (the original walks it unrolled, five 4-byte pointers
            // per 0x14 step; on x64 the pointer array is indexed directly
            // through AccessorySlot)
            for (int i = 0; i < 255; ++i) {
                mdl::AccessoryRecord* accessory =
                    static_cast<mdl::AccessoryRecord*>(app->AccessorySlot(i));
                if (accessory != nullptr)
                    accessory->rowSelected = 0;
            }
            app->ClearGlobalTimelineTrackSelection(); // 0xA03E4..0xA03E7
        }
        // loc_447210: column-band toggles (band selected by this+8) - four
        // isomorphic {y-range, global-track} blocks merged into the table
        // below; the y-ranges are disjoint/contiguous ([0xA0, 0xD8) in 14px
        // steps), so at most one entry matches, exactly like the original
        // if-chain.
        static const struct {
            int yMin, yMax;
            GlobalTimelineTrack track;
        } kColumnBands[4] = {
            {0xA0, 0xAE, GlobalTimelineTrack::Camera},     // bone band
            {0xAE, 0xBC, GlobalTimelineTrack::Light},      // morph band
            {0xBC, 0xCA, GlobalTimelineTrack::SelfShadow}, // IK band
            {0xCA, 0xD8, GlobalTimelineTrack::Gravity},    // rigid band
        };
        for (const auto& band : kColumnBands) {
            if (y >= band.yMin && y < band.yMax) {
                app->GlobalTrackSelected(band.track) =
                    app->GlobalTrackSelected(band.track) == 0 ? 1 : 0;
                RebuildTimelineTrackPanel(app);
                return;
            }
        }
        { // accessory rows (y >= 0xD8)
            const std::int32_t jrow = TrackRowFromDelta(y - 0xD8);
            const std::int32_t jidx = app->state.jointLineMap[jrow];
            if (jidx >= 0) {
                mdl::AccessoryRecord* accessory =
                    static_cast<mdl::AccessoryRecord*>(app->AccessorySlot(jidx));
                if (accessory->rowSelected != 0) {
                    accessory->rowSelected = 0;
                    RebuildTimelineTrackPanel(app);
                    InvalidateSelectionReadouts(app);
                } else {
                    accessory->rowSelected = 1;
                    app->state.selectedAccessorySlot = static_cast<std::uint8_t>(jidx);
                    RebuildTimelineTrackPanel(app);
                    SendMessageA(GetDlgItem(hwnd, panel::kAccessoryCombo), CB_SETCURSEL,
                                 accessory->order, 0);
                    SyncAccessoryEditPanel(app);
                    InvalidateSelectionReadouts(app);
                }
            } else {
                InvalidateSelectionReadouts(app);
            }
            return;
        }
    }

    // ---- edit-mode name column: clear stale selection state ---------
    // (0x446BC7-0x446C8A)
    if (ActiveModel(app) == nullptr)
        return;
    if (!app->ShiftModifierActive()) {
        mdl::ModelRecord* m0 = ActiveModel(app);
        const std::int32_t boneCount = m0->boneCount;
        for (int i = 0; i < boneCount; ++i) {
            mdl::ModelRecord* mm = ActiveModel(app);
            mm->boneSelection[i] = 0;
        }
        for (int i = 0; i < static_cast<int>(m0->facialFrameCount); ++i) {
            mdl::ModelRecord* mm = ActiveModel(app);
            mm->displayFrames[i].selected = 0;
        }
        ActiveModel(app)->displayKeyframesPresent = 0;
    }

    // loc_446C8A: row lookup + selection toggle
    {
        mdl::ModelRecord* m = ActiveModel(app);
        const std::int32_t row = TrackRowFromDelta(y - 0xA0);
        const std::int32_t idx = m->boneListRowRecord[row];
        if (idx >= 0) {
            unsigned char* p = m->boneSelection + idx;
            if (*p != 0) {
                *p = 0;
            } else {
                *p = 1;
                m->selectedBone = idx;
            }
            // via 0x44702D
        } else if (idx != -999) { // 0xFFFFFC19 is an empty row, not a morph.
            const std::int32_t want = -1 - idx;
            const std::int32_t morphCount = static_cast<std::int32_t>(m->facialFrameCount);
            int i = 0;
            for (; i < morphCount; ++i) {
                if (m->displayFrames[i].targetIndex == want)
                    break;
            }
            if (i < morphCount) {
                // Morph row found: toggle its selection, then synchronize the
                // matching morph panel by name and current value.
                mdl::FrameGroup& faceRec = m->displayFrames[i];
                if (faceRec.selected != 0) {
                    faceRec.selected = 0;
                    // via 0x44702D
                } else {
                    faceRec.selected = 1;
                    const std::int32_t morphIndex = faceRec.targetIndex;
                    auto& morph = m->morphs[morphIndex];
                    const auto panel = morph.panel;
                    HWND hCombo = nullptr, hSpin = nullptr, hText = nullptr;
                    switch (panel) { // 0x446D99-0x446E77
                    case mikudancestudio::mdl::MorphPanel::eyebrow:
                        hCombo = GetDlgItem(hwnd, panel::kMorphCombo0);
                        hSpin = GetDlgItem(hwnd, panel::kMorphSlider0);
                        hText = GetDlgItem(hwnd, panel::kMorphEdit0);
                        break;
                    case mikudancestudio::mdl::MorphPanel::eye:
                        hCombo = GetDlgItem(hwnd, panel::kMorphCombo1);
                        hSpin = GetDlgItem(hwnd, panel::kMorphSlider1);
                        hText = GetDlgItem(hwnd, panel::kMorphEdit1);
                        break;
                    case mikudancestudio::mdl::MorphPanel::mouth:
                        hCombo = GetDlgItem(hwnd, panel::kMorphCombo2);
                        hSpin = GetDlgItem(hwnd, panel::kMorphSlider2);
                        hText = GetDlgItem(hwnd, panel::kMorphEdit2);
                        break;
                    case mikudancestudio::mdl::MorphPanel::other:
                        hCombo = GetDlgItem(hwnd, panel::kMorphCombo3);
                        hSpin = GetDlgItem(hwnd, panel::kMorphSlider3);
                        hText = GetDlgItem(hwnd, panel::kMorphEdit3);
                        break;
                        // default: original falls through with stale stack
                        // handles; nullptr here is the safe equivalent.
                    }
                    // Preserve the active morph separately for each panel.
                    const auto panelIndex = static_cast<unsigned>(panel) - 1;
                    m->selectedMorphs[panelIndex] = morphIndex;
                    // sync the combo cursor with the morph name
                    // (CB_GETCOUNT 0x146 / CB_GETLBTEXT 0x148 / CB_SETCURSEL
                    // 0x14E, 0x446EC0-0x446FAE)
                    const LRESULT count = SendMessageA(hCombo, CB_GETCOUNT, 0, 0);
                    char nameBuf[0x64];
                    for (LONG i2 = 0; i2 < count; ++i2) {
                        SendMessageA(hCombo, CB_GETLBTEXT, i2, reinterpret_cast<LPARAM>(nameBuf));
                        if (std::strcmp(nameBuf, morph.name) == 0 || std::strcmp(nameBuf, morph.nameEn) == 0) {
                            SendMessageA(hCombo, CB_SETCURSEL, i2, 0);
                        }
                    }
                    const float weight = m->morphs[m->selectedMorphs[panelIndex]].value;
                    SendMessageA(hSpin, TBM_SETPOS, TRUE, SliderPositionInHundredths(weight));
                    char valBuf[0x64];
                    sprintf_s(valBuf, 0x64u, "%5.4f", static_cast<double>(weight));
                    SetWindowTextA(hText, valBuf);
                }
            }
        }
    }

    // x86 0x44702D / x64 RVA 0x3A29C: refresh the cached name column
    // after every selection change, before dispatching the header toggles.
    RebuildTimelineTrackPanel(app);

    // loc_447034: row-type dispatch after selection (entry point for
    // the selection paths above)
    {
        mdl::ModelRecord* m = ActiveModel(app);
        const std::int32_t type =
            static_cast<std::int8_t>(m->boneListRowType[TrackRowFromDelta(y - 0xA0)]);
        if (type == 1) {
            m->displayKeyframesPresent = (m->displayKeyframesPresent == 0) ? 1 : 0; // setz
            RebuildTimelineTrackPanel(app);
            InvalidateSelectionReadouts(app);
            return;
        }
        if (type == 2) {
            for (int i = 0; i < static_cast<int>(m->facialFrameCount); ++i) {
                mdl::FrameGroup& face = m->displayFrames[i];
                face.selected = (face.selected == 0) ? 1 : 0;
            }
            RebuildTimelineTrackPanel(app);
            InvalidateSelectionReadouts(app);
            return;
        }
        if (type <= 0) { // jle loc_447384
            InvalidateSelectionReadouts(app);
            return;
        }
        // Rigid-group rows (x86 0x4470FA..0x44718A / x64 0x7FF7CB45A379..):
        // walk the 46-byte (0x2E) FrameGroup records at model+0x26D8, and
        // for each record whose type byte (record+0x28, read signed like
        // the original movsx) matches the clicked row type, toggle the
        // selection flag of the bone named by the uint16 at record+0x2A.
        for (int i = 0; i < static_cast<int>(m->displayBoneCount); ++i) {
            mdl::FrameGroup& rigid = m->displayBones[i];
            if (static_cast<std::int8_t>(rigid.groupIndex) == type) {
                const std::int32_t boneIdx = rigid.targetIndex;
                unsigned char* p = m->boneSelection + boneIdx;
                if (*p != 0)
                    *p = 0;
                else
                    *p = 1;
            }
        }
        RebuildTimelineTrackPanel(app);
        InvalidateSelectionReadouts(app);
        return;
    }
}

static void HandleLButtonDown_TimelineAreaHit(MMDApp* app, HWND hwnd, std::int32_t x,
                                              std::int32_t y) {
    if (app->PlaybackActive() != 0)
        return;
    app->TimelineSelectionChanged() = 0;
    if (app->CameraMode() != 0) { // 760 (0x2F8)
        // ---- S5a: display-mode selection columns --------------------
        // (0x4473DA-0x4479BB) band selected by this+8, row by
        // (x-100)/13 (magic 0x4EC4EC4F, sar 2).  Selection indices are
        // latched into locals (rigid/joint/ik/morph); when none of the
        // five bands hit and mode != 3 the four selection bitmaps are
        // cleared wholesale (0x447990-0x447A48).
        const std::int32_t rowD = FrameColumnFromDelta(x - kTimelineFirstFrameX);
        std::int32_t bandIdx = -1;    // var_194 / hWnd var / var_198 / wParam var
        std::int32_t joint2dIdx = -1; // var_18C
        const bool shiftActive = app->ShiftModifierActive();
        // four isomorphic band toggles (0x4473DA-0x4479BB), table-driven:
        // rigid/joint/IK/morph differ only in {y-range, row-hit table,
        // track array}.  At most one band matches; the shared bandIdx latch
        // therefore equals the original four latches all staying -1.
        const TimelineBandHit bands[4] = {
            {0xA0, 0xAE, app->state.rowHitBand0, CameraKeySelected},  // rigid
            {0xAE, 0xBC, app->state.rowHitBand1, LightKeySelected},   // joint
            {0xBC, 0xCA, app->state.rowHitBand2, ShadowKeySelected},  // IK
            {0xCA, 0xD8, app->state.rowHitBand3, GravityKeySelected}, // morph
        };
        for (const TimelineBandHit& band : bands) {
            if (y < band.yMin || y >= band.yMax)
                continue;
            bandIdx = band.rowHits[rowD];
            if (bandIdx >= 0)
                ToggleTimelineCell(app, shiftActive, band.keySelected(app, bandIdx));
        }
        if (y >= 0xD8) { // joint 2D band
            const std::int32_t jrow = TrackRowFromDelta(y - 0xD8);
            const std::int32_t slotIdx = app->state.jointLineMap[jrow];
            const std::int32_t col = FrameColumnFromDelta(x - kTimelineFirstFrameX);
            joint2dIdx = app->state.rowHitAcc[col * 0xC8 + jrow];
            if (joint2dIdx >= 0) {
                ToggleTimelineCell(app, shiftActive,
                                   app->AccessoryKeys(slotIdx)[joint2dIdx].selected);
            }
        }
        // loc_447990: no band hit at all -> wholesale bitmap clear
        if (bandIdx == -1 && joint2dIdx == -1 && !shiftActive) {
            ClearGlobalTimelineKeySelection(*app);
        }
        BeginTimelineDrag(app, x, y, hwnd);
        return;
    }
    // ---- S6: edit-mode generic selection chain (loc_447A4D-0x448EEB)
    // Three 2D-table row-type stages (app+0x4EB84 -> IK-type flags,
    // app+0x27A84 -> morph-type flags, app+0x984 -> bone-type flags),
    // each toggling one flag of the active model; the shared
    // selection-change point (loc_448EEB) runs the selection stats.
    else {
        if (ActiveModel(app) == nullptr)
            return;
        const bool shiftActive = app->ShiftModifierActive();
        const std::int32_t column = FrameColumnFromDelta(x - kTimelineFirstFrameX);
        const std::int32_t row = TrackRowFromDelta(y - 0xA0);
        const std::int32_t row2d = column * 0xC8 + row;
        // stage 1 (loc_447A4D): IK-type flags, model+0x26E8 0x1C-stride
        // records with flag at +0x14
        const std::int32_t ikType = app->state.rowHitIk[row2d];
        if (ikType > 0) {
            ToggleModelKeyAllocated(app, ActiveModel(app)->displayKeys[ikType], shiftActive);
        } else if (ikType == -10) { // loc_447CD9 (row 0)
            ToggleModelKeyAllocated(app, ActiveModel(app)->displayKeys[0], shiftActive);
        }
        // stage 2 (loc_447F03): morph-type flags, model+0x26E4
        // 0x14-stride records with flag at +0x10
        const std::int32_t morphType = app->state.rowHitMorph[row2d];
        if (morphType > 0) {
            ToggleModelKeyAllocated(app, ActiveModel(app)->morphKeys[morphType], shiftActive);
        } else if (morphType == -10) { // loc_448189 (row 0)
            ToggleModelKeyAllocated(app, ActiveModel(app)->morphKeys[0], shiftActive);
        } else if (morphType == -1) { // loc_4483B8
            StageModelTimelineRangeCell(*app, morphType, column, row, shiftActive);
        } else if (morphType == -2) { // loc_4483F1
            StageModelTimelineRangeCell(*app, morphType, column, row, shiftActive);
        }
        // stage 3 (loc_4485FB): bone-type flags, model+0x26E0 0x3C flag
        // stride with flag at +0x38
        const std::int32_t boneType = app->state.rowHitBone[row2d];
        if (boneType > 0) {
            ToggleModelKeyAllocated(app, ActiveModel(app)->boneKeys[boneType], shiftActive);
        } else if (boneType == -10) { // loc_448889 (row 0)
            ToggleModelKeyAllocated(app, ActiveModel(app)->boneKeys[0], shiftActive);
        } else if (boneType == -1) { // loc_448AB8
            StageModelTimelineRangeCell(*app, boneType, column, row, shiftActive);
        } else if (boneType == -2) { // loc_448AF1
            StageModelTimelineRangeCell(*app, boneType, column, row, shiftActive);
        }
        // loc_448CFB: none of the three stages hit -> wholesale
        // active-model flag clear (unless mode == 3)
        if (ikType == 0 && morphType == 0 && boneType == 0 && !shiftActive)
            ClearModelTimelineKeySelection(*app);
        BeginTimelineDrag(app, x, y, hwnd);
        return;
    }
}

// ---- S7b (VA 0x44A855-0x44A97D): interpolation control-point hits ------------
// First control point: X in (9DA05+3, 9DA05+13), Y in (9DA06+bottom-0x8C,
// 9DA06+bottom-0x82), gated on byte 9DA04; keyframe insert (0x4A1510)
// + row marker 0x9DA09 = 1.  Second control point: same with 9DA07/9DA08, marker 2.
// A miss in both rects falls through to the caller's tail (loc_44A97E).
static void HandleLButtonDown_InterpolationControlPointHit(MMDApp* app, std::int32_t x,
                                                           std::int32_t y, std::int32_t bottom) {
    const std::int32_t firstY =
        static_cast<std::int8_t>(app->state.interpCurveControlCache[1]) + bottom;
    const std::int32_t firstX = static_cast<std::int8_t>(app->state.interpCurveControlCache[0]);
    if (x < firstX + 0xD && x > firstX + 3 && y > firstY - 0x8C && y < firstY - 0x82 &&
        app->state.interpCurveUniformFound != 0) {
        if (app->PlaybackActive() != 0)
            return;
        mdl::ModelRecord* m = ActiveModel(app);
        if (m != nullptr) {
            // original: sub_4A1510(ecx = model, frame = app+0x980)
            SnapshotSelectedKeysForUndo(m, app->state.currentFrame);
        }
        app->DraggedInterpolationPoint() = InterpolationControlPoint::First;
        return;
    }
    const std::int32_t secondY =
        static_cast<std::int8_t>(app->state.interpCurveControlCache[3]) + bottom;
    const std::int32_t secondX = static_cast<std::int8_t>(app->state.interpCurveControlCache[2]);
    if (x < secondX + 0xD && x > secondX + 3 && y > secondY - 0x8C && y < secondY - 0x82 &&
        app->state.interpCurveUniformFound != 0) {
        if (app->PlaybackActive() != 0)
            return;
        mdl::ModelRecord* m = ActiveModel(app);
        if (m != nullptr) {
            SnapshotSelectedKeysForUndo(m, app->state.currentFrame);
        }
        app->DraggedInterpolationPoint() = InterpolationControlPoint::Second;
        return;
    }
}

void HandleLButtonDown(MMDApp* app) {
    // ---- S1: guard 0xA0274 + client rect + early-out gate ------------
    // (0x446A70-0x446B00) region dispatch follows; each branch returns
    // straight to the shared tail (loc_44A980).
    if (app->FullscreenMode() != 0)
        return; // loc_44A980

    const HWND hwnd = static_cast<HWND>(app->state.hwnd); // 657080
    RECT rc;
    GetClientRect(hwnd, &rc);
    const std::int32_t y = app->MouseY();
    const std::int32_t x = app->MouseX();
    const std::int32_t sidebar = app->SidebarWidth();

    // early-out: click in the left panel header strip - this+0xC8 = 1,
    // this+0xA442C = 0, then shared tail.  Gates (eval order as in the
    // original): y <= bottom-0x9E(158) && x <= sidebar+6 &&
    // [0xA0D38]==0 && sidebar <= x.
    if (y <= rc.bottom - 0x9E && x <= sidebar + 6 && app->FloatingWindow() == nullptr &&
        sidebar <= x) {
        app->SidebarResizeDragging() = 1;
        app->WindowLayoutReady() = 0;
        return;
    }
    // row gates used by every region below (0x446B01-0x446B3A):
    //   var_1A0 = y < bottom - 0xF8 (248) ; var_190 = y > 0xA0 (160)
    const bool rowGateY = y > 0xA0 && y < rc.bottom - 0xF8;

    // ---- S2: margin column (X in (4,20)): row-type display toggle
    if (rowGateY && x > 4 && x < 0x14) {
        HandleLButtonDown_MarginColumnToggle(app, y);
        return;
    }

    // ---- S3: name column (X in (20,95]): bone/morph row selection
    if (rowGateY && x > 0x14 && x <= 0x5F) {
        HandleLButtonDown_NameColumnHit(app, hwnd, y);
        return;
    }

    // ---- S5: main area (X in (95, sidebar-18) && row gates) --------------
    // (0x447390-0x447A4C) gate fail reaches the header/control-point tests.
    if (rowGateY && x > 0x5F && x < sidebar - 0x12) {
        HandleLButtonDown_TimelineAreaHit(app, hwnd, x, y);
        return;
    }

    // ---- S7: header strip (y in (144,160))
    if (x < sidebar - 0x12 && y > 0x90 && y < 0xA0 && x > 0x64) {
        if (!app->PlaybackActive()) {
            app->CameraAttachmentTransformSuppressed() = 0;
            SeekTimelineAtX(app, x);
        }
        return;
    }

    // ---- S7b: interpolation control points
    HandleLButtonDown_InterpolationControlPointHit(app, x, y, rc.bottom);
}

} // namespace mikudancestudio
