#include "scene_memory_device.hpp"
#include "../src/model/model_file.hpp"

#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/path_workspace.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <Windows.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string caption;
std::string message;
int messageCount = 0;

class FailedIndexBuffer final : public IDirect3DIndexBuffer9 {
public:
    explicit FailedIndexBuffer(HRESULT result) : result(result) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references;
        if (remaining == 0)
            delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9**) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void*, DWORD, DWORD) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_NOTIMPL; }
    DWORD STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
    DWORD STDMETHODCALLTYPE GetPriority() override { return 0; }
    void STDMETHODCALLTYPE PreLoad() override {}
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_INDEXBUFFER; }
    HRESULT STDMETHODCALLTYPE Lock(UINT, UINT, void** output, DWORD) override {
        *output = bytes;
        return result;
    }
    HRESULT STDMETHODCALLTYPE Unlock() override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC*) override { return E_FAIL; }

private:
    HRESULT result;
    unsigned char bytes[4]{};
    ULONG references = 1;
};

class PmxDeviceFixture final : public SnapshotDeviceFixture {
public:
    explicit PmxDeviceFixture(IDirect3DDevice9* device) : SnapshotDeviceFixture(device) {}

    bool failIndexLock = false;
    HRESULT indexLockResult = E_OUTOFMEMORY;
    unsigned nonzeroVertexCreate = 0;
    bool nonzeroIndexCreate = false;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                 IDirect3DVertexBuffer9** output,
                                                 HANDLE* shared) override {
        const HRESULT result =
            SnapshotDeviceFixture::CreateVertexBuffer(length, usage, fvf, pool, output, shared);
        return result == S_OK && vertexCreates == nonzeroVertexCreate ? S_FALSE : result;
    }
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, IDirect3DIndexBuffer9** output,
                                                HANDLE* shared) override {
        if (!failIndexLock) {
            const HRESULT result = SnapshotDeviceFixture::CreateIndexBuffer(length, usage, format,
                                                                            pool, output, shared);
            return result == S_OK && nonzeroIndexCreate ? S_FALSE : result;
        }
        ++indexCreates;
        *output = new FailedIndexBuffer(indexLockResult);
        return S_OK;
    }
};

mikudancestudio::MMDApp* loadingApp = nullptr;
bool sawOccupiedSlot = false;

LRESULT CALLBACK CloseErrorBox(int code, WPARAM window, LPARAM data) {
    if (code == HCBT_ACTIVATE) {
        HWND dialog = reinterpret_cast<HWND>(window);
        char className[32]{};
        GetClassNameA(dialog, className, sizeof(className));
        if (std::strcmp(className, "#32770") == 0) {
            if (loadingApp != nullptr) {
                const auto* model = loadingApp->ModelSlot(mikudancestudio::kModelSlotCount - 1);
                sawOccupiedSlot = model != nullptr && model->englishUI == 1;
            }
            char buffer[256]{};
            GetWindowTextA(dialog, buffer, sizeof(buffer));
            caption = buffer;
            HWND label = FindWindowExA(dialog, nullptr, "Static", nullptr);
            if (label != nullptr) {
                GetWindowTextA(label, buffer, sizeof(buffer));
                message = buffer;
            }
            ++messageCount;
            SendMessageA(dialog, WM_COMMAND, IDOK, 0);
        }
    }
    return CallNextHookEx(nullptr, code, window, data);
}

void Check(bool condition, const char* text) {
    if (!condition)
        throw std::runtime_error(text);
}

template <typename Type> void Append(std::vector<unsigned char>& bytes, const Type& value) {
    const auto* source = reinterpret_cast<const unsigned char*>(&value);
    bytes.insert(bytes.end(), source, source + sizeof(value));
}

std::vector<unsigned char> PmxPrefix(std::uint8_t indexWidth) {
    std::vector<unsigned char> bytes;
    Append(bytes, std::uint8_t{0});
    Append(bytes, 2.0f);
    Append(bytes, std::uint8_t{8});
    const std::uint8_t header[8] = {0, 0, indexWidth, 1, 1, 1, 1, 1};
    bytes.insert(bytes.end(), header, header + sizeof(header));
    for (int index = 0; index < 4; ++index)
        Append(bytes, std::uint32_t{0});
    Append(bytes, std::int32_t{1});
    const unsigned char vertex[32]{};
    bytes.insert(bytes.end(), vertex, vertex + sizeof(vertex));
    Append(bytes, std::uint8_t{0});
    Append(bytes, std::uint8_t{0});
    Append(bytes, 1.0f);
    Append(bytes, std::int32_t{1});
    if (indexWidth == 1)
        Append(bytes, std::uint8_t{0});
    else if (indexWidth == 4)
        Append(bytes, std::uint32_t{0});
    else
        Append(bytes, std::uint16_t{0});
    return bytes;
}

void CheckReader() {
    using namespace mikudancestudio::model_load;
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, directory) && GetTempFileNameW(directory, L"mdl", 0, path),
          "reader fixture");
    int handle = -1;
    Check(!_wsopen_s(&handle, path, _O_BINARY | _O_RDWR | _O_TEMPORARY, _SH_DENYNO, 0),
          "open reader fixture");
    const unsigned char bytes[] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 42};
    Check(_write(handle, bytes, sizeof bytes) == sizeof bytes && _lseek(handle, 0, SEEK_SET) == 0,
          "write index data");
    {
        ModelFile file(handle);
        Check(file.ReadIndex(1) == -1 && file.ReadIndex(2) == -1 && file.ReadIndex(4) == -1,
              "signed PMX indices");
        Check(file.ReadVertexIndex(1) == 255 && file.ReadVertexIndex(2) == 65535,
              "unsigned PMX vertex indices");
        unsigned value = 0;
        bool truncated = false;
        try {
            file.ReadOptional(value);
        } catch (const InvalidModel&) {
            truncated = true;
        }
        Check(truncated && file.Read<std::uint8_t>() == 42, "partial optional field is invalid");
        Check(!file.ReadOptional(value) && file.AtEnd(), "optional section absent at EOF");
    }
    Check(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "reader closes its handle");
}

void CheckTruncatedPrefix() {
    using namespace mikudancestudio;
    const auto bytes = PmxPrefix(2);
    auto renderer = std::make_unique<D3DRenderer>();
    PathResolutionWorkspace paths{};
    for (unsigned size : {0u, 4u, 12u, 17u, 28u, 31u}) {
        wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, directory) && GetTempFileNameW(directory, L"pmx", 0, path),
              "prefix fixture");
        int handle = -1;
        Check(!_wsopen_s(&handle, path, _O_BINARY | _O_RDWR | _O_TEMPORARY, _SH_DENYNO, 0),
              "open truncated PMX");
        Check(_write(handle, bytes.data(), size) == static_cast<int>(size) &&
                  _lseek(handle, 0, SEEK_SET) == 0,
              "write truncated PMX");
        auto model = std::make_unique<mdl::ModelRecord>();
        ModelInitDefaults(model.get());
        model->loadComplete = 0;
        Check(!LoadPMX(model.get(), renderer.get(), 0, 1, paths, handle) && !model->loadComplete,
              "truncated PMX header");
        Check(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "truncated PMX handle released");
        ModelDispose(model.get());
    }
}

void RunFailure(PmxDeviceFixture& device, const char* expectedCaption,
                unsigned expectedVertexCreates, unsigned expectedIndexCreates,
                std::uint8_t indexWidth = 2, HWND owner = nullptr) {
    wchar_t directory[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, directory) != 0, "temporary directory");
    Check(GetTempFileNameW(directory, L"pmx", 0, path) != 0, "temporary file");
    int handle = -1;
    Check(_wsopen_s(&handle, path, _O_BINARY | _O_CREAT | _O_TRUNC | _O_RDWR, _SH_DENYNO,
                    _S_IREAD | _S_IWRITE) == 0,
          "open PMX fixture");
    const auto bytes = PmxPrefix(indexWidth);
    Check(_write(handle, bytes.data(), static_cast<unsigned>(bytes.size())) ==
              static_cast<int>(bytes.size()),
          "write PMX fixture");
    _lseek(handle, 0, SEEK_SET);

    auto renderer = std::make_unique<mikudancestudio::D3DRenderer>();
    renderer->device = &device;
    auto storage = std::make_unique<mikudancestudio::mdl::ModelRecord>();
    mikudancestudio::ModelInitDefaults(storage.get());
    auto& model = *storage;
    model.englishUI = 1;
    model.hwnd = owner;
    mikudancestudio::PathResolutionWorkspace paths{};
    caption.clear();
    message.clear();
    messageCount = 0;
    HHOOK hook = SetWindowsHookExA(WH_CBT, CloseErrorBox, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "install dialog hook");
    const bool loaded =
        mikudancestudio::LoadPMX(storage.get(), renderer.get(), 0, 1, paths, handle);
    UnhookWindowsHookEx(hook);
    Check(DeleteFileW(path) != FALSE, "failed PMX load closes its input file");
    Check(!loaded, "failure injection must reject PMX");
    Check(messageCount == 1, "expected one PMX error dialog");
    Check(caption == expectedCaption, "wrong PMX error caption");
    Check(message == "The performance of the graphics card doesn't suffice.",
          "wrong PMX error message");
    Check(device.vertexCreates == expectedVertexCreates &&
              device.indexCreates == expectedIndexCreates,
          "wrong D3D call sequence");
    if (device.nonzeroVertexCreate != 0)
        Check((device.nonzeroVertexCreate == 1 ? model.vertexBuffer : model.vertexBuffer2) !=
                  nullptr,
              "nonzero vertex creation retains the API output in the model as native does");
    if (device.nonzeroIndexCreate)
        Check(model.indexBuffer != nullptr,
              "nonzero index creation retains the API output in the model as native does");

    // Exercise the production failed-load cleanup, including the buffers
    // successfully created before the injected Create/Lock failure.
    mikudancestudio::ModelDispose(storage.get());
    Check(model.vertexBuffer == nullptr && model.vertexBuffer2 == nullptr &&
              model.indexBuffer == nullptr && model.pmxVertices == nullptr &&
              model.indices == nullptr,
          "failed-load cleanup releases all partially created D3D/vertex/index storage");
    for (auto* text : model.pmxTextBuffers)
        Check(text == nullptr, "failed-load cleanup clears every PMX text buffer");
}

void RunModelSlotFailure() {
    using namespace mikudancestudio;
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{}, previousDirectory[MAX_PATH]{};
    Check(GetCurrentDirectoryW(MAX_PATH, previousDirectory) != 0, "save working directory");
    Check(GetTempPathW(MAX_PATH, directory) != 0 &&
              GetTempFileNameW(directory, L"pmx", 0, path) != 0,
          "temporary model file");
    FILE* file = nullptr;
    Check(_wfopen_s(&file, path, L"wb") == 0 && file != nullptr, "open slot failure fixture");
    const auto bytes = PmxPrefix(2);
    Check(std::fwrite("PMX", 1, 3, file) == 3 &&
              std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size(),
          "write PMD-to-PMX dispatch fixture");
    std::fclose(file);

    PmxDeviceFixture device(nullptr);
    device.vertexResults.push_back(E_OUTOFMEMORY);
    auto renderer = std::make_unique<D3DRenderer>();
    renderer->device = &device;
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    app->Renderer() = renderer.get();
    app->EnglishUI() = 1;
    auto existing = std::make_unique<mdl::ModelRecord>();
    // Occupied slots are borrowed sentinels; only the final slot is free.
    for (int slot = 0; slot < kModelSlotCount - 1; ++slot)
        app->ModelSlot(slot) = existing.get();
    app->SetSelectedModelSlot(0);
    loadingApp = app.get();
    sawOccupiedSlot = false;
    HHOOK hook = SetWindowsHookExA(WH_CBT, CloseErrorBox, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "install slot failure dialog hook");
    LoadModelFile(app.get(), path);
    UnhookWindowsHookEx(hook);
    loadingApp = nullptr;
    SetCurrentDirectoryW(previousDirectory);
    DeleteFileW(path);

    Check(sawOccupiedSlot, "the final slot owns the initialized model while the loader runs");
    Check(device.vertexCreates == 1 && app->ModelSlot(kModelSlotCount - 1) == nullptr,
          "PMD-to-PMX failure disposes the partial model and clears the final slot");
    for (int slot = 0; slot < kModelSlotCount - 1; ++slot)
        Check(app->ModelSlot(slot) == existing.get(), "failed load preserves occupied slots");
    Check(app->SelectedModel() == existing.get() && app->SceneModified() == 0,
          "failed load preserves selection and scene modification state");
    app->ClearModelSlots();
}

}

int main() {
    try {
        CheckReader();
        CheckTruncatedPrefix();
        PmxDeviceFixture vertexFailure(nullptr);
        vertexFailure.vertexResults.push_back(E_OUTOFMEMORY);
        RunFailure(vertexFailure, "open file", 1, 0);
        RunModelSlotFailure();

        // These cases validate API failures and cleanup, not GPU rendering.
        SceneMemoryDevice memory;
        PmxDeviceFixture indexFailure(&memory);
        indexFailure.indexResults.push_back(E_OUTOFMEMORY);
        RunFailure(indexFailure, "CreateIndexBuffer", 2, 1);
        PmxDeviceFixture edgeFailure(&memory);
        edgeFailure.vertexResults.push_back(S_OK);
        edgeFailure.vertexResults.push_back(E_OUTOFMEMORY);
        RunFailure(edgeFailure, "open file", 2, 0);
        PmxDeviceFixture lockFailure(&memory);
        lockFailure.failIndexLock = true;
        RunFailure(lockFailure, "pIndBuf->Lock", 2, 1);
        PmxDeviceFixture wideLockFailure(&memory);
        wideLockFailure.failIndexLock = true;
        RunFailure(wideLockFailure, "pIndBuf->Lock", 2, 1, 4);
        for (unsigned create : {1u, 2u}) {
            PmxDeviceFixture positiveVertex(&memory);
            positiveVertex.nonzeroVertexCreate = create;
            RunFailure(positiveVertex, "open file", create, 0);
        }
        PmxDeviceFixture positiveIndex(&memory);
        positiveIndex.nonzeroIndexCreate = true;
        RunFailure(positiveIndex, "CreateIndexBuffer", 2, 1);
        for (std::uint8_t width : {1, 2, 4}) {
            PmxDeviceFixture positiveLock(&memory);
            positiveLock.failIndexLock = true;
            positiveLock.indexLockResult = S_FALSE;
            RunFailure(positiveLock, "pIndBuf->Lock", 2, 1, width);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
