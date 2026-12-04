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
    default:
        return nullptr;
    }
}
