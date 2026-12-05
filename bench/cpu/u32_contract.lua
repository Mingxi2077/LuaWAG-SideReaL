local column = require("column")
local buffer = require("string.buffer")

function GameInit()
    local a, b = column.new(3), column.new(3)
    local max = 2^32 - 1
    column.upload(a, {max, 17, 0})
    assert(not pcall(column.upload, a, {1, 2, 3.5}))
    assert(not pcall(column.set, a, 3, "1"))
    assert(not pcall(column.set, a, 0, 0))
    assert(column.get(a, 1) == max and column.get(a, 2) == 17 and column.get(a, 3) == 0)
    column.add(b, a, 1)
    column.add_if(b, a, b, 0, 1)
    local values = {0, 0, 0, "suffix"}
    column.download(b, values)
    assert(values[1] == 0 and values[2] == 17 and values[3] == 0 and values[4] == "suffix")
    column.rem(b, a, max-1)
    assert(column.get(b, 1) == 1 and column.get(b, 2) == 17)
    assert(not pcall(column.rem, b, a, 0))
    column.iota(b)
    column.rem(b, b, 2)
    assert(column.get(b, 1) == 0 and column.get(b, 2) == 1 and column.get(b, 3) == 0)
    local negzero = -1/math.huge
    column.set(b, 3, negzero)
    assert(1/column.get(b, 3) == math.huge and 1/negzero == -math.huge)
    assert(buffer.encode(column.get(a, 2)) == buffer.encode(17))
    column.upload(a, {1, 16777217, 1})
    column.upload(b, {2, 0, max})
    local indices = {0, 0, "suffix"}
    assert(column.match_indices(a, 1, indices) == 2)
    assert(indices[1] == 1 and indices[2] == 3 and indices[3] == "suffix")
    local xy = column.pack_xy(a, b, 2)
    -- (1,2), (16777216,0): the second x is rounded to the nearest binary32.
    assert(xy == string.char(0,0,128,63, 0,0,0,64, 0,0,128,75, 0,0,0,0))
    column.sub_from(b, 1, b)
    assert(column.get(b, 1) == max and column.get(b, 3) == 2)
    assert(#column.pack_xy(a, b, 0) == 0 and not pcall(column.pack_xy, a, b, 4))
    assert(xy:byte(8) == 64) -- Later writes cannot change the captured byte string.
    local empty = column.new(0)
    column.upload(empty, {})
    column.download(empty, values)
    assert(values[4] == "suffix")

    -- Check the caller's table after all eight passes, including reuse and resize.
    local update = require("Project.u32_step")
    local function clock() return 0 end
    for trial, n in ipairs({0, 1, 7, 8, 2048, 32768, 32768, 7}) do
        local actual, expected = {}, {}
        for i = 1, n do
            local v = trial % 2 == 0 and (max - i % 13) or (17*i + trial) % 1024
            actual[i], expected[i] = v, v
        end
        actual[n+1] = "suffix"
        for pass = 1, 8 do
            for i = 1, n do
                local v = expected[i] + 1 + (i-1) % 7
                if (v + pass) % 8 == 0 then v = v + 11 end
                expected[i] = v % 1024
            end
        end
        update(actual, n, clock)
        for i = 1, n do
            assert(actual[i] == expected[i], ("size %d, index %d"):format(n, i))
        end
        assert(actual[n+1] == "suffix")
    end
    local f = assert(io.open(assert(os.getenv("CPU_U32_CHECK")), "wb"))
    assert(f:write("u32 ok\n")); assert(f:close())
end

function MainFrameFunc() wag.engine.exit() end
