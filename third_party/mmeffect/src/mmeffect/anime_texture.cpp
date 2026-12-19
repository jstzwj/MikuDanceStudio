#include "anime_texture.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <utility>
#include <io.h>

#include "mme_util.h"

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <gdiplus.h>

namespace mme {

int AnimationTimeline::frameAt(double time) const
{
    if (starts.empty() || !(time >= 0) || duration <= 0)
        return 0;

    // The player truncates to a signed 32-bit loop index before comparing
    // with the unsigned play count. Overflow produces INT_MIN on both CPUs.
    const double cycles = time / duration;
    const int completed = cycles < 2147483648.0 ? static_cast<int>(cycles) : INT_MIN;
    if (plays && static_cast<unsigned>(completed) >= plays)
        return static_cast<int>(starts.size()) - 1;

    const auto next = std::upper_bound(starts.begin(), starts.end(), time - completed * duration);
    return next == starts.begin() ? 0 : static_cast<int>(next - starts.begin() - 1);
}

void AnimatedTexture::setFrame(double time)
{
    const int frame = timeline_.frameAt(time);
    if (frame != frame_) {
        frame_ = frame;
        if (upload_)
            drawFrame(frame, upload_.Get());
    }
}

void AnimatedTexture::onLostDevice()
{
    upload_.Reset();
    frame_ = -1;
}

HRESULT AnimatedTexture::createUpload(IDirect3DDevice9* device, IDirect3DTexture9** texture)
{
    return D3DXCreateTexture(device, width_, height_, 1, D3DUSAGE_DYNAMIC,
                             D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, texture);
}

HRESULT AnimatedTexture::onResetDevice(IDirect3DDevice9* device)
{
    onLostDevice();
    return createUpload(device, upload_.GetAddressOf());
}

void AnimationBinding::bind(ID3DXEffect* effect, double timeline) const
{
    if (seek) {
        float value = 0;
        effect->GetFloatArray(seek, &value, 1);
        timeline = value;
    }
    animation->setFrame((timeline - offset) * speed);
    effect->SetTexture(param, animation->texture());
}

namespace {

using namespace Gdiplus;
using namespace Gdiplus::DllExports;
using Microsoft::WRL::ComPtr;

struct DisposeImage {
    void operator()(GpImage* image) const { GdipDisposeImage(image); }
};
using ImagePtr = std::unique_ptr<GpImage, DisposeImage>;
using GraphicsPtr = std::unique_ptr<GpGraphics, decltype(&GdipDeleteGraphics)>;

GraphicsPtr graphicsFor(GpImage* image)
{
    GpGraphics* graphics = nullptr;
    GdipGetImageGraphicsContext(image, &graphics);
    return GraphicsPtr(graphics, GdipDeleteGraphics);
}

template<class Paint>
bool paintTexture(IDirect3DTexture9* texture, UINT width, UINT height, Paint paint)
{
    D3DLOCKED_RECT lock{};
    if (FAILED(texture->LockRect(0, &lock, nullptr, 0)))
        return false;

    bool drawn = false;
    GpBitmap* bitmap = nullptr;
    if (GdipCreateBitmapFromScan0(width, height, lock.Pitch, PixelFormat32bppARGB,
                                  static_cast<BYTE*>(lock.pBits), &bitmap) == Ok && bitmap) {
        ImagePtr surface(bitmap);
        if (auto graphics = graphicsFor(surface.get())) {
            GdipSetCompositingMode(graphics.get(), CompositingModeSourceCopy);
            drawn = paint(graphics.get());
            GdipFlush(graphics.get(), FlushIntentionFlush);
        }
    }
    return SUCCEEDED(texture->UnlockRect(0)) && drawn;
}

std::string openError(const std::string& path)
{
    return "failed to open '" + path + "'\n";
}

std::string stillImage(const std::string& path)
{
    return "failed to open '" + path + "': source image must be animated\n";
}

std::string loadError(const std::string& path)
{
    return "failed to load '" + path + "'\n";
}

using PropertyPtr = std::unique_ptr<PropertyItem, decltype(&GdipFree)>;

PropertyPtr readProperty(GpImage* image, PROPID tag)
{
    UINT bytes = 0;
    PropertyPtr item(nullptr, GdipFree);
    if (GdipGetPropertyItemSize(image, tag, &bytes) == Ok && bytes >= sizeof(PropertyItem)) {
        item.reset(static_cast<PropertyItem*>(GdipAlloc(bytes)));
        if (item && (GdipGetPropertyItem(image, tag, bytes, item.get()) != Ok || !item->value))
            item.reset();
    }
    return item;
}

class GifTexture final : public AnimatedTexture {
public:
    std::string open(IDirect3DDevice9* device, const std::string& path)
    {
        GpImage* image = nullptr;
        if (GdipLoadImageFromFile(MmeAnsiToWide(path.c_str()).c_str(), &image) != Ok || !image)
            return openError(path);
        image_.reset(image);
        GUID dimension{};
        UINT count = 0;
        if (GdipImageGetFrameDimensionsList(image, &dimension, 1) != Ok ||
            GdipGetImageWidth(image, &width_) != Ok || GdipGetImageHeight(image, &height_) != Ok)
            return openError(path);
        if (GdipImageGetFrameCount(image, &dimension, &count) != Ok || count <= 1)
            return stillImage(path);

        auto loop = readProperty(image, PropertyTagLoopCount);
        if (loop && loop->length >= sizeof(USHORT)) {
            const auto plays = *static_cast<const USHORT*>(loop->value);
            timeline_.plays = plays == 0xffff ? 0 : plays;
        }

        // GIF delays use centiseconds. Zero delays use the MMD frame rate.
        auto delays = readProperty(image, PropertyTagFrameDelay);
        const auto size = delays ? delays->length / sizeof(UINT) : 0;
        unsigned milliseconds = 0, defaults = 0;
        auto seconds = [&] { return defaults / 30.0 + milliseconds / 1000.0; };
        timeline_.starts.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            timeline_.starts.push_back(seconds());
            const auto delay = i < size ? static_cast<const UINT*>(delays->value)[i] : 0;
            if (delay)
                milliseconds += 10 * delay;
            else
                ++defaults;
        }
        timeline_.duration = seconds();
        return SUCCEEDED(onResetDevice(device)) ? std::string{} : loadError(path);
    }

private:
    void drawFrame(unsigned index, IDirect3DTexture9* target) override
    {
        if (GdipImageSelectActiveFrame(image_.get(), &FrameDimensionTime, index) == Ok)
            paintTexture(target, width_, height_, [&](GpGraphics* graphics) {
                return GdipDrawImageI(graphics, image_.get(), 0, 0) == Ok;
            });
    }

    ImagePtr image_;
};

using Byte = unsigned char;
using Bytes = std::vector<Byte>;
constexpr std::array<Byte, 8> pngSignature{137, 'P', 'N', 'G', 13, 10, 26, 10};

unsigned read32(const Byte* data)
{
    return (unsigned(data[0]) << 24) | (unsigned(data[1]) << 16) |
           (unsigned(data[2]) << 8) | unsigned(data[3]);
}

unsigned read16(const Byte* data)
{
    return (unsigned(data[0]) << 8) | data[1];
}

void store32(Byte* data, unsigned value)
{
    data[0] = static_cast<Byte>(value >> 24);
    data[1] = static_cast<Byte>(value >> 16);
    data[2] = static_cast<Byte>(value >> 8);
    data[3] = static_cast<Byte>(value);
}

struct PngChunk {
    char name[5]{};
    Bytes data;
};

struct PngFrame {
    long long position;
    unsigned width, height, x, y;
    unsigned numerator, denominator;
    Byte dispose, blend;
};

AnimationTimeline pngTimeline(const std::vector<PngFrame>& frames, UINT plays)
{
    AnimationTimeline timeline;
    timeline.plays = plays;
    timeline.starts.reserve(frames.size());

    // Keep exact fractions while there is space for one more 16-bit factor.
    // The floating sum includes all prior delays when we switch to it.
    uint64_t numerator = 0, denominator = 1;
    double elapsed = 0;
    bool exact = true;
    auto seconds = [&] { return exact ? double(numerator) / denominator : elapsed; };
    for (const auto& frame : frames) {
        timeline.starts.push_back(seconds());
        const unsigned num = frame.numerator ? frame.numerator : 1;
        const unsigned den = !frame.numerator ? 30 : frame.denominator ? frame.denominator : 100;
        elapsed += double(num) / den;
        if (exact) {
            const auto common = std::gcd(denominator, uint64_t(den));
            numerator = numerator * (den / common) + num * (denominator / common);
            denominator *= den / common;
            exact = ((numerator | denominator) >> 48) == 0;
        }
    }
    timeline.duration = seconds();
    return timeline;
}

// GDI+ expects a standalone PNG. The patched IHDR and the fdAT payloads
// converted to IDAT need new checksums, including the final empty IEND.
class PngStream {
public:
    bool begin()
    {
        return SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream_)) &&
               write(pngSignature.data(), pngSignature.size());
    }

    bool chunk(const char* name, const Byte* data, UINT size)
    {
        Byte length[4], checksum[4];
        store32(length, size);
        auto crc = update(0xffffffffu, reinterpret_cast<const Byte*>(name), 4);
        store32(checksum, ~update(crc, data, size));
        return write(length, 4) && write(name, 4) && (!size || write(data, size)) && write(checksum, 4);
    }

    ImagePtr decode()
    {
        GpImage* image = nullptr;
        if (!chunk("IEND", nullptr, 0) || FAILED(stream_->Seek({}, STREAM_SEEK_SET, nullptr)) ||
            GdipLoadImageFromStreamICM(stream_.Get(), &image) != Ok)
            return {};
        return ImagePtr(image);
    }

private:
    static uint32_t update(uint32_t crc, const Byte* bytes, UINT size)
    {
        static constexpr auto table = [] {
            std::array<uint32_t, 256> values{};
            for (unsigned i = 0; i < values.size(); ++i) {
                auto v = i;
                for (int bit = 0; bit < 8; ++bit)
                    v = (v >> 1) ^ (v & 1 ? 0xedb88320u : 0);
                values[i] = v;
            }
            return values;
        }();
        for (UINT i = 0; i < size; ++i)
            crc = table[(crc ^ bytes[i]) & 255] ^ (crc >> 8);
        return crc;
    }

    bool write(const void* data, ULONG size)
    {
        ULONG written = 0;
        return stream_->Write(data, size, &written) == S_OK && written == size;
    }

    ComPtr<IStream> stream_;
};

class PngTexture final : public AnimatedTexture {
public:
    std::string open(IDirect3DDevice9* device, const std::string& path)
    {
        FILE* file = nullptr;
        if (fopen_s(&file, path.c_str(), "rb") != 0)
            return openError(path);
        file_.reset(file);
        length_ = _filelengthi64(_fileno(file));
        if (!readFrames())
            return openError(path);
        if (frames_.empty())
            return stillImage(path);

        GpBitmap* bitmap = nullptr;
        if (GdipCreateBitmapFromScan0(width_, height_, 0, PixelFormat32bppARGB, nullptr, &bitmap) != Ok ||
            !bitmap)
            return openError(path);
        canvas_.reset(bitmap);
        if (auto graphics = graphicsFor(bitmap))
            GdipGraphicsClear(graphics.get(), 0);

        constexpr uint64_t maxPreload = 10 * 1024 * 1024;
        if (uint64_t(width_) * height_ > maxPreload / 4 / frames_.size())
            return SUCCEEDED(onResetDevice(device)) ? std::string{} : loadError(path);

        for (const auto& frame : frames_) {
            Texture texture;
            if (FAILED(D3DXCreateTexture(device, width_, height_, 1, 0, D3DFMT_A8R8G8B8,
                                         D3DPOOL_MANAGED, &texture)) ||
                !texture || !decode(frame, texture.Get()))
                return openError(path);
            preloaded_.push_back(std::move(texture));
        }
        return {};
    }

    IDirect3DBaseTexture9* texture() const override
    {
        if (preloaded_.empty())
            return AnimatedTexture::texture();
        return preloaded_[currentFrame() < 0 ? 0 : currentFrame()].Get();
    }

private:
    bool nextChunk(PngChunk& chunk, bool skipPixels)
    {
        Byte header[8];
        if (fread(header, sizeof(header), 1, file_.get()) != 1)
            return false;
        const auto length = read32(header);
        const auto pos = _ftelli64(file_.get());
        if (pos < 0 || length > INT_MAX || length_ - pos < int64_t(length) + 4)
            return false;
        std::memcpy(chunk.name, header + 4, 4);
        if (skipPixels && (!strcmp(chunk.name, "IDAT") || !strcmp(chunk.name, "fdAT")))
            return _fseeki64(file_.get(), int64_t(length) + 4, SEEK_CUR) == 0;
        chunk.data.resize(length);
        return (!length || fread(chunk.data.data(), length, 1, file_.get()) == 1) &&
               _fseeki64(file_.get(), 4, SEEK_CUR) == 0;
    }

    bool readFrames()
    {
        std::array<Byte, 8> signature{};
        if (fread(signature.data(), signature.size(), 1, file_.get()) != 1 || signature != pngSignature)
            return false;
        unsigned count = 0, plays = 0;
        PngChunk chunk;
        while (nextChunk(chunk, true)) {
            const auto* data = chunk.data.data();
            const auto size = chunk.data.size();
            if (!strcmp(chunk.name, "IEND")) {
                if (!width_ || !height_ || frames_.size() != count)
                    return false;
                timeline_ = pngTimeline(frames_, plays);
                return true;
            }
            if (!strcmp(chunk.name, "IDAT") || !strcmp(chunk.name, "fdAT"))
                continue;
            if (!strcmp(chunk.name, "acTL")) {
                if (size != 8)
                    return false;
                count = read32(data);
                plays = read32(data + 4);
            } else if (!strcmp(chunk.name, "fcTL")) {
                if (size != 26)
                    return false;
                PngFrame frame{_ftelli64(file_.get()), read32(data + 4), read32(data + 8),
                               read32(data + 12), read32(data + 16), read16(data + 20),
                               read16(data + 22), data[24], data[25]};
                if (!frame.width || !frame.height || frame.width > width_ || frame.height > height_ ||
                    frame.x > width_ - frame.width || frame.y > height_ - frame.height)
                    return false;
                frames_.push_back(frame);
            } else {
                if (!strcmp(chunk.name, "IHDR")) {
                    if (size != 13 || !headers_.empty())
                        return false;
                    width_ = read32(data);
                    height_ = read32(data + 4);
                    if (width_ > INT_MAX || height_ > INT_MAX)
                        return false;
                }
                headers_.push_back(std::move(chunk));
            }
        }
        return false;
    }

    bool writeFrame(PngStream& stream, const PngFrame& frame)
    {
        if (!stream.begin() || _fseeki64(file_.get(), frame.position, SEEK_SET) != 0)
            return false;
        auto* header = headers_.front().data.data();
        store32(header, frame.width);
        store32(header + 4, frame.height);
        for (const auto& chunk : headers_)
            if (!stream.chunk(chunk.name, chunk.data.data(), static_cast<UINT>(chunk.data.size())))
                return false;

        PngChunk chunk;
        while (nextChunk(chunk, false)) {
            if (!strcmp(chunk.name, "fcTL") || !strcmp(chunk.name, "IEND"))
                return true;
            const bool delta = !strcmp(chunk.name, "fdAT");
            if (!delta && strcmp(chunk.name, "IDAT"))
                continue;
            const unsigned skip = delta ? 4 : 0;
            const auto size = static_cast<UINT>(chunk.data.size());
            if (size <= skip || !stream.chunk("IDAT", chunk.data.data() + skip, size - skip))
                return false;
        }
        return false;
    }

    bool decode(const PngFrame& frame, IDirect3DTexture9* target)
    {
        PngStream stream;
        if (!writeFrame(stream, frame))
            return false;
        auto tile = stream.decode();
        auto canvas = graphicsFor(canvas_.get());
        if (!tile || !canvas)
            return false;
        if (&frame == &frames_.front())
            GdipGraphicsClear(canvas.get(), 0);

        const auto composite = [&](GpGraphics* graphics) {
            GdipSetCompositingMode(graphics, frame.blend == 1 ? CompositingModeSourceOver
                                                              : CompositingModeSourceCopy);
            return GdipDrawImageI(graphics, tile.get(), frame.x, frame.y) == Ok;
        };
        // Restore-previous tiles affect the presented image only.
        const bool restorePrevious = frame.dispose == 2;
        if (!restorePrevious && !composite(canvas.get()))
            return false;
        const bool drawn = paintTexture(target, width_, height_, [&](GpGraphics* output) {
            return GdipDrawImageI(output, canvas_.get(), 0, 0) == Ok &&
                   (!restorePrevious || composite(output));
        });
        if (frame.dispose == 1) {
            GpSolidFill* fill = nullptr;
            GdipSetCompositingMode(canvas.get(), CompositingModeSourceCopy);
            if (GdipCreateSolidFill(0, &fill) == Ok && fill) {
                GdipFillRectangleI(canvas.get(), fill, frame.x, frame.y, frame.width, frame.height);
                GdipDeleteBrush(fill);
            }
        }
        return drawn;
    }

    void drawFrame(unsigned index, IDirect3DTexture9* target) override
    {
        if (preloaded_.empty())
            decode(frames_[index], target);
    }

    std::unique_ptr<FILE, decltype(&fclose)> file_{nullptr, fclose};
    long long length_ = 0;
    ImagePtr canvas_;
    std::vector<PngChunk> headers_;
    std::vector<PngFrame> frames_;
    std::vector<Texture> preloaded_;
};

} // namespace

std::unique_ptr<AnimatedTexture> AnimatedTexture::load(IDirect3DDevice9* device, const std::string& path,
                                                      std::string& error)
{
    if (path.size() >= 4 && !_stricmp(path.c_str() + path.size() - 4, ".png")) {
        auto image = std::make_unique<PngTexture>();
        error = image->open(device, path);
        if (error.empty())
            return image;
    } else {
        auto image = std::make_unique<GifTexture>();
        error = image->open(device, path);
        if (error.empty())
            return image;
    }
    return {};
}

} // namespace mme
