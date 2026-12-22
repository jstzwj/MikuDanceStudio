#pragma once

#include <string>

namespace mme {

std::string MmeDialogText(const char* text);
void MmeLogWrite(const char* text, int showMessageBox);
void MmeLogEffectError(const std::string& path, const std::string& detail);
void MmeLogScriptError(const char* detail);

// Suppress duplicate error dialogs within a scene. The log keeps every line.
void MmeLogFlush(bool scene);
bool MmeLogShouldShowMessageBox(const char* text);

// A newly opened dialog reads the full history, then receives new lines via its mirror.
using MmeLogMirrorFn = void (*)(const char* joinedText);
const char* MmeGetLogDialogText();
void MmeSetLogMirror(MmeLogMirrorFn fn);

} // namespace mme
