#pragma once

// Scoped Win32 substitutes for a single mapped reference image.
namespace {
struct ReferenceImport {
    IMAGE_THUNK_DATA* slot = nullptr;
    ULONG_PTR previous = 0;
    ReferenceImport(OriginalPhysicsModule& image, const char* symbol, FARPROC replacement) {
        auto* base = image.Function<unsigned char*>(0);
        const auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        auto* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
            base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        for (; descriptor->Name; ++descriptor) {
            auto* names =
                reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
            auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots) {
                if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
                    !std::strcmp(
                        reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)
                            ->Name,
                        symbol)) {
                    slot = slots;
                    previous = slot->u1.Function;
                    Write(reinterpret_cast<ULONG_PTR>(replacement));
                    return;
                }
            }
        }
        Check(false, "original import not found");
    }
    void Write(ULONG_PTR address) {
        DWORD protection;
        Check(VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection) != FALSE,
              "original IAT protection");
        slot->u1.Function = address;
        VirtualProtect(slot, sizeof(*slot), protection, &protection);
    }
    void Restore() {
        if (slot)
            Write(previous);
        slot = nullptr;
    }
    ~ReferenceImport() { Restore(); }
};
} // namespace
