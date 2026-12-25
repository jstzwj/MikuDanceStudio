#pragma once

#include "mikudancestudio/screen_vertex.hpp"
#include "vb_dump.hpp"

namespace mikudancestudio {

class OverlayBatch {
public:
    OverlayBatch(IDirect3DVertexBuffer9* buffer, UINT capacity)
        : buffer_(buffer), capacity_(capacity) {
        void* data = nullptr;
        if (buffer &&
            SUCCEEDED(buffer->Lock(0, capacity * sizeof(TexturedScreenVertex), &data, 0))) {
            vertices_ = static_cast<TexturedScreenVertex*>(data);
            if (!vertices_)
                buffer->Unlock();
        }
    }

    OverlayBatch(const OverlayBatch&) = delete;
    OverlayBatch& operator=(const OverlayBatch&) = delete;

    ~OverlayBatch() {
        if (vertices_)
            buffer_->Unlock();
    }

    explicit operator bool() const { return vertices_ != nullptr; }

    void Append(float left, float top, float right, float bottom, float u0, float v0, float u1,
                float v1, D3DCOLOR color = 0xFFFFFFFFu) {
        if (count_ + 6 > capacity_)
            return;
        auto* out = vertices_ + count_;
        out[0] = {right, top, 0.0f, 1.0f, color, u1, v0};
        out[1] = {right, bottom, 0.0f, 1.0f, color, u1, v1};
        out[2] = {left, top, 0.0f, 1.0f, color, u0, v0};
        out[3] = out[2];
        out[4] = out[1];
        out[5] = {left, bottom, 0.0f, 1.0f, color, u0, v1};
        count_ += 6;
    }

    UINT TriangleCount() const { return count_ / 3; }

    void Dump(const char* name) const {
        DumpVertexBatch(name, vertices_, TriangleCount(), 3 * sizeof(TexturedScreenVertex));
    }

private:
    IDirect3DVertexBuffer9* buffer_;
    TexturedScreenVertex* vertices_ = nullptr;
    UINT capacity_;
    UINT count_ = 0;
};

} // namespace mikudancestudio
