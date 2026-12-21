#pragma once

#include "effect_engine.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "sas_interpreter.h"

#include <memory>

// Construct the engine without installing the application's window hooks.
class MmeTestRuntime {
public:
    explicit MmeTestRuntime(IDirect3DDevice9* device, bool mipFilter = true)
        : context_(std::make_unique<mme::MmeContext>(device)) {
        mme::g_context = context_.get();
        mme::MmeEngineInit(device, mipFilter);
    }

    void closeContext() {
        mme::g_context = nullptr;
        context_.reset();
    }

    ~MmeTestRuntime() {
        mme::SasSetHostCallbacks({});
        closeContext();
        mme::MmeEngineTerm();
    }

private:
    std::unique_ptr<mme::MmeContext> context_;
};
