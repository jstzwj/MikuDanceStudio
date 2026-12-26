#pragma once
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include <new>

namespace mikudancestudio {

// The slot is visible to window callbacks during loading. Ownership passes to
// the scene only after the file and any saved project state have been read.
class PendingModel {
public:
    explicit PendingModel(mdl::ModelRecord*& slot) : slot_(slot) {
        if (!slot_)
            Create();
    }
    PendingModel(const PendingModel&) = delete;
    PendingModel& operator=(const PendingModel&) = delete;

    ~PendingModel() {
        if (owned_ && slot_ == owned_)
            ClearModelSlot(slot_);
    }

    bool Load(MMDApp& app, const wchar_t* path, bool showMessages = false) {
        if (!owned_ || slot_ != owned_)
            return false;
        if (attempted_) {
            ModelDispose(owned_);
            ::new (owned_) mdl::ModelRecord{};
            ModelInitDefaults(owned_);
        }
        attempted_ = true;
        return ModelLoadPMD(owned_, static_cast<HWND>(app.Hwnd()), path, app.Renderer(),
                            showMessages, app.EnglishUI(), app.Physics(), app.PathWorkspace());
    }

    void Replace() {
        if (owned_ && owned_ == slot_) {
            ClearModelSlot(slot_);
            Create();
        }
    }

    void Commit() { owned_ = nullptr; }

private:
    void Create() {
        slot_ = owned_ = new (std::nothrow) mdl::ModelRecord{};
        if (owned_)
            ModelInitDefaults(owned_);
        attempted_ = false;
    }
    mdl::ModelRecord*& slot_;
    mdl::ModelRecord* owned_ = nullptr;
    bool attempted_ = false;
};
} // namespace mikudancestudio
