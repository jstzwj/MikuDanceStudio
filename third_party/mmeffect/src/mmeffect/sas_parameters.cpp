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
    param.owner.textureValues.emplace_back(param.handle, texture, param.desc.Elements);
    return true;
}

} // namespace mme
