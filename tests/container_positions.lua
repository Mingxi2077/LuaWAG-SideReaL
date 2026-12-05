local C, Q, draw, image = wag.container, wag.collide, wag.draw, wag.image
local object = require("Lumi.Basic.object")
local project = require("WagLib.resolve").luminosa_dir() .. "/Project/"
local put = assert(C.write_positions, "missing wag.container.write_positions")
local a, b, mixed, retired, replacement, second_pool, inert, b_witness
local expected, tex, crop = {}, {}, nil
local phase, warmup, captured, callbacks = 0, 0, false, 0
local point = {kind="point"}

local function spawn(pool, group, x, y, texture)
    return C.spawn(pool, {class=2, group=group, x=x, y=y, hit=point, collides=true,
        visible=texture ~= nil, img=texture or 0, sx=6, sy=6})
end

function GameInit()
    wag.space.set_window_size(640,360)
    wag.space.set_render_size(640,360)
    wag.space.set_viewport{render={l=-320,b=-180,w=640,h=360},strategy="stretch"}
    wag.space.set_present_mode("stretch")
    wag.space.set_present_filter("nearest")
    for _, name in ipairs({"red","green","blue","black"}) do
        tex[name] = image.load_from_file(name,project .. name .. ".png")
    end
    local open = assert(package.loadlib(project .. "instance_batch_probe.dll","luaopen_instance_batch_probe"))
    local _, _, read = open()
    crop = read
    object.register(1,{frame=function(body) body.x,body.y,body.sx = -8,-48,8 end})
    C.register_class(2,{})
    local pool = C.new_pool("positions first")
    second_pool = C.new_pool("positions second")
    a = spawn(pool,1,-180,64,tex.red)
    b = spawn(second_pool,1,160,64,tex.green)
    mixed = object.new(1,{x=-200,y=72,img_id=tex.blue,group=1,hit=point,sy=6})
    retired = spawn(second_pool,1,136,80)
    inert = C.spawn(pool,{class=2,visible=false})
    expected[spawn(pool,2,-96,48)] = a
    b_witness = spawn(pool,2,48,16)
    expected[b_witness] = b
    expected[spawn(pool,2,-8,-48)] = mixed.handle
end

local function rejects(label, fragment, ...)
    local ok, msg = pcall(put,...)
    assert(not ok and type(msg) == "string" and msg:find(fragment,1,true),
           label .. ": expected " .. fragment .. ", got " .. tostring(msg))
    return msg
end

local meta = {__index=function() error("unexpected __index") end,
              __len=function() error("unexpected __len") end}
local function first_step()
    object.step(0) -- The mixed object's frame callback and 17-column publication still run.
    C.write(b,{sx=7})
    local hs = setmetatable({a,b,a,false},meta)
    local xy = setmetatable({-152,44,48,16,-96,48,"tail",false},meta)
    assert(select("#",put(hs,xy,3)) == 0)
    assert(select("#",put({false},{false},0)) == 0)
    put({inert},{(2-2^-23)*2^127,-(2-2^-23)*2^127},1)
    put({inert},{0.1,0},1)

    for _, n in ipairs({-1,1.5,"1",false,math.huge,0/0,2^30,2^53}) do
        rejects("count","count",hs,xy,n)
    end
    rejects("missing count","count",hs,xy)
    rejects("handles kind","table",false,xy,0)
    rejects("xy kind","table",hs,false,0)
    for _, bad in ipairs({false,tostring(a),-1,1.5,2^53,math.huge,0/0,0}) do
        rejects("handle before x","[2].handle",{a,bad},{101,102,false,false},2)
    end
    rejects("huge sparse prefix","[2].handle",{a},{101,102},2^30-1)
    rejects("raw handle hole","[2].handle",setmetatable({a,nil,a},meta),xy,3)
    rejects("raw x hole","[2].x",hs,setmetatable({101,102,nil,9},meta),2)
    rejects("raw y hole","[2].y",hs,setmetatable({101,102,9},meta),2)
    rejects("duplicate later in input","[1].y",{a,b,a},{101,false,102,103,-96,48},3)
    for _, bad in ipairs({"2",false,0/0,math.huge,-math.huge,2^128,-2^128}) do
        rejects("x before y and next handle","[2].x",{a,b,false},{101,102,bad,false},3)
        rejects("y before next handle","[2].y",{a,b,false},{101,102,103,bad},3)
    end
    C.kill(retired)
    rejects("killed this step","[2].handle",{a,retired},{101,102,103,104},2)
end

local function second_step()
    put({mixed.handle},{144,-48},1)
    object.step(0)
    replacement = spawn(second_pool,1,112,-16)
    assert(C.alive(replacement) and not C.alive(retired))
    expected[spawn(second_pool,2,112,-16)] = replacement
    local hs, xy = {a,retired}, {101,102,103,104}
    local msg = rejects("recycled slot","[2].handle",hs,xy,2)
    assert(msg:find("代号不匹配",1,true),msg)
    local thread = coroutine.create(function()
        put({b,b_witness},{40,32,40,32},2)
        return rejects("child pcall","[2].handle",hs,xy,2)
    end)
    local ok, child = coroutine.resume(thread)
    assert(ok and child:match("write_positions%[.*") == msg:match("write_positions%[.*"),tostring(child))
    local resumed, reason = coroutine.resume(coroutine.create(function() put(hs,xy,2) end))
    assert(not resumed and reason:find("[2].handle",1,true),tostring(reason))
end

function MainFrameFunc()
    if warmup < 2 then warmup = warmup+1; return end
    if phase == 2 then return end
    phase = phase+1
    if phase == 1 then first_step() else second_step() end
    callbacks = 0
    Q.check(1,2,function(hits)
        callbacks = callbacks+1
        local seen = {}
        assert(#hits == (phase == 1 and 6 or 8),"incorrect hit count")
        for i=1,#hits,2 do
            local actor, witness = hits[i], hits[i+1]
            assert(expected[witness] == actor and not seen[witness],"wrong or duplicate collision pair")
            seen[witness] = true
        end
    end)
end

function MainRenderFunc()
    if phase == 0 then return end
    assert(callbacks == 1,"missing or repeated same-step collision callback")
    draw.draw_image(tex.black,-1000,0,-320,180,640,360)
    draw.emit_containers()
    draw.capture_snapshot()
    captured = true
end

local function pixel(x,y,r,g,b)
    local h = image.load_from_snapshot("pos-pixel",x,y,1,1)
    local rr,gg,bb = crop(image.size(h))
    image.unload("pos-pixel")
    assert(rr == r and gg == g and bb == b,
           string.format("pixel (%d,%d) = %d,%d,%d expected %d,%d,%d",x,y,rr,gg,bb,r,g,b))
end

function ExtFrameFunc()
    if not captured then return end
    captured = false
    pixel(-92,44,255,0,0)
    if phase == 1 then pixel(61,12,0,255,0)
    else pixel(53,28,0,255,0); pixel(61,12,0,0,0) end
    pixel(5,-52,0,0,255)
    for _, p in ipairs({{-176,60},{164,60},{-148,40},{105,98},{-196,68}}) do
        pixel(p[1],p[2],0,0,0)
    end
    if phase == 2 then
        local out = assert(io.open("contract.ok","wb"))
        assert(out:write("two frames: collision IDs and draw pixels OK\n"))
        assert(out:close())
        wag.engine.exit()
    end
end
