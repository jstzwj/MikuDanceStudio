#pragma once

#include <ostream>
#include <type_traits>

namespace mikudancestudio::binary {

// Each argument is an on-disk field. Keep runtime structure padding out of the stream.
template <class... Fields> void Write(std::ostream& file, const Fields&... fields) {
    static_assert((std::is_trivially_copyable_v<Fields> && ...));
    static_assert((!std::is_pointer_v<Fields> && ...));
    (file.write(reinterpret_cast<const char*>(&fields), sizeof fields), ...);
}

} // namespace mikudancestudio::binary
