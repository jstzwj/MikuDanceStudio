#include "mmhack_state.h"

const wchar_t* MmhGetMaterialName(unsigned long long objectId, unsigned long index, int kind)
{
    const auto* material = g_mmh.objects.material(objectId, index);
    if (!material)
        return nullptr;

    const auto& name = kind == 0 ? material->japaneseName : material->englishName;
    return name.empty() ? nullptr : name.c_str();
}
