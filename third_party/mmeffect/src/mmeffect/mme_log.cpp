// mme_log.cpp - see mme_log.h
#include "mme_log.h"

#include <windows.h>
#include <cstring>
#include <set>
#include <string>

#include "mme_globals.h"

namespace mme {

namespace {

// The log survives device recreation. Only message suppression is per scene.
std::string history;
std::set<std::string> shownMessages;
bool inScene = false;
MmeLogMirrorFn mirror = nullptr;

} // namespace

std::string MmeDialogText(const char* text)
{
    std::string result;
    while (*text) {
        const auto length = std::strcspn(text, "\r\n");
        result.append(text, length);
        result += "\r\n";
        text += length;
        if (*text == '\r')
            ++text;
        if (*text == '\n')
            ++text;
    }
    return result;
}

const char* MmeGetLogDialogText()
{
    return history.c_str();
}

void MmeSetLogMirror(MmeLogMirrorFn fn)
{
    mirror = fn;
}

void MmeLogWrite(const char* text, int showMessageBox)
{
    if (!text)
        return;

    const auto message = MmeDialogText(text);
    history += message;
    if (!message.empty() && mirror)
        mirror(message.c_str());
    if (showMessageBox && MmeLogShouldShowMessageBox(message.c_str()))
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
}

void MmeLogEffectError(const std::string& path, const std::string& detail)
{
    MmeLogWrite((detail + "\n").c_str(), 0);
    const std::string prefix = MmeIsEnglishUiMode()
        ? "Failed to load effect file:"
        : "\x83\x47\x83\x74\x83\x46\x83\x4E\x83\x67\x83\x74"
          "\x83\x40\x83\x43\x83\x8B\x82\xCC\x93\xC7\x82\xDD"
          "\x8D\x9E\x82\xDD\x82\xC9\x8E\xB8\x94\x73\x82\xB5"
          "\x82\xDC\x82\xB5\x82\xBD\x3A";
    const auto message = prefix + " " + path + "\n\n" + detail;
    if (MmeLogShouldShowMessageBox(message.c_str()))
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
}

void MmeLogScriptError(const char* detail)
{
    MmeLogWrite(detail, 0);
    if (!g_mainWindow)
        return;

    // The host calls MessageBoxA with a Shift-JIS prefix in Japanese mode.
    const char* prefix = MmeIsEnglishUiMode()
        ? "Failed to run the effect script:\n"
        : "\x83\x47\x83\x74\x83\x46\x83\x4E\x83\x67\x83\x74\x83\x40\x83\x43"
          "\x83\x8B\x82\xCC\x8F\x88\x97\x9D\x92\x86\x82\xC9\x83\x47\x83\x89"
          "\x81\x5B\x82\xAA\x94\xAD\x90\xB6\x82\xB5\x82\xDC\x82\xB5\x82\xBD:\n";
    const std::string message = std::string(prefix) + detail;
    if (MmeLogShouldShowMessageBox(message.c_str()))
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
}

void MmeLogFlush(bool scene)
{
    if (scene != inScene) {
        inScene = scene;
        shownMessages.clear();
    }
}

bool MmeLogShouldShowMessageBox(const char* text)
{
    return !inScene || !text || shownMessages.emplace(text).second;
}

} // namespace mme
