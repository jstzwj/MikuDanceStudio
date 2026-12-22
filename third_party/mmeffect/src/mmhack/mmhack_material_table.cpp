#include "mmhack_state.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <io.h>
#include <memory>

namespace {

using Materials = std::vector<MmhMaterialEntry>;
using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

File Open(const std::filesystem::path& path)
{
    FILE* file = nullptr;
    _wfopen_s(&file, path.c_str(), L"rb");
    return File(file, std::fclose);
}

struct InvalidModel {};

std::wstring Decode(const char* bytes, int length, UINT codepage)
{
    if (!length)
        return {};
    const int size = MultiByteToWideChar(codepage, 0, bytes, length, nullptr, 0);
    if (!size)
        throw InvalidModel{};
    std::wstring text(size, L'\0');
    if (!MultiByteToWideChar(codepage, 0, bytes, length, text.data(), size))
        throw InvalidModel{};
    return text;
}

class ModelReader {
public:
    explicit ModelReader(FILE* file) : file_(file), remaining_(_filelengthi64(_fileno(file))) {}

    void read(void* dest, size_t size)
    {
        consume(size);
        if (std::fread(dest, 1, size, file_) != size)
            throw InvalidModel{};
    }

    template<class T> T read()
    {
        T value;
        read(&value, sizeof(value));
        return value;
    }

    void skip(std::int64_t bytes)
    {
        consume(bytes);
        if (_fseeki64(file_, bytes, SEEK_CUR))
            throw InvalidModel{};
    }

    std::int32_t count(int minBytes = 1)
    {
        const auto n = read<std::int32_t>();
        if (n < 0 || n > remaining_ / minBytes)
            throw InvalidModel{};
        return n;
    }

    int index(unsigned width)
    {
        switch (width) {
        case 1: return read<std::int8_t>();
        case 2: return read<std::int16_t>();
        case 4: return read<std::int32_t>();
        default: throw InvalidModel{};
        }
    }

    std::wstring text(bool utf8)
    {
        const int length = count();
        if (utf8) {
            std::string bytes(length, '\0');
            read(bytes.data(), bytes.size());
            return Decode(bytes.data(), length, CP_UTF8);
        }
        std::wstring value(length / sizeof(wchar_t), L'\0');
        read(value.data(), value.size() * sizeof(wchar_t));
        if (length % sizeof(wchar_t))
            skip(1);
        return value;
    }

private:
    void consume(std::int64_t size)
    {
        if (size < 0 || size > remaining_)
            throw InvalidModel{};
        remaining_ -= size;
    }

    FILE* file_;
    std::int64_t remaining_;
};

void ReadPmx(ModelReader& in, Materials& materials)
{
    in.skip(1); // fourth signature byte
    if (in.read<float>() >= 3.0f)
        throw InvalidModel{};
    const auto headerSize = in.read<BYTE>();
    const auto encoding = in.read<BYTE>();
    const auto extraUV = in.read<BYTE>();
    std::array<BYTE, 6> widths;
    in.read(widths.data(), widths.size());
    if (headerSize < 8 || encoding > 1)
        throw InvalidModel{};
    in.skip(headerSize - 8);
    for (auto width : widths)
        if (width != 1 && width != 2 && width != 4)
            throw InvalidModel{};
    const auto vertex = widths[0], texture = widths[1], bone = widths[3];
    for (int i = 0; i < 4; ++i)
        in.skip(in.count()); // model names and comments

    const int vertices = in.count();
    for (int i = 0; i < vertices; ++i) {
        in.skip(32 + extraUV * 16);
        switch (in.read<BYTE>()) {
        case 0: in.skip(bone); break;           // BDEF1
        case 1: in.skip(2 * bone + 4); break;   // BDEF2
        case 2: in.skip(4 * bone + 16); break;  // BDEF4
        case 3: in.skip(2 * bone + 40); break;  // SDEF
        default: throw InvalidModel{};
        }
        in.skip(4); // edge scale
    }
    in.skip(std::int64_t(vertex) * in.count());
    const auto textureCount = in.count(4);
    std::vector<std::wstring> textures;
    for (int i = 0; i < textureCount; ++i)
        textures.push_back(in.text(encoding != 0));

    const auto count = in.count();
    for (int i = 0; i < count; ++i) {
        MmhMaterialEntry material;
        material.japaneseName = in.text(encoding != 0);
        material.englishName = in.text(encoding != 0);
        in.skip(65); // lighting, draw flags and edge
        in.skip(texture * 2 + 1);
        if (!in.read<BYTE>()) {
            const int toon = in.index(texture);
            if (toon >= 0 && toon < textureCount)
                material.toonPath = textures[toon];
        } else {
            const auto shared = in.read<BYTE>();
            if (shared < 10) {
                wchar_t name[16];
                swprintf_s(name, L"toon%02d.bmp", shared + 1);
                material.toonPath = name;
            }
        }
        in.skip(in.count()); // memo
        in.skip(4);
        materials.push_back(std::move(material));
    }
}

// PMD stores material names in an optional companion file. Empty lines
// reserve an index, and the same name serves both interface languages.
void ReadMaterialNames(std::filesystem::path model, Materials& materials)
{
    auto file = Open(model.replace_extension(L".txt"));
    if (!file)
        return;
    char bom[3];
    const bool utf8 = std::fread(bom, 1, sizeof bom, file.get()) == sizeof bom &&
                      std::memcmp(bom, "\xEF\xBB\xBF", sizeof bom) == 0;
    if (!utf8)
        std::rewind(file.get());
    char line[1024];
    for (auto& material : materials) {
        if (!std::fgets(line, sizeof line, file.get()))
            break;
        const auto length = static_cast<int>(std::strcspn(line, "\r\n"));
        material.japaneseName = Decode(line, length, utf8 ? CP_UTF8 : CP_ACP);
        material.englishName = material.japaneseName;
    }
}

void ReadPmd(ModelReader& in, const std::filesystem::path& path, Materials& materials)
{
    if (in.read<float>() != 1.0f)
        throw InvalidModel{};
    in.skip(20 + 256); // name and comment
    in.skip(38LL * in.count());
    in.skip(2LL * in.count());

    std::vector<BYTE> indices(in.count(70));
    for (auto& toon : indices) {
        in.skip(44);
        toon = in.read<BYTE>();
        in.skip(25);
    }
    const auto bones = in.read<WORD>();
    in.skip(39 * bones);
    const auto chains = in.read<WORD>();
    for (int i = 0; i < chains; ++i) {
        in.skip(4);
        in.skip(6 + 2 * in.read<BYTE>());
    }
    const auto morphs = in.read<WORD>();
    for (int i = 0; i < morphs; ++i) {
        in.skip(20);
        in.skip(1 + 16LL * in.count());
    }
    in.skip(2 * in.read<BYTE>());
    const auto groups = in.read<BYTE>();
    in.skip(50 * groups);
    in.skip(3LL * in.count());
    if (in.read<BYTE>()) {
        in.skip(20 + 256);
        in.skip(20 * bones);
        if (morphs)
            in.skip(20 * (morphs - 1)); // base morph has no English name
        in.skip(50 * groups);
    }
    std::array<std::wstring, 10> toons;
    for (auto& name : toons) {
        char raw[100];
        in.read(raw, sizeof raw);
        name = Decode(raw, static_cast<int>(strnlen(raw, sizeof raw)), CP_ACP);
    }
    materials.resize(indices.size());
    for (size_t i = 0; i < indices.size(); ++i)
        if (indices[i] < toons.size())
            materials[i].toonPath = toons[indices[i]];
    ReadMaterialNames(path, materials);
}

bool BuiltInToon(const std::wstring& name)
{
    return name.size() == 10 && name.compare(0, 4, L"toon") == 0 && name.compare(6, 4, L".bmp") == 0 &&
           ((name[4] == L'0' && name[5] >= L'1' && name[5] <= L'9') ||
            (name[4] == L'1' && name[5] == L'0'));
}

} // namespace

std::vector<MmhMaterialEntry> MmhReadMaterials(const wchar_t* filename)
{
    const std::filesystem::path model(filename);
    auto file = Open(model);
    if (!file)
        return {};
    Materials materials;
    try {
        ModelReader in(file.get());
        char magic[3];
        in.read(magic, sizeof magic);
        if (!_strnicmp(magic, "Pmd", 3))
            ReadPmd(in, model, materials);
        else if (!_strnicmp(magic, "PMX", 3))
            ReadPmx(in, materials);
        else
            return {};
    } catch (const InvalidModel&) {
        // A truncated model can still supply names for complete material records.
        return materials;
    }

    auto directory = model.parent_path().wstring();
    if (!directory.empty() && directory.find_last_of(L":/\\") != directory.size() - 1)
        directory += L'/';
    for (auto& material : materials) {
        auto& toon = material.toonPath;
        if (toon.empty() || BuiltInToon(toon))
            continue;
        // Texture lookup uses the model directory prefix even for a rooted name.
        if (!directory.empty() && (toon.front() == L'/' || toon.front() == L'\\') &&
            (directory.back() == L'/' || directory.back() == L'\\'))
            toon.erase(0, 1);
        toon.insert(0, directory);
        std::replace(toon.begin(), toon.end(), L'\\', L'/');
    }
    return materials;
}
