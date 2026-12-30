#include "sas_parameters.h"
#include "effect_engine.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace mme {
namespace {

using Microsoft::WRL::ComPtr;

struct SasFormatEntry {
    const char* name;
    D3DFORMAT   format;
};

const SasFormatEntry kFormatTable[] = {
    {"UNKNOWN", D3DFMT_UNKNOWN}, {"R8G8B8", D3DFMT_R8G8B8},
    {"A8R8G8B8", D3DFMT_A8R8G8B8}, {"X8R8G8B8", D3DFMT_X8R8G8B8},
    {"R5G6B5", D3DFMT_R5G6B5}, {"X1R5G5B5", D3DFMT_X1R5G5B5},
    {"A1R5G5B5", D3DFMT_A1R5G5B5}, {"A4R4G4B4", D3DFMT_A4R4G4B4},
    {"R3G3B2", D3DFMT_R3G3B2}, {"A8", D3DFMT_A8},
    {"A8R3G3B2", D3DFMT_A8R3G3B2}, {"X4R4G4B4", D3DFMT_X4R4G4B4},
    {"A2B10G10R10", D3DFMT_A2B10G10R10}, {"A8B8G8R8", D3DFMT_A8B8G8R8},
    {"X8B8G8R8", D3DFMT_X8B8G8R8}, {"G16R16", D3DFMT_G16R16},
    {"A2R10G10B10", D3DFMT_A2R10G10B10}, {"A16B16G16R16", D3DFMT_A16B16G16R16},
    {"A8P8", D3DFMT_A8P8}, {"P8", D3DFMT_P8},
    {"L8", D3DFMT_L8}, {"A8L8", D3DFMT_A8L8},
    {"A4L4", D3DFMT_A4L4}, {"V8U8", D3DFMT_V8U8},
    {"L6V5U5", D3DFMT_L6V5U5}, {"X8L8V8U8", D3DFMT_X8L8V8U8},
    {"Q8W8V8U8", D3DFMT_Q8W8V8U8}, {"V16U16", D3DFMT_V16U16},
    {"A2W10V10U10", D3DFMT_A2W10V10U10}, {"UYVY", D3DFMT_UYVY},
    {"R8G8_B8G8", D3DFMT_R8G8_B8G8}, {"YUY2", D3DFMT_YUY2},
    {"G8R8_G8B8", D3DFMT_G8R8_G8B8}, {"DXT1", D3DFMT_DXT1},
    {"DXT2", D3DFMT_DXT2}, {"DXT3", D3DFMT_DXT3},
    {"DXT4", D3DFMT_DXT4}, {"DXT5", D3DFMT_DXT5},
    {"D16_LOCKABLE", D3DFMT_D16_LOCKABLE}, {"D32", D3DFMT_D32},
    {"D15S1", D3DFMT_D15S1}, {"D24S8", D3DFMT_D24S8},
    {"D24X8", D3DFMT_D24X8}, {"D24X4S4", D3DFMT_D24X4S4},
    {"D16", D3DFMT_D16}, {"D32F_LOCKABLE", D3DFMT_D32F_LOCKABLE},
    {"D24FS8", D3DFMT_D24FS8}, {"L16", D3DFMT_L16},
    {"VERTEXDATA", D3DFMT_VERTEXDATA}, {"INDEX16", D3DFMT_INDEX16},
    {"INDEX32", D3DFMT_INDEX32}, {"Q16W16V16U16", D3DFMT_Q16W16V16U16},
    {"MULTI2_ARGB8", D3DFMT_MULTI2_ARGB8}, {"R16F", D3DFMT_R16F},
    {"G16R16F", D3DFMT_G16R16F}, {"A16B16G16R16F", D3DFMT_A16B16G16R16F},
    {"R32F", D3DFMT_R32F}, {"G32R32F", D3DFMT_G32R32F},
    {"A32B32G32R32F", D3DFMT_A32B32G32R32F}, {"CxV8U8", D3DFMT_CxV8U8}
};

const char* FormatName(D3DFORMAT format)
{
    for (const auto& entry : kFormatTable)
        if (entry.format == format)
            return entry.name;
    return "UNKNOWN";
}

bool ReadFormat(const SasParameter& param, SasResource& res)
{
    std::string name;
    if (param.string("Format", name)) {
        const char* format = name.c_str();
        if (!_strnicmp(format, "FMT_", 4))
            format += 4;
        else if (!_strnicmp(format, "D3DFMT_", 7))
            format += 7;
        for (const auto& entry : kFormatTable) {
            if (!_stricmp(format, entry.name)) {
                res.format = entry.format;
                return true;
            }
        }
        SasLogFormat(&param.owner, "Error: unknown texture format: %s  (parameter: '%s')\n",
                     format, res.name.c_str());
        return false;
    }
    res.format = D3DFMT_A8R8G8B8;
    if (res.semanticId == kSasRenderDepthStencilTarget) {
        ComPtr<IDirect3DSurface9> depth;
        D3DSURFACE_DESC desc{};
        auto* device = param.owner.device;
        if (device && SUCCEEDED(device->GetDepthStencilSurface(&depth)) && depth &&
            SUCCEEDED(depth->GetDesc(&desc)))
            res.format = desc.Format;
        else
            res.format = D3DFMT_D24S8;
    }
    return true;
}

bool ReadTextureType(const SasParameter& param, SasResource& res)
{
    res.textureType = param.desc.Type;
    std::string type;
    if (param.string("ResourceType", type)) {
        if (!_stricmp(type.c_str(), "2D"))
            res.textureType = D3DXPT_TEXTURE2D;
        else if (!_stricmp(type.c_str(), "3D"))
            res.textureType = D3DXPT_TEXTURE3D;
        else if (!_stricmp(type.c_str(), "Cube"))
            res.textureType = D3DXPT_TEXTURECUBE;
        else {
            SasLogFormat(&param.owner, "Error: value of annotation 'ResourceType' is invalid: %s  "
                         "(parameter: %s)\n", type.c_str(), res.name.c_str());
            return false;
        }
        if (param.desc.Type != D3DXPT_TEXTURE && param.desc.Type != res.textureType) {
            SasLogFormat(&param.owner, "Error: annotation 'ResourceType' conflicts with type of "
                         "parameter.  (parameter: %s)\n", res.name.c_str());
            return false;
        }
    }
    if (res.semanticId == kSasTexture || res.textureType == D3DXPT_TEXTURE ||
        res.textureType == D3DXPT_TEXTURE2D ||
        (res.semanticId == kSasRenderColorTarget && res.textureType == D3DXPT_TEXTURECUBE))
        return true;
    SasLogFormat(&param.owner, "Error: invalid texture type.  (parameter: %s)\n", res.name.c_str());
    return false;
}

bool ReadDimensions(const SasParameter& param, SasResource& res)
{
    auto ratio = param.annotation("ViewportRatio");
    auto dimensions = param.annotation("Dimensions");
    const char* names[] = {"Width", "Height", "Depth"};
    D3DXHANDLE axes[] = {param.annotation(names[0]), param.annotation(names[1]), param.annotation(names[2])};
    const bool separate = axes[0] || axes[1] || axes[2];
    if ((ratio && dimensions) || (separate && (ratio || dimensions))) {
        SasLogFormat(&param.owner, "Error: annotations 'ViewportRatio', 'Dimensions' and "
                     "('Width','Height','Depth') are mutually exclusive.  (parameter: '%s')\n",
                     res.name.c_str());
        return false;
    }

    if (ratio) {
        std::array<float, 2> scale{1, 1};
        if (param.effect->GetFloatArray(ratio, scale.data(), 2) != S_OK)
            return param.readError("ViewportRatio");
        res.viewportRatio = scale;
    } else {
        int size[] = {-1, -1, -1};
        if (dimensions) {
            D3DXPARAMETER_DESC desc{};
            if (param.effect->GetParameterDesc(dimensions, &desc) != S_OK ||
                desc.Columns < 1 || desc.Columns > 3 ||
                param.effect->GetIntArray(dimensions, size, desc.Columns) != S_OK)
                return param.readError("Dimensions");
        } else {
            for (int i = 0; i < 3; ++i)
                if (axes[i] && param.effect->GetInt(axes[i], &size[i]) != S_OK)
                    return param.readError(names[i]);
        }
        for (int& value : size)
            if (value < 0)
                value = -1;
        res.dimensions = {size[0], size[1], size[2]};
        if (res.semanticId != kSasTexture && size[0] == -1) {
            if (res.textureType == D3DXPT_TEXTURECUBE)
                res.dimensions.width = 256;
            else if (size[1] == -1)
                res.viewportRatio = std::array<float, 2>{1, 1};
        }
    }

    auto levels = param.annotation("Miplevels");
    if (!levels)
        levels = param.annotation("Levels");
    if (levels) {
        int value = -1;
        if (param.effect->GetInt(levels, &value) != S_OK)
            return param.readError("Miplevels");
        res.mipLevels = value >= 0 ? value : -1;
    } else if (res.semanticId != kSasTexture) {
        res.mipLevels = 1;
    }
    return true;
}

std::string Trim(const std::string& token)
{
    constexpr char spaces[] = " \t\v\r\n";
    auto begin = token.find_first_not_of(spaces);
    return begin == std::string::npos ? std::string{} :
           token.substr(begin, token.find_last_not_of(spaces) - begin + 1);
}

bool ReadDefaultEffects(const SasParameter& param, SasResource& res)
{
    std::string rules;
    if (!param.string("DefaultEffect", rules))
        return true;
    std::istringstream stream(rules);
    std::string row;
    while (std::getline(stream, row, ';')) {
        if (Trim(row).empty())
            continue;
        auto equals = row.find('=');
        auto pattern = Trim(row.substr(0, equals));
        if (equals == std::string::npos || pattern.empty()) {
            SasLogFormat(&param.owner, "Error: 'DefaultEffect' syntax error: %s  (parameter: %s)\n",
                         row.c_str(), res.name.c_str());
            return false;
        }
        auto value = Trim(row.substr(equals + 1));
        std::string target;
        if (value.empty() || !_stricmp(value.c_str(), "none"))
            target = "none";
        else if (!_stricmp(value.c_str(), "hide"))
            target = "hide";
        else if (!_stricmp(value.c_str(), "main_default"))
            target = "main_default";
        else if (!param.resolvePath(value, target))
            return false;
        res.defaultEffectMap.emplace_back(std::move(pattern), std::move(target));
    }
    return true;
}

bool ReadOffscreenSettings(const SasParameter& param, SasResource& res)
{
    if (!param.string("Description", res.description)) {
        const auto& path = param.owner.path;
        res.description = res.name + " in " + path.substr(path.find_last_of("\\/") + 1);
    }
    if (!ReadDefaultEffects(param, res))
        return false;
    SasLogFormat(&param.owner, "Info: new OffScreen RenderTarget: %s\n", res.name.c_str());
    auto invalid = [&](const char* name) {
        SasLogFormat(&param.owner, "Error: annotation '%s' is invalid. (parameter: %s)\n",
                     name, res.name.c_str());
        return false;
    };
    if (auto key = param.annotation("ClearColor")) {
        float rgba[] = {1, 1, 1, 1};
        if (param.effect->GetFloatArray(key, rgba, 4) != S_OK)
            return invalid("ClearColor");
        auto byte = [](float v) { return static_cast<DWORD>(std::clamp(v, 0.f, 1.f) * 255.f); };
        res.clearColorArgb = D3DCOLOR_ARGB(byte(rgba[3]), byte(rgba[0]), byte(rgba[1]), byte(rgba[2]));
        res.hasClearColor = true;
    }
    if (auto key = param.annotation("ClearDepth")) {
        if (param.effect->GetFloat(key, &res.clearDepth) != S_OK)
            return invalid("ClearDepth");
        res.hasClearDepth = true;
    }
    if (auto key = param.annotation("AntiAlias")) {
        BOOL enabled = FALSE;
        if (param.effect->GetBool(key, &enabled) != S_OK)
            return invalid("ClearColor"); // MMEffect uses the same diagnostic for both annotations.
        res.antiAlias = enabled != FALSE;
    }
    return true;
}

TextureDimensions ResolveSize(const SasEffect& sas, const SasResource& res)
{
    auto size = res.dimensions;
    if (res.viewportRatio) {
        auto scale = [](UINT extent, float ratio) {
            return ratio < 0 ? -1 : static_cast<int>(static_cast<float>(extent) * ratio);
        };
        size.width = scale(sas.viewport.width, (*res.viewportRatio)[0]);
        size.height = scale(sas.viewport.height, (*res.viewportRatio)[1]);
    }
    return size;
}

const char* TextureError(HRESULT result)
{
    switch (result) {
    case D3DERR_INVALIDCALL: return "Invalid call";
    case D3DERR_NOTAVAILABLE: return "Not available";
    case D3DERR_OUTOFVIDEOMEMORY: return "Out of video memory";
    case static_cast<HRESULT>(0x88760B6E): return "Invalid data";
    case E_OUTOFMEMORY: return "Ran out of memory";
    case E_FAIL: return "An undetermined error occurred";
    default: return "n/a";
    }
}

HRESULT CreationError(SasEffect& sas, const SasResource& res, HRESULT result)
{
    if (result == D3DERR_NOTAVAILABLE)
        SasLogFormat(&sas, "Error: failed to create texture (parameter: '%s'): unsupported parameter\n",
                     res.name.c_str());
    else
        SasLogFormat(&sas, "Error: failed to create texture (parameter: '%s'): %s [%08X]\n",
                     res.name.c_str(), TextureError(result), static_cast<UINT>(result));
    return result;
}

using Texture = ComPtr<IDirect3DBaseTexture9>;

HRESULT LoadFile(SasEffect& sas, SasResource& res, TextureDimensions size)
{
    auto* device = sas.device;
    const auto* file = res.resourceName.c_str();
    constexpr DWORD defaultFilter = static_cast<DWORD>(-1);
    const auto levels = res.mipLevels;
    const TextureFileKey key{device, res.resourceName, MmeEngineQueryFileStamp(res.resourceName),
                             res.textureType, size.width, size.height,
                             size.depth, levels};
    res.texture = MmeEngineFindCachedTexture(key);
    if (res.texture)
        return S_OK;

    SasLogFormat(&sas, "Loading texture file: %s\n", file);
    HRESULT result;
    Texture loaded;
    if (res.textureType == D3DXPT_TEXTURE3D) {
        ComPtr<IDirect3DVolumeTexture9> volume;
        result = D3DXCreateVolumeTextureFromFileExA(device, file, size.width, size.height, size.depth,
            levels, 0, D3DFMT_UNKNOWN, D3DPOOL_MANAGED, defaultFilter, defaultFilter, 0, nullptr, nullptr, &volume);
        loaded = std::move(volume);
    } else if (res.textureType == D3DXPT_TEXTURECUBE) {
        ComPtr<IDirect3DCubeTexture9> cube;
        result = D3DXCreateCubeTextureFromFileExA(device, file, size.width, levels, 0, D3DFMT_UNKNOWN,
            D3DPOOL_MANAGED, defaultFilter, defaultFilter, 0, nullptr, nullptr, &cube);
        loaded = std::move(cube);
    } else {
        ComPtr<IDirect3DTexture9> image;
        result = D3DXCreateTextureFromFileExA(device, file, size.width, size.height, levels, 0, D3DFMT_UNKNOWN,
            D3DPOOL_MANAGED, defaultFilter, defaultFilter, 0, nullptr, nullptr, &image);
        loaded = std::move(image);
    }
    if (FAILED(result) || !loaded)
        return FAILED(result) ? result : E_FAIL;
    res.texture = MmeEngineCacheTexture(key, loaded.Detach());
    return S_OK;
}

HRESULT GenerateTexture(SasEffect& sas, SasResource& res, TextureDimensions size, Texture& generated)
{
    ComPtr<ID3DXBuffer> code, errors;
    HRESULT result = D3DXCompileShaderFromFileA(sas.path.c_str(), nullptr, nullptr, res.functionName.c_str(),
                                               res.functionTarget.c_str(), 0, &code, &errors, nullptr);
    auto fillError = [&](HRESULT hr) {
        SasLogFormat(&sas, "Error: failed to fill texture (parameter: '%s'): %s [%08X]\n",
                     res.name.c_str(), TextureError(hr), static_cast<UINT>(hr));
        return hr;
    };
    if (FAILED(result)) {
        if (!errors || !errors->GetBufferSize())
            return fillError(result);
        SasLogFormat(&sas, "Error: failed to fill texture (parameter: '%s'): %s\n",
                     res.name.c_str(), static_cast<const char*>(errors->GetBufferPointer()));
        return result;
    }

    ComPtr<ID3DXTextureShader> shader;
    result = D3DXCreateTextureShader(static_cast<const DWORD*>(code->GetBufferPointer()), &shader);
    if (FAILED(result))
        return fillError(result);

    if (size.width == -1) size.width = 64;
    if (size.height == -1) size.height = 64;
    if (size.depth == -1) size.depth = 64;

    HRESULT fill;
    if (res.textureType == D3DXPT_TEXTURE3D) {
        ComPtr<IDirect3DVolumeTexture9> volume;
        result = D3DXCreateVolumeTexture(sas.device, size.width, size.height, size.depth, res.mipLevels,
                                         0, res.format, D3DPOOL_MANAGED, &volume);
        if (FAILED(result))
            return CreationError(sas, res, result);
        fill = D3DXFillVolumeTextureTX(volume.Get(), shader.Get());
        generated = std::move(volume);
    } else if (res.textureType == D3DXPT_TEXTURECUBE) {
        ComPtr<IDirect3DCubeTexture9> cube;
        result = D3DXCreateCubeTexture(sas.device, size.width, res.mipLevels, 0, res.format, D3DPOOL_MANAGED, &cube);
        if (FAILED(result))
            return CreationError(sas, res, result);
        fill = D3DXFillCubeTextureTX(cube.Get(), shader.Get());
        generated = std::move(cube);
    } else {
        ComPtr<IDirect3DTexture9> image;
        result = D3DXCreateTexture(sas.device, size.width, size.height, res.mipLevels, 0, res.format,
                                   D3DPOOL_MANAGED, &image);
        if (FAILED(result))
            return CreationError(sas, res, result);
        fill = D3DXFillTextureTX(image.Get(), shader.Get());
        generated = std::move(image);
    }
    return FAILED(fill) ? fillError(fill) : S_OK;
}

HRESULT CreateDepthTarget(IDirect3DDevice9* device, const SasResource& res, TextureDimensions size,
                          Texture& texture, ComPtr<IDirect3DSurface9>& surface)
{
    // Match the adjusted extent and sample settings of a color target on this device.
    D3DSURFACE_DESC desc{};
    {
        ComPtr<IDirect3DTexture9> probe;
        HRESULT result = D3DXCreateTexture(device, size.width, size.height, res.mipLevels, D3DUSAGE_RENDERTARGET,
                                           D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &probe);
        if (FAILED(result))
            return result;
        result = probe->GetLevelDesc(0, &desc);
        if (FAILED(result))
            return result;
    }
    HRESULT result = device->CreateDepthStencilSurface(desc.Width, desc.Height, res.format, desc.MultiSampleType,
                                                        desc.MultiSampleQuality, FALSE, &surface, nullptr);
    if (FAILED(result))
        return result;
    ComPtr<IDirect3DTexture9> placeholder;
    result = D3DXCreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &placeholder);
    texture = std::move(placeholder);
    return result;
}

HRESULT CreateColorTarget(IDirect3DDevice9* device, const SasResource& res, TextureDimensions size,
                          Texture& texture, ComPtr<IDirect3DSurface9>& surface)
{
    if (res.textureType == D3DXPT_TEXTURECUBE) {
        ComPtr<IDirect3DCubeTexture9> cube;
        HRESULT result = D3DXCreateCubeTexture(device, size.width, res.mipLevels, D3DUSAGE_RENDERTARGET,
                                               res.format, D3DPOOL_DEFAULT, &cube);
        texture = std::move(cube);
        return result;
    }

    ComPtr<IDirect3DTexture9> image;
    HRESULT result;
    if (res.mipLevels == 0 || res.mipLevels == -1) {
        UINT levels = res.semanticId == kSasOffScreenRenderTarget ? 0 : res.mipLevels;
        result = device->CreateTexture(size.width, size.height, levels,
            D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP, res.format, D3DPOOL_DEFAULT, &image, nullptr);
    } else {
        result = D3DXCreateTexture(device, size.width, size.height, res.mipLevels, D3DUSAGE_RENDERTARGET,
                                   res.format, D3DPOOL_DEFAULT, &image);
    }
    if (FAILED(result))
        return result;
    result = image->GetSurfaceLevel(0, &surface);
    texture = std::move(image);
    return result;
}

HRESULT CreateRenderTarget(SasEffect& sas, SasResource& res, TextureDimensions size, Texture& texture)
{
    ComPtr<IDirect3DSurface9> surface;
    HRESULT result = res.semanticId == kSasRenderDepthStencilTarget
        ? CreateDepthTarget(sas.device, res, size, texture, surface)
        : CreateColorTarget(sas.device, res, size, texture, surface);
    if (FAILED(result) || res.textureType == D3DXPT_TEXTURECUBE)
        return result;
    if (!surface)
        return E_FAIL;

    D3DSURFACE_DESC desc{};
    result = surface->GetDesc(&desc);
    if (FAILED(result))
        return result;
    if (res.semanticId == kSasOffScreenRenderTarget) {
        D3DSURFACE_DESC main{};
        ComPtr<IDirect3DSurface9> target;
        if (res.antiAlias && SUCCEEDED(sas.device->GetRenderTarget(0, &target)) && target)
            target->GetDesc(&main);
        res.offscreenMsType = main.MultiSampleType;
        res.offscreenMsQuality = main.MultiSampleQuality;
        result = sas.device->CreateDepthStencilSurface(desc.Width, desc.Height, D3DFMT_D24S8,
            desc.MultiSampleType, desc.MultiSampleQuality, FALSE, &res.offscreenDepth, nullptr);
        if (FAILED(result))
            return result;
    }
    if (size.width != static_cast<int>(desc.Width) || size.height != static_cast<int>(desc.Height) ||
        res.format != desc.Format) {
        SasLogFormat(&sas, "Warning: texture format of '%s' was automatically adjusted: "
                     "%dx%d(%s) -> %ux%u(%s)\n", res.name.c_str(), size.width, size.height,
                     FormatName(res.format), desc.Width, desc.Height, FormatName(desc.Format));
    }
    res.surface = std::move(surface);
    return S_OK;
}

void ReleaseTexture(SasResource& res)
{
    res.surface.Reset();
    res.texture.reset();
    res.offscreenDepth.Reset();
}

HRESULT CreateResource(SasEffect& sas, SasResource& res)
{
    if (!sas.device)
        return CreationError(sas, res, D3DERR_INVALIDCALL);
    // On resize the effect keeps its reference until SetTexture installs the replacement.
    ReleaseTexture(res);
    const auto size = ResolveSize(sas, res);
    HRESULT result;
    Texture texture;
    if (res.semanticId != kSasTexture) {
        result = CreateRenderTarget(sas, res, size, texture);
    } else if (!res.resourceName.empty()) {
        result = LoadFile(sas, res, size);
    } else {
        result = GenerateTexture(sas, res, size, texture);
        if (FAILED(result))
            return result;
    }
    if (FAILED(result))
        return CreationError(sas, res, result);
    if (texture) {
        const bool depth = res.semanticId == kSasRenderDepthStencilTarget;
        res.texture = {texture.Detach(), [depth](IDirect3DBaseTexture9* value) {
            if (depth)
                SasUnregisterDepthSurface(value);
            value->Release();
        }};
        if (depth)
            SasRegisterDepthSurface(res.texture.get(), res.surface.Get());
    }
    sas.effect->SetTexture(res.param, res.texture.get());
    return S_OK;
}

} // namespace

EffectViewport EffectViewport::current(IDirect3DDevice9* device)
{
    D3DVIEWPORT9 viewport{};
    if (!device || FAILED(device->GetViewport(&viewport)))
        return {};
    return {viewport.Width, viewport.Height};
}

EffectViewport SasResource::targetSize() const
{
    D3DSURFACE_DESC desc{};
    if (!surface || FAILED(surface->GetDesc(&desc)))
        return {};
    return {desc.Width, desc.Height};
}

bool SasRegisterResource(const SasParameter& param, SasSemanticId semantic)
{
    if (param.literal() && !param.desc.Annotations)
        return true;

    SasResource res;
    res.param = param.handle;
    res.name = param.desc.Name;
    res.semanticId = semantic;
    if (!ReadTextureType(param, res) || !ReadDimensions(param, res) || !ReadFormat(param, res))
        return false;
    std::string name;
    if (param.string("ResourceName", name) && !param.resolvePath(name, res.resourceName))
        return false;
    if (param.string("Function", res.functionName) && !param.string("Target", res.functionTarget))
        res.functionTarget = "tx_1_0";
    if (semantic == kSasTexture && res.resourceName.empty() && res.functionName.empty()) {
        if (!param.literal())
            SasLogFormat(&param.owner, "Warning: texture '%s' is not available.\n", res.name.c_str());
        return true;
    }
    if (semantic == kSasOffScreenRenderTarget && !ReadOffscreenSettings(param, res))
        return false;
    if (FAILED(CreateResource(param.owner, res)))
        return false;
    param.owner.resources.push_back(std::move(res));
    return true;
}

void SasReleaseDeviceResources(SasEffect* sas)
{
    if (!sas)
        return;
    for (auto& res : sas->resources) {
        if (res.semanticId == kSasTexture)
            continue;
        if (sas->effect)
            sas->effect->SetTexture(res.param, nullptr);
        ReleaseTexture(res);
    }
    for (auto& binding : sas->animations) {
        if (sas->effect)
            sas->effect->SetTexture(binding.param, nullptr);
        binding.animation->onLostDevice();
    }
}

HRESULT SasRecreateResources(SasEffect* sas, IDirect3DDevice9* device)
{
    if (!sas)
        return S_OK;
    HRESULT result = S_OK;
    if (device) {
        sas->device = device;
        // Reset exposes the backbuffer viewport. Each effect keeps its last
        // drawing extent until the next render plan supplies the actual target.
        for (auto& res : sas->resources) {
            if (res.semanticId == kSasTexture)
                continue;
            HRESULT step = CreateResource(*sas, res);
            if (step != S_OK)
                result = step;
        }
    }
    for (auto& binding : sas->animations) {
        HRESULT step = binding.animation->onResetDevice(device);
        if (step != S_OK)
            result = step;
    }
    return result;
}

HRESULT SasRefreshViewport(SasEffect* sas, IDirect3DDevice9* device, EffectViewport viewport)
{
    if (!sas || !device)
        return S_FALSE;
    if (!viewport.width)
        viewport = EffectViewport::current(device);
    if (!viewport.width || (viewport.width == sas->viewport.width && viewport.height == sas->viewport.height))
        return S_FALSE;
    sas->device = device;
    sas->viewport = viewport;
    for (auto& res : sas->resources) {
        if (!res.viewportRatio)
            continue;
        const HRESULT result = CreateResource(*sas, res);
        if (FAILED(result))
            return result;
    }
    return S_OK;
}

} // namespace mme
