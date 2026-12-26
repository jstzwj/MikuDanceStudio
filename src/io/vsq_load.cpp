#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <climits>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "../model/selected_keys.hpp"
#include "../window/panel_input.hpp"
#include "../window/panel_number.hpp"

namespace mikudancestudio {
namespace {

const char kJpOpenFailFmt[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x93\xc7\x82\xdd\x8d\x9e"
                              "\x82\xdf\x82\xdc\x82\xb9\x82\xf1\x3a\x25\x64";
const char kJpSysEx[] = "\x53\x79\x73\x45\x78\x83\x43\x83\x78\x83\x93\x83\x67\x82\xaa\x82"
                        "\xa0\x82\xe8\x82\xdc\x82\xb7\x81\x42\x82\xa8\x8e\xe8\x8f\xe3\x82"
                        "\xb0\x81\x5f\x28\x5e\x6f\x5e\x29\x81\x5f";
const char kJpVsqCaption[] = "\x76\x73\x71\x89\xf0\x90\xcd";
const char kJpAnalysisErr[] = "\x76\x73\x71\x89\xf0\x90\xcd\x83\x47\x83\x89\x81\x5b\x94\xad\x90"
                              "\xb6\x81\x49\x81\x49";
const char kJpNoA[] = "\x82\xb1\x82\xcc\x83\x82\x83\x66\x83\x8b\x82\xcc\x95\x5c\x8f\xee"
                      "\x82\xc9\x81\x68\x82\xa0\x81\x68\x82\xcc\x8c\x60\x82\xaa\x82\xc8"
                      "\x82\xa2\x88\xd7\x0a\x8e\xa9\x93\xae\x83\x8a\x83\x62\x83\x76\x83"
                      "\x56\x83\x93\x83\x4e\x82\xcd\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82"
                      "\xf1";
const char kJpNoI[] = "\x82\xb1\x82\xcc\x83\x82\x83\x66\x83\x8b\x82\xcc\x95\x5c\x8f\xee"
                      "\x82\xc9\x81\x68\x82\xa2\x81\x68\x82\xcc\x8c\x60\x82\xaa\x82\xc8"
                      "\x82\xa2\x88\xd7\x0a\x8e\xa9\x93\xae\x83\x8a\x83\x62\x83\x76\x83"
                      "\x56\x83\x93\x83\x4e\x82\xcd\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82"
                      "\xf1";
const char kJpNoU[] = "\x82\xb1\x82\xcc\x83\x82\x83\x66\x83\x8b\x82\xcc\x95\x5c\x8f\xee"
                      "\x82\xc9\x81\x68\x82\xa4\x81\x68\x82\xcc\x8c\x60\x82\xaa\x82\xc8"
                      "\x82\xa2\x88\xd7\x0a\x8e\xa9\x93\xae\x83\x8a\x83\x62\x83\x76\x83"
                      "\x56\x83\x93\x83\x4e\x82\xcd\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82"
                      "\xf1";
const char kJpNoO[] = "\x82\xb1\x82\xcc\x83\x82\x83\x66\x83\x8b\x82\xcc\x95\x5c\x8f\xee"
                      "\x82\xc9\x81\x68\x82\xa8\x81\x68\x82\xcc\x8c\x60\x82\xaa\x82\xc8"
                      "\x82\xa2\x88\xd7\x0a\x8e\xa9\x93\xae\x83\x8a\x83\x62\x83\x76\x83"
                      "\x56\x83\x93\x83\x4e\x82\xcd\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82"
                      "\xf1";
const char kFaceA[] = "\x82\xa0";
const char kFaceI[] = "\x82\xa2";
const char kFaceU[] = "\x82\xa4";
const char kFaceO[] = "\x82\xa8";

struct TempoChange {
    int tick;
    int microseconds;
};

struct Score {
    int division = 0;
    std::vector<TempoChange> tempos;
    std::string lyrics;
};

struct Note {
    int tick = 0;
    int length = 0;
    std::string_view handle;
    std::string_view lyric;
    std::string_view consonant;
    char vowel = 0;
    float start = 0;
    float end = 0;
};

enum class ReadResult {
    Success,
    SysEx,
    Invalid
};

unsigned BigEndian(const char* bytes, int width) {
    unsigned result = 0;
    for (int i = 0; i < width; ++i)
        result = (result << 8) | static_cast<unsigned char>(bytes[i]);
    return result;
}

ReadResult ReadTrack(std::string_view track, Score& score) {
    int tick = 0;
    while (!track.empty()) {
        unsigned delta = 0;
        unsigned byte;
        do {
            if (track.empty() || delta >= (1u << 21))
                return ReadResult::Invalid;
            byte = static_cast<unsigned char>(track.front());
            track.remove_prefix(1);
            delta = (delta << 7) | (byte & 127);
        } while (byte & 128);
        if (delta > static_cast<unsigned>(INT_MAX - tick) || track.empty())
            return ReadResult::Invalid;
        tick += delta;
        const auto status = static_cast<unsigned char>(track.front());
        track.remove_prefix(1);
        if (status == 0xf0 || status == 0xf7)
            return ReadResult::SysEx;
        if (track.size() < 2)
            return ReadResult::Invalid;
        if ((status & 0xf0) == 0x80 || (status & 0xf0) == 0x90 || (status & 0xf0) == 0xb0) {
            track.remove_prefix(2);
            continue;
        }
        if (status != 0xff)
            return ReadResult::Invalid;

        const auto type = static_cast<unsigned char>(track[0]);
        const auto length = static_cast<unsigned char>(track[1]);
        track.remove_prefix(2);
        if (length > track.size())
            return ReadResult::Invalid;
        const auto data = track.substr(0, length);
        track.remove_prefix(length);
        switch (type) {
        case 0x01:
            // VSQ splits one text stream across events with an eight-byte DM prefix.
            if (length < 8)
                return ReadResult::Invalid;
            score.lyrics.append(data.substr(8));
            break;
        case 0x51:
            if (length != 3)
                return ReadResult::Invalid;
            score.tempos.push_back({tick, static_cast<int>(BigEndian(data.data(), 3))});
            break;
        case 0x2f:
            if (!length)
                return ReadResult::Success;
            break;
        case 0:
        case 2:
        case 3:
        case 4:
        case 5:
        case 0x58:
        case 0x59:
            break;
        default:
            return ReadResult::Invalid;
        }
    }
    return ReadResult::Invalid;
}

ReadResult ReadScore(std::ifstream& input, Score& score) {
    char header[14];
    if (!input.read(header, sizeof header) || std::memcmp(header, "MThd", 4) ||
        BigEndian(header + 4, 4) != 6)
        return ReadResult::Invalid;
    const auto tracks = BigEndian(header + 10, 2);
    score.division = BigEndian(header + 12, 2);
    if (!score.division)
        return ReadResult::Invalid;

    const auto first = input.tellg();
    input.seekg(0, std::ios::end);
    const auto end = input.tellg();
    input.seekg(first);
    std::string track;
    for (unsigned i = 0; i < tracks; ++i) {
        if (!input.read(header, 8) || std::memcmp(header, "MTrk", 4))
            return ReadResult::Invalid;
        const auto length = BigEndian(header + 4, 4);
        if (length > track.max_size() || end - input.tellg() < static_cast<std::streamoff>(length))
            return ReadResult::Invalid;
        track.resize(length);
        if (!input.read(track.data(), length))
            return ReadResult::Invalid;
        const auto result = ReadTrack(track, score);
        if (result != ReadResult::Success)
            return result;
    }
    return score.tempos.empty() ? ReadResult::Invalid : ReadResult::Success;
}

bool NextLine(std::string_view& text, std::string_view& line) {
    if (text.empty())
        return false;
    const auto end = text.find('\n');
    line = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    return true;
}

bool FindLine(std::string_view& text, std::string_view prefix, std::string_view& value) {
    std::string_view line;
    while (NextLine(text, line)) {
        if (line.substr(0, prefix.size()) == prefix) {
            value = line.substr(prefix.size());
            return true;
        }
    }
    return false;
}

bool ReadNumber(std::string_view text, int& number) {
    const auto last = text.data() + text.size();
    const auto result = std::from_chars(text.data(), last, number);
    return result.ec == std::errc{} && result.ptr == last && number >= 0;
}

bool ReadPhoneme(std::string_view line, Note& note) {
    const auto begin = line.find('"');
    const auto separator = line.find("\",\"");
    if (begin >= separator || separator == line.npos)
        return false;
    note.lyric = line.substr(begin + 1, separator - begin - 1);
    line.remove_prefix(separator + 3);
    const auto end = line.find('"');
    if (!end || end == line.npos)
        return false;
    const auto sound = line.substr(0, end);
    const auto space = sound.find(' ');
    if (sound.size() == 1) {
        note.vowel = sound.front();
    } else if (space != sound.npos && space + 1 < sound.size() &&
               (sound[1] != '\\' || space == 2)) {
        note.consonant = sound.substr(0, space);
        note.vowel = sound[space + 1];
    } else {
        note.vowel = 'N';
    }
    if (note.vowel == 'M')
        note.vowel = 'u';
    if (note.vowel == 'm' || note.vowel == 'N')
        note.vowel = 'n';

    struct Alias {
        std::string_view source, regular, beforeI;
    };
    static constexpr Alias aliases[] = {
        {"k'", "K", "k"}, {"S", "S", "s"},  {"tS", "T", "t"}, {"J", "N", "n"},
        {"C", "H", "h"},  {"m'", "M", "m"}, {"4'", "R", "r"}, {"g'", "G", "g"},
        {"dZ", "Z", "z"}, {"b'", "B", "b"}, {"p'", "P", "p"}, {"4", "r", {}},
        {"j", "y", {}},   {"p\\", "h", {}}, {"dz", "z", {}},  {"ts", "t", {}}};
    for (const auto& alias : aliases) {
        if (note.consonant != alias.source)
            continue;
        if (alias.beforeI.empty() || note.vowel == 'a' || note.vowel == 'u' || note.vowel == 'o')
            note.consonant = alias.regular;
        else if (note.vowel == 'i')
            note.consonant = alias.beforeI;
        break;
    }
    return true;
}

bool ReadNotes(std::string_view text, std::vector<Note>& notes) {
    std::string_view line;
    if (!FindLine(text, "[EventList]", line) || !NextLine(text, line))
        return false;
    // The first entry selects the singer. Note IDs follow in playback order.
    while (true) {
        const auto before = text;
        if (!NextLine(text, line))
            return false;
        const auto marker = line.find("=ID#");
        if (marker == line.npos) {
            text = before;
            break;
        }
        if (!ReadNumber(line.substr(0, marker), notes.emplace_back().tick))
            return false;
    }
    int id = 0;
    for (auto& note : notes) {
        char tag[32];
        sprintf_s(tag, "[ID#%04d]", ++id);
        if (!FindLine(text, tag, line) || !FindLine(text, "Length=", line) ||
            !ReadNumber(line, note.length) || !FindLine(text, "LyricHandle=", line) ||
            line.size() < 6)
            return false;
        note.handle = line.substr(0, 6);
    }
    for (auto& note : notes) {
        const auto tag = "[" + std::string(note.handle) + "]";
        if (!FindLine(text, tag, line) || !NextLine(text, line) || !ReadPhoneme(line, note))
            return false;
    }
    return !notes.empty();
}

bool SetNoteTimes(const Score& score, Note& note) {
    int remaining = note.tick;
    float seconds = 0;
    const auto duration = [&](int ticks, int tempo) {
        return static_cast<float>(ticks) / score.division * tempo * 1.0e-6f;
    };
    // MMD subtracts each tempo marker from the remaining ticks and keeps the
    // tempo at note-on for the entire length, even across the next marker.
    for (size_t i = 0; i < score.tempos.size(); ++i) {
        const auto tempo = score.tempos[i].microseconds;
        if (i + 1 == score.tempos.size() || remaining <= score.tempos[i + 1].tick) {
            note.start = seconds + duration(remaining, tempo);
            note.end = note.start + duration(note.length, tempo);
            return note.end * 30.0f < static_cast<float>(INT_MAX);
        }
        const int ticks = score.tempos[i + 1].tick;
        seconds += duration(ticks, tempo);
        remaining -= ticks;
    }
    return false;
}

bool WriteTimingFile(const std::filesystem::path& path, const std::vector<Note>& notes) {
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wt"))
        return false;
    for (const auto& note : notes) {
        if (std::fprintf(file, "%7.3f -%7.3f   %-4.*s %1.*s %c\n", PanelDecimal(note.start),
                         PanelDecimal(note.end), static_cast<int>(note.lyric.size()),
                         note.lyric.data(), static_cast<int>(note.consonant.size()),
                         note.consonant.empty() ? "" : note.consonant.data(), note.vowel) < 0) {
            std::fclose(file);
            return false;
        }
    }
    return std::fclose(file) == 0;
}

struct Mouth {
    int a, i, u, o;
};

bool FindMouth(MMDApp& app, const mdl::ModelRecord& model, Mouth& mouth) {
    struct Vowel {
        char letter;
        const char* name;
        const char* error;
        int& index;
    };
    for (const auto& v :
         {Vowel{'a', kFaceA, kJpNoA, mouth.a}, Vowel{'i', kFaceI, kJpNoI, mouth.i},
          Vowel{'u', kFaceU, kJpNoU, mouth.u}, Vowel{'o', kFaceO, kJpNoO, mouth.o}}) {
        unsigned index = 0;
        while (index < model.morphCount && std::memcmp(model.morphs[index].name, v.name, 3))
            ++index;
        if (index == model.morphCount) {
            char error[128];
            sprintf_s(error, "Cannot Lipsync because this model has not facial data of '%c'!!",
                      v.letter);
            MessageBoxA(app.MainWindow(), app.EnglishUI() ? error : v.error,
                        app.EnglishUI() ? "lipsync" : kJpVsqCaption, MB_OK);
            return false;
        }
        v.index = index;
    }
    return true;
}

int FrameAt(float seconds) {
    return static_cast<int>(seconds * 30.0f);
}

void RegisterNote(mdl::ModelRecord& model, const Mouth& mouth, const Note& note) {
    char vowel = note.vowel;
    if (vowel == 'h' && !note.consonant.empty())
        vowel = note.consonant.front();
    const auto key = [&](int morph, int frame, float value) {
        model.morphs[morph].value = value;
        RegisterMorphKeyCurrent(&model, morph, frame);
    };
    const auto pose = [&](int frame, bool open) {
        switch (vowel) {
        case 'a':
            key(mouth.a, frame, open ? 0.7f : 0.0f);
            break;
        case 'i':
            key(mouth.i, frame, open ? 0.6f : 0.0f);
            break;
        case 'u':
            key(mouth.u, frame, open ? 1.0f : 0.0f);
            break;
        case 'e':
            key(mouth.a, frame, open ? 0.5f : 0.0f);
            key(mouth.i, frame, open ? 0.3f : 0.0f);
            break;
        case 'o':
            key(mouth.o, frame, open ? 1.0f : 0.0f);
            break;
        }
    };
    const int start = FrameAt(note.start);
    const int end = FrameAt(note.end);
    pose(start - 2, false);
    pose(start, true);
    pose(end - 2, true);
    pose(end, false);
}

void FinishLipSync(MMDApp& app, mdl::ModelRecord& model, int frame) {
    app.CurrentFrame() = frame;
    if (app.LastRegisteredFrame() < model.maxFrame)
        app.LastRegisteredFrame() = model.maxFrame;
    char text[16];
    sprintf_s(text, "%d", frame);
    panel::ReplaceEditText(app.MainWindow(), panel::kCurrentFrameEdit, text);
    SeekModelFrame(model, frame, app.PlaybackPhysicsMode());
    app.state.timelineStartFrame = frame > 6 ? frame - 6 : 0;
    PanelPaint(&app);
    if (app.WaveEnabled()) {
        TimelineDrawTicks(app.state.timelineStartFrame, app.SidebarWidth());
        const RECT area{kTimelinePanelLeft, 95, app.SidebarWidth() - 3, kTimelinePanelTop + 1};
        InvalidateRect(app.MainWindow(), &area, FALSE);
    }
    if (app.AviBackgroundEnabled() == 1)
        AviBgOverlayRefresh(&app);
}

} // namespace

void LoadVsqFile(MMDApp* app, const wchar_t* path) {
    if (!app || !path)
        return;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        char error[256];
        sprintf_s(error, app->EnglishUI() ? "Cannot open file:%d" : kJpOpenFailFmt, errno);
        MessageBoxA(app->MainWindow(), error, "", MB_OK);
        return;
    }
    const auto invalid = [&] {
        MessageBoxA(app->MainWindow(), app->EnglishUI() ? "vsq analysis error!!" : kJpAnalysisErr,
                    app->EnglishUI() ? "vsq analysis" : kJpVsqCaption, MB_OK);
    };
    Score score;
    std::vector<Note> notes;
    try {
        const auto result = ReadScore(input, score);
        input.close();
        if (result == ReadResult::SysEx) {
            MessageBoxA(app->MainWindow(), kJpSysEx, kJpVsqCaption, MB_OK);
            return;
        }
        if (result != ReadResult::Success || !ReadNotes(score.lyrics, notes))
            return invalid();
        for (auto& note : notes)
            if (!SetNoteTimes(score, note))
                return invalid();

        std::filesystem::path output(path);
        if (_wcsicmp(output.extension().c_str(), L".vsq") != 0 ||
            !WriteTimingFile(output.replace_extension(L".txt"), notes))
            return invalid();
    } catch (const std::bad_alloc&) {
        return invalid();
    }

    auto* model = app->SelectedModel();
    Mouth mouth{};
    if (!model || !FindMouth(*app, *model, mouth))
        return;
    mdl::ClearModelKeySelection(*model);
    for (const auto& note : notes)
        RegisterNote(*model, mouth, note);
    FinishLipSync(*app, *model, FrameAt(notes.back().end));
}

} // namespace mikudancestudio
