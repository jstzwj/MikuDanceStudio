#include "anime_texture.h"
#include "texture_value.h"

#include <cmath>
#include <cstdio>
#include <cstdint>

namespace {
int failures = 0;

void Check(const mme::AnimationTimeline& animation, double time, int expected)
{
    int actual = animation.frameAt(time);
    if (actual != expected) {
        std::fprintf(stderr, "num_plays=%08x time=%.17g: frame %d, expected %d\n",
                     animation.plays, time, actual, expected);
        ++failures;
    }
}

template<typename Pixel>
void CheckPixel(D3DFORMAT format, const Pixel& pixel, D3DXVECTOR4 expected)
{
    D3DXVECTOR4 result;
    if (!mme::DecodeTextureValues(format, &pixel, sizeof(pixel), &result, 1) ||
        result.x != expected.x || result.y != expected.y ||
        result.z != expected.z || result.w != expected.w) {
        std::fprintf(stderr, "texture channel mismatch in format %d\n", format);
        ++failures;
    }
}

void CheckFormats()
{
    const unsigned rgb = 0x80402010;
    CheckPixel(D3DFMT_R8G8B8, rgb, {64/255.f, 32/255.f, 16/255.f, 0});
    CheckPixel(D3DFMT_A8R8G8B8, rgb, {64/255.f, 32/255.f, 16/255.f, 128/255.f});
    CheckPixel(D3DFMT_X8R8G8B8, rgb, {64/255.f, 32/255.f, 16/255.f, 0});
    CheckPixel(D3DFMT_A8B8G8R8, rgb, {16/255.f, 32/255.f, 64/255.f, 128/255.f});
    CheckPixel(D3DFMT_X8B8G8R8, rgb, {16/255.f, 32/255.f, 64/255.f, 0});
    CheckPixel(D3DFMT_R5G6B5, 0xf83f, {1, 1/63.f, 1, 0});
    CheckPixel(D3DFMT_X1R5G5B5, 0xfc21, {1, 1/31.f, 1/31.f, 0});
    CheckPixel(D3DFMT_A1R5G5B5, 0xfc21, {1, 1/31.f, 1/31.f, 1});
    CheckPixel(D3DFMT_A4R4G4B4, 0x8f12, {1, 1/15.f, 2/15.f, 8/15.f});
    CheckPixel(D3DFMT_X4R4G4B4, 0x8f12, {1, 1/15.f, 2/15.f, 0});
    CheckPixel(D3DFMT_R3G3B2, 0xe6, {1, 1/7.f, 2/3.f, 0});
    CheckPixel(D3DFMT_A8R3G3B2, 0x012300e6, {1, 1/7.f, 2/3.f, 291/255.f});
    CheckPixel(D3DFMT_A8, 0x80, {0, 0, 0, 128/255.f});
    const unsigned pixel = (2u << 30) | (769u << 20) | (513u << 10) | 257u;
    CheckPixel(D3DFMT_A2R10G10B10, pixel, {769/1023.f, 513/1023.f, 257/1023.f, 2/3.f});
    CheckPixel(D3DFMT_A2B10G10R10, pixel, {257/1023.f, 513/1023.f, 769/1023.f, 2/3.f});
    CheckPixel(D3DFMT_G16R16, 0x1234ffff, {1, 4660/65535.f, 0, 0});
    CheckPixel(D3DFMT_A16B16G16R16, 0xffff000200010000ull, {0, 1/65535.f, 2/65535.f, 1});
    CheckPixel(D3DFMT_R16F, 0xbc00, {-1, 0, 0, 0});
    CheckPixel(D3DFMT_G16R16F, 0x0001bc00, {-1, 0x1p-24f, 0, 0});
    CheckPixel(D3DFMT_A16B16G16R16F, 0x7c007bff0001bc00ull, {-1, 0x1p-24f, 65504, INFINITY});
    const float rgba[] = {1.5f, -3, 0.5f, 2};
    CheckPixel(D3DFMT_R32F, rgba, {1.5f, 0, 0, 0});
    CheckPixel(D3DFMT_G32R32F, rgba, {1.5f, -3, 0, 0});
    CheckPixel(D3DFMT_A32B32G32R32F, rgba, {1.5f, -3, 0.5f, 2});

    D3DXVECTOR4 out;
    const unsigned special = 0x7e008000;
    if (!mme::DecodeTextureValues(D3DFMT_G16R16F, &special, 4, &out, 1) ||
        !std::signbit(out.x) || !std::isnan(out.y) ||
        mme::DecodeTextureValues(D3DFMT_A8R3G3B2, &special, 2, &out, 1) ||
        !mme::DecodeTextureValues(D3DFMT_DXT1, &special, 4, &out, 1) || !std::isnan(out.y))
        ++failures;
}
}

int main()
{
    CheckFormats();
    for (unsigned int plays : {0u, 1u, 2u, 0x7fffffffu, 0x80000000u, 0xffffffffu}) {
        mme::AnimationTimeline animation{{0, .25, .75}, 1, plays};
        Check(animation, -1.0, 0);
        Check(animation, 0.0, 0);
        Check(animation, std::nextafter(0.25, 0.0), 0);
        Check(animation, 0.25, 1);
        Check(animation, std::nextafter(0.75, 0.0), 1);
        Check(animation, 0.75, 2);
        Check(animation, std::nextafter(1.0, 0.0), 2);
        Check(animation, 1.0, plays == 1 ? 2 : 0);
        Check(animation, 1.25, plays == 1 ? 2 : 1);
        Check(animation, 2.0, plays == 1 || plays == 2 ? 2 : 0);
        // Keep the quotient within int's range: the original converts to
        // signed int before its unsigned comparison (cvttsd2si then jb).
        Check(animation, 2147483646.25, plays == 1 || plays == 2 ? 2 : 1);
        Check(animation, 2147483647.0,
              plays == 1 || plays == 2 || plays == 0x7fffffffu ? 2 : 0);
        // Absolute-time seeking must also work backwards after a held frame.
        Check(animation, 0.25, 1);
    }
    return failures == 0 ? 0 : 1;
}
