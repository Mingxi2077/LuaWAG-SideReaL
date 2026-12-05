local a = wag.audio
local project = require("WagLib.resolve").luminosa_dir() .. "/Project/"
local mode = assert(os.getenv("AUDIO_IMPORT_CASE"))
local source = project .. "source.wav"
local name = "artist-track"
local handle, voice, duration
local heard, stopped, quiet = 0, false, 0

local function rejected(fn, ...)
    local ok, reason = pcall(fn, ...)
    assert(not ok and type(reason) == "string", "expected rejection")
    return reason
end

local function report(key, value)
    local f = assert(io.open("events.tsv", "ab"))
    assert(f:write(key, "\t", tostring(value), "\n"))
    assert(f:close())
end

function GameInit()
    wag.time.set_target_fps(60)
    assert(type(a.import_wav) == "function", "player lacks wag.audio.import_wav")
    if mode == "mono" or mode == "loop" then
        local err = rejected(a.load, name, source)
        assert(err:find("channels=1 rate=48000", 1, true), err)
        assert(a.lookup(name) == nil)
    end
    if mode == "canonical" then
        local ogg = a.load("ogg-control", project .. "game.ogg")
        assert(a.duration(ogg) > 0)
        rejected(a.import_wav, "ogg-control", project .. "game.ogg")
        assert(a.lookup("ogg-control") == ogg)
        a.unload("ogg-control")
    end
    handle = (mode == "strict" and a.load or a.import_wav)(name, source)
    assert(type(handle) == "number" and a.lookup(name) == handle)
    duration = assert(a.duration(handle))
    assert(math.abs(duration - 2) <= 1/44100, "unexpected duration " .. duration)
    for _, file in ipairs({"broken.wav", "unsupported.wav"}) do
        local err = rejected(a.import_wav, name, project .. file)
        assert(err:find(file, 1, true), err)
        assert(a.lookup(name) == handle and a.duration(handle) == duration)
    end
    local options = {music=true, pan=0, volume=1}
    if mode == "loop" then
        rejected(a.play, handle, {loop=true, loop_end=96000})
        options.start_frame = 33075
        options.loop_start = 22050
        options.loop_end = 44100
        options.loop = true
    end
    voice = a.play(a.lookup(name), options)
    assert(type(voice) == "number" and voice > 0 and a.is_active(voice))
    report("duration", duration)
end

function ExtFrameFunc()
    if not voice then return end
    local current, resource = a.current_music()
    if current == voice then
        assert(resource == handle)
        heard = heard + 1
        if heard == 1 then
            rejected(a.import_wav, name, project .. "broken.wav")
            assert(a.lookup(name) == handle and a.is_active(voice))
        end
        if mode == "loop" and heard >= 100 and not stopped then
            a.stop(voice)
            stopped = true
        end
    end
    if not a.is_active(voice) then
        assert(heard > 0 and (mode ~= "loop" or stopped), "voice ended unexpectedly")
        quiet = quiet + 1
        if quiet == 35 then
            local new = a.import_wav(name, source)
            assert(new ~= handle and a.lookup(name) == new and a.duration(handle) == nil)
            assert(a.duration(new) == duration)
            a.unload(name)
            assert(a.lookup(name) == nil and a.duration(new) == nil)
            report("done", mode)
            wag.engine.exit()
        end
    end
end
