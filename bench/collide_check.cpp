// =============================================================================
//  bench/collide_check.cpp
//
//  碰撞流水线的验证程序（侧表 R18 + 宽相 R7 + 窄相 R20 + 报告 R15）。
//
//  【验证什么】
//    ① 组对过滤：只报 (gA,gB) 的对；同组、无关组不报
//    ② 宽相剪枝：远处的对象不产生候选对
//    ③ 跨格去重：两个 AABB 共享两个格子时，这一对只报一次
//    ④ swap-remove：删一条之后其余条目仍正确
//    ⑤ check_one：单容器 vs 一组的快路径
//    ⑥ 偏移 + 旋转：判定中心随 rot 旋转
//
// =============================================================================

#include "container/collide.hpp"
#include "log/log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) {
        ++failures;
    }
}

using wag::container::collision_world;
using wag::container::container_pool_set;
using wag::container::handle;
using wag::container::hit_entry;
using wag::container::hit_kind;

struct collector {
    std::vector<std::pair<handle, handle>> pairs;
};

void collect(void* user, handle a, handle b) {
    auto* c = static_cast<collector*>(user);
    c->pairs.emplace_back(a, b);
}

bool has_only_ordered_pair(const collector& c, handle a, handle b) {
    return c.pairs.size() == 1 && c.pairs.front() == std::pair{a, b};
}

bool has_pair(const collector& c, handle a, handle b) {
    for (const auto& [left, right] : c.pairs) {
        if ((left == a && right == b) || (left == b && right == a)) {
            return true;
        }
    }
    return false;
}

hit_entry point() {
    return hit_entry{0, hit_kind::point, 0.0f, 0.0f, 0.0f, 0.0f};
}

hit_entry ellipse(float rx, float ry, float ox = 0.0f, float oy = 0.0f) {
    return hit_entry{0, hit_kind::ellipse, rx, ry, ox, oy};
}

/// 一个"池 + 世界"的测试场景；每个场景独立，避免计数互相污染。
struct scene {
    container_pool_set pools;
    collision_world world;

    explicit scene(float cell_size = 64.0f) : world(pools, cell_size) {
        (void)pools.create_pool("test");
    }

    handle spawn(float x, float y, float rot, std::uint8_t group,
                 const hit_entry& e, std::uint32_t pool_id = 0) {
        handle h;
        wag::container::container* c = pools.allocate(pool_id, h);
        c->x = x;
        c->y = y;
        c->rot = rot;
        c->group = group;
        c->collides = 1;
        pools.pool(pool_id).side_table().add(wag::container::handle_index(h), e);
        return h;
    }
};

// Enumerate each pair of input rectangles once. The observable is shared cells,
// including broadphase false positives. No production grid enumeration or sorting
// supplies the expected set.
struct grid_record {
    std::uint32_t id;
    std::uint8_t group;
    wag::container::hit_aabb box;
};

void check_group_grid() {
    using namespace wag::container;
    constexpr float cell = 8.0f;
    uniform_grid grid(cell);
    std::vector<grid_record> records;
    auto insert = [&](std::uint32_t id, std::uint8_t group, hit_aabb box) {
        records.push_back({id, group, box});
        grid.insert(id, box, group);
    };
    const auto clear = [&] {
        records.clear();
        grid.clear();
    };
    using pairs = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
    pairs actual{{45, 42}};
    const auto verify = [&](const char* label) {
        constexpr std::array<std::uint8_t, 4> groups{0, 1, 255, 17};
        std::map<std::pair<std::uint8_t, std::uint8_t>, pairs> filtered;
        pairs all;
        const auto separated = [](float hi, float lo) { return std::floor(hi / cell) < std::floor(lo / cell); };
        for (std::size_t i = 0; i < records.size(); ++i) {
            const auto& a = records[i];
            for (std::size_t j = i + 1; j < records.size(); ++j) {
                const auto& b = records[j];
                if (separated(a.box.max_x, b.box.min_x) || separated(b.box.max_x, a.box.min_x) ||
                    separated(a.box.max_y, b.box.min_y) || separated(b.box.max_y, a.box.min_y)) continue;
                const auto key = std::minmax(a.id, b.id);
                all.push_back(key);
                filtered[{a.group, b.group}].push_back(key);
                if (a.group != b.group) filtered[{b.group, a.group}].push_back(key);
            }
        }
        std::sort(all.begin(), all.end());
        for (const auto a : groups) {
            for (const auto b : groups) {
                auto& expected = filtered[{a, b}];
                std::sort(expected.begin(), expected.end());
                const auto total = grid.group_pairs(a, b, actual);
                if (total != all.size() || actual != expected) {
                    std::cerr << label << " groups=" << +a << ',' << +b
                              << " total=" << total << '/' << all.size()
                              << " filtered=" << actual.size() << '/' << expected.size() << '\n';
                    const auto [got, want] = std::mismatch(actual.begin(), actual.end(), expected.begin(), expected.end());
                    if (got != actual.end()) std::cerr << " actual pair " << got->first << ',' << got->second << '\n';
                    if (want != expected.end()) std::cerr << " expected pair " << want->first << ',' << want->second << '\n';
                    ++failures;
                    return;
                }
            }
        }
        grid.candidate_pairs(actual);
        check(actual == all, label);
    };

    verify("empty grid and reused output");
    insert(0xffffffffu, 0, {-32, -8, 16, 24});
    insert(0, 255, {-8, -32, 24, 16}); // Different rectangles supply the first row and column of the intersection.
    insert(0x80000000u, 1, {-32, -8, 16, 24});
    insert(101, 255, {-0.125f, -0.125f, -0.125f, -0.125f});
    insert(73, 0, {16, 24, 16, 24});
    verify("crossed spans, equal bounds and unsigned IDs");
    for (std::uint32_t i = 1; i <= 64; ++i) {
        const auto x = static_cast<float>(i % 5) - 2;
        const auto y = static_cast<float>(i % 7) - 3;
        insert(i * 2654435761u, static_cast<std::uint8_t>(i % 2), {x - 16, y - 8, x + 8, y + 16});
    }
    verify("dense overlap after grouped queries and generic enumeration");
    // Adding one far corner switches the same populated scene to sparse bounds.
    insert(41, 1, {2048, -2048, 2048, -2048});
    verify("far corner after compact dense rectangle");
    clear();
    verify("clear after dense grid");
    insert(0, 1, {-8, -8, -8, -8});
    insert(0xffffffffu, 1, {-1, -1, -1, -1});
    insert(7, 0, {-4, -3, -4, -3});
    verify("same IDs with new groups, disjoint points in one negative cell");
    insert(8, 255, {-8, -32, -1, 16});
    insert(9, 1, {-1, -24, -1, 8});
    verify("single column crossing negative and positive rows");

    clear();
    // Valid float coordinates whose two-dimensional cell extent exceeds INT64_MAX.
    const float edge = std::ldexp(1.0f, 34);
    const float high = std::nextafter(edge, 0.0f);
    insert(3, 255, {-edge, -edge, -edge, -edge});
    insert(11, 1, {-edge, -edge, -edge, -edge});
    insert(5, 0, {high, high, high, high});
    verify("opposite near-limit corners with a real negative-coordinate pair");

    // One occupied cell gives an exact closed form, without materializing billions of pairs.
    clear();
    constexpr std::uint32_t count = 100000;
    for (std::uint32_t i = 0; i < count; ++i) grid.insert(i, {0, 0, 0, 0}, 1);
    const auto wide = grid.group_pairs(1, 255, actual);
    check(wide == std::uint64_t{count} * (count - 1) / 2 && actual.empty(),
          "absent group, unfiltered candidate count exceeds 32 bits");
}

void check_pair_reports(bool single) {
    using namespace wag::container;
    scene s(8);
    const auto spawn = [&](float x, std::uint8_t g) { return s.spawn(x, x, 0, g, point()); };
    const auto kill = [&](handle h) {
        s.pools.pool(0).side_table().remove(handle_index(h));
        s.pools.kill(h);
    };
    const handle spare = spawn(48, 7);
    const handle a1 = spawn(1, 0), b1 = spawn(1, 255), a2 = spawn(1, 0);
    const handle neutral = spawn(1, 3);
    const handle near = spawn(7, 255), far = spawn(32, 255), b2 = spawn(1, 255);
    kill(spare); // Swap b2 to the front of the side table, ahead of the lower handles.
    s.world.rebuild();

    using reports = decltype(collector::pairs);
    const auto query = [&](std::uint8_t ga, std::uint8_t gb, std::size_t total, reports expected) {
        collector out;
        s.world.check(ga, gb, collect, &out, single);
        if (s.world.candidate_count() == total && out.pairs == expected) return;
        std::cerr << "world single=" << single << " groups=" << +ga << ',' << +gb
                  << " candidates=" << s.world.candidate_count() << '/' << total << '\n';
        for (const auto& [a,b] : out.pairs) std::cerr << " actual " << a << ',' << b << '\n';
        for (const auto& [a,b] : expected) std::cerr << " expected " << a << ',' << b << '\n';
        ++failures;
    };
    query(0, 255, 15, {{a1,b2}, {a2,b2}, {a1,b1}, {a2,b1}});
    query(255, 0, 15, {{b2,a1}, {b2,a2}, {b1,a1}, {b1,a2}});
    query(255, 255, 15, {{b2,b1}});
    query(0, 0, 15, {{a1,a2}});
    query(7, 255, 15, {});

    // Between request callbacks: replace b1 as Lua does, kill b2, move the
    // near miss into contact, and move an originally isolated point into contact.
    const handle replacement = spawn(1, 255);
    kill(b1);
    kill(b2);
    s.pools.get(a2)->x = 16;
    s.pools.get(near)->x = s.pools.get(near)->y = 1;
    s.pools.get(far)->x = s.pools.get(far)->y = 1;
    query(0, 255, 15, {{a1,near}});
    // A full query following a filtered query must see all groups in the original grid.
    collector other;
    s.world.check(0, 3, collect, &other);
    check(has_only_ordered_pair(other, a1, neutral) && s.world.candidate_count() == 15,
          "full query after grouped query sees a different group");
    s.world.rebuild();
    query(0, 255, 10, {{a1,far}, {a1,replacement}, {a1,near}});
    s.world.rebuild_for_check_one();
    check(s.world.candidate_count() == 0, "check_one rebuild clears unfiltered count");
}

// The cached target and the other pool's live source both have index zero.
void check_slot_reuse() {
    using namespace wag::container;
    scene s;
    const auto second_pool = s.pools.create_pool("second");
    const handle source = s.spawn(1, 1, 0, 1, point());
    const handle old = s.spawn(1, 1, 0, 2, point(), second_pool);
    s.world.rebuild();
    collector before;
    s.world.check(1, 2, collect, &before);
    check(has_only_ordered_pair(before, source, old), "first request has a live cross-pool pair");

    s.pools.pool(second_pool).side_table().remove(handle_index(old));
    s.pools.kill(old);
    s.pools.recycle_dead();
    const handle fresh = s.spawn(1, 1, 0, 2, point(), second_pool);
    check(handle_index(source) == handle_index(old) && handle_index(fresh) == handle_index(old) &&
          handle_pool(fresh) == handle_pool(old) && handle_gen(fresh) != handle_gen(old),
          "fixture reused exactly the old slot with a new generation");

    collector pair, target, stale_source;
    s.world.check(2, 1, collect, &pair);
    s.world.check_one(source, 2, collect, &target);
    s.world.check_one(old, 1, collect, &stale_source);
    check(s.world.candidate_count() == 1 && pair.pairs.empty() &&
          target.pairs.empty() && stale_source.pairs.empty(),
          "cached pair, target and source skip the retired generation");

    s.world.rebuild();
    collector after;
    s.world.check(2, 1, collect, &after, true);
    check(has_only_ordered_pair(after, fresh, source), "rebuild reports the new generation");
}

void check_callback_shapes() {
    using namespace wag::container;
    scene s(32);
    const handle moving = s.spawn(127, 0, 0, 1, {0, hit_kind::rect, 4, 2, 0, 0});
    const handle target = s.spawn(128, 0, 0, 2, point());
    s.world.rebuild();
    collector first;
    s.world.check(1, 2, collect, &first);
    check(has_only_ordered_pair(first, moving, target), "first request sees original rectangle");

    s.pools.pool(0).side_table().update(handle_index(moving), point());
    collector pair, source, cached_target;
    s.world.check(2, 1, collect, &pair);
    s.world.check_one(moving, 2, collect, &source);
    s.world.check_one(target, 1, collect, &cached_target);
    check(s.world.candidate_count() == 1 && has_only_ordered_pair(pair, target, moving) &&
          source.pairs.empty() && has_only_ordered_pair(cached_target, target, moving),
          "later pair and check_one target use rebuilt shape, check_one source uses current shape");
}

} // namespace

int main(int argc, char** argv) {
    using namespace wag::container;

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    wag::log::init(".", true, wag::log::mode::non_interactive);
    if (argc > 1) {
        if (argc != 2) return 2;
        uniform_grid grid(1);
        const std::string_view mode(argv[1]);
        if (mode == "--oversize-both-axes") {
            constexpr float edge = 2'000'000'000.0f;
            grid.insert(0, {-edge, -edge, edge, edge});
        } else if (mode == "--oversize-one-row") {
            grid.insert(0, {0, 0, 4096, 0});
        } else {
            return 2;
        }
        return 0; // Reaching here means the required rejection was skipped.
    }
    check_slot_reuse();
    check_callback_shapes();
    check_group_grid();
    check_pair_reports(true);
    check_pair_reports(false);

    // The right corner crosses the grid boundary. Both query routes must see it.
    for (bool single : {false, true}) {
        scene s(32);
        const handle square = s.spawn(30.75f, 10, 0.785398163f, 1,
                                      {0, hit_kind::rect, 2, 2, 0, 0});
        const handle p = s.spawn(32, 10, 0, 2, point());
        s.world.rebuild();
        collector pair, one;
        s.world.check(1, 2, collect, &pair, single);
        s.world.check_one(square, 2, collect, &one);
        check(s.world.candidate_count() == 1 && has_only_ordered_pair(pair, square, p) &&
              has_only_ordered_pair(one, square, p), "SideReaL rotated square at cell boundary");
    }
    {
        scene s(32);
        const handle a = s.spawn(0, 0, 0, 1, ellipse(8, 1));
        s.spawn(4.75f, 1.75f, 0, 2, ellipse(1, 1));
        s.world.rebuild();
        collector pair, one;
        s.world.check(1, 2, collect, &pair, true);
        s.world.check_one(a, 2, collect, &one);
        check(s.world.candidate_count() == 1 && pair.pairs.empty() && one.pairs.empty(),
              "SideReaL ellipse expansion leaves a broadphase false positive");
    }

    // =========================================================================
    //  ① 组对过滤 + ② 宽相剪枝 + ⑤ check_one
    // =========================================================================
    {
        scene s;
        const handle a = s.spawn(100, 100, 0, 1, ellipse(8, 3));
        const handle b = s.spawn(105, 100, 0, 2, point());
        const handle c = s.spawn(500, 500, 0, 2, point());
        const handle d = s.spawn(100, 100, 0, 1, point());
        const handle e = s.spawn(127, 100, 0, 1, ellipse(8, 3));
        const handle f = s.spawn(129, 100, 0, 2, point());

        s.world.rebuild();
        check(s.world.item_count() == 6, "rebuild 收进 6 个条目");

        collector col;
        s.world.check(1, 2, collect, &col);
        check(has_pair(col, a, b), "组 1 vs 2：报出 A-B");
        check(has_pair(col, e, f), "组 1 vs 2：报出跨格边界的 E-F");
        check(!has_pair(col, a, c) && !has_pair(col, a, d),
              "组 1 vs 2：不报远处的 C、不报同组的 D");
        check(!has_pair(col, a, e), "组 1 vs 2：不报两个互不重叠的椭圆");

        collector same;
        s.world.check(1, 1, collect, &same);
        check(has_pair(same, a, d), "组 1 vs 1：报出重叠的 A-D");
        check(!has_pair(same, a, b), "组 1 vs 1：不报跨组的 A-B");

        collector one;
        s.world.check_one(a, 2, collect, &one);
        check(has_pair(one, a, b), "check_one(A, 组2)：报出 A-B");
        check(one.pairs.size() == 1, "check_one(A, 组2)：只报一对（C 太远）");

        // 宽相剪枝：6 个对象的全部对数 = 15；候选对应远小于它
        check(s.world.candidate_count() < 15, "宽相剪枝：候选对少于全对数");
        check(s.world.candidate_count() >= 3, "宽相剪枝：候选对仍包含近处的对");
    }

    // =========================================================================
    //  check_one 专用重建：不构建未使用的网格
    // =========================================================================
    {
        scene s;
        const handle a = s.spawn(100, 100, 0, 1, ellipse(8, 3));
        const handle b = s.spawn(105, 100, 0, 2, point());

        s.world.rebuild_for_check_one();
        collector one;
        s.world.check_one(a, 2, collect, &one);
        check(one.pairs.size() == 1 && has_pair(one, a, b),
              "check_one 专用重建仍报告预期命中");
        check(s.world.candidate_count() == 0,
              "check_one 专用重建跳过宽相候选对");
    }

    // =========================================================================
    //  ③ 跨格去重
    // =========================================================================
    {
        scene s;
        // 两个 rx=40 的椭圆相距 1 ⇒ AABB 都是 [260,340]×[260,340]，
        // 横跨 x=256..320 与 320..384 两个格子 ⇒ 不做全局去重就会报两次
        const handle g = s.spawn(300, 300, 0, 3, ellipse(40, 40));
        const handle h = s.spawn(301, 300, 0, 4, ellipse(40, 40));

        s.world.rebuild();
        collector col;
        s.world.check(3, 4, collect, &col);

        std::size_t n = 0;
        for (const auto& p : col.pairs) {
            if ((p.first == g && p.second == h) ||
                (p.first == h && p.second == g)) {
                ++n;
            }
        }
        check(n == 1, "共享两个格子的同一对只报一次");
        check(s.world.candidate_count() == 1, "候选对也只有一对");
    }

    // =========================================================================
    //  ④ swap-remove
    // =========================================================================
    {
        scene s;
        const handle a = s.spawn(0, 0, 0, 1, ellipse(10, 10));
        const handle b = s.spawn(5, 0, 0, 2, point());
        const handle c = s.spawn(5, 5, 0, 2, point());

        s.world.rebuild();
        collector before;
        s.world.check(1, 2, collect, &before);
        check(before.pairs.size() == 2, "删除前：A 同时碰到 B 与 C");

        // 删中间那条（B）⇒ 最后一条（C）会被 swap 到它的位置
        s.pools.pool(0).side_table().remove(handle_index(b));
        s.pools.kill(b);

        // 模拟前一个请求回调销毁 B，后续请求继续使用本轮候选。
        collector cached_pair;
        s.world.check(2, 1, collect, &cached_pair);
        check(has_only_ordered_pair(cached_pair, c, a), "销毁 B 后，缓存组对仍报告活对象 C-A");
        collector cached_one;
        s.world.check_one(a, 2, collect, &cached_one);
        check(has_only_ordered_pair(cached_one, a, c), "销毁 B 后，缓存 check_one 仍报告 A-C");

        s.world.rebuild();
        collector after;
        s.world.check(1, 2, collect, &after);
        check(after.pairs.size() == 1, "删除 B 后只剩一对");
        check(has_pair(after, a, c), "swap-remove 之后 A-C 仍然正确");
        check(!has_pair(after, a, b), "B 不再被报告");
    }

    // =========================================================================
    //  ⑥ 偏移 + 旋转
    // =========================================================================
    {
        scene s;
        // 椭圆中心在局部 (10,0)；rot=90° ⇒ 世界中心 (0,10)
        const handle a = s.spawn(0, 0, 1.5707963f, 5, ellipse(8, 3, 10, 0));
        const handle hit = s.spawn(0, 10, 0, 6, point());
        const handle miss = s.spawn(10, 0, 0, 6, point());

        s.world.rebuild();
        collector col;
        s.world.check(5, 6, collect, &col);
        check(has_pair(col, a, hit), "偏移随 rot 旋转：点(0,10) 命中");
        check(!has_pair(col, a, miss), "偏移随 rot 旋转：点(10,0) 不命中");
    }

    // 按 Lua 生命周期入口的顺序更新侧表，再标记旧槽已销毁。
    {
        scene s;
        const hit_entry source_hit = ellipse(8, 3);
        const handle killed = s.spawn(0, 0, 0, 1, source_hit);
        const handle replaced = s.spawn(0, 0, 0, 1, source_hit);
        const handle target = s.spawn(3, 0, 0, 2, point());
        const handle replacement = s.spawn(0, 0, 0, 1, source_hit);
        for (const handle old : {killed, replaced}) {
            s.pools.pool(0).side_table().remove(handle_index(old));
            s.pools.kill(old);
        }

        s.world.rebuild_for_check_one();
        collector live;
        s.world.check_one(replacement, 2, collect, &live);
        check(has_only_ordered_pair(live, replacement, target),
              "新句柄 check_one 仍有真实命中");
        collector after_kill;
        s.world.check_one(killed, 2, collect, &after_kill);
        check(after_kill.pairs.empty(), "结算前 kill 的旧来源没有命中");
        collector after_replace;
        s.world.check_one(replaced, 2, collect, &after_replace);
        check(after_replace.pairs.empty(), "结算前 replace 的旧来源没有命中");
    }

    std::printf("\n%s（失败 %d 项）\n", failures == 0 ? "全部通过" : "有失败",
                failures);
    return failures == 0 ? 0 : 1;
}
