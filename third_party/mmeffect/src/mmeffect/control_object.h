#pragma once

#include <optional>
#include <d3dx9.h>

namespace mme {

class ModelData;
struct SasControlObject;

class ControlObjects {
public:
    ControlObjects(ModelData& owner, ModelData* offscreenOwner)
        : owner_(owner), offscreenOwner_(offscreenOwner) {}

    void bind(ID3DXEffect& effect, const SasControlObject& control);

private:
    struct Attachment {
        ModelData* model = nullptr;
        int bone = -1;
    };

    const Attachment& attachment();
    ModelData* resolve(const SasControlObject& control);

    ModelData& owner_;
    ModelData* offscreenOwner_;
    std::optional<Attachment> attachment_;
};

} // namespace mme
