#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>

#include "capture.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"

namespace mikudancestudio::capture {
namespace {

// Each input pixel spans inputWeight units. Each output covers outputWeight
// units. Accumulate each overlap once and truncate each channel after each pass.
class BoxFilter {
    int inputWeight;
    int outputWeight;
    int count;

public:
    BoxFilter(int source, int target) : count(target) {
        const int divisor = std::gcd(source, target);
        inputWeight = target / divisor;
        outputWeight = source / divisor;
    }

    void Apply(BYTE* line, std::ptrdiff_t stride, int first, int limit) const {
        int index = first;
        int remaining = inputWeight;
        for (int dst = 0; dst < count; ++dst) {
            unsigned sums[4]{};
            int needed = outputWeight;
            while (needed) {
                const int weight = std::min(remaining, needed);
                if (index < limit) {
                    const BYTE* pixel = line + index * stride;
                    for (int c = 0; c < 4; ++c)
                        sums[c] += pixel[c] * weight;
                }
                needed -= weight;
                remaining -= weight;
                if (!remaining) {
                    ++index;
                    remaining = inputWeight;
                }
            }
            BYTE* pixel = line + dst * stride;
            for (int c = 0; c < 4; ++c)
                pixel[c] = static_cast<BYTE>(sums[c] / outputWeight);
        }
    }
};

void Filter(const D3DLOCKED_RECT& lock, int width, int height, int outWidth, int outHeight) {
    auto* pixels = static_cast<BYTE*>(lock.pBits);
    const std::ptrdiff_t pitch = lock.Pitch;
    const BoxFilter horizontal(width, outWidth);
    const BoxFilter vertical(height, outHeight);
    for (int y = 0; y < height; ++y) {
        // MMD carries the horizontal phase across rows. From row two onward
        // the first sample is pixel 1, and the last can reach the next row.
        // Treat padding and the end of the allocation as transparent black.
        const bool nextPixel = pitch == width * 4 && y + 1 < height;
        horizontal.Apply(pixels + y * pitch, 4, y == 0 ? 0 : 1, width + nextPixel);
    }
    for (int x = 0; x < outWidth; ++x)
        vertical.Apply(pixels + x * 4, pitch, 0, height);
}

} // namespace

bool Downsample(MMDApp& app) {
    auto& renderer = *app.Renderer();
    auto* device = renderer.device;
    const int width = renderer.screenWidth;
    const int height = renderer.screenHeight;
    const RECT output{0, 0, app.RenderWidth(), app.RenderHeight()};
    if (!device || !renderer.captureSurface || output.right <= 0 || output.bottom <= 0 ||
        width < output.right || height < output.bottom ||
        (renderer.backbufferFormat != D3DFMT_A8R8G8B8 &&
         renderer.backbufferFormat != D3DFMT_X8R8G8B8))
        return false;

    auto* destination = BackBuffer(renderer);
    if (!destination)
        return false;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
    if (FAILED(device->CreateOffscreenPlainSurface(width, height, renderer.backbufferFormat,
                                                   D3DPOOL_SYSTEMMEM, &surface, nullptr)))
        return false;
    mme::PreRenderTargetCopy(&app, device, renderer.captureSurface);
    if (FAILED(device->GetRenderTargetData(renderer.captureSurface, surface.Get())))
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(surface->LockRect(&lock, nullptr, 0)))
        return false;
    const bool valid = lock.pBits && lock.Pitch / 4 >= width;
    if (valid)
        Filter(lock, width, height, output.right, output.bottom);
    if (FAILED(surface->UnlockRect()) || !valid)
        return false;
    const POINT origin{};
    return SUCCEEDED(device->UpdateSurface(surface.Get(), &output, destination, &origin));
}

} // namespace mikudancestudio::capture
