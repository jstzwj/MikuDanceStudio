#include <cstdint>
#include <string>

namespace {
char failingStep;
std::string calls;

int Record(char step) {
    calls += step;
    return failingStep == step ? -1 : 0;
}

int __cdecl Initialize() {
    return Record('I');
}
int __cdecl CreateProfile(int profile) {
    return Record(profile == 1 ? 'P' : '?');
}
int __cdecl CreateHandle(void*, void** handle) {
    *handle = &calls;
    return Record('C');
}
int __cdecl ReverseBlit(void* handle, unsigned enabled) {
    if (handle != &calls)
        return Record('?');
    return Record(enabled ? 'B' : 'b');
}
int __cdecl DestroyHandle(void* handle) {
    return Record(handle == &calls ? 'D' : '?');
}
int __cdecl EnableStereo() {
    return Record('E');
}
}

extern "C" __declspec(dllexport) void __cdecl ConfigureProbe(char failure) {
    failingStep = failure;
    calls.clear();
}

extern "C" __declspec(dllexport) const char* __cdecl ProbeCalls() {
    return calls.c_str();
}

extern "C" __declspec(dllexport) void* __cdecl nvapi_QueryInterface(std::uint32_t id) {
    switch (id) {
    case 0x0150E828:
        return reinterpret_cast<void*>(&Initialize);
    case 0xBE7692EC:
        return reinterpret_cast<void*>(&CreateProfile);
    case 0x239C4545:
        return reinterpret_cast<void*>(&EnableStereo);
    case 0xAC7E37F4:
        return reinterpret_cast<void*>(&CreateHandle);
    case 0x3CD58F89:
        return reinterpret_cast<void*>(&ReverseBlit);
    case 0x3A153134:
        return reinterpret_cast<void*>(&DestroyHandle);
    default:
        return nullptr;
    }
}
