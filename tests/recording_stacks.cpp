// Optional profiling of this test executable only. Install before starting any
// application workers. No code from this file is linked into MikuDanceStudio.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <detours.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "recording_stacks.hpp"

namespace recording_stacks {
namespace {

// Only the current process's object and heap operations are observed. The SDK
// declares NtCreateFile, NtOpenFile and NtClose in winternl.h.
extern "C" {
NTSTATUS NTAPI NtCreateIoCompletion(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG);
NTSTATUS NTAPI NtCreateWaitCompletionPacket(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTSTATUS NTAPI NtCreateTimer(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG);
NTSTATUS NTAPI NtCreateEvent(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG, BOOLEAN);
NTSTATUS NTAPI NtOpenEvent(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTSTATUS NTAPI NtCreateMutant(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, BOOLEAN);
NTSTATUS NTAPI NtCreateSemaphore(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, LONG, LONG);
NTSTATUS NTAPI NtCreateSection(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
NTSTATUS NTAPI NtCreateKey(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG, PUNICODE_STRING, ULONG, PULONG);
NTSTATUS NTAPI NtOpenKey(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTSTATUS NTAPI NtOpenKeyEx(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG);
NTSTATUS NTAPI NtOpenThread(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);
NTSTATUS NTAPI NtOpenProcess(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);
NTSTATUS NTAPI NtCreateThreadEx(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, HANDLE, PVOID, PVOID,
                                ULONG, SIZE_T, SIZE_T, SIZE_T, PVOID);
NTSTATUS NTAPI NtDuplicateObject(HANDLE, HANDLE, HANDLE, PHANDLE, ACCESS_MASK, ULONG, ULONG);
PVOID NTAPI RtlAllocateHeap(HANDLE, ULONG, SIZE_T);
PVOID NTAPI RtlReAllocateHeap(HANDLE, ULONG, PVOID, SIZE_T);
BOOLEAN NTAPI RtlFreeHeap(HANDLE, ULONG, PVOID);
PVOID NTAPI RtlDestroyHeap(HANDLE);
}

using Stack = std::array<void*, 24>;
struct Allocation {
    Stack stack{};
    HANDLE heap = nullptr;
    size_t bytes = 0;
    const char* source = nullptr;
};

struct Count {
    size_t blocks = 0;
    size_t bytes = 0;
};

using Pair = std::tuple<const char*, Stack, Stack>;
using Totals = std::map<Pair, Count>;
struct Profiler {
    std::mutex mutex;
    std::unordered_map<void*, Allocation> live;
    Totals closed;
    size_t replaced = 0;
};

Profiler profiler;
std::atomic<bool> enabled{false};
std::atomic<bool> failed{false};
DWORD internal = TLS_OUT_OF_INDEXES;
bool heaps = false;
FILE* report = nullptr;

// Stop collecting before the profiler's containers are destroyed, even if
// the recording failed before the last checkpoint.
void Shutdown() {
    enabled = false;
    if (report)
        std::fclose(report);
    if (internal != TLS_OUT_OF_INDEXES)
        TlsFree(internal);
}

// The bookkeeping containers, stack walker and report writer themselves use
// the allocator. Never follow those calls back into the profiler.
struct Internal {
    DWORD error = GetLastError();
    Internal() { TlsSetValue(internal, this); }
    ~Internal() { TlsSetValue(internal, nullptr); SetLastError(error); }
};

bool Tracking() {
    if (!enabled.load(std::memory_order_relaxed))
        return false;
    auto error = GetLastError();
    bool trace = !TlsGetValue(internal);
    SetLastError(error);
    return trace;
}

void Record(void* value, const char* source, HANDLE heap = nullptr, size_t bytes = 0) noexcept {
    if (!value || !Tracking())
        return;
    Internal guard;
    try {
        Allocation item{{}, heap, bytes, source};
        CaptureStackBackTrace(2, static_cast<DWORD>(item.stack.size()), item.stack.data(), nullptr);
        std::lock_guard lock(profiler.mutex);
        if (!profiler.live.insert_or_assign(value, item).second)
            ++profiler.replaced;
    } catch (...) {
        failed = true;
    }
}

bool Retire(void* value) noexcept {
    if (!value || !Tracking())
        return false;
    Internal guard;
    try {
        Stack release{};
        if (!heaps)
            CaptureStackBackTrace(2, static_cast<DWORD>(release.size()), release.data(), nullptr);
        std::lock_guard lock(profiler.mutex);
        auto it = profiler.live.find(value);
        if (it == profiler.live.end())
            return false;
        if (!heaps) {
            const auto& item = it->second;
            ++profiler.closed[{item.source, item.stack, release}].blocks;
        }
        profiler.live.erase(it);
        return true;
    } catch (...) {
        failed = true;
        return false;
    }
}

// Keep each original ABI, including the first out-parameter shared by the
// create/open calls. Report a handle only if Windows returned success.
template<auto Function> auto original = Function;
template<auto Function> struct Open;
template<class... Args, NTSTATUS (NTAPI *Function)(PHANDLE, Args...)>
struct Open<Function> {
    inline static const char* name;
    static NTSTATUS NTAPI Call(PHANDLE result, Args... args) {
        auto status = original<Function>(result, args...);
        if (status >= 0 && result)
            Record(*result, name);
        return status;
    }
};

NTSTATUS NTAPI Close(HANDLE handle) {
    // The kernel may reuse this number on another thread before we return.
    const bool tracked = Retire(handle);
    const auto status = original<NtClose>(handle);
    if (tracked && status < 0)
        failed = true;
    return status;
}

NTSTATUS NTAPI Duplicate(HANDLE source, HANDLE value, HANDLE dest, PHANDLE result,
                         ACCESS_MASK access, ULONG attributes, ULONG options) {
    if (source == GetCurrentProcess() && (options & DUPLICATE_CLOSE_SOURCE))
        Retire(value);
    auto status = original<NtDuplicateObject>(source, value, dest, result, access, attributes, options);
    if (status >= 0 && result && dest == GetCurrentProcess())
        Record(*result, "NtDuplicateObject");
    return status;
}

void RememberBlock(HANDLE heap, PVOID ptr, SIZE_T size) {
    Record(ptr, heap == GetProcessHeap() ? "default" : "other", heap, size);
}

PVOID NTAPI Allocate(HANDLE heap, ULONG flags, SIZE_T size) {
    if (!Tracking())
        return original<RtlAllocateHeap>(heap, flags, size);
    // The Windows heap may call itself for metadata. Only count the outer
    // request, whose matching free is visible to the client.
    PVOID result;
    {
        Internal guard;
        result = original<RtlAllocateHeap>(heap, flags, size);
        guard.error = GetLastError();
    }
    RememberBlock(heap, result, size);
    return result;
}

BOOLEAN NTAPI Free(HANDLE heap, ULONG flags, PVOID ptr) {
    const bool tracked = Retire(ptr);
    const auto status = original<RtlFreeHeap>(heap, flags, ptr);
    if (tracked && !status)
        failed = true;
    return status;
}

PVOID NTAPI Resize(HANDLE heap, ULONG flags, PVOID ptr, SIZE_T size) {
    if (!Tracking())
        return original<RtlReAllocateHeap>(heap, flags, ptr, size);
    PVOID result;
    {
        Internal guard;
        result = original<RtlReAllocateHeap>(heap, flags, ptr, size);
        guard.error = GetLastError();
    }
    if (result) {
        Retire(ptr);
        RememberBlock(heap, result, size);
    }
    return result;
}

PVOID NTAPI DestroyHeap(HANDLE heap) {
    if (Tracking()) {
        Internal guard;
        std::lock_guard lock(profiler.mutex);
        for (auto it = profiler.live.begin(); it != profiler.live.end(); )
            it = it->second.heap == heap ? profiler.live.erase(it) : std::next(it);
    }
    return original<RtlDestroyHeap>(heap);
}

template<auto Function>
void Watch(decltype(Function) replacement) {
    auto status = DetourAttach(reinterpret_cast<PVOID*>(&original<Function>),
                               reinterpret_cast<PVOID>(replacement));
    if (status != NO_ERROR) {
        DetourTransactionAbort();
        throw std::runtime_error("install resource profiler");
    }
}

// Snapshot our own handle table. A close can bypass the monitored entry
// points, and a numeric handle can be reused. Keep the OS totals independent
// of the matched pairs and drop stale entries from the live report.
struct HandleEntry {
    HANDLE value;
    ULONG_PTR handles;
    ULONG_PTR references;
    ULONG access;
    ULONG type;
    ULONG attributes;
    ULONG reserved;
};

struct Handles {
    std::unordered_map<HANDLE, ULONG> types;
    std::map<ULONG, std::string> names;
    std::map<ULONG, size_t> counts;

    Handles() {
        constexpr auto info = static_cast<PROCESSINFOCLASS>(51); // ProcessHandleInformation
        DWORD n = 0;
        if (!GetProcessHandleCount(GetCurrentProcess(), &n))
            throw std::runtime_error("count process handles");
        std::vector<ULONG_PTR> storage;
        for (;;) {
            storage.resize(2 + (n + 256) * sizeof(HandleEntry) / sizeof(ULONG_PTR));
            const ULONG capacity = static_cast<ULONG>(storage.size() * sizeof(ULONG_PTR));
            ULONG used = 0;
            auto status = NtQueryInformationProcess(GetCurrentProcess(), info, storage.data(),
                                                     capacity, &used);
            if (used > capacity && used <= 64 * 1024 * 1024) {
                n = used / sizeof(HandleEntry);
                continue;
            }
            if (status < 0 || used < 2 * sizeof(ULONG_PTR) ||
                storage[0] > (used - 2 * sizeof(ULONG_PTR)) / sizeof(HandleEntry))
                throw std::runtime_error("read process handle table");
            break;
        }

        const auto* first = reinterpret_cast<const BYTE*>(storage.data() + 2);
        for (size_t i = 0; i < storage[0]; ++i) {
            HandleEntry entry;
            std::memcpy(&entry, first + i * sizeof entry, sizeof entry);
            types.emplace(entry.value, entry.type);
            ++counts[entry.type];
            if (names.count(entry.type))
                continue;
            alignas(void*) BYTE bytes[2048];
            ULONG length = 0;
            if (NtQueryObject(entry.value, ObjectTypeInformation, bytes, sizeof bytes, &length) >= 0) {
                const auto& text = *reinterpret_cast<UNICODE_STRING*>(bytes);
                auto& name = names[entry.type];
                for (auto j = 0u; j < text.Length / sizeof(WCHAR); ++j)
                    name += static_cast<char>(text.Buffer[j]);
            }
        }
    }
};

void WriteStack(FILE* file, const Stack& stack) {
    for (auto frame : stack) {
        if (!frame)
            break;
        HMODULE module{};
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                static_cast<const char*>(frame), &module)) {
            std::fputs("unloaded ", file);
            continue;
        }
        char path[MAX_PATH]{};
        GetModuleFileNameA(module, path, MAX_PATH);
        const char* name = std::strrchr(path, '\\');
        const auto offset = reinterpret_cast<uintptr_t>(frame) - reinterpret_cast<uintptr_t>(module);
        std::fprintf(file, "%s+%zx ", name ? name + 1 : path, offset);
        FreeLibrary(module);
    }
}

void Write(FILE* file, const char* sample, const Totals& totals) {
    for (const auto& [key, count] : totals) {
        const auto& [type, create, release] = key;
        std::fprintf(file, "%s\t%s\t%zu\t%zu\t", sample, type, count.blocks, count.bytes);
        WriteStack(file, create);
        std::fputc('\t', file);
        WriteStack(file, release);
        std::fputc('\n', file);
    }
}

} // namespace

void Install(const wchar_t* mode, const wchar_t* output) {
    if (std::atexit(Shutdown))
        throw std::runtime_error("register profiler cleanup");
    if (_wfopen_s(&report, output, L"wbx") || !report)
        throw std::runtime_error("create stack report");
    internal = TlsAlloc();
    if (internal >= TLS_MINIMUM_AVAILABLE)
        throw std::runtime_error("need a TLS slot without lazy allocation");
    if (DetourTransactionBegin() != NO_ERROR)
        throw std::runtime_error("start resource profiler");
    heaps = wcscmp(mode, L"heap") == 0;
    if (heaps) {
        Watch<RtlAllocateHeap>(Allocate);
        Watch<RtlFreeHeap>(Free);
        Watch<RtlReAllocateHeap>(Resize);
        Watch<RtlDestroyHeap>(DestroyHeap);
    } else {
#define WATCH_OPEN(fn) Open<fn>::name = #fn; Watch<fn>(Open<fn>::Call)
        WATCH_OPEN(NtCreateIoCompletion);
        WATCH_OPEN(NtCreateWaitCompletionPacket);
        WATCH_OPEN(NtCreateTimer);
        WATCH_OPEN(NtCreateEvent);
        WATCH_OPEN(NtOpenEvent);
        WATCH_OPEN(NtCreateMutant);
        WATCH_OPEN(NtCreateSemaphore);
        WATCH_OPEN(NtCreateSection);
        WATCH_OPEN(NtCreateFile);
        WATCH_OPEN(NtOpenFile);
        WATCH_OPEN(NtCreateKey);
        WATCH_OPEN(NtOpenKey);
        WATCH_OPEN(NtOpenKeyEx);
        WATCH_OPEN(NtOpenThread);
        WATCH_OPEN(NtOpenProcess);
        WATCH_OPEN(NtCreateThreadEx);
#undef WATCH_OPEN
        Watch<NtClose>(Close);
        Watch<NtDuplicateObject>(Duplicate);
    }
    if (DetourTransactionCommit() != NO_ERROR)
        throw std::runtime_error("activate resource profiler");
}

void Start() {
    enabled = true;
}

void Snapshot(const char* sample, bool last) {
    if (!enabled)
        return;
    if (last)
        enabled = false;
    Internal guard;
    std::optional<Handles> handles;
    if (!heaps)
        handles.emplace();
    Totals live, closed;
    size_t replaced, missing = 0;
    {
        std::lock_guard lock(profiler.mutex);
        for (const auto& [value, item] : profiler.live) {
            if (handles) {
                const auto it = handles->types.find(value);
                if (it == handles->types.end() ||
                    !handles->names.count(it->second) ||
                    (std::strcmp(item.source, "NtDuplicateObject") &&
                     !std::strstr(item.source, handles->names[it->second].c_str()))) {
                    ++missing;
                    continue;
                }
            }
            auto& count = live[{item.source, item.stack, {}}];
            ++count.blocks;
            count.bytes += item.bytes;
        }
        if (last)
            closed.swap(profiler.closed);
        replaced = profiler.replaced;
    }
    std::fprintf(report, "%s\t@replaced\t%zu\t0\t\t\n", sample, replaced);
    if (handles) {
        std::fprintf(report, "%s\t@unmatched\t%zu\t0\t\t\n", sample, missing);
        for (const auto& [type, count] : handles->counts)
            std::fprintf(report, "%s\t#%s\t%zu\t0\t\t\n", sample, handles->names[type].c_str(), count);
    }
    Write(report, sample, live);
    Write(report, "closed", closed);
    const bool ok = !ferror(report);
    if ((last ? fclose(std::exchange(report, nullptr)) : fflush(report)) || !ok || failed)
        throw std::runtime_error("incomplete resource stacks");
}

} // namespace recording_stacks
