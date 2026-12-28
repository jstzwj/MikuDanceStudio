#pragma once

#include <cstdint>
#include <cstring>
#include <iterator>

#include "mikudancestudio/clipboard_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "../model/global_key_values.hpp"

namespace mikudancestudio::vmd {

inline constexpr char kVersion1[30] = "Vocaloid Motion Data file";
inline constexpr char kVersion2[30] = "Vocaloid Motion Data 0002";
inline constexpr char kCameraLightName[] = "\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6\x96\xbe";
inline constexpr std::size_t kTargetNameLength = 20;
inline constexpr std::size_t kLegacyTargetNameLength = 10;
inline constexpr std::uint32_t kMaxIkStates = 10000;

// Version, target and bone name successively replace the beginning of this buffer.
struct Header {
    char text[sizeof kVersion2]{};

    bool Legacy() const { return std::strncmp(text, kVersion1, sizeof text) == 0; }
    bool Current() const { return std::strncmp(text, kVersion2, sizeof text) == 0; }
    static Header CameraTarget() {
        // The bytes following the camera name belong to the version string.
        Header header;
        std::memcpy(header.text, kVersion2, sizeof header.text);
        std::memcpy(header.text, kCameraLightName, sizeof kCameraLightName);
        return header;
    }
    void CopyBoneName(char (&destination)[30], const char (&name)[15]) const {
        // A full-width bone name inherits the unmodified suffix of the target.
        std::memcpy(destination, text, sizeof text);
        CopyName(destination, name);
    }
    static void CopyName(char (&destination)[30], const char (&name)[15]) {
        std::memcpy(destination, name, sizeof name);
        destination[sizeof destination - 1] = '\0';
        destination[std::strcspn(destination, "\n")] = '\0';
    }
};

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
    void DecodeControls(std::uint8_t (&controls)[16]) const {
        for (std::size_t channel = 0; channel < std::size(interpolation); ++channel)
            for (std::size_t point = 0; point < 4; ++point)
                controls[point * 4 + channel] = interpolation[channel][point * 4];
    }
    void EncodeControls(const std::uint8_t (&controls)[16], bool disabled) {
        // The shifted rows end in the low bytes of the exported X coordinate.
        for (std::size_t channel = 0; channel < std::size(interpolation); ++channel) {
            auto& row = interpolation[channel];
            const auto count = sizeof row - channel;
            std::memcpy(row, controls + channel, count);
            std::memcpy(row + count, position, channel);
        }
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

struct CameraFrame {
    CameraPose pose;
    std::uint8_t interpolation[6][4];
    std::int32_t fov;
    std::uint8_t perspective;

    // The file groups coordinates by axis. The editor groups them by control point.
    static constexpr int controlOrder[] = {0, 2, 1, 3};

    mdl::CameraClipboardRecord ToKey() const {
        mdl::CameraClipboardRecord key{};
        key.frame = pose.frame;
        key.distance = pose.distance;
        std::memcpy(key.eye, pose.eye, sizeof key.eye);
        std::memcpy(key.target, pose.target, sizeof key.target);
        key.fov = fov;
        key.perspective = perspective != 0;
        // VMD has no parent fields. Even an overwrite clears the PMM binding.
        key.parentModel = -1;
        for (std::size_t channel = 0; channel < std::size(interpolation); ++channel)
            for (std::size_t point = 0; point < std::size(controlOrder); ++point)
                key.interpolation[controlOrder[point] * std::size(interpolation) + channel] =
                    interpolation[channel][point];
        return key;
    }

    static CameraFrame FromKey(const mdl::CameraKey& key, std::uint32_t start) {
        CameraFrame frame{};
        frame.pose.frame = key.frame - start;
        frame.pose.distance = key.distance;
        std::memcpy(frame.pose.eye, key.eye, sizeof frame.pose.eye);
        std::memcpy(frame.pose.target, key.target, sizeof frame.pose.target);
        frame.fov = key.fov;
        frame.perspective = key.perspective != 0;
        for (std::size_t channel = 0; channel < std::size(frame.interpolation); ++channel)
            for (std::size_t point = 0; point < std::size(controlOrder); ++point)
                frame.interpolation[channel][point] = key.interpolation[controlOrder[point]][channel];
        return frame;
    }
};

struct CameraFrameV1 {
    CameraPose pose;
    std::uint8_t interpolation[4];

    mdl::CameraClipboardRecord ToKey() const {
        CameraFrame frame{};
        frame.pose = pose;
        frame.fov = 45;
        for (auto& curve : frame.interpolation)
            std::memcpy(curve, interpolation, sizeof curve);
        return frame.ToKey();
    }
};

struct LightFrame {
    std::uint32_t frame;
    float color[3];
    float direction[3];

    mdl::LightClipboardRecord ToKey() const {
        mdl::LightClipboardRecord key{};
        key.frame = frame;
        mdl::CopyLightValues(key, *this);
        return key;
    }

    static LightFrame FromKey(const mdl::LightKey& key, std::uint32_t start) {
        LightFrame record{};
        record.frame = key.frame - start;
        mdl::CopyLightValues(record, key);
        return record;
    }
};

struct ShadowFrame {
    std::uint32_t frame;
    std::uint8_t mode;
    float distance;

    mdl::ShadowClipboardRecord ToKey() const {
        mdl::ShadowClipboardRecord key{};
        key.frame = frame;
        mdl::CopyShadowValues(key, *this);
        return key;
    }

    static ShadowFrame FromKey(const mdl::SelfShadowKey& key, std::uint32_t start) {
        return {key.frame - start, key.mode, key.distance};
    }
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
