// Let both engines run their actual menu commands without opening a modal file picker.
#include <windows.h>
#include <commdlg.h>

BOOL WINAPI PickMappingFile(OPENFILENAMEA*);
#define GetOpenFileNameA PickMappingFile
#define GetSaveFileNameA PickMappingFile
#include "../third_party/mmeffect/src/mmeffect/mme_dlg.cpp"
