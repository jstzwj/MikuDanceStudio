// sas_exec.h - internal shared model of the SAS interpreter and the
// script compile/execute API (FUN_180018200 / FUN_18001bbc0 / FUN_18001bf80 /
// FUN_18001c760 / FUN_18001b7b0 ports). Included by sas_interpreter.cpp and
// sas_exec.cpp; public consumers only need sas_interpreter.h (SasEffect stays
// opaque there but the definition below is what makes the two translation
// units wireable).
//
// Evidence notes on the original layout (FUN_18000c470 locals):
//   - sas+0x00 : ID3DXEffect*
//   - sas+0x30 : scriptClass (0/1/2)   sas+0x34 : scriptOrder (0/1/2)
//   - sas+0x38 : error flag            sas+0x48/0x70 : log std::string
//   - sas+0x88 : technique map (FUN_18001f1a0 keyed by handle)
//   - sas+0xf8 : technique handle order vector - every technique in
//     declaration order (filled 0x18000c513-0x18000c598), REPLACED by only
//     the STANDARDSGLOBAL Script= names when a valid Script annotation
//     clears it at 0x18000d072. The selector sub_18001DB50 iterates this
//     vector (a1[31]/a1[32]) and nothing else; sas+0xb8 is not referenced
//     on the SAS parse path.
//   - sas+0xd8 : pass record map (FUN_18001f2d0 keyed by pass handle)
//   - sas+0x1b8: resource/texture object vector (param_1+0x37)
// The std containers below replace the original's raw MSVC layouts
// (behavioral equivalence, documented divergence - see
// PHASE3_IMPLEMENTATION_NOTES.md).
//
// Script execution model (FUN_18001bbc0, verified against the v0.37 x64
// binary): techniques execute through a RUNTIME state machine, not a compile
// -time unrolled list. The command walk keeps a persisted run state (command
// index + loop stack + saved render targets), so a technique can SUSPEND at
// ScriptExternal (case 0xC, single-step mode a4=1: store the next command
// index and return) while the host renders the scene into the targets the
// pre-suspension commands bound, then RESUME later (a4=0) to run the post
// -scene half. LoopByCount/LoopGetIndex/LoopEnd (ids 13/14/15) execute at
// runtime with a loop stack and read the live parameter values, and "Pass="
// compiles to an id-0 entry like the original (the compiler at 0x180018200
// references the token "pass" and the error "Error: unknown pass name: ").
#ifndef MME_SAS_EXEC_H_
#define MME_SAS_EXEC_H_

#include <d3d9.h>
#include <d3dx9.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <optional>
#include "anime_texture.h"
#include "texture_value.h"
#include "sas_interpreter.h"
#include "render_targets.h"

namespace mme {

// --- process-wide depth-target registry [qword_1800D9C48] ---
// The original keeps ONE global std::map<IDirect3DBaseTexture9*,
// IDirect3DSurface9*> for the whole process. Every RenderDepthStencilTarget
// (semantic 0x27) resource registers globalMap[texture] = surface at
// creation time [FUN_180011960 0x1800140e4-0x180014109: gated on
// semanticId == 0x27 && record texture != null, via sub_18001EC90 =
// operator[] + store], re-registers after a device-reset rebuild
// [sub_180014270 0x180014326 / sub_180016660 0x18001672a: the same
// insert-or-overwrite for every rebuilt 0x27 default-pool record], and
// ERASES the entry keyed by the record's CURRENT texture at effect unload
// [FUN_18000B210 case 39: v21[0] = record texture, sub_18001ED20 = the
// map's equal-range erase, BEFORE sub_18000B660 releases the D3D objects].
// The depth redirect then consults ONLY this registry, BY TEXTURE POINTER,
// across effect boundaries [FUN_18001C760 case 5 0x18001d35a-0x18001d38e:
// sub_18001EF30 = count(key) - zero hits fail with the synthetic code 1;
// sub_18001EC90 = operator[] - a hit whose surface is null binds NULL
// without error], so an effect may redirect its depth target into a depth
// texture ANOTHER effect created (the cross-effect G-buffer depth share
// published effects rely on). A texture that never registered (color
// targets, offscreen targets, plain file textures) fails with code 1.
void SasRegisterDepthSurface(IDirect3DBaseTexture9* texture,
                             IDirect3DSurface9* surface);
void SasUnregisterDepthSurface(IDirect3DBaseTexture9* texture);
// Returns whether `texture` is registered at all; *surface receives the
// registered surface (possibly null - a null surface is a legitimate
// "bind NULL" outcome, not a miss).
bool SasFindDepthSurface(IDirect3DBaseTexture9* texture,
                         IDirect3DSurface9** surface);


// Script command ids as compiled by FUN_180018200 and dispatched by
// FUN_18001bbc0 (technique walk) / FUN_18001bf80 (pass walk).
enum SasCommandId {
    kSasCmdPass = 0,                 // "pass=Name" -> run that pass now
                                     //   (value = the pass's index; the
                                     //   original stores the pass handle in
                                     //   the id-0 entry's param slot)
    kSasCmdRenderColorTarget0 = 1,   // "rendercolortarget0" / "rendercolortarget"
    kSasCmdRenderColorTarget1 = 2,   // "rendercolortarget1"
    kSasCmdRenderColorTarget2 = 3,   // "rendercolortarget2"
    kSasCmdRenderColorTarget3 = 4,   // "rendercolortarget3"
    kSasCmdRenderDepthTarget = 5,    // "renderdepthstenciltarget"
    kSasCmdClearSetColor = 6,        // "clearsetcolor"
    kSasCmdClearSetDepth = 7,        // "clearsetdepth"
    kSasCmdClearColor = 8,
    kSasCmdClearDepth = 9,
    kSasCmdDrawGeometry = 10,        // "draw=geometry" -> SetTechnique + host
                                     //   standard-geometry pass draw (vtbl[0]);
                                     //   sets the sas+0x3c geometry-draw flag
    kSasCmdDrawBuffer = 11,          // "draw=buffer"  -> SetTechnique + host
                                     //   screen-buffer pass draw (vtbl[1])
    kSasCmdScriptExternal = 12,      // "scriptexternal" (color) - the
                                     //   suspension point in step mode
    kSasCmdLoopByCount = 13,         // "loopbycount" (count read at runtime)
    kSasCmdLoopGetIndex = 14,        // "loopgetindex"
    kSasCmdLoopEnd = 15              // "loopend"
};

// One compiled script command. The original stores 0x18-byte records
// {int id, ...tail..., D3DXHANDLE param} in a vector inside the technique /
// pass record (FUN_18001bf80 walks them with a +0x18 stride).
struct SasScriptCmd {
    int        id = 0;      // SasCommandId (0 requires an explicit push - a
                            // default-constructed record is never executed)
    int        value = 0;   // id-dependent: clear flags / pass index / RT
                            //   element index ("tex[3]" -> cube face 3, -1 =
                            //   no index, matching the original's record
                            //   field at +0x10)
    D3DXHANDLE param = 0;   // parameter the command references (0 = none)
    std::string text;       // raw value text (error context / clear type)
};

struct OffscreenOverrides {
    std::map<std::pair<unsigned long long, int>, std::string> effectOverrides;
    std::map<std::pair<unsigned long long, int>, bool> shownOverrides;

    bool empty() const { return effectOverrides.empty() && shownOverrides.empty(); }
    void eraseObject(unsigned long long id) {
        const auto erase = [id](auto& rows) {
            auto it = rows.lower_bound({id, -1});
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
};

struct SasBindings {
    std::vector<SasRuntimeParameter> model;
    std::vector<SasRuntimeParameter> material;
    std::map<std::string, D3DXHANDLE, std::less<>> names;

    D3DXHANDLE named(const char* name) const {
        auto it = names.find(name);
        return it == names.end() ? nullptr : it->second;
    }
};

enum class ControlOutput { Visibility, Scalar, Vector3, Vector4, Matrix };

struct SasControlObject {
    D3DXHANDLE  param = 0;
    std::string objectName;
    std::string itemName;
    ControlOutput output = ControlOutput::Scalar;
};

// Per-pass record (FUN_180017a80, stored in the original's pass map sas+0xd8).
struct SasPass {
    D3DXHANDLE  handle = 0;
    std::string name;
    std::string scriptText; // raw "Script" annotation before compilation
    int         index = 0;
    bool        hasScript = false;
    bool        needsPsize15 = false;      // VS input (usage 4, index 15)
    bool        hasCustomShaders = false;  // pass sets VS/PS (GetPassDesc)
    bool        shaderMixOk = true;        // vs_3_0/ps_3_0 consistency
    std::vector<SasScriptCmd> cmds;
};

// Per-technique record (FUN_1800169d0, technique map sas+0x88).
struct SasTechnique {
    D3DXHANDLE  handle = 0;
    std::string name;
    int         mmdPass = kSasPassObject;
    // [sub_1800169D0 0x180016a41] the record head is initialized with
    // *(v4+4) = -256: byte +4 (hasScript) clears to 0 while the three
    // Use* bytes (+5/+6/+7) default to 0xFF. The consumer
    // [sub_18001DB50 0x18001dc65-0x18001dcb1] compares them as SIGNED
    // bytes: negative (0xFF) = wildcard (the technique matches any
    // material state); an explicit UseTexture/UseSpheremap/UseToon
    // annotation stores 0/1 and filters by (flag != 0) == material-has-it.
    signed char useTexture = -1;   // 0xFF wildcard / annotation 0 or 1
    signed char useSpheremap = -1;
    signed char useToon = -1;
    bool        hardwareOk = true;   // ValidateTechnique() == S_OK
    bool        shaderMixOk = true;  // diagnostic: every pass uses compatible versions
    bool        shaderCapsOk = true; // versions fit device caps (FUN_1800167d0)
    bool        hasScript = false;
    bool        empty = false;       // zero passes
    bool        allSubsets = true;   // no "Subset" annotation
    std::map<int, int> subsets;      // min -> max inclusive ranges
    std::vector<SasPass> passes;
    std::vector<SasScriptCmd> cmds;  // technique-level script
};

// The parsed effect (opaque through sas_interpreter.h).
struct SasEffect {
    ID3DXEffect*  effect = nullptr;      // sas+0x00 (not AddRef'd; engine owns)
    IDirect3DDevice9* device = nullptr;  // captured from the parse call
    UINT          viewportWidth = 0;
    UINT          viewportHeight = 0;
    std::string   path;                  // loader path (log context)
    std::string   log;                   // sas+0x70 per-effect log text
    bool          hasErrors = false;     // sas+0x38 error flag
    // [sas+0x39, FUN_18001BBC0 tail 0x18001bdb7 `mov byte ptr [r12+39h], 1`]
    // the script RUN-FAILED latch: set when the technique walk ends with a
    // nonzero command result (FUN_18001BF80 pass walk / FUN_18001C760
    // applier failure - a failing RenderColorTarget/RenderDepthStencilTarget
    // bind, an unregistered depth texture, a failed host draw callback). A
    // step-mode suspension returns 0 early and does NOT latch. Consumers:
    // FUN_18001B940 (object draw: `effect && tech && !sas+0x39` else the host
    // slot-0 plain draw `(**a7)(a7,0,0)`), FUN_18001BAB0 (full-run scene
    // entry: flagged -> return without drawing at all), FUN_18005A410
    // (step: the bookkeeping still runs, only the walk is skipped),
    // FUN_18005A5C0 (resume: walk skipped, the run state still destroyed).
    // The latch is one-way for the effect's lifetime; the original clears it
    // only in FUN_18000B880 (the load/poll entry) where a set flag triggers a
    // FULL effect unload (FUN_18000B210) - i.e. a script error degrades the
    // draws until the effect is unloaded, never retried in place.
    bool          runFailed = false;
    bool          drawsGeometry = false; // sas+0x3c "script contains
                                         // draw=geometry" marker
    int           scriptClass = kSasClassObject;    // sas+0x30
    int           scriptOrder = kSasOrderStandard;  // sas+0x34
    bool          postEffect = false;    // scene/postprocess combination seen
    // sas+0xf8: every technique in declaration order; REPLACED by only the
    // STANDARDSGLOBAL Script= names (clear at 0x18000d072) when the Script
    // annotation is present and a string - NOT "Script= order first".
    std::vector<D3DXHANDLE>  techniqueOrder;
    std::vector<SasTechnique> techniques;
    SasBindings bindings;
    std::vector<SasResource> resources;
    std::vector<AnimationBinding> animations;
    std::vector<TextureValue> textureValues;
    std::vector<SasControlObject> controls;    // CONTROLOBJECT parameters
};

// --- compile API (FUN_180018200 port, called by the scan in
// sas_interpreter.cpp once the technique/pass records exist) ---

// Normalize (append ';', regex_replace "\\s*(;\\s*)+" -> ";" folding only
// the semicolon runs and their adjacent whitespace, then strip one leading
// ';'), tokenize with the original's "^\\s*((\\w+)\\s*=\\s*([^=;\\s]*))\\s*;\\s*(.*)"
// loop and store the flat command list into `out` (loops are NOT unrolled -
// they execute at runtime with the loop stack). Whitespace around '=' is
// legal; whitespace inside a command word or value is a syntax error
// ("Error: script syntax error: ..."). The command token is matched
// case-sensitively (FUN_180018200 memcmps it raw; only the VALUE gets the
// tolower for the enum compares). techniqueName/passName are the error
// context ("(technique: X)" / "(pass: Y, technique: X)").
//
// Returns TRUE when at least one hard error was logged (FUN_180018200's v29:
// the compile itself always runs to completion - a bad token never aborts
// the tokenizer; FUN_1800169D0/FUN_180017A80 OR v29 into their error
// returns). [Original behavior; do not misstate again] Compilation errors reject loading rather than merely skipping
// further scanning: sub_180016900 (0x180016938-0x1800169b9) ORs any nonzero ScanTechnique/
// ScanPass result into a return value of 1, and FUN_18000BC90 (0x18000c423-0x18000c432)
// directly propagates a nonzero error code (load failure) when that result is nonzero. Only if all scans pass
// does execution continue to sub_18001DD20; an effect is never loaded with script errors.
bool SasCompileScript(SasEffect* sas, const std::string& script,
                      D3DXHANDLE technique, D3DXHANDLE pass,
                      const std::string& techniqueName,
                      const std::string& passName,
                      std::vector<SasScriptCmd>* out);

// Append `line` to the effect log (the FUN_180006060 sas+0x70 append; the
// original also mirrors error lines into a message list - the parent shows
// them, see notes). Called by both translation units.
void SasLogLine(SasEffect* sas, const char* line);

// printf-style log append producing the identical line texts the original
// assembled from its string fragments (shared by both translation units).
void SasLogFormat(SasEffect* sas, const char* fmt, ...);

// --- run state (FUN_18001b7b0 ctor / FUN_180059a30 dtor; the original's
// 0x88-byte object persisted at ModelData+0x358 while a scene-effect
// technique is suspended at ScriptExternal) ---

// One loop-stack frame. `commandIndex` points at the LoopByCount entry; the
// jump-back target is commandIndex + 1 (FUN_18001bbc0 case 0xF stores the
// loop-start index and re-enters at start + 1).
struct SasLoopFrame {
    int commandIndex = 0;
    int iteration = 0;
    int count = 0;
};

struct SasRunState {
    explicit SasRunState(IDirect3DDevice9* device = nullptr);
    unsigned commandIndex = 0;
    unsigned redirectedMask = 0;
    MmeTargetSet saved;
    D3DVIEWPORT9 currentViewport{};
    D3DCOLOR clearColor = 0;
    float clearDepth = 1.0f;
    std::vector<SasLoopFrame> loopStack;      // +0x68 vector<SasLoopFrame>
    bool suspended = false;                   // stopped at ScriptExternal
};

// [FUN_18001b7b0] create the run state: save the current color targets 0..3,
// the depth stencil and the viewport; stage the host clear color / z=1.
SasRunState* SasCreateRunState(IDirect3DDevice9* device);

// [FUN_180059a30] destroy the run state (releases the saved surfaces; does
// NOT restore device state - the resume epilogue or the abandon path does).
void SasDestroyRunState(SasRunState* state);

// [FUN_18001bbc0 LABEL_13 epilogue] restore the redirected render targets,
// the depth stencil and the saved viewport; clear the redirect mask.
void SasRestoreRunState(IDirect3DDevice9* device, SasRunState* state);

// --- execute API (FUN_18001bbc0 port) ---

// Step mode (a4 = 1, FUN_18005a410): run the technique's commands from the
// saved position until ScriptExternal suspends the walk (returns true - the
// scene must render into the currently bound targets before the resume) or
// the script completes (returns false; the redirects are restored).
bool SasExecuteTechniqueStep(SasEffect* sas, SasTechnique* tech,
                             IDirect3DDevice9* device, SasRunState* state);

// Full mode (a4 = 0, FUN_18005a5c0): run from the saved position to
// completion, then restore the redirected targets / viewport. Safe on a fresh
// state (runs the whole script; ScriptExternal is a no-op in full mode).
HRESULT SasResumeTechnique(SasEffect* sas, SasTechnique* tech,
                           IDirect3DDevice9* device, SasRunState* state);

// [FUN_18001bf80] run one pass's compiled command list for a technique-level
// "Pass=Name" (id 0) entry: the pass's own script, or the default
// Draw=Geometry host draw for a script-less pass. Render-target redirects
// and clear staging live in the caller's run state (they persist for the
// whole technique execution, matching the original's shared context).
HRESULT SasRunPassCommands(SasEffect* sas, SasTechnique* tech, SasPass* pass,
                           IDirect3DDevice9* device, SasRunState* state);

int SasFindTechniqueIndex(const SasEffect* sas, D3DXHANDLE handle);

}  // namespace mme

#endif  // MME_SAS_EXEC_H_
