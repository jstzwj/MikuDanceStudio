#pragma once

#include <Windows.h>
#include <cstdio>

namespace mikudancestudio::files {
enum class Operation { Open, Save };

inline int ReportFileError(HWND owner, bool english, Operation operation, int error) {
    const char open[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x93\xc7\x82\xdd\x8d\x9e"
                        "\x82\xdf\x82\xdc\x82\xb9\x82\xf1:%d";
    const char save[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x95\xdb\x91\xb6"
                        "\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82\xf1:%d";
    const char* format = operation == Operation::Open ? (english ? "Cannot open file:%d" : open)
                                                     : (english ? "Cannot save file:%d" : save);
    char message[256];
    sprintf_s(message, format, error);
    return MessageBoxA(owner, message, "", MB_OK);
}
} // namespace mikudancestudio::files
