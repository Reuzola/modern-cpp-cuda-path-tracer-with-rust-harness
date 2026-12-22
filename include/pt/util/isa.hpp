#pragma once
#include "pt/util/unreachable.hpp"
#include <array>
#include <cstdint>
#include <string_view>

namespace pt {

// The instruction sets the engine carries kernels for, in ascending order: a machine that runs one runs every
// earlier one. Each names a build of the same kernels, and all of them must produce the same bits.
enum class Isa : std::uint8_t {
    baseline, // Whatever the binary was compiled for: always runnable
    avx2,
};

// Every value above, in the same order: what a search for the best one, or a test over all of them, walks.
inline constexpr std::array all_isas{Isa::baseline, Isa::avx2};

// The spelling benchmark records and the command line share.
[[nodiscard]] constexpr std::string_view isa_name(Isa isa) noexcept {
    switch (isa) {
    case Isa::baseline: return "baseline";
    case Isa::avx2: return "avx2";
    }
    unreachable();
}

// Whether this CPU, and the operating system under it, can run kernels built for `isa`.
[[nodiscard]] bool cpu_supports(Isa isa) noexcept;

// The last entry of all_isas this machine supports.
[[nodiscard]] Isa best_isa() noexcept;

} // namespace pt
