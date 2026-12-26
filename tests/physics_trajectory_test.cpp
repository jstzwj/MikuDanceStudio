#include <omp.h>
#include "original_camera.hpp"
#include "native_mmd_queries.hpp"
#include "../src/model/accessory_transform.hpp"
#include "physics_tolerance.hpp"
#include "../src/window/window_commands.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/math_runtime.hpp"
#include "btBulletDynamicsCommon.h"
#include "BulletDynamics/ConstraintSolver/btGeneric6DofSpringConstraint.h"
#include "LinearMath/btTransformUtil.h"
#include "BulletDynamics/ConstraintSolver/btSequentialImpulseConstraintSolver.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <intrin.h>
#include <map>
#include <optional>
#include <iomanip>
#include <sstream>
#include "BulletCollision/NarrowPhaseCollision/btGjkPairDetector.h"
#include "BulletCollision/NarrowPhaseCollision/btGjkEpaPenetrationDepthSolver.h"
#include "BulletCollision/CollisionDispatch/btBoxBoxDetector.h"
#include "d3dx_dispatch_reference.hpp"

extern bool matrixToEulerXYZ(const btMatrix3x3&, btVector3&);

namespace mikudancestudio {
extern float g_CatchupDtBudget;
}
namespace {
constexpr float kStep = 1.0f / 60.0f;
btVector3 FixtureGravity() {
    float direction[3] = {0, -1, 0};
    d3dx::Api::vec3Normalize(direction, direction);
    return btVector3((direction[0] * 9.8f) * 10.0f, (direction[1] * 9.8f) * 10.0f,
                     (direction[2] * 9.8f) * 10.0f);
}

struct Sample {
    struct ObservedPose {
        std::string field;
        physics_test::Pose pose;
    };
    std::vector<float> values;
    std::vector<int> flags;
    std::vector<std::pair<std::size_t, std::string>> sections;
    std::vector<ObservedPose> poses;
    void Section(std::string name) { sections.emplace_back(values.size(), std::move(name)); }
    std::string Field(std::size_t index) const {
        for (auto it = sections.rbegin(); it != sections.rend(); ++it)
            if (index >= it->first)
                return it->second + "+" + std::to_string(index - it->first);
        return std::to_string(index);
    }
    void Floats(const float* data, std::size_t size) {
        values.insert(values.end(), data, data + size);
    }
    void Vector(const btVector3& v) { values.insert(values.end(), {v.x(), v.y(), v.z()}); }
    void Transform(const btTransform& t) {
        for (int i = 0; i < 3; ++i)
            Vector(t.getBasis()[i]);
        Vector(t.getOrigin());
    }
    void ObserveRigidPose(std::string field, const btTransform& transform) {
        std::array<double, 9> rotation;
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                rotation[row * 3 + column] = transform.getBasis()[row][column];
        const auto& p = transform.getOrigin();
        poses.push_back(
            {std::move(field), physics_test::FromMatrix(rotation, {p.x(), p.y(), p.z()})});
    }
    void ObserveBonePose(std::string field, const float* matrix) {
        std::array<double, 9> rotation;
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                rotation[row * 3 + column] = matrix[column * 4 + row]; // D3DX row vectors.
        poses.push_back({std::move(field),
                         physics_test::FromMatrix(rotation, {matrix[12], matrix[13], matrix[14]})});
    }
};
std::uint64_t TrajectoryDigest(const std::vector<Sample>& trajectory, std::size_t count) {
    std::uint64_t hash = 14695981039346656037ull;
    const auto mix = [&](std::uint32_t bits) {
        for (int i = 0; i < 4; ++i) {
            hash ^= (bits >> (i * 8)) & 255;
            hash *= 1099511628211ull;
        }
    };
    for (std::size_t i = 0; i < count; ++i) {
        for (float value : trajectory[i].values) {
            std::uint32_t bits;
            std::memcpy(&bits, &value, 4);
            mix(bits);
        }
        for (int flag : trajectory[i].flags)
            mix(static_cast<std::uint32_t>(flag));
    }
    return hash;
}

#if defined(_M_X64)
std::uint64_t D3dxMathSignature() {
    // Identify actual SDK results, not just CPUID: D3DX dispatch also depends
    // on registry settings, and RSQRT approximations can vary by processor.
    Sample sample;
    std::uint32_t state = 0x73214E9Bu;
    const auto next = [&]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (static_cast<int>(state & 65535) - 32768) / 1024.0f;
    };
    const D3DXQUATERNION rotation{0.125f, -0.25f, 0.5f, 0.75f};
    D3DXMATRIX basis;
    D3DXMatrixRotationQuaternion(&basis, &rotation);
    for (int i = 0; i < 64; ++i) {
        // Separate statements keep the PRNG order independent of argument evaluation.
        D3DXVECTOR3 input, normalized, transformed;
        input.x = next();
        input.y = next();
        input.z = next();
        D3DXVec3Normalize(&normalized, &input);
        sample.Floats(&normalized.x, 3);
        D3DXQUATERNION q{input.x, input.y, input.z, 0.75f}, unit, product;
        D3DXQuaternionNormalize(&unit, &q);
        D3DXQuaternionMultiply(&product, &unit, &rotation);
        sample.Floats(&unit.x, 4);
        sample.Floats(&product.x, 4);
        D3DXMATRIX matrix, combined;
        D3DXMatrixRotationQuaternion(&matrix, &unit);
        D3DXMatrixMultiply(&combined, &matrix, &basis);
        sample.Floats(&combined.m[0][0], 16);
        D3DXVec3TransformNormal(&transformed, &input, &combined);
        sample.Floats(&transformed.x, 3);
    }
    return TrajectoryDigest({sample}, 1);
}

std::uint64_t ExpectedTrajectoryDigest(std::uint64_t signature) {
    // Each prefix was compared bit for bit with the unmodified x64 MMD,
    // including seek, IK/pose, rigid-body synchronization and solver stages.
    // Do not accept either prefix indiscriminately: it must match the SDK math
    // actually in use. Unknown math results require a new oracle comparison.
    switch (signature) {
    case 0x6A69BB54280EF390ull: // Intel SSE3, RSQRT + Newton refinement.
        return 0xAEC1372BE331E093ull;
    case 0xBC7F8C8A334A2D10ull: // AMD x64, SQRT + DIV.
        return 0xDE5FCC46C99E2121ull;
    default:
        Check(false, "unverified D3DX math signature; compare with original MMD first");
        return 0;
    }
}
#endif

void DumpTrajectoryPrefix(const std::vector<Sample>& trajectory, std::size_t count) {
    int cpu[4];
    __cpuid(cpu, 1);
    unsigned control = 0;
    _controlfp_s(&control, 0, 0);
    std::printf("physics trace CPU=%08X/%08X/%08X/%08X control=%08X mxcsr=%08X\n", cpu[0], cpu[1],
                cpu[2], cpu[3], control, _mm_getcsr());
    for (std::size_t frame = 0; frame < count; ++frame) {
        const auto& sample = trajectory[frame];
        for (std::size_t index = 0; index < sample.values.size(); ++index) {
            std::uint32_t bits;
            std::memcpy(&bits, &sample.values[index], sizeof(bits));
            std::printf("physics trace frame=%zu field=%s bits=%08X\n", frame,
                        sample.Field(index).c_str(), bits);
        }
        for (std::size_t index = 0; index < sample.flags.size(); ++index)
            std::printf("physics trace frame=%zu flag=%zu value=%d\n", frame, index,
                        sample.flags[index]);
    }
    std::fflush(stdout);
}

#if defined(_M_X64)
// IDA x64 RVA 0x1181F0 / 0x31740: VC9 places the constraint frames
// sixteen bytes before the modern compiler's C++ layout. Only the local
// oracle uses this view; production continues to use Bullet's own members.
struct OriginalConstraintView {
    unsigned char prefix[112];
    btTransform frameA;
    btTransform frameB;
    unsigned char gap[576];
    btTranslationalLimitMotor linear;
    btRotationalLimitMotor angular[3];
};
static_assert(offsetof(OriginalConstraintView, frameA) == 112, "VC9 frame A");
static_assert(offsetof(OriginalConstraintView, linear) == 816, "VC9 linear motor");
static_assert(offsetof(OriginalConstraintView, angular) == 960, "VC9 angular motors");
#endif

btTypedConstraint* FindConstraint(PhysicsScene& scene, int uid, bool original = false) {
    for (int i = 0; i < scene.world->getNumConstraints(); ++i) {
        auto* constraint = scene.world->getConstraint(i);
        int candidate = constraint->getUid();
#if defined(_M_X64)
        if (original)
            std::memcpy(&candidate, reinterpret_cast<const unsigned char*>(constraint) + 96,
                        sizeof(candidate));
#endif
        if (candidate == uid)
            return constraint;
    }
    Check(false, "joint UID is missing from the physics world");
    return nullptr;
}

void SeedMotion(mdl::ModelRecord& model) {
    int controller = -1;
    for (unsigned i = 0; i < model.ikChainCount; ++i)
        if (model.ikChains[i].linkCount == 2) {
            controller = model.ikChains[i].boneIndex;
            break;
        }
    Check(controller > 0, "fixture needs a two-link leg IK controller");
    unsigned next = model.boneCount;
    for (int bone : {0, controller}) {
        auto& base = model.boneKeys[bone];
        auto& middle = model.boneKeys[next++];
        auto& last = model.boneKeys[next++];
        middle = last = base;
        base.next = next - 2;
        middle.frame = 60;
        middle.previous = bone;
        middle.next = next - 1;
        middle.allocated = 1;
        middle.position[0] = bone ? .15f : .25f;
        middle.position[1] = bone ? .2f : .1f;
        middle.position[2] = bone ? -.1f : -.2f;
        last.frame = 120;
        last.previous = next - 2;
        last.next = 0;
        last.allocated = 1;
    }
    model.maxFrame = 120;
}

void CaptureBones(Sample& sample, const mdl::ModelRecord& model) {
    for (unsigned i = 0; i < model.boneCount; ++i) {
        sample.Section("bone[" + std::to_string(i) + "]");
        const auto& bone = model.boneTable[i];
        sample.ObserveBonePose("bone[" + std::to_string(i) + "]", bone.matInit);
        sample.Floats(bone.matInit, 16);
        sample.Floats(bone.matLocal, 16);
        sample.Floats(bone.ikBackup, 7);
        sample.flags.push_back(bone.physicsDisabled);
    }
}

void WriteBoneFrame(std::ostream& output, int frame, const mdl::ModelRecord& model) {
    for (unsigned i = 0; i < model.boneCount; ++i) {
        output << frame << ',' << i;
        for (float value : model.boneTable[i].matInit)
            output << ',' << value;
        output << '\n';
    }
}

Sample Capture(mdl::ModelRecord& model, bool original = false) {
    Sample sample;
    for (unsigned i = 0; i < model.rigidCount; ++i) {
        sample.Section("rigid[" + std::to_string(i) + "]");
        const auto& rigid = model.rigidTable[i];
        auto& body = *rigid.body;
        sample.ObserveRigidPose("rigid[" + std::to_string(i) + "]", body.getWorldTransform());
        sample.Transform(body.getWorldTransform());
        sample.Transform(body.getInterpolationWorldTransform());
        sample.Vector(body.getLinearVelocity());
        sample.Vector(body.getAngularVelocity());
        sample.Vector(body.getInterpolationLinearVelocity());
        sample.Vector(body.getInterpolationAngularVelocity());
        sample.Vector(body.getTotalForce());
        sample.Vector(body.getTotalTorque());
        sample.Vector(body.getInvInertiaDiagLocal());
        for (int axis = 0; axis < 3; ++axis)
            sample.Vector(body.getInvInertiaTensorWorld()[axis]);
        sample.values.insert(sample.values.end(),
                             {body.getInvMass(), body.getFriction(), body.getRestitution(),
                              body.getLinearDamping(), body.getAngularDamping()});
        sample.flags.insert(sample.flags.end(),
                            {rigid.mode, body.getCollisionFlags(), body.getActivationState()});
    }
    CaptureBones(sample, model);
    for (unsigned i = 0; i < model.jointCount; ++i) {
        sample.Section("jointStretch[" + std::to_string(i) + "]");
        const auto& joint = model.jointTable[i];
        const auto delta = model.rigidTable[joint.rigidB].body->getWorldTransform().getOrigin() -
                           model.rigidTable[joint.rigidA].body->getWorldTransform().getOrigin();
        sample.values.push_back(delta.length() - joint.radiusBound);
        auto* constraint = static_cast<btGeneric6DofSpringConstraint*>(
            FindConstraint(*model.scenePtr, joint.constraint, original));
        const btTransform* frameA = &constraint->getFrameOffsetA();
        const btTransform* frameB = &constraint->getFrameOffsetB();
        auto* linear = constraint->getTranslationalLimitMotor();
#if defined(_M_X64)
        auto* view = reinterpret_cast<OriginalConstraintView*>(constraint);
        if (original) {
            frameA = &view->frameA;
            frameB = &view->frameB;
            linear = &view->linear;
        }
#endif
        const auto relative =
            (model.rigidTable[joint.rigidA].body->getWorldTransform() * *frameA).inverse() *
            (model.rigidTable[joint.rigidB].body->getWorldTransform() * *frameB);
        sample.Section("jointError[" + std::to_string(i) + "]");
        sample.Transform(relative);
        btVector3 angles;
        matrixToEulerXYZ(relative.getBasis(), angles);
        for (int axis = 0; axis < 3; ++axis) {
            const float lower = linear->m_lowerLimit[axis], upper = linear->m_upperLimit[axis];
            const float position = relative.getOrigin()[axis];
            sample.values.push_back(
                lower > upper ? 0
                              : (std::max)(lower - position, (std::max)(position - upper, 0.0f)));
            auto* angular = constraint->getRotationalLimitMotor(axis);
#if defined(_M_X64)
            if (original)
                angular = &view->angular[axis];
#endif
            sample.values.push_back(
                angular->m_loLimit > angular->m_hiLimit
                    ? 0
                    : (std::max)(angular->m_loLimit - angles[axis],
                                 (std::max)(angles[axis] - angular->m_hiLimit, 0.0f)));
        }
        sample.Section("joint[" + std::to_string(i) + "]");
        sample.Transform(*frameA);
        sample.Transform(*frameB);
        sample.Vector(linear->m_lowerLimit);
        sample.Vector(linear->m_upperLimit);
        for (int axis = 0; axis < 3; ++axis) {
            auto* angular = constraint->getRotationalLimitMotor(axis);
#if defined(_M_X64)
            if (original)
                angular = &view->angular[axis];
#endif
            sample.values.push_back(angular->m_loLimit);
            sample.values.push_back(angular->m_hiLimit);
        }
    }
    for (float value : sample.values)
        Check(std::isfinite(value), "physics state contains a nonfinite value");
    return sample;
}

bool Compare(const Sample& a, const Sample& b, int frame, const char* stage, float tolerance,
             bool fatal = true) {
    Check(a.values.size() == b.values.size() && a.flags.size() == b.flags.size(),
          "trajectory sample shape differs");
    for (std::size_t i = 0; i < a.flags.size(); ++i) {
        if (a.flags[i] != b.flags[i]) {
            std::fprintf(stderr,
                         "FIRST DIFFERENCE frame=%d stage=%s flag=%zu port=%d reference=%d\n",
                         frame, stage, i, a.flags[i], b.flags[i]);
            if (fatal)
                throw std::runtime_error("physics execution state differs");
            return false;
        }
    }
    for (std::size_t i = 0; i < a.values.size(); ++i) {
        if (!(std::fabs(a.values[i] - b.values[i]) <= tolerance)) {
            std::fprintf(
                stderr,
                "FIRST DIFFERENCE frame=%d stage=%s field=%s port=%.9g reference=%.9g delta=%.9g\n",
                frame, stage, a.Field(i).c_str(), a.values[i], b.values[i],
                a.values[i] - b.values[i]);
            if (fatal)
                throw std::runtime_error("physics trajectory differs");
            return false;
        }
    }
    return true;
}

struct TrajectoryComparison {
    struct Difference {
        int frame;
        std::string field;
        float port, reference;
    };
    struct Metric {
        float maximum = 0;
        std::uint64_t maxUlp = 0;
        int frame = -1;
        std::string field;
    };
    struct PoseMetric {
        double maxPosition = 0, maxRotation = 0, positionSquared = 0, rotationSquared = 0;
        std::uint64_t samples = 0, outside = 0;
        int positionFrame = -1, rotationFrame = -1;
        std::string positionField, rotationField;
    };
    struct PoseDivergence {
        int frame;
        std::string field;
        physics_test::PoseDifference difference;
    };
    std::optional<Difference> first, firstOutsideTolerance;
    std::map<std::string, Metric> metrics;
    std::optional<PoseDivergence> firstPoseOutsideTolerance;
    std::map<std::string, PoseMetric> poseMetrics;
    physics_test::PoseTolerance tolerance;
    int flagDifferences = 0;
    static constexpr float rawTolerance = .00002f; // Historical diagnostic, not pose acceptance.
    void Add(const Sample& port, const Sample& reference, int frame) {
        Check(port.values.size() == reference.values.size() &&
                  port.flags.size() == reference.flags.size() &&
                  port.poses.size() == reference.poses.size(),
              "reference trajectory sample shape");
        for (std::size_t i = 0; i < port.flags.size(); ++i)
            if (port.flags[i] != reference.flags[i])
                ++flagDifferences;
        for (std::size_t i = 0; i < port.values.size(); ++i) {
            const float a = port.values[i], b = reference.values[i];
            const float delta = std::fabs(a - b);
            if (delta == 0)
                continue;
            const auto field = port.Field(i);
            if (!first)
                first = Difference{frame, field, a, b};
            if (delta > rawTolerance && !firstOutsideTolerance)
                firstOutsideTolerance = Difference{frame, field, a, b};
            std::string category = field.substr(0, field.find('['));
            if (category == "rigid") {
                const auto offset = std::stoul(field.substr(field.rfind('+') + 1));
                category = offset < 24
                               ? (offset % 12 < 9 ? "rigidRotation" : "rigidPosition")
                               : (offset < 36 ? "rigidVelocity"
                                              : (offset >= 45 && offset < 54 ? "rigidInertiaWorld"
                                                                             : "rigidProperties"));
            } else if (category == "bone") {
                const auto offset = std::stoul(field.substr(field.rfind('+') + 1));
                category = offset < 16 ? "boneWorld" : (offset < 32 ? "boneLocal" : "boneBackup");
            } else if (category == "jointError") {
                const auto offset = std::stoul(field.substr(field.rfind('+') + 1));
                category = offset < 9 ? "jointRelativeRotation"
                                      : (offset < 12 ? "jointRelativePosition"
                                                     : (offset % 2 ? "jointAngularViolation"
                                                                   : "jointLinearViolation"));
            }
            auto& metric = metrics[category];
            if (delta > metric.maximum)
                metric = {delta, metric.maxUlp, frame, field};
            const auto ordered = [](float value) {
                std::uint32_t bits;
                std::memcpy(&bits, &value, 4);
                return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
            };
            const auto x = ordered(a), y = ordered(b);
            metric.maxUlp = (std::max)(metric.maxUlp, std::uint64_t(x > y ? x - y : y - x));
        }
        for (std::size_t i = 0; i < port.poses.size(); ++i) {
            const auto& pose = port.poses[i];
            Check(pose.field == reference.poses[i].field, "reference pose identity differs");
            const auto difference = physics_test::Difference(pose.pose, reference.poses[i].pose);
            Check(difference.finite, "reference pose contains an invalid position or rotation");
            const bool within = difference.Within(tolerance);
            if (!within && !firstPoseOutsideTolerance)
                firstPoseOutsideTolerance = PoseDivergence{frame, pose.field, difference};
            auto& metric = poseMetrics[pose.field.substr(0, pose.field.find('['))];
            ++metric.samples;
            metric.outside += !within;
            metric.positionSquared += difference.position * difference.position;
            metric.rotationSquared += difference.rotationDegrees * difference.rotationDegrees;
            if (difference.position > metric.maxPosition || metric.positionField.empty()) {
                metric.maxPosition = difference.position;
                metric.positionFrame = frame;
                metric.positionField = pose.field;
            }
            if (difference.rotationDegrees > metric.maxRotation || metric.rotationField.empty()) {
                metric.maxRotation = difference.rotationDegrees;
                metric.rotationFrame = frame;
                metric.rotationField = pose.field;
            }
        }
    }
    bool Passed() const { return !firstPoseOutsideTolerance && flagDifferences == 0; }
    void Report(const std::filesystem::path& path, int frames, bool fromFiles = false) const {
        std::ostringstream output;
        output
            << std::setprecision(9) << "{\n  \"frames\": " << frames
            << ",\n  \"oracle_math\": \"" << (fromFiles ? "bone_files" : "original_vc90")
            << "\",\n  \"pose_tolerance\": {\"position_units\":"
            << tolerance.position << ",\"rotation_degrees\":" << tolerance.rotationDegrees << "}"
            << ",\n  \"within_tolerance\": " << (Passed() ? "true" : "false")
            << ",\n  \"raw_absolute_tolerance\": " << rawTolerance
            << ",\n  \"flag_differences\": " << flagDifferences;
        const auto writeFirst = [&](const char* name, const auto& difference) {
            output << ",\n  \"" << name << "\": ";
            if (!difference) {
                output << "null";
                return;
            }
            output << "{\"frame\":" << difference->frame << ",\"field\":\"" << difference->field
                   << (fromFiles ? "\",\"left\":" : "\",\"port\":") << difference->port
                   << (fromFiles ? ",\"right\":" : ",\"original\":") << difference->reference << "}";
        };
        writeFirst("first_difference", first);
        writeFirst("first_outside_raw_tolerance", firstOutsideTolerance);
        output << ",\n  \"first_pose_outside_tolerance\": ";
        if (firstPoseOutsideTolerance) {
            const auto& firstPose = *firstPoseOutsideTolerance;
            output << "{\"frame\":" << firstPose.frame << ",\"field\":\"" << firstPose.field
                   << "\",\"position_distance\":" << firstPose.difference.position
                   << ",\"rotation_degrees\":" << firstPose.difference.rotationDegrees << "}";
        } else
            output << "null";
        output << ",\n  \"pose_metrics\": {";
        bool poseComma = false;
        for (const auto& entry : poseMetrics) {
            if (poseComma)
                output << ",";
            poseComma = true;
            const auto& m = entry.second;
            output << "\n    \"" << entry.first << "\": {\"samples\":" << m.samples
                   << ",\"outside_tolerance\":" << m.outside
                   << ",\"max_position_distance\":" << m.maxPosition
                   << ",\"rms_position_distance\":" << std::sqrt(m.positionSquared / m.samples)
                   << ",\"position_frame\":" << m.positionFrame << ",\"position_field\":\""
                   << m.positionField << "\",\"max_rotation_degrees\":" << m.maxRotation
                   << ",\"rms_rotation_degrees\":" << std::sqrt(m.rotationSquared / m.samples)
                   << ",\"rotation_frame\":" << m.rotationFrame << ",\"rotation_field\":\""
                   << m.rotationField << "\"}";
        }
        output << "\n  }";
        output << ",\n  \"metrics\": {";
        bool comma = false;
        for (const auto& entry : metrics) {
            if (comma)
                output << ",";
            comma = true;
            const auto& m = entry.second;
            output << "\n    \"" << entry.first << "\": {\"max_absolute\":" << m.maximum
                   << ",\"max_ulp\":" << m.maxUlp << ",\"frame\":" << m.frame << ",\"field\":\""
                   << m.field << "\"}";
        }
        output << "\n  }\n}\n";
        std::printf("%s", output.str().c_str());
        if (!path.empty()) {
            if (!path.parent_path().empty())
                std::filesystem::create_directories(path.parent_path());
            std::ofstream file(path);
            file << output.str();
            Check(bool(file), "write trajectory report");
        }
    }
};

bool CompareBoneFiles(const std::filesystem::path& left, const std::filesystem::path& right) {
    std::ifstream first(left), second(right);
    Check(first.good() && second.good(), "open both bone trajectories");
    TrajectoryComparison comparison;
    std::string a, b;
    int frame = -1, nextBone = 0;
    const auto read = [](const std::string& line, int& frame, int& index) {
        std::istringstream input(line);
        char comma;
        Check((input >> frame >> comma >> index) && comma == ',', "invalid frame or bone index");
        float matrix[16];
        for (float& value : matrix)
            Check((input >> comma >> value) && comma == ',' && std::isfinite(value),
                  "invalid bone matrix");
        Check((input >> std::ws).eof(), "unexpected bone matrix fields");
        Sample sample;
        const auto field = "bone[" + std::to_string(index) + "]";
        sample.Section(field);
        sample.ObserveBonePose(field, matrix);
        sample.Floats(matrix, 16);
        return sample;
    };
    while (std::getline(first, a)) {
        Check(bool(std::getline(second, b)), "second bone trajectory ends early");
        int f, g, i, j;
        const auto lhs = read(a, f, i);
        const auto rhs = read(b, g, j);
        Check(f == g && i == j, "mismatched frame or bone index");
        if (f == frame + 1) {
            ++frame;
            nextBone = 0;
        }
        Check(frame >= 0 && f == frame && i == nextBone, "unordered trajectory");
        ++nextBone;
        comparison.Add(lhs, rhs, frame);
    }
    Check(frame >= 0 && first.eof() && !std::getline(second, b) && second.eof(),
          "empty or mismatched bone trajectories");
    comparison.Report({}, frame + 1, true);
    return comparison.Passed();
}

#if defined(_M_X64)
struct ContactResult : btDiscreteCollisionDetectorInterface::Result {
    Sample sample;
    void setShapeIdentifiersA(int, int) override {}
    void setShapeIdentifiersB(int, int) override {}
    void addContactPoint(const btVector3& normal, const btVector3& point, float depth) override {
        sample.Vector(normal);
        sample.Vector(point);
        sample.values.push_back(depth);
    }
};
void CheckKernels(const std::filesystem::path& original) {
    // Exercise startup even when a caller previously enabled the modern path.
    _set_FMA3_enable(1);
    InitializeMathRuntime();
    std::unique_ptr<OriginalPhysicsModule> binary;
    if (!original.empty())
        binary = std::make_unique<OriginalPhysicsModule>(original);
    std::uint64_t hash = 14695981039346656037ull, referenceHash = hash;
    const auto hashSample = [&](const Sample& sample, std::uint64_t& hash) {
        const auto mix = [&](std::uint32_t value) {
            for (int byte = 0; byte < 4; ++byte) {
                hash ^= (value >> (byte * 8)) & 255;
                hash *= 1099511628211ull;
            }
        };
        mix(static_cast<std::uint32_t>(sample.values.size()));
        for (float value : sample.values) {
            std::uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            mix(bits);
        }
    };
    btSphereShape sphere(.32f);
    btCapsuleShape capsule(.41f, 1.83f);
    btBoxShape box(btVector3(.71f, .84f, .57f));
    btConvexShape* shapes[] = {&sphere, &capsule, &box};
    std::uint32_t seed = 0x93264;
    const auto scalar = [&] {
        seed = seed * 1664525u + 1013904223u;
        return (static_cast<int>(seed >> 9) - 4194304) / 4194304.0f;
    };
    const auto vector = [&] {
        const float x = scalar(), y = scalar(), z = scalar();
        return btVector3(x, y, z);
    };
    for (int i = 0; i < 1000; ++i) {
        btDiscreteCollisionDetectorInterface::ClosestPointInput input;
        input.m_transformA.setIdentity();
        input.m_transformB.setIdentity();
        // Feed exactly the same already-rounded transforms to both kernels.
        const btVector3 position = vector();
        const btVector3 axis = vector();
        const float qw = scalar();
        input.m_transformB.setOrigin(position);
        input.m_transformB.setRotation(btQuaternion(axis.x(), axis.y(), axis.z(), qw).normalized());
        btGjkEpaPenetrationDepthSolver depth;
        void* nativeDepth = binary ? binary->Function<void*>(0x128CC0) : nullptr;
        btVoronoiSimplexSolver simplex, nativeSimplex;
        auto* a = shapes[i % 3];
        auto* b = shapes[(i / 3) % 3];
        btGjkPairDetector port(a, b, &simplex, &depth);
        btGjkPairDetector native(a, b, &nativeSimplex,
                                 reinterpret_cast<btConvexPenetrationDepthSolver*>(&nativeDepth));
        ContactResult result, expected;
        port.getClosestPointsNonVirtual(input, result, nullptr);
        if (binary) {
            binary->Function<void (*)(
                btGjkPairDetector*, const btDiscreteCollisionDetectorInterface::ClosestPointInput*,
                btDiscreteCollisionDetectorInterface::Result*, btIDebugDraw*)>(0xFB2F0)(
                &native, &input, &expected, nullptr);
            hashSample(expected.sample, referenceHash);
            if (!Compare(result.sample, expected.sample, i, "collision kernel", 0, false)) {
                std::printf("pair=%d/%d method=%d/%d degeneracy=%d/%d iterations=%d/%d\n",
                            a->getShapeType(), b->getShapeType(), port.m_lastUsedMethod,
                            native.m_lastUsedMethod, port.m_degenerateSimplex,
                            native.m_degenerateSimplex, port.m_curIter, native.m_curIter);
                Check(false, "collision kernel differs");
            }
        }
        hashSample(result.sample, hash);
        if (i % 9 == 8) {
            btBoxBoxDetector detector(&box, &box);
            ContactResult contacts, referenceContacts;
            detector.getClosestPoints(input, contacts, nullptr);
            if (binary) {
                binary->Function<void (*)(
                    btBoxBoxDetector*,
                    const btDiscreteCollisionDetectorInterface::ClosestPointInput*,
                    btDiscreteCollisionDetectorInterface::Result*, btIDebugDraw*, bool)>(0xFFF10)(
                    &detector, &input, &referenceContacts, nullptr, false);
                hashSample(referenceContacts.sample, referenceHash);
                Compare(contacts.sample, referenceContacts.sample, i, "box contact kernel", 0);
            }
            hashSample(contacts.sample, hash);
        }
    }
    for (int i = 0; i < 100; ++i) {
        const float mass = .13f + i * .0173f;
        for (int shape = 0; shape < 2; ++shape) {
            btConvexShape* value =
                shape ? static_cast<btConvexShape*>(&box) : static_cast<btConvexShape*>(&sphere);
            btVector3 inertia, expected;
            value->calculateLocalInertia(mass, inertia);
            Sample sample;
            sample.Vector(inertia);
            hashSample(sample, hash);
            if (binary) {
                binary->Function<void (*)(btConvexShape*, float, btVector3*)>(
                    shape ? 0xE81D0 : 0xECA40)(value, mass, &expected);
                Sample reference;
                reference.Vector(expected);
                hashSample(reference, referenceHash);
                Compare(sample, reference, i, "inertia kernel", 0);
            }
        }
    }
    std::printf("1000 GJK + 111 box contacts + 200 inertia cases: %016llX%s\n",
                static_cast<unsigned long long>(hash),
                binary ? " (original matched bit for bit)" : "");
    if (binary)
        Check(hash == referenceHash, "reference collision/inertia float words differ");
    if (!binary)
        Check(hash == 0xF9489A9C38A111A4ull, "reference-derived collision/inertia digest");
    std::uint32_t mathSeed = 932;
    const auto mathScalar = [&] {
        mathSeed = mathSeed * 1664525u + 1013904223u;
        return (static_cast<int>(mathSeed >> 9) - 4194304) / 4194304.0f;
    };
    using Unary = float (*)(float);
    using Binary = float (*)(float, float);
    const auto crt = binary ? GetModuleHandleW(L"msvcr90.dll") : nullptr;
    const auto nativeSine = crt ? reinterpret_cast<Unary>(GetProcAddress(crt, "sinf")) : nullptr;
    const auto nativeCosine = crt ? reinterpret_cast<Unary>(GetProcAddress(crt, "cosf")) : nullptr;
    const auto nativeAsine = crt ? reinterpret_cast<Unary>(GetProcAddress(crt, "asinf")) : nullptr;
    const auto nativeAtan = crt ? reinterpret_cast<Binary>(GetProcAddress(crt, "atan2f")) : nullptr;
    std::uint64_t mathHash = 14695981039346656037ull, nativeMathHash = mathHash;
    for (int i = 0; i < 4096; ++i) {
        const float x = mathScalar(), y = mathScalar();
        Sample sample;
        sample.values = {::sinf(x * 3.0f), ::cosf(x * 3.0f), ::cosf(x * .02f), ::asinf(x),
                         ::atan2f(x, y)};
        hashSample(sample, mathHash);
        if (binary) {
            Sample expected;
            expected.values = {nativeSine(x * 3.0f), nativeCosine(x * 3.0f), nativeCosine(x * .02f),
                               nativeAsine(x), nativeAtan(x, y)};
            hashSample(expected, nativeMathHash);
            Compare(sample, expected, i, "CRT trigonometry", 0);
        }
    }
    Check(mathHash == 0xED441BA962F290DCull, "VC90-derived CRT trigonometry digest");
    if (binary)
        Check(mathHash == nativeMathHash, "VC90 trigonometry float words differ");
    std::printf("4096 VC90 trigonometry cases: %016llX\n",
                static_cast<unsigned long long>(mathHash));
}
struct ConstraintRowProbe {
    btTypedConstraint* constraint;
    void** saved;
    std::array<void*, 7> table;
    int rows = 0;
    std::vector<Sample> samples;
    static inline std::vector<ConstraintRowProbe*> active;
    static ConstraintRowProbe& Find(btTypedConstraint* value) {
        for (auto* probe : active)
            if (probe->constraint == value)
                return *probe;
        std::abort();
    }
    static void Info1(btTypedConstraint* value, btTypedConstraint::btConstraintInfo1* info) {
        auto& probe = Find(value);
        reinterpret_cast<void (*)(btTypedConstraint*, btTypedConstraint::btConstraintInfo1*)>(
            probe.saved[3])(value, info);
        probe.rows = info->m_numConstraintRows;
    }
    static void Info2(btTypedConstraint* value, btTypedConstraint::btConstraintInfo2* info) {
        auto& probe = Find(value);
        reinterpret_cast<void (*)(btTypedConstraint*, btTypedConstraint::btConstraintInfo2*)>(
            probe.saved[4])(value, info);
        Sample sample;
        float* fields[] = {info->m_J1linearAxis,  info->m_J1angularAxis,   info->m_J2linearAxis,
                           info->m_J2angularAxis, info->m_constraintError, info->cfm,
                           info->m_lowerLimit,    info->m_upperLimit};
        for (int row = 0; row < probe.rows; ++row)
            for (int field = 0; field < 8; ++field) {
                const float zero[3]{};
                sample.Floats(fields[field] ? fields[field] + row * info->rowskip : zero,
                              field < 4 ? 3 : 1);
            }
        probe.samples.push_back(std::move(sample));
    }
    explicit ConstraintRowProbe(btTypedConstraint* value)
        : constraint(value), saved(*reinterpret_cast<void***>(value)) {
        std::copy_n(saved, table.size(), table.begin());
        table[3] = reinterpret_cast<void*>(&Info1);
        table[4] = reinterpret_cast<void*>(&Info2);
        *reinterpret_cast<void***>(value) = table.data();
        active.push_back(this);
    }
    ~ConstraintRowProbe() {
        *reinterpret_cast<void***>(constraint) = saved;
        active.erase(std::find(active.begin(), active.end(), this));
    }
};
struct SolverPoolProbe {
    btSequentialImpulseConstraintSolver* solver;
    void** saved;
    std::array<void*, 5> table;
    std::vector<Sample> samples;
    static inline std::vector<SolverPoolProbe*> active;
    using Call = float (*)(btSequentialImpulseConstraintSolver*, btCollisionObject**, int,
                           btPersistentManifold**, int, btTypedConstraint**, int,
                           const btContactSolverInfo&, btIDebugDraw*, btStackAlloc*, btDispatcher*);
    static float Solve(btSequentialImpulseConstraintSolver* solver, btCollisionObject** bodies,
                       int numBodies, btPersistentManifold** manifolds, int numManifolds,
                       btTypedConstraint** constraints, int numConstraints,
                       const btContactSolverInfo& info, btIDebugDraw* debug, btStackAlloc* stack,
                       btDispatcher* dispatcher) {
        auto& probe = **std::find_if(active.begin(), active.end(),
                                     [&](auto* value) { return value->solver == solver; });
        const float result = reinterpret_cast<Call>(probe.saved[2])(
            solver, bodies, numBodies, manifolds, numManifolds, constraints, numConstraints, info,
            debug, stack, dispatcher);
        // solveGroup clears the pool sizes but retains storage. IDA RVA 0x115FB0.
        // The constraint-size and order arrays retain their sizes as well.
        const auto* bytes = reinterpret_cast<const unsigned char*>(solver);
        auto integer = [&](std::size_t offset) {
            int value;
            std::memcpy(&value, bytes + offset, 4);
            return value;
        };
        auto pointer = [&](std::size_t offset) {
            const void* value;
            std::memcpy(&value, bytes + offset, 8);
            return value;
        };
        const auto* sizes = static_cast<const btTypedConstraint::btConstraintInfo1*>(pointer(216));
        int jointRows = 0;
        for (int i = 0; i < integer(204); ++i)
            jointRows += sizes[i].m_numConstraintRows;
        const int counts[] = {integer(140), jointRows, integer(172)};
        const int offsets[] = {56, 88, 120};
        const char* names[] = {"contact", "joint", "friction"};
        Sample sample;
        for (int pool = 0; pool < 3; ++pool) {
            const auto* rows = static_cast<const btSolverConstraint*>(pointer(offsets[pool]));
            for (int i = 0; i < counts[pool]; ++i) {
                const auto& row = rows[i];
                sample.Section(std::string(names[pool]) + "[" + std::to_string(i) + "]");
                sample.Vector(row.m_relpos1CrossNormal);
                sample.Vector(row.m_contactNormal);
                sample.Vector(row.m_relpos2CrossNormal);
                sample.Vector(row.m_angularComponentA);
                sample.Vector(row.m_angularComponentB);
                sample.values.insert(sample.values.end(),
                                     {row.m_friction, row.m_jacDiagABInv, row.m_rhs, row.m_cfm,
                                      row.m_lowerLimit, row.m_upperLimit});
            }
        }
        probe.samples.push_back(std::move(sample));
        return result;
    }
    explicit SolverPoolProbe(btSequentialImpulseConstraintSolver* value)
        : solver(value), saved(*reinterpret_cast<void***>(value)) {
        static_assert(sizeof(btSolverConstraint) == 176, "reference solver row ABI");
        static_assert(sizeof(btSequentialImpulseConstraintSolver) == 240, "reference solver ABI");
        std::copy_n(saved, table.size(), table.begin());
        table[2] = reinterpret_cast<void*>(&Solve);
        *reinterpret_cast<void***>(value) = table.data();
        active.push_back(this);
    }
    ~SolverPoolProbe() {
        *reinterpret_cast<void***>(solver) = saved;
        active.erase(std::find(active.begin(), active.end(), this));
    }
};
struct WorldStageProbe {
    btDiscreteDynamicsWorld* world;
    mdl::ModelRecord& model;
    bool original;
    void** saved;
    std::array<void*, 37> table;
    std::vector<Sample> samples;
    static inline std::vector<WorldStageProbe*> active;
    std::vector<Sample> contacts;
    Sample Contacts() {
        Sample result;
        auto* dispatcher = world->getDispatcher();
        result.flags.push_back(dispatcher->getNumManifolds());
        auto bodyIndex = [&](const void* body) {
            for (unsigned i = 0; i < model.rigidCount; ++i)
                if (model.rigidTable[i].body == body)
                    return static_cast<int>(i);
            return -1;
        };
        for (int i = 0; i < dispatcher->getNumManifolds(); ++i) {
            auto* manifold = dispatcher->getManifoldByIndexInternal(i);
            result.flags.insert(result.flags.end(),
                                {bodyIndex(manifold->getBody0()), bodyIndex(manifold->getBody1()),
                                 manifold->getNumContacts()});
            for (int j = 0; j < manifold->getNumContacts(); ++j) {
                result.Section("contact[" + std::to_string(bodyIndex(manifold->getBody0())) + "," +
                               std::to_string(bodyIndex(manifold->getBody1())) + "][" +
                               std::to_string(j) + "]");
                const auto& point = manifold->getContactPoint(j);
                result.Vector(point.m_localPointA);
                result.Vector(point.m_localPointB);
                result.Vector(point.m_positionWorldOnA);
                result.Vector(point.m_positionWorldOnB);
                result.Vector(point.m_normalWorldOnB);
                result.values.insert(result.values.end(),
                                     {point.m_distance1, point.m_combinedFriction,
                                      point.m_combinedRestitution, point.m_appliedImpulse});
            }
        }
        return result;
    }
    static WorldStageProbe& Find(btDiscreteDynamicsWorld* world) {
        for (auto* probe : active)
            if (probe->world == world)
                return *probe;
        std::abort();
    }
    static void Predict(btDiscreteDynamicsWorld* world, float dt) {
        auto& probe = Find(world);
        reinterpret_cast<void (*)(btDiscreteDynamicsWorld*, float)>(probe.saved[29])(world, dt);
        probe.samples.push_back(Capture(probe.model, probe.original));
    }
    static void Integrate(btDiscreteDynamicsWorld* world, float dt) {
        auto& probe = Find(world);
        reinterpret_cast<void (*)(btDiscreteDynamicsWorld*, float)>(probe.saved[30])(world, dt);
        probe.samples.push_back(Capture(probe.model, probe.original));
    }
    static void Solve(btDiscreteDynamicsWorld* world, btContactSolverInfo& info) {
        auto& probe = Find(world);
        probe.contacts.push_back(probe.Contacts());
        reinterpret_cast<void (*)(btDiscreteDynamicsWorld*, btContactSolverInfo&)>(probe.saved[32])(
            world, info);
        probe.samples.push_back(Capture(probe.model, probe.original));
    }
    WorldStageProbe(mdl::ModelRecord& value, bool ref)
        : world(value.scenePtr->world), model(value), original(ref),
          saved(*reinterpret_cast<void***>(world)) {
        std::copy_n(saved, table.size(), table.begin());
        table[29] = reinterpret_cast<void*>(&Predict);
        table[30] = reinterpret_cast<void*>(&Integrate);
        table[32] = reinterpret_cast<void*>(&Solve);
        *reinterpret_cast<void***>(world) = table.data();
        active.push_back(this);
    }
    ~WorldStageProbe() {
        *reinterpret_cast<void***>(world) = saved;
        active.erase(std::find(active.begin(), active.end(), this));
    }
};
#endif

struct ReferenceScene : OriginalModel {
    using ModelCall = void(__thiscall*)(mdl::ModelRecord*);
    static constexpr bool x64 = sizeof(void*) == 8;

    ReferenceScene(OriginalPhysicsModule& binary, Fixture& port, const std::filesystem::path& path)
        : OriginalModel(binary, port, path, 1, true) {}

    std::unique_ptr<OriginalModel> parent;

    void Seek(int frame, int mode) {
        if (parent)
            parent->Calls().Seek(frame, mode);
        Calls().Seek(frame, mode);
    }
    void Mode(int mode) {
        using SetMode = void(__thiscall*)(mdl::ModelRecord*, int);
        module.Function<SetMode>(x64 ? 0xC2EE0 : 0xB2210)(model.get(), mode);
    }
    void CompareFrame(TrajectoryComparison& comparison, mdl::ModelRecord& port, const Sample& sample,
                      int frame) {
#if defined(_M_X64)
        comparison.Add(sample, Capture(*model, true), frame);
#else
        // The VC9 constraint layout differs. Compare the common rigid transforms and bone poses.
        const auto poses = [](const mdl::ModelRecord& model) {
            Sample result;
            for (unsigned i = 0; i < model.rigidCount; ++i) {
                const auto& rigid = model.rigidTable[i];
                const auto& world = rigid.body->getWorldTransform();
                const auto name = "rigid[" + std::to_string(i) + "]";
                result.Section(name);
                result.ObserveRigidPose(name, world);
                result.Transform(world);
                result.flags.push_back(rigid.mode);
            }
            CaptureBones(result, model);
            return result;
        };
        comparison.Add(poses(port), poses(*model), frame);
#endif
    }
#if defined(_M_X64)
    void CompareRows(mdl::ModelRecord& port, int frame) {
        for (unsigned index = 0; index < model->jointCount; ++index) {
            auto rows = [](btTypedConstraint* constraint, std::size_t size, bool original) {
                std::vector<unsigned char> saved(size);
                std::memcpy(saved.data(), constraint, size);
                btTypedConstraint::btConstraintInfo1 count{};
                constraint->getInfo1(&count);
                Sample geometry;
                if (original) {
                    const auto* data = reinterpret_cast<const unsigned char*>(constraint);
                    geometry.Transform(*reinterpret_cast<const btTransform*>(data + 1136));
                    geometry.Transform(*reinterpret_cast<const btTransform*>(data + 1200));
                    geometry.Floats(reinterpret_cast<const float*>(data + 1264), 3);
                    for (int axis = 0; axis < 3; ++axis)
                        geometry.Vector(
                            *reinterpret_cast<const btVector3*>(data + 1280 + axis * 16));
                } else {
                    auto* generic = static_cast<btGeneric6DofConstraint*>(constraint);
                    geometry.Transform(generic->getCalculatedTransformA());
                    geometry.Transform(generic->getCalculatedTransformB());
                    for (int axis = 0; axis < 3; ++axis)
                        geometry.values.push_back(generic->getAngle(axis));
                    for (int axis = 0; axis < 3; ++axis)
                        geometry.Vector(generic->getAxis(axis));
                }
                std::array<std::array<float, 256>, 8> storage{};
                for (int i = 0; i < 256; ++i) {
                    storage[6][i] = -SIMD_INFINITY;
                    storage[7][i] = SIMD_INFINITY;
                }
                btTypedConstraint::btConstraintInfo2 info{};
                info.fps = 60;
                info.erp = .2f;
                info.rowskip = 16;
                info.m_numIterations = 10;
                info.m_J1linearAxis = storage[0].data();
                info.m_J1angularAxis = storage[1].data();
                info.m_J2linearAxis = storage[2].data();
                info.m_J2angularAxis = storage[3].data();
                info.m_constraintError = storage[4].data();
                info.cfm = storage[5].data();
                info.m_lowerLimit = storage[6].data();
                info.m_upperLimit = storage[7].data();
                constraint->getInfo2(&info);
                Sample sample;
                sample.values = std::move(geometry.values);
                sample.flags.push_back(count.m_numConstraintRows);
                for (auto& field : storage)
                    sample.Floats(field.data(), field.size());
                std::memcpy(constraint, saved.data(), size);
                return sample;
            };
            const auto stage = "constraint[" + std::to_string(index) + "] rows";
            Compare(rows(port.scenePtr->world->getConstraint(index),
                         sizeof(btGeneric6DofSpringConstraint), false),
                    rows(scene.world->getConstraint(index), 1456, true), frame, stage.c_str(), 0);
        }
    }
#endif
    void Sync() { module.Function<ModelCall>(x64 ? 0xC31D0 : 0xB22F0)(model.get()); }
    void Reseat() { module.Function<ModelCall>(x64 ? 0xC45D0 : 0xB3460)(model.get()); }
    void Readback() { module.Function<ModelCall>(x64 ? 0xC3470 : 0xB25D0)(model.get()); }
    void Frame(int mode, bool settle, bool moved,
               const std::function<void(const char*)>& observe = {}) {
        mdl::ModelRecord* models[kModelSlotCount]{};
        models[0] = model.get();
        if (parent)
            models[7] = parent->model.get();
        auto pose = [&](int after, int source) {
            if (parent) {
                parent->Calls().Morph();
                parent->Calls().Pose(after, models, source);
            }
            Calls().Morph();
            Calls().Pose(after, models, source);
            if (observe)
                observe(after ? "pose1" : "pose0");
        };
        pose(0, settle ? 0 : mode);
        // IDA: pump RVA 0x2C6E5..0x2C85F. The fixture is playing, has
        // deterministic gravity, and has no accessory/physics dialog open.
        if (mode >= 1 && mode <= 3) {
            scene.world->setGravity(FixtureGravity());
            Sync();
            if (observe)
                observe("sync");
            scene.world->stepSimulation(kStep, 10, kStep);
            if (observe)
                observe("step");
            if (moved && mode == 3) {
                scene.world->stepSimulation(kStep, 10, kStep);
                if (observe)
                    observe("extra");
            }
            if (settle) {
                for (int i = 0; i < 3; ++i) {
                    Reseat();
                    if (observe)
                        observe("reseat");
                    scene.world->stepSimulation(kStep, 10, kStep);
                    if (observe)
                        observe("settle step");
                }
            }
            Readback();
            if (observe)
                observe("readback");
        }
        pose(1, mode);
    }
};

void ConfigurePlayback(MMDApp& app) {
    app.CameraMode() = 0;
    app.PlaybackActive() = 1;
    app.state.messageSeen = 1;
    app.PhysicsResetPending() = 0;
    app.GravityMagnitude() = 9.8f;
    app.GravityDirection()[0] = app.GravityDirection()[2] = 0;
    app.GravityDirection()[1] = -1;
}

float CompareDeformedBuffer(const std::vector<unsigned char>& actual,
                            const std::vector<unsigned char>& expected, std::size_t stride,
                            std::size_t motionBytes) {
    Check(!actual.empty() && actual.size() == expected.size() && actual.size() % stride == 0,
          "skin buffer size");
    float maximum = 0;
    for (std::size_t vertex = 0; vertex < actual.size(); vertex += stride) {
        const auto* a = actual.data() + vertex;
        const auto* b = expected.data() + vertex;
        for (std::size_t offset = 0; offset < motionBytes; offset += sizeof(float)) {
            float x, y;
            std::memcpy(&x, a + offset, sizeof(x));
            std::memcpy(&y, b + offset, sizeof(y));
            const float delta = std::abs(x - y);
            Check(delta <= TrajectoryComparison::rawTolerance, "deformed position or normal");
            maximum = std::max(maximum, delta);
        }
        Check(std::memcmp(a + motionBytes, b + motionBytes, stride - motionBytes) == 0,
              "deformed UV or outline color");
    }
    return maximum;
}

void SeedParentMotion(mdl::ModelRecord& child, mdl::ModelRecord& parent) {
    Check(child.boneOrderCount > 1 && child.ikChainCount == 1 && parent.boneCount == 2 &&
              !parent.rigidCount,
          "external parent fixture layout");
    auto& base = parent.boneKeys[1];
    auto& end = parent.boneKeys[parent.boneCount];
    end = base;
    end.allocated = 1;
    end.previous = 1;
    end.frame = parent.maxFrame = 48;
    end.position[0] = .5f;
    base.next = parent.boneCount;

    auto* keys = child.displayKeys;
    keys[0].next = 1;
    keys[1].frame = 12;
    keys[1].allocated = keys[1].visible = 1;
    keys[1].next = 2;
    mdl::SelectorStates(keys[1])[0] = {7, 1};
    mdl::IkStates(keys[1])[0] = 1;
    keys[2].previous = 1;
    keys[2].frame = 49;
    keys[2].allocated = keys[2].visible = 1;
    mdl::SelectorStates(keys[2])[0] = {-1, 0};
    mdl::IkStates(keys[2])[0] = 0;
}

void AttachCameraAndAccessory(Fixture& fixture) {
    auto& app = *fixture.app;
    auto& key = app.CameraKeys()[0];
    key.parentModel = 0;
    key.parentBone = 6;
    key.eye[0] = .75f;
    key.eye[2] = -45;
    key.target[1] = .125f;
    const auto path = fixture.directory / L"attached.x";
    WriteAccessory(path);
    auto& accessory = AddFixtureAccessory(fixture, 3, path, "attached");
    accessory.parentModel = 0;
    accessory.parentBone = 6;
    accessory.position[1] = 1.25f;
    accessory.rotation[2] = -.15f;
    accessory.scale = .375f;
    accessory.visible = 1;
    app.SelectedAccessorySlot() = 3;
    fixture.Pick(panel::kAccessoryCombo, 0);
    RegisterAccessoryKey(&app, 0, 3);
}

// Give both cameras the same PMM inputs and independent poses from the two solvers.
void CheckAttachedView(MMDApp& app, ReferenceScene& ref, NativeMmdQueries& queries) {
    auto original = std::make_unique<MMDApp>();
    original->state = app.state;
    original->SceneLight() = app.SceneLight();
    original->ModelSlot(0) = ref.model.get();
    original->ModelSlot(7) = ref.parent->model.get();
    std::memcpy(original->state.reservedLightDirection, app.LightDirection(), sizeof(float) * 3);
    const auto frame = SetupFrameWorldTransform(&app);
    ApplyOriginalCamera(ref.module, *original);
    auto compare = [](const D3DMATRIX& actual, const D3DMATRIX& expected, const char* what) {
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                Near(actual.m[row][col], expected.m[row][col], what);
    };
    D3DMATRIX world{}, view{}, placement{};
    auto* device = original->Renderer()->device;
    Hr(device->GetTransform(D3DTS_WORLD, &world), "read original attached world");
    Hr(device->GetTransform(D3DTS_VIEW, &view), "read original attached view");
    compare(frame.world, world, "camera after simulation");
    compare(frame.view, view, "view after simulation");
    queries.Sync(*original);
    queries.Call<D3DMATRIX*>("ExpGetAcsWorldMat", &placement, 0);
    compare(AccessoryWorldMatrix(app, *app.AccessorySlot(3)), placement,
            "accessory after simulation");
}

void CheckDeformationPipeline(OriginalPhysicsModule& binary, bool parented) {
    Fixture fixture(true);
    Check(fixture.ready, "D3D9 fixture unavailable");
    const auto path = fixture.directory / L"deformation.pmx";
    WriteComplexModel(path, true, true);
    auto& app = *fixture.app;
    auto& child = fixture.LoadModelFile(path, 0, parented ? 1 : 0);
    ReferenceScene ref(binary, fixture, path);
    auto& native = *ref.model;
    SeedMotion(child);
    SeedMotion(native);
    std::unique_ptr<NativeMmdQueries> queries;
    if (parented) {
        const auto parentPath = fixture.directory / L"parent.pmd";
        WriteModel(parentPath);
        auto& parent = fixture.LoadModelFile(parentPath, 7, 2);
        child.comboSelIndex2 = 2;
        parent.comboSelIndex2 = 1;
        SeedParentMotion(child, parent);
        ref.parent = std::make_unique<OriginalModel>(binary, fixture, parentPath, 1, true);
        SeedParentMotion(native, *ref.parent->model);
        fixture.Pick(panel::kMainComboModel, 1);
        ApplyModelComboSelection(&app);
        AttachCameraAndAccessory(fixture);
        fixture.Save(L"parented.pmm");
        fixture.Reload(L"parented.pmm");
        Check(app.ModelSlot(0) && app.ModelSlot(7) && app.ModelSlot(0)->comboSelIndex == 1 &&
                  app.ModelSlot(7)->comboSelIndex == 2 && app.ModelSlot(0)->comboSelIndex2 == 2 &&
                  app.ModelSlot(7)->comboSelIndex2 == 1,
              "PMM restores separate draw and calculation orders");
        ReloadModels(&app);
        ApplyAccessoryTrack(&app, 3);
        const auto* accessory = app.AccessorySlot(3);
        Check(app.CameraParentModel() == 0 && app.CameraParentBone() == 6 &&
                  app.CameraPositionZ() == -45 && accessory && accessory->parentModel == 0 &&
                  accessory->parentBone == 6 && accessory->scale == .375f &&
                  accessory->position[1] == 1.25f && accessory->rotation[2] == -.15f,
              "PMM restores camera and accessory on the simulated bone");
        queries = std::make_unique<NativeMmdQueries>(binary);
    }
    auto& port = *app.ModelSlot(0);
    ConfigurePlayback(app);
    app.CameraMode() = parented;
    app.CameraFov() = 30;
    app.CameraDistance() = -45;
    D3DXMATRIX world;
    D3DXMatrixIdentity(&world);
    omp_set_num_threads(1);

    for (auto* model : {&port, &native}) {
        Check(model->vertexCount == 3 && model->boneCount == 7 && model->morphCount == 4 &&
                  model->pmxAdditionalUvCount == 1,
              "deformation fixture layout");
        // Keep the leg IK on two vertices and skin the morphed vertex to both dynamic bones.
        auto& vertex = model->pmxVertices[1];
        vertex.bone[0] = 5;
        vertex.bone[1] = 6;
    }
    struct Frame {
        int cursor;
        int mode;
        bool settle;
        float group;
        float uv;
    };
    constexpr Frame frames[] = {
        {0, 0, false, 0.f, 0.f},      {24, 0, false, .625f, -.375f},
        {48, 1, true, .75f, .5f},    {49, 1, false, -.375f, .25f},
        {12, 1, true, .125f, -.5f},  {0, 0, false, 0.f, 0.f},
    };
    TrajectoryComparison comparison;
    int previousMode = -1;
    for (const auto& frame : frames) {
        if (frame.mode != previousMode) {
            CmdViewMenu(&app, fixture.window,
                        frame.mode ? MDS_CMD_PHYSICS_ALWAYS : MDS_CMD_PHYSICS_DISABLED);
            ref.Mode(frame.mode);
            previousMode = frame.mode;
        }
        if (parented)
            SeekModelFrame(*app.ModelSlot(7), frame.cursor, frame.mode);
        SeekModelFrame(port, frame.cursor, frame.mode);
        ref.Seek(frame.cursor, frame.mode);
        if (parented) {
            const auto& link = port.boneOrderTable[0];
            const auto& expected = native.boneOrderTable[0];
            const bool attached = frame.cursor >= 12 && frame.cursor < 49;
            Check(link.linkedModel == (attached ? 7 : -1) &&
                      link.linkedModel == expected.linkedModel &&
                      link.linkedBone == expected.linkedBone &&
                      link.windowStart == expected.windowStart &&
                      link.windowEnd == expected.windowEnd &&
                      port.ikChains[0].enabled == native.ikChains[0].enabled &&
                      port.ikChains[0].enabled == (frame.cursor < 49),
                  "PMM parent interval and IK after seek");
        }
        for (auto* model : {&port, &native}) {
            model->morphs[2].value = frame.group;
            model->morphs[3].value = frame.uv;
        }
        app.PhysicsResetPending() = frame.settle;
        app.state.physicsBodiesMoved = 0;
        g_CatchupDtBudget = kStep;
        PhysicsFrame(&app, 0);
        ref.Frame(frame.mode, frame.settle, false);
        if (parented) {
            SameRenderModel(*app.ModelSlot(7), *ref.parent->model);
            if (frame.cursor == 48) {
                const auto& root = port.boneTable[0];
                Near(root.matInit[12], root.matLocal[12] + .5f, "parent motion reaches child root");
            }
        }

        UpdateModelVertexBuffers(&app, &port, &world._11);
        ref.Skin(app, world);
        const auto main = Buffer(port.vertexBuffer);
        const auto edges = Buffer(port.vertexBuffer2);
        const auto nativeMain = Buffer(native.vertexBuffer);
        const auto nativeEdges = Buffer(native.vertexBuffer2);
        ref.CompareFrame(comparison, port, Capture(port), frame.cursor);
        Check(comparison.Passed(), "deformation physics pose");
        const float vertexDelta =
            CompareDeformedBuffer(main, nativeMain, sizeof(mdl::SkinnedVertex<1>),
                                  offsetof(mdl::SkinnedVertexBase, uv));
        const float edgeDelta = CompareDeformedBuffer(edges, nativeEdges, sizeof(mdl::EdgeVertex),
                                                       offsetof(mdl::EdgeVertex, diffuse));
        if (frame.mode == 0) {
            SameRenderModel(port, native);
            Check(main == nativeMain && edges == nativeEdges, "deformation without physics");
        } else {
            // Replay just the skinning pass with identical bone matrices on both sides.
            OriginalModelCalls{binary, &port, app.Renderer()}.Skin(app, world);
            Check(main == Buffer(port.vertexBuffer) && edges == Buffer(port.vertexBuffer2),
                  "skinning the same simulated pose");
        }
        if (parented)
            CheckAttachedView(app, ref, *queries);
        std::printf("deformation parented=%d frame=%d mode=%d reset=%d max vertex=%g outline=%g\n",
                    parented, frame.cursor, frame.mode, frame.settle, vertexDelta, edgeDelta);
    }
}

void CheckSynchronization(const std::filesystem::path& original) {
    OriginalPhysicsModule binary(original);
    CheckDeformationPipeline(binary, false);
    CheckDeformationPipeline(binary, true);
    Fixture fixture(true);
    Check(fixture.ready, "D3D9 fixture unavailable");
    const auto path = fixture.directory / L"sync.pmx";
    WriteComplexModel(path, true);
    auto& port = fixture.LoadModelFile(path, 0, 0);
    ReferenceScene ref(binary, fixture, path);
    auto& source = *ref.model;
    Check(port.boneCount == source.boneCount && port.rigidCount == source.rigidCount,
          "synchronization fixture layout");
    const auto compareBodies = [&](int frame, bool kinematic, const char* stage) {
        Sample a, b;
        for (unsigned i = 0; i < port.rigidCount; ++i) {
            Check(port.rigidTable[i].mode == source.rigidTable[i].mode, "rigid mode");
            if ((port.rigidTable[i].mode == 0) != kinematic)
                continue;

            const auto capture = [&](Sample& sample, const btRigidBody& body) {
                sample.Section("rigid[" + std::to_string(i) + "]");
                sample.Transform(body.getWorldTransform());
                if (!kinematic) {
                    sample.Vector(body.getLinearVelocity());
                    sample.Vector(body.getAngularVelocity());
                    sample.Vector(body.getInterpolationLinearVelocity());
                    sample.Vector(body.getInterpolationAngularVelocity());
                }
            };
            capture(a, *port.rigidTable[i].body);
            capture(b, *source.rigidTable[i].body);
        }
        Check(!a.values.empty(), "expected synchronized bodies");
        Compare(a, b, frame, stage, 0);
    };

    for (int frame = 0; frame < 12; ++frame) {
        // Both sides start each probe from the same pose, without accumulated solver drift.
        for (unsigned i = 0; i < port.boneCount; ++i) {
            D3DXMATRIX pose;
            D3DXMatrixRotationY(&pose, (frame + i) * 0.03f);
            pose._41 = frame * 0.125f;
            pose._42 = i * 0.05f;
            if (frame == 11 && i == 6)
                pose._41 += 20;
            d3dx::StoreMatrix(port.boneTable[i].matInit, pose);
            d3dx::StoreMatrix(source.boneTable[i].matInit, pose);
        }
        ModelKinematicSync(&port);
        ref.Sync();
        fixture.physics->world->stepSimulation(kStep, 10, kStep);
        ref.scene.world->stepSimulation(kStep, 10, kStep);
        compareBodies(frame, true, "kinematic");
        ModelDynamicReseat(&port);
        ref.Reseat();
        compareBodies(frame, false, "reseat");
        const auto before = port.rigidTable[1].body->getWorldTransform().getOrigin();
        if (frame == 11) {
            for (auto* body : {port.rigidTable[1].body, source.rigidTable[1].body}) {
                body->setLinearVelocity(btVector3(1, 2, 3));
                body->setAngularVelocity(btVector3(4, 5, 6));
                body->setInterpolationLinearVelocity(btVector3(7, 8, 9));
                body->setInterpolationAngularVelocity(btVector3(10, 11, 12));
            }
        }
        ModelPhysicsReadback(&port);
        ref.Readback();
        compareBodies(frame, false, "stretch correction");
        if (frame == 11)
            Check(!(port.rigidTable[1].body->getWorldTransform().getOrigin() == before),
                  "stretched joint must move the second body");
        Sample actual, expected;
        CaptureBones(actual, port);
        CaptureBones(expected, source);
        Compare(actual, expected, frame, "readback", 0);
    }
}

std::vector<Sample> Run(const std::filesystem::path& externalModel,
                        const std::filesystem::path& original, int frames, bool stages,
                        const std::filesystem::path& report = {}, bool* matched = nullptr,
                        bool referencePrefix = false,
                        const physics_test::PoseTolerance& tolerance = {},
                        const std::filesystem::path& boneOutput = {},
                        const std::filesystem::path& portOutput = {}) {
    const auto openTrajectory = [](const std::filesystem::path& path) {
        std::ofstream stream;
        if (!path.empty()) {
            stream.open(path);
            Check(stream.good(), "open bone trajectory");
            stream << std::setprecision(9);
        }
        return stream;
    };
    auto boneFrames = openTrajectory(boneOutput);
    auto portFrames = openTrajectory(portOutput);
    // The original x86 CRT sets up the FPU. Create the D3D device afterwards, as MMD does.
    std::unique_ptr<OriginalPhysicsModule> binary;
    if (!original.empty())
        binary = std::make_unique<OriginalPhysicsModule>(original);
    Fixture f(true);
    Check(f.ready, "D3D9 fixture unavailable");
    const auto modelPath = externalModel.empty() ? f.directory / L"physics.pmx" : externalModel;
    if (externalModel.empty())
        WriteComplexModel(modelPath, true);
    auto& model = f.LoadModelFile(modelPath, 0, 0);
    std::printf("port PMX loaded: bones=%u rigids=%u joints=%u\n", model.boneCount,
                model.rigidCount, model.jointCount);
    std::fflush(stdout);
    Check(model.rigidCount > 0 && model.jointCount > 0 && model.ikChainCount > 0,
          "physics PMX must contain rigid bodies, joints and IK");
    auto& app = *f.app;
    ConfigurePlayback(app);
    SeedMotion(model);
    std::vector<Sample> trajectory;
    TrajectoryComparison comparison;
    comparison.tolerance = tolerance;
    std::unique_ptr<ReferenceScene> reference;
    if (binary) {
        reference = std::make_unique<ReferenceScene>(*binary, f, modelPath);
        SeedMotion(*reference->model);
        if (stages)
            Compare(Capture(model), Capture(*reference->model, true), -1, "load", 0);
        else
            reference->CompareFrame(comparison, model, Capture(model), -1);
    }
    for (int frame = 0; frame < frames; ++frame) {
        const int mode =
            frame < 5 || (frame >= 240 && frame < 245) ? 0 : (frame >= 360 && frame < 420 ? 3 : 1);
        const bool settle = frame == 5 || frame == 180 || frame == 245 || frame == 360;
        const bool moved = frame == 390;
        if (app.PlaybackPhysicsMode() != mode || frame == 0)
            CmdViewMenu(&app, f.window,
                        mode == 0 ? MDS_CMD_PHYSICS_DISABLED
                                  : (mode == 3 ? MDS_CMD_PHYSICS_TRACE : MDS_CMD_PHYSICS_ALWAYS));
        const int cursor = frame == 180 ? 48 : frame % 120;
        SeekModelFrame(model, cursor, mode);
        app.PhysicsResetPending() = settle;
        app.state.physicsBodiesMoved = moved;
        g_CatchupDtBudget = kStep;
#if defined(_M_X64)
        if (reference && stages) {
            reference->Mode(mode);
            reference->Seek(cursor, mode);
            Compare(Capture(model), Capture(*reference->model, true), frame, "seek", 0);
            SolverPoolProbe referenceSolver(reference->scene.solver), portSolver(f.physics->solver);
            WorldStageProbe referenceProbe(*reference->model, true), portProbe(model, false);
            std::vector<std::unique_ptr<ConstraintRowProbe>> portRows, referenceRows;
            for (unsigned i = 0; i < model.jointCount; ++i) {
                portRows.push_back(
                    std::make_unique<ConstraintRowProbe>(f.physics->world->getConstraint(i)));
                referenceRows.push_back(
                    std::make_unique<ConstraintRowProbe>(reference->scene.world->getConstraint(i)));
            }
            reference->Frame(mode, settle, moved, [&](const char* stage) {
                if (std::strcmp(stage, "pose0") == 0 || std::strcmp(stage, "pose1") == 0) {
                    const bool after = std::strcmp(stage, "pose1") == 0;
                    ModelApplyMorphs(&model);
                    SetPhysicsMode(&model, after, app.ModelSlots(), !after && settle ? 0 : mode);
                } else if (std::strcmp(stage, "sync") == 0) {
                    f.physics->world->setGravity(FixtureGravity());
                    ModelKinematicSync(&model);
                    if (frame >= 5)
                        reference->CompareRows(model, frame);
                } else if (std::strcmp(stage, "reseat") == 0) {
                    ModelDynamicReseat(&model);
                } else if (std::strcmp(stage, "readback") == 0) {
                    ModelPhysicsReadback(&model);
                } else {
                    f.physics->world->stepSimulation(kStep, 10, kStep);
                    Check(portSolver.samples.size() == referenceSolver.samples.size(),
                          "solver call count");
                    for (std::size_t i = 0; i < portSolver.samples.size(); ++i)
                        Compare(portSolver.samples[i], referenceSolver.samples[i], frame,
                                "solver setup", 0);
                    portSolver.samples.clear();
                    referenceSolver.samples.clear();
                    for (unsigned i = 0; i < model.jointCount; ++i) {
                        Check(portRows[i]->samples.size() == referenceRows[i]->samples.size(),
                              "row call count");
                        for (std::size_t j = 0; j < portRows[i]->samples.size(); ++j)
                            Compare(portRows[i]->samples[j], referenceRows[i]->samples[j], frame,
                                    "solver rows", 0);
                        portRows[i]->samples.clear();
                        referenceRows[i]->samples.clear();
                    }
                    const char* phaseNames[] = {"predict", "solve", "integrate"};
                    for (std::size_t phase = 0; phase < portProbe.samples.size(); ++phase) {
                        if (phase % 3 == 1)
                            Compare(portProbe.contacts[phase / 3],
                                    referenceProbe.contacts[phase / 3], frame, "contacts", 0);
                        Compare(portProbe.samples[phase], referenceProbe.samples[phase], frame,
                                phaseNames[phase % 3], 0);
                    }
                    portProbe.contacts.clear();
                    referenceProbe.contacts.clear();
                    Check(portProbe.samples.size() == referenceProbe.samples.size(),
                          "world phase count");
                    portProbe.samples.clear();
                    referenceProbe.samples.clear();
                }
                Compare(Capture(model), Capture(*reference->model, true), frame, stage, 0);
            });
            app.PhysicsResetPending() = 0;
        } else
#endif
            PhysicsFrame(&app, 0);
        trajectory.push_back(Capture(model));
        if (portFrames.is_open())
            WriteBoneFrame(portFrames, frame, model);
        if (reference && !stages) {
            reference->Mode(mode);
            reference->Seek(cursor, mode);
            reference->Frame(mode, settle, moved);
            reference->CompareFrame(comparison, model, trajectory.back(), frame);
            if (boneFrames.is_open())
                WriteBoneFrame(boneFrames, frame, *reference->model);
        }
        Check(app.PhysicsResetPending() == 0, "settle request was not consumed");
    }
    if (externalModel.empty() && frames >= 20) {
        const auto digest = TrajectoryDigest(trajectory, 20);
        std::printf("generated PMX first 20 frames digest: %016llX\n",
                    static_cast<unsigned long long>(digest));
        std::fflush(stdout);
#if defined(_M_X64)
        const auto signature = D3dxMathSignature();
        std::printf("D3DX math signature: %016llX\n", static_cast<unsigned long long>(signature));
        if (std::getenv("MDS_PHYSICS_TRACE"))
            DumpTrajectoryPrefix(trajectory, 20);
        if (referencePrefix)
            Check(digest == ExpectedTrajectoryDigest(signature),
                  "reference-derived PMX trajectory prefix");
#endif
    }
    Check(f.physics->world->getNumConstraints() == static_cast<int>(model.jointCount),
          "trajectory changed the constraint count");
    std::printf("physics trajectory: %d frames, %zu values/frame\n", frames,
                trajectory.back().values.size());
    if (boneFrames.is_open())
        Check(boneFrames.flush().good(), "write original bone trajectory");
    if (portFrames.is_open())
        Check(portFrames.flush().good(), "write port bone trajectory");
    if (reference) {
        comparison.Report(report, frames);
        if (matched)
            *matched = comparison.Passed();
    }
    return trajectory;
}

void CheckLifecycle(const std::filesystem::path& externalModel = {}) {
    Fixture f(true);
    Check(f.ready, "D3D9 fixture unavailable");
    const auto path = externalModel.empty() ? f.directory / L"lifecycle.pmx" : externalModel;
    if (externalModel.empty())
        WriteComplexModel(path, true);
    auto& first = f.LoadModelFile(path, 0, 0);
    auto& second = f.LoadModelFile(path, kModelSlotCount - 1, 1);
    first.comboSelIndex = 1;
    second.comboSelIndex = 2;
    auto& app = *f.app;
    app.CameraMode() = 0;
    app.SetSelectedModelSlot(0);
    app.state.messageSeen = 1;
    app.PlaybackActive() = 1;
    app.GravityMagnitude() = 9.8f;
    app.GravityDirection()[0] = app.GravityDirection()[2] = 0;
    app.GravityDirection()[1] = -1;
    CmdViewMenu(&app, f.window, MDS_CMD_PHYSICS_ALWAYS);
    app.PhysicsResetPending() = 1;
    const auto step = [&] {
        g_CatchupDtBudget = kStep;
        PhysicsFrame(&app, 0);
    };
    for (int frame = 0; frame < 40; ++frame) {
        SeekModelFrame(first, frame, 1);
        SeekModelFrame(second, frame, 1);
        step();
    }
    const int jointCount = first.jointCount + second.jointCount;
    const int bodyCount = first.rigidCount + second.rigidCount + 1;
    auto* world = f.physics->world;
    auto* constraint = FindConstraint(*f.physics, first.jointTable[0].constraint);
    unsigned dynamic = 0;
    while (dynamic < first.rigidCount && first.rigidTable[dynamic].mode == 0)
        ++dynamic;
    Check(dynamic < first.rigidCount, "fixture needs a dynamic rigid body");
    auto* body = first.rigidTable[dynamic].body;
    body->setLinearVelocity(btVector3(1, 2, 3));
    body->setAngularVelocity(btVector3(4, 5, 6));
    body->setInterpolationLinearVelocity(btVector3(7, 8, 9));
    body->setInterpolationAngularVelocity(btVector3(10, 11, 12));
    body->applyCentralForce(btVector3(3, 4, 5));
    const auto interpolation = body->getInterpolationWorldTransform();
    ModelDynamicReseat(&first);
    Check(body->getLinearVelocity() == btVector3(0, 0, 0) &&
              body->getAngularVelocity() == btVector3(0, 0, 0) &&
              body->getInterpolationLinearVelocity() == btVector3(0, 0, 0) &&
              body->getInterpolationAngularVelocity() == btVector3(0, 0, 0),
          "reseat must clear all four velocity vectors");
    Check(body->getInterpolationWorldTransform() == interpolation &&
              body->getTotalForce() == btVector3(3, 4, 5) &&
              FindConstraint(*f.physics, first.jointTable[0].constraint) == constraint,
          "reseat must preserve interpolation pose, force and constraints");
    ModelPhysicsReadback(&first);
    step();

    // Stop requests settling for the next pump; it does not recreate Bullet.
    app.SavedPlaybackPhysicsMode() = 1;
    app.PlaybackActive() = 0;
    app.CurrentFrame() = 48;
    const auto velocity = body->getLinearVelocity();
    StopPlayback(&app);
    Check(app.PhysicsResetPending() == 1 && app.Physics()->world == world &&
              body->getLinearVelocity() == velocity,
          "stop must defer physical reset to the next frame");
    step();
    Check(app.PhysicsResetPending() == 0, "stop settling was not consumed");

    CmdViewMenu(&app, f.window, MDS_CMD_PHYSICS_TRACE);
    app.PhysicsResetPending() = 0;
    app.state.physicsBodiesMoved = 0;
    const auto idle = body->getWorldTransform();
    const auto idleVelocity = body->getLinearVelocity();
    step();
    Check(body->getWorldTransform() == idle && body->getLinearVelocity() == idleVelocity,
          "trace mode must not step while idle");
    app.state.physicsBodiesMoved = 1;
    step();
    Check(app.state.physicsBodiesMoved == 0, "trace drag must consume the moved flag");
    CmdViewMenu(&app, f.window, MDS_CMD_PHYSICS_DISABLED);
    const auto disabled = body->getWorldTransform();
    step();
    Check(body->getWorldTransform() == disabled, "disabled physics must not advance bodies");
    CmdViewMenu(&app, f.window, MDS_CMD_PHYSICS_ALWAYS);
    SeekModelFrame(first, 12, 1);
    SeekModelFrame(second, 12, 1);
    app.PhysicsResetPending() = 1;
    step();
    Check(app.PhysicsResetPending() == 0, "seek must settle before dynamic readback");

    f.Pick(panel::kMainComboModel, 2);
    ApplyModelComboSelection(&app);
    Check(app.SelectedModel() == &second && app.Physics()->world == world &&
              world->getNumConstraints() == jointCount &&
              world->getNumCollisionObjects() == bodyCount,
          "model selection must preserve the shared physics world");
    f.Pick(panel::kMainComboModel, 1);
    ApplyModelComboSelection(&app);
    app.CurrentFrame() = 12;
    f.Save(L"physics-reset.pmm");
    for (int reload = 0; reload < 2; ++reload) {
        f.Reload(L"physics-reset.pmm");
        Check(app.PhysicsResetPending() == 1 && world->getNumConstraints() == jointCount &&
                  world->getNumCollisionObjects() == bodyCount,
              "PMM reload must replace bodies and joints without leaking them");
        Check(app.ModelSlot(0) && app.ModelSlot(kModelSlotCount - 1),
              "PMM reload must preserve sparse model slots");
        for (int slot : {0, kModelSlotCount - 1}) {
            auto& model = *app.ModelSlot(slot);
            for (unsigned i = 0; i < model.rigidCount; ++i) {
                const auto& rigid = *model.rigidTable[i].body;
                Check(rigid.getLinearVelocity() == btVector3(0, 0, 0) &&
                          rigid.getAngularVelocity() == btVector3(0, 0, 0),
                      "PMM reload must create bodies with zero velocity");
            }
        }
        step();
        Check(app.PhysicsResetPending() == 0, "PMM reset was not consumed");
        Capture(*app.ModelSlot(0));
        Capture(*app.ModelSlot(kModelSlotCount - 1));
    }
    ReleaseSceneModels(app);
    Check(world->getNumConstraints() == 0 && world->getNumCollisionObjects() == 1,
          "model release must leave only the ground body");
    std::puts("physics stop/seek/mode/model/PMM lifecycle passed");
}
} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetEnvironmentVariableW(L"OMP_NUM_THREADS", L"1");
    SetWindowsHookExA(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    std::filesystem::path model, original, report, boneOutput, portOutput;
    int frames = 600;
    bool stages = false, kernels = false, referencePrefix = false, sync = false;
    physics_test::PoseTolerance tolerance;
    std::string dispatch = "native";
    try {
        if (argc == 4 && std::strcmp(argv[1], "--compare-bones") == 0)
            return CompareBoneFiles(argv[2], argv[3]) ? 0 : 1;
        const auto number = [](const char* text) {
            std::size_t consumed = 0;
            const double value = std::stod(text, &consumed);
            Check(text[consumed] == '\0', "invalid physics tolerance value");
            return value;
        };
        for (int i = 1; i < argc; i += 2) {
            Check(i + 1 < argc, "missing option value");
            if (std::strcmp(argv[i], "--model") == 0)
                model = std::filesystem::absolute(argv[i + 1]);
            else if (std::strcmp(argv[i], "--original") == 0)
                original = std::filesystem::absolute(argv[i + 1]);
            else if (std::strcmp(argv[i], "--report") == 0)
                report = std::filesystem::absolute(argv[i + 1]);
            else if (std::strcmp(argv[i], "--original-bones") == 0)
                boneOutput = std::filesystem::absolute(argv[i + 1]);
            else if (std::strcmp(argv[i], "--port-bones") == 0)
                portOutput = std::filesystem::absolute(argv[i + 1]);
            else if (std::strcmp(argv[i], "--sync") == 0)
                sync = std::stoi(argv[i + 1]) != 0;
            else if (std::strcmp(argv[i], "--frames") == 0)
                frames = std::stoi(argv[i + 1]);
            else if (std::strcmp(argv[i], "--kernels") == 0)
                kernels = std::stoi(argv[i + 1]) != 0;
            else if (std::strcmp(argv[i], "--stages") == 0)
                stages = std::stoi(argv[i + 1]) != 0;
            else if (std::strcmp(argv[i], "--reference-prefix") == 0)
                referencePrefix = std::stoi(argv[i + 1]) != 0;
            else if (std::strcmp(argv[i], "--position-tolerance") == 0)
                tolerance.position = number(argv[i + 1]);
            else if (std::strcmp(argv[i], "--rotation-tolerance-degrees") == 0)
                tolerance.rotationDegrees = number(argv[i + 1]);
            else if (std::strcmp(argv[i], "--d3dx-dispatch") == 0)
                dispatch = argv[i + 1];
            else
                Check(false, "unknown physics trajectory option");
        }
#if defined(_M_X64)
        std::unique_ptr<ScopedD3dxDispatch> selectedDispatch;
        if (dispatch != "native")
            selectedDispatch = std::make_unique<ScopedD3dxDispatch>(dispatch);
        if (kernels) {
            CheckKernels(original);
            return 0;
        }
#else
        Check(dispatch == "native", "D3DX dispatch oracle is x64 only");
        Check(!kernels, "collision oracle digest is x64 only");
        Check(!stages, "solver stage comparison is x64 only");
#endif
        Check(frames > 0, "frame count must be positive");
        if (sync) {
            Check(!original.empty(), "--sync requires --original");
            CheckSynchronization(original);
            return 0;
        }
        Check(tolerance.Valid(),
              "position tolerance must be finite and nonnegative; rotation must be 0..180 degrees");
        Check(!stages || !original.empty(), "stage comparison requires --original");
        Check(report.empty() || !original.empty(), "comparison report requires --original");
        Check(boneOutput.empty() || (!original.empty() && !stages),
              "--original-bones requires a full original trajectory");
        Check(portOutput.empty() || (!stages && portOutput != boneOutput),
              "--port-bones requires a distinct output and a full trajectory");
        bool matched = true;
        const auto first = Run(model, original, frames, stages, report, &matched, referencePrefix,
                               tolerance, boneOutput, portOutput);
        const auto second = Run(model, {}, frames, false, {}, nullptr, referencePrefix, tolerance);
        for (int i = 0; i < frames; ++i)
            Compare(first[i], second[i], i, "fresh reload", 0);
        CheckLifecycle();
        if (!model.empty())
            CheckLifecycle(model);
        Check(matched, "reference trajectory exceeded tolerance; see the complete report");
        Check(dialogs == 0, "unexpected dialog in physics fixture");
        std::puts("physics trajectory and fresh reload passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "physics trajectory: %s\n", error.what());
        return std::strcmp(error.what(), "D3D9 fixture unavailable") == 0 ? 77 : 1;
    }
}
