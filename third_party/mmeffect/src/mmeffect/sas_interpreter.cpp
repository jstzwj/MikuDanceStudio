#include "sas_parameters.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <sstream>

namespace mme {
namespace {

std::string ToLowerAscii(std::string text)
{
    for (auto& ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

bool ReadTechniqueOrder(SasEffect& sas, const char* parameter, std::string script)
{
    sas.techniqueOrder.clear();
    script.erase(std::remove_if(script.begin(), script.end(),
                 [](unsigned char c) { return std::isspace(c); }), script.end());
    std::istringstream commands(script);
    std::string token;
    while (std::getline(commands, token, ';')) {
        if (token.empty())
            continue;
        auto equals = token.find('=');
        auto command = token.substr(0, equals);
        if (equals == std::string::npos || command.empty() || token.find('=', equals + 1) != std::string::npos ||
            !std::all_of(command.begin(), command.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; })) {
            SasLogFormat(&sas, "Error: script syntax error: %s  (parameter: %s)\n", token.c_str(), parameter);
            return false;
        }
        if (_stricmp(command.c_str(), "Technique")) {
            SasLogFormat(&sas, "Warning: unsupported script command: %s  (parameter: %s)\n", token.c_str(), parameter);
            continue;
        }

        auto value = token.substr(equals + 1);
        auto question = value.find('?');
        const bool conditional = question != std::string::npos;
        auto select = [&](const std::string& name) {
            if (name.empty())
                return true;
            if (auto technique = sas.effect->GetTechniqueByName(name.c_str())) {
                sas.techniqueOrder.push_back(technique);
                return true;
            }
            SasLogFormat(&sas, "%s: unknown technique name: %s  (parameter: %s)\n",
                         conditional ? "Warning" : "Error", name.c_str(), parameter);
            return conditional;
        };
        if (!conditional) {
            if (!select(value))
                return false;
        } else {
            std::istringstream alternatives(value.substr(question + 1));
            std::string name;
            while (std::getline(alternatives, name, ':'))
                select(name);
        }
    }
    return true;
}

bool ReadStandardsGlobal(const SasParameter& param)
{
    auto& sas = param.owner;
    const char* name = param.desc.Name;
    float version = 0;
    if (param.effect->GetFloat(param.handle, &version) != S_OK || version <= 0) {
        SasLogFormat(&sas, "Error: SAS version is invalid. (parameter: '%s')\n", name);
        return false;
    }
    if (version != 0.8f) {
        SasLogFormat(&sas, "Error: SAS version '%g' is not supported. (parameter: '%s')\n", version, name);
        return false;
    }

    std::string value;
    if (param.string("ScriptOutput", value) && _stricmp(value.c_str(), "color")) {
        SasLogFormat(&sas, "Error: output type '%s' is not supported. (parameter: %s)\n", value.c_str(), name);
        return false;
    }
    if (param.string("ScriptClass", value)) {
        auto type = ToLowerAscii(value);
        if (type == "object")
            sas.scriptClass = kSasClassObject;
        else if (type == "scene")
            sas.scriptClass = kSasClassScene;
        else if (type == "sceneorobject")
            sas.scriptClass = kSasClassSceneOrObject;
        else {
            SasLogFormat(&sas, "Error: effect class '%s' is not supported. (parameter: %s)\n", value.c_str(), name);
            return false;
        }
    }
    if (param.string("ScriptOrder", value)) {
        auto order = ToLowerAscii(value);
        if (order == "standard")
            sas.scriptOrder = kSasOrderStandard;
        else if (order == "preprocess")
            sas.scriptOrder = kSasOrderPreprocess;
        else if (order == "postprocess")
            sas.scriptOrder = kSasOrderPostprocess;
        else {
            SasLogFormat(&sas, "Error: effect order '%s' is not supported. (parameter: %s)\n", value.c_str(), name);
            return false;
        }
    }
    sas.postEffect = sas.scriptClass != kSasClassObject && sas.scriptOrder == kSasOrderPostprocess;
    return !param.string("Script", value) || ReadTechniqueOrder(sas, name, std::move(value));
}

bool ReadEffectParameters(SasEffect& sas)
{
    auto* effect = sas.effect;
    D3DXEFFECT_DESC desc{};
    if (effect->GetDesc(&desc) != S_OK) {
        SasLogLine(&sas, "Error: cannot read the effect description.\n");
        return false;
    }
    for (UINT i = 0; i < desc.Techniques; ++i)
        if (auto technique = effect->GetTechnique(i))
            sas.techniqueOrder.push_back(technique);

    for (UINT i = 0; i < desc.Parameters; ++i) {
        auto handle = effect->GetParameter(nullptr, i);
        D3DXPARAMETER_DESC pd{};
        if (!handle || effect->GetParameterDesc(handle, &pd) != S_OK ||
            !pd.Semantic || _stricmp(pd.Semantic, "STANDARDSGLOBAL"))
            continue;
        if (!ReadStandardsGlobal(SasParameter(sas, handle, pd)))
            return false;
        break;
    }
    return SasRegisterParameters(sas, desc.Parameters);
}

} // namespace

// ===========================================================================
// FUN_1800169d0 - technique scan / FUN_180017a80 - pass scan
// ===========================================================================

// Parse a "Subset" annotation value ("0-4,7,9-" style) into the range map
// [L18856-18941 / sub_1800169D0 0x1800174a3-0x180017748]. State machine:
//   - spaces separate tokens; "N" adds {N,N}; "A-B" adds {A,B};
//   - "N-" followed by ',' or end-of-string adds {N,0x7fffffff};
//   - a fully-consumed spec with NO ranges adds the 0x7fffffff sentinel
//     pair - a range NO subset can match (the technique is hidden).
// Returns false on any parse failure (misplaced '-', negative or
// non-numeric token, trailing garbage): sub_1800169D0 then logs
// "Error: invalid subset range: ..." and the technique scan returns 1,
// which the loader [sub_18000BC90 0x18000c423-0x18000c42a] treats as a
// fatal error - the whole effect is REJECTED.
static bool SasParseSubsetRanges(SasTechnique* tech, const std::string& value) {
    tech->subsets.clear();
    tech->allSubsets = false;
    const char* p = value.c_str();
    long start = -1;
    while (*p != '\0' || start >= 0) {
        if (isspace(static_cast<unsigned char>(*p))) {
            ++p;
            continue;
        }
        if (*p == '-') {
            break;  // leading/misplaced '-' -> parse error
        }
        char* end = nullptr;
        long v = strtol(p, &end, 0);
        if (v < 0) {
            break;  // negative subset index -> parse error
        }
        if (end == p) {
            // No digits consumed: only valid when it closes an open range
            // ("N-" directly followed by ',' or the end of the string).
            if (start < 0 || (*end != ',' && *end != '\0')) {
                break;
            }
            tech->subsets[static_cast<int>(start)] = 0x7fffffff;
            start = -1;
            if (*end == '\0') {
                break;
            }
            p = end + 1;  // past ','
            continue;
        }
        for (; isspace(static_cast<unsigned char>(*end)); ++end) {
        }
        p = end;
        if (*end == ',' || *end == '\0') {
            if (start >= 0) {
                tech->subsets[static_cast<int>(start)] = static_cast<int>(v);
                start = -1;
            } else {
                tech->subsets[static_cast<int>(v)] = static_cast<int>(v);
            }
            if (*end == '\0') {
                break;
            }
            ++p;  // past ','
            continue;
        }
        if (*end != '-' || start >= 0) {
            break;  // trailing garbage / second '-' -> parse error
        }
        start = v;
        ++p;  // past '-'
    }
    if (*p != '\0') {
        return false;  // stopped on an unparsable character
    }
    if (tech->subsets.empty()) {
        // [sub_1800169D0 0x18001774a-0x18001776b] a fully-consumed spec with
        // NO ranges (e.g. Subset="") inserts the (0x7fffffff, 0x7fffffff)
        // sentinel pair. The selector [sub_18001DB50 0x18001dc11-0x18001dc3e]
        // walks the ranges as a RESTRICTION: the sentinel's min (0x7fffffff)
        // exceeds every real subset index, so the technique matches NO subset
        // ("hidden" - not "no restriction"; allSubsets stays false).
        tech->subsets[0x7fffffff] = 0x7fffffff;
    }
    return true;
}

static unsigned ShaderVersion(const DWORD* code)
{
    return code ? D3DXGetShaderVersion(code) & 0xffffu : 0;
}

static bool UsesVertexIndex(const DWORD* code)
{
    UINT count = 0;
    if (!code || D3DXGetShaderInputSemantics(code, nullptr, &count) != S_OK || !count)
        return false;
    std::vector<D3DXSEMANTIC> inputs(count);
    if (D3DXGetShaderInputSemantics(code, inputs.data(), &count) != S_OK)
        return false;
    return std::any_of(inputs.begin(), inputs.end(), [](const D3DXSEMANTIC& input) {
        return input.Usage == D3DDECLUSAGE_PSIZE && input.UsageIndex == 15;
    });
}

static void InspectPassShaders(SasEffect& sas, SasTechnique& tech, SasPass& pass,
                               const D3DXPASS_DESC& desc, const D3DCAPS9& caps)
{
    pass.hasCustomShaders = desc.pVertexShaderFunction || desc.pPixelShaderFunction;
    pass.needsPsize15 = UsesVertexIndex(desc.pVertexShaderFunction);
    const unsigned vs = ShaderVersion(desc.pVertexShaderFunction);
    const unsigned ps = ShaderVersion(desc.pPixelShaderFunction);
    if (vs > (caps.VertexShaderVersion & 0xffff) || ps > (caps.PixelShaderVersion & 0xffff))
        tech.shaderCapsOk = false;

    if (vs == ps || (vs < 0x300 && ps < 0x300))
        return;

    // A shader version mismatch is diagnostic. A malformed script rejects the effect.
    pass.shaderMixOk = tech.shaderMixOk = false;
    const std::string error =
        "Error: vs_3_0 or ps_3_0 may not be used with any other shader versions. (pass: " +
        pass.name + ", technique: " + tech.name + ")\n";
    MmeLogWrite(error.c_str(), 0);
    const std::string message = sas.path + "\n\n" + error;
    if (MmeLogShouldShowMessageBox(message.c_str()))
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
}

static bool ReadScriptAnnotation(SasEffect& sas, D3DXHANDLE annotation, LPCSTR& script,
                                 const SasTechnique& tech, const SasPass* pass = nullptr)
{
    LPCSTR text = nullptr;
    if (sas.effect->GetString(annotation, &text) == S_OK && text) {
        script = text;
        return true;
    }
    sas.log += "Error: type of annotation 'Script' is invalid. (";
    if (pass)
        sas.log += "pass: " + pass->name + ", ";
    sas.log += "technique: " + tech.name + ")\n";
    sas.hasErrors = true;
    return false;
}

static bool ScanPass(SasEffect& sas, SasTechnique& tech, UINT index, const D3DCAPS9& caps)
{
    auto* effect = sas.effect;
    const auto handle = effect->GetPass(tech.handle, index);
    if (!handle)
        return true;
    tech.passIndices.emplace(handle, tech.passes.size());
    auto& pass = tech.passes.emplace_back();
    pass.handle = handle;
    pass.index = static_cast<int>(index);
    D3DXPASS_DESC desc{};
    if (effect->GetPassDesc(handle, &desc) != S_OK)
        return true;

    pass.name = desc.Name ? desc.Name : "";
    InspectPassShaders(sas, tech, pass, desc, caps);

    LPCSTR script = nullptr;
    bool valid = true;
    for (UINT a = 0; a < desc.Annotations; ++a) {
        const auto annotation = effect->GetAnnotation(handle, a);
        D3DXPARAMETER_DESC param{};
        if (!annotation || effect->GetParameterDesc(annotation, &param) != S_OK ||
            !param.Name || _stricmp(param.Name, "Script") != 0)
            continue;
        if (!ReadScriptAnnotation(sas, annotation, script, tech, &pass))
            valid = false;
    }
    if (script && !SasCompileScript(sas, tech, script, &pass))
        valid = false;
    return valid;
}

// Continue scanning after an error so the loader can report all invalid annotations.
static bool SasScanTechnique(SasEffect* sas, D3DXHANDLE hTech) {
    ID3DXEffect* effect = sas->effect;
    SasTechnique tech;
    tech.handle = hTech;
    bool scanError = false;
    D3DXTECHNIQUE_DESC td;
    if (effect->GetTechniqueDesc(hTech, &td) != S_OK) {
        return false;
    }
    tech.name = (td.Name != nullptr) ? td.Name : "";
    tech.empty = (td.Passes == 0);  // "empty technique" convention

    // The original keeps D3DX validation and shader capability checks
    // separate (0x180016A5C/0x180016A70). SkipValidation uses the latter.
    tech.hardwareOk = (effect->ValidateTechnique(hTech) == S_OK);
    D3DCAPS9 caps = {};
    tech.shaderCapsOk = sas->device != nullptr && sas->device->GetDeviceCaps(&caps) == S_OK;

    LPCSTR script = nullptr;
    for (UINT a = 0; a < td.Annotations; ++a) {
        D3DXHANDLE ann = effect->GetAnnotation(hTech, a);
        if (ann == nullptr) {
            continue;
        }
        D3DXPARAMETER_DESC ad;
        if (effect->GetParameterDesc(ann, &ad) != S_OK || ad.Name == nullptr) {
            continue;
        }
        if (_stricmp(ad.Name, "MmdPass") == 0) {
            LPCSTR s = nullptr;
            if (effect->GetString(ann, &s) != S_OK || s == nullptr) {
                // [L18512-18516] "Error: type of annotation 'MmdPass' is
                // invalid. (technique: %s)\n"
                SasLogFormat(sas, "Error: type of annotation 'MmdPass' is invalid. "
                                  "(technique: %s)\n",
                             tech.name.c_str());
                sas->hasErrors = true;
                scanError = true;
                continue;
            }
            const std::string value = s;
            const std::string lower = ToLowerAscii(value);
            if (lower == "object") {
                tech.mmdPass = kSasPassObject;
            } else if (lower == "object_ss") {
                tech.mmdPass = kSasPassObjectSS;
            } else if (lower == "edge") {
                tech.mmdPass = kSasPassEdge;   // [0x1800B456C] "edge" = mode 3
            } else if (lower == "shadow") {
                tech.mmdPass = kSasPassShadow;
            } else if (lower == "zplot") {
                tech.mmdPass = kSasPassZplot;  // [0x1800B456C] "zplot" = mode 4
            } else {
                // [L18696-18701] "Error: unknown pass mode: %s (technique: %s)\n"
                SasLogFormat(sas, "Error: unknown pass mode: %s  (technique: %s)\n",
                             value.c_str(), tech.name.c_str());
                sas->hasErrors = true;
                scanError = true;
            }
        } else if (_stricmp(ad.Name, "UseTexture") == 0 ||
                   _stricmp(ad.Name, "UseSpheremap") == 0 ||
                   _stricmp(ad.Name, "UseToon") == 0) {
            BOOL v = FALSE;
            bool ok = (effect->GetBool(ann, &v) == S_OK);
            if (!ok) {
                SasLogFormat(sas, "Error: type of annotation '%s' is invalid. "
                                  "(technique: %s)\n",
                             ad.Name, tech.name.c_str());
                sas->hasErrors = true;
                scanError = true;
                continue;
            }
            // [0x1800171b4/0x180017306/0x180017458] the annotation stores
            // byte 0/1 over the 0xFF wildcard default (see SasTechnique).
            if (_stricmp(ad.Name, "UseTexture") == 0) {
                tech.useTexture = (v != FALSE) ? 1 : 0;
            } else if (_stricmp(ad.Name, "UseSpheremap") == 0) {
                tech.useSpheremap = (v != FALSE) ? 1 : 0;
            } else {
                tech.useToon = (v != FALSE) ? 1 : 0;
            }
        } else if (_stricmp(ad.Name, "Subset") == 0) {
            LPCSTR s = nullptr;
            if (effect->GetString(ann, &s) != S_OK || s == nullptr) {
                SasLogFormat(sas, "Error: type of annotation 'Subset' is invalid. "
                                  "(technique: %s)\n",
                             tech.name.c_str());
                sas->hasErrors = true;
                scanError = true;
                continue;
            }
            if (!SasParseSubsetRanges(&tech, s)) {
                // [0x1800175f4-0x180017650] "Error: invalid subset range:
                // '<value>' (technique: <name>)\n" + v6=1 (fatal).
                SasLogFormat(sas, "Error: invalid subset range: '%s' (technique: %s)\n",
                             s, tech.name.c_str());
                sas->hasErrors = true;
                scanError = true;
            }
        } else if (_stricmp(ad.Name, "Script") == 0) {
            if (!ReadScriptAnnotation(*sas, ann, script, tech))
                scanError = true;
        }
    }
    if (script && !SasCompileScript(*sas, tech, script))
        scanError = true;

    tech.passes.reserve(td.Passes);
    for (UINT p = 0; p < td.Passes; ++p) {
        if (!ScanPass(*sas, tech, p, caps))
            scanError = true;
    }

    sas->techniques.push_back(std::move(tech));
    return scanError;
}

SasEffect* SasParse(ID3DXEffect* effect, const std::string& pathAnsi,
                    IDirect3DDevice9* device, std::string* outFailureLog)
{
    if (!effect)
        return nullptr;
    auto sas = std::make_unique<SasEffect>();
    sas->effect = effect;
    sas->device = device;
    sas->path = pathAnsi;
    D3DVIEWPORT9 viewport{};
    if (device && SUCCEEDED(device->GetViewport(&viewport))) {
        sas->viewportWidth = viewport.Width;
        sas->viewportHeight = viewport.Height;
    }

    bool valid = ReadEffectParameters(*sas);
    if (valid) {
        std::set<D3DXHANDLE> scanned;
        for (auto technique : sas->techniqueOrder) {
            if (scanned.insert(technique).second && SasScanTechnique(sas.get(), technique))
                valid = false;
        }
    }
    if (!valid) {
        if (outFailureLog)
            *outFailureLog = sas->log;
        for (auto& resource : sas->resources)
            effect->SetTexture(resource.param, nullptr);
        return nullptr;
    }
    return sas.release();
}

void SasUnload(SasEffect* sas)
{
    delete sas;
}

bool SasHasPostEffect(const SasEffect* sas) {
    return sas != nullptr && sas->postEffect;
}

SasScriptClass SasGetScriptClass(const SasEffect* sas) {
    return sas != nullptr ? static_cast<SasScriptClass>(sas->scriptClass)
                          : kSasClassObject;
}

SasScriptOrder SasGetScriptOrder(const SasEffect* sas) {
    return sas != nullptr ? static_cast<SasScriptOrder>(sas->scriptOrder)
                          : kSasOrderStandard;
}

const char* SasGetLog(const SasEffect* sas) {
    static const char kEmpty[] = "";
    return (sas != nullptr) ? sas->log.c_str() : kEmpty;
}

bool SasHadErrors(const SasEffect* sas) {
    return sas != nullptr && sas->hasErrors;
}

int SasGetTechniqueCount(const SasEffect* sas) {
    return sas != nullptr ? static_cast<int>(sas->techniques.size()) : 0;
}

bool SasGetTechniqueInfo(const SasEffect* sas, int index, SasTechniqueInfo* out) {
    if (sas == nullptr || out == nullptr || index < 0 ||
        index >= static_cast<int>(sas->techniques.size())) {
        return false;
    }
    const SasTechnique& t = sas->techniques[static_cast<size_t>(index)];
    out->name = t.name.c_str();
    out->handle = t.handle;
    out->mmdPass = t.mmdPass;
    // Nonzero reports the filter state the original byte carries: true for
    // an explicit Use*=true annotation AND for the 0xFF wildcard default
    // (negative = "accepts any material", see SasTechnique).
    out->useTexture = (t.useTexture != 0);
    out->useSpheremap = (t.useSpheremap != 0);
    out->useToon = (t.useToon != 0);
    out->hardwareOk = t.hardwareOk;
    out->shaderMixOk = t.shaderMixOk;
    out->hasScript = t.script.has_value();
    out->empty = t.empty;
    out->passCount = static_cast<int>(t.passes.size());
    return true;
}

bool SasGetPassInfo(const SasEffect* sas, int techIndex, int passIndex,
                    SasPassInfo* out) {
    if (sas == nullptr || out == nullptr || techIndex < 0 ||
        techIndex >= static_cast<int>(sas->techniques.size())) {
        return false;
    }
    const SasTechnique& t = sas->techniques[static_cast<size_t>(techIndex)];
    if (passIndex < 0 || passIndex >= static_cast<int>(t.passes.size())) {
        return false;
    }
    const SasPass& p = t.passes[static_cast<size_t>(passIndex)];
    out->name = p.name.c_str();
    out->handle = p.handle;
    out->index = p.index;
    out->hasScript = p.script.has_value();
    out->hasCustomShaders = p.hasCustomShaders;
    out->needsPsize15 = p.needsPsize15;
    return true;
}

namespace {

bool MatchesSubset(const SasTechnique& technique, int subset)
{
    if (technique.allSubsets || technique.subsets.empty())
        return true;
    for (const auto& range : technique.subsets) {
        if (subset < range.first)
            break;
        if (subset <= range.second)
            return true;
    }
    return false;
}

constexpr unsigned Texture = 1;
constexpr unsigned Sphere = 2;
constexpr unsigned Toon = 4;

unsigned TextureFlags(bool texture, bool sphere, bool toon)
{
    return (texture ? Texture : 0) | (sphere ? Sphere : 0) | (toon ? Toon : 0);
}

int VariantCount(int mode)
{
    return mode == kSasPassObject || mode == kSasPassObjectSS ? 8 : 1;
}

struct Selection {
    int index = -1;
    bool valid = true;
};

std::vector<int> OrderedTechniques(const SasEffect& effect)
{
    std::vector<int> order;
    order.reserve(effect.techniqueOrder.size());
    for (const auto handle : effect.techniqueOrder) {
        const int index = SasFindTechniqueIndex(&effect, handle);
        if (index >= 0)
            order.push_back(index);
    }
    return order;
}

Selection SelectTechnique(const SasEffect& effect, const std::vector<int>& order,
                          int mode, int subset, unsigned flags)
{
    auto matches = [flags](int required, unsigned bit) {
        return required < 0 || (required != 0) == ((flags & bit) != 0);
    };
    Selection fallback;
    for (int index : order) {
        const auto& tech = effect.techniques[index];
        if (tech.mmdPass != mode || !MatchesSubset(tech, subset) ||
            !matches(tech.useTexture, Texture) || !matches(tech.useSpheremap, Sphere) ||
            !matches(tech.useToon, Toon))
            continue;
        if (g_skipValidation ? tech.shaderCapsOk : tech.hardwareOk)
            return {index, true};
        fallback = {index, false};
    }
    return fallback;
}

template<class Visitor>
void VisitDrawTechniques(const SasEffect& effect, int materialCount, Visitor visit)
{
    if (!effect.effect || materialCount <= 0)
        return;
    if (effect.scriptClass == kSasClassScene || effect.scriptOrder != kSasOrderStandard)
        materialCount = 1;
    const int last = effect.scriptOrder == kSasOrderStandard ? kSasPassZplot : kSasPassObject;
    const auto order = OrderedTechniques(effect);
    for (int mode = kSasPassObject; mode <= last; ++mode) {
        for (int subset = 0; subset < materialCount; ++subset) {
            for (int flags = 0; flags < VariantCount(mode); ++flags)
                visit(mode, SelectTechnique(effect, order, mode, subset, flags));
        }
    }
}

} // namespace

bool SasIsSubsetAllowed(const SasEffect* sas, int techIndex, int subset)
{
    return sas && techIndex >= 0 && static_cast<size_t>(techIndex) < sas->techniques.size() &&
           MatchesSubset(sas->techniques[techIndex], subset);
}

D3DXHANDLE SasSelectTechnique(const SasEffect* sas, int drawMode, int subset,
                              bool useTexture, bool useSpheremap, bool useToon, bool* validMatch)
{
    Selection match;
    if (sas && sas->effect && subset >= 0)
        match = SelectTechnique(*sas, OrderedTechniques(*sas), drawMode, subset,
                                TextureFlags(useTexture, useSpheremap, useToon));
    if (validMatch)
        *validMatch = match.valid;
    return match.index >= 0 ? sas->techniques[match.index].handle : nullptr;
}

void SasTechniqueTable::build(const SasEffect& effect, int materialCount)
{
    for (auto& mode : modes_)
        mode.clear();
    VisitDrawTechniques(effect, materialCount, [&](int mode, Selection match) {
        modes_[mode].push_back(match.index);
    });
}

int SasTechniqueTable::select(int mode, int subset, bool texture, bool sphere, bool toon) const
{
    if (mode < 0 || mode >= static_cast<int>(modes_.size()) || subset < 0)
        return -1;
    const auto& table = modes_[mode];
    const int variants = VariantCount(mode);
    if (static_cast<size_t>(subset) >= table.size() / variants)
        return -1;
    const unsigned flags = variants == 1 ? 0 : TextureFlags(texture, sphere, toon);
    return table[static_cast<size_t>(subset) * variants + flags];
}

std::string SasValidateTechniqueSelections(const SasEffect* sas, int materialCount)
{
    if (!sas)
        return {};
    std::map<D3DXHANDLE, const SasTechnique*> invalid;
    VisitDrawTechniques(*sas, materialCount, [&](int, Selection match) {
        if (!match.valid) {
            const auto& technique = sas->techniques[match.index];
            invalid.emplace(technique.handle, &technique);
        }
    });
    if (invalid.empty())
        return {};
    std::string error = "Error: some techniques cannot run on this hardware:";
    for (const auto& entry : invalid)
        error += " " + entry.second->name;
    return error + "\n";
}

} // namespace mme
