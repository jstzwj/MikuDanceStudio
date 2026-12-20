#include "control_object.h"

#include <cmath>
#include <cstring>

#include "MMDExport.h"
#include "mmhack_api.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"
#include "sas_exec.h"

namespace mme {
namespace {

bool IsAccessory(const std::string& name)
{
    if (g_context) {
        if (auto* model = g_context->modelsByName.First(name))
            return model->kind() == 0;
    }
    return name.size() >= 2 && !_stricmp(name.c_str() + name.size() - 2, ".x");
}

void ReadAccessoryItem(D3DXMATRIX& value, int index, AccessoryItem item)
{
    switch (item) {
    case AccessoryItem::X: value._41 = ExpGetAcsX(index); break;
    case AccessoryItem::Y: value._41 = ExpGetAcsY(index); break;
    case AccessoryItem::Z: value._41 = ExpGetAcsZ(index); break;
    case AccessoryItem::XYZ:
        value._41 = ExpGetAcsX(index);
        value._42 = ExpGetAcsY(index);
        value._43 = ExpGetAcsZ(index);
        break;
    case AccessoryItem::Rx: value._41 = ExpGetAcsRx(index); break;
    case AccessoryItem::Ry: value._41 = ExpGetAcsRy(index); break;
    case AccessoryItem::Rz: value._41 = ExpGetAcsRz(index); break;
    case AccessoryItem::Rxyz:
        value._41 = ExpGetAcsRx(index);
        value._42 = ExpGetAcsRy(index);
        value._43 = ExpGetAcsRz(index);
        break;
    case AccessoryItem::Size: value._41 = ExpGetAcsSi(index); break;
    case AccessoryItem::Transparency: value._41 = ExpGetAcsTr(index); break;
    }
}

struct ControlValue {
    D3DXMATRIX matrix;
    bool transform = false;

    ControlValue() { D3DXMatrixIdentity(&matrix); }
    ControlValue(const D3DMATRIX& world) : matrix(world), transform(true) {}

    float scalar() const
    {
        if (!transform)
            return matrix._41;
        return std::sqrt(matrix._11 * matrix._11 + matrix._12 * matrix._12 + matrix._13 * matrix._13);
    }
};

ControlValue ReadControl(const SasControlObject& control, ModelData* model,
                         std::optional<int> attachedBone)
{
    ControlValue value;
    if (!model) {
        if (IsAccessory(control.objectName))
            D3DXMatrixScaling(&value.matrix, 10.0f, 10.0f, 10.0f);
        value.transform = control.itemName.empty();
        return value;
    }
    if (control.itemName.empty())
        return model->plan().world;

    const int index = model->plan().hostIndex;
    if (index < 0)
        return value;
    if (attachedBone) {
        if (*attachedBone >= 0)
            return ExpGetPmdBoneWorldMat(index, *attachedBone);
        return value;
    }

    const auto* item = model->findNameIndex(control.itemName);
    if (!item)
        return value;
    if (model->kind() == 0)
        ReadAccessoryItem(value.matrix, index, static_cast<AccessoryItem>(*item));
    else if (*item < 0)
        value.matrix._41 = ExpGetPmdMorphValue(index, -1 - *item);
    else
        return ExpGetPmdBoneWorldMat(index, *item);
    return value;
}

} // namespace

const ControlObjects::Attachment& ControlObjects::attachment()
{
    if (attachment_)
        return *attachment_;
    auto& parent = attachment_.emplace();
    unsigned long long id = 0;
    int bone = -1;
    if (g_context && GetAcsAttachedPmd(owner_.objectId(), &id, &bone) && id) {
        const auto it = g_context->modelRegistry.find(id);
        if (it != g_context->modelRegistry.end())
            parent = {it->second, bone};
    }
    return parent;
}

ModelData* ControlObjects::resolve(const SasControlObject& control)
{
    const auto& name = control.objectName;
    if (g_context) {
        if (auto* model = g_context->modelsByName.Find(name, owner_.plan().renderOrder))
            return model;
    }
    if (name == "(self)")
        return &owner_;
    if (name == "(OffscreenOwner)")
        return offscreenOwner_;
    if (name == "(AttachedModel)" && owner_.kind() == 0)
        return attachment().model;
    return nullptr;
}

void ControlObjects::bind(ID3DXEffect& effect, const SasControlObject& control)
{
    auto* model = resolve(control);
    if (control.output == ControlOutput::Visibility) {
        effect.SetBool(control.param, model && model->plan().visible);
        return;
    }
    std::optional<int> bone;
    if (owner_.kind() == 0 && control.itemName == "(AttachedBone)") {
        const auto& parent = attachment();
        bone = model == parent.model ? parent.bone : -1;
    }
    const auto value = ReadControl(control, model, bone);
    switch (control.output) {
    case ControlOutput::Scalar:
        effect.SetFloat(control.param, value.scalar());
        break;
    case ControlOutput::Vector3:
    case ControlOutput::Vector4:
        effect.SetFloatArray(control.param, value.matrix.m[3],
                             control.output == ControlOutput::Vector3 ? 3 : 4);
        break;
    case ControlOutput::Matrix:
        effect.SetMatrix(control.param, &value.matrix);
        break;
    case ControlOutput::Visibility:
        break;
    }
}

} // namespace mme
