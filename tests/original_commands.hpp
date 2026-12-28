#pragma once

#include "original_model.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include <wrl/client.h>

namespace {

// The dispatcher and its nested callbacks use the executable's active scene.
class OriginalCommands {
    OriginalPhysicsModule& image;
    MMDAppState** active;
    MMDAppState* previous;

public:
    OriginalCommands(OriginalPhysicsModule& binary, MMDApp& app)
        : image(binary),
          active(image.Function<MMDAppState**>(sizeof(void*) == 8 ? 0x1445F8 : 0x14593C)),
          previous(*active) {
        *active = &app.state;
    }
    OriginalCommands(const OriginalCommands&) = delete;
    OriginalCommands& operator=(const OriginalCommands&) = delete;
    ~OriginalCommands() { *active = previous; }

    void Dispatch(WPARAM command, HWND sender = nullptr) const {
#if defined(_M_X64)
        image.Function<void (*)(HWND, WPARAM)>(0x3F550)(sender, command);
#else
        using DispatchCommand = void(__thiscall*)(MMDAppState*, HWND, WPARAM);
        image.Function<DispatchCommand>(0x7E8A0)(*active, sender, command);
#endif
    }
};

// Changing editing modes also updates the two viewport overlays.
class ViewportQuads {
    MMDApp& app;
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> left, right;

public:
    explicit ViewportQuads(MMDApp& scene) : app(scene) {
        auto* device = app.Renderer()->device;
        for (auto* buffer : {left.GetAddressOf(), right.GetAddressOf()})
            Check(SUCCEEDED(device->CreateVertexBuffer(kBackgroundQuadBytes, D3DUSAGE_WRITEONLY,
                                                        kTexturedScreenVertexFvf,
                                                        D3DPOOL_MANAGED, buffer, nullptr)),
                  "viewport quad");
        app.LeftViewportVertices() = left.Get();
        app.RightViewportVertices() = right.Get();
    }
    ~ViewportQuads() {
        app.LeftViewportVertices() = nullptr;
        app.RightViewportVertices() = nullptr;
    }
};

} // namespace
