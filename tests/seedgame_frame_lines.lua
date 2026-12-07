local engine_state = "normal"
package.path = "./?.lua;./?/init.lua;./runtime/Luminosa/?.lua;" ..
    "./runtime/Luminosa/?/init.lua;" .. package.path
local pressed, controls, menu_action = {}, {}, nil
local calls = { start = 0, clear = 0, update = 0, replay_next = 0, resume = 0 }
local M = {
    ready = true, mode = "play", current_node = "seedgame:play",
    player = {}, bosses = {}, bullets = {},
}

local input = {
    down = function(name) return pressed[name] == true end,
    press = function(name) return pressed[name] == "press" end,
    bind = function() end,
}
package.preload["WagLib.input"] = function() return input end
package.preload["WagLib.audio"] = function() return {} end
package.preload["WagLib.resolve"] = function() return {
    install_root = function() return "." end,
    luminosa_dir = function() return "./Luminosa" end,
} end
package.preload["Lumi.Basic.font"] = function() return {} end
package.preload["Lumi.Basic.shader"] = function() return {} end
package.preload["Projects.SeedGame.state"] = function()
    return { M = M, UI_FONT = "ui", MENU_FONT = "menu", TITLE_FONT = "title" }
end
package.preload["Projects.SeedGame.game"] = function() return {
    start = function() calls.start = calls.start + 1 end,
    clear = function() calls.clear = calls.clear + 1 end,
    update = function() calls.update = calls.update + 1 end,
    draw = function() end,
    save_replay = function() return true end,
} end
local menu = {
    ["goto"] = function(id) M.current_node = id end,
    update_main = function()
        local action = menu_action
        menu_action = nil
        return action
    end,
    update_pause = function() return nil end,
    update_replay_pause = function() return nil end,
    draw_main = function() end,
    draw_pause = function() end,
    draw_replay_pause = function() end,
}
package.preload["Projects.SeedGame.menu"] = function() return menu end
package.preload["Projects.SeedGame.replay"] = function() return {
    load = function() return true end,
    begin_playback = function() return true end,
    next_controls = function()
        calls.replay_next = calls.replay_next + 1
        return {}
    end,
    stop = function() end,
} end

local function fail(message)
    error("SeedGame frame-line contract: " .. message, 2)
end
local function check(condition, message)
    if not condition then fail(message) end
end
local function reset(mode, state)
    M.mode, M.ready = mode, true
    M.current_node = "seedgame:" .. mode
    engine_state = state or "normal"
    menu_action = nil
    for key in pairs(pressed) do pressed[key] = nil end
    for key in pairs(controls) do controls[key] = nil end
    for key in pairs(calls) do calls[key] = 0 end
end

wag = {
    engine = {
        get_state = function() return engine_state end,
        pause = function() end,
        resume = function() calls.resume = calls.resume + 1 end,
        exit = function() end,
    },
    draw = { capture_snapshot = function() end },
    time = { set_target_fps = function() end },
    control = {
        take = function()
            local id = table.remove(controls, 1)
            if id then return "jump", id end
        end,
        publish = function() end,
    },
    log = { info = function() end, warn = function() end },
}

require("Projects.SeedGame.main")
local info = { dtg = 1 / 60, frame = 1 }

reset("play")
ExtFrameFunc(info)
check(calls.update == 0, "ExtFrameFunc advanced the playing world")
check(type(MainFrameFunc) == "function", "world simulation has no MainFrameFunc")
MainFrameFunc(info)
check(calls.update == 1, "MainFrameFunc did not advance the playing world")

reset("play", "paused")
ExtFrameFunc(info)
check(calls.update == 0, "ExtFrameFunc advanced the world during system pause")

reset("replay")
ExtFrameFunc(info)
check(calls.replay_next == 0 and calls.update == 0,
    "ExtFrameFunc consumed a replay step")
MainFrameFunc(info)
check(calls.replay_next == 1 and calls.update == 1,
    "MainFrameFunc did not consume the replay step")

reset("menu")
menu_action = "start"
ExtFrameFunc(info)
check(calls.start == 0, "ExtFrameFunc started a world from the menu")
MainFrameFunc(info)
check(calls.start == 1 and calls.update == 0,
    "MainFrameFunc did not start the menu selection without an extra step")

reset("menu")
controls[1] = "seedgame:play"
ExtFrameFunc(info)
check(calls.start == 0, "ExtFrameFunc applied a control-channel world transition")
MainFrameFunc(info)
check(calls.start == 1, "MainFrameFunc did not apply the queued start transition")

reset("menu", "paused")
menu_action = "start"
local resumes_before_menu_start = calls.resume
PauseFrameFunc(info)
check(calls.start == 0, "PauseFrameFunc created the world from a paused menu")
check(calls.resume == resumes_before_menu_start + 1,
    "starting from the paused menu did not request Main")
engine_state = "normal"
MainFrameFunc(info)
check(calls.start == 1, "MainFrameFunc did not apply the paused-menu start")

reset("pause", "paused")
controls[1] = "seedgame:menu"
ExtFrameFunc(info)
check(calls.clear == 0, "ExtFrameFunc cleared the world during pause")
PauseFrameFunc(info)
check(calls.clear == 0, "PauseFrameFunc cleared the world")
engine_state = "normal"
MainFrameFunc(info)
check(calls.clear == 1, "MainFrameFunc did not apply the queued menu transition")

reset("play")
FocusLoseFunc(info)
MainFrameFunc(info)
check(calls.update == 0, "focus-pause transition advanced an extra world step")

print("PASS SeedGame frame-line ownership and deferred transitions")
