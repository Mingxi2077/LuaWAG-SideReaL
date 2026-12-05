-- Author-script variant for the state fixture. Values remain in [0, 1023].
local band = bit.band

return function(values, count)
    for pass = 1, 8 do
        local phase = 0
        for i = 0, count - 1 do
            local v = values[i + 1] + 1 + phase
            if band(v + pass, 7) == 0 then v = v + 11 end
            values[i + 1] = band(v, 1023)
            phase = phase + 1
            if phase == 7 then phase = 0 end
        end
    end
end
