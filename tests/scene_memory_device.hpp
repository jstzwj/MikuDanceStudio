#pragma once

// CPU storage for state/physics fixtures when Windows cannot create a D3D9
// device. Texture creation deliberately fails; this never validates rendering.
#include "d3d9_device_fixture.hpp"
#include <algorithm>
#include "d3d9_adapter_fixture.hpp"
#include <vector>

template <class Interface, class Descriptor> class SceneMemoryBuffer final : public Interface {
    std::vector<unsigned char> bytes_;
    Descriptor descriptor_{};
    ULONG references_ = 1;

public:
    explicit SceneMemoryBuffer(Descriptor descriptor)
        : bytes_(descriptor.Size), descriptor_(descriptor) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG result = --references_;
        if (!result)
            delete this;
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9**) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void*, DWORD, DWORD) override {
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void*, DWORD*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_FAIL; }
    DWORD STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
    DWORD STDMETHODCALLTYPE GetPriority() override { return 0; }
    void STDMETHODCALLTYPE PreLoad() override {}
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return descriptor_.Type; }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT length, void** data, DWORD) override {
        if (!data || offset > bytes_.size() || length > bytes_.size() - offset)
            return D3DERR_INVALIDCALL;
        *data = bytes_.data() + offset;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Unlock() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDesc(Descriptor* descriptor) override {
        if (!descriptor)
            return D3DERR_INVALIDCALL;
        *descriptor = descriptor_;
        return S_OK;
    }
};
// D3DX retains the declaration alongside the vertex buffer when loading an X mesh.
class SceneVertexDeclaration final : public IDirect3DVertexDeclaration9 {
    ULONG references_ = 1;
    IDirect3DDevice9* device_;
    std::vector<D3DVERTEXELEMENT9> elements_;

public:
    SceneVertexDeclaration(IDirect3DDevice9* device, const D3DVERTEXELEMENT9* elements, UINT count)
        : device_(device), elements_(elements, elements + count) {
        device_->AddRef();
    }
    ~SceneVertexDeclaration() { device_->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG result = --references_;
        if (!result)
            delete this;
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** device) override {
        if (!device)
            return D3DERR_INVALIDCALL;
        device_->AddRef();
        *device = device_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDeclaration(D3DVERTEXELEMENT9* elements, UINT* count) override {
        if (!count)
            return D3DERR_INVALIDCALL;
        if (elements)
            std::copy(elements_.begin(), elements_.end(), elements);
        *count = static_cast<UINT>(elements_.size());
        return S_OK;
    }
};

class SceneMemoryDevice final : public SnapshotDeviceFixture {
    ULONG references_ = 1;
    // D3DX queries the adapter identity even for a mesh stored entirely in CPU buffers.
    struct MemoryAdapter : TestAdapter {
        HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT adapter, DWORD,
                                                       D3DADAPTER_IDENTIFIER9* info) override {
            if (adapter || !info)
                return D3DERR_INVALIDCALL;
            *info = {};
            return S_OK;
        }
    } fallback_;
    IDirect3D9* d3d_;
    D3DMATRIX world_{}, view_{}, projection_{};

    D3DMATRIX* Transform(D3DTRANSFORMSTATETYPE state) {
        switch (state) {
        case D3DTS_WORLD:
            return &world_;
        case D3DTS_VIEW:
            return &view_;
        case D3DTS_PROJECTION:
            return &projection_;
        default:
            return nullptr;
        }
    }

public:
    explicit SceneMemoryDevice(IDirect3D9* d3d = nullptr)
        : SnapshotDeviceFixture(nullptr), d3d_(d3d && !d3d->GetAdapterCount() ? &fallback_ : d3d) {
        if (d3d_)
            d3d_->AddRef();
    }
    ~SceneMemoryDevice() {
        if (d3d_)
            d3d_->Release();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG result = --references_;
        if (!result)
            delete this;
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayMode(UINT, D3DDISPLAYMODE*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE, IDirect3DQuery9** result) override {
        if (result)
            *result = nullptr;
        return D3DERR_NOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override {
        if (!caps)
            return D3DERR_INVALIDCALL;
        *caps = {};
        caps->MaxVertexIndex = 0xFFFFFF;
        caps->MaxPrimitiveCount = 0xFFFFFF;
        caps->MaxStreams = 16;
        caps->MaxStreamStride = 255;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D9** result) override {
        if (!result)
            return D3DERR_INVALIDCALL;
        *result = d3d_;
        if (!d3d_)
            return E_FAIL;
        d3d_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                            IDirect3DTexture9**, HANDLE*) override {
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state,
                                           const D3DMATRIX* matrix) override {
        if (!matrix)
            return D3DERR_INVALIDCALL;
        if (auto* value = Transform(state))
            *value = *matrix;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state,
                                           D3DMATRIX* matrix) override {
        auto* value = Transform(state);
        if (!matrix || !value)
            return D3DERR_INVALIDCALL;
        *matrix = *value;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetLight(DWORD, const D3DLIGHT9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD, BOOL) override { return S_OK; }
    // D3DXMesh submits untextured subsets to the device that created the mesh.
    // Keep the primitive count for state comparisons without rasterizing anything.
    UINT submittedTriangles = 0;
    HRESULT STDMETHODCALLTYPE BeginScene() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EndScene() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT, IDirect3DVertexBuffer9*, UINT, UINT) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetFVF(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetVertexDeclaration(IDirect3DVertexDeclaration9*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT, UINT, UINT, UINT,
                                                   UINT count) override {
        if (type != D3DPT_TRIANGLELIST)
            return D3DERR_NOTAVAILABLE;
        submittedTriangles += count;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(
        const D3DVERTEXELEMENT9* elements, IDirect3DVertexDeclaration9** result) override {
        if (!elements || !result)
            return D3DERR_INVALIDCALL;
        for (UINT i = 0; i <= MAXD3DDECLLENGTH; ++i) {
            if (elements[i].Stream == 0xff) {
                *result = new SceneVertexDeclaration(this, elements, i + 1);
                return S_OK;
            }
        }
        return D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                 IDirect3DVertexBuffer9** result,
                                                 HANDLE*) override {
        D3DVERTEXBUFFER_DESC descriptor{};
        descriptor.Format = D3DFMT_VERTEXDATA;
        descriptor.Type = D3DRTYPE_VERTEXBUFFER;
        descriptor.Usage = usage;
        descriptor.Pool = pool;
        descriptor.Size = length;
        descriptor.FVF = fvf;
        *result = new SceneMemoryBuffer<IDirect3DVertexBuffer9, D3DVERTEXBUFFER_DESC>(descriptor);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, IDirect3DIndexBuffer9** result,
                                                HANDLE*) override {
        D3DINDEXBUFFER_DESC descriptor{};
        descriptor.Format = format;
        descriptor.Type = D3DRTYPE_INDEXBUFFER;
        descriptor.Usage = usage;
        descriptor.Pool = pool;
        descriptor.Size = length;
        *result = new SceneMemoryBuffer<IDirect3DIndexBuffer9, D3DINDEXBUFFER_DESC>(descriptor);
        return S_OK;
    }
};
