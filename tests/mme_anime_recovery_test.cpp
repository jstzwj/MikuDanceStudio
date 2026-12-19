#include "sas_exec.h"

#include <cstdio>

namespace {
int failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); ++failures; }
}

class AllocationProbe final : public mme::AnimatedTexture {
public:
    AllocationProbe() { timeline_ = {{0, .5}, 1}; }
    int allocations = 0;
    HRESULT result = E_OUTOFMEMORY;

private:
    HRESULT createUpload(IDirect3DDevice9*, IDirect3DTexture9**) override {
        ++allocations;
        return result;
    }
    void drawFrame(unsigned, IDirect3DTexture9*) override {}
};
}

int main()
{
    mme::SasEffect effect{};
    auto addAnimation = [&]() -> AllocationProbe& {
        auto owned = std::make_unique<AllocationProbe>();
        auto& animation = *owned;
        effect.animations.push_back({nullptr, nullptr, 0, 1, std::move(owned)});
        return animation;
    };
    auto& first = addAnimation();
    auto& second = addAnimation();
    second.result = D3DERR_OUTOFVIDEOMEMORY;
    mme::SasReleaseDeviceResources(&effect);
    first.setFrame(0);
    first.setFrame(.5);
    Check(first.allocations == 0, "setFrame attempted implicit recovery");
    Check(first.currentFrame() == 1, "frame selection lost after texture loss");
    Check(mme::SasRecreateResources(&effect, nullptr) == second.result,
          "reset did not return the last failure");
    Check(first.allocations == 1 && second.allocations == 1, "reset skipped an animation");
    first.setFrame(0);
    Check(first.allocations == 1, "frame update retried failed reset");
    second.result = S_OK;
    Check(mme::SasRecreateResources(&effect, nullptr) == first.result, "success masked failure");
    first.result = S_OK;
    Check(mme::SasRecreateResources(&effect, nullptr) == S_OK, "explicit reset retry failed");
    Check(first.currentFrame() == -1, "reset did not invalidate selected frame");
    first.setFrame(0);
    Check(first.currentFrame() == 0, "same-time frame not selected after reset");
    Check(first.allocations == 3 && second.allocations == 3, "unexpected upload allocation");
    return failures ? 1 : 0;
}
