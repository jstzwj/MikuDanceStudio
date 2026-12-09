#pragma once

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"

#include <cstdio>

namespace mikudancestudio {

inline void ShowFrameRegistrationLimit(HWND window, bool english, int limit,
                                       const char* englishFormat) {
    // Shift-JIS text for MessageBoxA. The menu command is 「不要ﾌﾚｰﾑ削除」.
    static constexpr char japaneseFormat[] =
        "\x93\x6f\x98\x5e\x83\x7c\x83\x43\x83\x93\x83\x67\x90\x94\x82\xaa%d"
        "\x8c\xc2\x82\xf0\x89\x7a\x82\xa6\x82\xdc\x82\xb5\x82\xbd\n"
        "\x82\xb1\x82\xea\x88\xc8\x8f\xe3\x82\xcc\x93\x6f\x98\x5e\x82\xcd"
        "\x8d\x73\x82\xa6\x82\xdc\x82\xb9\x82\xf1\n"
        "\x81\x75\xcc\xda\xb0\xd1\x95\xd2\x8f\x57\x81\x76\x82\xcc\x81\x75"
        "\x95\x73\x97\x76\xcc\xda\xb0\xd1\x8d\xed\x8f\x9c\x81\x76\x82\xf0"
        "\x8e\xc0\x8d\x73\x82\xb5\x82\xc4\x89\xba\x82\xb3\x82\xa2";
    static constexpr char japaneseTitle[] = "\xcc\xda\xb0\xd1\x93\x6f\x98\x5e";

    char message[256];
    sprintf_s(message, sizeof(message), english ? englishFormat : japaneseFormat, limit);
    MessageBoxA(window, message, english ? "register frame" : japaneseTitle, MB_OK);
}

inline void ShowFrameRegistrationLimit(MMDApp& app, int limit) {
    ShowFrameRegistrationLimit(app.MainWindow(), app.EnglishUI() != 0, limit,
                               "You cannot regist over %dpoint.\n"
                               "Please execute 'delete unused frame'");
}

inline void ShowFrameRegistrationLimit(const mdl::ModelRecord& model, int limit) {
    ShowFrameRegistrationLimit(static_cast<HWND>(model.hwnd), model.englishUI != 0, limit,
                               "You cannot regist over %d point\n"
                               "Please execute 'delete unused frame'");
}

} // namespace mikudancestudio
