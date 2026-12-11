#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdio>
#include <cstring>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "frame_capture_diagnostics.hpp"

namespace mikudancestudio {

void TraceOperationInput(MMDApp* app, const char* phase) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_TRACE_INPUT", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    const int state = app->LeftMouseButtonState();
    const auto mode = app->InteractionDragMode();
    if (state == 0 && mode == ViewportDragMode::None)
        return;
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\input_trace.jsonl", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    std::uint32_t quaternion[4]{};
    const unsigned slot = app->state.slotIdx;
    auto* model = app->ModelSlot(slot);
    if (model != nullptr) {
        const int selected = model->selectedBone;
        auto* bones = model->boneTable;
        const int count = static_cast<int>(model->boneCount);
        if (bones != nullptr && selected >= 0 && selected < count)
            std::memcpy(quaternion, &bones[selected].rotQuat[0], sizeof(quaternion));
    }
    std::fprintf(stream,
                 "{\"phase\":\"%s\",\"state\":%d,\"mode\":%u,"
                 "\"mouse\":[%d,%d,%d,%d],\"quaternion\":["
                 "\"%08X\",\"%08X\",\"%08X\",\"%08X\"]}\n",
                 phase, state, mode, app->MouseX(), app->MouseY(), app->PreviousMouseX(),
                 app->PreviousMouseY(), quaternion[0], quaternion[1], quaternion[2], quaternion[3]);
    std::fclose(stream);
}

bool LineCaptureSwitchReady() {
    char stableCapture[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stableCapture,
                                sizeof(stableCapture)) != 1 ||
        stableCapture[0] != '1') {
        return true;
    }

    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return false;

    char readyPath[MAX_PATH]{};
    std::snprintf(readyPath, sizeof(readyPath), "%s\\vb.capture.ready", directory);
    const DWORD attributes = GetFileAttributesA(readyPath);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool IsRegularFile(const char* path) {
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool WriteCaptureMarker(const char* path, const char* contents) {
    HANDLE file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const DWORD size = static_cast<DWORD>(std::strlen(contents));
    const bool ok = WriteFile(file, contents, size, &written, nullptr) != FALSE &&
                    written == size && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    return ok;
}

void ActivateRefreshedVbCapture() {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    char requestPath[MAX_PATH]{};
    char activePath[MAX_PATH]{};
    std::snprintf(requestPath, sizeof(requestPath), "%s\\vb.capture.ready", directory);
    std::snprintf(activePath, sizeof(activePath), "%s\\vb.capture.active", directory);
    if (IsRegularFile(requestPath) && !IsRegularFile(activePath))
        WriteCaptureMarker(activePath, "active after successful Present\n");
}

void HoldPresentCaptureFence() {
    char stableCapture[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stableCapture,
                                sizeof(stableCapture)) != 1 ||
        stableCapture[0] != '1') {
        return;
    }

    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    char requestPath[MAX_PATH]{};
    char readyPath[MAX_PATH]{};
    char releasePath[MAX_PATH]{};
    std::snprintf(requestPath, sizeof(requestPath), "%s\\screen.present.request", directory);
    if (!IsRegularFile(requestPath))
        return;
    std::snprintf(readyPath, sizeof(readyPath), "%s\\screen.present.ready", directory);
    std::snprintf(releasePath, sizeof(releasePath), "%s\\screen.present.release", directory);
    if (!WriteCaptureMarker(readyPath, "presented\n"))
        return;

    // Test-only handshake: keep the UI thread immediately after a successful
    // Present until the external capturer has copied that exact desktop frame.
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (!IsRegularFile(releasePath) && GetTickCount64() < deadline)
        Sleep(1);
}

} // namespace mikudancestudio
