#include "pt/util/isa.hpp"
#include "pt/util/unreachable.hpp"

namespace pt {

bool cpu_supports(Isa isa) noexcept {
    switch (isa) {
    case Isa::baseline: return true;
    case Isa::avx2:
        // Must ask for exactly what the AVX2 kernels are compiled with: a feature enabled there and not asked
        // for here is an illegal instruction on the first machine that lacks it.
#if defined(__x86_64__)
        return __builtin_cpu_supports("avx2");
#else
        return false;
#endif
    }
    unreachable();
}

Isa best_isa() noexcept {
    Isa best{Isa::baseline};
    for (const Isa isa : all_isas) {
        if (cpu_supports(isa)) best = isa;
    }
    return best;
}

} // namespace pt
