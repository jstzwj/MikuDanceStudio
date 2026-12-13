#pragma once

#include <cstdint>
#include <cstdlib>
#include <new>
#include <type_traits>
#include <utility>

#include "mikudancestudio/clipboard_layout.hpp"

namespace mikudancestudio::editor {

template <class T> T* AllocateRecords(std::size_t count) {
    static_assert(std::is_trivial_v<T>);
    if (!count)
        return nullptr;
    auto* records = static_cast<T*>(std::calloc(count, sizeof(T)));
    if (!records)
        throw std::bad_alloc();
    return records;
}

template <class T> void ReleaseRecords(T* records, std::uint32_t count) noexcept {
    if constexpr (std::is_same_v<T, mdl::DisplayClipboardRecord>) {
        if (records) {
            for (std::uint32_t i = 0; i < count; ++i) {
                std::free(records[i].ikStates);
                std::free(records[i].selectorStates);
            }
        }
    }
    std::free(records);
}

// Construct a complete replacement before publishing any part of a copy.
// A range edit uses the same records temporarily and never changes the clipboard.
template <class T> class ClipboardBuffer {
public:
    explicit ClipboardBuffer(std::size_t count)
        : records_(AllocateRecords<T>(count)), count_(static_cast<std::uint32_t>(count)) {}
    ~ClipboardBuffer() { ReleaseRecords(records_, count_); }
    ClipboardBuffer(const ClipboardBuffer&) = delete;
    ClipboardBuffer& operator=(const ClipboardBuffer&) = delete;

    T& operator[](std::size_t i) { return records_[i]; }
    std::uint32_t size() const { return count_; }

    void Replace(T*& records, std::uint32_t& count) noexcept {
        std::swap(records, records_);
        std::swap(count, count_);
    }

private:
    T* records_;
    std::uint32_t count_;
};

} // namespace mikudancestudio::editor
