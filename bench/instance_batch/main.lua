local project = require("WagLib.resolve").luminosa_dir() .. "/Project/"
local now = assert(package.loadlib(project .. "duel_clock.dll", "luaopen_duel_clock"))()
local n = assert(tonumber(os.getenv("DUEL_N")))
local route = os.getenv("SIDEREAL_ROUTE")
local counted = route == "batch-count"
local packed = route == "batch-f32"
assert(n == 4096 or n == 32768)
assert(route == "batch" or route == "image" or route == "batch-strict" or counted or packed)
local out = assert(os.getenv("DUEL_OUT"))
local verify = os.getenv("DUEL_VERIFY") == "1"
local trace = os.getenv("SIDEREAL_TRACE") == "1"
local gate = os.getenv("DUEL_START_GATE")
local hz = tonumber(os.getenv("DUEL_QPC_HZ"))
local black, white, batch
local xy, intervals = {}, {}
local frame, last_drawn = -1, -1
local previous, start_ticks, end_ticks
local draw = wag.draw.draw_image
local rows = math.ceil(n / 160)
local submit_packed

function GameInit()
    wag.space.set_window_size(640, 360)
    wag.space.set_render_size(640, 360)
    wag.space.set_viewport{render={l=0, b=0, w=640, h=360}, strategy="stretch"}
    wag.space.set_present_mode("stretch")
    wag.space.set_present_filter("nearest")
    wag.time.set_target_fps(verify and 60 or 1000000)
    black = wag.image.load_from_file("bench-black", project .. "black.bmp")
    white = wag.image.load_from_file("bench-white", project .. "white.bmp")
    if route ~= "image" then
        batch = wag.draw.new_instance_batch(white, n, 2, 2)
        if packed then
            submit_packed = dofile(project.."packed_positions.lua")(project, n)
        else
            for j = 1, n * 2 do xy[j] = 0 end
        end
        if counted then
            -- An older binding can silently ignore the extra argument on an exact-size table.
            batch:set_positions(1, {0, 0, false, false}, 1)
        end
        if counted or packed or route == "batch-strict" then
            local f = assert(io.open(out .. "/route.csv", "wb"))
            assert(f:write(("route,count\n%s,%d\n"):format(route, n)))
            assert(f:close())
        end
    end
end

function MainFrameFunc()
    if gate then
        local f = io.open(gate, "rb")
        if not f then return end
        assert(f:close())
        assert(assert(io.open(out .. "/focus-gate.ack", "wb")):close())
        gate = nil
    end
    local stamp = now()
    if last_drawn ~= frame then error("missing render for frame " .. frame) end
    frame = frame + 1
    if trace then
        if frame == 12 then wag.engine.exit() end
    elseif not verify then
        if frame > 240 then intervals[frame - 240] = stamp - previous end
        if frame == 240 then start_ticks = math.floor(stamp * hz / 1000 + 0.5) end
        if frame == 840 then
            end_ticks = math.floor(stamp * hz / 1000 + 0.5)
            wag.engine.exit()
        end
        previous = stamp
    end
end

function MainRenderFunc()
    if frame < 0 then return end
    local tick = verify and 23 or frame
    draw(black, -1, 0, 0, 360, 640, 360)
    if packed then
        submit_packed(batch, tick)
        batch:draw(0, 0)
        last_drawn = frame
        return
    end
    local offset = 0
    for row = 0, rows - 1 do
        local first = 160 * row
        local y = 360 - (4 * (row % 90) + (tick + row) % 3)
        local width = math.min(160, n - first)
        if batch then
            for col = 0, width - 1 do
                xy[offset + 1] = 4 * col + (tick + first + col) % 3
                xy[offset + 2] = y
                offset = offset + 2
            end
        else
            for col = 0, width - 1 do
                draw(white, 0, 0, 4 * col + (tick + first + col) % 3, y, 2, 2)
            end
        end
    end
    if batch then
        if counted then
            batch:set_positions(1, xy, n)
        else
            batch:set_positions(1, xy)
        end
        batch:draw(0, 0)
    end
    last_drawn = frame
end

function GameExit()
    if verify or trace then return end
    assert(last_drawn == 840 and #intervals == 600, "incomplete render or sample")
    local f = assert(io.open(out .. "/measurement-window.json", "wb"))
    assert(f:write(('{"qpc_start":%.0f,"qpc_end":%.0f}'):format(start_ticks, end_ticks)))
    assert(f:close())
    f = assert(io.open(out .. "/frames.csv", "wb"))
    assert(f:write("ms\n"))
    for i = 1, #intervals do assert(f:write(("%.7f\n"):format(intervals[i]))) end
    assert(f:close())
end
