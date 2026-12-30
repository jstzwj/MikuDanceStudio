#include "sas_exec.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"MME resource test", WS_OVERLAPPED,
        0, 0, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};

struct File {
    fs::path path = fs::temp_directory_path() / ("mme_sas_" + std::to_string(GetCurrentProcessId()) + ".fx");

    ~File() {
        std::error_code error;
        fs::remove(path, error);
    }

    ComPtr<ID3DXEffect> compile(IDirect3DDevice9* device, const char* source) const {
        std::ofstream(path) << source << "\ntechnique Main { pass P {} }\n";
        ComPtr<ID3DXEffect> effect;
        ComPtr<ID3DXBuffer> errors;
        auto result = D3DXCreateEffectFromFileA(device, path.string().c_str(), nullptr, nullptr, 0,
                                                nullptr, &effect, &errors);
        if (FAILED(result) && errors)
            throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
        check(SUCCEEDED(result), "D3DXCreateEffectFromFile");
        return effect;
    }
};

using Parsed = std::unique_ptr<mme::SasEffect, decltype(&mme::SasUnload)>;

Parsed parse(IDirect3DDevice9* device, ID3DXEffect* effect, const File& file)
{
    std::string failure;
    Parsed sas(mme::SasParse(effect, file.path.string(), device, &failure), mme::SasUnload);
    if (!sas)
        throw std::runtime_error(failure);
    return sas;
}

void checkSize(const mme::SasResource& target, UINT width, UINT height)
{
    D3DSURFACE_DESC desc{};
    check(target.surface && SUCCEEDED(target.surface->GetDesc(&desc)), "missing level-zero surface");
    check(desc.Width == width && desc.Height == height, "wrong resource size");
}

void checkDepth(const mme::SasResource& depth)
{
    IDirect3DSurface9* surface = nullptr;
    check(mme::SasFindDepthSurface(depth.texture.get(), &surface) && depth.surface.Get() == surface,
          "depth placeholder registration");
}

void checkScriptTargets(IDirect3DDevice9* device, mme::SasEffect& sas)
{
    auto& tech = sas.techniques.front();
    auto& pass = tech.passes.front();
    check(mme::SasCompileScript(sas, tech,
              "RenderColorTarget=Cube[5];ScriptExternal=Color;Pass=P;Clear=Color;") &&
          mme::SasCompileScript(sas, tech, "RenderColorTarget=Cube;Draw=Geometry;", &pass),
          "compile a target switch in both script scopes");

    mme::SasRunState run(device);
    check(mme::SasRunTechnique(sas, tech, device, run, mme::SasRunMode::ToExternal) == S_OK &&
          run.suspended && run.commandIndex == 2 && run.redirectedMask == mme::MmeTargetSet::colorBit(0),
          "keep the cube face bound until the scene finishes");
    ComPtr<IDirect3DCubeTexture9> cube;
    ComPtr<IDirect3DSurface9> expected, current;
    check(sas.resources[3].texture->QueryInterface(IID_PPV_ARGS(&cube)) == S_OK &&
          cube->GetCubeMapSurface(D3DCUBEMAP_FACE_NEGATIVE_Z, 0, &expected) == S_OK &&
          device->GetRenderTarget(0, &current) == S_OK && current == expected &&
          run.currentViewport.Width == 256, "select cube face five and update the viewport");

    const auto before = sas.log.size();
    check(mme::SasRunTechnique(sas, tech, device, run) == S_FALSE && sas.runFailed &&
          !run.suspended && !run.redirectedMask && run.commandIndex == 2,
          "a cube without a face stops the pass and propagates S_FALSE through the technique");
    check(sas.log.substr(before) == sas.path +
          ":\nError: invalid render target: RenderColorTarget0=Cube  (technique: Main)\n",
          "report the target once without a synthetic HRESULT");
    D3DVIEWPORT9 view{};
    check(device->GetRenderTarget(0, &current) == S_OK && current.Get() == run.saved.targets[0] &&
          device->GetViewport(&view) == S_OK && view.Width == run.saved.viewport.Width &&
          view.Height == run.saved.viewport.Height, "restore the original target and viewport after failure");

    check(!mme::SasCompileScript(sas, tech, "RenderColorTarget=Cube[2junk];") && tech.script->empty() &&
          sas.log.find("unknown texture name: Cube[2junk]") != std::string::npos,
          "a cube face is exactly one digit");
}

void checkTargets(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS& pp, const File& file)
{
    auto effect = file.compile(device, R"fx(
        texture Fixed : RENDERCOLORTARGET <
            int2 Dimensions = {16,8}; int Levels = 3; int MipLevels = 1; string Format = "FMT_A8R8G8B8";
        >;
        texture Relative : OFFSCREENRENDERTARGET <
            float2 ViewportRatio = {0.5,0.25}; string format = "D3DFMT_a8r8g8b8";
            string DefaultEffect = " self = hide ; *.x = main_default ; * = ; ";
            float4 ClearColor = {-1,0.5,2,1}; float ClearDepth = 0.75; bool AntiAlias = true;
        >;
        texture Depth : RENDERDEPTHSTENCILTARGET;
        texture Cube : RENDERCOLORTARGET < string ResourceType = "Cube"; >;
        texture Empty;
        texture Optional : RENDERCOLORTARGET < int Format = 1; >;
    )fx");
    auto sas = parse(device, effect.Get(), file);
    check(sas->resources.size() == 5, "plain texture without source must be skipped");
    check(sas->resources.back().format == D3DFMT_A8R8G8B8 &&
          sas->log.find("Warning: type of annotation 'Format' is invalid. ignored.") != std::string::npos,
          "bad optional string must warn and retain the default format");
    auto& fixed = sas->resources[0];
    auto& relative = sas->resources[1];
    auto& depth = sas->resources[2];
    auto& cube = sas->resources[3];
    checkSize(fixed, 16, 8);
    checkSize(relative, 32, 16);
    checkSize(depth, 64, 64);
    checkDepth(depth);
    check(fixed.texture->GetLevelCount() == 1 && fixed.format == D3DFMT_A8R8G8B8, "mip annotation priority");
    check(relative.offscreenDepth && relative.antiAlias && relative.hasClearDepth &&
          relative.clearDepth == 0.75f && relative.hasClearColor && relative.clearColorArgb == 0xff007fff,
          "offscreen clear and depth settings");
    check(relative.description == "Relative in " + file.path.filename().string() &&
          relative.defaultEffectMap.size() == 3 && relative.defaultEffectMap[2].second == "none",
          "offscreen defaults");
    check(cube.texture->GetType() == D3DRTYPE_CUBETEXTURE && cube.dimensions.width == 256, "cube defaults");

    auto* fixedTexture = fixed.texture.get();
    auto* cubeTexture = cube.texture.get();
    auto* oldDepth = depth.texture.get();
    D3DVIEWPORT9 viewport{0, 0, 32, 32, 0, 1};
    check(SUCCEEDED(device->SetViewport(&viewport)), "SetViewport");
    check(SUCCEEDED(mme::SasRefreshViewport(sas.get(), device)), "refresh render targets");
    check(fixed.texture.get() == fixedTexture && cube.texture.get() == cubeTexture,
          "viewport refresh replaced a fixed-size texture");
    checkSize(relative, 16, 8);
    checkSize(depth, 32, 32);
    checkDepth(depth);
    IDirect3DSurface9* stale = nullptr;
    if (oldDepth != depth.texture.get())
        check(!mme::SasFindDepthSurface(oldDepth, &stale), "stale depth after resize");

    auto* beforeReset = depth.texture.get();
    mme::SasReleaseDeviceResources(sas.get());
    check(!mme::SasFindDepthSurface(beforeReset, &stale), "stale depth after loss");
    for (const auto& resource : sas->resources) {
        ComPtr<IDirect3DBaseTexture9> texture;
        check(SUCCEEDED(effect->GetTexture(resource.param, &texture)) && !texture &&
              !resource.texture && !resource.surface && !resource.offscreenDepth, "incomplete unbind");
    }
    check(SUCCEEDED(effect->OnLostDevice()) && SUCCEEDED(device->Reset(&pp)) &&
          SUCCEEDED(effect->OnResetDevice()), "Reset");
    check(SUCCEEDED(mme::SasRecreateResources(sas.get(), device)), "restore targets");
    checkSize(fixed, 16, 8);
    checkSize(relative, 16, 8);
    checkSize(depth, 32, 32);
    checkDepth(depth);
    check(mme::SasRefreshViewport(sas.get(), device, {32, 32}) == S_FALSE,
          "restored effect keeps the previous pass viewport");
    check(mme::SasRefreshViewport(sas.get(), device) == S_OK, "adopt changed viewport on the next pass");
    checkSize(relative, 32, 16);
    checkSize(depth, 64, 64);
    checkDepth(depth);
    checkScriptTargets(device, *sas);
    auto* placeholder = depth.texture.get();
    sas.reset();
    check(!mme::SasFindDepthSurface(placeholder, &stale), "stale depth after unload");
}

void checkGenerated(IDirect3DDevice9* device, const File& file)
{
    auto effect = file.compile(device, R"fx(
        float4 Fill(float2 uv : POSITION, float2 size : PSIZE) : COLOR {
            return float4(1,0,0,1);
        }
        texture Generated < string Function = "Fill"; int Levels = 1; >;
        texture Scaled < string Function = "Fill"; float2 ViewportRatio = {0.5,0.5}; >;
    )fx");
    auto sas = parse(device, effect.Get(), file);
    check(sas->resources.size() == 2, "generated texture count");
    auto& fixed = sas->resources[0];
    auto& scaled = sas->resources[1];
    auto* image = static_cast<IDirect3DTexture9*>(fixed.texture.get());
    D3DSURFACE_DESC desc{};
    check(SUCCEEDED(image->GetLevelDesc(0, &desc)) && desc.Width == 64 && desc.Height == 64 &&
          desc.Pool == D3DPOOL_MANAGED, "generated default size or pool");
    D3DLOCKED_RECT lock{};
    check(SUCCEEDED(image->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)), "lock generated texture");
    DWORD color = *static_cast<DWORD*>(lock.pBits);
    image->UnlockRect(0);
    check(color == 0xffff0000, "generated texture color");
    D3DVIEWPORT9 viewport{0, 0, 32, 32, 0, 1};
    check(SUCCEEDED(device->SetViewport(&viewport)), "resize generated texture");
    check(SUCCEEDED(mme::SasRefreshViewport(sas.get(), device)), "refresh generated textures");
    check(fixed.texture.get() == image && scaled.texture &&
          SUCCEEDED(static_cast<IDirect3DTexture9*>(scaled.texture.get())->GetLevelDesc(0, &desc)) &&
          desc.Width == 16 && desc.Height == 16, "relative generated texture did not resize");
    mme::SasReleaseDeviceResources(sas.get());
    check(fixed.texture.get() == image && scaled.texture, "managed texture dropped on device loss");

    auto* previous = scaled.texture.get();
    scaled.functionName = "MissingFill";
    viewport.Width = 64;
    check(SUCCEEDED(device->SetViewport(&viewport)), "resize before failed generation");
    check(FAILED(mme::SasRefreshViewport(sas.get(), device)), "propagate texture generation failure");
    ComPtr<IDirect3DBaseTexture9> bound;
    check(!scaled.texture && SUCCEEDED(effect->GetTexture(scaled.param, &bound)) &&
          bound.Get() == previous, "a failed resize must not publish a null texture");
}

void checkErrors(IDirect3DDevice9* device, const File& file)
{
    auto effect = file.compile(device, R"fx(
        texture Good : RENDERDEPTHSTENCILTARGET;
        float2 WrongPower : SPECULARPOWER;
        float2 WrongControl : CONTROLOBJECT < string Name = "(self)"; >;
        float WrongFlag[2] : TIME;
        texture BadSize : RENDERCOLORTARGET < int2 Dimensions = {8,8}; int Width = 8; >;
        texture BadType : OFFSCREENRENDERTARGET < string ResourceType = "Cube"; >;
        texture BadFormat : RENDERCOLORTARGET < string Format = "D3DFMT_InvalidFormat"; >;
        float4 Missing[1] : TEXTUREVALUE < string TextureName = "Unknown"; >;
    )fx");
    std::string log;
    Parsed invalid(mme::SasParse(effect.Get(), file.path.string(), device, &log), mme::SasUnload);
    check(!invalid, "invalid resource accepted");
    size_t pos = 0;
    for (const char* name : {"WrongPower", "WrongControl", "WrongFlag", "BadSize", "BadType", "BadFormat", "Missing"}) {
        pos = log.find(name, pos);
        if (pos == std::string::npos)
            throw std::runtime_error("missing or unordered error for " + std::string(name) + "\n" + log);
    }
    ComPtr<IDirect3DBaseTexture9> texture;
    check(SUCCEEDED(effect->GetTexture("Good", &texture)) && !texture, "failed parse retained depth binding");
}

void run(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS& pp)
{
    File file;
    checkTargets(device, pp, file);
    checkGenerated(device, file);
    checkErrors(device, file);
}
}

int main() {
    Window window;
    ComPtr<IDirect3D9> d3d;
    d3d.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (!window.handle || !d3d) return 77;
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window.handle;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    ComPtr<IDirect3DDevice9> device;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.handle,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device))) return 77;
    try {
        run(device.Get(), pp);
        check(device.Detach()->Release() == 0, "device retained after resource teardown");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
