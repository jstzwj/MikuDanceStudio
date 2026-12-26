#pragma once

#include "mikudancestudio/model.hpp"
#include <Windows.h>

namespace mikudancestudio {

inline void AppendParentBones(HWND combo, const mdl::ModelRecord& model, bool english) {
    const auto count = static_cast<std::int32_t>(model.boneCount);
    for (int i = 0; i < count; ++i) {
        const auto& bone = model.boneTable[i];
        const auto type = static_cast<std::int8_t>(bone.type);
        if (type < static_cast<std::int8_t>(mdl::BoneType::InertTip) ||
            bone.type == mdl::BoneType::FixedAxis) {
            const char* name = english ? bone.nameEn : bone.name;
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        }
    }
}

} // namespace mikudancestudio
