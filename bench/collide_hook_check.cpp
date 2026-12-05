#include "engine/engine.hpp"
#include "log/log.hpp"
#include "script/collide_hook.hpp"
#include "script/reload_preflight.hpp"
#include "script/state.hpp"

#include <cstdio>
#include <string_view>

// Drive the normal registration, settlement and stats APIs without starting a player.
int main() {
    using namespace wag;
    log::init(".", true, log::mode::non_interactive);
    engine eng;
    auto& sc = eng.script();
    if (!sc.create()) return 1;
    script::install_hook_noops(sc);
    script::register_primitives(sc, eng);
    const auto run = [&](std::string_view chunk) {
        if (script::run_script_source(sc, chunk, "@collide_hook_check", {})) return true;
        std::fprintf(stderr, "%s\n", sc.last_error_string());
        return false;
    };
    if (!run(R"(
        c, q = wag.container, wag.collide
        c.set_dispatcher(function() end)
        c.register_class(1, {})
        pool = c.new_pool("hook")
        function spawn(x, group, shape)
            return c.spawn(pool, {class=1, visible=false, collides=true,
                x=x, group=group, hit=shape or {kind="point"}})
        end
        a, b, near, far = spawn(0,1), spawn(0,2), spawn(1,2), spawn(64,2)
        results = {}
        function save(h) table.insert(results, h) end
        function expect(i, ...)
            local h, want = results[i], {...}
            assert(h and #h == #want, ("callback %d length %s, expected %d")
                   :format(i, tostring(h and #h), #want))
            for j=1,#h do
                assert(h[j] == want[j], ("callback %d handle[%d] %.0f, expected %.0f")
                       :format(i, j, h[j], want[j]))
            end
        end
        function stats(requests, items, candidates, hits)
            local s = q.stats()
            assert(s.requests == requests and s.items == items and
                   s.candidates == candidates and s.hits == hits,
                   ("requests/items/candidates/hits %d/%d/%d/%d, expected %d/%d/%d/%d")
                   :format(s.requests, s.items, s.candidates, s.hits, requests, items, candidates, hits))
        end
        q.check_one(a, 2, function(h)
            save(h)
            c.kill(b)
            c.write(near, {x=0})
            c.write(far, {x=0})
        end)
        q.check(1, 2, save)
        q.check_one(b, 1, save)
        q.check(2, 1, save)
    )")) return 1;
    script::run_collisions(eng);
    if (!run(R"(
        assert(#results == 4)
        expect(1, a,b)
        expect(2, a,near)
        expect(3)
        expect(4, near,a)
        stats(4, 4, 14, 3)
        q.check(1, 2, save)
    )")) return 1;
    script::run_collisions(eng);
    if (!run(R"(
        -- Killing b swapped far into its slot in the side table.
        expect(5, a,far, a,near)
        stats(1, 3, 3, 2)
        spawn(0, 3, {kind="rect", w=8192, h=8192})
        q.check_one(a, 2, save)
    )")) return 1;
    script::run_collisions(eng);
    if (!run(R"(
        expect(6, a,far, a,near)
        stats(1, 4, 4, 2)
        assert(#results == 6)
        q.check_one(a, 2, function(h)
            save(h)
            for g=4,20 do q.check(1, g, save) end
        end)
        q.check_one(near, 1, save)
    )")) return 1;
    script::run_collisions(eng);
    if (!run(R"(
        expect(7, a,far, a,near)
        expect(8, near,a)
        stats(2, 4, 8, 3)
    )")) return 1;
    script::run_collisions(eng);
    if (!run(R"(
        assert(#results == 8)
        stats(0, 0, 0, 0)
    )")) return 1;
    std::puts("PASS collision callbacks, ordered flat handles and public stats");
    return 0;
}
