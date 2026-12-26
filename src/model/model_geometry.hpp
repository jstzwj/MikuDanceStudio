#pragma once

#include "model_file.hpp"
#include "mikudancestudio/model.hpp"

struct IDirect3DDevice9;

namespace mikudancestudio::model_load {
enum class MaterialFormat {
    pmd,
    pmx
};
bool CreateVertexBuffers(mdl::ModelRecord& model, IDirect3DDevice9* device, unsigned additionalUvs);
bool ReadIndices(ModelFile& file, mdl::ModelRecord& model, IDirect3DDevice9* device,
                 unsigned width);
void ReadMaterialColors(ModelFile& file, mdl::ModelMaterialRecord& material, MaterialFormat format);
void ReadMaterialFaces(ModelFile& file, mdl::ModelMaterialRecord& material,
                       std::uint32_t& remaining);
} // namespace mikudancestudio::model_load
