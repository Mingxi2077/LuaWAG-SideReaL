"""Run the author-facing contracts against a Windows Release player."""
import argparse
from array import array
import math
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import wave

import run_instance_batch as fixtures


def tone(path, rate, channels, loop=False):
    pitches = (220, 220, 660, 880, 330, 330, 330, 330) if loop else (440,) * 8
    pcm = array("h")
    for i in range(2 * rate):
        pitch = pitches[4*i//rate]
        value = round(6000 * math.sin(2 * math.pi * pitch * i / rate))
        pcm.extend([value] * channels)
    with wave.open(str(path), "wb") as out:
        out.setparams((channels, 2, rate, 0, "NONE", ""))
        out.writeframes(pcm.tobytes())


def run_player(player, cwd, env, jit=False, arguments=()):
    cmd = [player, "--no-focus-pause", "--non-interactive"]
    if jit:
        cmd.append("--lua-jit")
    cmd.extend(arguments)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    with (cwd / "launch.log").open("wb") as output:
        subprocess.run(cmd, cwd=cwd, env=env, startupinfo=si, creationflags=subprocess.CREATE_NO_WINDOW,
                       stdout=output, stderr=subprocess.STDOUT, timeout=45, check=True)


def check_stereo(path, mode):
    samples = array("h")
    samples.frombytes(path.read_bytes())
    left, right = samples[::2], samples[1::2]
    if len(left) != len(right) or len(left) < 44100 or any(samples[-22050:]):
        raise ValueError(f"{mode}: incomplete stereo output or missing silent tail")
    if max(abs(a-b) for a,b in zip(left, right)) > 1 or max(map(abs, left)) < 40:
        raise ValueError(f"{mode}: invalid channel amplitudes")
    first = next(i for i,x in enumerate(left) if abs(x)>4)
    last = len(left)-next(i for i,x in enumerate(reversed(left)) if abs(x)>4)
    active = left[first:last]
    if mode != "loop" and abs(len(active)-88200)>32:
        raise ValueError(f"{mode}: audible duration {len(active)/44100:.3f} seconds")
    pitches = [440]*4 if mode != "loop" else [880,660,880,660]
    for i,want in enumerate(pitches):
        block = active[11025*i+1200:11025*(i+1)-1200]
        edges = [j for j in range(1,len(block)) if block[j-1] <= 0 < block[j]]
        if len(edges)<8 or abs(44100*(len(edges)-1)/(edges[-1]-edges[0])-want)>2:
            raise ValueError(f"{mode}: pitch mismatch at segment {i}")
    return active


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, default=fixtures.ROOT / "build/release")
    args = p.parse_args()
    build = args.build_dir.resolve()
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    lua_include = next(
        line.split("=", 1)[1]
        for line in cache.splitlines()
        if line.startswith("WAG_LUAJIT_INCLUDE_DIR:PATH=")
    )
    luajit = Path(lua_include).parent / "bin" / "luajit.exe"
    subprocess.run(
        [str(luajit), str(fixtures.ROOT / "tests/seedgame_frame_lines.lua")],
        cwd=fixtures.ROOT,
        check=True,
    )
    version = next(
        line.split("=", 1)[1]
        for line in cache.splitlines()
        if line.startswith("CMAKE_PROJECT_VERSION:STATIC=")
    )
    exe = build / "bin" / f"LuaWAG-Luminosa-ver{version}" / "LuaWAG.exe"
    if not exe.is_file():
        raise FileNotFoundError(exe)
    with tempfile.TemporaryDirectory(dir=build, prefix="author-") as tmp:
        work = Path(tmp)
        package = work / "作者游戏包"
        # The MinGW linker uses its own filename encoding. Build the test DLL before relocation.
        stage = work / "package"
        stage.mkdir()
        fixtures.stage(stage, exe.parent, build)
        stage.rename(package)
        player = package / exe.name
        proj = package / "Luminosa/Project"
        env = dict(os.environ, TEMP=str(work), TMP=str(work), APPDATA=str(work), LOCALAPPDATA=str(work))
        shutil.copy2(fixtures.TESTS / "container_positions.lua", proj / "main.lua")
        for jit in (False, True):
            cwd = work / ("JIT" if jit else "解释器")
            cwd.mkdir()
            run_player(player,cwd,env,jit)
            if (cwd/"contract.ok").read_bytes() != b"two frames: collision IDs and draw pixels OK\n":
                raise ValueError("missing same-step collision and draw receipt")
            print(f"Container positions passed (JIT={jit}).",flush=True)
        shutil.copy2(fixtures.TESTS / "number_representation.lua", proj / "main.lua")
        for jit in (False, True):
            cwd = work / ("numbers-jit" if jit else "numbers-interp")
            cwd.mkdir()
            run_player(player, cwd, env, jit)
            if (cwd / "numbers.ok").read_bytes() != b"negative zero and saved number OK\n":
                raise ValueError("numeric representation receipt missing")
            print(f"Numeric representation passed (JIT={jit}).", flush=True)

        shutil.copy2(fixtures.TESTS / "audio_import.lua", proj / "main.lua")
        shutil.copy2(fixtures.ROOT/"Projects/SeedGame/audio/game.ogg",proj/"game.ogg")
        (proj/"broken.wav").write_bytes(b"not a WAVE")
        tone(proj/"unsupported.wav",32000,1)
        control = None
        for mode in ("mono","canonical","strict","loop"):
            mono = mode in ("mono","loop")
            tone(proj/"source.wav", 48000 if mono else 44100, 1 if mono else 2, mode=="loop")
            cwd = work/mode
            cwd.mkdir()
            raw = cwd/"device.raw"
            run_player(player,cwd,dict(env,AUDIO_IMPORT_CASE=mode,SDL_AUDIO_DRIVER="disk",
                       SDL_AUDIO_DISK_OUTPUT_FILE=str(raw),SDL_AUDIO_FORMAT="S16LE",
                       SDL_AUDIO_FREQUENCY="44100",SDL_AUDIO_CHANNELS="2",SDL_AUDIO_DISK_TIMESCALE="1"))
            lines = (cwd/"events.tsv").read_text().splitlines()
            if len(lines)!=2 or lines[-1]!="done\t"+mode or abs(float(lines[0].split("\t")[1])-2)>1/44100:
                raise ValueError(f"{mode}: missing duration or completion receipt")
            active=check_stereo(raw,mode)
            if mode=="canonical":
                control=active
            if mode=="strict" and active!=control:
                raise ValueError("canonical import changed the original playback")
            print(f"WAV {mode} passed.",flush=True)

        example = fixtures.ROOT / "Projects/SeedGame"
        for module in example.glob("*.lua"):
            shutil.copy2(module, proj / module.name)
        shutil.copy2(fixtures.TESTS / "seedgame_replay.lua", proj / "zz_seedgame_replay.lua")
        shutil.copytree(example / "shaders", proj / "shaders", dirs_exist_ok=True)
        audio = proj / "audio"
        audio.mkdir(exist_ok=True)
        shutil.copy2(fixtures.TESTS / "seedgame-tone.ogg", audio / "game.ogg")
        for name in ("se_cancel00.wav", "se_ch02.wav", "se_bonus.wav"):
            with wave.open(str(audio / name), "wb") as sound:
                sound.setparams((2, 2, 44100, 0, "NONE", ""))
                sound.writeframes(b"\x00\x04" * 2048)
        fonts = Path(os.environ["WINDIR"]) / "Fonts"
        font = fonts / "simhei.ttf"
        if not font.is_file():
            font = fonts / "segoeui.ttf"
        shutil.copy2(font, proj / "江西拙楷2.0.ttf")
        (package / "debug").mkdir(exist_ok=True)
        cwd = work / "seedgame-replay"
        cwd.mkdir()
        run_player(player, cwd, env, arguments=(f"--control={package / 'debug'}",))
        log = package / "engine.log"
        lines = log.read_text(encoding="utf-8-sig").splitlines() if log.is_file() else []
        receipts = [
            line.split("][script] ", 1)[1]
            for line in lines if "][script] seedgame-replay " in line
        ]
        expected = [
            "seedgame-replay recorded and saved five steps",
            "seedgame-replay menu playback and resume matched five steps",
            "seedgame-replay control start advanced step one in its command round",
            "seedgame-replay control playback and resume matched five steps",
            "seedgame-replay PASS",
        ]
        errors = [line for line in lines if line.startswith(("[L2]", "[L3]", "[L4]"))]
        if receipts != expected or errors:
            raise ValueError(
                f"SeedGame replay receipts mismatch: {receipts!r}; errors={errors!r}"
            )
        print("SeedGame replay, pause isolation, and control transitions passed.", flush=True)


if __name__=="__main__":
    main()
