#include "sas_exec.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace mme {
namespace {

bool IsWordCharacter(unsigned char c) {
    return std::isalnum(c) || c == '_';
}

bool ScriptSpace(char c) {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

void SkipScriptSpace(std::string_view& text) {
    while (!text.empty() && ScriptSpace(text.front())) {
        text.remove_prefix(1);
    }
}

// The value may be empty (LoopEnd=), but cannot contain spaces or another '='.
bool ParseCommand(std::string_view text, std::string& name, std::string& value) {
    SkipScriptSpace(text);
    name.clear();
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.front());
        if (!IsWordCharacter(c)) {
            break;
        }
        name.push_back(static_cast<char>(std::tolower(c)));
        text.remove_prefix(1);
    }
    SkipScriptSpace(text);
    if (name.empty() || text.empty() || text.front() != '=') {
        return false;
    }
    text.remove_prefix(1);
    SkipScriptSpace(text);
    for (char c : text) {
        if (ScriptSpace(c) || c == '=') {
            return false;
        }
    }
    value.assign(text);
    return true;
}

std::optional<SasOp> TargetCommand(std::string_view name) {
    if (name == "rendercolortarget" || name == "rendercolortarget0")
        return SasOp::RenderColorTarget0;
    if (name == "rendercolortarget1") return SasOp::RenderColorTarget1;
    if (name == "rendercolortarget2") return SasOp::RenderColorTarget2;
    if (name == "rendercolortarget3") return SasOp::RenderColorTarget3;
    if (name == "renderdepthstenciltarget") return SasOp::RenderDepthStencilTarget;
    return std::nullopt;
}

int ExtractCubeFace(std::string& name) {
    const auto bracket = name.find('[');
    if (bracket == std::string::npos || bracket == 0 || bracket + 3 != name.size() ||
        name.back() != ']' || !std::all_of(name.begin(), name.begin() + bracket, IsWordCharacter))
        return -1;
    const char face = name[bracket + 1];
    if (face < '0' || face > '5')
        return -1;
    name.resize(bracket);
    return face - '0';
}

class ScriptCompiler {
public:
    ScriptCompiler(SasEffect& sas, SasTechnique& technique, SasPass* pass)
        : sas_(sas), technique_(technique), pass_(pass),
          commands_((pass ? pass->script : technique.script).emplace()) {}

    bool compile(std::string_view text) {
        std::string name, value;
        while (!text.empty()) {
            const auto end = text.find(';');
            auto token = text.substr(0, end);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
            SkipScriptSpace(text);
            while (!token.empty() && ScriptSpace(token.back()))
                token.remove_suffix(1);
            if (token.empty())
                continue;
            if (!ParseCommand(token, name, value)) {
                error("script syntax error", token);
                break;
            }
            SkipScriptSpace(token);
            command(name, value, token);
        }
        return valid_;
    }

private:
    void diagnostic(const char* severity, const char* reason, std::string_view text) {
        auto& log = sas_.log;
        log.append(severity).append(": ").append(reason).append(": ").append(text).append("  (");
        if (pass_)
            log.append("pass: ").append(pass_->name).append(", ");
        log.append("technique: ").append(technique_.name).append(")\n");
    }

    void error(const char* reason, std::string_view value) {
        diagnostic("Error", reason, value);
        sas_.hasErrors = true;
        valid_ = false;
    }

    void target(SasOp op, const std::string& value) {
        if (value.empty()) {
            commands_.push_back({op});
            return;
        }

        std::string name = value;
        const int face = ExtractCubeFace(name);
        auto* effect = sas_.effect;
        const auto handle = effect->GetParameterByName(nullptr, name.c_str());
        if (!handle)
            return error("unknown texture name", value);

        D3DXPARAMETER_DESC desc{};
        const auto type = face < 0 ? D3DXPT_TEXTURE2D : D3DXPT_TEXTURECUBE;
        if (effect->GetParameterDesc(handle, &desc) != S_OK ||
            (desc.Type != D3DXPT_TEXTURE && desc.Type != type))
            return error("invalid texture name", value);

        const bool depth = op == SasOp::RenderDepthStencilTarget;
        const auto semantic = depth ? "RENDERDEPTHSTENCILTARGET" : "RENDERCOLORTARGET";
        if (!desc.Semantic || _stricmp(desc.Semantic, semantic))
            return error(depth ? "invalid render depth stencil target" : "invalid render color target",
                         value);
        commands_.push_back({op, handle, face});
    }

    void parameter(SasOp op, const std::string& value) {
        auto* effect = sas_.effect;
        const auto handle = effect->GetParameterByName(nullptr, value.c_str());
        if (!handle)
            return error("unknown parameter name", value);

        D3DXPARAMETER_DESC desc{};
        const bool numeric = effect->GetParameterDesc(handle, &desc) == S_OK &&
            (desc.Type == D3DXPT_BOOL || desc.Type == D3DXPT_INT || desc.Type == D3DXPT_FLOAT);
        if (op == SasOp::ClearSetColor) {
            if (!numeric || desc.Class != D3DXPC_VECTOR || desc.Columns != 4)
                return error("type of clear color must be 'float4'", value);
        } else if (op == SasOp::ClearSetDepth) {
            if (!numeric)
                return error("type of clear depth must be 'float'", value);
        } else if (!numeric || desc.Columns != 1 ||
                   (desc.Class != D3DXPC_SCALAR && desc.Class != D3DXPC_VECTOR)) {
            return error(op == SasOp::LoopByCount ? "type of loop count must be 'int' or 'bool'"
                                                  : "type of loop index must be 'int' or 'bool'",
                         value);
        }
        commands_.push_back({op, handle});
    }

    void command(std::string_view name, const std::string& value, std::string_view token) {
        if (const auto op = TargetCommand(name))
            return target(*op, value);
        if (name == "clearsetcolor") return parameter(SasOp::ClearSetColor, value);
        if (name == "clearsetdepth") return parameter(SasOp::ClearSetDepth, value);
        if (name == "renderport") return;

        if (name == "clear") {
            if (!_stricmp(value.c_str(), "color"))
                commands_.push_back({SasOp::ClearColor});
            else if (!_stricmp(value.c_str(), "depth"))
                commands_.push_back({SasOp::ClearDepth});
            else
                diagnostic("Warning", "unknown clear type", token);
        } else if (pass_ && name == "draw") {
            if (!_stricmp(value.c_str(), "geometry")) {
                sas_.drawsGeometry = true;
                commands_.push_back({SasOp::DrawGeometry});
            } else if (!_stricmp(value.c_str(), "buffer")) {
                commands_.push_back({SasOp::DrawBuffer});
            } else {
                diagnostic("Warning", "unknown draw type", token);
            }
        } else if (!pass_ && name == "pass") {
            const auto handle = sas_.effect->GetPassByName(technique_.handle, value.c_str());
            if (!handle)
                return error("unknown pass name", value);
            commands_.push_back({SasOp::Pass, handle});
        } else if (!pass_ && name == "scriptexternal") {
            if (!_stricmp(value.c_str(), "color"))
                commands_.push_back({SasOp::ScriptExternal});
            else
                diagnostic("Warning", "unknown script external type", value);
        } else if (!pass_ && name == "loopbycount") {
            parameter(SasOp::LoopByCount, value);
        } else if (!pass_ && name == "loopgetindex") {
            parameter(SasOp::LoopGetIndex, value);
        } else if (!pass_ && name == "loopend") {
            commands_.push_back({SasOp::LoopEnd});
        } else {
            diagnostic("Warning", "unsupported script command", token);
        }
    }

    SasEffect& sas_;
    const SasTechnique& technique_;
    const SasPass* pass_;
    SasScript& commands_;
    bool valid_ = true;
};

} // namespace

bool SasCompileScript(SasEffect& sas, SasTechnique& technique, std::string_view text,
                      SasPass* pass) {
    return ScriptCompiler(sas, technique, pass).compile(text);
}

} // namespace mme
