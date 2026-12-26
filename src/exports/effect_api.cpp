// The plugin ABI enumerates occupied slots. Draw order and active object identity
// are independent of those indices.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>

#include "mikudancestudio/charset_conv.hpp"
#include <d3dx9.h>
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/accessory_transform.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace {

using mikudancestudio::MMDApp;
namespace mdl = mikudancestudio::mdl;

template <class T, std::size_t N> T* OccupiedSlot(T* const (&slots)[N], int index) {
    if (index < 0)
        return nullptr;
    for (auto* object : slots)
        if (object && index-- == 0)
            return object;
    return nullptr;
}

mdl::ModelRecord* ModelByIndex(const MMDApp* app, int index) {
    return OccupiedSlot(app->state.modelSlots, index);
}

mdl::AccessoryRecord* AcsByIndex(const MMDApp* app, int index) {
    return OccupiedSlot(app->state.accessorySlots, index);
}

int CountAcs(const MMDApp* app) {
    int count = 0;
    for (const auto* accessory : app->state.accessorySlots)
        if (accessory)
            ++count;
    return count;
}

int DrawOrder(MMDApp& app, const mdl::ModelRecord& model) {
    return model.comboSelIndex + std::min(CountAcs(&app), app.AccessoryRenderSplitOrder());
}

int DrawOrder(MMDApp& app, const mdl::AccessoryRecord& accessory) {
    const int order = accessory.order + 1;
    if (accessory.order < app.AccessoryRenderSplitOrder())
        return -order;
    return order + mikudancestudio::GetPmdNum(&app);
}

template <class Query> int QueryActiveObject(MMDApp& app, int fallback, Query query) {
    const auto* active = app.ActiveRenderObject();
    if (!active)
        return fallback;
    for (const auto* accessory : app.state.accessorySlots)
        if (active == accessory)
            return query(*accessory);
    for (const auto* model : app.state.modelSlots)
        if (active == model)
            return query(*model);
    return fallback;
}

} // namespace

extern "C" {

__declspec(dllexport) int ExpGetPmdNum() {
    return mikudancestudio::GetPmdNum(mikudancestudio::g_Block);
}

__declspec(dllexport) char* ExpGetPmdFilename(int index) {
    MMDApp* app = mikudancestudio::g_Block;
    mdl::ModelRecord* model = ModelByIndex(app, index);
    if (model == nullptr)
        return nullptr;
    char* out = reinterpret_cast<char*>(app->state.sjisOut);
    mikudancestudio::WideToSjis(app->Renderer(), out, model->path, 0x100);
    return out;
}

// MMHack needs the original wide path, including characters outside Shift JIS.
const wchar_t* MmdModelPathW(int index) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    return (model != nullptr) ? model->path : nullptr;
}

__declspec(dllexport) int ExpGetPmdOrder(int index) {
    auto& app = *mikudancestudio::g_Block;
    const auto* model = ModelByIndex(&app, index);
    return model ? DrawOrder(app, *model) : 0;
}

__declspec(dllexport) int ExpGetPmdMatNum(int index) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return 0;
    return static_cast<int>(model->materialCount);
}

__declspec(dllexport) float* ExpGetPmdMaterial(float* out, int index, int mat) {
    std::memset(out, 0, sizeof(D3DMATERIAL9));
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return out;
    const std::uint32_t count = model->materialCount;
    if (static_cast<std::uint32_t>(mat) <= count) {
        const mikudancestudio::mdl::ModelMaterialRecord& rec =
            model->materials[static_cast<std::size_t>(mat)];
        std::memcpy(out, &rec, sizeof(D3DMATERIAL9));
    }
    return out;
}

__declspec(dllexport) int ExpGetPmdBoneNum(int index) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return 0;
    return static_cast<int>(model->boneCount);
}

__declspec(dllexport) char* ExpGetPmdBoneName(int index, int bone) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return nullptr;
    return model->boneTable[bone].name;
}

__declspec(dllexport) float* ExpGetPmdBoneWorldMat(float* out, int index, int bone) {
    D3DXMATRIX result;
    D3DXMatrixIdentity(&result);
    if (const auto* model = ModelByIndex(mikudancestudio::g_Block, index)) {
        const auto& boneRecord = model->boneTable[bone];
        D3DXMATRIX translation;
        D3DXMatrixTranslation(&translation, boneRecord.position[0], boneRecord.position[1],
                              boneRecord.position[2]);
        D3DXMATRIX world;
        std::memcpy(&world, boneRecord.matInit, sizeof(world));
        D3DXMatrixMultiply(&result, &result, &translation);
        D3DXMatrixMultiply(&result, &result, &world);
    }
    std::memcpy(out, &result, sizeof(result));
    return out;
}

__declspec(dllexport) int ExpGetPmdMorphNum(int index) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return 0;
    return static_cast<int>(model->morphCount);
}

__declspec(dllexport) char* ExpGetPmdMorphName(int index, int morph) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return nullptr;
    return model->morphs[morph].name;
}

__declspec(dllexport) float ExpGetPmdMorphValue(int index, int morph) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return 0.0f;
    return model->morphs[morph].value;
}

__declspec(dllexport) int ExpGetPmdDisp(int index) {
    mdl::ModelRecord* model = ModelByIndex(mikudancestudio::g_Block, index);
    if (model == nullptr)
        return 0;
    return static_cast<unsigned char>(model->loadComplete);
}

__declspec(dllexport) void* ExpGetPmdID(int index) {
    return ModelByIndex(mikudancestudio::g_Block, index);
}

__declspec(dllexport) int ExpGetAcsNum() {
    return CountAcs(mikudancestudio::g_Block);
}

__declspec(dllexport) int ExpGetPreAcsNum() {
    return mikudancestudio::g_Block->state.accessoryRenderSplitOrder;
}

__declspec(dllexport) char* ExpGetAcsFilename(int index) {
    MMDApp* app = mikudancestudio::g_Block;
    mikudancestudio::mdl::AccessoryRecord* acc = AcsByIndex(app, index);
    if (acc == nullptr)
        return nullptr;
    char* out = reinterpret_cast<char*>(app->state.sjisOut);
    mikudancestudio::WideToSjis(app->Renderer(), out, acc->sourcePath, 0x100);
    return out;
}

const wchar_t* MmdAcsPathW(int index) {
    mikudancestudio::mdl::AccessoryRecord* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return (acc != nullptr) ? acc->sourcePath : nullptr;
}

__declspec(dllexport) int ExpGetAcsOrder(int index) {
    auto& app = *mikudancestudio::g_Block;
    const auto* accessory = AcsByIndex(&app, index);
    return accessory ? DrawOrder(app, *accessory) : 0;
}

__declspec(dllexport) float* ExpGetAcsWorldMat(float* out, int index) {
    auto* app = mikudancestudio::g_Block;
    if (const auto* accessory = AcsByIndex(app, index)) {
        const auto world = mikudancestudio::AccessoryWorldMatrix(*app, *accessory);
        mikudancestudio::d3dx::StoreMatrix(out, world);
    } else {
        std::memset(out, 0, sizeof(D3DMATRIX));
    }
    return out;
}

__declspec(dllexport) float ExpGetAcsX(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->position[0] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsY(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->position[1] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsZ(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->position[2] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsRx(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->rotation[0] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsRy(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->rotation[1] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsRz(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->rotation[2] : 0.0f;
}
__declspec(dllexport) float ExpGetAcsSi(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? static_cast<float>(acc->scale * 10.0) : 0.0f;
}
__declspec(dllexport) float ExpGetAcsTr(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    return acc != nullptr ? acc->opacity : 0.0f;
}

__declspec(dllexport) int ExpGetAcsDisp(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    if (acc == nullptr)
        return 0;
    return acc->visible;
}

__declspec(dllexport) void* ExpGetAcsID(int index) {
    return AcsByIndex(mikudancestudio::g_Block, index);
}

__declspec(dllexport) int ExpGetAcsMatNum(int index) {
    const auto* acc = AcsByIndex(mikudancestudio::g_Block, index);
    if (acc == nullptr)
        return 0;
    return static_cast<int>(acc->materialCount);
}

__declspec(dllexport) float* ExpGetAcsMaterial(float* out, int index, int mat) {
    const auto* accessory = AcsByIndex(mikudancestudio::g_Block, index);
    if (accessory && mat >= 0 && static_cast<unsigned>(mat) < accessory->materialCount)
        std::memcpy(out, &accessory->materials[mat], sizeof(D3DMATERIAL9));
    else
        std::memset(out, 0, sizeof(D3DMATERIAL9));
    return out;
}

__declspec(dllexport) int ExpGetCurrentObject() {
    auto& app = *mikudancestudio::g_Block;
    return QueryActiveObject(app, 0, [&](const auto& object) { return DrawOrder(app, object); });
}

__declspec(dllexport) int ExpGetCurrentMaterial() {
    return QueryActiveObject(*mikudancestudio::g_Block, -1, [](const auto& object) {
        return static_cast<int>(object.currentMaterial);
    });
}

__declspec(dllexport) int ExpGetCurrentTechnic() {
    return mikudancestudio::g_Block->state.activeRenderPass;
}

__declspec(dllexport) void ExpSetRenderRepeatCount(int count) {
    mikudancestudio::g_Block->state.renderPassCount = count;
}

__declspec(dllexport) int ExpGetRenderRepeatCount() {
    return mikudancestudio::g_Block->state.renderPassCount;
}

__declspec(dllexport) int ExpGetEnglishMode() {
    return mikudancestudio::g_Block->state.englishUI;
}

__declspec(dllexport) float ExpGetFrameTime() {
    MMDApp* app = mikudancestudio::g_Block;
    if (app->state.playbackActive != 0)
        return app->state.playbackCursorSeconds;
    const auto frame = static_cast<std::uint32_t>(app->state.currentFrame);
#ifdef _WIN64
    return static_cast<float>(frame) / 30.0f;
#else
    return static_cast<float>(static_cast<double>(frame) / 30.0);
#endif
}

} // extern "C"
