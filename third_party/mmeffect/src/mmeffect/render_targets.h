#pragma once

#include <d3d9.h>

namespace mme {

// Each captured surface owns one reference, including when two snapshots
// refer to the same surface. A null secondary slot must be restored too.
struct MmeTargetSet {
    static constexpr unsigned depthBit = 1;
    static constexpr unsigned colorBit(unsigned slot) { return 2u << slot; }
    static constexpr unsigned all = 0x1f;

    unsigned mask = 0;
    IDirect3DSurface9* targets[4]{};
    IDirect3DSurface9* depth = nullptr;
    D3DVIEWPORT9 viewport{};

    MmeTargetSet() = default;
    explicit MmeTargetSet(IDirect3DDevice9* device, unsigned slots = all) {
        capture(device, slots);
    }
    ~MmeTargetSet() { reset(); }
    MmeTargetSet(const MmeTargetSet&) = delete;
    MmeTargetSet& operator=(const MmeTargetSet&) = delete;

    void reset() {
        mask = 0;
        for (auto& target : targets)
            replace(target, nullptr);
        replace(depth, nullptr);
    }

    void capture(IDirect3DDevice9* device, unsigned slots = all) {
        reset();
        if (!device)
            return;
        mask = slots;
        for (UINT i = 0; i < 4; ++i) {
            if (mask & colorBit(i))
                device->GetRenderTarget(i, &targets[i]);
        }
        if (mask & depthBit)
            device->GetDepthStencilSurface(&depth);
        device->GetViewport(&viewport);
    }

    void restore(IDirect3DDevice9* device, unsigned slots = all) const {
        const unsigned selected = mask & slots;
        if (!selected || !device)
            return;
        for (UINT i = 0; i < 4; ++i) {
            if (selected & colorBit(i))
                device->SetRenderTarget(i, targets[i]);
        }
        if (selected & depthBit)
            device->SetDepthStencilSurface(depth);
        // SetRenderTarget can reset the viewport.
        device->SetViewport(&viewport);
    }

    static void replace(IDirect3DSurface9*& slot, IDirect3DSurface9* surface) {
        if (slot == surface)
            return;
        if (surface)
            surface->AddRef();
        if (slot)
            slot->Release();
        slot = surface;
    }
};

}  // namespace mme
