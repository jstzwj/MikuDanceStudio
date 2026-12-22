#ifndef MME_SAS_EXEC_H_
#define MME_SAS_EXEC_H_

#include <d3d9.h>
#include <d3dx9.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sas_interpreter.h"
#include "anime_texture.h"
#include "texture_value.h"
#include "render_targets.h"

namespace mme {

// Scripts in other effects may use the same depth placeholder.
void SasRegisterDepthSurface(IDirect3DBaseTexture9* texture,
                             IDirect3DSurface9* surface);
void SasUnregisterDepthSurface(IDirect3DBaseTexture9* texture);
// Returns whether `texture` is registered at all; *surface receives the
// registered surface (possibly null - a null surface is a legitimate
// "bind NULL" outcome, not a miss).
bool SasFindDepthSurface(IDirect3DBaseTexture9* texture,
                         IDirect3DSurface9** surface);

// The command stream is shared by technique and pass scripts.
enum class SasOp {
    Pass = 0,
    RenderColorTarget0 = 1,
    RenderColorTarget1 = 2,
    RenderColorTarget2 = 3,
    RenderColorTarget3 = 4,
    RenderDepthStencilTarget = 5,
    ClearSetColor = 6,
    ClearSetDepth = 7,
    ClearColor = 8,
    ClearDepth = 9,
    DrawGeometry = 10,
    DrawBuffer = 11,
    ScriptExternal = 12,
    LoopByCount = 13,
    LoopGetIndex = 14,
    LoopEnd = 15
};

struct SasInstruction {
    SasOp op;
    D3DXHANDLE handle = nullptr;  // Pass or effect parameter
    int cubeFace = -1;
};

// An absent annotation requests default drawing. An empty script draws nothing.
using SasScript = std::vector<SasInstruction>;

struct OffscreenOverrides {
    std::map<std::pair<unsigned long long, int>, std::string> effectOverrides;
    std::map<std::pair<unsigned long long, int>, bool> shownOverrides;

    bool empty() const { return effectOverrides.empty() && shownOverrides.empty(); }
    bool hasMaterials(unsigned long long id) const {
        const auto contains = [id](const auto& rows) {
            const auto it = rows.lower_bound({id, 0});
            return it != rows.end() && it->first.first == id;
        };
        return contains(effectOverrides) || contains(shownOverrides);
    }

    void eraseObject(unsigned long long id, int firstSubset = -1) {
        const auto erase = [id, firstSubset](auto& rows) {
            auto it = rows.lower_bound({id, firstSubset});
            while (it != rows.end() && it->first.first == id)
                it = rows.erase(it);
        };
        erase(effectOverrides);
        erase(shownOverrides);
    }
};

struct TextureDimensions {
    int width = -1;
    int height = -1;
    int depth = -1;
};

struct SasResource : OffscreenOverrides {
    D3DXHANDLE param = nullptr;
    std::string name;
    SasSemanticId semanticId = kSasTexture;
    D3DXPARAMETER_TYPE textureType = D3DXPT_TEXTURE;
    TextureDimensions dimensions;
    std::optional<std::array<float, 2>> viewportRatio;
    int mipLevels = -1;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    std::string resourceName;
    std::string functionName;
    std::string functionTarget;

    std::string description;
    std::vector<std::pair<std::string, std::string>> defaultEffectMap;
    DWORD clearColorArgb = 0;
    float clearDepth = 0;
    bool antiAlias = false;
    bool hasClearColor = false;
    bool hasClearDepth = false;
    D3DMULTISAMPLE_TYPE offscreenMsType = D3DMULTISAMPLE_NONE;
    DWORD offscreenMsQuality = 0;
    unsigned char passSnapshotGate = 0;
    unsigned char passSnapshotFailed = 0;

    Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> offscreenDepth;
    std::shared_ptr<IDirect3DBaseTexture9> texture;
};

struct SasRuntimeParameter {
    D3DXHANDLE handle;
    SasSemanticId semantic;
    UINT columns;
    bool light;
    std::size_t resourceIndex = 0;
};

struct SasBindings {
    std::vector<SasRuntimeParameter> frame;
    std::vector<SasRuntimeParameter> model;
    std::vector<SasRuntimeParameter> material;
};

enum class ControlOutput { Visibility, Scalar, Vector3, Vector4, Matrix };

struct SasControlObject {
    D3DXHANDLE  param = 0;
    std::string objectName;
    std::string itemName;
    ControlOutput output = ControlOutput::Scalar;
};

struct SasPass {
    D3DXHANDLE handle = nullptr;
    std::string name;
    int index = 0;
    bool needsPsize15 = false;
    bool hasCustomShaders = false;
    bool shaderMixOk = true;
    std::optional<SasScript> script;
};

struct SasTechnique {
    D3DXHANDLE handle = nullptr;
    std::string name;
    int mmdPass = kSasPassObject;
    // Unspecified material flags match both states.
    signed char useTexture = -1;
    signed char useSpheremap = -1;
    signed char useToon = -1;
    bool hardwareOk = true;
    bool shaderMixOk = true;
    bool shaderCapsOk = true;
    bool empty = false;
    bool allSubsets = true;
    std::map<int, int> subsets;
    std::vector<SasPass> passes;
    std::map<D3DXHANDLE, size_t> passIndices;
    std::optional<SasScript> script;
};

struct SasEffect {
    ID3DXEffect* effect = nullptr; // Owned by the effect engine
    IDirect3DDevice9* device = nullptr;
    UINT viewportWidth = 0;
    UINT viewportHeight = 0;
    std::string path;
    std::string log;
    bool hasErrors = false;
    bool runFailed = false; // A script failure disables this effect until reload.
    bool drawsGeometry = false;
    int scriptClass = kSasClassObject;
    int scriptOrder = kSasOrderStandard;
    bool postEffect = false;

    // STANDARDSGLOBAL can replace the declaration order.
    std::vector<D3DXHANDLE> techniqueOrder;
    std::vector<SasTechnique> techniques;
    SasBindings bindings;
    std::vector<SasResource> resources;
    std::vector<AnimationBinding> animations;
    std::vector<TextureValue> textureValues;
    std::vector<SasControlObject> controls;
};

bool SasCompileScript(SasEffect& sas, SasTechnique& technique, std::string_view text,
                      SasPass* pass = nullptr);

void SasLogLine(SasEffect* sas, const char* line);
void SasLogFormat(SasEffect* sas, const char* fmt, ...);

struct SasLoopFrame {
    unsigned commandIndex;
    int count;
    int iteration = 0;
};

struct SasRunState {
    explicit SasRunState(IDirect3DDevice9* device = nullptr);

    void restore(IDirect3DDevice9* device);

    unsigned commandIndex = 0;
    unsigned redirectedMask = 0;
    MmeTargetSet saved;
    D3DVIEWPORT9 currentViewport{};
    D3DCOLOR clearColor = 0;
    float clearDepth = 1.0f;
    std::vector<SasLoopFrame> loopStack;
    bool suspended = false;
};

enum class SasRunMode { ToExternal, ToEnd };

// ScriptExternal leaves the loop stack and targets in place for the scene draw.
HRESULT SasRunTechnique(SasEffect& sas, const SasTechnique& technique,
                        IDirect3DDevice9* device, SasRunState& state,
                        SasRunMode mode = SasRunMode::ToEnd);

int SasFindTechniqueIndex(const SasEffect* sas, D3DXHANDLE handle);

}  // namespace mme

#endif  // MME_SAS_EXEC_H_
