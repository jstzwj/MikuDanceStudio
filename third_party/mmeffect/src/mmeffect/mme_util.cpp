#include "mme_util.h"

#include <windows.h>

namespace mme {

std::string MmeWideToAnsi(const wchar_t* text)
{
    if (!text || !*text)
        return {};
    const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (!size)
        return {};
    std::string value(size, '\0');
    if (!WideCharToMultiByte(CP_ACP, 0, text, -1, value.data(), size, nullptr, nullptr))
        return {};
    value.pop_back();
    return value;
}

std::wstring MmeAnsiToWide(const char* text)
{
    if (!text || !*text)
        return {};
    const int size = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    if (!size)
        return {};
    std::wstring value(size, L'\0');
    if (!MultiByteToWideChar(CP_ACP, 0, text, -1, value.data(), size))
        return {};
    value.pop_back();
    return value;
}

} // namespace mme
