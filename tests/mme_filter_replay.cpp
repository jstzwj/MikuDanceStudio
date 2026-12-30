// Replay a single SM3 filter from compare_recording_targets.py --pixels.
// This process has its own HAL device. It never loads the project or changes
// the shaders, render targets or command sequence of either recording.
#define NOMINMAX
#include "mme_recording_device.hpp"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <charconv>
#include <iostream>
#include <sstream>

namespace {
using namespace winrt;
using namespace Windows::Data::Json;
namespace fs = std::filesystem;

void Require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::vector<DWORD> Load(const fs::path& folder, const hstring& hash, const wchar_t* suffix) {
    const auto number = std::stoull(hash.c_str(), nullptr, 16);
    std::wostringstream name;
    name << std::hex << number << suffix;
    const auto path = folder / name.str();
    const auto bytes = fs::file_size(path);
    Require(bytes && bytes % sizeof(DWORD) == 0, "invalid replay file size");
    std::vector<DWORD> data(bytes / sizeof(DWORD));
    std::ifstream file(path, std::ios::binary);
    file.read(reinterpret_cast<char*>(data.data()), bytes);
    Require(file && MmeRecordingDevice::Hash(data.data(), bytes) == number, "replay hash mismatch");
    return data;
}

// Only accept a single-component write back to the same temporary.
bool ScalarSquare(DWORD destination, DWORD source) {
    if (source & (D3DSP_REGTYPE_MASK | D3DSP_REGTYPE_MASK2 | D3DSP_SRCMOD_MASK))
        return false;
    const auto component = (source >> D3DSP_SWIZZLE_SHIFT) & 3;
    const auto expected = (source & ~D3DSP_SWIZZLE_MASK) | (D3DSP_WRITEMASK_0 << component);
    constexpr DWORD broadcast[] = {D3DSP_REPLICATERED, D3DSP_REPLICATEGREEN,
                                   D3DSP_REPLICATEBLUE, D3DSP_REPLICATEALPHA};
    return destination == expected && (source & D3DSP_SWIZZLE_MASK) == broadcast[component];
}

// Swap which square is evaluated by MUL before MAD in the bilateral weight:
//     mul k, k, k         mul s, s, s
//     mad s, -s, s, -k    mad s, -k, k, -s
// Both filters use scalar temporaries and discard k after this pair. Keep
// every other token (including the constants and sampler declarations) intact.
void SwapSquares(std::vector<DWORD>& code) {
    Require(code.front() == D3DPS_VERSION(3, 0), "expected ps_3_0");
    unsigned changed = 0;
    for (size_t i = 1; i < code.size();) {
        const DWORD op = code[i] & D3DSI_OPCODE_MASK;
        if (op == D3DSIO_END)
            break;
        const auto length = op == D3DSIO_COMMENT
            ? (code[i] & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT
            : (code[i] & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT;
        Require(i + length < code.size(), "truncated shader instruction");
        DWORD* mul = code.data() + i;
        i += 1 + length;
        if (op != D3DSIO_MUL || length != 3 || i + 5 > code.size())
            continue;
        DWORD* mad = code.data() + i;
        if ((mad[0] & D3DSI_OPCODE_MASK) != D3DSIO_MAD ||
            (mad[0] & D3DSI_INSTLENGTH_MASK) != (4u << D3DSI_INSTLENGTH_SHIFT))
            continue;
        const DWORD k = mul[2], s = mad[3];
        if (k == s || !ScalarSquare(mul[1], k) || !ScalarSquare(mad[1], s) ||
            mul[3] != k || mad[2] != (s | D3DSPSM_NEG) ||
            mad[4] != (k | D3DSPSM_NEG))
            continue;
        mul[1] = mad[1];
        mul[2] = mul[3] = s;
        mad[2] = k | D3DSPSM_NEG;
        mad[3] = k;
        mad[4] = s | D3DSPSM_NEG;
        ++changed;
    }
    Require(changed == 1, "expected one bilateral square pair");
}

std::vector<UINT> ParseRegisters(const std::string& text) {
    std::vector<UINT> result;
    std::array<bool, 224> seen{};
    std::istringstream stream(text);
    for (std::string item; std::getline(stream, item, ',');) {
        UINT index = 0;
        const auto end = item.data() + item.size();
        const auto parsed = std::from_chars(item.data(), end, index);
        Require(parsed.ec == std::errc{} && parsed.ptr == end && index < seen.size() && !seen[index],
                "expected distinct pixel registers in 0..223");
        result.push_back(index);
        seen[index] = true;
    }
    Require(!result.empty() && text.back() != ',', "empty register list");
    return result;
}

std::array<DWORD, 4> RegisterBits(const JsonArray& values) {
    std::array<DWORD, 4> words;
    for (UINT i = 0; i < words.size(); ++i)
        words[i] = static_cast<DWORD>(values.GetNumberAt(i));
    return words;
}

// Make selected float4s local DEF constants. Copy the recorded IEEE bits
// directly so that only the availability of values at compile time changes.
void BindLiterals(std::vector<DWORD>& code, const JsonObject& constants,
                  const std::vector<UINT>& registers) {
    Require(code.front() == D3DPS_VERSION(3, 0), "expected ps_3_0");
    size_t first = 1;
    while (first < code.size() && (code[first] & D3DSI_OPCODE_MASK) == D3DSIO_COMMENT)
        first += 1 + ((code[first] & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT);
    Require(first + 6 <= code.size() && (code[first] & D3DSI_OPCODE_MASK) == D3DSIO_DEF,
            "expected a filter with a leading DEF");
    std::vector<DWORD> definitions;
    for (auto index : registers) {
        const auto key = to_hstring(index);
        Require(constants.HasKey(key), "register is not an external input of this shader");
        const auto words = RegisterBits(constants.GetNamedArray(key));
        definitions.push_back(code[first]);
        definitions.push_back((code[first + 1] & ~D3DSP_REGNUM_MASK) | index);
        definitions.insert(definitions.end(), words.begin(), words.end());
    }
    code.insert(code.begin() + first, definitions.begin(), definitions.end());
}

struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"Filter replay", WS_OVERLAPPED, 0, 0, 64, 64,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};

struct Surface {
    UINT width, height;
    D3DFORMAT format;
    explicit Surface(const JsonArray& desc, bool host = false)
        : width(static_cast<UINT>(desc.GetNumberAt(0))),
          height(static_cast<UINT>(desc.GetNumberAt(1))),
          format(static_cast<D3DFORMAT>(desc.GetNumberAt(2))) {
        Require((host || desc.GetNumberAt(3) == 0) && MmeRecordingDevice::PixelBytes(format),
                "expected a supported single-sample texture");
    }
};

struct Replay {
    Window window;
    com_ptr<IDirect3D9> d3d;
    com_ptr<IDirect3DDevice9> device;
    fs::path pixels;
    fs::path composition;
    std::vector<UINT> literals;

    explicit Replay(const fs::path& folder) : pixels(folder / "pixels") {
        d3d.attach(Direct3DCreate9(D3D_SDK_VERSION));
        Require(window.handle && d3d, "D3D9 unavailable");
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = window.handle;
        check_hresult(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.handle,
            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, device.put()));
    }

    com_ptr<IDirect3DTexture9> Texture(const Surface& desc) {
        com_ptr<IDirect3DTexture9> texture;
        check_hresult(device->CreateTexture(desc.width, desc.height, 1, D3DUSAGE_RENDERTARGET,
            desc.format, D3DPOOL_DEFAULT, texture.put(), nullptr));
        return texture;
    }

    void Bind(const JsonArray& input, const JsonArray& textures) {
        const auto slot = static_cast<DWORD>(input.GetNumberAt(0));
        const Surface desc(textures.GetArrayAt(slot));
        const auto data = Load(pixels, input.GetStringAt(2), L".raw");
        const auto rowBytes = desc.width * MmeRecordingDevice::PixelBytes(desc.format);
        Require(data.size() * sizeof(DWORD) == size_t(rowBytes) * desc.height, "wrong texture size");
        auto texture = Texture(desc);
        com_ptr<IDirect3DSurface9> source, destination;
        check_hresult(texture->GetSurfaceLevel(0, destination.put()));
        check_hresult(device->CreateOffscreenPlainSurface(desc.width, desc.height, desc.format,
            D3DPOOL_SYSTEMMEM, source.put(), nullptr));
        D3DLOCKED_RECT lock{};
        check_hresult(source->LockRect(&lock, nullptr, 0));
        for (UINT y = 0; y < desc.height; ++y)
            std::memcpy(static_cast<char*>(lock.pBits) + size_t(y) * lock.Pitch,
                        reinterpret_cast<const char*>(data.data()) + size_t(y) * rowBytes, rowBytes);
        check_hresult(source->UnlockRect());
        check_hresult(device->UpdateSurface(source.get(), nullptr, destination.get(), nullptr));
        check_hresult(device->SetTexture(slot, texture.get()));
        for (DWORD i = D3DSAMP_ADDRESSU; i <= D3DSAMP_DMAPOFFSET; ++i)
            check_hresult(device->SetSamplerState(slot, static_cast<D3DSAMPLERSTATETYPE>(i),
                                                  static_cast<DWORD>(input.GetNumberAt(i + 2))));
    }

    void Constants(const JsonObject& registers, bool pixel) {
        for (const auto& entry : registers) {
            const auto index = std::stoul(entry.Key().c_str());
            const auto words = RegisterBits(entry.Value().GetArray());
            float data[4];
            std::memcpy(data, words.data(), sizeof data);
            check_hresult(pixel ? device->SetPixelShaderConstantF(index, data, 1)
                                : device->SetVertexShaderConstantF(index, data, 1));
        }
    }

    com_ptr<IDirect3DSurface9> BindOutput(const JsonObject& draw) {
        const auto pass = draw.GetNamedObject(L"pass");
        const auto states = pass.GetNamedObject(L"states");
        const auto targets = pass.GetNamedArray(L"targets");
        const auto target = targets.GetObjectAt(0);
        Surface desc(target.GetNamedArray(L"desc"), !composition.empty());
        const auto vp = draw.GetNamedArray(L"viewport");
        if (!composition.empty()) {
            // The host back buffer may be larger than the movie or multisampled.
            // Replay the active viewport into a private single-sample texture.
            desc.width = static_cast<UINT>(vp.GetNumberAt(2));
            desc.height = static_cast<UINT>(vp.GetNumberAt(3));
        }
        Require(vp.GetNumberAt(0) == 0 && vp.GetNumberAt(1) == 0 && vp.GetNumberAt(2) == desc.width &&
                vp.GetNumberAt(3) == desc.height && vp.GetNumberAt(4) == 0 && vp.GetNumberAt(5) == 1 &&
                draw.GetNamedNumber(L"fvf") == (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1),
                "expected a full-target MMEffect quad");
        for (UINT i = 1; i < targets.Size(); ++i)
            Require(targets.GetAt(i).ValueType() == JsonValueType::Null, "multiple render targets");
        for (auto state : {D3DRS_ZENABLE, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE,
                           D3DRS_FOGENABLE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
                           D3DRS_SRGBWRITEENABLE, D3DRS_CULLMODE, D3DRS_COLORWRITEENABLE}) {
            const auto value = static_cast<DWORD>(states.GetNamedNumber(to_hstring(state)));
            if (state != D3DRS_CULLMODE)
                Require(value == (state == D3DRS_COLORWRITEENABLE ? 15u : 0u), "unsupported filter state");
            check_hresult(device->SetRenderState(state, value));
        }
        auto output = Texture(desc);
        com_ptr<IDirect3DSurface9> surface;
        check_hresult(output->GetSurfaceLevel(0, surface.put()));
        check_hresult(device->SetRenderTarget(0, surface.get()));
        check_hresult(device->SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1));
        return surface;
    }

    bool Run(const JsonObject& draw, unsigned ordinal, bool swap) {
        auto surface = BindOutput(draw);
        const auto pass = draw.GetNamedObject(L"pass");
        const auto vs = Load(pixels, pass.GetNamedString(L"vs"), L".bin");
        auto ps = Load(pixels, pass.GetNamedString(L"ps"), L".bin");
        com_ptr<IDirect3DVertexShader9> vertex;
        check_hresult(device->CreateVertexShader(vs.data(), vertex.put()));
        check_hresult(device->SetVertexShader(vertex.get()));
        Constants(pass.GetNamedObject(L"vs_constants"), false);
        Constants(pass.GetNamedObject(L"ps_constants"), true);
        const auto textures = pass.GetNamedArray(L"textures");
        const auto inputs = draw.GetNamedArray(L"inputs");
        std::array<bool, 16> bound{};
        for (const auto& input : inputs) {
            const auto sampler = input.GetArray();
            bound.at(static_cast<UINT>(sampler.GetNumberAt(0))) = true;
            Bind(sampler, textures);
        }
        com_ptr<IDirect3DPixelShader9> pixel;
        check_hresult(device->CreatePixelShader(ps.data(), pixel.put()));
        Require(bound == MmeRecordingDevice::PixelSamplers(pixel.get()), "missing sampler data");
        const auto quad = Load(pixels, draw.GetNamedString(L"quad"), L".quad");
        Require(quad.size() == 32, "unexpected quad size");
        const auto render = [&] {
            check_hresult(device->SetPixelShader(pixel.get()));
            check_hresult(device->BeginScene());
            check_hresult(device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, quad.data(), 8 * sizeof(float)));
            check_hresult(device->EndScene());
            return MmeRecordingDevice(device.get()).ReadTarget(0, surface.get(), composition).hash;
        };
        const auto original = render();
        Require(render() == original, "immediate replay changed");
        auto other = original;
        if (swap || !literals.empty()) {
            if (swap)
                SwapSquares(ps);
            else
                BindLiterals(ps, pass.GetNamedObject(L"ps_constants"), literals);
            pixel = nullptr;
            check_hresult(device->CreatePixelShader(ps.data(), pixel.put()));
            other = render();
        }
        const auto target = pass.GetNamedArray(L"targets").GetObjectAt(0);
        const auto frame = static_cast<unsigned>(draw.GetNamedNumber(L"frame"));
        if (!composition.empty()) {
            std::cout << frame << ',' << ordinal << ',' << std::hex << original << std::dec << '\n';
            return true;
        }
        const auto expected = std::stoull(target.GetNamedString(L"hash").c_str(), nullptr, 16);
        std::cout << frame << ',' << ordinal
                  << ',' << std::hex << expected << ',' << original << ',' << other << std::dec << '\n';
        return expected == original || expected == other;
    }
};
}

int wmain(int argc, wchar_t** argv) {
    const bool swap = argc == 4 && !wcscmp(argv[3], L"--swap-squares");
    const bool compose = argc == 5 && !wcscmp(argv[3], L"--compose");
    const bool literals = argc == 5 && !wcscmp(argv[3], L"--literal");
    if (argc != 3 && !swap && !compose && !literals) {
        std::cerr << "usage: mme_filter_replay <trace folder> <ps hash> "
                     "[--swap-squares | --literal <registers> | --compose <output folder>]\n";
        return 2;
    }
    try {
        init_apartment();
        const fs::path folder(argv[1]);
        Replay replay(folder);
        if (literals)
            replay.literals = ParseRegisters(to_string(argv[4]));
        if (compose) {
            replay.composition = argv[4];
            fs::create_directories(replay.composition);
        }
        std::ifstream trace(folder / (compose ? "trace.host.jsonl" : "trace.jsonl"));
        std::cout << (compose ? "frame,draw,composition\n" : "frame,draw,observed,replay,alternate\n");
        unsigned count = 0, unmatched = 0, frame = 0, ordinal = 0;
        for (std::string line; std::getline(trace, line);) {
            const auto draw = JsonObject::Parse(to_hstring(line));
            const auto current = static_cast<unsigned>(draw.GetNamedNumber(L"frame"));
            if (current != frame) {
                frame = current;
                ordinal = 0;
            }
            if (draw.GetNamedObject(L"pass").GetNamedString(L"ps") == argv[2]) {
                if (!replay.Run(draw, ordinal, swap))
                    ++unmatched;
                ++count;
            }
            ++ordinal;
        }
        Require(trace.eof() && count, "missing trace or shader");
        Require(!unmatched, "unmatched filter output");
    } catch (const hresult_error& error) {
        std::cerr << to_string(error.message()) << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
