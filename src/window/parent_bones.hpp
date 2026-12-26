#pragma once

#include "mikudancestudio/model.hpp"
#include <Windows.h>

namespace mikudancestudio {

inline void AppendParentBones(HWND combo, const mdl::ModelRecord& model, bool english) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        if (bone.type < mdl::BoneType::InertTip || bone.type == mdl::BoneType::FixedAxis) {
            const char* name = english ? bone.nameEn : bone.name;
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        }
    }
}

} // namespace mikudancestudio
