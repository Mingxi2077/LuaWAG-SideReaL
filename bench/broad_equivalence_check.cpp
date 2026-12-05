#include "container/broad.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using wag::container::hit_aabb;
using wag::container::uniform_grid;
using pair = std::pair<std::uint32_t, std::uint32_t>;
using pairs = std::vector<pair>;
constexpr auto max_id = std::numeric_limits<std::uint32_t>::max();

struct insertion {
    std::uint32_t id;
    hit_aabb box;
};

struct cell_rectangle {
    std::int64_t left, bottom, right, top;
};

// Original semantics, expressed without enumerating cells, sorting grid entries,
// or asking the implementation under test for a reference result. Two insertion
// records contribute a pair iff their closed integer cell rectangles intersect.
// In particular, disjoint records with the same ID must not become one AABB.
pairs reference(float cell, const std::vector<insertion>& records) {
    const auto quantize = [cell](float coordinate) {
        // Preserve the original float division, including rounding at boundaries.
        const float quotient = coordinate / cell;
        return static_cast<std::int64_t>(std::floor(quotient));
    };
    std::vector<cell_rectangle> rectangles;
    for (const auto& item : records) {
        const auto& b = item.box;
        rectangles.push_back({quantize(b.min_x), quantize(b.min_y),
                              quantize(b.max_x), quantize(b.max_y)});
    }
    std::set<pair> result;
    for (std::size_t i = 0; i < records.size(); ++i) {
        for (std::size_t j = i + 1; j < records.size(); ++j) {
            if (records[i].id == records[j].id) continue;
            const auto& a = rectangles[i];
            const auto& b = rectangles[j];
            if (a.left <= b.right && b.left <= a.right &&
                a.bottom <= b.top && b.bottom <= a.top) {
                result.emplace(std::min(records[i].id, records[j].id),
                               std::max(records[i].id, records[j].id));
            }
        }
    }
    return {result.begin(), result.end()};
}

std::size_t comparisons = 0;
std::size_t scenarios = 0;

struct fixture {
    std::string name;
    float cell;
    uniform_grid grid;
    std::vector<insertion> records;

    fixture(std::string label, float size)
        : name(std::move(label)), cell(size), grid(size) { ++scenarios; }

    void insert(std::uint32_t id, hit_aabb box) {
        grid.insert(id, box);
        records.push_back({id, box});
    }
    void clear() { grid.clear(); records.clear(); }

    [[noreturn]] void fail(std::string_view phase, const pairs& actual,
                          const pairs& expected) const {
        std::fprintf(stderr, "FAIL %s [%.*s] cell=%.9g records=%zu actual=%zu expected=%zu\n",
                     name.c_str(), static_cast<int>(phase.size()), phase.data(),
                     static_cast<double>(cell), records.size(), actual.size(), expected.size());
        const auto common = std::min(actual.size(), expected.size());
        std::size_t first = 0;
        while (first < common && actual[first] == expected[first]) ++first;
        if (first < actual.size()) std::fprintf(stderr, "  actual[%zu]=(%u,%u)\n", first, actual[first].first, actual[first].second);
        if (first < expected.size()) std::fprintf(stderr, "  expected[%zu]=(%u,%u)\n", first, expected[first].first, expected[first].second);
        for (std::size_t i = 0; i < records.size(); ++i) {
            const auto& r = records[i];
            std::fprintf(stderr, "  insert[%zu] id=%u box={%.9g,%.9g,%.9g,%.9g}\n", i, r.id,
                         static_cast<double>(r.box.min_x), static_cast<double>(r.box.min_y),
                         static_cast<double>(r.box.max_x), static_cast<double>(r.box.max_y));
        }
        throw std::runtime_error("ordered candidate list mismatch");
    }

    void check(std::string_view phase, const pairs* hand_checked = nullptr) {
        const auto expected = reference(cell, records);
        if (hand_checked && expected != *hand_checked) fail("oracle vs fixed answer", expected, *hand_checked);
        pairs actual{{max_id, 0}, {0, 0}, {7, 2}};
        for (int repeat = 0; repeat < 3; ++repeat) {
            // Reuse the output, including deliberately dirty output, to catch append-only behavior.
            if (repeat == 1) actual.emplace_back(max_id, max_id);
            grid.candidate_pairs(actual);
            ++comparisons;
            if (actual != expected) fail(phase, actual, expected);
        }
    }
    void expect(std::string_view phase, pairs expected) { check(phase, &expected); }
};

hit_aabb point(float x, float y) { return {x, y, x, y}; }

// With cell size 1, each occupied cell contains exactly two distinct IDs:
// one raw candidate, even if another cell has the same pair. The permutation
// visits all 256 patterns in non-key order, with ties in every individual byte.
void add_byte_cell(fixture& f, unsigned cell_index, unsigned byte_mask) {
    const unsigned pattern = ((197u * cell_index + 91u) % 256u) & byte_mask;
    std::uint32_t lo = 0x00102030u, hi = 0xfe405060u;
    for (unsigned i = 0; i < 4; ++i) {
        if (pattern & (1u << i))       hi ^= std::uint32_t{1} << (8 * i);
        if (pattern & (1u << (i + 4))) lo ^= std::uint32_t{0x80} << (8 * i);
    }
    // Even the largest lo sorts before the smallest hi; the high byte of
    // lo can cross the signed boundary without changing pair orientation.
    const auto p = point(static_cast<float>(cell_index), 0);
    f.insert(hi, p);
    f.insert(lo, p);
}

void radix_boundaries() {
    fixture f("radix-boundaries-and-output-ownership", 1);
    std::array<pairs, 2> out{pairs{{max_id, 0}}, pairs{{9, 3}, {1, 1}}};
    auto want = out;
    unsigned next = 0;
    const auto query = [&](const std::string& phase) {
        want[next] = reference(f.cell, f.records);
        f.grid.candidate_pairs(out[next]);
        ++comparisons;
        if (out[next] != want[next]) f.fail(phase, out[next], want[next]);
        next ^= 1u;
        if (out[next] != want[next]) f.fail(phase + " changed idle vector", out[next], want[next]);
    };
    const auto fill = [&](unsigned n, unsigned mask) {
        f.clear();
        for (unsigned i = 0; i < n; ++i) add_byte_cell(f, i, mask);
    };

    // Zero changing bytes collapses N raw candidates to one. With all bytes
    // enabled, 255/256 are distinct and cell 257 repeats the first key.
    for (const unsigned mask : {0u, 0xffu}) {
        fill(255, mask);
        for (unsigned n = 255; n <= 257; ++n) {
            if (n > 255) add_byte_cell(f, n - 1, mask);
            query("raw=" + std::to_string(n) + " mask=" + std::to_string(mask));
        }
    }

    // Exactly 1..8 varying bytes. Bit 7 alone varies only the most significant
    // byte; the intermediate masks vary separated bytes on both sides of the pair.
    constexpr std::array<unsigned, 8> masks{0x80, 0x81, 0x91, 0xa5, 0xb5, 0xdb, 0xfd, 0xff};
    for (const unsigned mask : masks) {
        fill(256, mask);
        query("256 raw byte-mask=" + std::to_string(mask));
    }

    fill(257, 0x91); query("odd passes, 257 raw");
    fill(7, 0xff);   query("small after odd");
    out[0].swap(out[1]);
    want[0].swap(want[1]);
    fill(256, 0x81); query("even passes after caller swapped vectors");
    f.clear();       query("empty after even");
    fill(256, 0);    query("zero passes after empty");
    query("same grid, other output");
}

void fixed_cases() {
    {
        fixture f("empty-single-repeated-ID", 8);
        f.expect("empty", {});
        f.insert(max_id, point(0, 0));
        f.expect("single", {});
        f.insert(max_id, {-8, -8, 8, 8});
        f.insert(max_id, {-8, -8, 8, 8});
        f.expect("same-ID overlaps are not self-pairs", {});
    }
    {
        fixture f("same-cell-but-disjoint-AABBs-unsigned-order", 8);
        f.insert(99, {0.125f, 0.125f, 0.25f, 0.25f});
        f.insert(max_id, point(7.75f, 7.75f));
        f.insert(0, point(7, 7));
        f.expect("broadphase false positives are required", {{0, 99}, {0, max_id}, {99, max_id}});
    }
    {
        fixture f("negative-floor-and-inclusive-max", 8);
        f.insert(40, {-8, -8, 0, 0});
        f.insert(7, point(0, 0));
        f.insert(3, point(-8, -8));
        f.insert(23, point(-0.125f, -0.125f));
        f.expect("boundary cells", {{3, 23}, {3, 40}, {7, 40}, {23, 40}});
    }
    for (const float boundary : {8.0f, -8.0f}) {
        fixture f("adjacent-float-boundary=" + std::to_string(boundary), 8);
        const float below = std::nextafter(boundary, -std::numeric_limits<float>::infinity());
        const float above = std::nextafter(boundary, std::numeric_limits<float>::infinity());
        f.insert(10, point(below, 0)); f.insert(20, point(boundary, 0));
        f.insert(30, point(above, 0)); f.insert(40, {below, 0, boundary, 0});
        f.expect("one ULP either side", {{10, 40}, {20, 30}, {20, 40}, {30, 40}});
    }
    {
        fixture f("repeated-ID-disconnected-regions", 8);
        f.insert(7, {-32, 0, -24, 0}); f.insert(7, {-32, 0, -24, 0});
        f.insert(7, point(25, 0)); f.insert(2, point(-31, 0));
        f.insert(9, point(25, 0)); f.insert(5, point(0, 0));
        f.expect("do not fill gap between equal IDs", {{2, 7}, {7, 9}});
        f.insert(2, point(25, 0));
        f.expect("insert after candidate sort", {{2, 7}, {2, 9}, {7, 9}});
        f.clear(); f.expect("clear after nonempty query", {});
        f.insert(0, point(-31, 0)); f.insert(max_id, point(-31, 0));
        f.expect("reuse without stale IDs", {{0, max_id}});
        f.clear(); f.clear(); f.expect("repeated clear", {});
    }
    {
        fixture f("equal-ID-axis-correlation", 8);
        f.insert(10, point(-8, 8)); f.insert(20, point(-8, -8)); f.insert(20, point(8, 8));
        f.expect("X and Y must belong to the same insertion", {});
        f.insert(20, point(-8, 8)); f.expect("third insertion really overlaps", {{10, 20}});
    }
    {
        fixture f("maximum-4096-cell-AABB", 1);
        f.insert(10, {-32, -32, 31, 31}); f.insert(10, {-32, -32, 31, 31});
        f.insert(2, point(-32, -32)); f.insert(max_id, point(31, 31)); f.insert(7, point(32, 32));
        f.expect("large duplicate coverage and clipped neighbors", {{2, 10}, {10, max_id}});
        f.insert(12, {-31, -31, 32, 32});
        f.expect("many shared cells produce one pair", {{2, 10}, {7, 12}, {10, 12}, {10, max_id}, {12, max_id}});
    }
    {
        fixture f("dense-cell-arbitrary-IDs", 8);
        for (std::uint32_t i = 0; i < 96; ++i) f.insert(i * 0x9e3779b9u, point(0.25f, 0.5f));
        f.check("complete clique");
        f.clear();
        for (std::uint32_t i = 0; i < 96; ++i) f.insert(max_id - i, point(64.0f * static_cast<float>(i) - 3000, -100));
        f.expect("sparse separated points", {});
    }
    for (const float cell : {0.1f, 0.5f, 3.0f, 3.25f, 64.0f}) {
        fixture f("rounded-division-cell=" + std::to_string(cell), cell);
        for (int i = -8; i <= 8; ++i) {
            const float edge = static_cast<float>(i) * cell;
            const float before = std::nextafter(edge, -std::numeric_limits<float>::infinity());
            const float after = std::nextafter(edge, std::numeric_limits<float>::infinity());
            f.insert(static_cast<std::uint32_t>(i + 8), {before, -cell, after, cell});
        }
        f.check("rounded boundaries and degenerate zero");
    }
}

class random_source {
    std::mt19937_64 generator;
public:
    explicit random_source(std::uint64_t seed) : generator(seed) {}
    std::uint32_t next() { return static_cast<std::uint32_t>(generator()); }
    int below(int n) { return static_cast<int>(next() % static_cast<std::uint32_t>(n)); }
    hit_aabb box(float cell, int mode) {
        const int span = mode == 0 ? 2 : (mode == 1 ? 65536 : 64);
        const float x = static_cast<float>(below(span) - span / 2) * cell;
        const float y = static_cast<float>(below(span) - span / 2) * cell;
        const float dx = static_cast<float>(below(33)) * (cell / 4);
        const float dy = static_cast<float>(below(33)) * (cell / 4);
        switch (below(5)) {
        case 0: return point(x, y);
        case 1: return {x, y, x, y + dy};
        case 2: return {x, y, x + dx, y};
        case 3: return {std::nextafter(x, -std::numeric_limits<float>::infinity()), y,
                        std::nextafter(x + dx, std::numeric_limits<float>::infinity()), y + dy};
        default: return {x, y, x + dx, y + dy};
        }
    }
};

void random_cases(std::uint64_t seed, unsigned count) {
    random_source r(seed);
    constexpr std::array cells{0.1f, 0.125f, 0.5f, 1.0f, 3.0f, 3.25f, 8.0f, 64.0f};
    for (unsigned scene = 0; scene < count; ++scene) {
        const float cell = cells[static_cast<std::size_t>(r.below(static_cast<int>(cells.size())))];
        fixture f("seed=" + std::to_string(seed) + " scene=" + std::to_string(scene), cell);
        f.expect("empty before inserts", {});
        for (int cycle = 0; cycle < 2; ++cycle) {
            const int mode = r.below(3), n = 12 + r.below(85);
            for (int i = 0; i < n; ++i) {
                std::uint32_t id = r.next();
                hit_aabb box = r.box(cell, mode);
                if (!f.records.empty() && r.below(3) == 0) {
                    const auto previous = f.records[static_cast<std::size_t>(r.below(static_cast<int>(f.records.size())))];
                    id = previous.id;
                    if (r.below(2) == 0) box = previous.box;
                } else if (r.below(5) == 0) {
                    constexpr std::array<std::uint32_t, 5> ids{0, 1, 0x7fffffffu, 0x80000000u, max_id};
                    id = ids[static_cast<std::size_t>(r.below(static_cast<int>(ids.size())))];
                }
                f.insert(id, box);
                if (i % 17 == 0) f.check("incremental query; then resume insertion");
            }
            f.check("all inserts");
            const auto repeated = f.records.front();
            f.insert(repeated.id, repeated.box); f.check("duplicate after candidate");
            f.insert(r.next(), repeated.box); f.check("new ID after candidate");
            f.clear(); f.expect("clear and reuse", {});
        }
    }
    std::printf("PASS seed=%llu scenes=%u (complete ordered oracle at every checkpoint)\n",
                static_cast<unsigned long long>(seed), count);
}

template<class T> T number(const char* text) {
    const std::string_view s(text);
    T value{};
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size()) throw std::runtime_error("expected unsigned decimal integer");
    return value;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 3) throw std::runtime_error("usage: broad_equivalence_check [seed [scenes]]");
        const unsigned count = argc > 2 ? number<unsigned>(argv[2]) : 64;
        if (count == 0) throw std::runtime_error("scenes must be positive");
        fixed_cases();
        radix_boundaries();
        std::printf("PASS fixed counterexamples\n");
        if (argc > 1) random_cases(number<std::uint64_t>(argv[1]), count);
        else for (const auto seed : std::array<std::uint64_t, 8>{0, 1, 17, 20261128, 0x123456789abcdef0ULL,
                     0x8000000000000000ULL, 0xffffffffULL, 0xffffffffffffffffULL}) random_cases(seed, count);
        std::printf("PASS broad equivalence: scenarios=%zu ordered comparisons=%zu\n", scenarios, comparisons);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
