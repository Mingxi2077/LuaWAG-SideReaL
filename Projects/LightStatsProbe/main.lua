-- =============================================================================
--  Project/light_stats_probe/main.lua
--
--  光照统计探针：持续提交 4 盏点光 + 1 个遮挡者 + 1 次 commit。
--  目的：让 perf_log.jsonl 稳定产出 light_lights / light_occluders /
--        light_commits / light_fill_ratio，供蓝图控制台光照页验证。
-- =============================================================================

local resolve = require("WagLib.resolve")
local shader = require("Lumi.Basic.shader")

local PREFIX = (...):match("^(.*)%.[^.]+$")
local ASSET_DIR = resolve.luminosa_dir() .. "/" .. PREFIX:gsub("%.", "/")

local M = {
    t = 0.0,
    occluder = 0,
    bg = nil,
}

function GameInit()
    M.bg = shader.load("probe_bg", ASSET_DIR .. "/shaders/bg.glsl")
    wag.light.load_shader(ASSET_DIR .. "/shaders")
    wag.light.exposure(1.0)
    wag.light.occluders.new("probe")
    M.occluder = wag.light.occluders.spawn("probe", {
        x = -120.0,
        y = 0.0,
        w = 80.0,
        h = 260.0,
        rot = 15.0,
        depth = 128,
        transmission = 0,
    })
end

function MainFrameFunc(info)
    local dt = (type(info) == "table") and tonumber(info.dtg) or (1.0 / 60.0)
    M.t = M.t + dt
end

function MainRenderFunc()
    if M.bg ~= nil then
        local fw, fh = wag.space.get_frame_size()
        shader.draw_fullscreen(M.bg, fw, fh, { M.t, 0.0, 0.0, 0.0 },
            shader.layer.background, 0.0)
    end

    wag.light.band { id = "probe", from = -1000000, to = 1000000 }

    for i = 1, 4 do
        local a = M.t * 0.7 + (i - 1) * 1.5707963
        wag.light.add {
            kind = "point",
            x = math.cos(a) * 320.0,
            y = math.sin(a) * 180.0,
            radius = 220.0,
            color = 0xFF80C0FF,
            intensity = 1.2,
            layer = 0,
            reach = "below",
            depth = 0,
        }
    end

    wag.light.commit("probe")
end

function PauseRenderFunc()
    MainRenderFunc()
end
