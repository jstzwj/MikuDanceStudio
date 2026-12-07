#pragma once

namespace mikudancestudio {

// The panel and the missing-accessory prompt differ only in the first label.
#define MDS_ACCESSORY_FILTER_TYPES                                                                 \
    L"*.x;*.vac\0"                                                                                 \
    L"x files(*.x)\0*.x\0"                                                                         \
    L"vac files(*.vac)\0*.vac\0"                                                                   \
    L"All Files(*.*)\0*.*\0"

inline constexpr wchar_t kAccessoryFilterJp[] =
    L"読込可能ファイル(*.x,*.vac)\0" MDS_ACCESSORY_FILTER_TYPES;
inline constexpr wchar_t kAccessoryFilterEn[] =
    L"accessory files(*.x,*.vac)\0" MDS_ACCESSORY_FILTER_TYPES;
inline constexpr wchar_t kMissingAccessoryFilterEn[] =
    L"accessory file(*.x,*.vac)\0" MDS_ACCESSORY_FILTER_TYPES;

#undef MDS_ACCESSORY_FILTER_TYPES

} // namespace mikudancestudio
