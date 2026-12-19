#include "texture_value.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace mme {
namespace {

float HalfToFloat(unsigned short half)
{
    unsigned int sign = (half >> 15) & 1u;
    unsigned int exponent = (half >> 10) & 0x1Fu;
    unsigned int mantissa = half & 0x3FFu;
    unsigned int bits = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign << 31;
        } else {
            // Subnormal half -> normalized float.
            exponent = 127 - 15 + 1;
            while ((mantissa & 0x400u) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3FFu;
            bits = (sign << 31) | (exponent << 23) | (mantissa << 13);
        }
    } else if (exponent == 0x1F) {
        bits = (sign << 31) | 0x7F800000u | (mantissa << 13);
    } else {
        bits = (sign << 31) | ((exponent - 15 + 127) << 23) | (mantissa << 13);
    }
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

float unorm(unsigned value, unsigned mask)
{
    return static_cast<float>(value & mask) / static_cast<float>(mask);
}

template<class T>
T load(const uint8_t* pixel)
{
    T result;
    std::memcpy(&result, pixel, sizeof(result));
    return result;
}

} // namespace

bool DecodeTextureValues(D3DFORMAT format, const void* pixels, size_t bytes,
                         D3DXVECTOR4* values, UINT count)
{
    const auto decode = [&](size_t stride, auto convert) {
        if (count > bytes / stride)
            return false;
        auto pixel = static_cast<const uint8_t*>(pixels);
        for (UINT i = 0; i < count; ++i, pixel += stride)
            values[i] = convert(pixel);
        return true;
    };

    switch (format) {
    case D3DFMT_R8G8B8:
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
        return decode(format == D3DFMT_R8G8B8 ? 3 : 4, [=](const uint8_t* p) {
            return D3DXVECTOR4(p[2] / 255.f, p[1] / 255.f, p[0] / 255.f,
                               format == D3DFMT_A8R8G8B8 ? p[3] / 255.f : 0.f);
        });
    case D3DFMT_A8B8G8R8:
    case D3DFMT_X8B8G8R8:
        return decode(4, [=](const uint8_t* p) {
            return D3DXVECTOR4(p[0] / 255.f, p[1] / 255.f, p[2] / 255.f,
                               format == D3DFMT_A8B8G8R8 ? p[3] / 255.f : 0.f);
        });
    case D3DFMT_R5G6B5:
        return decode(2, [](const uint8_t* p) {
            unsigned v = load<uint16_t>(p);
            return D3DXVECTOR4(unorm(v >> 11, 31), unorm(v >> 5, 63), unorm(v, 31), 0);
        });
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
        return decode(2, [=](const uint8_t* p) {
            unsigned v = load<uint16_t>(p);
            return D3DXVECTOR4(unorm(v >> 10, 31), unorm(v >> 5, 31), unorm(v, 31),
                               format == D3DFMT_A1R5G5B5 ? unorm(v >> 15, 1) : 0.f);
        });
    case D3DFMT_A4R4G4B4:
    case D3DFMT_X4R4G4B4:
        return decode(2, [=](const uint8_t* p) {
            unsigned v = load<uint16_t>(p);
            return D3DXVECTOR4(unorm(v >> 8, 15), unorm(v >> 4, 15), unorm(v, 15),
                               format == D3DFMT_A4R4G4B4 ? unorm(v >> 12, 15) : 0.f);
        });
    case D3DFMT_R3G3B2:
    case D3DFMT_A8R3G3B2:
        // MMEffect reads A8R3G3B2 in DWORDs and takes alpha from the high word.
        return decode(format == D3DFMT_R3G3B2 ? 1 : 4, [=](const uint8_t* p) {
            return D3DXVECTOR4(unorm(*p >> 5, 7), unorm(*p >> 2, 7), unorm(*p, 3),
                               format == D3DFMT_A8R3G3B2 ? load<uint16_t>(p + 2) / 255.f : 0.f);
        });
    case D3DFMT_A8:
        return decode(1, [](const uint8_t* p) { return D3DXVECTOR4(0, 0, 0, *p / 255.f); });
    case D3DFMT_A2B10G10R10:
    case D3DFMT_A2R10G10B10:
        return decode(4, [=](const uint8_t* p) {
            unsigned v = load<uint32_t>(p);
            float lo = unorm(v, 1023), hi = unorm(v >> 20, 1023);
            if (format == D3DFMT_A2R10G10B10)
                std::swap(lo, hi);
            return D3DXVECTOR4(lo, unorm(v >> 10, 1023), hi, unorm(v >> 30, 3));
        });
    case D3DFMT_G16R16:
    case D3DFMT_A16B16G16R16:
    case D3DFMT_R16F:
    case D3DFMT_G16R16F:
    case D3DFMT_A16B16G16R16F: {
        const unsigned channels = format == D3DFMT_R16F ? 1 :
            (format == D3DFMT_G16R16 || format == D3DFMT_G16R16F) ? 2 : 4;
        const bool normalized = format == D3DFMT_G16R16 || format == D3DFMT_A16B16G16R16;
        return decode(2 * channels, [=](const uint8_t* p) {
            float result[4]{};
            for (unsigned c = 0; c < channels; ++c) {
                uint16_t v = load<uint16_t>(p + 2 * c);
                result[c] = normalized ? v / 65535.f : HalfToFloat(v);
            }
            return D3DXVECTOR4(result[0], result[1], result[2], result[3]);
        });
    }
    case D3DFMT_R32F:
    case D3DFMT_G32R32F:
    case D3DFMT_A32B32G32R32F: {
        const unsigned stride = format == D3DFMT_R32F ? 4 : format == D3DFMT_G32R32F ? 8 : 16;
        return decode(stride, [=](const uint8_t* p) {
            D3DXVECTOR4 result(0, 0, 0, 0);
            std::memcpy(&result, p, stride);
            return result;
        });
    }
    default:
        // An unsupported format leaves the previous values unchanged.
        return true;
    }
}

bool TextureValue::read(IDirect3DDevice9* device, ID3DXEffect* effect)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IDirect3DBaseTexture9> base;
    if (FAILED(effect->GetTexture(texture_, &base)) || !base || base->GetType() != D3DRTYPE_TEXTURE)
        return false;

    ComPtr<IDirect3DSurface9> source;
    auto* texture = static_cast<IDirect3DTexture9*>(base.Get());
    D3DSURFACE_DESC desc{};
    if (FAILED(texture->GetSurfaceLevel(0, &source)) || FAILED(source->GetDesc(&desc)))
        return false;
    if (desc.Pool == D3DPOOL_DEFAULT && desc.Usage == D3DUSAGE_RENDERTARGET) {
        // One system-memory surface per binding survives device resets.
        // A different render-target layout makes GetRenderTargetData fail.
        if (!staging_) {
            if (FAILED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format,
                                                          D3DPOOL_SYSTEMMEM, &staging_, nullptr)))
                return false;
        }
        if (FAILED(device->GetRenderTargetData(source.Get(), staging_.Get())))
            return false;
        source = staging_;
    }

    D3DLOCKED_RECT lock{};
    if (FAILED(source->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return false;
    // The original consumes one linear span, even when the driver pads rows.
    const UINT count = (std::min)(static_cast<UINT>(values_.size()), desc.Width * desc.Height);
    const bool ok = lock.Pitch > 0 && DecodeTextureValues(desc.Format, lock.pBits,
        static_cast<size_t>(lock.Pitch) * desc.Height, values_.data(), count);
    source->UnlockRect();
    return ok;
}

void TextureValue::update(IDirect3DDevice9* device, ID3DXEffect* effect)
{
    if (values_.empty())
        return;
    if (!read(device, effect))
        std::fill(values_.begin(), values_.end(), D3DXVECTOR4(0, 0, 0, 0));
    effect->SetVectorArray(param_, values_.data(), static_cast<UINT>(values_.size()));
}

} // namespace mme
