#include "emm_manager.h"
#include "mme_globals.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

// Exercise the real readers and log. Capture only the modal Win32 boundary.
static std::vector<std::string> dialogs;
static int WINAPI CaptureMessageBox(HWND, LPCSTR text, LPCSTR, UINT)
{
    dialogs.emplace_back(text);
    return IDOK;
}

#define MessageBoxA CaptureMessageBox
#include "../third_party/mmeffect/src/mmeffect/mme_log.cpp"
#include "../third_party/mmeffect/src/mmeffect/ini_file.cpp"
#undef MessageBoxA

namespace {
using namespace mme;

void Check(bool condition, const std::string& detail)
{
    if (!condition)
        throw std::runtime_error(detail);
}

struct Fixture {
    std::string path;

    Fixture()
    {
        char directory[MAX_PATH]{}, name[MAX_PATH]{};
        Check(GetTempPathA(MAX_PATH, directory) && GetTempFileNameA(directory, "mme", 0, name),
              "create a temporary input");
        path = name;
    }

    ~Fixture() { DeleteFileA(path.c_str()); }

    void write(const std::string& bytes) const
    {
        std::ofstream out(path, std::ios::binary);
        out << bytes;
        out.close();
        Check(out.good(), "write input");
    }

    std::string bytes() const
    {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    template<class Document>
    void reject(Document& document, const std::string& input, const std::string& suffix) const
    {
        write(input);
        dialogs.clear();
        const std::string before = MmeGetLogDialogText();
        Check(!document.Load(path.c_str()), "unexpected success for " + input);
        const auto error = "Error: failed to load file: " + path + suffix + "\r\n";
        Check(dialogs == std::vector<std::string>{error} &&
              before + error == MmeGetLogDialogText(), "wrong diagnostic for " + input);
    }
};

void TestDocument(const Fixture& file)
{
    IniFile ini;
    file.write("  ; header\n[ System ]\nK = 0\n[System] # real\nEmpty=  \nkey\t= a=b;tail\n"
               "key = later\n[Other]\n[System]\nKey=\x82\xa0\n");
    Check(ini.Load(file.path.c_str()) && ini.GetString("System", "key") == "a=b" &&
          ini.GetString(" System ", "K") == "0" && ini.GetString("System", "Key") == "\x82\xa0" &&
          ini.GetString("system", "key").empty(), "exact names, bytes and first occurrence");
    ini.SetString("System", "key", "new");
    ini.SetString("System", "Key", "second section");
    ini.SetString("System", "New", "both");
    ini.SetString("Added", "New", "end");
    Check(ini.Save(file.path.c_str()) && file.bytes() ==
          "[ System ]\r\nK = 0\r\n\r\n[System]\r\nEmpty = \r\nkey = new\r\nkey = later\r\n"
          "New = both\r\n\r\n[Other]\r\n\r\n[System]\r\nKey = second section\r\nNew = both\r\n\r\n"
          "[Added]\r\nNew = end\r\n\r\n", "ordered duplicate sections, keys and blank lines");

    file.write("[Next]\nraw=abc#tail\n");
    Check(ini.Load(file.path.c_str()) && ini.GetString("System", "key").empty() &&
          ini.GetString("Next", "raw") == "abc", "reload replaces the previous document");
    file.reject(ini, "k=v", " (line 1):\r\n  'k=v'");
    file.reject(ini, "[a]\r\n[]\r\n", " (line 2):\r\n  '[]\r\n'");
    file.reject(ini, "[a]\n  x\vy=z ; raw", " (line 2):\r\n  '  x\vy=z ; raw'");
    file.reject(ini, std::string(1023, ';') + "invalid", " (line 2):\r\n  'invalid'");
}

void TestSettings(const Fixture& file)
{
    const auto& path = file.path;
    DeleteFileA(path.c_str());
    MmeLoadSettings(path);
    MmeSetEmmAutoSave(true);
    Check(g_emmAutoSave && GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES,
          "missing file defaults to auto save and unchanged settings do not write");
    MmeSetEmmAutoSave(false);
    Check(file.bytes() == "[System]\r\nEMMAutoSave = false\r\n\r\n", "create the missing file");
    file.write("[System]\nSkipValidation=true\nEMMAutoSave=TRUE\n[Extra]\nA=B\n");
    MmeLoadSettings(path);
    Check(g_skipValidation && !g_emmAutoSave, "only lowercase true enables an option");
    file.write("external change");
    MmeSetSkipValidation(false);
    MmeSetEmmAutoSave(true);
    Check(file.bytes() == "[System]\r\nSkipValidation = false\r\nEMMAutoSave = true\r\n\r\n"
                          "[Extra]\r\nA = B\r\n\r\n", "both commands share the initialized document");
    MmeSetSkipValidation(true);
    file.write("[System]\nSkipValidation=false\n");
    MmeLoadSettings(path);
    Check(g_skipValidation && !g_emmAutoSave, "retry retains validation policy, missing key is false");

    dialogs.clear();
    const HANDLE lock = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "lock file against writes");
    MmeSetEmmAutoSave(true);
    CloseHandle(lock);
    Check(g_emmAutoSave && file.bytes() == "[System]\nSkipValidation=false\n" &&
          dialogs == std::vector<std::string>{"Error: failed to open file " + path + "\r\n"},
          "save failure keeps the runtime option and reports the open error");
    MmeSetSkipValidation(false);
    Check(file.bytes() == "[System]\r\nSkipValidation = false\r\nEMMAutoSave = true\r\n\r\n",
          "the next successful save includes both changes");
    file.write("[System]\nEMMAutoSave=false\nSkipValidation=true\ninvalid\n[Other]\nK=V\n");
    MmeLoadSettings(path);
    Check(g_emmAutoSave && !g_skipValidation, "syntax failure never applies partial option values");
    MmeSetEmmAutoSave(false);
    Check(file.bytes() == "[System]\r\nEMMAutoSave = false\r\nSkipValidation = true\r\n\r\n",
          "after a parse error only records before the rejected line are available for saving");
    MmeLoadSettings({});
}

void TestMappings(const Fixture& file)
{
    EmmFile scene;
    EmdFile preset;
    const std::string info = "[Info]\nVersion=+3\n";
    file.write(info + "[Object]\nPmd01=a\nPmd1=b\n[Effect]\nDefault=none\nPmd01=one.fx\n"
               "Pmd1=two.fx\n[Effect@Hair(3)]\nOwner=Pmd01[4]@Base(1)\nPmd1[0].show=false\n");
    Check(scene.Load(file.path.c_str()) && scene.objectRecords().size() == 2 &&
          scene.effectSections().back().ownerMaterialName == "Base(1)" &&
          scene.Save(file.path.c_str()) && file.bytes().find("Pmd01 = a\r\nPmd1 = b") != std::string::npos,
          "object references preserve spelling, independent of numeric display order");
    file.reject(scene, info + "[Info]", " (line 3):\r\n  '[Info]'");
    file.reject(scene, info + "Version=2", " (line 3):\r\n  'Version=2'");
    file.reject(scene, "[Info]\nVersion=2147483648", " (line 2):\r\n  'Version=2147483648'");
    file.reject(scene, info + "[Object]\nPmd0=", " (line 4):\r\n  'Pmd0='");
    file.reject(scene, info, " :\r\n  section 'Object' was not found");
    file.reject(scene, "[Info]", " ([Info]):\r\n  key 'Version' was not found");
    file.reject(scene, info + "[Object]\n[Effect]\nDefault=none\n[Effect@Hair]\nOwner=Pmd7",
                " ([Effect@Hair]):\r\n  unknown object 'Pmd7'");
    file.reject(scene, info + "[Object]\n[Effect]\nDefault=none\nPmd2=none\nAcs1=none",
                " ([Effect]):\r\n  unknown object 'Acs1'");
    Check(scene.objectRecords().size() == 2, "retain the last successful scene");
    file.reject(preset, info + "[Object]", " (line 3):\r\n  '[Object]'");
    file.reject(preset, info + "[Effect]\nDefault=none", " (line 4):\r\n  'Default=none'");
    file.reject(preset, info + "[Effect]\nObj.show=True", " (line 4):\r\n  'Obj.show=True'");
    file.reject(preset, info + "[Effect]", " ([Effect]):\r\n  key 'Obj' was not found");
}

void TestUnsupportedFormats(const Fixture& file)
{
    IniFile ini;
    EmmFile scene;
    EmdFile preset;
    MmeLogFlush(true);
    dialogs.clear();
    const std::string before = MmeGetLogDialogText();
    const auto failure = "Error: failed to load file: " + file.path + "\r\n";
    file.write("\xEF\xBB\xBF[Info]\n");
    Check(!ini.Load(file.path.c_str()) && !scene.Load(file.path.c_str()) &&
          !preset.Load(file.path.c_str()), "all readers reject the first-line BOM");
    file.write("[Info]\nVersion=4\nbad line\n");
    Check(!scene.Load(file.path.c_str()) && !preset.Load(file.path.c_str()),
          "version errors take precedence over later syntax errors");
    Check(dialogs == std::vector<std::string>{
          "MikuMikuEffect ver.0.37 cannot support this file format:\n" + file.path,
          "MikuMikuEffect ver.0.37 cannot support this EMM file format:\n" + file.path} &&
          before + failure + failure + failure + failure + failure == MmeGetLogDialogText(),
          "log every failed path and display each localized explanation once per scene");
    g_uiJapaneseFlag = true;
    Check(!scene.Load(file.path.c_str()) && dialogs.size() == 3 &&
          dialogs.back().find("\x82\xCC" "EMM\x83\x74") != std::string::npos,
          "Japanese format message uses the original Shift-JIS bytes");
    MmeLogFlush(false);
}
} // namespace

int main()
{
    try {
        mme::g_uiJapaneseFlag = false;
        Fixture file;
        TestDocument(file);
        TestSettings(file);
        TestMappings(file);
        TestUnsupportedFormats(file);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
