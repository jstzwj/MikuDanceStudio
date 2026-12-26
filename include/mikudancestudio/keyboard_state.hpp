#pragma once

#include <cstdint>

namespace mikudancestudio {

namespace key {
enum State : std::int32_t {
    Up,
    Pressed,
    Released,
    Held
};
}

// Modal dialogs reuse these slots as re-entry guards. Their order differs from polling order.
enum class LetterKey : int {
    X = 0,
    Z = 1,
    C = 2,
    V = 3,
    D = 4,
    A = 5,
    B = 6,
    G = 7,
    S = 8,
    I = 9,
    H = 10,
    K = 11,
    P = 12,
    U = 13,
    J = 14,
    F = 15,
    R = 16,
    L = 17,
};

} // namespace mikudancestudio
