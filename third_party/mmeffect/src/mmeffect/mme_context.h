#pragma once

#include "model_name_registry.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <d3d9.h>

#include <wrl/client.h>
#include "render_snapshot.h"
#include "render_targets.h"
#include "sas_interpreter.h"

namespace mme {

class MmeContext;
class ModelData;
struct MaterialBinding;
struct LoadedEffect;
struct SasEffect;
struct SasResource;
struct SasTechnique;

struct MmeDrawContext {
    ModelData* model = nullptr;
    MaterialBinding* binding = nullptr;
    SasTechnique* technique = nullptr;
};

struct MmeVertexIndices {
    std::map<DWORD, Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9>> declarations;
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> buffer;
    UINT capacity = 0;
};

// Slots own the surfaces. The active set tracks which ones were used this frame.
struct MmeSnapshotCache {
    explicit MmeSnapshotCache(IDirect3DDevice9* device) : device(device) {}
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device;

    struct Key {
        unsigned int width, height;
        D3DFORMAT format;
        bool operator<(const Key& other) const {
            return std::tie(width, height, format) <
                   std::tie(other.width, other.height, other.format);
        }
    };
    struct ReleaseSurface {
        void operator()(IDirect3DSurface9* surface) const {
            if (surface != nullptr) surface->Release();
        }
    };
    using Surface = std::unique_ptr<IDirect3DSurface9, ReleaseSurface>;
    struct Slot {
        std::map<Key, Surface> exactSize;
        std::map<D3DFORMAT, Surface> atLeastSize;

        IDirect3DSurface9* Find(const Key& key, bool allowLarger);
        void Store(const Key& key, bool allowLarger, Surface surface);
        void Prune(const std::set<IDirect3DSurface9*>& active, bool allowLarger);
    };
    Slot colors[4];
    Slot depth;
    std::set<IDirect3DSurface9*> active;

    void DiscardInactiveFamily(bool allowLarger);
    void ReleaseSurfaces();
    void Prune();
};

// A render turn belongs to an assignment's OFFSCREENRENDERTARGET resource.
// Its stable ID is scoped by (parent turn, object, subset, resource name).
// Techniques are selected from the binding in the active turn at draw time.
struct MmeRenderPassItem {
    ModelData* carrier = nullptr;
    unsigned int turnId = 0;
    MaterialBinding* assignment = nullptr;
    SasResource* offscreen = nullptr;

    MmeRenderPassItem() = default;
    MmeRenderPassItem(ModelData* c, SasResource* o, unsigned int id = 0)
        : carrier(c), turnId(id), offscreen(o) {}
};

class EffectOwnerManager {
public:
    struct BindingKey {
        unsigned turnId;
        ModelData* model;
        int subset;

        bool operator<(const BindingKey& other) const {
            if (turnId != other.turnId)
                return turnId < other.turnId;
            if (model != other.model)
                return std::less<ModelData*>{}(model, other.model);
            return subset < other.subset;
        }
    };

    explicit EffectOwnerManager(MmeContext& context);
    ~EffectOwnerManager();

    const auto& bindings() const { return bindings_; }
    MaterialBinding* find(BindingKey key, bool inherit = false) const;
    MaterialBinding* replace(BindingKey key, std::unique_ptr<MaterialBinding> binding);
    MaterialBinding* load(BindingKey key, const std::string& path, EffectViewport viewport = {});
    MaterialBinding* resolve(BindingKey key, const std::string& path, const SasResource* target = nullptr);
    void invalidateTurn(unsigned turnId);
    MaterialBinding* suspend(MaterialBinding& binding);
    bool reloadFiles(bool force);
    void drop(BindingKey key);
    void dropAll(ModelData* model, int firstSubset = -1);
    void forget(ModelData* model);
    void resetMaterials(ModelData* model);
    void retainSceneEffects();
    bool releasePreviousMainEffects();
    void pruneTurns(const std::set<MaterialBinding*>& used);
    unsigned turnId(MaterialBinding& binding, const std::string& name);

private:
    using Bindings = std::map<BindingKey, std::unique_ptr<MaterialBinding>>;
    void retire(Bindings::iterator entry, MaterialBinding* replacement = nullptr);
    void clearOverrides(unsigned long long objectId, int firstSubset);

    MmeContext& context_;
    Bindings bindings_;
    std::map<BindingKey, std::shared_ptr<LoadedEffect>> previousScene_;
    unsigned nextTurnId_ = 0;
};

class StateBlockPool {
public:
    explicit StateBlockPool(IDirect3DDevice9* device) : device_(device) {}

    // Captures are borrowed until the frame ends. Repeats share one cursor.
    IDirect3DStateBlock9* capture();
    void beginFrame() { next_ = 0; }
    void clear();

private:
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    std::vector<Microsoft::WRL::ComPtr<IDirect3DStateBlock9>> blocks_;
    size_t next_ = 0;
};

enum class SceneStage { Pending, Drawing, Finished };

class MmeContext {
public:
    explicit MmeContext(IDirect3DDevice9* device);
    ~MmeContext();
    MmeContext(const MmeContext&) = delete;
    MmeContext& operator=(const MmeContext&) = delete;

    void SetCurrentTurn(const MmeRenderPassItem* item);
    void ReleaseDeviceResources();
    void FinishSnapshotFrame(bool editMode);
    void ReleaseMainSnapshotCache();

    IDirect3DDevice9* device() const { return device_.Get(); }
    const auto& models() const { return models_; }
    ModelData* findModel(unsigned long long id) const;
    ModelData* lookupDrawModel(unsigned long long id);
    ModelData* addModel(unsigned long long id, const char* filename, int kind,
                        unsigned materialCount, IUnknown* reserved = nullptr);
    void removeModel(unsigned long long id);

private:
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    std::vector<std::unique_ptr<ModelData>> models_;
    std::unordered_map<unsigned long long, ModelData*> modelRegistry_;

public:
    ModelNameRegistry<ModelData> modelsByName;
    MmeDrawContext activeDraw;
    MmeVertexIndices vertexIndices;

    // The host counts down through the offscreen turns to the main scene.
    std::vector<ModelData*> preprocess;
    std::vector<ModelData*> postprocess;
    std::vector<MmeRenderPassItem> renderPassList;
    unsigned char effectEnabled = 1;
    int lastRepeatCount = 0;
    ModelData* currentBindingObject = nullptr;
    SasResource* currentBindingOffscreen = nullptr;
    unsigned int currentBindingTurnId = 0;

    SceneStage sceneStage = SceneStage::Pending;
    ModelData* lastDrawnModel = nullptr;
    bool modelDrawStarted = false;
    StateBlockPool stateBlocks;
    IDirect3DStateBlock9* sceneState = nullptr;
    std::vector<RenderSnapshot> pendingSnapshots;
    D3DVIEWPORT9 lastPlanViewport{};
    bool refreshBackground = true;
    std::map<IDirect3DVertexBuffer9*, Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9>> backgroundFixedVbs;

    MmeTargetSet cachedTargetSet;
    MmeTargetSet persistentTargetSet;
    MmeTargetSet mainTargetSet;
    MmeSnapshotCache snapshotCache;
    bool snapshotReady = false;
    bool snapshotFailed = false;
    bool persistentClearUsed = false;
    bool persistentLayerEligible = false;
    bool allowLargerTargets = false;
    HRESULT snapshotError = S_OK;
    D3DCOLOR postClearColor = 0;
    std::map<IDirect3DSurface9*, D3DCOLOR> clearColorMap;
    std::map<IDirect3DSurface9*, float> clearDepthMap;

    // Bindings must be destroyed before the models they reference.
    EffectOwnerManager effects;
};

MmeContext* MmeGetContext();
void MmeRegisterModelData(unsigned long long objectId, const char* filename, int kind,
                          unsigned int materialCount, IUnknown* reservedObject);
void MmeUnregisterModelData(unsigned long long objectId);

void MmeRebuildRenderPassPlan();

void MmeStageClearColor(MmeContext* ctx, D3DCOLOR color);
void MmeStageClearDepth(MmeContext* ctx, float clearDepth);
void MmeEraseStagedClearColor(MmeContext* ctx);

// Scene scripts stage the live clear values before calling the device.
void MmeStageSceneClearRuntime(unsigned long flags, unsigned long color,
                               float depth);

} // namespace mme
