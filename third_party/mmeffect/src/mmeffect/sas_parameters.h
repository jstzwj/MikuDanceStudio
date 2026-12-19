#pragma once

#include "sas_exec.h"

namespace mme {

class SasParameter {
public:
    SasParameter(SasEffect& owner, D3DXHANDLE handle, const D3DXPARAMETER_DESC& desc);

    D3DXHANDLE annotation(const char* name) const;
    bool string(const char* name, std::string& value, bool required = false) const;
    bool literal() const { return (desc.Flags & 1) != 0; }
    bool readError(const char* name) const;
    bool resolvePath(const std::string& file, std::string& path) const;

    SasEffect& owner;
    ID3DXEffect* effect;
    D3DXHANDLE handle;
    const D3DXPARAMETER_DESC& desc;

private:
    std::vector<std::pair<const char*, D3DXHANDLE>> annotations_;
};

bool SasRegisterParameters(SasEffect& sas, UINT count);
SasBindings SasResolveBindings(ID3DXEffect* effect);
bool SasRegisterResource(const SasParameter& parameter, SasSemanticId semantic);

} // namespace mme
