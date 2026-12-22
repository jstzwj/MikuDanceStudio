#include "ini_file.h"

#include <cstdio>
#include <io.h>
#include <memory>
#include <string_view>

#include "mme_globals.h"
#include "mme_log.h"

namespace mme {
namespace {

using File = std::unique_ptr<FILE, decltype(&fclose)>;

File OpenFile(const char* path, const char* mode)
{
    FILE* file = nullptr;
    if (path && *path && fopen_s(&file, path, mode) != 0)
        MmeLogWrite((std::string("Error: failed to open file ") + path).c_str(), 1);
    return File(file, fclose);
}

void UnsupportedFormat(const char* path, bool mappingVersion)
{
    MmeLogWrite((std::string("Error: failed to load file: ") + path).c_str(), 0);

    std::string message = "MikuMikuEffect ver.0.37 ";
    if (MmeIsEnglishUiMode()) {
        message += mappingVersion ? "cannot support this EMM file format:\n"
                                  : "cannot support this file format:\n";
    } else {
        message += "\x82\xCD\x82\xB1\x82\xCC\x8C\x60\x8E\xAE\x82\xCC";
        if (mappingVersion)
            message += "EMM";
        message += "\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xF0\x83\x54\x83\x7C\x81\x5B"
                   "\x83\x67\x82\xB5\x82\xC4\x82\xA2\x82\xDC\x82\xB9\x82\xF1\x81\x42:\n";
    }
    message += path;
    if (MmeLogShouldShowMessageBox(message.c_str()))
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect", MB_ICONERROR);
}

constexpr std::string_view spaces = " \t\n\v\f\r";

std::string_view Trim(std::string_view text)
{
    const auto first = text.find_first_not_of(spaces);
    if (first == text.npos)
        return {};
    return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

bool IsSection(std::string_view text)
{
    return text.size() >= 3 && text.front() == '[' && text.back() == ']' &&
           text.find_first_of("[]", 1) == text.size() - 1;
}

bool SplitEntry(std::string_view text, std::string& key, std::string& value)
{
    const auto equals = text.find('=');
    if (equals == text.npos)
        return false;
    const auto name = Trim(text.substr(0, equals));
    if (name.empty() || name.find_first_of(spaces) != name.npos)
        return false;
    key = name;
    value = Trim(text.substr(equals + 1));
    return true;
}

IniFile settings;
std::string settingsPath;

void SetOption(const char* key, bool& option, bool enabled)
{
    if (option == enabled)
        return;
    option = enabled;
    settings.SetString("System", key, enabled ? "true" : "false");
    if (!settingsPath.empty())
        settings.Save(settingsPath.c_str());
}

} // namespace

bool IniReader::Read(const char* path)
{
    auto file = OpenFile(path, "rt");
    if (!file)
        return false;

    std::string section;
    int lineNumber = 0;
    // Each read counts as a line, including continuations of long records.
    char line[1024];
    while (fgets(line, sizeof(line), file.get())) {
        ++lineNumber;
        const std::string_view raw(line);
        if (lineNumber == 1 && raw.substr(0, 3) == "\xEF\xBB\xBF") {
            UnsupportedFormat(path, false);
            return false;
        }

        const auto text = Trim(raw.substr(0, raw.find_first_of(";#")));
        if (text.empty())
            continue;
        if (IsSection(text)) {
            section = text.substr(1, text.size() - 2);
            if (OnSection(section))
                continue;
        } else {
            std::string key, value;
            if (!section.empty() && SplitEntry(text, key, value)) {
                const auto result = OnEntry(section, key, value);
                if (result == Result::Accepted)
                    continue;
                if (result == Result::UnsupportedVersion) {
                    UnsupportedFormat(path, true);
                    return false;
                }
            }
        }

        const std::string message = std::string("Error: failed to load file: ") + path +
            " (line " + std::to_string(lineNumber) + "):\n  '" + line + "'";
        MmeLogWrite(message.c_str(), 1);
        return false;
    }
    return !ferror(file.get());
}

bool IniFile::Load(const char* path)
{
    sections_.clear();
    return Read(path);
}

bool IniFile::OnSection(const std::string& name)
{
    AddSection(name);
    return true;
}

IniReader::Result IniFile::OnEntry(const std::string&, const std::string& key,
                                   const std::string& value)
{
    sections_.back().Add(key, value);
    return Result::Accepted;
}

bool IniFile::Save(const char* path) const
{
    auto file = OpenFile(path, "wt");
    if (!file)
        return false;
    for (const auto& section : sections_) {
        fprintf(file.get(), "[%s]\n", section.name.c_str());
        for (const auto& [key, value] : section.entries)
            fprintf(file.get(), "%s = %s\n", key.c_str(), value.c_str());
        fputc('\n', file.get());
    }
    const bool written = !ferror(file.get());
    return fclose(file.release()) == 0 && written;
}

IniFile::Section& IniFile::AddSection(const std::string& name)
{
    sections_.push_back({name, {}});
    return sections_.back();
}

const std::string& IniFile::GetString(const std::string& name, const std::string& key) const
{
    for (const auto& section : sections_) {
        if (section.name != name)
            continue;
        for (const auto& entry : section.entries)
            if (entry.first == key)
                return entry.second;
    }
    static const std::string empty;
    return empty;
}

void IniFile::SetString(const std::string& name, const std::string& key, const std::string& value)
{
    bool found = false;
    for (auto& section : sections_) {
        if (section.name != name)
            continue;
        found = true;
        for (auto& entry : section.entries) {
            if (entry.first == key) {
                entry.second = value;
                return;
            }
        }
    }

    // A missing key is appended to every section with this name.
    if (!found)
        AddSection(name);
    for (auto& section : sections_)
        if (section.name == name)
            section.Add(key, value);
}

void MmeLoadSettings(const std::string& path)
{
    settingsPath = path;
    g_emmAutoSave = true;
    if (path.empty() || _access_s(path.c_str(), 4) != 0) {
        settings = {};
        return;
    }
    if (!settings.Load(path.c_str()))
        return;
    g_emmAutoSave = settings.GetString("System", "EMMAutoSave") == "true";
    if (settings.GetString("System", "SkipValidation") == "true")
        g_skipValidation = true;
}

void MmeSetEmmAutoSave(bool enabled)
{
    SetOption("EMMAutoSave", g_emmAutoSave, enabled);
}

void MmeSetSkipValidation(bool enabled)
{
    SetOption("SkipValidation", g_skipValidation, enabled);
}

} // namespace mme
