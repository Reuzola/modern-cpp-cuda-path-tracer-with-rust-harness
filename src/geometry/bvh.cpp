#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace pt {

namespace {

// Per-primitive build data, computed once from the caller's bounds. This array is what the build
// permutes; the primitive order is read off it at the end.
struct PrimitiveInfo {
    std::uint32_t index{};
    Aabb bbox;
    Point3 centroid;      // Binned by this, bounded by bbox - a primitive is never split
    Float cost{};         // What testing it costs: a leaf costs the sum over what it holds
    PrimitiveKind kind{}; // Only compared: two kinds never share a leaf
};

// The build partition parks entries in raw storage and frees it without destroying them.
static_assert(std::is_trivially_copyable_v<PrimitiveInfo> && std::is_trivially_destructible_v<PrimitiveInfo>);

// Widest axis of a centroid bounds, and its size.
struct AxisExtent {
    int axis{};
    Float extent{};
};

// Centroid bounds, tracked outside Aabb on purpose: Aabb's point ctor pads a
// degenerate axis relative to its own coordinate, which would hide coincident
// centroids exactly where the split has to detect them.
struct CentroidBounds {
    Point3 min{+infinity, +infinity, +infinity};
    Point3 max{-infinity, -infinity, -infinity};

    void extend(const Point3& c) noexcept {
        for (int k = 0; k < 3; ++k) {
            min[k] = std::fmin(min[k], c[k]);
            max[k] = std::fmax(max[k], c[k]);
        }
    }

    // Not Aabb::longest_axis(): that resolves ties to axis 2, this to the lowest index.
    // The tie-break decides the tree shape, so changing it invalidates every golden image.
    [[nodiscard]] AxisExtent widest_axis() const noexcept {
        const Float ex = max[0] - min[0];
        const Float ey = max[1] - min[1];
        const Float ez = max[2] - min[2];

        AxisExtent best{.axis = 0, .extent = ex};
        if (ey > best.extent) best = AxisExtent{.axis = 1, .extent = ey};
        if (ez > best.extent) best = AxisExtent{.axis = 2, .extent = ez};

        return best;
    }
};

// Maps a centroid onto the bin grid of one axis. Bins span the centroid bounds, not the node
// bounds, so every bin can actually receive primitives.
struct BinMapping {
    int axis{};
    Float min{};   // Centroid bounds minimum on `axis`
    Float scale{}; // bin_count / centroid extent on `axis`
    int bin_count{};

    // Clamped because the rightmost centroid maps exactly to bin_count.
    [[nodiscard]] int bin_of(const Point3& centroid) const noexcept {
        const int k = static_cast<int>((centroid[axis] - min) * scale);
        return std::clamp(k, 0, bin_count - 1);
    }
};

// One bin of the SAH sweep: how many primitives fell here and the union of their bounds.
struct Bin {
    Aabb bounds;
    int count{};
    Float cost{}; // Summed price; count only tells an empty side from a full one
};

// Compile-time cap on bin_count. The bins live in a std::array so a node's split evaluation
// allocates nothing; bin_count is clamped to this range in the builder's constructor.
constexpr int max_bin_count = 32;

// Compile-time cap on max_leaf_size, imposed by the width of BvhNode::count. Clamped rather than
// asserted: a caller asking for huge leaves gets a slow tree, which is their problem, instead of a
// silent 16-bit wraparound in make_leaf(), which would be a corrupt tree.
constexpr int max_leaf_size_limit = std::numeric_limits<std::uint16_t>::max();

// Best split found for one node. Defaults to "none": cost infinity loses every comparison.
struct SplitCandidate {
    Float cost{infinity};
    int bin{-1}; // Last bin on the left side of the split; -1 when no usable candidate was found

    [[nodiscard]] constexpr bool is_valid() const noexcept { return bin >= 0; }
};

// A node's range as the SAH sees it: the box around it, and what one leaf holding all of it would cost.
// One pass for both, in a fixed order, so the result is reproducible run to run.
struct RangeSummary {
    Aabb bbox;
    Float cost{};
};

[[nodiscard]] RangeSummary summarize(std::span<const PrimitiveInfo> prims) {
    RangeSummary summary{};
    for (const PrimitiveInfo& prim : prims) {
        summary.bbox = Aabb(summary.bbox, prim.bbox);
        summary.cost += prim.cost;
    }
    return summary;
}

[[nodiscard]] CentroidBounds centroid_bounds_of(std::span<const PrimitiveInfo> prims) {
    CentroidBounds cb;
    for (const PrimitiveInfo& prim : prims) {
        cb.extend(prim.centroid);
    }
    return cb;
}

// Bins by centroid but accumulates full primitive bounds: the grid decides which side a primitive
// falls on, never how much space it occupies. Cheap to return by value: Bin is trivially copyable
// and the copy is elided in practice, though NRVO is permitted rather than guaranteed.
[[nodiscard]] std::array<Bin, max_bin_count> fill_bins(std::span<const PrimitiveInfo> prims, const BinMapping& mapping) {
    std::array<Bin, max_bin_count> bins{};
    for (const PrimitiveInfo& prim : prims) {
        Bin& bin = bins[static_cast<std::size_t>(mapping.bin_of(prim.centroid))];
        ++bin.count;
        bin.cost += prim.cost;
        bin.bounds = Aabb(bin.bounds, prim.bbox);
    }
    return bins;
}

// Stable two-way partition: the left side is compacted in place, the right side parked in uninitialized
// storage and copied back behind it. Same order as std::stable_partition, which also constructs every element
// of its temporary buffer - work that costs more than the partition itself. No state outlives a call, so
// subtrees partitioned concurrently share nothing; nothing between allocate and deallocate can throw.
template <std::predicate<const PrimitiveInfo&> KeepLeft>
[[nodiscard]] std::size_t stable_partition_through_temporary(std::span<PrimitiveInfo> prims, KeepLeft keep_left) {
    std::allocator<PrimitiveInfo> alloc;
    PrimitiveInfo* const parked = alloc.allocate(prims.size());

    std::size_t left = 0;
    std::size_t right = 0;
    for (std::size_t i = 0; i < prims.size(); ++i) {
        const PrimitiveInfo entry = prims[i];
        if (keep_left(entry)) {
            prims[left++] = entry;
        } else {
            std::construct_at(parked + right, entry);
            ++right;
        }
    }

    std::ranges::copy(std::span(parked, right), prims.subspan(left).begin());
    alloc.deallocate(parked, prims.size());
    return left;
}

// Reorders a node's primitives so the left side comes first, and returns the size of that side.
// Stable, not unstable: equal-distance hits are resolved by primitive order, so an
// unstable reorder would silently change the image and break the golden set.
[[nodiscard]] std::size_t partition_by_bin(std::span<PrimitiveInfo> prims, const BinMapping& mapping, int split_bin) {
    return stable_partition_through_temporary(prims, [&](const PrimitiveInfo& entry) {
        return mapping.bin_of(entry.centroid) <= split_bin;
    });
}

// Whether every entry shares the first one's kind: the only ranges a leaf may hold. Non-empty only.
[[nodiscard]] bool is_single_kind(std::span<const PrimitiveInfo> prims) {
    assert(!prims.empty());

    const PrimitiveKind kind = prims.front().kind;
    return std::ranges::all_of(prims, [kind](const PrimitiveInfo& p) { return p.kind == kind; });
}

// Moves the first entry's kind to the front and returns how many there are: a split along kinds, not
// space. Stable for the reason partition_by_bin is. On a range of mixed kinds both sides are non-empty.
[[nodiscard]] std::size_t partition_by_kind(std::span<PrimitiveInfo> prims) {
    assert(!prims.empty());
    const PrimitiveKind kind = prims.front().kind;
    return stable_partition_through_temporary(prims, [kind](const PrimitiveInfo& p) {
        return p.kind == kind;
    });
}

// Top-down BVH builder, one instance per tree. Recursion works in place on info_, narrowing to a contiguous [first, count)
// range per node; when it finishes, each leaf's primitives are adjacent, which is what lets a leaf be stored as (offset, count).
// A separate type keeps this state out of the finished topology and the public header.
class BvhBuilder {
public:
    BvhBuilder(std::span<const Aabb> primitive_bounds, std::span<const PrimitiveKind> primitive_kinds,
               std::span<const Float> primitive_costs, const BvhBuildSettings& settings) : settings_(settings) {
        assert(primitive_bounds.size() <= std::numeric_limits<std::uint32_t>::max());
        assert(primitive_kinds.size() == primitive_bounds.size());
        assert(primitive_costs.size() == primitive_bounds.size());

        settings_.bin_count = std::clamp(settings_.bin_count, 2, max_bin_count);
        settings_.max_leaf_size = std::clamp(settings_.max_leaf_size, 1, max_leaf_size_limit);
        settings_.depth_limit = std::clamp(settings_.depth_limit, 1, bvh_max_depth);

        info_.reserve(primitive_bounds.size());
        for (std::uint32_t i = 0; i < primitive_bounds.size(); ++i) {
            const Aabb& box = primitive_bounds[i];
            info_.push_back(PrimitiveInfo{.index = i, .bbox = box, .centroid = box.centroid(), .cost = primitive_costs[i], .kind = primitive_kinds[i]});
        }

        // 2N-1 is the node count with one primitive per leaf, so it upper-bounds any larger-leaf tree.
        if (!info_.empty()) nodes_.reserve(2 * info_.size() - 1);
    }

    // Consumes the builder: info_ is left permuted and nodes_ moved from.
    [[nodiscard]] BvhBuildResult build() && {
        if (info_.empty()) return {};

        const BuiltSubtree root = build_recursive(0, info_.size(), 0);

        std::vector<std::uint32_t> order;
        order.reserve(info_.size());
        for (const PrimitiveInfo& entry : info_) {
            order.push_back(entry.index);
        }

        return BvhBuildResult{
            .topology = {.nodes = std::move(nodes_), .leaf_count = leaf_count_, .max_depth = max_depth_, .sah_cost = root.cost},
            .primitive_order = std::move(order)};
    }

private:
    BvhBuildSettings settings_;       // Clamped copy, never the caller's original
    std::vector<PrimitiveInfo> info_; // Permuted in place by the build
    std::vector<BvhNode> nodes_;      // Appended depth first; a node's slot precedes its children
    std::size_t leaf_count_{};
    int max_depth_{};

    // A finished subtree as its parent needs it: where its root landed and the SAH cost the model expects of it.
    struct BuiltSubtree {
        std::uint32_t index{};
        Float cost{};
    };

    // View of one node's build entries. The build only ever works on contiguous ranges of info_.
    [[nodiscard]] std::span<PrimitiveInfo> range(std::size_t first, std::size_t count) noexcept {
        return std::span(info_).subspan(first, count);
    }

    // Sweeps the bin_count - 1 boundaries between bins and returns the cheapest one.
    // SAH cost of a split: traversal + (A_left * C_left + A_right * C_right) / A_node, where C is a side's summed price.
    // The division by A_node is a constant factor across candidates, but it is what puts the result on
    // the same scale as a leaf's summed price, which build_recursive compares against.
    [[nodiscard]] SplitCandidate best_split(const std::array<Bin, max_bin_count>& bins, Float node_area) const {
        // Prefix scan results: entry j covers bins [0..j], the left side of boundary j.
        std::array<Float, max_bin_count> left_area{};
        std::array<int, max_bin_count> left_count{};
        std::array<Float, max_bin_count> left_cost{};

        // bin_count is clamped to >= 2, so both loops below run at least once.
        const std::size_t bins_used = static_cast<std::size_t>(settings_.bin_count);

        // Left to right: prefix area and count per boundary. The last bin is skipped - a boundary
        // past it would leave the right side empty.
        Aabb acc;
        int n{};
        Float cost_acc{};
        for (std::size_t i = 0; i + 1 < bins_used; ++i) {
            acc = Aabb(acc, bins[i].bounds);
            n += bins[i].count;
            cost_acc += bins[i].cost;
            left_cost[i] = cost_acc;
            left_area[i] = acc.surface_area();
            left_count[i] = n;
        }

        // Right to left: i is the first bin on the right, so it pairs with prefix entry i - 1. The suffix is
        // accumulated in the same walk, which is why this direction cannot be merged into the loop above.
        acc = Aabb();
        n = 0;
        Float right_cost{};
        SplitCandidate best{};
        for (std::size_t i = bins_used - 1; i > 0; --i) {
            acc = Aabb(acc, bins[i].bounds);
            n += bins[i].count;
            right_cost += bins[i].cost;

            // Empty sides are skipped, so a candidate that survives always splits the node in two.
            if (left_count[i - 1] != 0 && n != 0) {
                const Float left_contrib = left_area[i - 1] * left_cost[i - 1];
                const Float right_contrib = acc.surface_area() * right_cost;
                const Float cost = settings_.traversal_cost + (left_contrib + right_contrib) / node_area;

                if (cost < best.cost) {
                    best.cost = cost;
                    best.bin = static_cast<int>(i) - 1; // Boundary i means bins [0..i-1] go left
                }
            }
        }

        return best;
    }

    // Both writers address nodes_ through the index rather than a reference: build_recursive may
    // have reallocated the vector between reserving a node's slot and filling it in.

    void make_leaf(std::uint32_t index, const Aabb& bbox, std::size_t first, std::size_t count) {
        assert(count > 0);

        nodes_[index].bbox = bbox;
        nodes_[index].offset = static_cast<std::uint32_t>(first);
        nodes_[index].count = static_cast<std::uint16_t>(count); // Fits: max_leaf_size is clamped to 16 bits
        nodes_[index].kind = info_[first].kind;                  // Any entry would do: the build never makes a leaf that mixes kinds.
        ++leaf_count_;
    }

    // count stays 0 from the emplace_back, and that is what marks the node interior.
    void make_interior(std::uint32_t index, const Aabb& bbox, std::uint32_t right_child) {
        nodes_[index].bbox = bbox;
        nodes_[index].offset = right_child;
    }

    // A leaf costs the summed price of what it holds, with no traversal step - the scale
    // best_split() reports on. The size cap is checked first: past it, a leaf is not representable.
    [[nodiscard]] bool leaf_is_cheaper(std::size_t count, Float leaf_cost, Float split_cost) const noexcept {
        if (count > static_cast<std::size_t>(settings_.max_leaf_size)) return false;
        return leaf_cost <= split_cost;
    }

    // Halving a range of `count` reaches single primitives in bit_width(count - 1) levels. Once the depth
    // plus that meets the limit, an unbalanced SAH split could no longer be paid for, so from here down
    // the range is halved, which keeps every node below within the limit.
    [[nodiscard]] bool depth_budget_spent(int depth, std::size_t count) const noexcept {
        const int levels = std::bit_width(count - 1);
        return depth + levels >= settings_.depth_limit;
    }

    // Builds the subtree for info_[first, first + count) and returns where it landed and what it costs.
    BuiltSubtree build_recursive(std::size_t first, std::size_t count, int depth) {
        // The slot is reserved before recursing, so depth-first order puts the left child at index + 1.
        const std::uint32_t index = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        max_depth_ = std::max(max_depth_, depth);

        // info_ is never resized during the build, so spans into it stay valid across the recursion.
        const std::span<PrimitiveInfo> prims = range(first, count);
        const RangeSummary summary = summarize(prims);

        // Read before any reordering below, which never changes the set of kinds in the range.
        const bool single_kind = is_single_kind(prims);

        if (count <= 1) {
            make_leaf(index, summary.bbox, first, count);
            return {.index = index, .cost = summary.cost};
        }

        std::size_t mid{};
        // Out of depth budget: a leaf if one may hold the range and it is of one kind, otherwise halve
        // without consulting the SAH. Halving ends in single primitives, which are always of one kind.
        if (depth_budget_spent(depth, count)) {
            if (count <= static_cast<std::size_t>(settings_.max_leaf_size) && single_kind) {
                make_leaf(index, summary.bbox, first, count);
                return {.index = index, .cost = summary.cost};
            }
        } else {
            // Split on the widest axis of the centroid bounds: the axis where the primitives are most
            // spread out is the one where separating them buys the most.
            const CentroidBounds cb = centroid_bounds_of(prims);
            const auto [axis, extent] = cb.widest_axis();
            const Float node_area = summary.bbox.surface_area();

            // A zero extent means every centroid coincides, a zero area means the box is degenerate.
            // Neither can be binned, and the area is the SAH's denominator.
            if (extent > 0 && node_area > 0) {
                const BinMapping mapping{
                    .axis = axis,
                    .min = cb.min[axis],
                    .scale = static_cast<Float>(settings_.bin_count) / extent,
                    .bin_count = settings_.bin_count};

                const SplitCandidate best = best_split(fill_bins(prims, mapping), node_area);

                if (best.is_valid()) {
                    // Stopping is a cost decision, not just a size one: max_leaf_size only bounds it.
                    if (leaf_is_cheaper(count, summary.cost, best.cost)) {
                        if (single_kind) {
                            make_leaf(index, summary.bbox, first, count);
                            return {.index = index, .cost = summary.cost};
                        }
                        // The cost says stop, but a leaf may not mix kinds: one child per kind is the
                        // nearest the tree can come to that leaf.
                        mid = partition_by_kind(prims);
                    } else {
                        mid = partition_by_bin(prims, mapping, best.bin);
                    }
                }
            }
        }

        // Halving fallback. Reached when the depth budget is spent and no leaf may hold the range, or when
        // no SAH candidate existed at all: the centroids coincide on the widest axis, the node box is
        // degenerate, or no bin boundary separates the primitives. A candidate that does exist always leaves
        // both sides non-empty, so mid == count is unreachable - the check stays as a guard on that invariant.
        // Halving needs bit_width(count - 1) levels, which keeps the recursion finite and the depth inside its budget.
        if (mid == 0 || mid == count) mid = count / 2;

        const BuiltSubtree left = build_recursive(first, mid, depth + 1); // Lands at index + 1
        const BuiltSubtree right = build_recursive(first + mid, count - mid, depth + 1);
        assert(left.index == index + 1);

        make_interior(index, summary.bbox, right.index);

        // The SAH formula again, now over the children as built rather than as binned: what a ray entering this
        // node is expected to pay. Every box is padded to a positive extent, so no node divides by zero area.
        const Float node_area = summary.bbox.surface_area();
        assert(node_area > 0);
        const Float left_part = nodes_[left.index].bbox.surface_area() * left.cost;
        const Float right_part = nodes_[right.index].bbox.surface_area() * right.cost;
        return {.index = index, .cost = settings_.traversal_cost + (left_part + right_part) / node_area};
    }
};

} // namespace

void BvhStats::record(const BvhTopology& topology, std::chrono::nanoseconds time) noexcept {
    build_time += time;
    ++bvh_count;
    node_count += topology.nodes.size();
    leaf_count += topology.leaf_count;
    max_depth = std::max(max_depth, topology.max_depth);
}

BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, std::span<const PrimitiveKind> primitive_kinds,
                                  std::span<const Float> primitive_costs, const BvhBuildSettings& settings) {
    BvhBuildResult result = BvhBuilder(primitive_bounds, primitive_kinds, primitive_costs, settings).build();

    // The builder caps the depth at bvh_max_depth, the traversal stack's capacity.
    // Checked because a cap that slipped by one level would overflow that stack silently.
    assert(result.topology.max_depth <= bvh_max_depth);
    return result;
}

BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, std::span<const PrimitiveKind> primitive_kinds,
                                  const BvhBuildSettings& settings) {
    // One price per primitive keeps a single build path; the cost is a scalar per primitive while it runs.
    std::vector<Float> costs;
    costs.reserve(primitive_kinds.size());

    for (const PrimitiveKind kind : primitive_kinds) {
        costs.push_back(settings.intersection_cost.of(kind));
    }
    return build_bvh_topology(primitive_bounds, primitive_kinds, costs, settings);
}

BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, PrimitiveKind kind, const BvhBuildSettings& settings) {
    // One label per primitive keeps a single build path; the cost is a byte per primitive while it runs.
    std::vector<PrimitiveKind> kinds(primitive_bounds.size(), kind);
    return build_bvh_topology(primitive_bounds, kinds, settings);
}

void rebase_leaf_offsets(BvhTopology& topology, std::span<const std::uint32_t> kind_slot) noexcept {
    for (BvhNode& node : topology.nodes) {
        if (node.is_leaf()) {
            assert(node.offset < kind_slot.size());
            node.offset = kind_slot[node.offset];
        }
    }
}

} // namespace pt
