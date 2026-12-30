#pragma once

#include <windows.h>
#include <string>

namespace mme {
class ModelData;

std::wstring MmeDlgSubsetRowLabel(const ModelData& model, int subset, bool english);

HWND MmeDlgCreateAssignmentDialog(HINSTANCE instance, HWND owner);
void MmeDlgOpenAssignmentDialog();
void MmeDlgLoadSceneMapping(const char* path);
void MmeDlgSceneMappingLoaded();
void MmeDlgCloseAssignmentDialog();
void MmeDlgForgetModel(ModelData* model);
void MmeDlgRefreshAssignments(bool refreshEffects = false);

} // namespace mme
