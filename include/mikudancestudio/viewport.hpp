#pragma once

#include <cstdint>

namespace mikudancestudio {

enum class ViewportCoordinates : std::int32_t { Local, World, Accessory };

enum class BoneAxisRows : std::uint32_t {
    Both = 0,
    Rotation = 1,
    Translation = 2,
    Disabled = 3,
};

constexpr bool RotationEnabled(BoneAxisRows rows) {
    return rows == BoneAxisRows::Both || rows == BoneAxisRows::Rotation;
}

constexpr bool TranslationEnabled(BoneAxisRows rows) {
    return rows == BoneAxisRows::Both || rows == BoneAxisRows::Translation;
}

enum class ViewportEditMode : std::int32_t {
    Bone = 0,
    BoneBox = 1,
    None = 2,
    Rotate = 3,
    Move = 4,
    ToolDrag = 5,
};

enum class ViewportDragMode : std::int32_t {
    None = 0,
    ViewAxisRotateX = 1,
    ViewAxisRotateY = 2,
    ViewAxisRotateZ = 3,
    AxisRotateX = 4,
    AxisRotateY = 5,
    AxisRotateZ = 6,
    BoneMoveHorizontal = 7,
    BoneMoveVertical = 8,
    BoneMoveScreenPlane = 9,
    AxisMoveX = 10,
    AxisMoveY = 11,
    AxisMoveZ = 12,
    CameraAdjustX = 13,
    CameraAdjustY = 14,
    CameraAdjustZ = 15,
    AngleAdjustX = 16,
    AngleAdjustY = 17,
    AngleAdjustZ = 18,
};

enum class ViewportToolAction : std::int32_t {
    None = 0,
    CameraZoom = 1,
    CameraPan = 2,
    BoneRotateHorizontal = 3,
    BoneRotateVertical = 4,
    BoneRotateRing = 5,
    BoneMoveHorizontalHandle = 6,
    BoneMoveVerticalHandle = 7,
    BoneMovePlaneHandle = 8,
    AxisRotateX = 9,
    AxisRotateY = 10,
    AxisRotateZ = 11,
    AxisMoveX = 12,
    AxisMoveY = 13,
    AxisMoveZ = 14,
    CameraAdjustX = 15,
    CameraAdjustY = 16,
    CameraAdjustZ = 17,
    AngleAdjustX = 18,
    AngleAdjustY = 19,
    AngleAdjustZ = 20,
    CycleCoordinateSystem = 21,
};

// The model and camera panels share these six button positions.
struct ViewportAxisButton {
    int column;
    bool rotation;
    ViewportToolAction modelTool;
    ViewportToolAction cameraTool;
    ViewportDragMode modelDrag;
    ViewportDragMode cameraDrag;

    bool Matches(ViewportToolAction tool) const { return tool == modelTool || tool == cameraTool; }
};

inline constexpr ViewportAxisButton kViewportAxisButtons[] = {
    {0, true, ViewportToolAction::AxisRotateX, ViewportToolAction::AngleAdjustX,
     ViewportDragMode::AxisRotateX, ViewportDragMode::AngleAdjustX},
    {1, true, ViewportToolAction::AxisRotateY, ViewportToolAction::AngleAdjustY,
     ViewportDragMode::AxisRotateY, ViewportDragMode::AngleAdjustY},
    {2, true, ViewportToolAction::AxisRotateZ, ViewportToolAction::AngleAdjustZ,
     ViewportDragMode::AxisRotateZ, ViewportDragMode::AngleAdjustZ},
    {0, false, ViewportToolAction::AxisMoveX, ViewportToolAction::CameraAdjustX,
     ViewportDragMode::AxisMoveX, ViewportDragMode::CameraAdjustX},
    {1, false, ViewportToolAction::AxisMoveY, ViewportToolAction::CameraAdjustY,
     ViewportDragMode::AxisMoveY, ViewportDragMode::CameraAdjustY},
    {2, false, ViewportToolAction::AxisMoveZ, ViewportToolAction::CameraAdjustZ,
     ViewportDragMode::AxisMoveZ, ViewportDragMode::CameraAdjustZ},
};

} // namespace mikudancestudio
