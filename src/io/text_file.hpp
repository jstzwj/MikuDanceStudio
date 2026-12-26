#pragma once

#include <cstdio>
#include <memory>

namespace mikudancestudio::files {
using TextFile = std::unique_ptr<FILE, decltype(&std::fclose)>;

inline TextFile OpenTextFile(const wchar_t* path, const wchar_t* mode) {
    FILE* file = nullptr;
    _wfopen_s(&file, path, mode);
    return TextFile(file, std::fclose);
}
} // namespace mikudancestudio::files
