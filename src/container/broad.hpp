// =============================================================================
//  container/broad.hpp
//
//  **碰撞优化算法**：均匀网格（均匀网格足够，不需要 BVH）。
//
//  【它只做一件事】把一批 AABB 变成"可能相交的 id 对"。
//    调用方可以用两组不透明标签筛选输出。网格只判断是否共格。
//
//  【为什么单开一个文件】
//    这是唯一会随"对象数量/分布"改变复杂度的部件；
//    把它与"记录存储 / 窄相几何 / 组对规则"分开，才能单独量它的成本。
//
//  【为什么要去重】
//    一个 AABB 会覆盖多个格子；两个 AABB 可能共享不止一个格子，
//    完整候选表全局排序去重；单组对路径仅在首个共同格计数和输出。
//
//  【格子尺寸】
//    取"典型命中框尺寸的 2 倍"左右。太小 ⇒ 对象跨很多格、候选对被重复枚举；
//    太大 ⇒ 单格内 pair 数平方增长。本类不管怎么选，只按给定值工作。
// =============================================================================

#pragma once

#include "container/hit.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace wag::container {

class uniform_grid {
public:
    explicit uniform_grid(float cell_size);

    void clear() noexcept;

    /// 把一个 AABB 塞进它覆盖的所有格子。
    /// @param id 调用方给的编号（通常是 items_ 下标）
    void insert(std::uint32_t id, const hit_aabb& box, std::uint8_t group = 0);

    /// 枚举候选对：每对 (min,max) 只出现一次，按 (小,大) 升序。
    void candidate_pairs(
        std::vector<std::pair<std::uint32_t, std::uint32_t>>& out);

    /// 每个 id 对应一次矩形插入。返回所有共格对数，只输出组别匹配的有序对。
    std::uint64_t group_pairs(std::uint8_t group_a, std::uint8_t group_b,
        std::vector<std::pair<std::uint32_t, std::uint32_t>>& out);

    [[nodiscard]] std::size_t item_count() const noexcept { return items_.size(); }
    [[nodiscard]] float cell_size() const noexcept { return cell_; }

private:
    struct item {
        std::int32_t cx;
        std::int32_t cy;
        std::uint32_t id;
        std::uint8_t group;
        std::uint8_t starts; // bit 0 / 1：本格是该矩形覆盖范围的首列 / 首行
    };

    void sort_cells();
    void group_cells();
    void sort_pairs(std::vector<std::pair<std::uint32_t, std::uint32_t>>& out);

    float cell_;
    std::vector<item> items_;
    std::vector<item> cell_scratch_;
    std::vector<std::size_t> cell_offsets_;
    // 大候选集排序的临时缓冲，容量随网格复用，不参与候选计数。
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pair_scratch_;
};

} // namespace wag::container
