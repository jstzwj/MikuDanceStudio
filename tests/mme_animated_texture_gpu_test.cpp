#include "effect_engine.h"
#include "emm_manager.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_ui.h"
#include "mme_abi.h"
#include "render_snapshot.h"
#include "pass_planner.h"
#include "sas_exec.h"
#include "material_bind.h"
#include "model_data.h"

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
    HWND handle = CreateWindowW(L"STATIC", L"MME animation test", WS_OVERLAPPED,
        0, 0, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};

struct Runtime {
    explicit Runtime(IDirect3DDevice9* device) {
        mme::MmeUiInitializeRuntime(GetModuleHandleW(nullptr));
        mme::g_context = new mme::MmeContext(device);
        mme::MmeEngineInit(device, true);
    }
    ~Runtime() {
        mme::SasSetHostCallbacks({});
        delete mme::g_ownerManager;
        mme::g_ownerManager = nullptr;
        mme::MmeEngineTerm();
        if (mme::g_effectPool) { mme::g_effectPool->Release(); mme::g_effectPool = nullptr; }
        if (mme::g_offscreenSurface) {
            mme::g_offscreenSurface->Release(); mme::g_offscreenSurface = nullptr;
        }
        delete mme::g_context;
        mme::g_context = nullptr;
        mme::MmeUiShutdownRuntime();
    }
};

constexpr DWORD red = 0xffff0000, green = 0xff00ff00, blue = 0xff0000ff;

void checkPixels(IDirect3DBaseTexture9* texture, DWORD left, DWORD right)
{
    check(texture && texture->GetType() == D3DRTYPE_TEXTURE, "missing animated texture");
    auto* image = static_cast<IDirect3DTexture9*>(texture);
    D3DLOCKED_RECT lock{};
    check(SUCCEEDED(image->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)), "LockRect failed");
    auto* pixels = static_cast<const DWORD*>(lock.pBits);
    DWORD a = pixels[0], b = pixels[1];
    image->UnlockRect(0);
    if (a != left || b != right) {
        std::fprintf(stderr, "expected %08lx %08lx, found %08lx %08lx\n", left, right, a, b);
        throw std::runtime_error("unexpected animation pixels");
    }
}

void checkAnimation(IDirect3DDevice9* device, const fs::path& path, D3DPOOL pool)
{
    std::string error;
    auto animation = mme::AnimatedTexture::load(device, path.string(), error);
    if (!animation) throw std::runtime_error(error);
    D3DSURFACE_DESC desc{};
    auto* texture = static_cast<IDirect3DTexture9*>(animation->texture());
    check(texture && SUCCEEDED(texture->GetLevelDesc(0, &desc)) && desc.Pool == pool,
          "unexpected APNG memory pool");
    auto frame = [&](double time, int index, DWORD left, DWORD right) {
        animation->setFrame(time);
        check(animation->currentFrame() == index, "APNG timing");
        checkPixels(animation->texture(), left, right);
    };
    frame(0, 0, red, red);
    frame(1.0 / 30, 1, red, green);
    frame(.29, 2, blue, red);
    frame(.6, 3, 0, green);
    frame(.8, 0, red, red);
    // A streaming seek composites the requested tile onto the last canvas.
    frame(.6, 3, pool == D3DPOOL_DEFAULT ? red : 0, green);
    frame(2, 3, pool == D3DPOOL_DEFAULT ? red : 0, green);
}

ComPtr<IDirect3DBaseTexture9> bound(ID3DXEffect* effect, const char* name)
{
    ComPtr<IDirect3DBaseTexture9> result;
    check(SUCCEEDED(effect->GetTexture(name, &result)), "GetTexture");
    return result;
}

void checkReadback(IDirect3DDevice9* device, mme::ModelData* model, mme::MaterialBinding* binding)
{
    auto* effect = binding->effect;
    auto read = [&](IDirect3DTexture9* input, unsigned count) {
        check(SUCCEEDED(effect->SetTexture("Input", input)), "assign render target");
        mme::MmeUpdateControlObjects(model, binding, nullptr);
        D3DXVECTOR4 values[3];
        check(SUCCEEDED(effect->GetVectorArray("Values", values, 3)), "GetVectorArray");
        for (unsigned i = 0; i < 3; ++i) {
            auto& v = values[i];
            check(i < count ? v.x == 1 && v.y == 0 && v.z == 0 && v.w == 1
                            : v.x == 0 && v.y == 0 && v.z == 0 && v.w == 0,
                  "TEXTUREVALUE data or unused tail differs");
        }
    };
    for (UINT width : {2u, 1u, 2u}) {
        ComPtr<IDirect3DTexture9> target;
        ComPtr<IDirect3DSurface9> surface;
        check(SUCCEEDED(device->CreateTexture(width, 1, 1, D3DUSAGE_RENDERTARGET,
              D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &target, nullptr)), "create target");
        check(SUCCEEDED(target->GetSurfaceLevel(0, &surface)) &&
              SUCCEEDED(device->ColorFill(surface.Get(), nullptr, red)), "fill target");
        read(target.Get(), width == 2 ? 2 : 0);
    }
    // Successful short reads update only the prefix of the vector array.
    ComPtr<IDirect3DTexture9> single;
    check(SUCCEEDED(device->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                         &single, nullptr)), "create managed texture");
    D3DLOCKED_RECT lock{};
    check(SUCCEEDED(single->LockRect(0, &lock, nullptr, 0)), "lock single pixel");
    *static_cast<DWORD*>(lock.pBits) = red;
    single->UnlockRect(0);
    read(single.Get(), 2);
    read(nullptr, 0);
}

void checkPlayback(mme::ModelData* model, mme::MaterialBinding* binding)
{
    // At 30 fps the GIF advances at 4x and the APNG at 5x. The readback
    // still sees the APNG that was bound for the preceding draw.
    auto* effect = binding->effect;
    mme::g_effectTime.timeline = 0;
    mme::MmeBindPassParameters(model, binding, {});
    for (int i = 0; i < 5; ++i) {
        float time = i / 30.f;
        mme::g_effectTime.timeline = 5 * time;
        check(SUCCEEDED(effect->SetFloat("Seek", 2 + 2 * time)), "advance seek");
        mme::MmeUpdateControlObjects(model, binding, nullptr);
        mme::MmeBindPassParameters(model, binding, {});

        D3DXVECTOR4 previous[2];
        check(SUCCEEDED(effect->GetVectorArray("Previous", previous, 2)) &&
              previous[0].x == (i < 3 ? 1.f : 0.f), "wrong APNG frame in TEXTUREVALUE");
        DWORD gif = i < 2 ? red : green;
        checkPixels(bound(effect, "Gif").Get(), gif, gif);
        constexpr DWORD left[] = {red, red, blue, blue, 0};
        constexpr DWORD right[] = {red, green, red, red, green};
        checkPixels(bound(effect, "Png").Get(), left[i], right[i]);
    }
}

struct Files {
    fs::path directory = fs::temp_directory_path() /
        ("mme_animation_" + std::to_string(GetCurrentProcessId()));
    Files() {
        fs::create_directories(directory);
        for (auto name : {"timed.gif", "tiles.png", "streamed.png"})
            fs::copy_file(fs::path(MDS_TEST_SOURCE_DIR) / "tests/fixtures/mme" / name,
                          directory / name, fs::copy_options::overwrite_existing);
    }
    ~Files() {
        std::error_code error;
        for (auto name : {"timed.gif", "tiles.png", "streamed.png", "model.fx"})
            fs::remove(directory / name, error);
        fs::remove(directory, error);
    }
};

void run(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS& pp)
{
    Files files;
    Runtime runtime(device);
    mme::g_ownerManager = new mme::EffectOwnerManager();
    checkAnimation(device, files.directory / "tiles.png", D3DPOOL_MANAGED);
    checkAnimation(device, files.directory / "streamed.png", D3DPOOL_DEFAULT);

    auto writeEffect = [&](int speed) {
        std::ofstream out(files.directory / "model.fx");
        out << "float Seek;\n"
            << "texture Gif : ANIMATEDTEXTURE < string ResourceName=\"timed.gif\";"
            << " string SeekVariable=\"Seek\"; float Offset=2; float Speed=" << speed << "; >;\n"
            << "texture Png : ANIMATEDTEXTURE < string ResourceName=\"tiles.png\"; >;\n"
            << "float4 Previous[2] : TEXTUREVALUE < string TextureName=\"Png\"; >;\n"
            << "texture Input;\n"
            << "float4 Values[3] : TEXTUREVALUE < string TextureName=\"Input\"; >;\n"
            << "technique T < string MMDPass=\"object\"; > { pass P {} }\n";
    };
    writeEffect(2);
    const auto file = (files.directory / "model.pmx").string();
    for (int id : {1, 2})
        mme::MmeRegisterModelData(id, file.c_str(), 0, 1, nullptr);
    auto* first = mme::g_context->modelRegistry.at(1);
    auto* second = mme::g_context->modelRegistry.at(2);
    mme::MmeSortPlanObjects(mme::g_context, {{1, first}, {2, second}});
    auto current = [](mme::ModelData* model) {
        auto* binding = mme::MmeActiveModelBinding(model);
        check(binding && binding->sas && binding->sas->animations.size() == 2 &&
              binding->sas->textureValues.size() == 2, "animation effect registration");
        return binding;
    };
    checkPlayback(first, current(first));
    auto draw = [&](mme::ModelData* model, float seek, DWORD color) {
        auto* binding = current(model);
        auto* effect = binding->effect;
        check(SUCCEEDED(effect->SetFloat("Seek", seek)), "set seek");
        mme::g_effectTime.timeline = .29f;
        mme::MmeBindPassParameters(model, binding, {});
        checkPixels(bound(effect, "Gif").Get(), color, color);
        checkPixels(bound(effect, "Png").Get(), blue, red);
    };
    draw(first, 2.125f, green);
    draw(second, 2.0f, red);
    {
        auto gif = bound(current(first)->effect, "Gif");
        D3DVIEWPORT9 viewport{0, 0, 32, 32, 0, 1};
        check(SUCCEEDED(device->SetViewport(&viewport)), "resize viewport");
        mme::SasRefreshViewport(current(first)->sas, device);
        check(current(first)->sas->animations.front().animation->texture() == gif.Get(),
              "viewport resize replaced the animation upload texture");
    }
    checkPixels(bound(current(first)->effect, "Gif").Get(), green, green);
    checkReadback(device, first, current(first));
    for (int cycle = 0; cycle < 2; ++cycle) {
        OnLostDevice(device);
        for (auto* model : {first, second}) {
            auto* binding = current(model);
            check(!bound(binding->effect, "Gif") && !bound(binding->effect, "Png") &&
                  !binding->sas->animations.front().animation->texture(), "lost-device unbinding");
        }
        check(SUCCEEDED(device->Reset(&pp)), "IDirect3DDevice9::Reset");
        OnResetDevice(device);
        check(current(first)->sas->animations.front().animation->texture() != nullptr,
              "no upload texture after reset");
        draw(first, 2.125f, green);
        draw(second, 2.0f, red);
        checkReadback(device, first, current(first));
    }
    std::weak_ptr<mme::LoadedEffect> previous = current(first)->instance;
    writeEffect(1);
    mme::MmeUiReloadAllEffects();
    check(previous.expired(), "reload retained the old animation owner");
    draw(first, 2.125f, red);
    draw(second, 2.25f, green);
    for (int id : {1, 2})
        mme::MmeUnregisterModelData(id);
    const auto invalid = files.directory / "model.fx";
    std::ofstream(invalid) << "texture Bad : ANIMATEDTEXTURE < string ResourceName=\"timed.gif\";"
                          << " string SeekVariable=\"Missing\"; >;\n"
                          << "technique T { pass P {} }\n";
    auto rejected = mme::MmeEngineLoadEffectFile(device, invalid.string());
    check(rejected && !rejected->effect && !rejected->sas &&
          rejected->errorText.find("Missing") != std::string::npos, "bad seek parameter accepted");
    check(fs::remove(files.directory / "timed.gif"), "GIF file still in use after unloading");
    check(fs::remove(files.directory / "tiles.png"), "PNG file still in use after unloading");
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
        check(device.Detach()->Release() == 0, "device retained after animation teardown");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
