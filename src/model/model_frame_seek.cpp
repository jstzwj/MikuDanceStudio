#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"

#include "keyframe_common.hpp"
#include "../app/keyframe_time.hpp"

namespace mikudancestudio {

int SeekModelFrame(mdl::ModelRecord& model, int frameArg, int physicsMode) {
    const auto frame = static_cast<std::uint32_t>(frameArg);
    std::uint32_t display = 0;
    timeline::AdvanceTrack(model.displayKeys, display, frame);
    if (model.displayKeys[display].frame > frame)
        display = model.displayKeys[display].previous;
    timeline::ApplyDisplayKey(model, display);

    int result = 0;
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        auto cursor = i;
        timeline::AdvanceTrack(model.morphKeys, cursor, frame);
        const auto& key = model.morphKeys[cursor];
        float value = key.value;
        if (frame < key.frame) {
            const auto& previous = model.morphKeys[key.previous];
            const float t = timeline::Fraction(frame, previous.frame, key.frame);
            value = static_cast<float>(timeline::FrameTime(t) * (key.value - previous.value) +
                                       previous.value);
        }
        model.morphs[i].value = value;
        result = i + 1;
    }

    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (!timeline::SupportsTranslation(model.boneTable[i]))
            continue;
        auto cursor = i;
        timeline::AdvanceTrack(model.boneKeys, cursor, frame);
        timeline::EvaluateBone(model, i, cursor, frame, physicsMode, timeline::Evaluation::Seek);
        result = i + 1;
    }
    return result;
}

void SeekSelectedModelToCurrentFrame(MMDApp* app) {
    mdl::ModelRecord* model = app->SelectedModel();
    SeekModelFrame(*model, app->state.currentFrame, app->PlaybackPhysicsMode());
    app->RecordedFrameCountByte1() = 1;
}

} // namespace mikudancestudio
