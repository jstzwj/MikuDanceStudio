#include "mmhack_state.h"
#include "mme_host_api.h"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../src/render/texture_sample.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace {

void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void CheckMaterialReader() {
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() / ("mmh-materials-" + std::to_string(GetCurrentProcessId()) + ".pmx");
    auto write = [&](const std::string& data) {
        std::ofstream stream(file, std::ios::binary);
        stream << data;
        Check(stream.good(), "write PMX material fixture");
    };
    std::string bytes = "PMX ";
    const auto number = [&](auto value) { bytes.append(reinterpret_cast<const char*>(&value), sizeof value); };
    const auto text = [&](const std::string& value) {
        number(static_cast<int>(value.size()));
        bytes += value;
    };
    number(2.0f);
    bytes.append("\x08\x01\x00\x01\x01\x01\x01\x01\x01", 9);
    bytes.append(6 * 4, '\0'); // names, comments, vertices and indices
    const auto prefix = bytes;
    number(1);
    text("textures\\toon.bmp");
    number(3);
    auto material = [&](BYTE shared, BYTE index) {
        text("\xe9\xa1\x94");
        text("face");
        bytes.append(65 + 3, '\0');
        bytes.push_back(shared);
        bytes.push_back(index);
        text("");
        number(0);
    };
    material(0, 0);
    material(1, 9);
    material(0, 255);
    write(bytes);
    const auto rows = MmhReadMaterials(file.c_str());
    Check(rows.size() == 3 && rows[0].japaneseName == L"\u9854" && rows[0].englishName == L"face" &&
          rows[0].toonPath == (file.parent_path() / "textures/toon.bmp").generic_wstring() &&
          rows[1].toonPath == L"toon10.bmp" && rows[2].toonPath.empty(),
          "decode localized names and distinguish custom, shared and absent toon textures");
    bytes.pop_back();
    write(bytes);
    Check(MmhReadMaterials(file.c_str()).size() == 2, "a truncated material retains completed rows");
    bytes = prefix;
    number(INT_MAX);
    write(bytes);
    Check(MmhReadMaterials(file.c_str()).empty(), "reject impossible counts before allocating a table");
    Check(fs::remove(file), "release the model handle on a failed read");
}

// The registry can be exercised without creating a graphics device. The last
// two rows differ so the readback check also covers source height and pitch.
struct Texture final : IDirect3DTexture9 {
    ULONG references = 1;
    DWORD pixels[6] = {0, 0, 0xff112233, 0, 0xff445566, 0};
    bool locked = false;

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* output, const RECT* rect,
                                       DWORD flags) override {
        Check(!level && !rect && !locked && flags == D3DLOCK_READONLY, "read-only sample");
        *output = {8, pixels};
        locked = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override {
        Check(!level && locked, "balanced sample lock");
        locked = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void*, DWORD, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_NOTIMPL; }
    DWORD STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
    DWORD STDMETHODCALLTYPE GetPriority() override { return 0; }
    void STDMETHODCALLTYPE PreLoad() override {}
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_TEXTURE; }
    DWORD STDMETHODCALLTYPE SetLOD(DWORD) override { return 0; }
    DWORD STDMETHODCALLTYPE GetLOD() override { return 0; }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return 1; }
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE) override { return E_NOTIMPL; }
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return D3DTEXF_NONE; }
    void STDMETHODCALLTYPE GenerateMipSubLevels() override {}
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT, D3DSURFACE_DESC* desc) override {
        desc->Width = 2;
        desc->Height = 3;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT, IDirect3DSurface9**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT*) override { return E_NOTIMPL; }
};

} // namespace

void TestTextureRegistry() {
    using namespace mikudancestudio;
    CheckMaterialReader();
    auto app = std::make_unique<MMDApp>();
    auto model = std::make_unique<mdl::ModelRecord>();
    Texture original, replacement, fallback, empty, geometry;
    g_Block = app.get();
    app->ModelSlot(0) = model.get();
    const auto id = reinterpret_cast<uintptr_t>(model.get());
    auto& slots = app->state.toonTextures;
    struct Cleanup {
        ~Cleanup() {
            MmeHostDestroyDevice(nullptr);
            g_Block = nullptr;
        }
    } cleanup;

    BYTE sample[3]{};
    float color[3]{};
    Check(ReadTextureSample(original, 2, sample) && !original.locked, "read bottom source row");
    Check(!ReadTextureSample(original, 0, sample) && !ReadTextureSample(original, 4, sample),
          "reject invalid source heights before locking");
    SetToonColor(color, sample);
    Check(color[0] == 17 / 256.0f && color[1] == 34 / 256.0f && color[2] == 51 / 256.0f,
          "host RGB conversion");

    const auto query = [&](const wchar_t* name) {
        if (g_mmh.objects.empty()) {
            g_mmh.objects.synchronize({{id, mme::HostObjectKind::Model, 0, &geometry}},
                [](auto) {}, [](auto& object, int) { object.materials.resize(1); },
                [](const auto&) { return 1; });
        }
        auto* object = g_mmh.objects.find(id);
        object->materials.front().toonPath = name;
        g_mmh.draw = {1, id, object->kind, 0};
        return GetToonTexture();
    };
    MmeHostRecordTextureFile(L"DATA\\toon01.bmp", nullptr, slots);
    MmeHostRecordTextureFile(L"data/toon10.bmp", nullptr, slots);
    slots[0] = &empty;
    slots[10] = &fallback;
    Check(query(L"missing") == &empty && query(L"") == &empty, "empty-key fallback");
    Check(query(L"toon01.bmp") == &fallback, "known unresolved name uses toon10");
    Check(query(L"data/toon01.bmp") == &empty, "shared alias has no full-path entry");
    slots[1] = &original;
    Check(query(L"toon01.bmp") == &original, "retry an unresolved shared slot");
    slots[1] = &replacement;
    MmeHostRecordTextureFile(L"data\\toon01.bmp", &replacement, slots);
    Check(query(L"toon01.bmp") == &original, "first resolved shared texture wins");

    MmeHostRecordTextureFile(L"data\\toon02.bmp", nullptr, slots);
    slots[2] = &original;
    Check(original.references == 2, "no reference taken until first lookup");
    slots[2] = &replacement;
    MmeHostRecordTextureFile(L"data\\toon02.bmp", &replacement, slots);
    Check(query(L"toon02.bmp") == &replacement, "deferred lookup observes restored slot");
    MmeHostRecordTextureFile(L"data\\toon03.bmp", &original, slots);
    slots[3] = &replacement;
    Check(query(L"toon03.bmp") == &original, "successful file claims name before lookup");

    MmeHostRecordTextureFile(L"textures\\skin.bmp", &original, nullptr);
    MmeHostRecordTextureFile(L"textures/skin.bmp", &replacement, nullptr);
    Check(query(L"textures/skin.bmp") == &original && query(L"textures\\skin.bmp") == &empty,
          "normalize only the registered path");
    MmeHostRecordTextureFile(L"textures\\failed.bmp", nullptr, nullptr);
    MmeHostRecordTextureFile(L"textures\\failed.bmp", &replacement, nullptr);
    Check(query(L"textures/failed.bmp") == &fallback, "custom failures have no deferred slot");
    for (const auto* name : {L"toon00.bmp", L"toon11.bmp", L"Toon02.bmp", L"toon02.BMP"}) {
        const auto full = std::wstring(L"data/") + name;
        MmeHostRecordTextureFile(full.c_str(), &replacement, slots);
        Check(query(name) == &empty && query(full.c_str()) == &replacement, "shared name bounds");
    }
    Check(original.references == 4, "one retained reference per resolved name");
    g_mmh.textures.base = &original;
    MmeHostNotifyPmmSaved(L"older.pmm");
    MmeHostNotifyPmmLoaded(L"older.pmm");
    MmeHostDestroyDevice(nullptr);
    Check(!SavedPMMFile() && !LoadedPMMFile(), "pending projects are scoped to a device session");
    Check(original.references == 1 && replacement.references == 1 && fallback.references == 1 &&
              empty.references == 1 && geometry.references == 1 && g_mmh.texCache.empty() &&
              g_mmh.objects.empty() && !GetTexture() && !GetToonTexture(),
          "device teardown releases all cached references");
    MmeHostRecordTextureFile(L"data\\toon01.bmp", &replacement, slots);
    Check(query(L"toon01.bmp") == &replacement, "new device can claim the same name");
}
