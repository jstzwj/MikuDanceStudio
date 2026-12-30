#pragma once

#include "mme_recording_device.hpp"
#include "mme_native_oracle.hpp"
#include <unordered_map>

// Observe texture lifetimes without holding a reference to the texture. Unlike
// the fixed-scene fixture, this device never initializes the target itself.
class RecordingTargetDevice final : public SnapshotDeviceFixture, public MmeOracleObserver {
    using Probe = MmeRecordingDevice::TargetReferences;
    template<class T> using Owned = MmeRecordingDevice::Owned<T>;
    static constexpr GUID serialTag = {0xc6966f99, 0x64e9, 0x4171,
        {0x80, 0x18, 0x57, 0x80, 0xd1, 0x21, 0xf1, 0x08}};
    static constexpr GUID lifetimeTag = {0x10b4755c, 0x86dc, 0x42bf,
        {0x98, 0xbb, 0x81, 0x74, 0x13, 0x67, 0xf2, 0x72}};
    HWND const& recordingWindow;
    std::ofstream output;
    std::ofstream targetLog;
    std::ofstream hostLog;
    std::ofstream objectLog;
    std::ofstream writerLog;
    std::unordered_map<std::uintptr_t, unsigned> shaders;
    unsigned shaderSerial = 0;
    unsigned bufferPasses = 0;
    std::unordered_map<std::uintptr_t, unsigned> textures, surfaces;
    std::filesystem::path pixels;
    MmeRecordingDevice reader;
    Owned<Probe> targets;
    unsigned serial = 0;
    unsigned frame = 0;
    bool recording = false;

    unsigned shaderId(IDirect3DPixelShader9* shader) const {
        const auto found = shaders.find(reinterpret_cast<std::uintptr_t>(shader));
        return found == shaders.end() ? 0 : found->second;
    }

    void capture(const char* operation, DWORD slot, IDirect3DSurface9* surface) {
        unsigned id = 0;
        DWORD size = sizeof id;
        if (FAILED(surface->GetPrivateData(serialTag, &id, &size)))
            return;
        const auto target = reader.ReadTarget(slot, surface);
        output << frame << ',' << operation << ',' << id << ',' << slot << ','
               << target.desc.Width << ',' << target.desc.Height << ',' << target.desc.Format
               << ',' << std::hex << target.hash << std::dec << ',' << targets.p->live() << '\n';
    }

public:
    RecordingTargetDevice(HWND const& window, const std::filesystem::path& path, bool savePixels, bool writers)
        : SnapshotDeviceFixture(nullptr), recordingWindow(window), output(path), reader(nullptr) {
        output.exceptions(std::ios::badbit | std::ios::failbit);
        targetLog.exceptions(std::ios::badbit | std::ios::failbit);
        auto log = path;
        targetLog.open(log.replace_extension(".jsonl"));
        if (savePixels) {
            hostLog.exceptions(std::ios::badbit | std::ios::failbit);
            hostLog.open(log.replace_extension(".host.jsonl"));
            log = path;
            objectLog.exceptions(std::ios::badbit | std::ios::failbit);
            objectLog.open(log.replace_extension(".objects.csv"));
            objectLog << "id,previous_texture,previous_surface\n";
            pixels = path.parent_path() / "pixels";
            std::filesystem::create_directory(pixels);
        }
        if (writers) {
            log = path;
            writerLog.exceptions(std::ios::badbit | std::ios::failbit);
            writerLog.open(log.replace_extension(".writers.csv"));
            writerLog << "frame,passes,id,start,count,shader,instance,before,after\n";
        }
        targets.p = new Probe;
        output << "frame,operation,id,slot,width,height,format,hash,live\n";
    }

    IDirect3DDevice9* attach(IDirect3DDevice9* device) override {
        real = device;
        reader.real = device;
        return this;
    }

    void beginFrame() override {
        ++frame;
        bufferPasses = 0;
        recording = recordingWindow != nullptr;
    }

    void checkpoint(const char* name) {
        output << frame << ',' << name << ",0,0,0,0,0,0," << targets.p->live() << '\n';
        output.flush();
    }

    void endFrame() override {
        checkpoint(recording ? "record" : "editor");
        recording = false;
        targetLog.flush();
        if (hostLog.is_open())
            hostLog.flush();
    }

    void deviceLost() override { checkpoint("lost"); }

    void finish() {
        checkpoint("unload");
        output.close();
        targetLog.close();
        if (hostLog.is_open())
            hostLog.close();
        if (objectLog.is_open())
            objectLog.close();
        if (writerLog.is_open())
            writerLog.close();
        if (!serial || !reader.readbacks)
            throw std::runtime_error("no render targets captured");
    }

    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* code, IDirect3DPixelShader9** shader) override {
        const auto result = real->CreatePixelShader(code, shader);
        if (SUCCEEDED(result) && writerLog.is_open())
            shaders[reinterpret_cast<std::uintptr_t>(*shader)] = ++shaderSerial;
        return result;
    }

    // Scene geometry can modify the history texture between two fullscreen passes.
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT min, UINT vertices,
                                                   UINT start, UINT count) override {
        const auto draw = [&] { return real->DrawIndexedPrimitive(type, base, min, vertices, start, count); };
        if (!recording || !writerLog.is_open())
            return draw();
        Owned<IDirect3DSurface9> target;
        unsigned id = 0;
        DWORD size = sizeof id;
        D3DSURFACE_DESC desc{};
        if (FAILED(real->GetRenderTarget(0, &target.p)) || !target.p ||
            FAILED(target.p->GetPrivateData(serialTag, &id, &size)) ||
            FAILED(target.p->GetDesc(&desc)) || desc.Format != D3DFMT_A16B16G16R16F)
            return draw();

        const auto before = reader.ReadTarget(0, target.p, pixels);
        const auto result = draw();
        if (FAILED(result))
            return result;
        const auto after = reader.ReadTarget(0, target.p, pixels);
        Owned<IDirect3DPixelShader9> shader;
        if (FAILED(real->GetPixelShader(&shader.p)))
            throw std::runtime_error("read geometry shader");
        writerLog << frame << ',' << bufferPasses << ',' << id << ',' << start << ',' << count
                  << ',' << std::hex << reader.ShaderHash(shader.p, pixels) << std::dec << ','
                  << shaderId(shader.p) << ',' << std::hex << before.hash << ',' << after.hash
                  << std::dec << '\n';
        return result;
    }

    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count,
                                               const void* data, UINT stride) override {
        const auto result = real->DrawPrimitiveUP(type, count, data, stride);
        if (FAILED(result) || !recording || type != D3DPT_TRIANGLEFAN || count != 2)
            return result;
        Owned<IDirect3DSurface9> destination;
        unsigned outputId = 0;
        DWORD length = sizeof outputId;
        if (FAILED(real->GetRenderTarget(0, &destination.p)) || !destination.p)
            return result;
        if (FAILED(destination.p->GetPrivateData(serialTag, &outputId, &length))) {
            if (pixels.empty())
                return result;
            // The host may use a multisampled back buffer. Save the final
            // shader and its inputs separately without resolving that surface.
            outputId = 0;
        }
        reader.capturePasses = true;
        auto& passLog = outputId ? targetLog : hostLog;
        reader.CapturePass(result, pixels, outputId != 0);
        Owned<IDirect3DPixelShader9> shader;
        real->GetPixelShader(&shader.p);
        if (outputId)
            ++bufferPasses;
        const auto used = reader.PixelSamplers(shader.p);
        DWORD fvf = 0;
        if (FAILED(real->GetFVF(&fvf)))
            throw std::runtime_error("read buffer pass vertex format");
        const auto quad = reader.Hash(data, 4 * stride);
        reader.SaveRows(pixels, quad, ".quad", data, 4 * stride);
        D3DVIEWPORT9 viewport{};
        if (FAILED(real->GetViewport(&viewport)))
            throw std::runtime_error("read buffer pass viewport");
        if (writerLog.is_open() && outputId)
            writerLog << frame << ',' << bufferPasses - 1 << ',' << outputId << ",,,"
                      << std::hex << reader.ShaderHash(shader.p) << std::dec << ','
                      << shaderId(shader.p) << ",,\n";
        passLog << "{\"frame\":" << frame << ",\"id\":" << outputId
                << ",\"fvf\":" << fvf
                << ",\"viewport\":[" << viewport.X << ',' << viewport.Y << ','
                << viewport.Width << ',' << viewport.Height << ',' << viewport.MinZ
                << ',' << viewport.MaxZ << "],\"quad\":\"" << std::hex
                << quad << std::dec << "\",\"inputs\":[";
        bool first = true;
        for (DWORD slot = 0; slot < 16; ++slot) {
            if (!used[slot])
                continue;
            Owned<IDirect3DBaseTexture9> texture;
            if (FAILED(real->GetTexture(slot, &texture.p)))
                throw std::runtime_error("query buffer pass sampler");
            if (!texture.p || texture.p->GetType() != D3DRTYPE_TEXTURE)
                continue;
            Owned<IDirect3DSurface9> surface;
            if (FAILED(static_cast<IDirect3DTexture9*>(texture.p)->GetSurfaceLevel(0, &surface.p)))
                throw std::runtime_error("get sampled texture surface");
            unsigned id = 0;
            DWORD size = sizeof id;
            if (FAILED(surface.p->GetPrivateData(serialTag, &id, &size)))
                continue;
            if (!first)
                passLog << ',';
            first = false;
            const auto input = reader.ReadTarget(slot, surface.p, pixels);
            passLog << '[' << slot << ',' << id << ",\"" << std::hex << input.hash << std::dec << '"';
            for (int i = D3DSAMP_ADDRESSU; i <= D3DSAMP_DMAPOFFSET; ++i) {
                DWORD value = 0;
                if (FAILED(real->GetSamplerState(slot, static_cast<D3DSAMPLERSTATETYPE>(i), &value)))
                    throw std::runtime_error("read buffer pass sampler");
                passLog << ',' << value;
            }
            passLog << ']';
        }
        passLog << "],\"pass\":" << reader.passes.back() << "}\n";
        reader.passes.clear();
        reader.passTargets.clear();
        return result;
    }

    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage,
                                          D3DFORMAT format, D3DPOOL pool,
                                          IDirect3DTexture9** texture, HANDLE* shared) override {
        const auto result = real->CreateTexture(width, height, levels, usage, format, pool, texture, shared);
        if (FAILED(result) || !(usage & D3DUSAGE_RENDERTARGET))
            return result;
        Owned<IDirect3DSurface9> surface;
        ++serial;
        if (FAILED((*texture)->GetSurfaceLevel(0, &surface.p)) ||
            FAILED(surface.p->SetPrivateData(serialTag, &serial, sizeof serial, 0)) ||
            FAILED((*texture)->SetPrivateData(lifetimeTag, targets.p, sizeof(IUnknown*), D3DSPD_IUNKNOWN)))
            throw std::runtime_error("tag recording render target");
        capture("create", 0, surface.p);
        if (objectLog.is_open()) {
            // These are CPU interface addresses, independent of GPU allocation.
            // Only log the previous serial, never a pointer or a strong reference.
            auto& textureId = textures[reinterpret_cast<std::uintptr_t>(*texture)];
            auto& surfaceId = surfaces[reinterpret_cast<std::uintptr_t>(surface.p)];
            objectLog << serial << ',' << textureId << ',' << surfaceId << '\n';
            textureId = surfaceId = serial;
        }
        return result;
    }

    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD slot, IDirect3DSurface9* surface) override {
        Owned<IDirect3DSurface9> previous;
        if (recording && SUCCEEDED(real->GetRenderTarget(slot, &previous.p)) &&
            previous.p && previous.p != surface)
            capture("leave", slot, previous.p);
        return real->SetRenderTarget(slot, surface);
    }
};
