#include "model_physics.hpp"
#include "model_load_storage.hpp"
#include "mikudancestudio/app_runtime_state.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <algorithm>
#include <memory>
#include <new>
#include <vector>

namespace mikudancestudio {

void CreateModelRigidBody(PhysicsScene* scene, mdl::RigidRecord& body, mdl::BoneRecord& bone,
                          const float* pose) {
    D3DXMATRIX world, step;
    D3DXMatrixRotationZ(&world, body.rotation[2]);
    D3DXMatrixRotationX(&step, body.rotation[0]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixRotationY(&step, body.rotation[1]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixTranslation(&step, body.position[0], body.position[1], body.position[2]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixTranslation(&step, bone.position[0], bone.position[1], bone.position[2]);
    D3DXMatrixMultiply(&world, &world, &step);
    if (pose) {
        const auto transform = d3dx::LoadMatrix(pose);
        D3DXMatrixMultiply(&world, &world, &transform);
    }

    RigidBodyCreationResult result{};
    CreateRigidBody(scene, result, body.shape, body.size[0], body.size[1], body.size[2],
                    &world.m[0][0], body.mode, body.mass, body.linearDamping, body.angularDamping,
                    body.restitution, body.friction, static_cast<char>(body.group),
                    body.noCollapse);
    body.bodyId = result.id;
    body.body = result.body;
    if (body.mode && body.boneIndex >= 0)
        bone.hasRigidBody = 1;

    // The inverse is relative to the rest pose, even when editing a posed model.
    D3DXMATRIX inverse;
    D3DXMatrixTranslation(&inverse, -bone.position[0], -bone.position[1], -bone.position[2]);
    D3DXMatrixTranslation(&step, -body.position[0], -body.position[1], -body.position[2]);
    D3DXMatrixMultiply(&inverse, &inverse, &step);
    D3DXMatrixRotationY(&step, -body.rotation[1]);
    D3DXMatrixMultiply(&inverse, &inverse, &step);
    D3DXMatrixRotationX(&step, -body.rotation[0]);
    D3DXMatrixMultiply(&inverse, &inverse, &step);
    D3DXMatrixRotationZ(&step, -body.rotation[2]);
    D3DXMatrixMultiply(&inverse, &inverse, &step);
    d3dx::StoreMatrix(body.invTransform, inverse);
}

namespace {
struct TableDeleter {
    void operator()(void* data) const noexcept { ::operator delete(data); }
};

template <class Record> auto MakeTable(std::size_t count) {
    return std::unique_ptr<Record[], TableDeleter>(model_load::AllocateArray<Record>(count));
}

template <class Record> void TransferNames(Record& from, Record& to) {
    if (to.jpText == from.jpText)
        from.jpText = nullptr;
    if (to.enText == from.enText)
        from.enText = nullptr;
}
} // namespace

bool ApplyModelPhysics(mdl::ModelRecord& model, const PhysicsEditorState& editor) {
    if (!model.scenePtr || !model.scenePtr->world)
        return false;
    try {
        // Combo rows can change after deletion. File indices follow live slot order.
        std::vector<int> indices(editor.bodies.size(), -1);
        int count = 0;
        for (std::size_t slot = 0; slot < editor.bodies.size(); ++slot) {
            const auto& body = editor.bodies[slot];
            if (body.bodyId < 0)
                continue;
            if (body.shape > 2 || body.group > 15 || !model.boneTable || !model.boneCount ||
                body.boneIndex >= static_cast<int>(model.boneCount))
                return false;
            indices[slot] = count++;
        }
        auto index = [&](int slot) {
            return slot >= 0 && static_cast<std::size_t>(slot) < indices.size() ? indices[slot]
                                                                                : -1;
        };
        std::uint32_t links = 0;
        for (const auto& joint : editor.joints) {
            if (joint.constraint < 0)
                continue;
            if (index(joint.rigidA) < 0 || index(joint.rigidB) < 0)
                return false;
            ++links;
        }

        auto bodies = MakeTable<mdl::RigidRecord>(count);
        auto joints = MakeTable<mdl::JointRecord>(links);
        for (std::size_t slot = 0; slot < indices.size(); ++slot) {
            if (indices[slot] < 0)
                continue;
            auto& body = bodies[indices[slot]];
            body = editor.bodies[slot];
            body.body = nullptr;
            body.noCollapse = static_cast<std::uint16_t>(~body.noCollapse);
            if (slot < model.rigidCount)
                TransferNames(model.rigidTable[slot], body);
        }
        std::size_t next = 0;
        for (std::size_t slot = 0; slot < editor.joints.size(); ++slot) {
            const auto& source = editor.joints[slot];
            if (source.constraint < 0)
                continue;
            auto& joint = joints[next++];
            joint = source;
            joint.rigidA = index(source.rigidA);
            joint.rigidB = index(source.rigidB);
            joint.constraint = -1;
            if (slot < model.jointCount)
                TransferNames(model.jointTable[slot], joint);
        }
        ReleaseModelPhysics(model);
        model.rigidCount = count;
        model.jointCount = links;
        model.rigidTable = bodies.release();
        model.jointTable = joints.release();
    } catch (const std::bad_alloc&) {
        return false;
    }

    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        model.boneTable[i].hasRigidBody = 0;
    for (std::uint32_t i = 0; i < model.rigidCount; ++i) {
        auto& body = model.rigidTable[i];
        auto& bone = model.boneTable[body.boneIndex < 0 ? 0 : body.boneIndex];
        CreateModelRigidBody(model.scenePtr, body, bone, bone.matInit);
    }
    for (std::uint32_t i = 0; i < model.jointCount; ++i)
        CreatePhysJoint(model.scenePtr, model, model.jointTable[i]);
    return true;
}

} // namespace mikudancestudio
