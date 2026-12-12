#pragma once

#include "mikudancestudio/model.hpp"

#include <algorithm>
#include <cstring>
#include <io.h>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace mikudancestudio::model_load {

class ModelFile {
public:
    explicit ModelFile(int handle) : handle_(handle) {}
    ModelFile(const ModelFile&) = delete;
    ModelFile& operator=(const ModelFile&) = delete;
    ~ModelFile() { Close(); }

    int Release() { return std::exchange(handle_, -1); }
    void Close() {
        if (handle_ >= 0)
            _close(Release());
    }

private:
    int handle_;
};

// ModelDispose also accepts arrays supplied by other model creation paths.
// They share the scalar operator new/delete allocation contract.
template <typename T> T* AllocateUninitialized(std::size_t count) {
    static_assert(std::is_trivially_default_constructible_v<T> &&
                  std::is_trivially_destructible_v<T>);
    if (count > (std::numeric_limits<std::size_t>::max)() / sizeof(T))
        throw std::bad_array_new_length();
    auto* data = static_cast<T*>(::operator new(count * sizeof(T)));
    std::uninitialized_default_construct_n(data, count);
    return data;
}

template <typename T> T* AllocateArray(std::size_t count) {
    auto* data = AllocateUninitialized<T>(count);
    std::memset(data, 0, count * sizeof(T));
    return data;
}

inline void AllocateBones(mdl::ModelRecord& model) {
    const auto count = model.boneCount;
    model.boneTable = AllocateArray<mdl::BoneRecord>(count);
    model.boneKeyCursors = AllocateArray<std::uint32_t>(count);
    model.boneTrackActive = AllocateArray<std::uint8_t>(count);
    model.boneSelection = AllocateArray<std::uint8_t>(count);
    if (count)
        model.boneSelection[0] = 1;
    model.bonePhysicsState = AllocateArray<std::uint8_t>(count);
}

inline void AllocateMorphs(mdl::ModelRecord& model) {
    model.morphs = AllocateArray<mdl::MorphRecord>(model.morphCount);
    model.morphKeyCursors = AllocateArray<std::uint32_t>(model.morphCount);
    model.morphTrackActive = AllocateArray<std::uint8_t>(model.morphCount);
}

inline void InitializeAnimation(mdl::ModelRecord& model) {
    model.boneKeys = AllocateArray<mdl::BoneKey>(mdl::kBoneKeyCapacity);
    model.morphKeys = AllocateArray<mdl::MorphKey>(mdl::kMorphKeyCapacity);
    model.displayKeys = AllocateArray<mdl::DisplayKey>(mdl::kDisplayKeyCapacity);
    for (std::size_t i = 0; i < mdl::kDisplayKeyCapacity; ++i) {
        auto& key = model.displayKeys[i];
        if (model.ikChainCount) {
            auto* flags = AllocateUninitialized<std::uint8_t>(model.ikChainCount);
            mdl::IkStates(key) = flags;
            std::fill_n(flags, model.ikChainCount, 1);
        }
        key.visible = 1;
        if (model.boneOrderCount) {
            auto* pairs = AllocateUninitialized<mdl::BoneReference>(model.boneOrderCount);
            mdl::SelectorStates(key) = pairs;
            for (std::uint32_t j = 0; j < model.boneOrderCount; ++j) {
                pairs[j].modelIndex = -1;
                pairs[j].boneIndex = 0;
            }
        }
    }
    model.boneTimelineRows = AllocateUninitialized<std::int32_t>(model.boneCount);
    model.morphTimelineRows = AllocateUninitialized<std::int32_t>(model.morphCount);
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& key = model.boneKeys[i];
        std::fill_n(key.interpolation, 8, 20);
        std::fill_n(key.interpolation + 8, 8, 107);
        key.rotation[3] = 1.0f;
    }
}

} // namespace mikudancestudio::model_load
