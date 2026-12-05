// =============================================================================
//  container/broad.cpp
//
//  均匀网格的实现。三段：插入（AABB → 格子）、排序（按格子聚组）、
//  枚举（同格内两两）+ 全局去重。
// =============================================================================

#include "container/broad.hpp"

#include "error/error.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

namespace wag::container {
namespace {

/// 单个 AABB 覆盖的格子上限。
/// 【为什么要有】格子尺寸给得过小时，一个 AABB 会覆盖成百上千格，
///   items_ 会爆炸；这是"格子尺寸配错了"，属于引擎内部配置错误，直接 L3。
constexpr std::int64_t max_cells_per_item = 4096;

} // namespace

uniform_grid::uniform_grid(float cell_size) : cell_(cell_size) {
    if (!(cell_ > 0.0f)) {
        fail_internal("均匀网格：格子尺寸必须是正数，got " +
                      std::to_string(cell_size));
    }
}

void uniform_grid::clear() noexcept {
    items_.clear();
}

void uniform_grid::insert(std::uint32_t id, const hit_aabb& box, std::uint8_t group) {
    const std::int32_t c0x = static_cast<std::int32_t>(std::floor(box.min_x / cell_));
    const std::int32_t c0y = static_cast<std::int32_t>(std::floor(box.min_y / cell_));
    const std::int32_t c1x = static_cast<std::int32_t>(std::floor(box.max_x / cell_));
    const std::int32_t c1y = static_cast<std::int32_t>(std::floor(box.max_y / cell_));

    const std::int64_t nx = static_cast<std::int64_t>(c1x) - c0x + 1;
    const std::int64_t ny = static_cast<std::int64_t>(c1y) - c0y + 1;
    if (nx <= 0 || ny <= 0) return;
    if (nx > max_cells_per_item || ny > max_cells_per_item || nx * ny > max_cells_per_item) {
        const auto count = nx <= std::numeric_limits<std::int64_t>::max() / ny
            ? std::to_string(nx * ny) : std::to_string(nx) + " × " + std::to_string(ny);
        fail_internal("均匀网格：一个 AABB 覆盖了 " + count +
                      " 个格子（上限 4096）—— 格子尺寸 " +
                      std::to_string(cell_) + " 配得过小");
    }

    for (std::int32_t cy = c0y; cy <= c1y; ++cy) {
        for (std::int32_t cx = c0x; cx <= c1x; ++cx) {
            const auto starts = static_cast<std::uint8_t>((cx == c0x) + 2 * (cy == c0y));
            items_.push_back(item{cx, cy, id, group, starts});
        }
    }
}

void uniform_grid::sort_cells() {
 // 本类只在下一次 rebuild 时读取网格项；原插入顺序不是契约，原地排序免去整表复制。
    std::sort(items_.begin(), items_.end(), [](const item& a, const item& b) {
        if (a.cx != b.cx) {
            return a.cx < b.cx;
        }
        if (a.cy != b.cy) {
            return a.cy < b.cy;
        }
        return a.id < b.id;
    });
}

void uniform_grid::group_cells() {
    if (items_.size() < 2) return;
    auto min_x = items_[0].cx, max_x = min_x;
    auto min_y = items_[0].cy, max_y = min_y;
    for (const auto& entry : items_) {
        min_x = std::min(min_x, entry.cx);
        max_x = std::max(max_x, entry.cx);
        min_y = std::min(min_y, entry.cy);
        max_y = std::max(max_y, entry.cy);
    }
    const auto width = static_cast<std::uint64_t>(std::int64_t{max_x} - min_x + 1);
    const auto height = static_cast<std::uint64_t>(std::int64_t{max_y} - min_y + 1);
    if (width == 1 && height == 1) return;
    // 紧凑区域按格直接分桶；相距很远的簇仍比较排序，避免按世界跨度分配内存。
    if (width > items_.size() / height) {
        sort_cells();
        return;
    }
    auto index = [=](const item& entry) {
        const auto x = static_cast<std::size_t>(std::int64_t{entry.cx} - min_x);
        const auto y = static_cast<std::size_t>(std::int64_t{entry.cy} - min_y);
        return y * static_cast<std::size_t>(width) + x;
    };
    cell_offsets_.assign(static_cast<std::size_t>(width * height), 0);
    for (const auto& entry : items_) ++cell_offsets_[index(entry)];
    std::size_t next = 0;
    for (auto& offset : cell_offsets_) {
        const auto count = offset;
        offset = next;
        next += count;
    }
    cell_scratch_.resize(items_.size());
    for (const auto& entry : items_) cell_scratch_[cell_offsets_[index(entry)]++] = entry;
    items_.swap(cell_scratch_);
}

void uniform_grid::candidate_pairs(
    std::vector<std::pair<std::uint32_t, std::uint32_t>>& out) {
    out.clear();
    sort_cells();
    for (std::size_t i = 0; i < items_.size();) {
        std::size_t j = i + 1;
        while (j < items_.size() && items_[j].cx == items_[i].cx &&
               items_[j].cy == items_[i].cy) {
            ++j;
        }
        // 同一个格子里两两成对
        for (std::size_t a = i; a < j; ++a) {
            for (std::size_t b = a + 1; b < j; ++b) {
                std::uint32_t x = items_[a].id;
                std::uint32_t y = items_[b].id;
                if (x > y) {
                    std::swap(x, y);
                }
                if (x != y) {
                    out.emplace_back(x, y);
                }
            }
        }
        i = j;
    }

    sort_pairs(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

std::uint64_t uniform_grid::group_pairs(std::uint8_t group_a, std::uint8_t group_b,
    std::vector<std::pair<std::uint32_t, std::uint32_t>>& out) {
    out.clear();
    group_cells();
    std::uint64_t total = 0;
    for (auto first = items_.begin(); first != items_.end();) {
        auto end = first;
        std::array<std::uint64_t, 4> starts{};
        do {
            ++starts[end->starts];
            ++end;
        } while (end != items_.end() && end->cx == first->cx && end->cy == first->cy);

        // 每对矩形只在交集的首列、首行计一次。这个格子里，要么某一方同时
        // 在两轴起始，要么一方只在 x 起始而另一方只在 y 起始。
        const auto both = starts[3];
        const auto count = static_cast<std::uint64_t>(end - first);
        total += both * (2 * count - both - 1) / 2 + starts[1] * starts[2];

        const auto a_end = std::partition(first, end,
            [group_a](const item& entry) { return entry.group == group_a; });
        if (a_end != first) {
            const bool same = group_a == group_b;
            const auto b_end = same ? a_end : std::partition(a_end, end,
                [group_b](const item& entry) { return entry.group == group_b; });
            for (auto a = first; a != a_end; ++a) {
                for (auto b = same ? a + 1 : a_end; b != b_end; ++b) {
                    if ((a->starts | b->starts) == 3) {
                        out.emplace_back(std::min(a->id, b->id), std::max(a->id, b->id));
                    }
                }
            }
        }
        first = end;
    }
    sort_pairs(out);
    return total;
}

void uniform_grid::sort_pairs(std::vector<std::pair<std::uint32_t, std::uint32_t>>& out) {
    const auto key = [](const auto& pair) {
        return (std::uint64_t{pair.first} << 32) | pair.second;
    };
    // 小集合不摊销分桶开销；大集合用同一字典序的稳定字节排序。
    if (out.size() < 256) {
        std::sort(out.begin(), out.end(), [&](const auto& a, const auto& b) {
            return key(a) < key(b);
        });
    } else {
        std::uint64_t changed = 0;
        const auto first = key(out.front());
        for (const auto& pair : out) changed |= key(pair) ^ first;
        pair_scratch_.resize(out.size());
        auto* source = &out;
        auto* dest = &pair_scratch_;
        for (unsigned shift = 0; shift < 64; shift += 8) {
            if (((changed >> shift) & 255) == 0) continue;
            std::array<std::size_t, 256> positions{};
            for (const auto& pair : *source) ++positions[(key(pair) >> shift) & 255];
            std::size_t offset = 0;
            for (auto& position : positions) {
                const auto count = position;
                position = offset;
                offset += count;
            }
            for (const auto& pair : *source) {
                (*dest)[positions[(key(pair) >> shift) & 255]++] = pair;
            }
            std::swap(source, dest);
        }
        if (source != &out) out.swap(pair_scratch_);
    }
}

} // namespace wag::container
