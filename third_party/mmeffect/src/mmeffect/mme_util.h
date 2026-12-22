#pragma once

#include <string>

namespace mme {

// MMEffect uses the system ANSI code page for paths and UI text.
std::string MmeWideToAnsi(const wchar_t* text);
std::wstring MmeAnsiToWide(const char* text);

} // namespace mme
