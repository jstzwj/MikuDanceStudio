#pragma once

namespace mikudancestudio {
namespace mdl {
struct ModelRecord;
}

bool HasActiveBone(const mdl::ModelRecord* model);

// Consume a viewport click using the bone markers' projected client positions.
bool PickBoneAtPoint(mdl::ModelRecord& model, int x, int y, int physicsMode, bool additive);
void SelectBonesInScreenRect(mdl::ModelRecord& model, int left, int top, int right, int bottom,
                             bool additive);
void FinishBoneBoxSelection(mdl::ModelRecord& model, bool additive);
}
