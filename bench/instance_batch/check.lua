-- Headless check of the actual project hooks, at the boundary of its public draw calls.
local project, mode = arg[1], os.getenv("SIDEREAL_ROUTE")
local timing = arg[3] == "timing"
local n = assert(tonumber(os.getenv("DUEL_N")))
local tick, seen, backgrounds, updates, batches
local function position(id, x, y)
    local i = id - 1
    local row = math.floor(i / 160)
    assert(x == 4 * (i % 160) + (tick + i) % 3, "x at ID " .. id)
    assert(y == 360 - 4 * (row % 90) - (tick + row) % 3, "y at ID " .. id)
end
local function noop() end
package.loaded["WagLib.resolve"] = {luminosa_dir = function() return arg[2] end}
wag = {
    space = {set_window_size=noop, set_render_size=noop, set_viewport=noop,
             set_present_mode=noop, set_present_filter=noop},
    time = {set_target_fps=noop},
    engine = {exit=function() assert(timing and tick == 840) end},
    image = {load_from_file=function(name) return name end},
    draw = {},
}
function wag.draw.draw_image(image, layer, z, x, y, width, height)
    if image == "bench-black" then
        assert(layer == -1 and z == 0 and x == 0 and y == 360 and width == 640 and height == 360)
        backgrounds = backgrounds + 1
    else
        assert(image == "bench-white" and mode == "image" and layer == 0 and z == 0)
        assert(width == 2 and height == 2)
        seen = seen + 1
        position(seen, x, y)
    end
end
function wag.draw.new_instance_batch(image, count, width, height)
    assert(mode ~= "image" and image == "bench-white" and count == n and width == 2 and height == 2)
    local b = {}
    local previous_xy
    function b:set_positions_f32(first, bytes, active)
        assert(mode == "batch-f32" and first == 1 and active == n and #bytes == 8*n)
        local function number_at(at)
            local a,b,c,d = bytes:byte(at,at+3)
            local bits = a + 256*b + 65536*c + 16777216*d
            local exponent = math.floor(bits/8388608)%256
            assert(exponent ~= 255)
            local fraction = bits%8388608
            local v = exponent == 0 and math.ldexp(fraction,-149)
                or math.ldexp(8388608+fraction,exponent-150)
            return bits >= 2147483648 and -v or v
        end
        if not timing then
            for i=1,n do
                local at=1+(i-1)*8
                position(i,number_at(at),number_at(at+4))
            end
        end
        seen, updates = n, updates+1
    end
    function b:set_positions(first, xy, ...)
        local argc, active = select("#", ...), ...
        if tick == nil then
            assert(mode == "batch-count" and first == 1 and argc == 1 and active == 1)
            assert(xy[1] == 0 and xy[2] == 0 and xy[3] == false and xy[4] == false)
            return
        end
        if mode == "batch-count" then
            assert(argc == 1 and active == n)
        else
            assert(argc == 0)
        end
        assert(previous_xy == nil or rawequal(xy, previous_xy))
        previous_xy = xy
        assert(first == 1 and #xy == n * 2)
        if not timing then
            for i = 1, n do position(i, xy[2*i-1], xy[2*i]) end
        end
        seen, updates = n, updates + 1
    end
    function b:draw(layer, z)
        assert(updates == 1 and layer == 0 and z == 0)
        batches = batches + 1
    end
    return b
end
dofile(project)
GameInit()
for t = 0, timing and 840 or 2 do
    tick, seen, backgrounds, updates, batches = t, 0, 0, 0, 0
    MainFrameFunc()
    MainRenderFunc()
    assert(seen == n and backgrounds == 1)
    assert(updates == (mode == "image" and 0 or 1) and batches == updates)
end
GameExit()
