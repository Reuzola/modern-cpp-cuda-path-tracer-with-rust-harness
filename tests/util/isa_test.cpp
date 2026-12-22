#include "pt/util/isa.hpp"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using pt::all_isas;
using pt::best_isa;
using pt::cpu_supports;
using pt::Isa;
using pt::isa_name;

// Whether the kernel lists `flag` for the first CPU. It reads CPUID on its own and drops the AVX
// family when the OS does not save the wide registers, so it answers the same question by another
// route. AArch64 calls its line "Features", which leaves this false there.
[[nodiscard]] bool kernel_reports(const std::string& flag) {
    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    while (std::getline(cpuinfo, line)) {
        if (!line.starts_with("flags")) continue;

        // Whole words: "avx" must not match "avx2".
        std::istringstream words(line);
        std::string word;
        while (words >> word) {
            if (word == flag) return true;
        }
        return false;
    }
    return false;
}

} // namespace

TEST_CASE("instruction set names are the ones records and options spell", "[util][isa]") {
    // Written into benchmark records and typed on the command line: renaming one orphans both.
    STATIC_REQUIRE(isa_name(Isa::baseline) == "baseline");
    STATIC_REQUIRE(isa_name(Isa::avx2) == "avx2");
}

TEST_CASE("every machine runs the baseline", "[util][isa]") {
    REQUIRE(cpu_supports(Isa::baseline));
}

TEST_CASE("AVX2 detection agrees with the kernel", "[util][isa]") {
    REQUIRE(cpu_supports(Isa::avx2) == kernel_reports("avx2"));
}

TEST_CASE("the best instruction set is the last supported one", "[util][isa]") {
    const Isa best = best_isa();
    REQUIRE(cpu_supports(best));

    // Listed in ascending order, so nothing after the chosen one may be runnable.
    const auto* const chosen = std::ranges::find(all_isas, best);
    REQUIRE(std::none_of(chosen + 1, all_isas.end(), cpu_supports));
}
