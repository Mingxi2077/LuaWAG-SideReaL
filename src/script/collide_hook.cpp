// =============================================================================
// script/collide_hook.cpp
//
// // 的执行点实现。
//
// 【顺序】按请求类型重建条目；有 pair 请求才建网格；首个 pair 请求生成并缓存候选对。
//："每帧每组对最多一次回调"由 primitives 的"重复声明 ⇒ L2"保证。
// 【报告形态】扁平数组 [a1,b1,a2,b2,…]；库层按需两两消费。
// 【计时】整个 run_collisions 的墙钟（含 Lua 回调）写进 engine 的
// collision_stats；`wag.collide.stats()` 读它。只读统计，不参与碰撞语义。
// =============================================================================

#include "script/collide_hook.hpp"

#include "container/collide.hpp"
#include "engine/engine.hpp"
#include "error/error.hpp"
#include "script/state.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace wag::script {

namespace {

/// collision_world 的 report_fn：把 (a,b) 追加进扁平数组。
void collect(void* user, container::handle a, container::handle b) {
    auto* v = static_cast<std::vector<container::handle>*>(user);
    v->push_back(a);
    v->push_back(b);
}

} // namespace

void run_collisions(engine& eng) {
    auto& st = eng.collision_stats_ref();
    st = collision_stats{};

    auto& reqs = eng.collision_requests();
    if (reqs.empty()) {
        return;
    }

    const auto t0 = std::chrono::steady_clock::now();

    auto& world = eng.collision_world_ref();
    const bool has_pair_request = std::any_of(
        reqs.begin(), reqs.end(), [](const collision_request& r) {
            return r.k == collision_request::kind::pair;
        });
    if (has_pair_request) {
        world.rebuild();
    } else {
        world.rebuild_for_check_one();
    }
    st.items = world.item_count();
    const auto request_count = reqs.size();
    st.requests = request_count;

    // 每个请求先收完结果再回调。回调可以销毁对象，其他请求会跳过已失效的候选。
    auto& sc = eng.script();
    std::vector<container::handle> hits;
    for (std::size_t i = 0; i < request_count; ++i) {
        // Lua can append to reqs during a callback, invalidating vector references.
        const auto r = reqs[i];
        hits.clear();
        if (r.k == collision_request::kind::pair) {
            world.check(r.group_a, r.group_b, &collect, &hits, request_count == 1);
            st.candidates += world.candidate_count();
        } else {
            // check_one 的公开候选数始终是本轮重建的条目数，包括失效来源。
            world.check_one(r.handle, r.group_b, &collect, &hits);
            st.candidates += world.item_count();
        }

        std::string err;
        const bool ok =
            sc.call_collision(r.callback_ref, hits.data(), hits.size(), &err);
        sc.unref(r.callback_ref);
        reqs[i].callback_ref = -1;
        if (!ok) {
            wag::fail_script("collide 回调报错：" + err);
        }

        st.hits += hits.size() / 2;
    }
    if (reqs.size() > request_count) {
        // Requests belong to the logic phase. Release any appended registry refs
        // without extending the batch whose broadphase was already built.
        for (std::size_t i = request_count; i < reqs.size(); ++i) {
            sc.unref(reqs[i].callback_ref);
        }
        wag::fail_script("碰撞回调内追加的碰撞请求已丢弃；请在逻辑阶段登记");
    }
    reqs.clear();

    const auto t1 = std::chrono::steady_clock::now();
    st.last_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void drop_collisions(engine& eng) {
    auto& reqs = eng.collision_requests();
    if (reqs.empty()) {
        return;
    }
    auto& sc = eng.script();
    for (auto& r : reqs) {
        sc.unref(r.callback_ref);
        r.callback_ref = -1;
    }
    reqs.clear();
}

} // namespace wag::script
