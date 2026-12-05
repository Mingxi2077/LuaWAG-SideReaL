-- Benchmark producer for the same moving quads as the original table fixture.
-- Only the static layout is initialized here. Each render computes new XY data.
return function(project, count)
    local c = assert(package.loadlib(project.."column.dll", "luaopen_column"))()
    local ids, rows = c.new(count), c.new(count)
    local base_x, base_y = c.new(count), c.new(count)
    local x, world_y = c.new(count), c.new(count)
    c.iota(ids)
    for i = 0, count-1 do
        local row = math.floor(i / 160)
        c.set(rows, i+1, row)
        c.set(base_x, i+1, 4*(i%160))
        c.set(base_y, i+1, 4*(row%90))
    end
    return function(batch, tick)
        c.add(x, ids, tick)
        c.rem(x, x, 3)
        c.add(x, x, base_x)
        c.add(world_y, rows, tick)
        c.rem(world_y, world_y, 3)
        c.add(world_y, world_y, base_y)
        c.sub_from(world_y, 360, world_y)
        batch:set_positions_f32(1, c.pack_xy(x, world_y, count), count)
    end
end
