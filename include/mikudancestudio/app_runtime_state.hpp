// Process-local application state, shared by the x86 and x64 builds.
// These objects have native C++ layouts and are never read or written as PMM records.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/clipboard_layout.hpp"
#include "mikudancestudio/dialog_order_arrays.hpp"
#include "mikudancestudio/path_workspace.hpp"
#include "mikudancestudio/subrecord_layout.hpp"
#include "mikudancestudio/openni_api.hpp"

namespace mikudancestudio {

namespace mdl {
struct BoneOrderEntry;
}

struct NumericInputValues {
    float position[3]{};
    float rotation[3]{};
    float distance = 0.0f;
};

struct PhysicsEditorState {
    static constexpr int capacity = sizeof(void*) == 8 ? 100000 : 10000;
    std::vector<mdl::RigidRecord> bodies;
    std::vector<mdl::JointRecord> joints;
    mdl::RigidRecord copiedBody{};
    mdl::JointRecord copiedJoint{};

    void ReleaseRecords() {
        std::vector<mdl::RigidRecord>().swap(bodies);
        std::vector<mdl::JointRecord>().swap(joints);
    }
};

struct DialogRuntimeState {
    HWND englishNames = nullptr;
    HWND gravity = nullptr;
    HWND edgeThickness = nullptr;
    // The original shares this handle between frame-copy and physics editing.
    HWND frameCopyOrPhysics = nullptr;
    WNDPROC edgeThicknessEdit = nullptr;
    WNDPROC englishNameEdit = nullptr;
    WNDPROC frameCopyEdit = nullptr;
    WNDPROC gravityEdit = nullptr;
    WNDPROC originalEdit = nullptr;
    WNDPROC originalTrackbar = nullptr;
    std::int32_t englishNameComboCursor[3]{};
    NumericInputValues numericInput;
    std::int32_t morphFrameShift = 0;
    std::int32_t blinkStartFrame = 0;
    std::int32_t blinkEndFrame = 0;
    std::int32_t frameRangeStartFrame = 0;
    std::int32_t* selectableBoneIndices = nullptr;
    std::uint8_t accessoryApplyGate = 0;
    PhysicsEditorState physics;
    mdl::BoneOrderEntry* selectNavRecords = nullptr;
    DialogOrderArrays orders;
    alignas(float) unsigned char cameraFrameScratch[172]{};
    alignas(void*) unsigned char boneFrameScratch[140]{};
};

// Buffers retain their existing allocators; release through the application
// cleanup paths. Keeping counts and pointers together avoids detached mirrors.
struct ClipboardRuntimeState {
    mdl::BonePoseClipboardRecord* bonePoses = nullptr;
    std::int32_t bonePoseCount = 0;
    mdl::ClipboardSelectionCounts counts{};
    mdl::BoneClipboardRecord* bones = nullptr;
    mdl::MorphClipboardRecord* morphs = nullptr;
    mdl::DisplayClipboardRecord* displays = nullptr;
    mdl::CameraClipboardRecord* cameras = nullptr;
    mdl::LightClipboardRecord* lights = nullptr;
    mdl::ShadowClipboardRecord* shadows = nullptr;
    mdl::GravityClipboardRecord* gravity = nullptr;
    mdl::AccessoryClipboardKey* accessories = nullptr;
};

// Fixed tracks use keyIndex. Accessory keys also need their owning track.
struct TimelineSelectionRecord {
    std::int32_t keyIndex;
    std::int32_t accessoryKeyIndex;
    std::int32_t accessorySlot;
    std::int32_t originalFrame;
};
static_assert(sizeof(TimelineSelectionRecord) == 16);

struct SelectionRuntimeState {
    std::int32_t boxAnchorX = 0;
    std::int32_t boxAnchorY = 0;
    std::int32_t rangeFirstColumn = 0;
    std::int32_t rangeFirstRow = 0;
    std::int32_t rangeLastColumn = 0;
    std::int32_t rangeLastRow = 0;
    std::uint8_t rangeApplyEnabled = 0;
    std::vector<TimelineSelectionRecord> timeline[8];
    // 200 tree/header flags; joint rows also use indices 200..203.
    unsigned char panelRowFlags[204]{};
};

enum class DeviceResetState { Ready, Resetting, Pending };

struct RenderRuntimeState {
    DeviceResetState resetState = DeviceResetState::Ready;
    float lightDirection[3]{};
    D3DLIGHT9 sceneLight{};
    D3DMATRIX lightViewProjection{};
    D3DMATRIX worldViewProjection{};
    D3DMATRIX viewRotation{};
    IDirect3DVertexBuffer9* aviOverlayVertices = nullptr;
    IDirect3DVertexBuffer9* pictureOverlayVertices = nullptr;
};

struct PlatformRuntimeState {
    bool comInitialized = false;
    bool aviInitialized = false;
    void* instance = nullptr;
    OpenNiApi openNi;
    WINDOWPLACEMENT savedPlacement{};
};

struct CaptureRuntimeState {
    wchar_t savePath[256]{};
    wchar_t aviOutputPath[256]{};
    std::int32_t aviCodecSelection = 0;
};

struct AppRuntimeState {
    DialogRuntimeState dialogs;
    ClipboardRuntimeState clipboard;
    SelectionRuntimeState selection;
    RenderRuntimeState render;
    PlatformRuntimeState platform;
    CaptureRuntimeState capture;
    PathResolutionWorkspace paths{};
    std::uint8_t accessoryTrackActive[mdl::kAccessorySlotCount]{};
};

} // namespace mikudancestudio
