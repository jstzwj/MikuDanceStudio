#include "morph_weights.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "bone_rotation.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {
namespace {

// The 32-bit build evaluates the intermediate products on the x87 and stores
// the axis length, weighted angle and sine scale as floats.
#if defined(_M_IX86)
using MorphScalar = double;
#else
using MorphScalar = float;
#endif

D3DXQUATERNION WeightedBoneRotation(const float rotation[4], MorphWeights weights) {
    const float w = std::clamp(rotation[3], -1.0f, 1.0f);
    float angle = static_cast<float>(std::acos(MorphScalar(w)));
    if (w < 0.0f)
        angle -= 3.14f; // Both MMD builds use this rounded half-turn.

    const MorphScalar x = rotation[0], y = rotation[1], z = rotation[2];
    const float squaredLength = static_cast<float>((y * y + x * x) + z * z);
    const float length = static_cast<float>(std::sqrt(MorphScalar(squaredLength)));
    if (angle == 0.0f || length < std::numeric_limits<float>::epsilon())
        return {0, 0, 0, 1};
    angle = (angle * weights.value) * weights.reference;
    const float sine = static_cast<float>(std::sin(MorphScalar(angle)));
    const float scale = sine / length;
    return {rotation[0] * scale, rotation[1] * scale, rotation[2] * scale,
            static_cast<float>(std::cos(MorphScalar(angle)))};
}

void AccumulateBoneMorphs(mdl::ModelRecord& model) {
    for (int i = 0; i < model.boneMorphCount; ++i) {
        auto& offset = model.boneMorphTable[i];
        std::fill_n(offset.translation, 3, 0.0f);
        bone_rotation::StoreRotation(offset.rotation, {0, 0, 0, 1});
    }
    ForEachActiveMorph(model, [&](const mdl::MorphRecord& morph, MorphWeights weights) {
        if (morph.type != mdl::PmxMorphType::bone)
            return;
        for (int i = 0; i < morph.boneCount; ++i) {
            const auto& entry = morph.boneEntries[i];
            auto& offset = model.boneMorphTable[entry.boneIndex];
            const auto current = bone_rotation::LoadRotation(offset.rotation);
            const auto delta = WeightedBoneRotation(entry.rotation, weights);
            bone_rotation::StoreRotation(offset.rotation,
                                         bone_rotation::RotationProduct(current, delta));
            for (int axis = 0; axis < 3; ++axis)
                offset.translation[axis] +=
                    (entry.translation[axis] * weights.value) * weights.reference;
        }
    });
}

void ResetMultipliers(mdl::MaterialMorphChannels& channels) {
    std::fill_n(channels.diffuse, 4, 1.0f);
    std::fill_n(channels.specular, 3, 1.0f);
    channels.specularPower = 1.0f;
    std::fill_n(channels.ambient, 3, 1.0f);
    std::fill_n(channels.edgeColor, 4, 1.0f);
    channels.edgeSize = 1.0f;
    std::fill_n(channels.textureTint, 4, 1.0f);
    std::fill_n(channels.sphereTint, 4, 1.0f);
    std::fill_n(channels.toonTint, 4, 1.0f);
}

template <class Blend>
void BlendMaterial(mdl::MaterialMorphChannels& result, const mdl::MaterialMorphChannels& value,
                   Blend blend) {
    for (int i = 0; i < 3; ++i) {
        blend(result.ambient[i], value.ambient[i]);
        blend(result.specular[i], value.specular[i]);
    }
    for (int i = 0; i < 4; ++i) {
        blend(result.diffuse[i], value.diffuse[i]);
        blend(result.edgeColor[i], value.edgeColor[i]);
        blend(result.sphereTint[i], value.sphereTint[i]);
        blend(result.textureTint[i], value.textureTint[i]);
        blend(result.toonTint[i], value.toonTint[i]);
    }
    blend(result.specularPower, value.specularPower);
    blend(result.edgeSize, value.edgeSize);
}

void ApplyMaterialEntry(mdl::ModelRecord& model, const mdl::PmxMaterialMorphEntry& entry,
                        float weight) {
    auto& pools = model.materialMorphPools;
    const bool all = entry.materialIndex == -1;
    const unsigned first = all ? 0 : entry.materialIndex;
    const unsigned end = all ? model.materialCount : first + 1;
    for (unsigned i = first; i < end; ++i) {
        if (entry.operation == 0) {
            BlendMaterial(pools.multiplicative[i].channels, entry.channels,
                          [weight](float& result, float value) {
                              result = (1.0f - (1.0f - value) * weight) * result;
                          });
        } else {
            BlendMaterial(pools.additive[i].channels, entry.channels,
                          [weight](float& result, float value) { result += value * weight; });
        }
    }
}

void ApplyMaterialMorphs(mdl::ModelRecord& model) {
    if (!model.materialCount)
        return;
    auto& pools = model.materialMorphPools;
    std::fill_n(pools.additive, model.materialCount, mdl::MaterialMorphPool{});
    for (unsigned i = 0; i < model.materialCount; ++i)
        ResetMultipliers(pools.multiplicative[i].channels);
    ForEachActiveMorph(model, [&](const mdl::MorphRecord& morph, MorphWeights weights) {
        if (morph.type != mdl::PmxMorphType::material)
            return;
        const float weight = weights.reference * weights.value;
        for (int j = 0; j < morph.materialCount; ++j)
            ApplyMaterialEntry(model, morph.materialEntries[j], weight);
    });

    // Texture, sphere and toon tints are bound separately when drawing the material.
    for (unsigned i = 0; i < model.materialCount; ++i) {
        auto& mat = model.materials[i];
        const auto& add = pools.additive[i].channels;
        const auto& mul = pools.multiplicative[i].channels;
        const auto& base = pools.base[i].channels;
        const auto compose = [](float multiplier, float original, float added) {
            return multiplier * original + added;
        };
        for (int c = 0; c < 3; ++c) {
            mat.diffuseMirror[c] = compose(mul.diffuse[c], base.diffuse[c], add.diffuse[c]);
            mat.specular[c] = compose(mul.specular[c], base.specular[c], add.specular[c]);
            mat.ambient[c] = compose(mul.ambient[c], base.ambient[c], add.ambient[c]);
            mat.edgeColor[c] = compose(mul.edgeColor[c], base.edgeColor[c], add.edgeColor[c]);
        }
        mat.diffuse[3] = compose(mul.diffuse[3], base.diffuse[3], add.diffuse[3]);
        mat.specularPower = compose(mul.specularPower, base.specularPower, add.specularPower);
        mat.edgeColor[3] = compose(mul.edgeColor[3], base.edgeColor[3], add.edgeColor[3]);
        mat.edgeSize = compose(mul.edgeSize, base.edgeSize, add.edgeSize);
    }
}

} // namespace

void ModelApplyMorphs(mdl::ModelRecord* model) {
    if (model->physicsMode != 2)
        return;
    AccumulateBoneMorphs(*model);
    ApplyMaterialMorphs(*model);
}

} // namespace mikudancestudio
