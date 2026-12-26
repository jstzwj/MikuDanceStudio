#pragma once

#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio {

inline constexpr char kMsgEnhanceModelJp[] =
    "\x95\xD2\x8F\x57\x8C\x8B\x89\xCA\x82\xCD\x27\x8A\x67\x92\xA3"
    "\x83\x82\x83\x66\x83\x8B\x95\xDB\x91\xB6\x27\x82\xC5\x90\x56"
    "\x82\xB5\x82\xA2\x83\x82\x83\x66\x83\x8B\x82\xC6\x82\xB5\x82"
    "\xC4\x95\xDB\x91\xB6\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";
inline constexpr char kCaptionEnhanceModelJp[] = "\x83\x82\x83\x66\x83\x8B\x8A\x67\x92\xA3";

inline void RemindEnhancedModelSave(MMDApp& app, UINT flags = MB_OK) {
    if (app.EnglishUI())
        MessageBoxA(app.MainWindow(),
                    "Please preserve the edit result as a new model by 'save enhanced model'.",
                    "enhance model", flags);
    else
        MessageBoxA(app.MainWindow(), kMsgEnhanceModelJp, kCaptionEnhanceModelJp, flags);
    app.EnhancedModelDirty() = 1;
}

} // namespace mikudancestudio
