#pragma once

#include <cstdint>

namespace mikudancestudio::vmd {

inline constexpr char kVersion1[30] = "Vocaloid Motion Data file";
inline constexpr char kVersion2[30] = "Vocaloid Motion Data 0002";
inline constexpr char kCameraLightName[] = "\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6\x96\xbe";
inline constexpr int kCameraControlOrder[] = {0, 2, 1, 3};

// VMD stores little-endian scalars without alignment padding.
#pragma pack(push, 1)
struct BoneFrame {
    char name[15];
    std::uint32_t frame;
    float position[3];
    float rotation[4];
    std::uint8_t interpolation[4][16];

    bool PhysicsDisabled() const {
        return interpolation[0][2] == 0x63 && interpolation[0][3] == 0x0f;
    }
    void SetPhysicsDisabled(bool disabled) {
        interpolation[0][2] = disabled ? 0x63 : 0;
        interpolation[0][3] = disabled ? 0x0f : 0;
    }
};

struct MorphFrame {
    char name[15];
    std::uint32_t frame;
    float value;
};

struct CameraPose {
    std::uint32_t frame;
    float distance;
    float eye[3];
    float target[3];
};

struct CameraFrameV1 {
    CameraPose pose;
    std::uint8_t interpolation[4];
};

struct CameraFrame {
    CameraPose pose;
    std::uint8_t interpolation[6][4];
    std::int32_t fov;
    std::uint8_t perspective;
};

struct LightFrame {
    std::uint32_t frame;
    float color[3];
    float direction[3];
};

struct ShadowFrame {
    std::uint32_t frame;
    std::uint8_t mode;
    float distance;
};

struct DisplayFrame {
    std::uint32_t frame;
    std::uint8_t visible;
    std::uint32_t ikCount;
};
#pragma pack(pop)

static_assert(sizeof(BoneFrame) == 111);
static_assert(sizeof(MorphFrame) == 23);
static_assert(sizeof(CameraFrameV1) == 36);
static_assert(sizeof(CameraFrame) == 61);
static_assert(sizeof(LightFrame) == 28);
static_assert(sizeof(ShadowFrame) == 9);
static_assert(sizeof(DisplayFrame) == 9);

} // namespace mikudancestudio::vmd
