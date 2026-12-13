#pragma once

#include <cstdint>
#include <cstring>

#include "mikudancestudio/model.hpp"

namespace mikudancestudio {
namespace kfa {

inline std::uint32_t Rd32(const unsigned char* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
inline std::int32_t RdI32(const unsigned char* p) {
    std::int32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
inline float RdF32(const unsigned char* p) {
    float v;
    std::memcpy(&v, p, 4);
    return v;
}
inline void Wr32(unsigned char* p, std::uint32_t v) {
    std::memcpy(p, &v, 4);
}
inline void WrF32(unsigned char* p, float v) {
    std::memcpy(p, &v, 4);
}

} // namespace kfa

namespace timeline {

void ApplyDisplayKey(mdl::ModelRecord& model, std::uint32_t index);
void CopyBoneKey(mdl::BoneRecord& bone, const mdl::BoneKey& key);
bool SupportsTranslation(const mdl::BoneRecord& bone);

enum class Evaluation {
    Seek,
    Playback
};

void EvaluateBone(mdl::ModelRecord& model, int boneIndex, std::uint32_t keyIndex, double frame,
                  int physicsMode, Evaluation evaluation);

} // namespace timeline
} // namespace mikudancestudio
