#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/physics_world.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "btBulletDynamicsCommon.h"

#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/frame_state_dump.hpp"
#include "physics_step.hpp"

namespace mikudancestudio {
namespace {

#ifdef MIKUDANCESTUDIO_DIAG
template <typename T> void WriteStateWords(std::FILE* stream, const char* name, const T& value) {
    std::fprintf(stream, "],\"%s\":[", name);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
    for (std::size_t word = 0; word < sizeof(value) / 4; ++word) {
        if (word != 0)
            std::fputc(',', stream);
        std::uint32_t bits = 0;
        std::memcpy(&bits, bytes + 4 * word, sizeof(bits));
        std::fprintf(stream, "\"%08X\"", bits);
    }
}

void WriteEmptyStateField(std::FILE* stream, const char* name) {
    std::fprintf(stream, "],\"%s\":[", name);
}

void DumpRigidBodyState(MMDApp* app, const char* fileName) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\%s", directory, fileName);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;

    std::fputs("{\n  \"schema\": 1,\n  \"models\": [", stream);
    bool firstModel = true;

    for (unsigned slot = 0; slot < static_cast<unsigned>(kModelSlotCount); ++slot) {

        auto* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        auto* rigids = model->rigidTable;
        const int count = static_cast<int>(model->rigidCount);
        if (!firstModel)
            std::fputc(',', stream);
        firstModel = false;
        std::fprintf(stream,
                     "\n    {\"slot\": %u, \"rigid_count\": %d, "
                     "\"rigids\": [",
                     slot, count);
        if (rigids != nullptr && count >= 0 && count <= 100000) {
            for (int i = 0; i < count; ++i) {
                if (i != 0)
                    std::fputc(',', stream);
                const mdl::RigidRecord& rec = rigids[i];
                btRigidBody* body = rec.body;
                std::fprintf(stream,
                             "{\"index\":%d,\"bone\":%d,\"mode\":%d,"
                             "\"world_bits\":[",
                             i, rec.boneIndex,
                             static_cast<int>(static_cast<signed char>(rec.mode)));
                if (body != nullptr) {
                    const auto* transform =
                        reinterpret_cast<const unsigned char*>(&body->getWorldTransform());
                    for (int word = 0; word < 16; ++word) {
                        if (word != 0)
                            std::fputc(',', stream);
                        std::uint32_t value = 0;
                        std::memcpy(&value, transform + 4 * word, 4);
                        std::fprintf(stream, "\"%08X\"", value);
                    }
                }
                if (body != nullptr) {
                    WriteStateWords(stream, "interpolation_world_bits",
                                    body->getInterpolationWorldTransform());
                    WriteStateWords(stream, "interpolation_linear_bits",
                                    body->getInterpolationLinearVelocity());
                    WriteStateWords(stream, "interpolation_angular_bits",
                                    body->getInterpolationAngularVelocity());
                    WriteStateWords(stream, "linear_bits", body->getLinearVelocity());
                    WriteStateWords(stream, "angular_bits", body->getAngularVelocity());
                } else {
                    WriteEmptyStateField(stream, "interpolation_world_bits");
                    WriteEmptyStateField(stream, "interpolation_linear_bits");
                    WriteEmptyStateField(stream, "interpolation_angular_bits");
                    WriteEmptyStateField(stream, "linear_bits");
                    WriteEmptyStateField(stream, "angular_bits");
                }
                std::fputs("]}", stream);
            }
        }
        std::fputs("]}", stream);
    }
    if (!firstModel)
        std::fputc('\n', stream);
    std::fputs("  ]\n}\n", stream);
    std::fclose(stream);
}

void DumpWorldSolverInfo(btDiscreteDynamicsWorld* world) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || world == nullptr)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\physics_world.json", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;

    const btContactSolverInfo& info = world->getSolverInfo();
    const auto* worldBytes = reinterpret_cast<const unsigned char*>(world);
    const auto* infoBytes = reinterpret_cast<const unsigned char*>(&info);
    std::fprintf(stream,
                 "{\n  \"solver_info_offset\": %u,\n"
                 "  \"solver_info_size\": %u,\n  \"words\": [",
                 static_cast<unsigned>(infoBytes - worldBytes),
                 static_cast<unsigned>(sizeof(info)));
    for (std::size_t i = 0; i < sizeof(info) / 4; ++i) {
        if (i != 0)
            std::fputc(',', stream);
        std::uint32_t word = 0;
        std::memcpy(&word, infoBytes + i * 4, 4);
        std::fprintf(stream, "\"%08X\"", word);
    }
    std::fputs("]\n}\n", stream);
    std::fclose(stream);
}

class FrameTrace {
public:
    FrameTrace(MMDApp* app, btDiscreteDynamicsWorld* world) : app_(app) {
        static LONG captured = 0;
        char value[2]{};
        capture_ = GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_PHYSICS_STAGES", value,
                                           sizeof(value)) == 1 &&
                   value[0] == '1' && app->ModelSlot(0) &&
                   InterlockedCompareExchange(&captured, 1, 0) == 0;
        if (capture_) {
            ArmBoneTransformIkProbe();
            DumpWorldSolverInfo(world);
        }
    }

    void Pose(const char* file) const {
        if (capture_)
            DumpFrameEntryState(app_, file, false);
    }

    void Stage(const char* stage) const {
        if (!capture_)
            return;
        char file[64];
        std::snprintf(file, sizeof(file), "physics_%s.rigids.json", stage);
        DumpRigidBodyState(app_, file);
        std::snprintf(file, sizeof(file), "physics_%s.json", stage);
        Pose(file);
    }

    void Settle(const char* stage, int pass) const {
        if (!capture_)
            return;
        char file[64];
        std::snprintf(file, sizeof(file), "physics_settle_%s%d.rigids.json", stage, pass);
        DumpRigidBodyState(app_, file);
    }

    void BeginSteps(int mode, bool settle, const btDiscreteDynamicsWorld& world) const {
        if (traceSteps_) {
            const auto localTime = static_cast<const PhysicsWorld&>(world).SubstepRemainder();
            unsigned bits;
            std::memcpy(&bits, &localTime, sizeof(bits));
            std::fprintf(stderr, "PHYSFRAME enter settle=%d count=%d localTime=%08X\n", settle,
                         mode, bits);
        }
    }

    void Step(const char* label) {
        if (steps_ < 16)
            labels_[steps_++] = label;
    }

    void EndSteps(int mode, bool settle, bool moved) const {
        if (!traceSteps_ || !steps_)
            return;
        std::fprintf(stderr, "PHYSFRAME steps=%d settle=%d moved=%d count=%d labels=", steps_,
                     settle, moved, mode);
        for (int i = 0; i < steps_; ++i)
            std::fprintf(stderr, "%s%s", i ? "," : "", labels_[i]);
        std::fputc('\n', stderr);
    }

private:
    MMDApp* app_;
    bool capture_ = false;
    bool traceSteps_ = std::getenv("MIKUDANCESTUDIO_TRACE_STEPS") != nullptr;
    const char* labels_[16]{};
    int steps_ = 0;
};
#else
struct FrameTrace {
    FrameTrace(MMDApp*, btDiscreteDynamicsWorld*) {}
    void Pose(const char*) const {}
    void Stage(const char*) const {}
    void Settle(const char*, int) const {}
    void BeginSteps(int, bool, const btDiscreteDynamicsWorld&) const {}
    void Step(const char*) const {}
    void EndSteps(int, bool, bool) const {}
};
#endif

void UpdateGravity(MMDApp& app, btDiscreteDynamicsWorld& world) {
    auto& state = app.state;
    if (!state.gravityNoiseEnabled) {
        float direction[3] = {state.gravityX, state.gravityY, state.gravityZ};
        if (direction[0] == 0.0f && direction[1] == 0.0f && direction[2] == 0.0f)
            state.gravityY = direction[1] = 0.1f;
        d3dx::Api::vec3Normalize(direction, direction);
        const float magnitude = state.gravityMagnitude;
        world.setGravity(btVector3(direction[0] * magnitude * 10.0f,
                                   direction[1] * magnitude * 10.0f,
                                   direction[2] * magnitude * 10.0f));
        return;
    }

    state.gravityNoiseTimer += app.DeltaTime();
    if (!(state.gravityNoiseTimer > 0.5f))
        return;

    const int strength = std::rand();
    const int x = std::rand();
    const int y = std::rand();
    const int z = std::rand();
#if defined(_M_IX86)
    const float direction[3] = {app.GravityX(), app.GravityY(), app.GravityZ()};
    float gravity[3];
    mmd_math::gravityNoise(strength, x, y, z, app.GravityNoise(), app.GravityMagnitude(), direction,
                           gravity);
    world.setGravity(btVector3(gravity[0], gravity[1], gravity[2]));
#else
    const float magnitude =
        (static_cast<float>(strength) * 10.0f / RAND_MAX) * static_cast<float>(app.GravityNoise()) +
        app.GravityMagnitude();
    const auto component = [magnitude](int random, float direction) {
        return (static_cast<float>(random) * 0.2f / RAND_MAX - 0.1f + direction) * magnitude;
    };
    world.setGravity(btVector3(component(x, app.GravityX()), component(y, app.GravityY()),
                               component(z, app.GravityZ())));
#endif
    state.gravityNoiseTimer = 0.0f;
}

} // namespace

void PhysicsFrame(MMDApp* app, unsigned char selActive) {
    auto& state = app->state;
    if (!state.messageSeen)
        return;
    auto* scene = app->Physics();
    if (!scene || !scene->world)
        return;

    auto& world = *scene->world;
    const int mode = app->PlaybackPhysicsMode();
    if (mode > 0)
        UpdateGravity(*app, world);

    FrameTrace trace(app, &world);
    if (selActive && !app->CameraMode() && !state.frameStepPlayback && !state.selectionActiveLatch)
        app->PhysicsResetPending() = 1;
    if (state.accessoryEditDialogOpen)
        return;

    const bool settle = app->PhysicsResetPending() != 0;
    trace.BeginSteps(mode, settle, world);
    float elapsed = g_CatchupDtBudget;
#ifdef MIKUDANCESTUDIO_DIAG
    if (const char* forced = std::getenv("MIKUDANCESTUDIO_FORCE_MAINDT"))
        elapsed = static_cast<float>(std::atof(forced));
#endif
    EvaluateModelPoses(*app, false, settle ? 0 : mode);
    trace.Pose("physics_pose0.json");

    const bool moved = state.physicsBodiesMoved != 0;
    const bool active = moved || settle || app->PlaybackActive();
    bool simulate = mode == 1 || mode == 2 || (mode == 3 && active);
#ifdef MIKUDANCESTUDIO_DIAG
    if (!active && std::getenv("MIKUDANCESTUDIO_IDLE_NO_STEP"))
        simulate = false;
#endif
    if (simulate && !app->FrameCopyOrPhysicsDialog()) {
        auto step = [&](const char* label, float dt = kPhysicsStep) {
            trace.Step(label);
            StepPhysicsWorld(world, dt);
        };

        SyncKinematicBodies(*app);
        trace.Stage("sync");
        if (moved && mode == 3) {
            step("main");
            step("extra");
        } else {
            step("main", elapsed);
        }
        trace.Stage("step");

        if (settle) {
            for (int pass = 1; pass <= 3; ++pass) {
                for (auto* model : state.modelSlots)
                    if (model)
                        ModelDynamicReseat(model);
                trace.Settle("pre", pass);
                step("settle");
                trace.Settle("post", pass);
            }
            app->PhysicsResetPending() = 0;
        }
        trace.Stage("settle");

        for (auto* model : state.modelSlots)
            if (model)
                ModelPhysicsReadback(model);
        trace.Stage("readback");
        state.physicsBodiesMoved = 0;
    }

    trace.EndSteps(mode, settle, moved);
    EvaluateModelPoses(*app, true, mode);
#ifdef MIKUDANCESTUDIO_DIAG
    static bool clearRemainder = std::getenv("MIKUDANCESTUDIO_ZERO_LT_AFTER_LOAD") != nullptr;
    if (clearRemainder) {
        static_cast<PhysicsWorld&>(world).ClearSubstepRemainder();
        clearRemainder = false;
    }
#endif
    trace.Pose("physics_pose1.json");
}

} // namespace mikudancestudio
