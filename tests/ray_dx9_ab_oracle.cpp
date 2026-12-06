#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include <d3dx9shader.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "ray_dx9_shaders.hpp"

namespace {

constexpr float kPi = 3.14159265359f;

typedef HRESULT(WINAPI* PFN_D3DXCompileShader)(LPCSTR, UINT, const D3DXMACRO*, ID3DXInclude*,
                                               LPCSTR, LPCSTR, DWORD, ID3DXBuffer**, ID3DXBuffer**,
                                               ID3DXConstantTable**);

template <class T> struct Com {
    T* p = nullptr;
    Com() = default;
    ~Com() { Reset(); }
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
    Com& operator=(Com&& o) noexcept {
        if (this != &o) {
            Reset();
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    void Reset() {
        if (p) {
            p->Release();
            p = nullptr;
        }
    }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct VertexPNU {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct Mat4 {
    float m[16]{};
};

Mat4 Identity() {
    Mat4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += a.m[row * 4 + k] * b.m[k * 4 + col];
            r.m[row * 4 + col] = s;
        }
    return r;
}

Mat4 Translation(float x, float y, float z) {
    Mat4 r = Identity();
    r.m[12] = x;
    r.m[13] = y;
    r.m[14] = z;
    return r;
}

Mat4 LookAtLH(const float eye[3], const float at[3], const float up[3]) {
    auto norm = [](float v[3]) {
        float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 1e-6f) {
            v[0] /= l;
            v[1] /= l;
            v[2] /= l;
        }
    };
    auto cross = [](const float a[3], const float b[3], float o[3]) {
        o[0] = a[1] * b[2] - a[2] * b[1];
        o[1] = a[2] * b[0] - a[0] * b[2];
        o[2] = a[0] * b[1] - a[1] * b[0];
    };
    auto dot = [](const float a[3], const float b[3]) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    float z[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    norm(z);
    float x[3];
    cross(up, z, x);
    norm(x);
    float y[3];
    cross(z, x, y);
    Mat4 r = Identity();
    r.m[0] = x[0];  r.m[1] = y[0];  r.m[2] = z[0];  r.m[3] = 0;
    r.m[4] = x[1];  r.m[5] = y[1];  r.m[6] = z[1];  r.m[7] = 0;
    r.m[8] = x[2];  r.m[9] = y[2];  r.m[10] = z[2]; r.m[11] = 0;
    r.m[12] = -dot(x, eye);
    r.m[13] = -dot(y, eye);
    r.m[14] = -dot(z, eye);
    r.m[15] = 1;
    return r;
}

Mat4 PerspectiveFovLH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / std::tan(fovY * 0.5f);
    float xs = ys / aspect;
    Mat4 r{};
    r.m[0] = xs;
    r.m[5] = ys;
    r.m[10] = zf / (zf - zn);
    r.m[11] = 1.0f;
    r.m[14] = -zn * zf / (zf - zn);
    return r;
}

Mat4 OrthoLH(float w, float h, float zn, float zf) {
    Mat4 r{};
    r.m[0] = 2.0f / w;
    r.m[5] = 2.0f / h;
    r.m[10] = 1.0f / (zf - zn);
    r.m[14] = -zn / (zf - zn);
    r.m[15] = 1.0f;
    return r;
}

Mat4 InverseRigid(const Mat4& v) {
    Mat4 r = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i * 4 + j] = v.m[j * 4 + i];
    float tx = v.m[12], ty = v.m[13], tz = v.m[14];
    r.m[12] = -(r.m[0] * tx + r.m[4] * ty + r.m[8] * tz);
    r.m[13] = -(r.m[1] * tx + r.m[5] * ty + r.m[9] * tz);
    r.m[14] = -(r.m[2] * tx + r.m[6] * ty + r.m[10] * tz);
    return r;
}

struct MeshData {
    std::vector<VertexPNU> vertices;
    std::vector<std::uint16_t> indices;
};

MeshData MakeFullscreenTri() {
    MeshData m;
    m.vertices = {
        {-1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        { 3.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 2.0f, 0.0f},
        {-1.0f, -3.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 2.0f},
    };
    m.indices = {0, 1, 2};
    return m;
}

MeshData MakeSphere(float radius, int stacks, int slices) {
    MeshData m;
    for (int i = 0; i <= stacks; ++i) {
        float v = float(i) / float(stacks);
        float phi = v * kPi;
        for (int j = 0; j <= slices; ++j) {
            float u = float(j) / float(slices);
            float theta = u * 2.0f * kPi;
            float nx = std::sin(phi) * std::cos(theta);
            float ny = std::cos(phi);
            float nz = std::sin(phi) * std::sin(theta);
            m.vertices.push_back({nx * radius, ny * radius, nz * radius, nx, ny, nz, u, v});
        }
    }
    int row = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            std::uint16_t a = std::uint16_t(i * row + j);
            std::uint16_t b = std::uint16_t((i + 1) * row + j);
            std::uint16_t c = std::uint16_t((i + 1) * row + j + 1);
            std::uint16_t d = std::uint16_t(i * row + j + 1);
            m.indices.push_back(a); m.indices.push_back(c); m.indices.push_back(b);
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(c);
        }
    }
    return m;
}

MeshData MakeQuad(float halfW, float halfH, bool horizontal) {
    MeshData m;
    if (horizontal) {
        m.vertices = {
            {-halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
            { halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
            { halfW, 0.0f,  halfH, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
            {-halfW, 0.0f,  halfH, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
        };
    } else {
        m.vertices = {
            {-halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f},
            { halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f},
            { halfW,  halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f},
            {-halfW,  halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f},
        };
    }
    m.indices = {0, 2, 1, 0, 3, 2};
    return m;
}

struct RenderTarget {
    Com<IDirect3DTexture9> tex;
    Com<IDirect3DSurface9> surf;
    UINT width = 0, height = 0;
    D3DFORMAT fmt = D3DFMT_A8R8G8B8;
};

struct ShaderPair {
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    Com<ID3DXConstantTable> vsCT;
    Com<ID3DXConstantTable> psCT;
};

class DX9Oracle {
public:
    bool Init(UINT width, UINT height) {
        w_ = width;
        h_ = height;
        d3dx_ = LoadLibraryA("d3dx9_43.dll");
        if (!d3dx_) {
            std::fprintf(stderr, "Failed to load d3dx9_43.dll\n");
            return false;
        }
        compileFn_ = reinterpret_cast<PFN_D3DXCompileShader>(GetProcAddress(d3dx_, "D3DXCompileShader"));
        if (!compileFn_) {
            std::fprintf(stderr, "D3DXCompileShader not found\n");
            return false;
        }
        hwnd_ = CreateWindowW(L"STATIC", L"RayDX9Oracle", WS_OVERLAPPED, 0, 0, int(w_), int(h_),
                              nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        d3d_.p = Direct3DCreate9(D3D_SDK_VERSION);
        if (!hwnd_ || !d3d_.p)
            return false;

        D3DPRESENT_PARAMETERS pp{};
        pp.BackBufferWidth = w_;
        pp.BackBufferHeight = h_;
        pp.BackBufferFormat = D3DFMT_A8R8G8B8;
        pp.BackBufferCount = 1;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = hwnd_;
        pp.Windowed = TRUE;
        pp.EnableAutoDepthStencil = TRUE;
        pp.AutoDepthStencilFormat = D3DFMT_D24S8;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        HRESULT hr = d3d_->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd_,
                                        D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev_.p);
        if (FAILED(hr)) {
            std::fprintf(stderr, "CreateDevice failed: 0x%08lx\n", (unsigned long)hr);
            return false;
        }

        const D3DVERTEXELEMENT9 decl[] = {
            {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
            {0, 24, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()
        };
        if (FAILED(dev_->CreateVertexDeclaration(decl, &vdecl_.p)))
            return false;

        fullSource_ = std::string(mds_ray_dx9::kCommonHeader) + "\n" +
                      mds_ray_dx9::kFullscreenQuadVS + "\n" +
                      mds_ray_dx9::kMeshCommonVS + "\n" +
                      mds_ray_dx9::kAllPassesHLSL;

        // Create default white & checker textures
        if (!CreateSolidOrCheckerTex(whiteTex_, 4, 4, false) ||
            !CreateSolidOrCheckerTex(checkerTex_, 64, 64, true))
            return false;
        return true;
    }

    ~DX9Oracle() {
        shaders_.clear();
        whiteTex_.Reset();
        checkerTex_.Reset();
        vdecl_.Reset();
        dev_.Reset();
        d3d_.Reset();
        if (hwnd_)
            DestroyWindow(hwnd_);
    }

    bool CreateRT(RenderTarget& rt, UINT w, UINT h, D3DFORMAT fmt) {
        rt.width = w;
        rt.height = h;
        rt.fmt = fmt;
        HRESULT hr = dev_->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT,
                                         &rt.tex.p, nullptr);
        if (FAILED(hr)) {
            std::fprintf(stderr, "CreateTexture RT %ux%u fmt=%u failed: 0x%08lx\n", w, h,
                         (unsigned)fmt, (unsigned long)hr);
            return false;
        }
        return SUCCEEDED(rt.tex->GetSurfaceLevel(0, &rt.surf.p));
    }

    bool CreateDepth(Com<IDirect3DSurface9>& ds, UINT w, UINT h) {
        return SUCCEEDED(dev_->CreateDepthStencilSurface(w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0,
                                                         FALSE, &ds.p, nullptr));
    }

    ShaderPair* GetShader(const char* vsEntry, const char* psEntry) {
        std::string key = std::string(vsEntry) + "|" + psEntry;
        auto it = shaders_.find(key);
        if (it != shaders_.end())
            return &it->second;
        ShaderPair sp;
        Com<ID3DXBuffer> vsBuf, psBuf, err;
        HRESULT hr = compileFn_(fullSource_.c_str(), (UINT)fullSource_.size(), nullptr, nullptr,
                                vsEntry, "vs_3_0", 0, &vsBuf.p, &err.p, &sp.vsCT.p);
        if (FAILED(hr)) {
            std::fprintf(stderr, "VS compile %s failed: 0x%08lx\n%s\n", vsEntry, (unsigned long)hr,
                         err ? (const char*)err->GetBufferPointer() : "");
            std::fflush(stderr);
            return nullptr;
        }
        err.Reset();
        hr = compileFn_(fullSource_.c_str(), (UINT)fullSource_.size(), nullptr, nullptr, psEntry,
                        "ps_3_0", 0, &psBuf.p, &err.p, &sp.psCT.p);
        if (FAILED(hr)) {
            std::fprintf(stderr, "PS compile %s failed: 0x%08lx\n%s\n", psEntry, (unsigned long)hr,
                         err ? (const char*)err->GetBufferPointer() : "");
            std::fflush(stderr);
            return nullptr;
        }
        if (FAILED(dev_->CreateVertexShader((const DWORD*)vsBuf->GetBufferPointer(), &sp.vs.p)) ||
            FAILED(dev_->CreatePixelShader((const DWORD*)psBuf->GetBufferPointer(), &sp.ps.p))) {
            std::fprintf(stderr, "CreateShader %s|%s failed\n", vsEntry, psEntry);
            std::fflush(stderr);
            return nullptr;
        }
        auto res = shaders_.emplace(key, std::move(sp));
        return &res.first->second;
    }

    void SetViewport(UINT w, UINT h) {
        D3DVIEWPORT9 vp{0, 0, w, h, 0.0f, 1.0f};
        dev_->SetViewport(&vp);
    }

    void SetConstVec(ID3DXConstantTable* ct, const char* name, float x, float y, float z, float w) {
        if (!ct) return;
        D3DXHANDLE h = ct->GetConstantByName(nullptr, name);
        if (h) {
            D3DXVECTOR4 v(x, y, z, w);
            ct->SetVector(dev_.p, h, &v);
        }
    }

    void SetConstMat(ID3DXConstantTable* ct, const char* name, const Mat4& m) {
        if (!ct) return;
        D3DXHANDLE h = ct->GetConstantByName(nullptr, name);
        if (h) {
            D3DXMATRIX dm;
            std::memcpy(&dm, m.m, sizeof(dm));
            ct->SetMatrix(dev_.p, h, &dm);
        }
    }

    void SetSampler(UINT slot, IDirect3DTexture9* tex, bool linear, bool wrap = false) {
        dev_->SetTexture(slot, tex);
        DWORD filt = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
        DWORD addr = wrap ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP;
        dev_->SetSamplerState(slot, D3DSAMP_MINFILTER, filt);
        dev_->SetSamplerState(slot, D3DSAMP_MAGFILTER, filt);
        dev_->SetSamplerState(slot, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev_->SetSamplerState(slot, D3DSAMP_ADDRESSU, addr);
        dev_->SetSamplerState(slot, D3DSAMP_ADDRESSV, addr);
    }

    void DrawMesh(const MeshData& mesh) {
        dev_->SetVertexDeclaration(vdecl_.p);
        dev_->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)mesh.vertices.size(),
                                     (UINT)(mesh.indices.size() / 3), mesh.indices.data(),
                                     D3DFMT_INDEX16, mesh.vertices.data(), sizeof(VertexPNU));
    }

    bool SaveSurfaceRaw(const RenderTarget& rt, const std::filesystem::path& outPath, bool r8Only = false) {
        Com<IDirect3DSurface9> sys;
        if (FAILED(dev_->CreateOffscreenPlainSurface(rt.width, rt.height, rt.fmt, D3DPOOL_SYSTEMMEM,
                                                     &sys.p, nullptr))) {
            std::fprintf(stderr, "CreateOffscreenPlainSurface failed for %s fmt=%u\n", outPath.string().c_str(), (unsigned)rt.fmt);
            std::fflush(stderr);
            return false;
        }
        if (FAILED(dev_->GetRenderTargetData(rt.surf.p, sys.p))) {
            std::fprintf(stderr, "GetRenderTargetData failed for %s\n", outPath.string().c_str());
            std::fflush(stderr);
            return false;
        }
        D3DLOCKED_RECT lr{};
        if (FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
            return false;

        std::vector<std::uint8_t> out;
        if (rt.fmt == D3DFMT_A8R8G8B8 && !r8Only) {
            out.resize(std::size_t(rt.width) * rt.height * 4);
            for (UINT y = 0; y < rt.height; ++y) {
                const auto* src = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
                auto* dst = out.data() + std::size_t(y) * rt.width * 4;
                for (UINT x = 0; x < rt.width; ++x) {
                    // DX9 A8R8G8B8 is BGRA in memory -> convert to RGBA to match NG
                    dst[x * 4 + 0] = src[x * 4 + 2];
                    dst[x * 4 + 1] = src[x * 4 + 1];
                    dst[x * 4 + 2] = src[x * 4 + 0];
                    dst[x * 4 + 3] = src[x * 4 + 3];
                }
            }
        } else if (rt.fmt == D3DFMT_A8R8G8B8 && r8Only) {
            out.resize(std::size_t(rt.width) * rt.height);
            for (UINT y = 0; y < rt.height; ++y) {
                const auto* src = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
                auto* dst = out.data() + std::size_t(y) * rt.width;
                for (UINT x = 0; x < rt.width; ++x)
                    dst[x] = src[x * 4 + 2]; // red channel
            }
        } else if (rt.fmt == D3DFMT_A16B16G16R16F) {
            out.resize(std::size_t(rt.width) * rt.height * 8);
            for (UINT y = 0; y < rt.height; ++y) {
                const auto* src = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
                std::memcpy(out.data() + std::size_t(y) * rt.width * 8, src, std::size_t(rt.width) * 8);
            }
        } else if (rt.fmt == D3DFMT_R32F) {
            out.resize(std::size_t(rt.width) * rt.height * 4);
            for (UINT y = 0; y < rt.height; ++y) {
                const auto* src = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
                std::memcpy(out.data() + std::size_t(y) * rt.width * 4, src, std::size_t(rt.width) * 4);
            }
        }
        sys->UnlockRect();

        std::ofstream f(outPath, std::ios::binary);
        f.write(reinterpret_cast<const char*>(out.data()), (std::streamsize)out.size());
        return bool(f);
    }

    bool RunAll(const std::filesystem::path& outDir, const std::string& filterPass) {
        std::filesystem::create_directories(outDir);
        const UINT W = w_, H = h_;
        const UINT halfW = (W > 1 ? W / 2 : 1), halfH = (H > 1 ? H / 2 : 1);
        const UINT qtrW = (halfW > 1 ? halfW / 2 : 1), qtrH = (halfH > 1 ? halfH / 2 : 1);
        const UINT shadowRes = 128;

        // Allocate all Ray-MMD targets
        RenderTarget scnMap, gb1, gb2, gb3, gb4, gb5, gb6, gb7, gb8;
        RenderTarget pssm1, pssm2, pssm3, pssm4, ssaoVis;
        RenderTarget envLight, envLightAlpha, lightDiff, lightSpec, lightAlpha, fogMap, outlineMap;
        RenderTarget shadowMap, shadowTemp, ssdoMap, ssdoTemp;
        RenderTarget shadingTemp, shadingSpec, shadingMap, shadingMapCopy;
        RenderTarget ssrRaw, ssrBlurX, ssrBlurY;
        RenderTarget bokehCoC, bokehHex0, bokehHex1, bokehFinal;
        RenderTarget eyeLum, eyeAdapt, eyePrev;
        RenderTarget glareBright, bloom1X, bloom1Y, bloom2X, bloom2Y, bloom3X, bloom3Y, streakMap, bloomComp;
        RenderTarget tonemapLdr, finalAa;
        Com<IDirect3DSurface9> depthMain, depthShadow;

        auto ok = [&]() {
            return CreateRT(scnMap, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(gb1, W, H, D3DFMT_A8R8G8B8) && CreateRT(gb2, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(gb3, W, H, D3DFMT_A8R8G8B8) && CreateRT(gb4, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(gb5, W, H, D3DFMT_A8R8G8B8) && CreateRT(gb6, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(gb7, W, H, D3DFMT_A8R8G8B8) && CreateRT(gb8, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(pssm1, shadowRes, shadowRes, D3DFMT_R32F) &&
                   CreateRT(pssm2, shadowRes, shadowRes, D3DFMT_R32F) &&
                   CreateRT(pssm3, shadowRes, shadowRes, D3DFMT_R32F) &&
                   CreateRT(pssm4, shadowRes, shadowRes, D3DFMT_R32F) &&
                   CreateRT(ssaoVis, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(envLight, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(envLightAlpha, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(lightDiff, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(lightSpec, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(lightAlpha, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(fogMap, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(outlineMap, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(shadowMap, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(shadowTemp, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(ssdoMap, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(ssdoTemp, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(shadingTemp, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(shadingSpec, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(shadingMap, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(shadingMapCopy, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(ssrRaw, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(ssrBlurX, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(ssrBlurY, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bokehCoC, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bokehHex0, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bokehHex1, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bokehFinal, W, H, D3DFMT_A16B16G16R16F) &&
                   CreateRT(eyeLum, 16, 16, D3DFMT_R32F) &&
                   CreateRT(eyeAdapt, 1, 1, D3DFMT_R32F) &&
                   CreateRT(eyePrev, 1, 1, D3DFMT_R32F) &&
                   CreateRT(glareBright, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom1X, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom1Y, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom2X, qtrW, qtrH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom2Y, qtrW, qtrH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom3X, qtrW, qtrH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloom3Y, qtrW, qtrH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(streakMap, qtrW, qtrH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(bloomComp, halfW, halfH, D3DFMT_A16B16G16R16F) &&
                   CreateRT(tonemapLdr, W, H, D3DFMT_A8R8G8B8) &&
                   CreateRT(finalAa, W, H, D3DFMT_A8R8G8B8) &&
                   CreateDepth(depthMain, W, H) &&
                   CreateDepth(depthShadow, shadowRes, shadowRes);
        };
        if (!ok())
            return false;

        // Deterministic shared 3D test scene
        MeshData fsTri = MakeFullscreenTri();
        MeshData sphere = MakeSphere(2.2f, 16, 24);
        MeshData ground = MakeQuad(10.0f, 10.0f, true);
        MeshData glassPane = MakeQuad(1.4f, 1.8f, false);

        const float eye[3] = {0.0f, 3.5f, -13.0f};
        const float at[3] = {0.0f, 1.5f, 0.0f};
        const float up[3] = {0.0f, 1.0f, 0.0f};
        const float fovY = 30.0f * kPi / 180.0f;
        const float aspect = float(W) / float(H);
        const Mat4 view = LookAtLH(eye, at, up);
        const Mat4 viewInv = InverseRigid(view);
        const Mat4 proj = PerspectiveFovLH(fovY, aspect, 0.5f, 200.0f);
        const float tanHalfY = std::tan(fovY * 0.5f);
        const float tanHalfX = tanHalfY * aspect;

        // Sun direction (world vector TOWARD sun)
        float sunDirW[3] = {0.5f, 1.0f, -0.5f};
        float sl = std::sqrt(sunDirW[0] * sunDirW[0] + sunDirW[1] * sunDirW[1] + sunDirW[2] * sunDirW[2]);
        sunDirW[0] /= sl; sunDirW[1] /= sl; sunDirW[2] /= sl;
        float sunDirV[3] = {
            sunDirW[0] * view.m[0] + sunDirW[1] * view.m[4] + sunDirW[2] * view.m[8],
            sunDirW[0] * view.m[1] + sunDirW[1] * view.m[5] + sunDirW[2] * view.m[9],
            sunDirW[0] * view.m[2] + sunDirW[1] * view.m[6] + sunDirW[2] * view.m[10]
        };

        // Light cascade view/proj matrices
        float lightEye[3] = {sunDirW[0] * 20.0f, sunDirW[1] * 20.0f, sunDirW[2] * 20.0f};
        float lightAt[3] = {0.0f, 1.5f, 0.0f};
        Mat4 lightView = LookAtLH(lightEye, lightAt, up);
        Mat4 cascProj[4] = {
            OrthoLH(14.0f, 14.0f, 1.0f, 60.0f),
            OrthoLH(28.0f, 28.0f, 1.0f, 60.0f),
            OrthoLH(56.0f, 56.0f, 1.0f, 60.0f),
            OrthoLH(112.0f, 112.0f, 1.0f, 60.0f)
        };
        Mat4 cascVP[4];
        for (int c = 0; c < 4; ++c)
            cascVP[c] = Multiply(lightView, cascProj[c]);

        // Scene object worlds:
        // 0: skin sphere at (-1.8, 2.2, 0.0) (SHADINGMODELID_SKIN = 1)
        // 1: glossy metal/default sphere at (2.0, 2.2, 1.0) (SHADINGMODELID_DEFAULT = 0)
        // 2: ground plane at (0, 0, 0) (SHADINGMODELID_DEFAULT = 0)
        // 3: glass transparent pane at (0.0, 2.0, -2.5) (SHADINGMODELID_GLASS = 4, alpha = 0.55)
        Mat4 wSkin = Translation(-1.8f, 2.2f, 0.0f);
        Mat4 wMetal = Translation(2.0f, 2.2f, 1.0f);
        Mat4 wGround = Translation(0.0f, 0.0f, 0.0f);
        Mat4 wGlass = Translation(0.0f, 2.0f, -2.5f);

        auto clearMRT = [&](int count) {
            for (int i = count; i < 4; ++i)
                dev_->SetRenderTarget(i, nullptr);
        };
        auto resetStates = [&]() {
            dev_->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            dev_->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            dev_->SetRenderState(D3DRS_ZENABLE, FALSE);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            dev_->SetRenderState(D3DRS_STENCILENABLE, FALSE);
            dev_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            dev_->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
        };
        auto bindFS = [&](ShaderPair* sp, UINT tw, UINT th) {
            dev_->SetVertexShader(sp->vs.p);
            dev_->SetPixelShader(sp->ps.p);
            SetConstVec(sp->vsCT.p, "ViewportParams", 1.0f / float(tw), 1.0f / float(th), float(tw), float(th));
            SetConstVec(sp->psCT.p, "ViewportParams", 1.0f / float(tw), 1.0f / float(th), float(tw), float(th));
        };
        auto bindMesh = [&](ShaderPair* sp, const Mat4& world, const Mat4& v, const Mat4& p, UINT tw, UINT th) {
            dev_->SetVertexShader(sp->vs.p);
            dev_->SetPixelShader(sp->ps.p);
            SetConstMat(sp->vsCT.p, "matWorld", world);
            SetConstMat(sp->vsCT.p, "matView", v);
            SetConstMat(sp->vsCT.p, "matProj", p);
            SetConstVec(sp->vsCT.p, "ViewportParams", 1.0f / float(tw), 1.0f / float(th), float(tw), float(th));
        };
        auto wantSave = [&](const char* name) {
            return filterPass == "all" || filterPass == name;
        };

        dev_->BeginScene();

        // === PASS 1: RayForwardBasePass (ScnMap + DepthBuffer) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, scnMap.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(depthMain.p);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0x00000000, 1.0f, 0);
            auto* skySp = GetShader("FullscreenVS", "ForwardSkyPS");
            if (!skySp) return false;
            bindFS(skySp, W, H);
            SetConstVec(skySp->psCT.p, "Param0", 0.14f, 0.28f, 0.58f, 1.0f); // zenith
            SetConstVec(skySp->psCT.p, "Param1", 0.58f, 0.68f, 0.80f, 1.0f); // horizon
            SetConstVec(skySp->psCT.p, "Param2", 0.12f, 0.11f, 0.10f, 1.0f); // ground
            DrawMesh(fsTri);

            dev_->SetRenderState(D3DRS_ZENABLE, TRUE);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            dev_->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
            auto* mSp = GetShader("MeshVS", "ForwardMeshPS");
            if (!mSp) return false;
            SetSampler(0, whiteTex_.p, true, true);
            SetSampler(1, checkerTex_.p, true, false);
            bindMesh(mSp, wSkin, view, proj, W, H);
            SetConstVec(mSp->psCT.p, "Param0", 1.0f, 1.0f, 1.0f, 1.0f);
            SetConstVec(mSp->psCT.p, "Param1", 0.0f, 0.0f, 0.0f, 0.0f);
            DrawMesh(sphere);
            bindMesh(mSp, wMetal, view, proj, W, H);
            DrawMesh(sphere);
            bindMesh(mSp, wGround, view, proj, W, H);
            DrawMesh(ground);
        }

        // === PASS 2: RayGBufferPass (Opaque MRT 1..4 + Alpha MRT 5..8) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, gb1.surf.p);
            dev_->SetRenderTarget(1, gb2.surf.p);
            dev_->SetRenderTarget(2, gb3.surf.p);
            dev_->SetRenderTarget(3, gb4.surf.p);
            dev_->SetDepthStencilSurface(depthMain.p);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0x00000000, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ZENABLE, TRUE);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            dev_->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

            auto* gOp = GetShader("MeshVS", "GBufferOpaquePS");
            if (!gOp) return false;
            // Skin sphere
            SetSampler(0, whiteTex_.p, true, true);
            bindMesh(gOp, wSkin, view, proj, W, H);
            SetConstVec(gOp->psCT.p, "Param0", 0.96f, 0.78f, 0.68f, 1.0f);
            SetConstVec(gOp->psCT.p, "Param1", 0.45f, 0.0f, 0.75f, 1.0f); // Skin
            SetConstVec(gOp->psCT.p, "Param2", 0.04f, 0.04f, 0.04f, 0.0f);
            SetConstVec(gOp->psCT.p, "Param3", 1.0f, 0.95f, 0.35f, 0.22f);
            DrawMesh(sphere);

            // Glossy sphere
            SetSampler(0, checkerTex_.p, true, true);
            bindMesh(gOp, wMetal, view, proj, W, H);
            SetConstVec(gOp->psCT.p, "Param0", 0.85f, 0.88f, 0.94f, 1.0f);
            SetConstVec(gOp->psCT.p, "Param1", 0.82f, 0.65f, 0.0f, 0.0f); // Default metallic
            SetConstVec(gOp->psCT.p, "Param2", 0.04f, 0.04f, 0.04f, 0.0f);
            SetConstVec(gOp->psCT.p, "Param3", 1.0f, 0.0f, 0.0f, 0.0f);
            DrawMesh(sphere);

            // Ground plane
            SetSampler(0, checkerTex_.p, true, true);
            bindMesh(gOp, wGround, view, proj, W, H);
            SetConstVec(gOp->psCT.p, "Param0", 0.72f, 0.74f, 0.78f, 1.0f);
            SetConstVec(gOp->psCT.p, "Param1", 0.55f, 0.0f, 0.0f, 0.0f);
            SetConstVec(gOp->psCT.p, "Param2", 0.04f, 0.04f, 0.04f, 0.0f);
            SetConstVec(gOp->psCT.p, "Param3", 1.0f, 0.0f, 0.0f, 0.0f);
            DrawMesh(ground);

            // Alpha G-Buffer pass (GB5..8)
            dev_->SetRenderTarget(0, gb5.surf.p);
            dev_->SetRenderTarget(1, gb6.surf.p);
            dev_->SetRenderTarget(2, gb7.surf.p);
            dev_->SetRenderTarget(3, gb8.surf.p);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            auto* gAl = GetShader("MeshVS", "GBufferAlphaPS");
            if (!gAl) return false;
            SetSampler(0, whiteTex_.p, true, true);
            bindMesh(gAl, wGlass, view, proj, W, H);
            SetConstVec(gAl->psCT.p, "Param0", 0.70f, 0.90f, 1.0f, 0.55f);
            SetConstVec(gAl->psCT.p, "Param1", 0.90f, 0.0f, 0.65f, 4.0f); // Glass
            SetConstVec(gAl->psCT.p, "Param2", 0.08f, 0.08f, 0.08f, 0.0f);
            SetConstVec(gAl->psCT.p, "Param3", 1.0f, 0.4f, 0.8f, 1.0f);
            DrawMesh(glassPane);
        }

        // === PASS 3: RayPSSMCascadePass (PSSM1..4 R32F) ===
        {
            RenderTarget* cascades[4] = {&pssm1, &pssm2, &pssm3, &pssm4};
            auto* pssmSp = GetShader("MeshVS", "PSSMCascadePS");
            if (!pssmSp) return false;
            for (int c = 0; c < 4; ++c) {
                resetStates();
                dev_->SetRenderTarget(0, cascades[c]->surf.p);
                clearMRT(1);
                dev_->SetDepthStencilSurface(depthShadow.p);
                SetViewport(shadowRes, shadowRes);
                dev_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00000000, 1.0f, 0);
                dev_->SetRenderState(D3DRS_ZENABLE, TRUE);
                dev_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
                SetSampler(0, whiteTex_.p, false, true);
                auto drawCaster = [&](const MeshData& m, const Mat4& w) {
                    bindMesh(pssmSp, w, lightView, cascProj[c], shadowRes, shadowRes);
                    SetConstVec(pssmSp->psCT.p, "Param0", 1.0f, 60.0f, 0.0f, 1.0f);
                    DrawMesh(m);
                };
                drawCaster(sphere, wSkin);
                drawCaster(sphere, wMetal);
                drawCaster(ground, wGround);
            }
        }

        // === PASS 4: RaySSAOVisibilityPass (SSAOMap R8) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, ssaoVis.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(depthMain.p);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFF, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ZENABLE, TRUE);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            auto* visSp = GetShader("MeshVS", "SSAOVisibilityPS");
            if (!visSp) return false;
            SetSampler(0, whiteTex_.p, false, true);
            bindMesh(visSp, wSkin, view, proj, W, H);
            SetConstVec(visSp->psCT.p, "Param0", 0.85f, 0.0f, 0.0f, 1.0f);
            DrawMesh(sphere);
            bindMesh(visSp, wMetal, view, proj, W, H);
            SetConstVec(visSp->psCT.p, "Param0", 1.0f, 0.0f, 0.0f, 1.0f);
            DrawMesh(sphere);
            bindMesh(visSp, wGround, view, proj, W, H);
            SetConstVec(visSp->psCT.p, "Param0", 1.0f, 0.0f, 0.0f, 1.0f);
            DrawMesh(ground);
        }

        // === PASS 5: RayIBLProbePass (EnvLightMap + EnvLightAlphaMap) ===
        {
            auto* sp = GetShader("FullscreenVS", "IBLProbeSinglePS");
            if (!sp) return false;
            auto drawIbl = [&](RenderTarget& dst, RenderTarget& g1, RenderTarget& g2, RenderTarget& g3, RenderTarget& g4) {
                resetStates();
                dev_->SetRenderTarget(0, dst.surf.p);
                clearMRT(1);
                dev_->SetDepthStencilSurface(nullptr);
                SetViewport(W, H);
                bindFS(sp, W, H);
                SetConstMat(sp->psCT.p, "MatAux0", viewInv);
                SetConstVec(sp->psCT.p, "Param0", 0.35f, 0.52f, 0.85f, 1.1f); // sky top + intensity
                SetConstVec(sp->psCT.p, "Param1", 0.25f, 0.22f, 0.20f, 0.0f); // ground bounce
                SetConstVec(sp->psCT.p, "Param2", sunDirW[0], sunDirW[1], sunDirW[2], 0.0f);
                SetConstVec(sp->psCT.p, "Param3", 1.0f, 0.92f, 0.80f, 0.0f);
                SetConstVec(sp->psCT.p, "Param4", tanHalfX, tanHalfY, 0.0f, 0.0f);
                SetSampler(0, g1.tex.p, false); SetSampler(1, g2.tex.p, false);
                SetSampler(2, g3.tex.p, false); SetSampler(3, g4.tex.p, false);
                DrawMesh(fsTri);
            };
            drawIbl(envLight, gb1, gb2, gb3, gb4);
            drawIbl(envLightAlpha, gb5, gb6, gb7, gb8);
        }

        // === PASS 6: RayMultiLightPass (LightMap + LightSpecMap + LightAlphaMap) ===
        {
            auto* spOp = GetShader("FullscreenVS", "MultiLightOpaquePS");
            auto* spAl = GetShader("FullscreenVS", "MultiLightAlphaPS");
            if (!spOp || !spAl) return false;

            auto toView = [&](float wx, float wy, float wz, float out[3]) {
                out[0] = wx * view.m[0] + wy * view.m[4] + wz * view.m[8] + view.m[12];
                out[1] = wx * view.m[1] + wy * view.m[5] + wz * view.m[9] + view.m[13];
                out[2] = wx * view.m[2] + wy * view.m[6] + wz * view.m[10] + view.m[14];
            };
            float lp1[3], lp2[3];
            toView(-3.5f, 4.0f, -3.5f, lp1);
            toView(4.0f, 3.5f, -3.0f, lp2);

            auto emitLights = [&](ShaderPair* sp) {
                bindFS(sp, W, H);
                SetConstVec(sp->psCT.p, "Param4", tanHalfX, tanHalfY, 0.0f, 0.0f);
                // Light 1: Warm Point Light in view space
                SetConstVec(sp->psCT.p, "Param0", lp1[0], lp1[1], lp1[2], 18.0f);
                SetConstVec(sp->psCT.p, "Param1", 12.0f, 6.0f, 3.0f, 0.0f);
                SetConstVec(sp->psCT.p, "Param2", 0.0f, -1.0f, 0.0f, 0.5f);
                SetConstVec(sp->psCT.p, "Param3", 0.0f, 0.0f, 0.8f, 0.0f);
                DrawMesh(fsTri);
                // Light 2: Cool Sphere Area Light
                SetConstVec(sp->psCT.p, "Param0", lp2[0], lp2[1], lp2[2], 18.0f);
                SetConstVec(sp->psCT.p, "Param1", 3.5f, 7.5f, 14.0f, 2.0f);
                SetConstVec(sp->psCT.p, "Param3", 1.2f, 0.0f, 0.8f, 0.0f);
                DrawMesh(fsTri);
            };

            resetStates();
            dev_->SetRenderTarget(0, lightDiff.surf.p);
            dev_->SetRenderTarget(1, lightSpec.surf.p);
            clearMRT(2);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            dev_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            SetSampler(0, gb1.tex.p, false); SetSampler(1, gb2.tex.p, false);
            SetSampler(2, gb3.tex.p, false); SetSampler(3, gb4.tex.p, false);
            emitLights(spOp);

            resetStates();
            dev_->SetRenderTarget(0, lightAlpha.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            dev_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            SetSampler(0, gb5.tex.p, false); SetSampler(1, gb6.tex.p, false);
            SetSampler(2, gb7.tex.p, false); SetSampler(3, gb8.tex.p, false);
            emitLights(spAl);
        }

        // === PASS 7: RayVolumetricFogPass (FogMap) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, fogMap.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* sp = GetShader("FullscreenVS", "VolumetricFogPS");
            if (!sp) return false;
            bindFS(sp, W, H);
            SetConstMat(sp->psCT.p, "MatAux0", viewInv);
            SetConstVec(sp->psCT.p, "Param0", 0.012f, 0.18f, 0.0f, 60.0f);
            SetConstVec(sp->psCT.p, "Param1", 0.55f, 0.65f, 0.78f, 0.6f);
            SetConstVec(sp->psCT.p, "Param2", sunDirW[0], sunDirW[1], sunDirW[2], 0.65f);
            SetConstVec(sp->psCT.p, "Param3", tanHalfX, tanHalfY, 0.0f, 0.0f);
            SetSampler(0, gb4.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 8: RayOutlinePass (OutlineMap) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, outlineMap.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(depthMain.p);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
            dev_->SetRenderState(D3DRS_ZENABLE, TRUE);
            dev_->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            dev_->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
            auto* sp = GetShader("OutlineVS", "OutlinePS");
            if (!sp) return false;
            bindMesh(sp, wSkin, view, proj, W, H);
            SetConstVec(sp->vsCT.p, "Param0", 0.12f, 0.08f, 0.10f, 0.045f);
            SetConstVec(sp->psCT.p, "Param0", 0.12f, 0.08f, 0.10f, 0.045f);
            SetConstVec(sp->psCT.p, "Param1", 0.90f, 0.0f, 0.0f, 0.0f);
            DrawMesh(sphere);
        }

        // === PASS 9: RaySunShadowPass (ShadowMapGen + BlurX + BlurY) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, shadowMap.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(nullptr);
            SetViewport(W, H);
            auto* sp = GetShader("FullscreenVS", "SunShadowGenPS");
            if (!sp) return false;
            bindFS(sp, W, H);
            SetConstMat(sp->psCT.p, "MatAux0", viewInv);
            SetConstMat(sp->psCT.p, "MatAux1", cascVP[0]);
            SetConstMat(sp->psCT.p, "MatAux2", cascVP[1]);
            SetConstMat(sp->psCT.p, "MatAux3", cascVP[2]);
            SetConstVec(sp->psCT.p, "Param0", 14.0f, 32.0f, 80.0f, 160.0f);
            SetConstVec(sp->psCT.p, "Param1", 1.0f / float(shadowRes), 0.0025f, 0.009f, 0.5f);
            SetConstVec(sp->psCT.p, "Param2", tanHalfX, tanHalfY, 0.0f, 0.0f);
            SetConstVec(sp->psCT.p, "Param3", sunDirV[0], sunDirV[1], sunDirV[2], 0.0f);
            SetSampler(0, pssm1.tex.p, false); SetSampler(1, pssm2.tex.p, false);
            SetSampler(2, pssm3.tex.p, false); SetSampler(3, pssm4.tex.p, false);
            SetSampler(4, gb2.tex.p, false); SetSampler(5, gb4.tex.p, false);
            DrawMesh(fsTri);

            auto* bSp = GetShader("FullscreenVS", "ShadowBilateralBlurPS");
            if (!bSp) return false;
            // Blur X -> shadowTemp
            dev_->SetRenderTarget(0, shadowTemp.surf.p);
            bindFS(bSp, W, H);
            SetConstVec(bSp->psCT.p, "Param0", 1.0f / float(W), 0.0f, 2.0f, 0.0f);
            SetSampler(0, shadowMap.tex.p, false); SetSampler(1, gb4.tex.p, false); SetSampler(2, gb2.tex.p, false);
            DrawMesh(fsTri);
            // Blur Y -> shadowMap
            dev_->SetRenderTarget(0, shadowMap.surf.p);
            bindFS(bSp, W, H);
            SetConstVec(bSp->psCT.p, "Param0", 0.0f, 1.0f / float(H), 2.0f, 0.0f);
            SetSampler(0, shadowTemp.tex.p, false); SetSampler(1, gb4.tex.p, false); SetSampler(2, gb2.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 10: RaySSDOPass (SSDO + BlurX + BlurY) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, ssdoMap.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* sp = GetShader("FullscreenVS", "SSDOPassPS");
            if (!sp) return false;
            bindFS(sp, W, H);
            SetConstVec(sp->psCT.p, "Param0", 0.35f, 0.06f, 2.2f, 2.5f);
            SetConstVec(sp->psCT.p, "Param1", tanHalfX, tanHalfY, 0.0f, 0.0f);
            SetSampler(0, gb2.tex.p, false); SetSampler(1, gb4.tex.p, false); SetSampler(2, ssaoVis.tex.p, false);
            DrawMesh(fsTri);

            auto* bSp = GetShader("FullscreenVS", "SSDOBilateralBlurPS");
            if (!bSp) return false;
            dev_->SetRenderTarget(0, ssdoTemp.surf.p);
            bindFS(bSp, W, H);
            SetConstVec(bSp->psCT.p, "Param0", 1.0f / float(W), 0.0f, 2.5f, 0.0f);
            SetSampler(0, ssdoMap.tex.p, false); SetSampler(1, gb4.tex.p, false);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, ssdoMap.surf.p);
            bindFS(bSp, W, H);
            SetConstVec(bSp->psCT.p, "Param0", 0.0f, 1.0f / float(H), 2.5f, 0.0f);
            SetSampler(0, ssdoTemp.tex.p, false); SetSampler(1, gb4.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 11: RayDeferredOpaquePass (ShadingMapTemp + ShadingMapTempSpecular) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, shadingTemp.surf.p);
            dev_->SetRenderTarget(1, shadingSpec.surf.p);
            clearMRT(2);
            SetViewport(W, H);
            auto* sp = GetShader("FullscreenVS", "DeferredOpaquePS");
            if (!sp) return false;
            bindFS(sp, W, H);
            SetConstVec(sp->psCT.p, "Param0", sunDirV[0], sunDirV[1], sunDirV[2], 2.2f);
            SetConstVec(sp->psCT.p, "Param1", 1.0f, 0.96f, 0.90f, 0.25f);
            SetConstVec(sp->psCT.p, "Param2", tanHalfX, tanHalfY, 1.2f, 1.0f); // splitSSSS=1
            SetConstVec(sp->psCT.p, "Param3", 0.02f, 0.02f, 0.04f, 0.0f);
            SetSampler(0, gb1.tex.p, false); SetSampler(1, gb2.tex.p, false);
            SetSampler(2, gb3.tex.p, false); SetSampler(3, gb4.tex.p, false);
            SetSampler(4, shadowMap.tex.p, false); SetSampler(5, ssdoMap.tex.p, false);
            SetSampler(6, envLight.tex.p, false);
            SetSampler(7, lightDiff.tex.p, false); SetSampler(8, lightSpec.tex.p, false);
            DrawMesh(fsTri);
        }

        // Save pre-SSSS deferred_opaque output before SSSS modifies shadingTemp
        if (wantSave("deferred_opaque")) {
            dev_->EndScene();
            SaveSurfaceRaw(shadingTemp, outDir / "deferred_opaque_diff.bin");
            SaveSurfaceRaw(shadingSpec, outDir / "deferred_opaque_spec.bin");
            dev_->BeginScene();
        }

        // === PASS 12: RaySSSSPass (Stencil -> BlurX -> BlurY -> AlbedoMod -> SpecAdd) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, shadingMap.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(depthMain.p);
            SetViewport(W, H);
            dev_->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);

            // Stencil mark
            dev_->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
            dev_->SetRenderState(D3DRS_STENCILENABLE, TRUE);
            dev_->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
            dev_->SetRenderState(D3DRS_STENCILREF, 1);
            dev_->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
            dev_->SetRenderState(D3DRS_STENCILWRITEMASK, 1);
            auto* stSp = GetShader("FullscreenVS", "SSSSStencilTestPS");
            if (!stSp) return false;
            bindFS(stSp, W, H);
            SetSampler(0, shadingTemp.tex.p, false);
            DrawMesh(fsTri);

            // Copy non-skin baseline + SSSSBlurX (stencil gated in Ray, full copy for non-skin)
            dev_->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
            dev_->SetRenderState(D3DRS_STENCILENABLE, FALSE);
            auto* blSp = GetShader("FullscreenVS", "SSSSBlurPS");
            if (!blSp) return false;
            dev_->SetRenderTarget(0, shadingMap.surf.p);
            bindFS(blSp, W, H);
            SetConstVec(blSp->psCT.p, "Param0", 1.0f / float(W), 0.0f, 18.0f, 4.0f);
            SetSampler(0, shadingTemp.tex.p, false);
            DrawMesh(fsTri);

            // SSSSBlurY -> shadingTemp
            dev_->SetRenderTarget(0, shadingTemp.surf.p);
            bindFS(blSp, W, H);
            SetConstVec(blSp->psCT.p, "Param0", 0.0f, 1.0f / float(H), 18.0f, 4.0f);
            SetSampler(0, shadingMap.tex.p, false);
            DrawMesh(fsTri);

            // Albedo Modulate (DESTCOLOR * ZERO)
            dev_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
            dev_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
            auto* albSp = GetShader("FullscreenVS", "SSSSAlbedoModulatePS");
            if (!albSp) return false;
            bindFS(albSp, W, H);
            SetSampler(0, gb1.tex.p, false);
            SetSampler(1, gb4.tex.p, false);
            DrawMesh(fsTri);

            // Specular Add (ONE + ONE)
            dev_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            dev_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            auto* spcSp = GetShader("FullscreenVS", "SSSSSpecularAddPS");
            if (!spcSp) return false;
            bindFS(spcSp, W, H);
            SetSampler(0, shadingSpec.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 13: RayDeferredTransparentPass (+ Outline composite) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, shadingMap.surf.p);
            clearMRT(1);
            dev_->SetDepthStencilSurface(nullptr);
            SetViewport(W, H);
            auto* sp = GetShader("FullscreenVS", "DeferredTransparentPS");
            if (!sp) return false;
            bindFS(sp, W, H);
            SetConstVec(sp->psCT.p, "Param0", sunDirV[0], sunDirV[1], sunDirV[2], 2.2f);
            SetConstVec(sp->psCT.p, "Param1", 1.0f, 0.96f, 0.90f, 0.0f);
            SetConstVec(sp->psCT.p, "Param2", tanHalfX, tanHalfY, 1.0f, 0.0f); // fogEnable=1
            SetSampler(0, gb5.tex.p, false); SetSampler(1, gb6.tex.p, false);
            SetSampler(2, gb7.tex.p, false); SetSampler(3, gb8.tex.p, false);
            SetSampler(4, gb3.tex.p, false); SetSampler(5, gb4.tex.p, false);
            SetSampler(6, shadingTemp.tex.p, false); SetSampler(7, scnMap.tex.p, false);
            SetSampler(8, shadowMap.tex.p, false); SetSampler(9, envLightAlpha.tex.p, false);
            SetSampler(10, lightAlpha.tex.p, false); SetSampler(11, fogMap.tex.p, true);
            DrawMesh(fsTri);

            // Outline composite into shadingMapCopy
            dev_->SetRenderTarget(0, shadingMapCopy.surf.p);
            auto* ocSp = GetShader("FullscreenVS", "OutlineCompositePS");
            if (!ocSp) return false;
            bindFS(ocSp, W, H);
            SetConstVec(ocSp->psCT.p, "Param0", 1.0f, 0.0f, 0.0f, 0.0f);
            SetSampler(0, shadingMap.tex.p, false);
            SetSampler(1, outlineMap.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 14: RaySSRPass (ConeTrace -> GaussianBlur X/Y -> Combine) ===
        {
            resetStates();
            dev_->SetRenderTarget(0, ssrRaw.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* trSp = GetShader("FullscreenVS", "SSRConeTracePS");
            if (!trSp) return false;
            bindFS(trSp, W, H);
            SetConstMat(trSp->psCT.p, "MatAux0", proj);
            SetConstVec(trSp->psCT.p, "Param0", 0.25f, 0.45f, 0.35f, 0.65f);
            SetConstVec(trSp->psCT.p, "Param1", tanHalfX, tanHalfY, 0.0f, 0.0f);
            SetSampler(0, shadingMapCopy.tex.p, true);
            SetSampler(1, gb1.tex.p, false); SetSampler(2, gb2.tex.p, false);
            SetSampler(3, gb3.tex.p, false); SetSampler(4, gb4.tex.p, false);
            DrawMesh(fsTri);

            auto* gbSp = GetShader("FullscreenVS", "GaussianBlurPS");
            if (!gbSp) return false;
            dev_->SetRenderTarget(0, ssrBlurX.surf.p);
            SetViewport(halfW, halfH);
            bindFS(gbSp, halfW, halfH);
            SetConstVec(gbSp->psCT.p, "Param0", 1.0f / float(halfW), 0.0f, 0.0f, 0.0f);
            SetSampler(0, ssrRaw.tex.p, true);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, ssrBlurY.surf.p);
            bindFS(gbSp, halfW, halfH);
            SetConstVec(gbSp->psCT.p, "Param0", 0.0f, 1.0f / float(halfH), 0.0f, 0.0f);
            SetSampler(0, ssrBlurX.tex.p, true);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, shadingMap.surf.p);
            SetViewport(W, H);
            auto* cbSp = GetShader("FullscreenVS", "SSRCombinePS");
            if (!cbSp) return false;
            bindFS(cbSp, W, H);
            SetSampler(0, shadingMapCopy.tex.p, false);
            SetSampler(1, ssrRaw.tex.p, true);
            SetSampler(2, ssrBlurY.tex.p, true);
            SetSampler(3, gb1.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 15: RayBokehDOFPass ===
        {
            resetStates();
            dev_->SetRenderTarget(0, bokehCoC.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* cocSp = GetShader("FullscreenVS", "BokehCoCPS");
            if (!cocSp) return false;
            bindFS(cocSp, W, H);
            SetConstVec(cocSp->psCT.p, "Param0", 9.0f, 4.0f, 1.0f, 50.0f);
            SetSampler(0, shadingMap.tex.p, false);
            SetSampler(1, gb4.tex.p, false);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, bokehHex0.surf.p);
            dev_->SetRenderTarget(1, bokehHex1.surf.p);
            auto* hex1Sp = GetShader("FullscreenVS", "BokehHexBlur1PS");
            if (!hex1Sp) return false;
            bindFS(hex1Sp, W, H);
            SetConstVec(hex1Sp->psCT.p, "Param0", 0.0f, 0.0f, 4.0f, 0.0f);
            SetSampler(0, bokehCoC.tex.p, true);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, bokehFinal.surf.p);
            clearMRT(1);
            auto* hexGSp = GetShader("FullscreenVS", "BokehHexGatherPS");
            if (!hexGSp) return false;
            bindFS(hexGSp, W, H);
            SetConstVec(hexGSp->psCT.p, "Param0", 0.0f, 0.0f, 4.0f, 0.0f);
            SetSampler(0, bokehCoC.tex.p, false);
            SetSampler(1, bokehHex0.tex.p, true);
            SetSampler(2, bokehHex1.tex.p, true);
            DrawMesh(fsTri);
        }

        // === PASS 16: RayEyeAdaptationPass ===
        {
            resetStates();
            dev_->SetRenderTarget(0, eyePrev.surf.p);
            clearMRT(1);
            SetViewport(1, 1);
            dev_->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);

            dev_->SetRenderTarget(0, eyeLum.surf.p);
            SetViewport(16, 16);
            auto* lumSp = GetShader("FullscreenVS", "EyeLogLumPS");
            if (!lumSp) return false;
            bindFS(lumSp, 16, 16);
            SetSampler(0, shadingMap.tex.p, true);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, eyeAdapt.surf.p);
            SetViewport(1, 1);
            auto* adSp = GetShader("FullscreenVS", "EyeAdaptPS");
            if (!adSp) return false;
            bindFS(adSp, 1, 1);
            SetConstVec(adSp->psCT.p, "Param0", 0.18f, 0.25f, 4.0f, 1.0f);
            SetSampler(0, eyeLum.tex.p, false);
            SetSampler(1, eyePrev.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 17: RayBloomGlarePass ===
        {
            resetStates();
            dev_->SetRenderTarget(0, glareBright.surf.p);
            clearMRT(1);
            SetViewport(halfW, halfH);
            auto* gdSp = GetShader("FullscreenVS", "GlareDetectionPS");
            if (!gdSp) return false;
            bindFS(gdSp, halfW, halfH);
            SetConstVec(gdSp->psCT.p, "Param0", 0.75f, 1.0f, 0.25f, 1.0f);
            SetSampler(0, shadingMap.tex.p, true);
            DrawMesh(fsTri);

            auto* gbSp = GetShader("FullscreenVS", "GaussianBlurPS");
            auto blurLevel = [&](RenderTarget& src, RenderTarget& dstX, RenderTarget& dstY, UINT bw, UINT bh) {
                dev_->SetRenderTarget(0, dstX.surf.p);
                SetViewport(bw, bh);
                bindFS(gbSp, bw, bh);
                SetConstVec(gbSp->psCT.p, "Param0", 1.0f / float(bw), 0.0f, 0.0f, 0.0f);
                SetSampler(0, src.tex.p, true);
                DrawMesh(fsTri);
                dev_->SetRenderTarget(0, dstY.surf.p);
                bindFS(gbSp, bw, bh);
                SetConstVec(gbSp->psCT.p, "Param0", 0.0f, 1.0f / float(bh), 0.0f, 0.0f);
                SetSampler(0, dstX.tex.p, true);
                DrawMesh(fsTri);
            };
            blurLevel(glareBright, bloom1X, bloom1Y, halfW, halfH);
            blurLevel(bloom1Y, bloom2X, bloom2Y, qtrW, qtrH);
            blurLevel(bloom2Y, bloom3X, bloom3Y, qtrW, qtrH);

            dev_->SetRenderTarget(0, streakMap.surf.p);
            SetViewport(qtrW, qtrH);
            auto* stSp = GetShader("FullscreenVS", "StarStreakPS");
            if (!stSp) return false;
            bindFS(stSp, qtrW, qtrH);
            SetConstVec(stSp->psCT.p, "Param0", 2.0f / float(qtrW), 0.0f, 0.85f, 0.0f);
            SetConstVec(stSp->psCT.p, "Param1", 0.9f, 0.95f, 1.0f, 1.0f);
            SetSampler(0, bloom2Y.tex.p, true);
            DrawMesh(fsTri);

            dev_->SetRenderTarget(0, bloomComp.surf.p);
            SetViewport(halfW, halfH);
            auto* gcSp = GetShader("FullscreenVS", "GhostGlareCompPS");
            if (!gcSp) return false;
            bindFS(gcSp, halfW, halfH);
            SetConstVec(gcSp->psCT.p, "Param0", 0.25f, 0.15f, 0.0f, 0.0f);
            SetConstVec(gcSp->psCT.p, "Param1", 1.0f, 1.0f, 1.0f, 1.0f);
            SetSampler(0, bloom1Y.tex.p, true);
            SetSampler(1, bloom2Y.tex.p, true);
            SetSampler(2, bloom3Y.tex.p, true);
            SetSampler(3, streakMap.tex.p, true);
            DrawMesh(fsTri);
        }

        // === PASS 18: RayTonemapColorGradingPass ===
        {
            resetStates();
            dev_->SetRenderTarget(0, tonemapLdr.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* tmSp = GetShader("FullscreenVS", "HDRTonemappingPS");
            if (!tmSp) return false;
            bindFS(tmSp, W, H);
            SetConstVec(tmSp->psCT.p, "Param0", 1.25f, 0.35f, 0.004f, 0.25f); // exposure, bloom, disp, vig
            SetConstVec(tmSp->psCT.p, "Param1", 1.0f, 1.05f, 1.0f, 4.0f);     // contrast, sat, gamma, Hejl2015
            SetConstVec(tmSp->psCT.p, "Param2", 6600.0f, 0.0f, 0.0f, 0.0f);   // kelvin
            SetConstVec(tmSp->psCT.p, "Param3", 0.0f, 0.0f, 0.0f, 0.0f);      // colorBal, autoExp=0
            SetSampler(0, shadingMap.tex.p, true);
            SetSampler(1, bloomComp.tex.p, true);
            SetSampler(2, eyeAdapt.tex.p, false);
            DrawMesh(fsTri);
        }

        // === PASS 19: RayAntiAliasingPass ===
        {
            resetStates();
            dev_->SetRenderTarget(0, finalAa.surf.p);
            clearMRT(1);
            SetViewport(W, H);
            auto* aaSp = GetShader("FullscreenVS", "AntiAliasingPS");
            if (!aaSp) return false;
            bindFS(aaSp, W, H);
            SetConstVec(aaSp->psCT.p, "Param0", 1.0f, 0.166f, 0.0333f, 0.0f); // FXAA
            SetConstVec(aaSp->psCT.p, "Param1", 0.0f, 0.0f, 0.0f, 0.0f);
            SetSampler(0, tonemapLdr.tex.p, true);
            SetSampler(1, tonemapLdr.tex.p, true);
            DrawMesh(fsTri);
        }

        dev_->EndScene();

        bool savedOk = true;
        if (wantSave("forward_base")) savedOk &= SaveSurfaceRaw(scnMap, outDir / "forward_base.bin");
        if (wantSave("gbuffer")) {
            savedOk &= SaveSurfaceRaw(gb1, outDir / "gbuffer1.bin");
            savedOk &= SaveSurfaceRaw(gb2, outDir / "gbuffer2.bin");
            savedOk &= SaveSurfaceRaw(gb3, outDir / "gbuffer3.bin");
            savedOk &= SaveSurfaceRaw(gb4, outDir / "gbuffer4.bin");
            savedOk &= SaveSurfaceRaw(gb5, outDir / "gbuffer5.bin");
            savedOk &= SaveSurfaceRaw(gb8, outDir / "gbuffer8.bin");
        }
        if (wantSave("pssm_cascade")) savedOk &= SaveSurfaceRaw(pssm1, outDir / "pssm1.bin");
        if (wantSave("ssao_visibility")) savedOk &= SaveSurfaceRaw(ssaoVis, outDir / "ssao_visibility.bin", true);
        if (wantSave("ibl_probe")) savedOk &= SaveSurfaceRaw(envLight, outDir / "ibl_probe.bin");
        if (wantSave("multi_light")) {
            savedOk &= SaveSurfaceRaw(lightDiff, outDir / "multi_light_diff.bin");
            savedOk &= SaveSurfaceRaw(lightSpec, outDir / "multi_light_spec.bin");
        }
        if (wantSave("volumetric_fog")) savedOk &= SaveSurfaceRaw(fogMap, outDir / "volumetric_fog.bin");
        if (wantSave("outline")) savedOk &= SaveSurfaceRaw(outlineMap, outDir / "outline.bin");
        if (wantSave("sun_shadow")) savedOk &= SaveSurfaceRaw(shadowMap, outDir / "sun_shadow.bin", true);
        if (wantSave("ssdo")) savedOk &= SaveSurfaceRaw(ssdoMap, outDir / "ssdo.bin");
        if (wantSave("ssss")) savedOk &= SaveSurfaceRaw(shadingTemp, outDir / "ssss.bin");
        if (wantSave("deferred_transparent")) savedOk &= SaveSurfaceRaw(shadingMapCopy, outDir / "deferred_transparent.bin");
        if (wantSave("ssr")) savedOk &= SaveSurfaceRaw(shadingMap, outDir / "ssr.bin");
        if (wantSave("bokeh_dof")) savedOk &= SaveSurfaceRaw(bokehFinal, outDir / "bokeh_dof.bin");
        if (wantSave("eye_adaptation")) savedOk &= SaveSurfaceRaw(eyeAdapt, outDir / "eye_adaptation.bin");
        if (wantSave("bloom_glare")) savedOk &= SaveSurfaceRaw(bloomComp, outDir / "bloom_glare.bin");
        if (wantSave("tonemap_grading")) savedOk &= SaveSurfaceRaw(tonemapLdr, outDir / "tonemap_grading.bin");
        if (wantSave("anti_aliasing") || wantSave("full_pipeline"))
            savedOk &= SaveSurfaceRaw(finalAa, outDir / "anti_aliasing.bin");

        return savedOk;
    }

private:
    bool CreateSolidOrCheckerTex(Com<IDirect3DTexture9>& tex, UINT w, UINT h, bool checker) {
        if (FAILED(dev_->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex.p, nullptr)))
            return false;
        D3DLOCKED_RECT lr{};
        if (FAILED(tex->LockRect(0, &lr, nullptr, 0)))
            return false;
        for (UINT y = 0; y < h; ++y) {
            auto* row = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(lr.pBits) + y * lr.Pitch);
            for (UINT x = 0; x < w; ++x) {
                if (!checker) {
                    row[x] = 0xFFFFFFFFu;
                } else {
                    bool hi = (((x >> 3) + (y >> 3)) & 1u) == 0;
                    row[x] = hi ? 0xFFE6E6E6u : 0xFF646C78u;
                }
            }
        }
        tex->UnlockRect(0);
        return true;
    }

    UINT w_ = 0, h_ = 0;
    HMODULE d3dx_ = nullptr;
    PFN_D3DXCompileShader compileFn_ = nullptr;
    HWND hwnd_ = nullptr;
    Com<IDirect3D9> d3d_;
    Com<IDirect3DDevice9> dev_;
    Com<IDirect3DVertexDeclaration9> vdecl_;
    Com<IDirect3DTexture9> whiteTex_, checkerTex_;
    std::string fullSource_;
    std::map<std::string, ShaderPair> shaders_;
};

} // namespace

int main(int argc, char** argv) {
    UINT width = 128, height = 96;
    std::string pass = "all";
    std::string outDir = "ray-dx9-out";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--width" && i + 1 < argc) width = (UINT)std::atoi(argv[++i]);
        else if (a == "--height" && i + 1 < argc) height = (UINT)std::atoi(argv[++i]);
        else if (a == "--pass" && i + 1 < argc) pass = argv[++i];
        else if (a == "--output" && i + 1 < argc) outDir = argv[++i];
    }
    DX9Oracle oracle;
    if (!oracle.Init(width, height)) {
        std::fprintf(stderr, "DX9Oracle Init failed\n");
        return 1;
    }
    if (!oracle.RunAll(outDir, pass)) {
        std::fprintf(stderr, "DX9Oracle RunAll failed\n");
        return 2;
    }
    std::printf("ray_dx9_ab_oracle OK: %ux%u pass=%s out=%s\n", width, height, pass.c_str(), outDir.c_str());
    return 0;
}
