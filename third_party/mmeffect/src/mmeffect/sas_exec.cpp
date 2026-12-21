#include "sas_exec.h"

#include "effect_engine.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"

#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <unordered_map>

namespace mme {

static SasHostCallbacks g_host;

void SasSetHostCallbacks(const SasHostCallbacks& callbacks) {
    g_host = callbacks;
}

// Resources own the surfaces. Scripts can refer to another effect's depth target.
static std::unordered_map<IDirect3DBaseTexture9*, IDirect3DSurface9*> g_depthSurfaceRegistry;

void SasRegisterDepthSurface(IDirect3DBaseTexture9* texture, IDirect3DSurface9* surface) {
    if (texture)
        g_depthSurfaceRegistry[texture] = surface;
}

void SasUnregisterDepthSurface(IDirect3DBaseTexture9* texture) {
    g_depthSurfaceRegistry.erase(texture);
}

bool SasFindDepthSurface(IDirect3DBaseTexture9* texture, IDirect3DSurface9** surface) {
    const auto it = g_depthSurfaceRegistry.find(texture);
    *surface = it == g_depthSurfaceRegistry.end() ? nullptr : it->second;
    return it != g_depthSurfaceRegistry.end();
}

void SasLogLine(SasEffect* sas, const char* line) {
    if (sas != nullptr && line != nullptr) {
        sas->log += line;
    }
}

void SasLogFormat(SasEffect* sas, const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
    va_end(args);
    SasLogLine(sas, buf);
}

SasRunState::SasRunState(IDirect3DDevice9* device)
    : saved(device), currentViewport(saved.viewport) {
    if (device && g_host.GetClearColor)
        clearColor = g_host.GetClearColor(g_host.ctx);
}

void SasRunState::restore(IDirect3DDevice9* device) {
    saved.restore(device, redirectedMask);
    currentViewport = saved.viewport;
    redirectedMask = 0;
    suspended = false;
}

namespace {

using Microsoft::WRL::ComPtr;

UINT ColorSlot(SasOp op) {
    return static_cast<UINT>(op) - static_cast<UINT>(SasOp::RenderColorTarget0);
}

HRESULT ColorSurface(IDirect3DBaseTexture9* texture, int face,
                     IDirect3DSurface9** surface) {
    if (face >= 0) {
        ComPtr<IDirect3DCubeTexture9> cube;
        if (texture->GetType() != D3DRTYPE_CUBETEXTURE ||
            texture->QueryInterface(IID_PPV_ARGS(cube.GetAddressOf())) != S_OK || !cube)
            return S_FALSE;
        return cube->GetCubeMapSurface(static_cast<D3DCUBEMAP_FACES>(face), 0, surface);
    }

    ComPtr<IDirect3DTexture9> image;
    if (texture->GetType() != D3DRTYPE_TEXTURE ||
        texture->QueryInterface(IID_PPV_ARGS(image.GetAddressOf())) != S_OK || !image)
        return S_FALSE;
    return image->GetSurfaceLevel(0, surface);
}

HRESULT BindScriptTarget(ID3DXEffect* effect, const SasInstruction& cmd,
                         IDirect3DDevice9* device, SasRunState& state) {
    const bool depth = cmd.op == SasOp::RenderDepthStencilTarget;
    const UINT slot = depth ? 0 : ColorSlot(cmd.op);
    const unsigned bit = depth ? MmeTargetSet::depthBit : MmeTargetSet::colorBit(slot);
    ComPtr<IDirect3DBaseTexture9> texture;
    ComPtr<IDirect3DSurface9> surface;
    if (!cmd.handle) {
        surface = depth ? state.saved.depth : state.saved.targets[slot];
    } else {
        const HRESULT hr = effect->GetTexture(cmd.handle, &texture);
        if (hr != S_OK)
            return hr;
        if (!texture) {
            if (!depth && slot == 0)
                surface = MmeEngineFallbackTarget();
        } else if (depth) {
            IDirect3DSurface9* registered = nullptr;
            if (!SasFindDepthSurface(texture.Get(), &registered))
                return S_FALSE;
            surface = registered;
        } else {
            const HRESULT result = ColorSurface(texture.Get(), cmd.cubeFace, &surface);
            if (result != S_OK)
                return result;
        }
    }
    // Only the primary color slot requires a surface.
    if (!depth && slot == 0 && !surface)
        return S_FALSE;
    const HRESULT hr = depth ? device->SetDepthStencilSurface(surface.Get())
                             : device->SetRenderTarget(slot, surface.Get());
    if (hr != S_OK)
        return hr;

    if (cmd.handle)
        state.redirectedMask |= bit;
    else
        state.redirectedMask &= ~bit;
    if (!depth && slot == 0) {
        if (!cmd.handle) {
            state.currentViewport = state.saved.viewport;
        } else {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(surface->GetDesc(&desc))) {
                state.currentViewport.X = state.currentViewport.Y = 0;
                state.currentViewport.Width = desc.Width;
                state.currentViewport.Height = desc.Height;
            }
        }
    }
    device->SetViewport(&state.currentViewport);
    return S_OK;
}

D3DCOLOR ReadClearColor(ID3DXEffect* effect, D3DXHANDLE handle) {
    float rgba[] = {1, 1, 1, 1};
    effect->GetFloatArray(handle, rgba, 4);
    const auto channel = [](float value) -> DWORD {
        if (!(value > 0)) return 0;
        if (value >= 1) return 255;
        return static_cast<DWORD>(value * 255.0f);
    };
    return D3DCOLOR_ARGB(channel(rgba[3]), channel(rgba[0]), channel(rgba[1]), channel(rgba[2]));
}

unsigned SkipLoop(const SasScript& script, unsigned start) {
    unsigned depth = 1;
    while (++start < script.size()) {
        const auto op = script[start].op;
        if (op == SasOp::LoopByCount)
            ++depth;
        else if (op == SasOp::LoopEnd && --depth == 0)
            break;
    }
    return start;
}

struct ScriptRunner {
    SasEffect& sas;
    const SasTechnique& technique;
    IDirect3DDevice9* device;
    SasRunState& state;

    void reportError(const std::string& detail) const {
        const std::string message = sas.path + ":\n" + detail + "\n";
        sas.log += message;
        MmeLogScriptError(message.c_str());
    }

    static std::string errorCode(HRESULT hr) {
        char text[16];
        sprintf_s(text, " [%08lX]", static_cast<unsigned long>(hr));
        return text;
    }

    void reportTargetError(const SasInstruction& cmd, HRESULT hr) const {
        D3DXPARAMETER_DESC desc{};
        if (cmd.handle)
            sas.effect->GetParameterDesc(cmd.handle, &desc);

        std::string detail = "Error: invalid render target: ";
        if (cmd.op == SasOp::RenderDepthStencilTarget)
            detail += "RenderDepthStencilTarget=";
        else
            detail += "RenderColorTarget" + std::to_string(ColorSlot(cmd.op)) + "=";
        if (desc.Name)
            detail += desc.Name;
        if (hr != S_FALSE)
            detail += errorCode(hr);
        reportError(detail + "  (technique: " + technique.name + ")");
    }

    HRESULT apply(const SasInstruction& cmd) const {
        switch (cmd.op) {
            case SasOp::RenderColorTarget0:
            case SasOp::RenderColorTarget1:
            case SasOp::RenderColorTarget2:
            case SasOp::RenderColorTarget3:
            case SasOp::RenderDepthStencilTarget: {
                const HRESULT hr = BindScriptTarget(sas.effect, cmd, device, state);
                if (hr != S_OK)
                    reportTargetError(cmd, hr);
                return hr;
            }
            case SasOp::ClearSetColor:
                state.clearColor = ReadClearColor(sas.effect, cmd.handle);
                break;
            case SasOp::ClearSetDepth:
                sas.effect->GetFloatArray(cmd.handle, &state.clearDepth, 1);
                break;
            case SasOp::ClearColor:
                MmeStageSceneClearRuntime(D3DCLEAR_TARGET, state.clearColor, 1.0f);
                device->Clear(0, nullptr, D3DCLEAR_TARGET, state.clearColor, 1.0f, 0);
                break;
            case SasOp::ClearDepth: {
                constexpr DWORD flags = D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL;
                MmeStageSceneClearRuntime(flags, 0, state.clearDepth);
                device->Clear(0, nullptr, flags, 0, state.clearDepth, 0);
                break;
            }
            default:
                break;
        }
        return S_OK;
    }

    HRESULT draw(const SasPass& pass, SasDraw kind) const {
        sas.effect->SetTechnique(technique.handle);
        if (!g_host.RunPass)
            return S_OK;
        const HRESULT hr = g_host.RunPass(g_host.ctx, &sas, kind, pass.index);
        if (hr != S_OK) {
            const auto* description = MmeDxErrDescription(hr);
            std::string detail = "DirectX Error: ";
            if (description)
                detail += description;
            reportError(detail + errorCode(hr) + "  (technique: " + technique.name +
                        ", pass: " + pass.name + ")");
        }
        return hr;
    }

    HRESULT runPass(const SasPass& pass) const {
        if (!pass.script)
            return draw(pass, SasDraw::Geometry);

        for (const auto& cmd : *pass.script) {
            HRESULT hr;
            switch (cmd.op) {
                case SasOp::DrawGeometry: hr = draw(pass, SasDraw::Geometry); break;
                case SasOp::DrawBuffer:   hr = draw(pass, SasDraw::Buffer); break;
                default:                  hr = apply(cmd); break;
            }
            if (hr != S_OK)
                return hr;
        }
        return S_OK;
    }

    HRESULT runPass(D3DXHANDLE handle) const {
        const auto it = technique.passIndices.find(handle);
        if (it == technique.passIndices.end())
            return D3DERR_INVALIDCALL;
        return runPass(technique.passes[it->second]);
    }

    HRESULT run(SasRunMode mode) const {
        if (!technique.script) {
            if (mode == SasRunMode::ToExternal)
                return S_OK;
            for (const auto& pass : technique.passes) {
                const HRESULT hr = runPass(pass);
                if (hr != S_OK)
                    return hr;
            }
            return S_OK;
        }

        const auto& script = *technique.script;
        auto& loops = state.loopStack;
        unsigned index = state.commandIndex;
        for (; index < script.size(); ++index) {
            const auto& cmd = script[index];
            HRESULT hr = S_OK;
            switch (cmd.op) {
                case SasOp::Pass:
                    hr = runPass(cmd.handle);
                    break;
                case SasOp::ScriptExternal:
                    if (mode == SasRunMode::ToExternal) {
                        state.commandIndex = index + 1;
                        state.suspended = true;
                        return S_OK;
                    }
                    break;
                case SasOp::LoopByCount: {
                    int count = 0;
                    sas.effect->GetInt(cmd.handle, &count);
                    if (count > 0)
                        loops.push_back({index, count});
                    else
                        index = SkipLoop(script, index);
                    break;
                }
                case SasOp::LoopGetIndex:
                    sas.effect->SetInt(cmd.handle, loops.empty() ? 0 : loops.back().iteration);
                    break;
                case SasOp::LoopEnd:
                    if (!loops.empty()) {
                        auto& loop = loops.back();
                        if (++loop.iteration < loop.count)
                            index = loop.commandIndex;
                        else
                            loops.pop_back();
                    }
                    break;
                default:
                    hr = apply(cmd);
                    break;
            }
            if (hr != S_OK)
                return hr;
        }
        state.commandIndex = index;
        return S_OK;
    }
};

} // namespace

HRESULT SasRunTechnique(SasEffect& sas, const SasTechnique& technique,
                        IDirect3DDevice9* device, SasRunState& state, SasRunMode mode) {
    if (!device)
        return E_POINTER;
    if (sas.runFailed) {
        state.restore(device);
        return S_OK;
    }

    state.suspended = false;
    const HRESULT hr = ScriptRunner{sas, technique, device, state}.run(mode);
    if (state.suspended)
        return S_OK;

    state.restore(device);
    // S_FALSE also stops execution, for example when a target has the wrong type.
    if (hr != S_OK)
        sas.runFailed = true;
    return hr;
}

int SasFindTechniqueIndex(const SasEffect* sas, D3DXHANDLE handle) {
    if (sas == nullptr || handle == nullptr) {
        return -1;
    }
    for (size_t i = 0; i < sas->techniques.size(); ++i) {
        if (sas->techniques[i].handle == handle) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace mme
