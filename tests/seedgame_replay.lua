-- Standalone checks; the engine loads this file by its module name instead.
if (...) == "--pause-quad" then
    package.path = "./runtime/Luminosa/?.lua;./?.lua;" .. package.path
    -- No device, menu widgets or GameInit: observe only the actual background submission.
    local quad
    wag = {
        space = { get_frame_size = function() return 901, 507 end,
            get_viewport = function() return { render = { w = 400, h = 300 } } end },
        draw = { set_state = function() end, draw_vertices = function(_, _, _, ...)
            quad = { ... }
        end },
    }
    package.loaded["WagLib.audio"] = {}
    package.loaded["Projects.SeedGame.game"] = {}
    package.loaded["Projects.SeedGame.menu"] = { draw_pause = function() end,
        draw_replay_pause = function() end }
    require("Projects.SeedGame.main")
    local m = require("Projects.SeedGame.state").M
    m.bg = 1
    for _, mode in ipairs({ "pause", "replay_pause" }) do
        m.mode, quad = mode, nil
        PauseRenderFunc({})
        assert(quad and #quad == 4, mode .. ": no background quad")
        local w, h, top_v = 0, 0, 0
        for _, v in ipairs(quad) do
            assert(type(v.v) == "number", mode .. ": missing numeric vertex v")
            w, h, top_v = math.max(w, v.x), math.max(h, v.y), math.max(top_v, v.v)
        end
        assert(w == 901 and h == 507 and top_v == 507,
            mode .. ": background must cover the internal frame, not the render box")
    end
    print("PASS SeedGame pause and replay_pause background: 901x507 frame, 400x300 viewport")
    return
end
if (...) == "--format" then
    local _, dir = ...
    assert(dir, "usage: luajit tests/seedgame_replay.lua --format <empty directory>")
    local path = dir .. "/seedgame.rep"
    local existing = io.open(path, "rb")
    if existing then existing:close(); error("not overwriting " .. path) end
    package.path = "./runtime/Luminosa/?.lua;./?.lua;" .. package.path
    wag = { install_root = dir, log = { info = print } }
    local r = require("Projects.SeedGame.replay")
    r.begin_recording()
    r.record({ left = true }, 1 / 60)
    r.record({ right = true, jump = true }, 3 / 60)
    assert(r.save())
    local f = assert(io.open(path, "rb"))
    local bytes = assert(f:read("*a")); assert(f:close())
    assert(bytes == "seedgame-rep 2\n2\n4\n1 0 0\n0 1 1\n", "wrong v2 header or input rows")
    r.begin_recording() -- clear the recording before reading it back
    assert(r.load()); assert(r.begin_playback())
    assert(#r.frames == 2 and r.total_grains == 4 and r.progress(1 / 60) == 25,
        "playback progress must use stored grains, not the row count")
    local a, b = r.next_controls(), r.next_controls()
    assert(a.left and not a.right and not a.jump and not b.left and b.right and b.jump)
    assert(r.next_controls() == nil)
    assert(os.remove(path))
    print("PASS SeedGame replay format: 2 rows, 4 grains")
    return
end

local prefix = (...):match("^(.*)%.[^.]+$")
local input = require("WagLib.input")
local S = require(prefix .. ".state")
local M = S.M
local replay = require(prefix .. ".replay")

local controls = {
    { seed_right = true },
    { seed_right = true, seed_jump = "press" },
    { seed_left = true, seed_jump = true }, -- held, not pressed again
    { seed_jump = "press" },
    {},
}
local position_steps = { 1, 2, 1, 1, 1 }
local confirm = { seed_confirm = "press", seed_jump = "press" }
local down_confirm = { seed_down = "press", seed_confirm = "press", seed_jump = "press" }
local pause = { seed_pause = "press" }
local held_pause = { seed_pause = true }
local live = { seed_left = true, seed_right = true, seed_jump = "press" }
local actions = {}
local function inactive() return false end
local source = {
    down = function(action) return actions[action] ~= nil end,
    press = function(action) return actions[action] == "press" end,
    release = inactive,
    mouse_pos = function() return 0, 0 end,
    wheel = function() return 0, 0 end,
    gamepad_devices = function() return {} end,
    gamepad_connected = inactive,
    gamepad_down = inactive,
    gamepad_press = inactive,
    gamepad_release = inactive,
    gamepad_axis = function() return 0 end,
}

local function observe()
    local p, radial, aimed = M.player, M.bosses[1], M.bosses[2]
    return {
        mode = M.mode, engine = wag.engine.get_state(), cursor = replay.index, rows = #replay.frames,
        world = {
            time = M.time, x = p.x, y = p.y, vx = p.vx, vy = p.vy,
            score = M.score, score_timer = M.score_timer, deaths = M.deaths,
            invuln = M.invuln, target_fps = M.target_fps, bullets = #M.bullets,
            radial_y = radial and radial.y, phase = aimed and aimed.phase,
            aimed_x = aimed and aimed.x, aimed_y = aimed and aimed.y,
            aimed_fire = aimed and aimed.fire,
        },
    }
end

local function expect_state(label, observed, mode, engine, cursor)
    assert(observed.mode == mode and observed.engine == engine and observed.cursor == cursor,
        string.format("%s expected mode=%s engine=%s cursor=%d, got mode=%s engine=%s cursor=%d time=%.17g",
            label, mode, engine, cursor, observed.mode, observed.engine, observed.cursor, observed.world.time))
end

local function same_world(label, observed, expected)
    for field, value in pairs(expected.world) do
        assert(observed.world[field] == value, string.format("%s %s expected %s, got %s",
            label, field, tostring(value), tostring(observed.world[field])))
    end
end

local function receipt(message)
    wag.log.info("seedgame-replay " .. message)
end

local function tick(keys)
    return coroutine.yield(keys or {})
end

local function check_playback_step(round, number, recorded)
    local label = "playback step " .. number
    expect_state(label .. " after Ext", round.ext, "replay", "normal", number)
    expect_state(label .. " after Main", round.main, "replay", "normal", number + 1)
    expect_state(label, round.settled, "replay", "normal", number + 1)
    same_world(label, round.settled, recorded[number])
end

local function expect_paused(label, round, mode, cursor, expected)
    expect_state(label, round.settled, mode, "paused", cursor)
    same_world(label, round.settled, expected)
end

local function pause_at(mode, cursor, expected)
    local opened = tick(pause)
    expect_state("pause request Ext", opened.ext, mode, "normal", cursor)
    assert(not opened.pause, "pause request round dispatched PauseFrameFunc")
    expect_paused("pause request", opened, mode, cursor, expected)
    expect_paused("hold Escape", tick(held_pause), mode, cursor, expected)
    expect_paused("release Escape", tick(), mode, cursor, expected)
end

local function finish_playback(recorded)
    local last = #recorded
    for number = 4, last do
        check_playback_step(tick(live), number, recorded)
    end
    local eof = tick(live)
    expect_state("EOF", eof.settled, "menu", "normal", 1)
    assert(not replay.playing and eof.settled.world.time == recorded[last].world.time,
        "EOF advanced the world or left playback active")
end

local function queue_replay_jump()
    local f = assert(io.open(wag.install_root .. "/debug/command.txt", "ab"))
    assert(f:write("jump seedgame:replay\n"))
    assert(f:close())
    -- The control poll for the current round has already run before Ext.
    return tick()
end

local rendered_pause = {}
local initialized = 0
local function run()
    assert(initialized == 1 and M.ready and M.mode == "menu" and M.current_node == "seedgame:menu",
        "SeedGame GameInit did not initialize the menu")
    local audio = require("WagLib.audio")
    local bgm = assert(wag.audio.lookup("game.ogg"), "GameInit did not load the BGM")
    assert(wag.audio.duration(bgm) == 4410 / 44100, "GameInit did not decode the fixture's 4410 frames")
    assert(audio.music_handle == bgm and audio.music_name == "game.ogg" and audio.music_voice
        and audio.music_voice > 0 and wag.audio.is_active(audio.music_voice), "GameInit did not start the BGM voice")
    local font = require("Lumi.Basic.font")
    for _, name in ipairs({ S.UI_FONT, S.MENU_FONT, S.TITLE_FONT }) do
        assert(font.handle(name), "GameInit did not load " .. name)
    end
    for _, name in ipairs({ "bg", "map", "circle", "glow", "rect" }) do
        assert(type(M[name]) == "number" and M[name] > 0, "GameInit did not load shader " .. name)
    end
    local started = tick(confirm)
    expect_state("menu start", started.settled, "play", "normal", 1)
    assert(replay.recording and #replay.frames == 0 and started.settled.world.time == 0,
        "menu confirmation also advanced the game")

    local recorded = {}
    for number, keys in ipairs(controls) do
        if number == 2 then wag.engine.pause() end
        local round = tick(keys)
        local label = "record step " .. number
        expect_state(label, round.ext, "play", "normal", 1)
        assert(round.ext.rows == number - 1 and round.main.rows == number,
            label .. " must append its row in Main")
        same_world(label .. " after Ext", round.ext, recorded[number - 1] or started.settled)
        expect_state(label, round.settled, "play", number == 2 and "paused" or "normal", 1)
        assert(#replay.frames == number, label .. " did not append exactly one row")
        assert(round.dtg == 1 / 60 and math.abs(round.settled.world.time - number / 60) < 1e-12,
            label .. " used a different step duration")
        local want_x = -880 + position_steps[number] * 430 / 60
        assert(math.abs(round.settled.world.x - want_x) < 1e-9, label .. " moved out of order")
        recorded[number] = round.settled
        if number == 2 then
            -- An external user pause leaves the project in play. Resume also applies at frame end.
            for _, state_after in ipairs({ "paused", "normal" }) do
                if state_after == "normal" then wag.engine.resume() end
                local held = tick(live)
                assert(not held.main, "external pause dispatched Main")
                expect_state("external pause branch", assert(held.pause), "play", "paused", 1)
                expect_state("external pause settled", held.settled, "play", state_after, 1)
                assert(#replay.frames == number, string.format(
                    "external pause recorded %d rows, expected %d (world time %.9f)",
                    #replay.frames, number, held.settled.world.time))
                same_world("external pause", held.settled, recorded[number])
            end
        end
    end
    local last = #recorded
    pause_at("pause", 1, recorded[last])
    local saved = tick(down_confirm)
    expect_state("save request from pause menu", saved.settled, "pause", "normal", 1)
    same_world("save request while paused", saved.settled, recorded[last])
    assert(M.last_replay_saved and replay.recording,
        "pause menu must defer world teardown until Main")
    local f = assert(io.open(wag.install_root .. "/seedgame.rep", "rb"))
    local contents = assert(f:read("*a"))
    assert(f:close())
    assert(contents == "seedgame-rep 2\n5\n5\n0 1 0\n0 1 1\n1 0 0\n0 0 1\n0 0 0\n",
        "saved replay bytes differ from the five input rows")
    local returned = tick()
    expect_state("return to menu in Main", returned.settled, "menu", "normal", 1)
    assert(not replay.recording, "Main did not stop recording during deferred teardown")
    local in_memory_recording = replay.frames
    receipt("recorded and saved five steps")

    local loaded = tick(down_confirm)
    expect_state("menu load", loaded.settled, "replay", "normal", 1)
    assert(replay.playing and replay.frames ~= in_memory_recording and #replay.frames == last
        and loaded.settled.world.time == 0, "menu did not load a fresh replay before advancing")
    for number = 1, 3 do
        check_playback_step(tick(live), number, recorded)
    end
    pause_at("replay_pause", 4, recorded[3])
    local resumed = tick(confirm)
    expect_state("menu resume Ext", resumed.ext, "replay_pause", "paused", 4)
    expect_state("menu resume Pause", assert(resumed.pause), "replay", "paused", 4)
    expect_state("menu resume settled", resumed.settled, "replay", "normal", 4)
    same_world("menu resume", resumed.settled, recorded[3])
    finish_playback(recorded)
    receipt("menu playback and resume matched five steps")

    local waiting = queue_replay_jump()
    expect_state("before control start", waiting.settled, "menu", "normal", 1)
    local control_start = tick(live)
    expect_state("control start before Main", control_start.ext, "menu", "normal", 1)
    expect_state("control start in Main", control_start.main, "replay", "normal", 2)
    expect_state("control start settled", control_start.settled, "replay", "normal", 2)
    same_world("control start first step", control_start.settled, recorded[1])
    for number = 2, 3 do
        check_playback_step(tick(live), number, recorded)
    end
    receipt("control start advanced step one in its command round")
    pause_at("replay_pause", 4, recorded[3])
    expect_paused("before control resume", queue_replay_jump(), "replay_pause", 4, recorded[3])
    local control = tick(live)
    expect_state("control resume Ext", control.ext, "replay", "paused", 4)
    expect_state("control resume Pause", assert(control.pause), "replay", "paused", 4)
    expect_state("control resume settled", control.settled, "replay", "normal", 4)
    same_world("control resume", control.settled, recorded[3])
    finish_playback(recorded)
    assert(rendered_pause.pause and rendered_pause.replay_pause, "missing successful pause or replay_pause render")
    receipt("control playback and resume matched five steps")
end

local init, ext, paused, draw_pause = GameInit, ExtFrameFunc, PauseFrameFunc, PauseRenderFunc
local main = MainFrameFunc
function PauseRenderFunc(info)
    local mode = M.mode
    draw_pause(info)
    rendered_pause[mode] = true
end
local scenario = coroutine.create(run)
local previous
local done = false

function GameInit(info)
    init(info)
    initialized = initialized + 1
    input.set_source(source)
end

-- The runner disables automatic focus pause. Isolate the example's own focus handlers too.
function FocusLoseFunc() end
function FocusGainFunc() end

function ExtFrameFunc(info)
    if done then return end
    -- The next Ext entry observes the preceding round after collision and state application.
    if previous then previous.settled = observe() end
    local ok, result = coroutine.resume(scenario, previous)
    if not ok or coroutine.status(scenario) == "dead" then
        done = true
        receipt(ok and "PASS" or "FAIL " .. tostring(result))
        wag.engine.exit()
        return
    end
    actions = result
    previous = { dtg = info.dtg }
    ext(info)
    previous.ext = observe()
end

function PauseFrameFunc(info)
    if done then return end
    paused(info)
    previous.pause = observe()
end

function MainFrameFunc(info)
    main(info)
    if not done then previous.main = observe() end
end
