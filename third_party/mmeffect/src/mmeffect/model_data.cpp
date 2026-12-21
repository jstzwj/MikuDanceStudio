// model_data.cpp - see model_data.h
#include "model_data.h"

#include <cstdint>
#include <utility>
#include <cstdlib>
#include <cstring>

#include "MMDExport.h"   // ExpGetPmd* host exports (MikuMikuDance.exe)
#include "mmhack_api.h"  // GetMaterialName state query

#include "mme_util.h"

namespace mme {

ModelData::ModelData(IDirect3DDevice9* device,
                     unsigned long long objectId,
                     const char* filename,
                     int kind,
                     unsigned int materialCount,
                     IUnknown* reservedObject)
    : device_(device)
    , objectId_(objectId)
    , filename_(filename)
    , isModel_(kind == 1)
    , materialCount_(static_cast<int>(materialCount))
    , reserved_(reservedObject)
{
    BuildName();
    BuildNameTable();
    BuildMaterialNames();
}

void ModelData::setSceneEffect(const SasEffect& effect)
{
    scriptClass_ = effect.scriptClass;
    renderClass_ = effect.scriptOrder;
    drawsGeometry_ = effect.drawsGeometry;
}

void ModelData::cancelSceneRun()
{
    if (runState_) {
        runState_->restore(device());
        endSceneRun();
    }
}

void ModelData::clearSasBinding()
{
    cancelSceneRun();
    scriptClass_ = kSasClassObject;
    renderClass_ = kSasOrderStandard;
    drawsGeometry_ = true;
}

void ModelData::BuildName()
{
    char fname[256];
    char ext[256];
    errno_t err = _splitpath_s(filename_ != nullptr ? filename_ : "",
                               nullptr, 0, nullptr, 0, fname, sizeof(fname), ext, sizeof(ext));
    if (err == 0) {
        name_ = fname;
        name_ += ext;
    } else {
        name_ = "(null)";
    }
}

void ModelData::BuildNameTable()
{
    if (isAccessory()) {
        static constexpr std::pair<const char*, AccessoryItem> items[] = {
            {"X", AccessoryItem::X}, {"Y", AccessoryItem::Y}, {"Z", AccessoryItem::Z},
            {"XYZ", AccessoryItem::XYZ},
            {"Rx", AccessoryItem::Rx}, {"Ry", AccessoryItem::Ry}, {"Rz", AccessoryItem::Rz},
            {"Rxyz", AccessoryItem::Rxyz},
            {"Si", AccessoryItem::Size}, {"Tr", AccessoryItem::Transparency},
        };
        for (const auto& [name, item] : items)
            nameToIndex_.emplace(name, static_cast<int>(item));
        return;
    }

    const int count = ExpGetPmdNum();
    for (int model = 0; model < count; ++model) {
        if (reinterpret_cast<uintptr_t>(ExpGetPmdID(model)) != objectId_)
            continue;

        const int bones = ExpGetPmdBoneNum(model);
        for (int i = 0; i < bones; ++i) {
            const auto* name = ExpGetPmdBoneName(model, i);
            nameToIndex_[name ? name : ""] = i;
        }
        const int morphs = ExpGetPmdMorphNum(model);
        for (int i = 0; i < morphs; ++i) {
            const auto* name = ExpGetPmdMorphName(model, i);
            nameToIndex_[name ? name : ""] = -1 - i;
        }
        break;
    }
}

void ModelData::BuildMaterialNames()
{
    materialNamesJp_.resize(materialCount_);
    materialNamesEn_.resize(materialCount_);
    if (isAccessory())
        return;
    for (int i = 0; i < materialCount_; ++i) {
        if (const auto* name = GetMaterialName(objectId_, i, 0))
            materialNamesJp_[i] = name;
        if (const auto* name = GetMaterialName(objectId_, i, 1))
            materialNamesEn_[i] = name;
    }
}

const int* ModelData::findNameIndex(const std::string& name) const
{
    const auto it = nameToIndex_.find(name);
    return it == nameToIndex_.end() ? nullptr : &it->second;
}

int ModelData::vertexCount()
{
    if (vertexCount_ >= 0 || !device_)
        return vertexCount_;

    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> vertices;
    UINT offset = 0, stride = 0;
    D3DVERTEXBUFFER_DESC desc{};
    if (SUCCEEDED(device_->GetStreamSource(0, &vertices, &offset, &stride)) &&
        vertices && stride && SUCCEEDED(vertices->GetDesc(&desc)))
        vertexCount_ = static_cast<int>(desc.Size / stride);
    return vertexCount_;
}

void ModelData::updatePlan(int hostIndex)
{
    ObjectPlanState plan;
    plan.hostIndex = hostIndex;
    if (isModel()) {
        plan.renderOrder = std::abs(ExpGetPmdOrder(hostIndex));
        plan.visible = ExpGetPmdDisp(hostIndex) != 0;
    } else {
        plan.renderOrder = std::abs(ExpGetAcsOrder(hostIndex));
        plan.world = ExpGetAcsWorldMat(hostIndex);
        plan.visible = ExpGetAcsDisp(hostIndex) != 0;
    }
    setPlan(plan);
}

void ModelData::resetFrame()
{
    resetPass();
    plan_ = {};
}

void ModelData::resetPass()
{
    drawTypeIndex_ = -1;
    snapshot_.subset_index = -1;
    snapshot_.draw_type = MMH_DRAW_NORMAL_NOSELFSHADOW;
    snapshot_.draw_type_index = 0;
    snapshot_.binding_context = nullptr;
    snapshot_.base_texture = nullptr;
    snapshot_.toon_texture = nullptr;
    snapshot_.sphere_texture = nullptr;
    snapshot_.sphere_mode = MMH_SPHERE_NONE;
    snapshot_.toon_used = false;
    snapshot_.effect_file_used = false;
    snapshot_.base_texture_present = false;
    endSceneRun();
}

} // namespace mme
