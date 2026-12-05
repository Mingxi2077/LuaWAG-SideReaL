local dense, open_column, scroll, pack, count = ...
assert(jit.status(), "expected JIT enabled")
local c = open_column()
assert(type(c.pack_xy) == "function", "column.dll lacks pack_xy")

-- Both controls run every native coordinate operation. Only the pack is elided.
local unpacked = {}
if not pack then
    c.pack_xy = function(x, y, n)
        assert(n == count)
        return unpacked
    end
end

local function make_scroll()
    local base_x, base_y, x, world_y = c.new(count), c.new(count), c.new(count), c.new(count)
    for i = 0, count - 1 do
        local row = math.floor(i / 160)
        c.set(base_x, i + 1, 4 * (i % 160) + i % 3)
        c.set(base_y, i + 1, 4 * (row % 90) + row % 3)
    end
    return function(batch, tick)
        c.add(x, base_x, tick)
        c.rem(x, x, 639)
        c.add(world_y, base_y, tick)
        c.rem(world_y, world_y, 359)
        c.sub_from(world_y, 360, world_y)
        batch:set_positions_f32(1, c.pack_xy(x, world_y, count), count)
    end
end

local submit
if scroll then
    submit = make_scroll()
else
    -- Give the repository factory the exact module opened from --column-dll.
    local function loadlib(path, symbol)
        assert(path == "column.dll" and symbol == "luaopen_column")
        return function() return c end
    end
    setfenv(dense, setmetatable({package = {loadlib = loadlib}}, {__index = _G}))
    submit = dense("", count)
end

local batch, received = {}, 0
function batch:set_positions_f32(first, data, n)
    assert(first == 1 and n == count, "unexpected XY range")
    if pack then
        assert(type(data) == "string" and #data == 8 * n, "expected packed f32 XY pairs")
    else
        assert(data == unpacked, "expected compute-only handoff")
    end
    received = received + 1
end

return function(first, last)
    for tick = first, last do
        submit(batch, tick)
        assert(received == tick + 1, "expected one XY handoff per tick")
    end
end
