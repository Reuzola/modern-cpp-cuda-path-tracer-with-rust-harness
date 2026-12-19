#include "pt/util/stats.hpp"
#include "pt/util/thread_pool.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <thread>
#include <vector>

// The counters are process-wide mutable state: any case that traversed a tree
// may have counted before these run. Every case therefore starts from a reset,
// and touches the counters only through the snapshot API, so the storage behind
// that API can change without these cases noticing. Cases that count on other
// threads read only after joining them or waiting on their group: the snapshot
// is defined only once every counting thread has been synchronized with.

namespace {

// What a counter reads after `n` increments: `n` in an instrumented build, zero
// where the increments are compiled out. One assertion states both contracts.
[[nodiscard]] constexpr std::uint64_t counted(std::uint64_t n) noexcept { return pt::stats_enabled ? n : 0; }

// One amount per counter, in the order TraversalStats declares them.
struct Counts {
    std::uint64_t node_visits{};
    std::uint64_t node_tests{};
    std::uint64_t leaf_tests{};
    std::uint64_t instance_entries{};
    std::uint64_t ray_queries{};
};

void count(const Counts& n) {
    for (std::uint64_t i = 0; i < n.node_visits; ++i)
        pt::count_node_visit();
    for (std::uint64_t i = 0; i < n.node_tests; ++i)
        pt::count_node_test();
    for (std::uint64_t i = 0; i < n.leaf_tests; ++i)
        pt::count_leaf_test();
    for (std::uint64_t i = 0; i < n.instance_entries; ++i)
        pt::count_instance_entry();
    for (std::uint64_t i = 0; i < n.ray_queries; ++i)
        pt::count_ray_query();
}

void require_counts(const pt::TraversalStats& stats, const Counts& n) {
    REQUIRE(stats.node_visits == counted(n.node_visits));
    REQUIRE(stats.node_tests == counted(n.node_tests));
    REQUIRE(stats.leaf_tests == counted(n.leaf_tests));
    REQUIRE(stats.instance_entries == counted(n.instance_entries));
    REQUIRE(stats.ray_queries == counted(n.ray_queries));
}

} // namespace

TEST_CASE("stats_enabled mirrors the build option", "[util][stats]") {
    // The definition is PUBLIC on pathtracer_core, so the test binary sees the
    // same value the engine was compiled with. A mismatch here would mean the
    // engine and its consumers disagree about the layout of an inline function.
#ifdef PT_STATS
    STATIC_REQUIRE(pt::stats_enabled);
#else
    STATIC_REQUIRE_FALSE(pt::stats_enabled);
#endif
}

TEST_CASE("the counters are independent, and compile out when disabled", "[util][stats]") {
    pt::reset_traversal_stats();

    // A different count per counter: an increment wired to the wrong field
    // shows up as two wrong numbers instead of hiding behind an equal one.
    const Counts n{.node_visits = 5, .node_tests = 2, .leaf_tests = 1, .instance_entries = 4, .ray_queries = 3};
    count(n);

    // Not merely "unused" when disabled: the increments are gone. The traversal
    // loop in a default build pays nothing for instrumentation it did not ask for.
    require_counts(pt::traversal_snapshot(), n);

    pt::reset_traversal_stats();
}

TEST_CASE("a reset zeroes every counter", "[util][stats]") {
    count({.node_visits = 1, .node_tests = 1, .leaf_tests = 1, .instance_entries = 1, .ray_queries = 1});

    pt::reset_traversal_stats();

    // Every field, not one: the benchmark resets between timed runs, and a field
    // the reset skipped would carry the previous run into the next record.
    require_counts(pt::traversal_snapshot(), {});
}

TEST_CASE("traversal stats add field by field", "[util][stats]") {
    // A different magnitude per field: a sum that crossed two fields over would
    // land on a value no correct sum can produce. Evaluated at compile time, so
    // it holds in every build, instrumented or not.
    constexpr pt::TraversalStats total = [] {
        pt::TraversalStats sum{.node_visits = 5, .node_tests = 1, .leaf_tests = 2, .instance_entries = 4, .ray_queries = 3};
        sum += pt::TraversalStats{.node_visits = 50000, .node_tests = 10, .leaf_tests = 200, .instance_entries = 40000, .ray_queries = 3000};
        return sum;
    }();

    STATIC_REQUIRE(total == pt::TraversalStats{.node_visits = 50005, .node_tests = 11, .leaf_tests = 202, .instance_entries = 40004, .ray_queries = 3003});
}

TEST_CASE("counts from every thread reach the snapshot, the caller's included", "[util][stats]") {
    pt::reset_traversal_stats();

    // The calling thread runs tasks while it waits, so its own slot is part of
    // every render's total, not just the workers'.
    count({.node_visits = 8, .node_tests = 1, .leaf_tests = 2, .instance_entries = 4, .ray_queries = 3});

    {
        std::vector<std::jthread> threads;
        for (std::uint64_t t = 0; t < 4; ++t) {
            // A different amount per thread: a slot dropped from the sum, or
            // summed twice, moves the total off the expected value.
            const std::uint64_t scale = std::uint64_t{1} << t;
            threads.emplace_back([scale] {
                count({.node_visits = 10000 * scale, .node_tests = 100 * scale, .leaf_tests = 10 * scale, .instance_entries = 1000 * scale, .ray_queries = scale});
            });
        }
    } // Every jthread joins here, and its thread has exited.

    // The threads are gone, their counts are not: a slot belongs to the
    // registry, not to the thread that wrote it. The scales sum to 15.
    require_counts(pt::traversal_snapshot(), {.node_visits = 8 + 150000, .node_tests = 1 + 1500, .leaf_tests = 2 + 150, .instance_entries = 4 + 15000, .ray_queries = 3 + 15});

    pt::reset_traversal_stats();
}

TEST_CASE("pool tasks' counts are complete once their group has waited", "[util][stats]") {
    // The renderer's situation: workers stay alive and idle, never joined. What
    // makes their counts readable is TaskGroup::wait(), not thread exit.
    pt::ThreadPool pool(3);
    pt::reset_traversal_stats();

    // Static: count() binds a reference to it, and a lambda without captures may do that only to a static.
    static constexpr Counts per_task{.node_visits = 20, .node_tests = 50, .leaf_tests = 5, .instance_entries = 2, .ray_queries = 1};
    {
        pt::TaskGroup group(pool);
        for (int i = 0; i < 64; ++i) {
            group.run([] { count(per_task); });
        }
        group.wait();
    }

    require_counts(pt::traversal_snapshot(), {.node_visits = 64 * per_task.node_visits, .node_tests = 64 * per_task.node_tests, .leaf_tests = 64 * per_task.leaf_tests, .instance_entries = 64 * per_task.instance_entries, .ray_queries = 64 * per_task.ray_queries});

    pt::reset_traversal_stats();
}

TEST_CASE("a reset clears every thread's slot and leaves it in use", "[util][stats]") {
    pt::ThreadPool pool(3);
    pt::reset_traversal_stats();

    const auto run_batch = [&pool](std::uint64_t node_tests) {
        pt::TaskGroup group(pool);
        for (int i = 0; i < 64; ++i) {
            group.run([node_tests] { count({.node_tests = node_tests}); });
        }
        group.wait();
    };

    // First batch: the workers register their slots.
    run_batch(50);
    pt::reset_traversal_stats();

    // The reset reached the idle workers' slots, not only the caller's.
    require_counts(pt::traversal_snapshot(), {});

    // The same workers count again into the same slots. A reset that released
    // the slots instead of zeroing them would leave each worker writing through
    // a dangling pointer, and this batch would vanish from the total.
    run_batch(7);
    require_counts(pt::traversal_snapshot(), {.node_tests = std::uint64_t{64} * 7});

    pt::reset_traversal_stats();
}

TEST_CASE("a batch of box tests counts as that many, on that counter alone", "[util][stats]") {
    pt::reset_traversal_stats();

    // A wide node tests every slot in one step. The batch must land on node_tests, add to single tests, and touch no
    // other counter.
    pt::count_node_tests(8);
    pt::count_node_test();

    require_counts(pt::traversal_snapshot(), {.node_tests = 9});

    pt::reset_traversal_stats();
}
