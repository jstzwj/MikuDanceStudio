#include "model_geometry.hpp"
#include "model_load_storage.hpp"
#include "vertex_layout.hpp"

namespace mikudancestudio::model_load {
namespace {
#include "model_labels.inc"

bool BufferError(const mdl::ModelRecord& model, const char* caption) {
    MessageBoxA(static_cast<HWND>(model.hwnd),
                model.englishUI ? "The performance of the graphics card doesn't suffice."
                                : kMsgNoPerfJp,
                caption, MB_OK);
    return false;
}

UINT BufferSize(UINT count, UINT stride) {
    if (count > (std::numeric_limits<UINT>::max)() / stride)
        throw InvalidModel{};
    return count * stride;
}

template <class Index>
void ReadFaces(ModelFile& file, mdl::ModelRecord& model, unsigned width, Index* target) {
    for (std::uint32_t i = 0; i < model.indexCount; ++i) {
        auto index = file.ReadVertexIndex(width);
        if (static_cast<std::uint32_t>(index) >= model.vertexCount)
            throw InvalidModel{};
        model.indices[i] = index;
        target[i] = static_cast<Index>(index);
    }
}
} // namespace

bool CreateVertexBuffers(mdl::ModelRecord& model, IDirect3DDevice9* device,
                         unsigned additionalUvs) {
    if (!device)
        return false;
    const auto format = mdl::ModelVertexFormat(additionalUvs);
    const auto create = [&](mdl::VertexFormat layout, IDirect3DVertexBuffer9** buffer) {
        return device->CreateVertexBuffer(BufferSize(model.vertexCount, layout.stride),
                                          D3DUSAGE_WRITEONLY, layout.fvf, D3DPOOL_MANAGED, buffer,
                                          nullptr) == D3D_OK;
    };
    if (!create(format, &model.vertexBuffer))
        return BufferError(model, model.englishUI ? "open file" : kTitleOpenFailJp);
    if (!create(mdl::kEdgeFormat, &model.vertexBuffer2))
        return BufferError(model, model.englishUI ? "open file" : kTitleLoad2Jp);
    return true;
}

bool ReadIndices(ModelFile& file, mdl::ModelRecord& model, IDirect3DDevice9* device,
                 unsigned width) {
    file.Read(model.indexCount);
    if (!model.indexCount)
        return true;
    if (!device)
        return false;
    file.Require(model.indexCount, width);
    const bool wide = width == 4;
    auto& buffer = model.indexBuffer;
    if (device->CreateIndexBuffer(BufferSize(model.indexCount, wide ? 4 : 2), 0,
                                  wide ? D3DFMT_INDEX32 : D3DFMT_INDEX16, D3DPOOL_MANAGED, &buffer,
                                  nullptr) != D3D_OK)
        return BufferError(model, "CreateIndexBuffer");
    model.indices = AllocateUninitialized<std::int32_t>(model.indexCount);
    void* data = nullptr;
    if (buffer->Lock(0, 0, &data, 0) != D3D_OK)
        return BufferError(model, "pIndBuf->Lock");
    struct Unlock {
        IDirect3DIndexBuffer9* buffer;
        ~Unlock() { buffer->Unlock(); }
    } unlock{buffer};
    if (wide)
        ReadFaces(file, model, width, static_cast<std::uint32_t*>(data));
    else
        ReadFaces(file, model, width, static_cast<std::uint16_t*>(data));
    return true;
}

void ReadMaterialColors(ModelFile& file, mdl::ModelMaterialRecord& material,
                        MaterialFormat format) {
    file.Read(material.diffuse);
    std::memcpy(material.diffuseMirror, material.diffuse, sizeof material.diffuseMirror);
    if (format == MaterialFormat::pmd)
        file.Read(material.specularPower);
    file.Read(material.specular);
    if (format == MaterialFormat::pmx)
        file.Read(material.specularPower);
    file.Read(material.ambient);
}

void ReadMaterialFaces(ModelFile& file, mdl::ModelMaterialRecord& material,
                       std::uint32_t& remaining) {
    file.Read(material.faceVertexCount);
    const auto count = static_cast<std::uint32_t>(material.faceVertexCount);
    if (count > remaining)
        throw InvalidModel{};
    remaining -= count;
}
} // namespace mikudancestudio::model_load
