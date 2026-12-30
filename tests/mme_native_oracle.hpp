#pragma once

#include <windows.h>
#include <commdlg.h>
#include <filesystem>
#include <memory>
#include <string>
#include <functional>

// Optional native x64/x86 effect engine. Neither the DLL nor its proxy/hook loader
// is distributed. The fixture supplies the host's public query boundary.
class NativeMmeOracle {
    struct Impl;
    std::unique_ptr<Impl> impl;

public:
    using QueryResolver = std::function<FARPROC(const char*, const char*)>;
    using FileDialog = BOOL(WINAPI*)(OPENFILENAMEA*);
    explicit NativeMmeOracle(const std::filesystem::path& path, QueryResolver resolver = {},
                             FileDialog dialog = nullptr);
    ~NativeMmeOracle();
    NativeMmeOracle(const NativeMmeOracle&) = delete;
    NativeMmeOracle& operator=(const NativeMmeOracle&) = delete;
    void LoadMapping(const std::filesystem::path& path, HWND window);
    void SaveMapping(const std::filesystem::path& path);
    HWND CreateAssignmentDialog(HWND owner) const;
    void* Module() const;
};

struct IDirect3DDevice9;

// The effect engine can retain its device from Initialize onwards. Install
// the observer before opening a project, including the first editor draw.
struct MmeOracleObserver {
    virtual IDirect3DDevice9* attach(IDirect3DDevice9* device) = 0;
    virtual void beginFrame() = 0;
    virtual void endFrame() = 0;
    virtual void deviceLost() = 0;
};

void SetMmeOracle(NativeMmeOracle* oracle, MmeOracleObserver* observer = nullptr);
