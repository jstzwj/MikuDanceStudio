#include "mmhack_state.h"

#include <algorithm>
#include <utility>

namespace {

int SharedToonIndex(const std::wstring& path)
{
    if (path.size() != 15 || _wcsnicmp(path.c_str(), L"data/", 5) != 0 ||
        path.compare(5, 4, L"toon") != 0 || path.compare(11, 4, L".bmp") != 0)
        return 0;
    if (path[9] == L'0' && path[10] >= L'1' && path[10] <= L'9')
        return path[10] - L'0';
    return path[9] == L'1' && path[10] == L'0' ? 10 : 0;
}

IDirect3DBaseTexture9* ResolveTexture(const std::wstring& key)
{
    auto it = g_mmh.texCache.find(key);
    return it == g_mmh.texCache.end() ? nullptr : it->second.resolve();
}

} // namespace

void MmhRecordTextureFile(std::wstring path, IDirect3DBaseTexture9* texture,
                          IDirect3DTexture9* const* toonSlots)
{
    std::replace(path.begin(), path.end(), L'\\', L'/');
    const int index = SharedToonIndex(path);
    if (index) {
        path.erase(0, 5);
        if (index == 1)
            g_mmh.texCache.try_emplace(L"", nullptr, toonSlots);
    }

    // Both failed and successful attempts claim the name. Keep the first
    // resolved object alive while the renderer replaces its own references.
    auto* source = index && toonSlots ? &toonSlots[index] : nullptr;
    g_mmh.texCache.try_emplace(std::move(path), texture, source);
}

IDirect3DBaseTexture9* MmhGetCurrentToonTexture()
{
    const auto* material = g_mmh.objects.material(g_mmh.draw.id, g_mmh.draw.subset);
    if (material && !material->toonPath.empty()) {
        auto it = g_mmh.texCache.find(material->toonPath);
        if (it != g_mmh.texCache.end()) {
            if (auto* texture = it->second.resolve())
                return texture;
            // Only a known but unresolved file falls back through toon10.
            if (auto* fallback = ResolveTexture(L"toon10.bmp"))
                return fallback;
        }
    }
    return ResolveTexture(L"");
}

const MmhTecDesc g_tecTable[MMH_TEC_COUNT] = {
    {"ColorRenderTec"},
    {"ZValuePlotTec"},
    {"BufferShadowTec"},
    {"BShadowTextureTec",       true},
    {"BShadowSphiaTec",         false, SphereSampler::Sphere},
    {"BShadowSphiaTextureTec",  true,  SphereSampler::Sphere},
    {"BShadowTexCd2Tec",        false, SphereSampler::Subtexture},
    {"BShadowTextureTexCd2Tec", true,  SphereSampler::Subtexture},
    {"DiffuseBufferShadowTec",  false, SphereSampler::None,   true},
    {"DiffuseBSTextureTec",     true,  SphereSampler::None,   true},
    {"DiffuseBSSphiaTec",       false, SphereSampler::Sphere, true},
    {"DiffuseBSSphiaTexTec",    true,  SphereSampler::Sphere, true},
};
