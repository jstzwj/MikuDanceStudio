#pragma once

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/bone_binding.hpp"

#include <vector>

namespace mikudancestudio {

class OutsideParentDialog {
public:
    explicit OutsideParentDialog(MMDApp& app) : app_(app) {}
    static INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM command, LPARAM data);

    void Initialize(HWND dialog);
    void Command(int id, int notification);
    bool Registered() const { return registered_; }
    mdl::BoneOrderEntry* CurrentBinding();

private:
    void SelectSource();
    void PopulateTargetBones(bool restore);
    void SelectTargetBone();
    void Preview();
    void RegisterBindings();
    void RegisterPose();
    void FinishRegistration(bool pose);

    MMDApp& app_;
    HWND dialog_ = nullptr;
    std::vector<mdl::BoneOrderEntry> bindings_;
    bool registered_ = false;
};

} // namespace mikudancestudio
