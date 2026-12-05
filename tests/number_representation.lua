local buffer = require("string.buffer")

function GameInit()
    local inputs = {tonumber("1"), tonumber("0")}
    local result = {}
    for i = 1, 512 do
        result[i] = (-inputs[1]) * inputs[2]
    end
    for i = 1, #result do assert(1 / result[i] == -math.huge, "lost negative zero") end

    -- Storing x + 0 after the loop becomes hot must preserve the sign of the sum.
    local function fill_sum(x)
        for i = 1, 512 do result[i] = x + 0 end
    end
    for i = 1, 16 do fill_sum(i) end
    fill_sum(-1 / math.huge)
    for i = 1, #result do assert(1 / result[i] == math.huge, "wrong zero sign after addition") end
    assert(1 / math.ceil(tonumber("-0.25")) == -math.huge, "ceil lost negative zero")

    -- Existing Win64 single-number recordings encode 42 as a double.
    local saved = string.char(7, 0, 0, 0, 0, 0, 0, 69, 64)
    assert(buffer.decode(saved) == 42 and buffer.encode(42) == saved, "changed numeric encoding")
    local file = assert(io.open("numbers.ok", "wb"))
    assert(file:write("negative zero and saved number OK\n"))
    assert(file:close())
end

function MainFrameFunc() wag.engine.exit() end
