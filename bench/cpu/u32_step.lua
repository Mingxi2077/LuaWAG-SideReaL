-- Optional native-column benchmark. The caller supplies ordinary Lua values
-- and receives every result back in the same table before its clock stops.
local c = require("column")
local count, state, increments, tmp

return function(values, n, now)
    if count ~= n then
        state, increments, tmp = c.new(n), c.new(n), c.new(n)
        count = n
    end
    local start = now()
    c.upload(state, values)
    local uploaded = now()
    c.iota(increments)
    c.rem(increments, increments, 7)
    c.add(increments, increments, 1)
    for pass = 1, 8 do
        c.add(state, state, increments)
        c.add(tmp, state, pass)
        c.rem(tmp, tmp, 8)
        c.add_if(state, state, tmp, 0, 11)
        c.rem(state, state, 1024)
    end
    local computed = now()
    c.download(state, values)
    local finished = now()
    return finished-start, uploaded-start, computed-uploaded, finished-computed
end
