#pragma once

#include <algorithm>
#include <cstring>

#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/clipboard_storage.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio::editor {

template <std::size_t N, std::size_t M> void CopyName(char (&dest)[N], const char (&source)[M]) {
    const auto size = std::min(N - 1, strnlen(source, M));
    std::memcpy(dest, source, size);
    dest[size] = '\0';
}

inline bool CopyFrame(mdl::BoneClipboardRecord& out, const mdl::ModelRecord& model,
                      std::uint32_t slot, std::uint32_t frame) {
    const auto bone = mdl::TrackRoot(model.boneKeys, slot, model.boneCount, mdl::kBoneKeyCapacity);
    if (bone >= model.boneCount)
        return false;
    const auto& key = model.boneKeys[slot];
    CopyName(out.name, model.boneTable[bone].name);
    out.frame = frame;
    std::memcpy(out.rotation, key.rotation, sizeof out.rotation);
    std::memcpy(out.position, key.position, sizeof out.position);
    std::memcpy(out.interpolation, key.interpolation, sizeof out.interpolation);
    out.physicsDisabled = key.physicsDisabled;
    return true;
}

inline bool CopyFrame(mdl::MorphClipboardRecord& out, const mdl::ModelRecord& model,
                      std::uint32_t slot, std::uint32_t frame) {
    const auto morph =
        mdl::TrackRoot(model.morphKeys, slot, model.morphCount, mdl::kMorphKeyCapacity);
    if (morph >= model.morphCount)
        return false;
    CopyName(out.name, model.morphs[morph].name);
    out.frame = frame;
    out.value = model.morphKeys[slot].value;
    return true;
}

inline bool CopyFrame(mdl::DisplayClipboardRecord& out, const mdl::ModelRecord& model,
                      std::uint32_t slot, std::uint32_t frame) {
    const auto& key = model.displayKeys[slot];
    out.frame = frame;
    out.visible = key.visible;
    out.ikCount = model.ikChainCount;
    out.ikStates = AllocateRecords<mdl::IkClipboardState>(out.ikCount);
    for (int i = 0; i < out.ikCount; ++i) {
        auto& state = out.ikStates[i];
        CopyName(state.boneName, model.boneTable[model.ikChains[i].boneIndex].name);
        state.enabled = mdl::IkStates(key)[i];
    }

    constexpr char rootName[] = "\x83\x8B\x81\x5B\x83\x67"; // ルート
    out.selectorCount = model.boneOrderCount;
    out.selectorStates = AllocateRecords<mdl::SelectorClipboardState>(out.selectorCount);
    for (int i = 0; i < out.selectorCount; ++i) {
        auto& state = out.selectorStates[i];
        if (i == 0)
            CopyName(state.boneName, rootName);
        else
            CopyName(state.boneName, model.boneTable[model.boneOrderTable[i].boneIndex].name);
        const auto& parent = mdl::SelectorStates(key)[i];
        state.modelIndex = parent.modelIndex;
        state.boneIndex = parent.boneIndex;
    }
    return true;
}

inline bool RegisterFrame(mdl::ModelRecord& model, const mdl::DisplayClipboardRecord& key,
                          int offset) {
    return RegisterDisplayKeyFromRecord(&model, static_cast<int>(key.frame), key.visible,
                                        key.ikCount, key.ikStates, key.selectorCount,
                                        key.selectorStates, offset);
}

} // namespace mikudancestudio::editor
