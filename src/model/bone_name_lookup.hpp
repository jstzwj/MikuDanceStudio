#pragma once

#include "mikudancestudio/model.hpp"

#include <cstring>

namespace mikudancestudio::mdl {

inline int FindNamedBone(const ModelRecord& model, const char* name) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (std::strcmp(model.boneTable[i].name, name) == 0)
            return static_cast<int>(i);
    }
    return -1;
}

inline int FindOppositeBone(const ModelRecord& model, const char* name) {
    constexpr char left[] = "\x8D\xB6";
    constexpr char right[] = "\x89\x45";
    // MMD ignores any prefix before the first Shift-JIS side marker.
    const auto match = [&](const char* side, const char* opposite) -> int {
        const char* marker = std::strstr(name, side);
        if (!marker)
            return -1;
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            const char* other = std::strstr(model.boneTable[i].name, opposite);
            if (other && std::strcmp(marker + 2, other + 2) == 0)
                return static_cast<int>(i);
        }
        return -1;
    };
    const int target = match(left, right);
    return target >= 0 ? target : match(right, left);
}

} // namespace mikudancestudio::mdl
