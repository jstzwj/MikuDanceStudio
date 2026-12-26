#include "morph_weights.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "mikudancestudio/d3dx_api.hpp"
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

void AccumBoneEntry(mdl::BoneMorphOffsetRecord* offsets, const mdl::PmxBoneMorphEntry& entry,
                    float weight, float referenceWeight) {
    auto& offset = offsets[entry.boneIndex];
    const float w = std::clamp(entry.rotation[3], -1.0f, 1.0f);
    float angle = static_cast<float>(std::acos(MorphScalar(w)));
    if (w < 0.0f)
        angle -= 3.14f; // MMD uses this approximation for the negative-W branch.

    const MorphScalar x = entry.rotation[0], y = entry.rotation[1], z = entry.rotation[2];
    const float squaredLength = static_cast<float>((y * y + x * x) + z * z);
    const float length = static_cast<float>(std::sqrt(MorphScalar(squaredLength)));
    float rotation[4];
    if (angle == 0.0f || length < std::numeric_limits<float>::epsilon()) {
        rotation[0] = rotation[1] = rotation[2] = 0.0f;
        rotation[3] = 1.0f;
    } else {
        angle = static_cast<float>((MorphScalar(angle) * weight) * referenceWeight);
        const float sine = static_cast<float>(std::sin(MorphScalar(angle)));
        const float scale = sine / length;
        rotation[0] = static_cast<float>(x * scale);
        rotation[1] = static_cast<float>(y * scale);
        rotation[2] = static_cast<float>(z * scale);
        rotation[3] = static_cast<float>(std::cos(MorphScalar(angle)));
    }

    d3dx::Api::quatMultiply(offset.rotation, offset.rotation, rotation);
    for (int axis = 0; axis < 3; ++axis) {
        const MorphScalar delta = (MorphScalar(entry.translation[axis]) * weight) * referenceWeight;
        offset.translation[axis] = static_cast<float>(offset.translation[axis] + delta);
    }
}

template <std::size_t Count>
void ApplyMaterialMorphChannels(float (&add)[Count], float (&mul)[Count],
                                const float (&delta)[Count], float weight, bool additive) {
    for (std::size_t i = 0; i < Count; ++i) {
        if (additive)
            add[i] += delta[i] * weight;
        else
            mul[i] = (1.0f - (1.0f - delta[i]) * weight) * mul[i];
    }
}

void ApplyMaterialMorphChannels(float& add, float& mul, float delta, float weight, bool additive) {
    if (additive)
        add += delta * weight;
    else
        mul = (1.0f - (1.0f - delta) * weight) * mul;
}

// One material-morph entry applied to one named pool pair (add + multiply).
void ApplyMatSlot(mdl::MaterialMorphPool& add, mdl::MaterialMorphPool& mul,
                  const mdl::PmxMaterialMorphEntry& entry, float weight) {
    const bool additive = entry.operation != 0;
    const mdl::MaterialMorphChannels& delta = entry.channels;
    mdl::MaterialMorphChannels& addChannels = add.channels;
    mdl::MaterialMorphChannels& mulChannels = mul.channels;
    ApplyMaterialMorphChannels(addChannels.diffuse, mulChannels.diffuse, delta.diffuse, weight,
                               additive);
    ApplyMaterialMorphChannels(addChannels.specular, mulChannels.specular, delta.specular, weight,
                               additive);
    ApplyMaterialMorphChannels(addChannels.specularPower, mulChannels.specularPower,
                               delta.specularPower, weight, additive);
    ApplyMaterialMorphChannels(addChannels.ambient, mulChannels.ambient, delta.ambient, weight,
                               additive);
    ApplyMaterialMorphChannels(addChannels.edgeColor, mulChannels.edgeColor, delta.edgeColor,
                               weight, additive);
    ApplyMaterialMorphChannels(addChannels.edgeSize, mulChannels.edgeSize, delta.edgeSize, weight,
                               additive);
    ApplyMaterialMorphChannels(addChannels.textureTint, mulChannels.textureTint, delta.textureTint,
                               weight, additive);
    ApplyMaterialMorphChannels(addChannels.sphereTint, mulChannels.sphereTint, delta.sphereTint,
                               weight, additive);
    ApplyMaterialMorphChannels(addChannels.toonTint, mulChannels.toonTint, delta.toonTint, weight,
                               additive);
}

// All entries of one material morph (type 8 record), weight `w`.
void AccumMatMorph(mdl::MaterialMorphPool* addP, mdl::MaterialMorphPool* mulP, int matCount,
                   const mdl::MorphRecord& morph, float w) {
    const int n = morph.materialCount;
    for (int k = 0; k < n; ++k) {
        const mdl::PmxMaterialMorphEntry& ent = morph.materialEntries[k];
        const std::int32_t mi = ent.materialIndex;
        if (mi == -1) {
            for (int s = 0; s < matCount; ++s)
                ApplyMatSlot(addP[s], mulP[s], ent, w);
        } else {
            ApplyMatSlot(addP[mi], mulP[mi], ent, w);
        }
    }
}

} // namespace

void ModelApplyMorphs(mdl::ModelRecord* m) {
    mdl::ModelRecord& model = *m;
    if (model.physicsMode != 2)
        return;

    mdl::BoneMorphOffsetRecord* work = m->boneMorphTable;
    const int workCount = m->boneMorphCount;

    for (int i = 0; i < workCount; ++i) {
        mdl::BoneMorphOffsetRecord& record = work[i];
        record.translation[0] = record.translation[1] = record.translation[2] = 0.0f;
        record.rotation[0] = record.rotation[1] = record.rotation[2] = 0.0f;
        record.rotation[3] = 1.0f;
    }
    ForEachActiveMorph(model, [&](const mdl::MorphRecord& morph, MorphWeights weights) {
        if (morph.type == mdl::PmxMorphType::bone) {
            for (int k = 0; k < morph.boneCount; ++k)
                AccumBoneEntry(work, morph.boneEntries[k], weights.value, weights.reference);
        }
    });

    const int matCount = static_cast<int>(model.materialCount);
    auto* addP = m->materialMorphPools.additive;
    auto* mulP = m->materialMorphPools.multiplicative;
    if (!matCount)
        return;
    std::memset(addP, 0, sizeof(*addP) * static_cast<std::size_t>(matCount));
    for (int i = 0; i < matCount; ++i) {
        mdl::MaterialMorphChannels& slot = mulP[i].channels;
        for (float& value : slot.diffuse)
            value = 1.0f;
        for (float& value : slot.specular)
            value = 1.0f;
        slot.specularPower = 1.0f;
        for (float& value : slot.ambient)
            value = 1.0f;
        for (float& value : slot.edgeColor)
            value = 1.0f;
        slot.edgeSize = 1.0f;
        for (float& value : slot.textureTint)
            value = 1.0f;
        for (float& value : slot.sphereTint)
            value = 1.0f;
        for (float& value : slot.toonTint)
            value = 1.0f;
    }
    ForEachActiveMorph(model, [&](const mdl::MorphRecord& morph, MorphWeights weights) {
        if (morph.type == mdl::PmxMorphType::material)
            AccumMatMorph(addP, mulP, matCount, morph, weights.reference * weights.value);
    });

    auto* mats = model.materials;
    auto* baseP = m->materialMorphPools.base;
    for (int i = 0; i < matCount; ++i) {
        mdl::ModelMaterialRecord& mat = mats[i];
        const mdl::MaterialMorphChannels& add = addP[i].channels;
        const mdl::MaterialMorphChannels& mul = mulP[i].channels;
        const mdl::MaterialMorphChannels& base = baseP[i].channels;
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

} // namespace mikudancestudio
