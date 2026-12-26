#pragma once

#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

struct MorphWeights {
    float value;
    float reference;
};

// References contribute in file order, independently of the target slider.
// Only one level is expanded, even if the target is itself a group.
template <class Apply> void ForEachActiveMorph(const mdl::ModelRecord& model, Apply apply) {
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        const auto& morph = model.morphs[i];
        if (morph.value == 0.0f)
            continue;
        if (morph.type != mdl::PmxMorphType::group) {
            apply(morph, MorphWeights{morph.value, 1.0f});
            continue;
        }
        for (int j = 0; j < morph.groupCount; ++j) {
            const auto& link = morph.groupEntries[j];
            const auto& target = model.morphs[link.morphIndex];
            if (target.type != mdl::PmxMorphType::group)
                apply(target, MorphWeights{morph.value, link.weight});
        }
    }
}

} // namespace mikudancestudio
