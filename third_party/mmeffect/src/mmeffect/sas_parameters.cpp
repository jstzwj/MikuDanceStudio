#include "sas_parameters.h"

#include <cstring>
#include <utility>

namespace mme {

SasParameter::SasParameter(SasEffect& owner, D3DXHANDLE handle, const D3DXPARAMETER_DESC& desc)
    : owner(owner), effect(owner.effect), handle(handle), desc(desc)
{
    annotations_.reserve(desc.Annotations);
    for (UINT i = 0; i < desc.Annotations; ++i) {
        auto annotation = effect->GetAnnotation(handle, i);
        D3DXPARAMETER_DESC info{};
        if (annotation && effect->GetParameterDesc(annotation, &info) == S_OK && info.Name)
            annotations_.emplace_back(info.Name, annotation);
    }
}

D3DXHANDLE SasParameter::annotation(const char* name) const
{
    for (const auto& entry : annotations_)
        if (!_stricmp(entry.first, name))
            return entry.second;
    return nullptr;
}

bool SasParameter::string(const char* name, std::string& value, bool required) const
{
    value.clear();
    auto key = annotation(name);
    if (!key) {
        if (required)
            SasLogFormat(&owner, "Error: annotation '%s' is not found. (parameter: %s)\n", name, desc.Name);
        return false;
    }
    LPCSTR text = nullptr;
    if (effect->GetString(key, &text) != S_OK || !text) {
        SasLogFormat(&owner, required
            ? "Error: type of annotation '%s' is invalid. (parameter: %s)\n"
            : "Warning: type of annotation '%s' is invalid. ignored. (parameter: %s)\n",
            name, desc.Name);
        return false;
    }
    value = text;
    return true;
}

bool SasParameter::readError(const char* name) const
{
    SasLogFormat(&owner, "Error: failed to get '%s' (parameter: '%s')\n", name, desc.Name);
    return false;
}

bool SasParameter::resolvePath(const std::string& file, std::string& path) const
{
    char absolute[MAX_PATH];
    if (!_fullpath(absolute, file.c_str(), sizeof(absolute)) ||
        GetFileAttributesA(absolute) == INVALID_FILE_ATTRIBUTES) {
        SasLogFormat(&owner, "Error: failed to open file: %s (parameter: %s)\n", file.c_str(), desc.Name);
        return false;
    }
    path = absolute;
    return true;
}

namespace {

enum class Shape { Matrix, Vector, Float, Boolean, Integer, Texture };

struct Semantic {
    SasSemanticId id;
    const char* name;
    Shape shape;
    UINT components = 0;
};

struct NamedParameter {
    const char* name;
    Shape shape;
    SasSemanticId id;
    bool strict = false;
    bool light = false;
};

constexpr Semantic semantics[] = {
    {kSasWorld, "World", Shape::Matrix},
    {kSasWorldInverse, "WorldInverse", Shape::Matrix},
    {kSasWorldTranspose, "WorldTranspose", Shape::Matrix},
    {kSasWorldInverseTranspose, "WorldInverseTranspose", Shape::Matrix},
    {kSasView, "View", Shape::Matrix},
    {kSasViewInverse, "ViewInverse", Shape::Matrix},
    {kSasViewTranspose, "ViewTranspose", Shape::Matrix},
    {kSasViewInverseTranspose, "ViewInverseTranspose", Shape::Matrix},
    {kSasProjection, "Projection", Shape::Matrix},
    {kSasProjectionInverse, "ProjectionInverse", Shape::Matrix},
    {kSasProjectionTranspose, "ProjectionTranspose", Shape::Matrix},
    {kSasProjectionInverseTranspose, "ProjectionInverseTranspose", Shape::Matrix},
    {kSasWorldView, "WorldView", Shape::Matrix},
    {kSasWorldViewInverse, "WorldViewInverse", Shape::Matrix},
    {kSasWorldViewTranspose, "WorldViewTranspose", Shape::Matrix},
    {kSasWorldViewInverseTranspose, "WorldViewInverseTranspose", Shape::Matrix},
    {kSasViewProjection, "ViewProjection", Shape::Matrix},
    {kSasViewProjectionInverse, "ViewProjectionInverse", Shape::Matrix},
    {kSasViewProjectionTranspose, "ViewProjectionTranspose", Shape::Matrix},
    {kSasViewProjectionInverseTranspose, "ViewProjectionInverseTranspose", Shape::Matrix},
    {kSasWorldViewProjection, "WorldViewProjection", Shape::Matrix},
    {kSasWorldViewProjectionInverse, "WorldViewProjectionInverse", Shape::Matrix},
    {kSasWorldViewProjectionTranspose, "WorldViewProjectionTranspose", Shape::Matrix},
    {kSasWorldViewProjectionInverseTranspose, "WorldViewProjectionInverseTranspose", Shape::Matrix},
    {kSasDiffuse, "Diffuse", Shape::Vector, 4},
    {kSasAmbient, "Ambient", Shape::Vector, 4},
    {kSasEmissive, "Emissive", Shape::Vector, 4},
    {kSasSpecular, "Specular", Shape::Vector, 4},
    {kSasPosition, "Position", Shape::Vector, 4},
    {kSasDirection, "Direction", Shape::Vector, 4},
    {kSasToonColor, "ToonColor", Shape::Vector, 4},
    {kSasEdgeColor, "EdgeColor", Shape::Vector, 4},
    {kSasSpecularPower, "SpecularPower", Shape::Vector},
    {kSasViewportPixelSize, "ViewportPixelSize", Shape::Vector, 2},
    {kSasTime, "Time", Shape::Float},
    {kSasElapsedTime, "ElapsedTime", Shape::Float},
    {kSasTime2, "Time2", Shape::Float},
    {kSasElapsedTime2, "ElapsedTime2", Shape::Float},
    {kSasRenderColorTarget, "RenderColorTarget", Shape::Texture},
    {kSasRenderDepthStencilTarget, "RenderDepthStencilTarget", Shape::Texture},
    {kSasControlObject, "ControlObject", Shape::Vector},
    {kSasMaterialTexture, "MaterialTexture", Shape::Texture},
    {kSasMaterialSphereMap, "MaterialSphereMap", Shape::Texture},
    {kSasMaterialToonTexture, "MaterialToonTexture", Shape::Texture},
    {kSasMousePosition, "MousePosition", Shape::Vector, 2},
    {kSasLeftMouseDown, "LeftMouseDown", Shape::Vector, 4},
    {kSasMiddleMouseDown, "MiddleMouseDown", Shape::Vector, 4},
    {kSasRightMouseDown, "RightMouseDown", Shape::Vector, 4},
    {kSasAnimatedTexture, "AnimatedTexture", Shape::Texture},
    {kSasOffScreenRenderTarget, "OffScreenRenderTarget", Shape::Texture},
    {kSasTextureValue, "TextureValue", Shape::Vector, 4},
    {kSasAddingTexture, "AddingTexture", Shape::Vector, 4},
    {kSasMultiplyingTexture, "MultiplyingTexture", Shape::Vector, 4},
    {kSasAddingSphereTexture, "AddingSphereTexture", Shape::Vector, 4},
    {kSasMultiplyingSphereTexture, "MultiplyingSphereTexture", Shape::Vector, 4},
    {kSasGroundShadowColor, "GroundShadowColor", Shape::Vector, 4},
};

constexpr NamedParameter names[] = {
    {"matWorld", Shape::Matrix, kSasEffectWorld},
    {"matWorldViewProj", Shape::Matrix, kSasWorldViewProjection},
    {"matLightViewProj", Shape::Matrix, kSasWorldViewProjection, false, true},
    {"matRotate", Shape::Matrix, kSasRotation},
    {"EgColor", Shape::Vector, kSasEdgeLighting},
    {"ToonColor", Shape::Vector, kSasToonColor},
    {"LightDir", Shape::Vector, kSasDirection, false, true},
    {"SpcColor", Shape::Vector, kSasSpecularLighting},
    {"Place", Shape::Vector, kSasPosition},
    {"DifColor", Shape::Vector, kSasDiffuseLighting},
    {"parthf", Shape::Boolean, kSasParthf},
    {"spadd", Shape::Boolean, kSasSphereAdd},
    {"transp", Shape::Boolean, kSasTransparent},
    {"use_texture", Shape::Boolean, kSasUseTexture, true},
    {"use_spheremap", Shape::Boolean, kSasUseSphereMap, true},
    {"use_subtexture", Shape::Boolean, kSasUseSubtexture, true},
    {"use_toon", Shape::Boolean, kSasUseToon, true},
    {"VertexCount", Shape::Integer, kSasVertexCount},
    {"SubsetCount", Shape::Integer, kSasSubsetCount},
    {"opadd", Shape::Boolean, kSasAdditiveBlend},
    {"TexCAdd", Shape::Vector, kSasAddingTexture},
    {"TexCMul", Shape::Vector, kSasMultiplyingTexture},
    {"SphCAdd", Shape::Vector, kSasAddingSphereTexture},
    {"SphCMul", Shape::Vector, kSasMultiplyingSphereTexture},
};

bool MatchesShape(Shape shape, const D3DXPARAMETER_DESC& desc, UINT components)
{
    switch (shape) {
    case Shape::Matrix:
        return (desc.Class == D3DXPC_MATRIX_ROWS || desc.Class == D3DXPC_MATRIX_COLUMNS) &&
               desc.Type == D3DXPT_FLOAT && desc.Rows == 4 && desc.Columns == 4;
    case Shape::Vector:
        return desc.Class == D3DXPC_VECTOR && desc.Rows == 1 && desc.Type == D3DXPT_FLOAT &&
               (!components || desc.Columns == components);
    case Shape::Texture:
        return desc.Class == D3DXPC_OBJECT && (desc.Type == D3DXPT_TEXTURE || desc.Type == D3DXPT_TEXTURE2D);
    default:
        return desc.Class == D3DXPC_SCALAR && desc.Rows * desc.Columns == 1 &&
               desc.Type == (shape == Shape::Boolean ? D3DXPT_BOOL :
                             shape == Shape::Integer ? D3DXPT_INT : D3DXPT_FLOAT);
    }
}

bool Accepts(const Semantic& semantic, const D3DXPARAMETER_DESC& desc)
{
    if (desc.Elements && semantic.id != kSasTextureValue)
        return false;

    switch (semantic.id) {
    case kSasControlObject:
        if (MatchesShape(Shape::Matrix, desc, 16) || MatchesShape(Shape::Boolean, desc, 1))
            return true;
        if (desc.Type == D3DXPT_BOOL && desc.Class == D3DXPC_VECTOR && desc.Columns == 1)
            return true;
        [[fallthrough]];
    case kSasSpecularPower:
        return MatchesShape(Shape::Float, desc, 1) ||
               (MatchesShape(Shape::Vector, desc, 0) && desc.Columns != 2);
    case kSasDiffuse:
    case kSasAmbient:
    case kSasEmissive:
    case kSasSpecular:
    case kSasToonColor:
    case kSasEdgeColor:
    case kSasPosition:
    case kSasDirection:
        return MatchesShape(Shape::Vector, desc, 3) || MatchesShape(Shape::Vector, desc, 4);
    case kSasLeftMouseDown:
    case kSasMiddleMouseDown:
    case kSasRightMouseDown:
        return MatchesShape(Shape::Vector, desc, 0);
    default:
        return MatchesShape(semantic.shape, desc, semantic.components) ||
               (semantic.shape == Shape::Float && MatchesShape(Shape::Vector, desc, 1));
    }
}

const Semantic* FindSemantic(const D3DXPARAMETER_DESC& desc)
{
    if (!desc.Semantic)
        return nullptr;
    for (const auto& entry : semantics) {
        if (_stricmp(desc.Semantic, entry.name))
            continue;
        // Object parameters may share color and direction semantics with numeric inputs.
        if (desc.Class == D3DXPC_OBJECT &&
            ((entry.id >= kSasDiffuse && entry.id <= kSasSpecular) ||
             (entry.id >= kSasSpecularPower && entry.id <= kSasDirection)))
            return nullptr;
        return &entry;
    }
    return nullptr;
}

bool RegisterControl(const SasParameter& param)
{
    if (param.literal() && !param.annotation("Name"))
        return true;
    SasControlObject control;
    control.param = param.handle;
    if (!param.string("Name", control.objectName, true))
        return false;
    param.string("Item", control.itemName);
    const auto& desc = param.desc;
    if (desc.Type == D3DXPT_BOOL)
        control.output = ControlOutput::Visibility;
    else if (desc.Class == D3DXPC_MATRIX_ROWS || desc.Class == D3DXPC_MATRIX_COLUMNS)
        control.output = ControlOutput::Matrix;
    else if (desc.Columns > 1)
        control.output = desc.Columns == 4 ? ControlOutput::Vector4 : ControlOutput::Vector3;
    param.owner.bindings.frame.push_back(
        {param.handle, kSasControlObject, param.desc.Columns, false, param.owner.controls.size()});
    param.owner.controls.push_back(std::move(control));
    return true;
}

bool RegisterAnimation(const SasParameter& param)
{
    if (param.literal() && !param.annotation("ResourceName"))
        return true;
    std::string file, path;
    if (!param.string("ResourceName", file, true) || !param.resolvePath(file, path))
        return false;
    const char* dot = std::strrchr(file.c_str(), '.');
    if (!dot || (_stricmp(dot, ".png") && _stricmp(dot, ".gif"))) {
        SasLogFormat(&param.owner, "Error: unsupported file type: %s (parameter: '%s')\n",
                     file.c_str(), param.desc.Name);
        return false;
    }
    SasLogFormat(&param.owner, "Loading texture file: %s\n", path.c_str());
    std::string error;
    AnimationBinding binding;
    binding.param = param.handle;
    binding.animation = AnimatedTexture::load(param.owner.device, path, error);
    if (!binding.animation) {
        SasLogFormat(&param.owner, "%s", error.c_str());
        return false;
    }
    auto scalar = [&](const char* name, double& result) {
        auto key = param.annotation(name);
        if (!key)
            return true;
        float value = 0;
        if (param.effect->GetFloat(key, &value) != S_OK)
            return param.readError(name);
        result = value;
        return true;
    };
    if (!scalar("Offset", binding.offset) || !scalar("Speed", binding.speed))
        return false;

    std::string name;
    if (param.string("SeekVariable", name)) {
        binding.seek = param.effect->GetParameterByName(nullptr, name.c_str());
        if (!binding.seek) {
            SasLogFormat(&param.owner, "Error: unknown parameter name: %s (parameter: '%s')\n",
                         name.c_str(), param.desc.Name);
            return false;
        }
        D3DXPARAMETER_DESC seek{};
        if (param.effect->GetParameterDesc(binding.seek, &seek) != S_OK ||
            (seek.Type != D3DXPT_BOOL && seek.Type != D3DXPT_INT && seek.Type != D3DXPT_FLOAT)) {
            SasLogFormat(&param.owner, "Error: type of SeekVariable must be 'float': %s (parameter: '%s')\n",
                         name.c_str(), param.desc.Name);
            return false;
        }
    }
    param.owner.bindings.material.push_back(
        {param.handle, kSasAnimatedTexture, param.desc.Columns, false, param.owner.animations.size()});
    param.owner.animations.push_back(std::move(binding));
    return true;
}

bool RegisterTextureValue(const SasParameter& param)
{
    if (param.literal() && !param.annotation("TextureName"))
        return true;
    std::string name;
    if (!param.string("TextureName", name, true))
        return false;
    auto texture = param.effect->GetParameterByName(nullptr, name.c_str());
    if (!texture) {
        SasLogFormat(&param.owner, "Error: unknown texture name: %s (parameter: '%s')\n",
                     name.c_str(), param.desc.Name);
        return false;
    }
    D3DXPARAMETER_DESC desc{};
    if (param.effect->GetParameterDesc(texture, &desc) != S_OK ||
        (desc.Type != D3DXPT_TEXTURE && desc.Type != D3DXPT_TEXTURE2D)) {
        SasLogFormat(&param.owner, "Error: invalid texture type: %s (parameter: '%s')\n",
                     name.c_str(), param.desc.Name);
        return false;
    }
    param.owner.bindings.frame.push_back(
        {param.handle, kSasTextureValue, param.desc.Columns, false, param.owner.textureValues.size()});
    param.owner.textureValues.emplace_back(param.handle, texture, param.desc.Elements);
    return true;
}

bool ResolveObject(const SasParameter& param, SasSemanticId id, bool& light)
{
    const bool matrix = id >= kSasWorld && id <= kSasWorldViewProjectionInverseTranspose;
    const bool direction = id == kSasPosition || id == kSasDirection;
    const bool color = id == kSasDiffuse || id == kSasAmbient || id == kSasSpecular;
    const bool material = id == kSasEmissive || id == kSasSpecularPower;
    if (!matrix && !direction && !color && !material)
        return true;

    std::string object;
    if (!param.string("Object", object)) {
        if (!color && !direction)
            return true;
        if (!param.literal() && !param.annotation("Object"))
            SasLogFormat(&param.owner, "Warning: annotation 'Object' is not found. ignored. (parameter: %s)\n",
                         param.desc.Name);
        return false;
    }
    light = !_stricmp(object.c_str(), "Light") || !_stricmp(object.c_str(), "Light0");
    if ((light && !material) || ((matrix || direction) && !_stricmp(object.c_str(), "Camera")) ||
        ((color || material) && !_stricmp(object.c_str(), "Geometry")))
        return true;
    SasLogFormat(&param.owner, "Warning: object type '%s' is not supported. ignored. (parameter: %s)\n",
                 object.c_str(), param.desc.Name);
    return false;
}

void RegisterBinding(const SasParameter& param, SasSemanticId id, bool light)
{
    auto& bindings = param.owner.bindings;
    const SasRuntimeParameter binding{param.handle, id, param.desc.Columns, light};
    if (light && (id == kSasDiffuse || id == kSasAmbient || id == kSasSpecular)) {
        // Each draw can override the light captured at the start of the frame.
        bindings.frame.push_back(binding);
        bindings.model.push_back(binding);
        return;
    }

    const bool cameraMatrix = !light &&
        ((id >= kSasView && id <= kSasProjectionInverseTranspose) ||
         (id >= kSasViewProjection && id <= kSasViewProjectionInverseTranspose));
    if (cameraMatrix || id == kSasPosition || id == kSasDirection ||
        (id >= kSasTime && id <= kSasElapsedTime2) ||
        (id >= kSasMousePosition && id <= kSasRightMouseDown)) {
        bindings.frame.push_back(binding);
    } else if ((id >= kSasDiffuse && id <= kSasSpecularPower) ||
               (id >= kSasMaterialTexture && id <= kSasMaterialToonTexture) ||
               (id >= kSasAddingTexture && id <= kSasGroundShadowColor) ||
               id == kSasEdgeLighting || id == kSasSpecularLighting || id == kSasDiffuseLighting ||
               id == kSasSphereAdd || (id >= kSasUseTexture && id <= kSasUseToon)) {
        bindings.material.push_back(binding);
    } else {
        bindings.model.push_back(binding);
    }
}

bool RegisterRuntime(const SasParameter& param, SasSemanticId id)
{
    bool light = false;
    if (!ResolveObject(param, id, light))
        return true;
    if (id >= kSasTime && id <= kSasElapsedTime2) {
        if (auto annotation = param.annotation("SyncInEditMode")) {
            BOOL sync = FALSE;
            if (param.effect->GetBool(annotation, &sync) != S_OK)
                return param.readError("SyncInEditMode");
            if (id == kSasTime || id == kSasTime2)
                id = sync ? kSasTime2 : kSasTime;
            else
                id = sync ? kSasElapsedTime2 : kSasElapsedTime;
        }
    }
    RegisterBinding(param, id, light);
    return true;
}

bool RegisterParameter(const SasParameter& param, bool runtimeOnly)
{
    const auto& desc = param.desc;
    if (const auto* entry = FindSemantic(desc)) {
        if (!Accepts(*entry, desc)) {
            SasLogFormat(&param.owner, "Error: type of parameter '%s' is invalid (semantic: %s).\n",
                         desc.Name, entry->name);
            return false;
        }
        switch (entry->id) {
        case kSasAnimatedTexture: return runtimeOnly || RegisterAnimation(param);
        case kSasTextureValue:    return runtimeOnly || RegisterTextureValue(param);
        case kSasControlObject:   return runtimeOnly || RegisterControl(param);
        case kSasRenderColorTarget:
        case kSasRenderDepthStencilTarget:
        case kSasOffScreenRenderTarget:
            return runtimeOnly || SasRegisterResource(param, entry->id);
        default:
            return RegisterRuntime(param, entry->id);
        }
    }
    for (const auto& entry : names) {
        if (_stricmp(entry.name, desc.Name))
            continue;
        if (MatchesShape(entry.shape, desc, 4)) {
            RegisterBinding(param, entry.id, entry.light);
            return true;
        }
        if (entry.strict) {
            SasLogFormat(&param.owner, "Error: type of parameter '%s' is invalid.\n", desc.Name);
            return false;
        }
        break;
    }
    switch (desc.Type) {
    case D3DXPT_TEXTURE:
    case D3DXPT_TEXTURE2D:
    case D3DXPT_TEXTURE3D:
    case D3DXPT_TEXTURECUBE:
        return runtimeOnly || SasRegisterResource(param, kSasTexture);
    default:
        return true;
    }
}

bool ScanParameters(SasEffect& sas, UINT count, bool runtimeOnly)
{
    for (UINT i = 0; i < count; ++i) {
        auto handle = sas.effect->GetParameter(nullptr, i);
        D3DXPARAMETER_DESC desc{};
        if (!handle || sas.effect->GetParameterDesc(handle, &desc) != S_OK || !desc.Name)
            continue;
        if (!RegisterParameter(SasParameter(sas, handle, desc), runtimeOnly))
            sas.hasErrors = true;
    }
    return !sas.hasErrors;
}

} // namespace

bool SasRegisterParameters(SasEffect& sas, UINT count)
{
    return ScanParameters(sas, count, false);
}

SasBindings SasResolveBindings(ID3DXEffect* effect)
{
    SasEffect sas;
    sas.effect = effect;
    D3DXEFFECT_DESC desc{};
    if (effect->GetDesc(&desc) == S_OK)
        ScanParameters(sas, desc.Parameters, true);
    return std::move(sas.bindings);
}

} // namespace mme
