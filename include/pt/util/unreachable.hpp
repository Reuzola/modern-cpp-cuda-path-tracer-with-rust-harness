#pragma once
#include <cstdlib>

namespace pt {

// std::unreachable, which arrives with C++23. A debug build stops where a release build would assume.
[[noreturn]] inline void unreachable() noexcept {
#ifndef NDEBUG
    std::abort();
#else
    __builtin_unreachable();
#endif
}

} // namespace pt
