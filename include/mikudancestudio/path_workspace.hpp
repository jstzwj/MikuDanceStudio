#pragma once

#include <cstddef>

namespace mikudancestudio {

struct PathResolutionWorkspace {
    wchar_t projectDirectory[256];
    wchar_t executableDirectory[256];
    wchar_t selectedDirectory[1000];
    wchar_t resolvedPath[256];
};

static_assert(offsetof(PathResolutionWorkspace, executableDirectory) == 512);
static_assert(offsetof(PathResolutionWorkspace, selectedDirectory) == 1024);
static_assert(offsetof(PathResolutionWorkspace, resolvedPath) == 3024);
static_assert(sizeof(PathResolutionWorkspace) == 3536);

} // namespace mikudancestudio
