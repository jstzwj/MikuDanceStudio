#pragma once

#include "mikudancestudio/model.hpp"
#include <Windows.h>
#include <cstring>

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

inline void SelectParentBoneByName(HWND combo, const mdl::BoneRecord& bone, bool matchEnglish) {
    // Filtered bones make the row different from the bone index. For duplicate
    // names MMD selects the last matching row.
    const auto count = SendMessageA(combo, CB_GETCOUNT, 0, 0);
    for (int row = 0; row < count; ++row) {
        char text[256]{};
        const auto length = SendMessageA(combo, CB_GETLBTEXTLEN, row, 0);
        if (length < 0 || static_cast<std::size_t>(length) >= sizeof text)
            continue;
        SendMessageA(combo, CB_GETLBTEXT, row, reinterpret_cast<LPARAM>(text));
        if (!std::strcmp(text, bone.name) || (matchEnglish && !std::strcmp(text, bone.nameEn)))
            SendMessageA(combo, CB_SETCURSEL, row, 0);
    }
}

} // namespace mikudancestudio
