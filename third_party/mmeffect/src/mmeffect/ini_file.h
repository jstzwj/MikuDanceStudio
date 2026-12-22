#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mme {

// INI, EMM and EMD share the line syntax. A reader can reject a record
// before the next line is consumed, while the original text is available.
class IniReader {
public:
    bool Read(const char* path);

protected:
    enum class Result { Accepted, Invalid, UnsupportedVersion };

    ~IniReader() = default;
    virtual bool OnSection(const std::string& name) = 0;
    virtual Result OnEntry(const std::string& section, const std::string& key,
                           const std::string& value) = 0;
};

class IniFile : private IniReader {
public:
    struct Section {
        std::string name;
        std::vector<std::pair<std::string, std::string>> entries;

        void Add(std::string key, std::string value) {
            entries.emplace_back(std::move(key), std::move(value));
        }
    };

    bool Load(const char* path);
    bool Save(const char* path) const;
    Section& AddSection(const std::string& name);
    const std::string& GetString(const std::string& section, const std::string& key) const;
    void SetString(const std::string& section, const std::string& key, const std::string& value);

private:
    bool OnSection(const std::string& name) override;
    Result OnEntry(const std::string& section, const std::string& key,
                   const std::string& value) override;

    std::vector<Section> sections_;
};

void MmeLoadSettings(const std::string& path);
void MmeSetEmmAutoSave(bool enabled);
void MmeSetSkipValidation(bool enabled);

} // namespace mme
