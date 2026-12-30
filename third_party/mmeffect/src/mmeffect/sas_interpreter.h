#ifndef MME_SAS_INTERPRETER_H_
#define MME_SAS_INTERPRETER_H_

#include <d3d9.h>
#include <d3dx9.h>

#include <array>
#include <string>
#include <vector>

namespace mme {

struct SasEffect;

struct EffectViewport {
    UINT width = 0;
    UINT height = 0;

    static EffectViewport current(IDirect3DDevice9* device);
};

enum SasSemanticId {
    kSasUnknownSemantic = -1,
    kSasWorld = 0x00,
    kSasWorldInverse = 0x01,
    kSasWorldTranspose = 0x02,
    kSasWorldInverseTranspose = 0x03,
    kSasView = 0x04,
    kSasViewInverse = 0x05,
    kSasViewTranspose = 0x06,
    kSasViewInverseTranspose = 0x07,
    kSasProjection = 0x08,
    kSasProjectionInverse = 0x09,
    kSasProjectionTranspose = 0x0A,
    kSasProjectionInverseTranspose = 0x0B,
    kSasWorldView = 0x0C,
    kSasWorldViewInverse = 0x0D,
    kSasWorldViewTranspose = 0x0E,
    kSasWorldViewInverseTranspose = 0x0F,
    kSasViewProjection = 0x10,
    kSasViewProjectionInverse = 0x11,
    kSasViewProjectionTranspose = 0x12,
    kSasViewProjectionInverseTranspose = 0x13,
    kSasWorldViewProjection = 0x14,
    kSasWorldViewProjectionInverse = 0x15,
    kSasWorldViewProjectionTranspose = 0x16,
    kSasWorldViewProjectionInverseTranspose = 0x17,
    kSasDiffuse = 0x18,
    kSasAmbient = 0x19,
    kSasEmissive = 0x1A,
    kSasSpecular = 0x1B,
    kSasToonColor = 0x1C,
    kSasEdgeColor = 0x1D,
    kSasSpecularPower = 0x1E,
    kSasPosition = 0x1F,
    kSasDirection = 0x20,
    kSasViewportPixelSize = 0x21,
    kSasTime = 0x22,
    kSasElapsedTime = 0x23,
    kSasTime2 = 0x24,
    kSasElapsedTime2 = 0x25,
    kSasRenderColorTarget = 0x26,
    kSasRenderDepthStencilTarget = 0x27,
    kSasControlObject = 0x28,
    kSasMaterialTexture = 0x29,
    kSasMaterialSphereMap = 0x2A,
    kSasMaterialToonTexture = 0x2B,
    kSasTexture = 0x2C,
    kSasAnimatedTexture = 0x2D,
    kSasOffScreenRenderTarget = 0x2E,
    kSasMousePosition = 0x2F,
    kSasLeftMouseDown = 0x30,
    kSasMiddleMouseDown = 0x31,
    kSasRightMouseDown = 0x32,
    kSasTextureValue = 0x33,
    kSasEffectWorld = 0x34,
    kSasRotation = 0x36,
    kSasEdgeLighting = 0x39,
    kSasSpecularLighting = 0x3A,
    kSasDiffuseLighting = 0x3B,
    kSasParthf = 0x3C,
    kSasSphereAdd = 0x3D,
    kSasTransparent = 0x3E,
    kSasUseTexture = 0x3F,
    kSasUseSphereMap = 0x40,
    kSasUseSubtexture = 0x41,
    kSasUseToon = 0x42,
    kSasVertexCount = 0x43,
    kSasSubsetCount = 0x44,
    kSasAdditiveBlend = 0x45,
    kSasAddingTexture = 0x4A,
    kSasMultiplyingTexture = 0x4B,
    kSasAddingSphereTexture = 0x4C,
    kSasMultiplyingSphereTexture = 0x4D,
    kSasGroundShadowColor = 0x4E,
};

enum SasScriptClass {
    kSasClassObject = 0,        // "object"        (default)
    kSasClassScene = 1,         // "scene"
    kSasClassSceneOrObject = 2  // "sceneorobject"
};

enum SasScriptOrder {
    kSasOrderStandard = 0,     // "standard"
    kSasOrderPreprocess = 1,   // "preprocess"
    kSasOrderPostprocess = 2   // "postprocess"
};

enum SasMmdPass {
    kSasPassObject = 0,    // "object"    - plain object draw
    kSasPassObjectSS = 1,  // "object_ss" - object draw while self-shadow is on
    kSasPassShadow = 2,    // "shadow"    - shadow map draw
    kSasPassEdge = 3,      // "edge"      - outline draw
    kSasPassZplot = 4      // "zplot"     - z-plot draw
};

// The caller owns the effect. Failed loads return the accumulated diagnostics.
SasEffect* SasParse(ID3DXEffect* effect, const std::string& pathAnsi,
                    IDirect3DDevice9* device, std::string* outFailureLog = nullptr,
                    EffectViewport viewport = {});

void SasUnload(SasEffect* sas);

// Restore default-pool resources after the effect has processed OnResetDevice.
HRESULT SasRecreateResources(SasEffect* sas, IDirect3DDevice9* device);

// S_FALSE leaves the assignment and all its child turns unchanged.
HRESULT SasRefreshViewport(SasEffect* sas, IDirect3DDevice9* device, EffectViewport viewport = {});

// Lost-device half for resources created in D3DPOOL_DEFAULT. Must run before
// IDirect3DDevice9::Reset; recreation alone after Reset is too late.
void SasReleaseDeviceResources(SasEffect* sas);

SasScriptOrder SasGetScriptOrder(const SasEffect* sas);
const char* SasGetLog(const SasEffect* sas);
bool SasHadErrors(const SasEffect* sas);

// Select in script order. If every match fails validation, return the last
// rejected handle for diagnostics. No matching technique is a valid fallback.
D3DXHANDLE SasSelectTechnique(const SasEffect* sas, int drawMode, int subset,
                              bool useTexture, bool useSpheremap, bool useToon,
                              bool* validMatch);

// A missing match allows fallback drawing. A matching technique with no
// valid alternative rejects just this assignment, leaving the source shared.
std::string SasValidateTechniqueSelections(const SasEffect* sas, int materialCount);

class SasTechniqueTable {
public:
    void build(const SasEffect& effect, int materialCount);
    int select(int mode, int subset, bool texture, bool sphere, bool toon) const;

private:
    std::array<std::vector<int>, kSasPassZplot + 1> modes_;
};

enum class SasDraw { Geometry, Buffer };

struct SasHostCallbacks {
    void* ctx = nullptr;
    long (*RunPass)(void* ctx, SasEffect* sas, SasDraw draw, int passIndex) = nullptr;
    unsigned long (*GetClearColor)(void* ctx) = nullptr;
};

void SasSetHostCallbacks(const SasHostCallbacks& callbacks);

}  // namespace mme

#endif  // MME_SAS_INTERPRETER_H_
