-- Loaded as Project/main.lua by run_instance_batch.py in an isolated Release player.
local draw, image, space = wag.draw, wag.image, wag.space
local project = require("WagLib.resolve").luminosa_dir() .. "/Project/"
local control_only = os.getenv("WAG_INSTANCE_CONTROL") == "1"
local tex, scenes = {}, {}
local begin_query, end_query, crop_rgb, blend_enabled
local stopped, pending, frame, next_scene = false, nil, 0, 1
local frozen, phase_batch
local issues = {}
local width, height = 640, 360
local black, red, green, blue, white = 0x000000, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF

local function log(message)
    wag.log.info("instance-batch " .. message)
end

local function guarded(label, fn)
    if stopped then return end
    local ok, reason = pcall(fn)
    if not ok then
        stopped = true
        log("FAIL " .. label .. " | " .. tostring(reason))
        wag.engine.exit()
    end
end

local function rejects(label, fn, ...)
    assert(type(fn) == "function", label .. " has no callable API")
    local ok, reason = pcall(fn, ...)
    if ok or reason == nil then issues[#issues + 1] = label .. " was accepted or returned no error" end
end

local function load(name, asset)
    return image.load_from_file(name, project .. (asset or name) .. ".png")
end

local function batch(handle, count, w, h)
    return draw.new_instance_batch(handle, count, w, h)
end

function GameInit()
    guarded("setup", function()
        assert(rawget(_G, "jit") == nil and rawget(_G, "ffi") == nil)
        for _, name in ipairs({"jit", "jit.opt", "jit.util", "jit.profile", "ffi"}) do
            assert(not pcall(require, name), "unexpected runtime module: " .. name)
        end
        space.set_window_size(width, height)
        space.set_render_size(width, height)
        space.set_viewport{render={l=-320, b=-180, w=width, h=height}, strategy="stretch"}
        space.set_present_mode("stretch")
        space.set_present_filter("nearest")
        for _, name in ipairs({"black", "white", "red", "green", "blue",
                               "half_red", "half_green", "stripes", "corners"}) do
            tex[name] = load(name)
        end
        image.anchor(tex.corners, 0.25, 0.75)
        local suffix = package.config:sub(1, 1) == "\\" and ".dll" or ".so"
        local open_probe = assert(package.loadlib(project .. "instance_batch_probe" .. suffix, "luaopen_instance_batch_probe"))
        begin_query, end_query, crop_rgb, blend_enabled = open_probe()
    end)
end

local function read_crop(x, y, width, height, return_pixels)
    local handle = image.load_from_snapshot("instance-witness", x, y, width, height)
    local w, h = image.size(handle)
    local r, g, b, peak, pixels = crop_rgb(w, h, return_pixels)
    image.unload("instance-witness")
    return r, g, b, peak, pixels
end

local function check_pixel(sample)
    local x, y, rgb = unpack(sample)
    local r, g, b = read_crop(x, y, 1, 1)
    local er, eg, eb = math.floor(rgb / 65536), math.floor(rgb / 256) % 256, rgb % 256
    local delta = math.max(math.abs(r-er), math.abs(g-eg), math.abs(b-eb))
    if delta > (sample[4] or 0) then
        issues[#issues + 1] = string.format("pixel (%d,%d) RGB %d,%d,%d expected %d,%d,%d",
            x, y, r, g, b, er, eg, eb)
    end
end

-- quads excludes the common black backdrop and present. The query observes GL
-- submissions without changing blend, texture or framebuffer state.
local function scene(name, quads, render, samples)
    scenes[#scenes + 1] = {name=name, quads=quads, render=render, samples=samples}
    return scenes[#scenes]
end

local corners = {
    {-3,9,red}, {14,9,green}, {-3,0,blue}, {14,0,white},
    {-9,5,black}, {21,5,black}, {4,15,black}, {4,-7,black},
}

scene("control-empty", 0, function() end, {{0,0,black}})

scene("control-image", 1, function()
    draw.draw_image(tex.corners, 0, 0, 0, 0, 24, 16)
end, corners)

local function middle(x, layer)
    draw.set_state{blend="Add"}
    draw.draw_image(tex.half_green, layer, 0, x, 48, 24, 16)
    draw.reset_state()
end

local ordered_pixels = {
    {-108,40,0x800000,1}, {-103,40,0x808000,1}, {-96,40,0xC04000,1},
    {-83,40,0x804000,1}, {-78,40,0x800000,1}, {84,40,0xC08000,1},
}

-- Explicit layers give the optical control a known order even on the old player.
scene("control-alpha", nil, function()
    draw.draw_image(tex.half_red, 1, 0, -110, 48, 24, 16)
    middle(-105, 2)
    draw.draw_image(tex.half_red, 3, 0, -100, 48, 24, 16)
    draw.draw_image(tex.half_red, 1, 0, 70, 48, 24, 16)
    draw.draw_image(tex.half_red, 2, 0, 80, 48, 24, 16)
    middle(75, 3)
end, ordered_pixels)

local control_count = #scenes

scene("empty", 0, function()
    batch(tex.white, 0, 12, 10):draw(0, 0)
    batch(tex.white, 0, 12, 10):draw(0, 0, 1, 0)
    phase_batch:draw(0, 0, 2, 0)
end, {{4,-4,black}})

scene("zero-positions", 3, function()
    batch(tex.half_red, 3, 24, 16):draw(0, 0)
end, {{8,-8,0xE00000,1}, {-3,-8,black}, {8,3,black}, {27,-8,black}, {8,-19,black}})

scene("anchor", 1, function()
    batch(tex.corners, 1, 24, 16):draw(0, 0)
end, corners)

scene("freeze", 4, function()
    frozen = batch(tex.white, 4, 12, 10)
    local xy = {-175,50, -115,50, -55,50, 5,50}
    frozen:set_positions(1, xy)
    xy[3] = -225
    frozen:draw(0, 0, 2, 2)
    frozen:set_positions(2, {25,50, 85,50})
    frozen:draw(0, 0, 2, 1)
    frozen:set_positions(2, {145,50})
    frozen:draw(0, 0, 2, 1)
    frozen:set_positions(2, {205,50})
end, {{-110,45,white}, {-50,45,white}, {30,45,white}, {150,45,white},
      {-220,45,black}, {-170,45,black}, {10,45,black}, {90,45,black}, {210,45,black}})

scene("next-frame", 4, function()
    frozen:draw(0, 0)
end, {{-170,45,white}, {210,45,white}, {90,45,white}, {10,45,white},
      {-110,45,black}, {-50,45,black}, {30,45,black}, {150,45,black}})

scene("atomic", 3, function()
    local b = batch(tex.white, 3, 12, 10)
    b:set_positions(1, {-120,40, -60,40, 20,40})
    local set, emit = b.set_positions, b.draw
    rejects("odd XY length", set, b, 1, {100,40, 160})
    rejects("non-number after valid pair", set, b, 1, {100,40, 160,false})
    rejects("NaN after valid pair", set, b, 1, {100,40, 160,0/0})
    rejects("infinite X", set, b, 1, {100,40, math.huge,40})
    rejects("non-table positions", set, b, 1, false)
    rejects("negative first", set, b, -1, {100,40})
    rejects("zero first", set, b, 0, {100,40})
    rejects("fractional first", set, b, 1.5, {100,40})
    rejects("write past final slot", set, b, 3, {100,40, 160,40})
    rejects("draw before first", emit, b, 0, 0, 0, 1)
    rejects("fractional draw first", emit, b, 0, 0, 1.5, 1)
    rejects("negative draw count", emit, b, 0, 0, 1, -1)
    rejects("fractional draw count", emit, b, 0, 0, 1, 1.5)
    rejects("draw past final slot", emit, b, 0, 0, 3, 2)
    rejects("oversized draw first", emit, b, 0, 0, 2^40, 1)
    rejects("non-number layer", emit, b, false, 0)
    rejects("fractional layer", emit, b, 0.5, 0)
    rejects("NaN z", emit, b, 0, 0/0)
    rejects("infinite z", emit, b, 0, math.huge)
    b:draw(0, 0)
end, {{-115,35,white}, {-55,35,white}, {25,35,white}, {105,35,black}, {165,35,black}})

scene("dense-keys", 4, function()
    local function try(y, label, xy)
        local b = batch(tex.white, 3, 12, 10)
        b:set_positions(1, {-120,y})
        rejects(label, b.set_positions, b, 1, xy)
        b:draw(0, 0, 1, 1)
    end
    try(80, "hole", {[1]=100,[2]=80,[5]=160,[6]=80})
    try(50, "outlying key", {[1]=100,[2]=50,[71]=4})
    try(20, "zero-based key", {[0]=5,100,20})
    try(-10, "non-array key", {100,-10,extra=1})
end, {{-115,75,white},{105,75,black}, {-115,45,white},{105,45,black},
      {-115,15,white},{105,15,black}, {-115,-15,white},{105,-15,black}})

scene("counted-prefix", 4, function()
    local b = batch(tex.white, 4, 12, 10)
    b:set_positions(1, {-160,60, -100,60, -40,60, 20,60})
    local scratch = {-96,20, -32,20, 180,false, [99]=7, tag="workspace"}
    rejects("strict write with scratch tail", b.set_positions, b, 2, scratch)
    b:set_positions(2, scratch, 2)
    -- A dense numeric tail must also be ignored; the fourth slot stays at (20,60).
    b:set_positions(3, {-32,-20, 180,-20}, 1)
    b:set_positions(1, {false,tag=true}, 0)

    local lookups = 0
    local hole = setmetatable({180,80, [4]=80}, {__index=function()
        lookups = lookups + 1
        return 240
    end})
    local set = b.set_positions
    rejects("counted raw hole after valid pair", set, b, 2, hole, 2)
    assert(lookups == 0, "counted read invoked __index")
    rejects("counted invalid second y", set, b, 2, {180,80, 240,false}, 2)
    rejects("counted NaN after valid pair", set, b, 2, {180,80, 240,0/0}, 2)
    rejects("counted missing final y", set, b, 2, {180,80, 240}, 2)
    rejects("counted destination overrun", set, b, 4, {180,80, 240,80}, 2)
    rejects("counted first is zero", set, b, 0, {180,80}, 1)
    rejects("negative position count", set, b, 2, {180,80}, -1)
    rejects("fractional position count", set, b, 2, {180,80}, 1.5)
    rejects("infinite position count", set, b, 2, {180,80}, math.huge)
    b:draw(0, 0)
end, {{-155,55,white}, {-95,55,black}, {-35,55,black}, {25,55,white},
      {-91,15,white}, {-27,-25,white}, {-27,15,black}, {185,-25,black},
      {185,75,black}, {245,75,black}})

scene("packed-positions", 4, function()
    local b = batch(tex.white, 3, 12, 10)
    b:set_positions(1, {-120,32, -24,32, 96,32})
    local function word(bits)
        return string.char(bits%256, math.floor(bits/256)%256,
                           math.floor(bits/65536)%256, math.floor(bits/16777216))
    end
    local y = word(0x42000000) -- 32
    local left = word(0xC2810000)..y -- -64.5
    local middle = word(0x41800000)..y -- 16
    local right = word(0x42800000)..y -- 64
    b:set_positions_f32(2, left..middle, 2)
    b:draw(0, 0, 2, 1)
    b:set_positions_f32(2, right..word(0x7fc00001), 1)
    b:set_positions_f32(4, "", 0)
    local set = b.set_positions_f32
    rejects("packed short last pair", set, b, 1, middle..y, 2)
    for _, bits in ipairs({0x7fc00001, 0x7f800000, 0xff800000}) do
        rejects("packed nonfinite late component", set, b, 1, middle..y..word(bits), 2)
    end
    rejects("packed out-of-range write", set, b, 3, left..right, 2)
    rejects("packed fractional count", set, b, 1, right, 0.5)
    rejects("packed missing count", set, b, 1, right)
    rejects("packed number coerced to bytes", set, b, 1, 12345678, 1)
    b:draw(0, 0)
end, {{-115,27,white}, {-59,27,white}, {21,27,white}, {69,27,white},
      {-19,27,black}, {101,27,black}})

scene("alpha-order", nil, function()
    local b = batch(tex.half_red, 4, 24, 16)
    b:set_positions(1, {-110,48, -100,48, 70,48, 80,48})
    b:draw(0, 0, 1, 1)
    middle(-105, 0)
    b:draw(0, 0, 2, 1)
    b:draw(0, 0, 3, 2)
    middle(75, 0)
end, ordered_pixels)

-- One texture change per sprite spans a full vertex buffer. The equal-texture
-- pair after the boundary must still merge and keep both positions.
scene("texture-run-boundary", 2052, function()
    draw.draw_image(tex.red, 0, 0, -100, 50, 8, 8)
    for i = 1, 2045 do
        local image = i % 2 == 1 and tex.green or tex.red
        draw.draw_image(image, 0, i, -180, -60, 2, 2)
    end
    draw.draw_image(tex.blue,  0, 2046, -50, 50, 8, 8)
    draw.draw_image(tex.red,   0, 2047, -20, 50, 8, 8)
    draw.draw_image(tex.green, 0, 2048,  10, 50, 8, 8)
    draw.draw_image(tex.blue,  0, 2049,  40, 50, 8, 8)
    draw.draw_image(tex.blue,  0, 2050,  70, 50, 8, 8)
    draw.draw_image(tex.red,   0, 2051, 100, 50, 8, 8)
end, {{-96,46,red}, {-46,46,blue}, {-16,46,red}, {14,46,green},
      {44,46,blue}, {74,46,blue}, {104,46,red}, {0,0,black}})

-- Consecutive texture changes share a vertex upload. A material change inside
-- that run must take effect on this quad and persist through the next texture.
scene("texture-run-material", 6, function()
    draw.draw_image(tex.red, 0, 0, -90, 50, 16, 16)
    draw.draw_image(tex.green, 0, 1, -60, 50, 16, 16)
    draw.set_state{fog={near=-1, far=0, strength=1, color=0x0000ff}}
    draw.draw_image(tex.red, 0, 2, -30, 50, 16, 16)
    draw.draw_image(tex.green, 0, 3, 0, 50, 16, 16)
    draw.reset_state("fog")
    draw.draw_image(tex.red, 0, 4, 30, 50, 16, 16)
    draw.draw_image(tex.green, 0, 5, 60, 50, 16, 16)
end, {{-82,42,red}, {-52,42,green}, {-22,42,blue}, {8,42,blue},
      {38,42,red}, {68,42,green}})

-- At the overlap, the left quad supplies its green half and the right its red
-- half. Swapping only the declaration order swaps which color dominates.
scene("within-range", nil, function()
    local b = batch(tex.stripes, 2, 24, 16)
    b:set_positions(1, {-100,40, -88,40})
    b:draw(0, 0)
    b:set_positions(1, {92,40, 80,40})
    b:draw(0, 0)
end, {{-82,32,0x804000,1}, {98,32,0x408000,1}})

scene("container-order", 4, function()
    local c = wag.container
    c.register_class(1, {})
    local pool = c.new_pool("instance-order")
    local function spawn(left)
        return c.spawn(pool, {class=1, img=tex.half_green, x=left, y=40, sx=12, sy=8, layer=5, z=2})
    end
    -- Both containers exist before either range is drawn. Their order comes
    -- from this single explicit emit, independently of the time of spawn.
    local left, right = spawn(-104), spawn(80)
    local b = batch(tex.half_red, 2, 24, 16)
    b:set_positions(1, {-112,40, 72,40})
    b:draw(5, 2, 1, 1)
    draw.emit_containers()
    b:draw(5, 2, 2, 1)
    c.kill(left)
    c.kill(right)
end, {{-108,32,0x800000,1}, {-98,32,0x408000,1}, {-84,32,0x008000,1},
      {76,32,0x800000,1}, {86,32,0x804000,1}, {100,32,0x008000,1}})

local first_fill, first_light_frame
scene("light-mask", nil, function()
    local light = wag.light
    light.load_shader(project)
    light.set_space{l=-320, b=-180, w=width, h=height}
    light.band{id="instances", from=5, to=5}
    local b = batch(tex.blue, 4, 32, 24)
    b:set_positions(1, {-112,48, -64,48, -16,48, 56,48})
    b:draw(5, 0, 2, 2) -- The only two members of the self_only mask.
    b:draw(6, 0, 4, 1)
    draw.draw_image(tex.half_red, 7, 0, -48, 48, 32, 24)
    light.add{kind="point", x=0, y=36, radius=160, color=0xFF00FF00,
              intensity=1, layer=5, reach="self_only", depth=0}
    light.commit("instances")
    local stats = light.stats()
    first_fill, first_light_frame = stats.fill_ratio, frame
    assert(stats.bands == 1 and stats.commits == 1 and stats.lights == 1 and stats.fill_ratio > 0,
           string.format("band work: bands=%d commits=%d lights=%d fill=%g",
               stats.bands, stats.commits, stats.lights, stats.fill_ratio))
    -- A lower layer after the cut must still blend over the already-lit cyan.
    draw.draw_image(tex.half_red, -99, 0, 0, 48, 32, 24)
end, {{-96,36,black}, {-56,36,0x00FFFF}, {-40,36,0x80FF7F,1}, {-24,36,0x800000,1},
      {-8,36,0x00FFFF}, {8,36,0x807F7F,1}, {24,36,0x800000,1}, {70,36,blue}, {-56,16,black}})

scene("light-fill-next", nil, function()
    local light = wag.light
    light.band{id="repeat", from=5, to=5}
    draw.draw_image(tex.blue, 5, 0, -16, 48, 32, 24)
    light.add{kind="point", x=0, y=36, radius=160, color=0xFF00FF00,
              intensity=1, layer=5, reach="self_only", depth=0}
    light.commit("repeat")
    local stats = light.stats()
    assert(frame == first_light_frame + 1 and stats.lights == 1 and stats.commits == 1)
    if stats.fill_ratio ~= first_fill or stats.fill_ratio <= 0 then
        issues[#issues+1] = string.format("same light on frames %d/%d: fill_ratio %.12g then %.12g",
            first_light_frame, frame, first_fill, stats.fill_ratio)
    end
end, {{0,36,0x00FFFF}})

scene("empty-mask-occluder", nil, function()
    local light = wag.light
    light.band{id="empty-members", from=5, to=5}
    draw.draw_image(tex.blue, 6, 0, 0, 56, 80, 40)
    local occ = light.occluders
    occ.new("outside")
    local handle = occ.spawn("outside", {x=40,y=36,w=32,h=24,depth=128,transmission=0})
    light.add{kind="point", x=40,y=36,radius=80,color=0xFF00FF00,
              intensity=1,layer=5,reach="self_only",depth=0}
    light.commit("empty-members")
    local stats = light.stats()
    assert(stats.occluders == 1 and stats.lights == 1 and stats.commits == 1)
    occ.kill(handle)
end, {{40,36,blue}, {16,36,blue}, {88,36,black}})

local disable_at_render_end = false
function OnRenderEnd()
    if disable_at_render_end then
        assert(blend_enabled(false) == false)
        disable_at_render_end = false
    end
end

-- Both frames leave blend disabled in the final author hook. Only pending
-- light composition enables it again before the presentation pass.
for _, name in ipairs({"present-blend-off", "present-blend-light"}) do
    local lit = name == "present-blend-light"
    local s = scene(name, nil, function()
        draw.draw_image(tex.red, 0, 0, -50, 10, 12, 10)
        if lit then
            wag.light.add{kind="point", x=80, y=80, radius=12, color=0xFFFFFFFF,
                          intensity=1, layer=0, reach="below", depth=0}
        end
        disable_at_render_end = true
    end, {{-45,5,red}})
    s.verify = function()
        assert(not disable_at_render_end and blend_enabled() == lit, "incorrect blend enable after present")
        blend_enabled(true)
    end
end

scene("layer-z", 4, function()
    local b = batch(tex.red, 2, 18, 12)
    b:set_positions(1, {-60,20, 60,20})
    b:draw(2, -9, 1, 1)
    draw.draw_image(tex.green, 1, 9, -60, 20, 18, 12)
    b:draw(1, 0.5, 2, 1)
    draw.draw_image(tex.green, 1, -0.5, 60, 20, 18, 12)
end, {{-54,14,red}, {66,14,red}})

scene("resources", 3, function()
    local first = load("changing", "red")
    local a = batch(first, 1, 16, 12)
    a:set_positions(1, {-120,-20})
    a:draw(0, 0)
    local second = load("changing", "green")
    assert(first ~= second and image.lookup("changing") == second, "replacement did not rebind image")
    rejects("create from replaced handle", batch, first, 1, 16, 12)
    rejects("draw replaced handle", a.draw, a, 0, 0)
    local b = batch(second, 1, 16, 12)
    b:set_positions(1, {-60,-20})
    b:draw(0, 0)
    image.unload("changing")
    assert(image.lookup("changing") == nil, "unload left name bound")
    rejects("create from unloaded handle", batch, second, 1, 16, 12)
    rejects("draw unloaded handle", b.draw, b, 0, 0)
    local c = batch(load("changing", "blue"), 1, 16, 12)
    c:set_positions(1, {20,-20})
    c:draw(0, 0)
    rejects("stale batch after name reuse", b.draw, b, 0, 0)
    a, b, c = nil, nil, nil
    collectgarbage("collect")
end, {{-112,-26,red}, {-52,-26,green}, {28,-26,blue}})

local glyph_a, glyph_b
local atlas = scene("glyph-versions", 2, function()
    local font = wag.font.load_ttf("review-font", project .. "fixture.ttf", 40)
    glyph_a = assert(wag.font.glyph(font, string.byte("A")))
    assert(not glyph_a.missing and glyph_a.uw > 0 and glyph_a.uh > 0)
    local w, h = image.size(glyph_a.image)
    local b = batch(glyph_a.image, 2, w, h)
    b:set_positions(1, {-260,100, 40,100})
    b:draw(0, 0, 1, 1)
    glyph_b = assert(wag.font.glyph(font, string.byte("B")))
    assert(not glyph_b.missing and glyph_b.uw > 0 and glyph_b.uh > 0 and glyph_a.image == glyph_b.image,
           "expected two inked glyphs on the same atlas page")
    b:draw(0, 0, 2, 1)
end, {})

atlas.verify = function()
    local function ink(left, glyph)
        local _, _, _, peak = read_crop(left + glyph.u + glyph.uw/2,
            100 - glyph.v - glyph.uh/2, glyph.uw, glyph.uh)
        return peak
    end
    local a1, a2 = ink(-260, glyph_a), ink(40, glyph_a)
    local b1, b2 = ink(-260, glyph_b), ink(40, glyph_b)
    if a1 < 128 or a1 ~= a2 or b1 ~= 0 or b2 < 128 then
        issues[#issues+1] = string.format("glyph peak before/after append: A=%d/%d B=%d/%d", a1,a2,b1,b2)
    end
end

do
    local a_top, b_top = 80, -16
    local before, after, reference = -192, 0, 192
    local ref_a, ref_b

    local function glyph(face, letter)
        local g = assert(wag.font.glyph(face, string.byte(letter)))
        assert(not g.missing and g.uw > 0 and g.uh > 0, "expected inked glyph " .. letter)
        return g
    end

    local function same_uv(a, b)
        return a.u == b.u and a.v == b.v and a.uw == b.uw and a.uh == b.uh
    end

    local function tile(page, uv, left, top)
        draw.draw_image(page, 0, 0, left, top, uv.uw, uv.uh, uv.u, uv.v, uv.uw, uv.uh)
    end

    local subrect = scene("glyph-subrect-versions", 6, function()
        local path = project .. "fixture.ttf"
        local calibration = wag.font.load_ttf("glyph-uv-reference", path, 40)
        ref_a = glyph(calibration, "A")
        ref_b = glyph(calibration, "B")
        assert(ref_a.image == ref_b.image, "reference A/B must share a page")
        assert(ref_a.u + ref_a.uw <= ref_b.u or ref_b.u + ref_b.uw <= ref_a.u or
               ref_a.v + ref_a.uh <= ref_b.v or ref_b.v + ref_b.uh <= ref_a.v, "A/B UV rectangles overlap")

        local face = wag.font.load_ttf("glyph-uv-subject", path, 40)
        local a = glyph(face, "A")
        assert(a.image ~= ref_a.image and same_uv(a, ref_a), "expected matching layouts on independent pages")
        -- Only UV coordinates come from the reference. This B rectangle is still blank on a.image.
        tile(a.image, ref_b, before, b_top)
        tile(a.image, a, before, a_top)
        local b = glyph(face, "B")
        assert(b.image == a.image and same_uv(b, ref_b), "new B did not occupy the predicted rectangle")
        tile(b.image, b, after, b_top)
        tile(a.image, a, after, a_top)
        tile(ref_b.image, ref_b, reference, b_top)
        tile(ref_a.image, ref_a, reference, a_top)
    end, {})

    subrect.verify = function()
        local function patch(left, top, uv)
            local _, _, _, peak, pixels = read_crop(left + uv.uw/2, top - uv.uh/2, uv.uw, uv.uh, true)
            assert(type(pixels) == "string" and #pixels > 0, "missing RGBA snapshot crop")
            return pixels, peak
        end
        local a_ref, a_ink = patch(reference, a_top, ref_a)
        local b_ref, b_ink = patch(reference, b_top, ref_b)
        assert(a_ink >= 128 and b_ink >= 128 and a_ref ~= b_ref, "expected distinct visible reference glyphs")
        local blank, blank_ink = patch(before, -112, ref_b)
        assert(blank_ink == 0, "expected black backdrop in the control crop")
        if patch(before, b_top, ref_b) ~= blank then
            issues[#issues+1] = "B UV submitted before first lookup differs from black"
        end
        if patch(after, b_top, ref_b) ~= b_ref then
            issues[#issues+1] = "B UV submitted after first lookup differs from reference B"
        end
        if patch(before, a_top, ref_a) ~= a_ref or patch(after, a_top, ref_a) ~= a_ref then
            issues[#issues+1] = "disjoint A UV differs from reference A before or after append"
        end
    end
end

local far_left, far_x = 16777217, 16777220
local precision = scene("large-viewport", nil, function()
    draw.draw_image(tex.black, -999, 0, far_x-4, 88, 40, 72)
    draw.draw_image(tex.white, 0, 0, far_x, 72, 8, 8)
    local b = batch(tex.white, 1, 8, 8)
    b:set_positions(1, {far_x,40})
    b:draw(0, 0)
    space.set_viewport{render={l=-320,b=-180,w=width,h=height},strategy="stretch"}
end, {})

precision.prepare = function()
    space.set_viewport{render={l=far_left,b=-180,w=640,h=height},strategy="stretch"}
end

precision.verify = function()
    for dx = -2, 9 do
        local x = far_x + dx + 0.5
        local ref = read_crop(x, 68, 1, 1)
        local got = read_crop(x, 36, 1, 1)
        local expected = dx >= 0 and dx < 8 and 255 or 0
        if ref ~= expected or got ~= ref then
            issues[#issues+1] = string.format("output column %d: draw_image=%d batch=%d expected=%d",
                far_x - far_left + dx, ref, got, expected)
        end
    end
end

scene("coroutine-error", nil, function()
    local h = load("retired-coroutine", "red")
    local b = batch(h, 1, 12, 12)
    image.unload("retired-coroutine")
    local live = batch(tex.blue, 1, 12, 12)
    live:set_positions(1, {-24,36})
    local function try_draw(item)
        local ok, reason = pcall(item.draw, item, 0, 0)
        -- The script line can differ between the parent and child stacks.
        if type(reason) == "string" then reason = reason:gsub("^.-:%d+: ", "") end
        return ok, reason
    end
    local accepted, reference = try_draw(b)
    assert(not accepted and type(reference) == "string" and #reference > 0, "parent stale-image control failed")
    local co = coroutine.create(function()
        live:draw(0, 0)
        return try_draw(b)
    end)
    local resumed, ok, reason = coroutine.resume(co)
    if not resumed or ok ~= false or reason ~= reference or coroutine.status(co) ~= "dead" then
        issues[#issues+1] = string.format("resume=%s; child pcall=%s; child error=%s (%s); parent control=%s",
            tostring(resumed), tostring(ok), type(reason), type(reason) == "string" and reason or "-",
            reference)
    end
    draw.draw_image(tex.green, 0, 0, 12, 36, 12, 12)
end, {{-18,30,blue}, {18,30,green}, {6,-6,black}})

function MainFrameFunc()
    if frame < 2 or next_scene ~= control_count + 1 or control_only then return end
    guarded("API / logic phase", function()
        assert(type(draw.new_instance_batch) == "function", "missing wag.draw.new_instance_batch")
        phase_batch = batch(tex.white, 2, 12, 10)
        rejects("draw in MainFrameFunc", phase_batch.draw, phase_batch, 0, 0)
        rejects("zero draw in MainFrameFunc", phase_batch.draw, phase_batch, 0, 0, 1, 0)
        rejects("non-image", batch, false, 1, 12, 10)
        rejects("negative capacity", batch, tex.white, -1, 12, 10)
        rejects("fractional capacity", batch, tex.white, 1.5, 12, 10)
        rejects("infinite capacity", batch, tex.white, math.huge, 12, 10)
        rejects("NaN width", batch, tex.white, 1, 0/0, 10)
        rejects("infinite height", batch, tex.white, 1, 12, math.huge)
        assert(#issues == 0, table.concat(issues, " / "))
        log("PASS api-logic")
    end)
end

local primed = false
function MainRenderFunc(info)
    if stopped or frame < 2 then return end
    -- Present a snapshot before measuring. Startup window redraws can use it
    -- while SDL processes the requested resize between render and readback.
    if not primed then
        draw.draw_image(tex.black, -1000, 0, -320, 180, width, height)
        draw.capture_snapshot()
        primed = true
        return
    end
    local s = scenes[next_scene]
    guarded(s.name .. " submit", function()
        if s.prepare then
            s.prepare()
            s.prepare = nil
            return
        end
        if s.quads ~= nil then begin_query() end
        draw.draw_image(tex.black, -1000, 0, -320, 180, width, height)
        s.render()
        draw.capture_snapshot()
        s.frame = info.frame
        pending = s
    end)
end

function ExtFrameFunc()
    frame = frame + 1
    if not pending or stopped then return end
    local s = pending
    pending = nil
    guarded(s.name .. " readback", function()
        local detail = " | frame=" .. s.frame
        if s.quads ~= nil then
            local got = end_query()
            local expected = 4 + 2 * s.quads -- black background and final presentation each draw a quad
            if got ~= expected then issues[#issues + 1] = "expected GPU primitives=" .. expected end
            detail = detail .. string.format(" GPU primitives=%d", got)
        end
        for _, sample in ipairs(s.samples) do check_pixel(sample) end
        if s.verify then s.verify() end
        if #issues == 0 then
            log("PASS " .. s.name .. detail)
        else
            log("FAIL " .. s.name .. detail .. " | " .. table.concat(issues, " / "))
            if next_scene <= control_count then
                stopped = true
                wag.engine.exit()
                return
            end
            issues = {}
        end
        if next_scene == (control_only and control_count or #scenes) then
            log("DONE")
            stopped = true
            wag.engine.exit()
        else
            next_scene = next_scene + 1
        end
    end)
end
