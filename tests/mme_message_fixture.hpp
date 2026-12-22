#pragma once

#include <windows.h>
#include <string>
#include <vector>

// Intercept only the modal boundary. Use the production log and deduplication.
static std::vector<std::string> messages;
static int WINAPI CaptureMessageBox(HWND, LPCSTR text, LPCSTR, UINT) {
    messages.emplace_back(text);
    return IDOK;
}
#define MessageBoxA CaptureMessageBox
#include "../third_party/mmeffect/src/mmeffect/mme_log.cpp"
#undef MessageBoxA
