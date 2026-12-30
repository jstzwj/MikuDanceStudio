#pragma once

#include <cstddef>
#include <cstdint>
#include <io.h>
#include <iterator>
#include <type_traits>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {
class MMDApp;
}

namespace mikudancestudio::pmm_io {

inline constexpr unsigned kHeaderSize = 30;

class ProjectFile {
  public:
    ProjectFile(const wchar_t* path, int flags);
    ProjectFile(const ProjectFile&) = delete;
    ProjectFile& operator=(const ProjectFile&) = delete;
    ~ProjectFile() { Close(); }

    int Error() const { return error_; }
    int Descriptor() const { return fd_; }
    void Close();

  private:
    int fd_ = -1;
    int error_;
};

enum class PmmStream {
    V1,
    V2
};

enum class SceneReadResult { Loaded, Cancelled, AccessoryLoadFailed };

SceneReadResult LoadSceneV1(MMDApp& app, ProjectFile& file);
SceneReadResult LoadSceneV2(MMDApp& app, ProjectFile& file);
void WriteSceneV2(MMDApp& app, int fd);
void SetProjectTitle(MMDApp& app);

bool ReadSceneHeader(MMDApp& app, int fd, PmmStream version, unsigned char& modelCount);
SceneReadResult ReadSceneTracks(MMDApp& app, int fd, PmmStream version);
void ResetPhysicsSettings(MMDApp& app, PmmStream version);
void ReadPhysicsSettings(MMDApp& app, int fd, PmmStream version, unsigned char noiseFlag = 0);
void ReadSelfShadowSettings(MMDApp& app, int fd);
void ReadOutlineColor(MMDApp& app, int fd);
void ReadBlackBackground(MMDApp& app, int fd);
bool ReadCameraAttachmentAndFloor(MMDApp& app, int fd, PmmStream version);
bool ReadCameraParent(MMDApp& app, int fd);
void SelectCameraParentBone(MMDApp& app);
void RestoreSceneEnvironment(MMDApp& app);
void RepairKeyChains(MMDApp& app);
void RestoreEditorControls(MMDApp& app, const int* lastFrame);
void RefreshLoadedScene(MMDApp& app, PmmStream version);
void ResetFailedScene(MMDApp& app, SceneReadResult result);

inline int Rd(int fd, void* buf, unsigned int count) {
    return _read(fd, buf, count);
}

// The saved index is a storage slot, independent of the frame number in the key.
template <class ReadSlot>
bool ReadTrackSlots(int fd, std::size_t roots, ReadSlot readSlot) {
    for (std::size_t i = 0; i < roots; ++i) {
        if (!readSlot(i))
            return false;
    }
    std::int32_t count = 0;
    if (Rd(fd, &count, sizeof count) != sizeof count || count < 0)
        return false;
    for (int i = 0; i < count; ++i) {
        std::uint32_t slot = 0;
        if (Rd(fd, &slot, sizeof slot) != sizeof slot || !readSlot(slot))
            return false;
    }
    return true;
}

template <class Key, class ReadKey>
bool ReadKeyTrack(int fd, Key* keys, std::size_t roots, std::size_t capacity, ReadKey readKey) {
    if (roots > capacity)
        return false;
    return ReadTrackSlots(fd, roots, [&](std::size_t slot) {
        if (!keys || slot >= capacity)
            return false;
        return readKey(fd, keys[slot]);
    });
}

// Optional scene extensions may end at EOF. Once a key starts, every field is required.
struct KeyReader {
    int fd;
    bool complete = true;

    template <class T> void Field(T& value) {
        if (complete)
            complete = Rd(fd, &value, sizeof value) == sizeof value;
    }

    void Flag(std::uint8_t& value) {
        std::uint8_t flag = 0;
        Field(flag);
        value = flag == 1;
    }
};

template <PmmStream S> inline bool ReadPmmBoneKey(int fd, mdl::BoneKey& key) {
    KeyReader input{fd};
    input.Field(key.frame);
    input.Field(key.previous);
    input.Field(key.next);
    for (int lane = 0; lane < 4; ++lane) {
        input.Field(key.interpolation[lane]);
        input.Field(key.interpolation[lane + 4]);
        input.Field(key.interpolation[lane + 8]);
        input.Field(key.interpolation[lane + 12]);
    }
    input.Field(key.position);
    input.Field(key.rotation);
    input.Field(key.allocated);
    if constexpr (S == PmmStream::V2)
        input.Field(key.physicsDisabled);
    return input.complete;
}

inline bool ReadPmmMorphKey(int fd, mdl::MorphKey& key) {
    KeyReader input{fd};
    input.Field(key.frame);
    input.Field(key.previous);
    input.Field(key.next);
    input.Field(key.value);
    input.Field(key.allocated);
    return input.complete;
}

// PMM stores each track in slot order. The parent fields, curve order and
// one-byte flags below belong to the file format, independent of the key ABI.
template <class Stream, class Key>
void GlobalKeyFields(Stream&& stream, Key& key, PmmStream version) {
    using Record = std::remove_const_t<Key>;
    stream.Field(key.frame);
    stream.Field(key.previous);
    stream.Field(key.next);
    if constexpr (std::is_same_v<Record, mdl::CameraKey>) {
        stream.Field(key.distance);
        stream.Field(key.eye);
        stream.Field(key.target);
        if (version == PmmStream::V2) {
            stream.Field(key.parentModel);
            stream.Field(key.parentBone);
        }
        for (std::size_t channel = 0; channel < std::size(key.interpolation[0]); ++channel)
            for (auto& point : key.interpolation)
                stream.Field(point[channel]);
        stream.Flag(key.perspective);
        stream.Field(key.fov);
    } else if constexpr (std::is_same_v<Record, mdl::LightKey>) {
        stream.Field(key.color);
        stream.Field(key.direction);
    } else if constexpr (std::is_same_v<Record, mdl::SelfShadowKey>) {
        stream.Field(key.mode);
        stream.Field(key.distance);
    } else {
        static_assert(std::is_same_v<Record, mdl::GravityKey>);
        stream.Flag(key.noiseEnabled);
        stream.Field(key.noise);
        stream.Field(key.acceleration);
        stream.Field(key.direction);
    }
    stream.Flag(key.selected);
}

template <class Key> bool ReadGlobalTrack(int fd, Key* keys, PmmStream version) {
    return ReadKeyTrack(fd, keys, 1, mdl::kTimelineKeyCapacity, [version](int file, Key& key) {
        KeyReader input{file};
        GlobalKeyFields(input, key, version);
        return input.complete;
    });
}

// Both PMM versions pack visibility and transparency into one byte.
inline bool ReadPmmAccessoryKey(int fd, mdl::AccessoryKey& key) {
    KeyReader input{fd};
    unsigned char b = 0;
    input.Field(key.frame);
    input.Field(key.previous);
    input.Field(key.next);
    input.Field(b);
    key.visible = b & 1;
    key.opacity = static_cast<float>(100 - (b >> 1)) / 100.0f;
    input.Field(key.parentModel);
    input.Field(key.parentBone);
    input.Field(key.position);
    input.Field(key.rotation);
    input.Field(key.scale);
    input.Flag(key.shadowEnabled);
    input.Flag(key.selected);
    return input.complete;
}

// AVIFIL32 imports used by both loader teardowns.
inline const wchar_t kWNashi[] = L"\x306A\x3057";  // 0x52D360
inline const wchar_t kWGround[] = L"\x5730\x9762"; // 0x52D368
inline const wchar_t kWCamLight[] = L"\xFF76\xFF92\xFF97\xFF65\x7167\x660E\xFF65"
                                    L"\xFF71\xFF78\xFF7E\xFF7B\xFF98"; // 0x52D370
inline const wchar_t kWLight[] = L"\x7167\x660E";                      // 0x52D390
inline const wchar_t kWSelfSh[] = L"\x30BB\x30EB\x30D5\x5F71";         // 0x52D398
inline const wchar_t kWGravity[] = L"\x91CD\x529B";                    // 0x52D3A4
inline const wchar_t kWAll[] = L"\x3059\x3079\x3066";                  // 0x52D3AC
inline const wchar_t kWViewAng[] = L"\x8996\x91CE\x89D2";              // 0x52D3B4
inline const wchar_t kWDist[] = L"\x8DDD\x3000\x96E2";                 // 0x52D3BC
inline const wchar_t kWZMove[] = L"\xFF5A\x79FB\x52D5";                // 0x52D3C4
inline const wchar_t kWYMove[] = L"\xFF59\x79FB\x52D5";                // 0x52D3CC
inline const wchar_t kWXMove[] = L"\xFF58\x79FB\x52D5";                // 0x52D3D4
inline const wchar_t kWRot[] = L"\x56DE\x3000\x8EE2";                  // 0x52D470
inline const wchar_t kWCamera[] = L"\x30AB\x30E1\x30E9";               // 0x52B784
inline const char kNon[] = "non"; // 0x52D38C

// ---- SJIS box texts shared verbatim by both loader bodies ----------------
inline const char kJpCannotOpenModel[] =
    "\x83\x82\x83\x66\x83\x8B\x83\x74\x83\x40\x83\x43\x83\x8B\x93\xC7"
    "\x82\xDD\x8D\x9E\x82\xDD\x8E\xB8\x94\x73";                                          // 0x52DB64
inline const char kJpOpenCaption[] = "\x83\x74\x83\x40\x83\x43\x83\x8B\x93\xC7\x8D\x9E"; // 0x52DB80

// Main-window title format set after every successful load/save (v1 load
// tail 0x45E2A4 / v2 load tail 0x4582C2 / save tail 0x41E747).

} // namespace mikudancestudio::pmm_io
