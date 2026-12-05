"""Run the public Lua instance-batch contract against a private Windows or Linux Release player.

Configure the player with -DWAG_NO_EXTERNAL_DEPS=OFF. On a headless Linux host:
    SDL_AUDIO_DRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a python3 tests/run_instance_batch.py --build-dir build/linux-release
Add --lua-jit to exercise the JIT player.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
PROBE = TESTS / "instance_batch_probe"
WINDOWS = sys.platform == "win32"
PLAYER_NAME = "LuaWAG.exe" if WINDOWS else "LuaWAG"
CONTROL = ["control-empty", "control-image", "control-alpha"]
CONTRACT = ["api-logic", "empty", "zero-positions", "anchor", "freeze", "next-frame",
            "atomic", "dense-keys", "counted-prefix", "packed-positions", "alpha-order", "texture-run-boundary",
            "texture-run-material", "within-range",
            "container-order", "light-mask", "light-fill-next", "empty-mask-occluder",
            "present-blend-off", "present-blend-light", "layer-z", "resources", "glyph-versions",
            "glyph-subrect-versions", "large-viewport", "coroutine-error"]


def write_png(path, pixels):
    """Write a 2x2 RGBA texture, top row first, with no color conversion metadata."""
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    rgba = bytes(channel for pixel in pixels for channel in pixel)
    raw = b"\x00" + rgba[:8] + b"\x00" + rgba[8:]
    header = struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def build_probe(release, build, project):
    cache_text = (release / "CMakeCache.txt").read_text(encoding="utf-8-sig")
    cache = dict(re.findall(r"^(\w+):[^=\n]+=(.*)$", cache_text, re.MULTILINE))
    cmake = cache["CMAKE_COMMAND"]
    compiler = Path(cache["CMAKE_CXX_COMPILER"])
    env = os.environ.copy()
    env["PATH"] = str(compiler.parent) + os.pathsep + env["PATH"]
    configure = [cmake, "-S", str(PROBE), "-B", str(build), "-G", cache["CMAKE_GENERATOR"],
                 "-DCMAKE_BUILD_TYPE=Release", f"-DPROBE_OUTPUT_DIR={project}"]
    for key in ("CMAKE_CXX_COMPILER", "CMAKE_MAKE_PROGRAM", "SDL3_DIR",
                "WAG_LUAJIT_INCLUDE_DIR", "WAG_LUAJIT_LIBRARY"):
        if not cache.get(key) or cache[key].endswith("-NOTFOUND"):
            raise RuntimeError(f"{release}/CMakeCache.txt lacks {key}; use a configured Release with SDL3 and LuaJIT")
        configure.append(f"-D{key}={cache[key]}")
    subprocess.run(configure, env=env, check=True)
    subprocess.run([cmake, "--build", str(build), "--config", "Release"], env=env, check=True)


def stage(work, package, release):
    player = work / PLAYER_NAME
    shutil.copy2(package / player.name, player)
    if WINDOWS:
        for dll in package.glob("*.dll"):
            shutil.copy2(dll, work / dll.name)
    for layer in ["WagLib", "Lumi"]:
        shutil.copytree(package / "Luminosa" / layer, work / "Luminosa" / layer)
    project = work / "Luminosa" / "Project"
    project.mkdir()
    shutil.copy2(TESTS / "instance_batch.lua", project / "main.lua")
    shutil.copy2(ROOT / "Projects/SeedGame/江西拙楷2.0.ttf", project / "fixture.ttf")
    build_probe(release, work / "probe-build", project)
    for shader in ("light.vs", "light.fs"):
        shutil.copy2(PROBE / shader, project / shader)
    colors = {"black": (0, 0, 0, 255), "white": (255, 255, 255, 255),
              "red": (255, 0, 0, 255), "green": (0, 255, 0, 255), "blue": (0, 0, 255, 255),
              "half_red": (255, 0, 0, 128), "half_green": (0, 255, 0, 128)}
    for name, pixel in colors.items():
        write_png(project / (name + ".png"), [pixel] * 4)
    write_png(project / "stripes.png", [colors["half_red"], colors["half_green"]] * 2)
    write_png(project / "corners.png", [colors[k] for k in ("red", "green", "blue", "white")])
    return player


def run(player, control_only, lua_jit):
    env = {k: v for k, v in os.environ.items() if not k.startswith("WAG_")}
    env.update(WAG_INSTANCE_CONTROL="1" if control_only else "0", WAG_SHOW_DIALOG="0")
    try:
        args = [str(player), "--non-interactive", "--no-focus-pause", "--diagnostics"]
        if lua_jit:
            args.append("--lua-jit")
        proc = subprocess.run(args,
                              cwd=player.parent, env=env, capture_output=True, timeout=30,
                              creationflags=subprocess.CREATE_NO_WINDOW if WINDOWS else 0)
        status = proc.returncode
        stderr = proc.stderr.decode("utf-8", errors="replace")
    except subprocess.TimeoutExpired as exc:
        status = "timeout after 30s"
        stderr = (exc.stderr or b"").decode("utf-8", errors="replace")
    log = player.parent / "engine.log"
    lines = log.read_text(encoding="utf-8-sig", errors="replace").splitlines() if log.is_file() else []
    mode = "JIT" if lua_jit else "解释执行"
    if (lua_jit or not control_only) and not any(line.endswith("执行模式为" + mode) for line in lines):
        raise RuntimeError(f"Player did not report the requested Lua execution mode: {mode}")
    receipts = []
    perf = player.parent / "debug/perf_log.jsonl"
    calls = {}
    if perf.is_file():
        for row in perf.read_text(encoding="utf-8").splitlines():
            sample = json.loads(row)
            calls[sample["frame"]] = sample["draw_calls"]
    for line in lines:
        match = re.match(r"^\[L1\]\[[^]]+\]\[script\] instance-batch (.+)$", line)
        if match:
            message = match[1]
            frame = re.search(r" \| frame=(\d+)", message)
            if frame:
                number = int(frame[1])
                if number not in calls:
                    raise RuntimeError(f"Missing engine draw_calls for {message}")
                message += f" draw_calls={calls[number]}"
            print(message, flush=True)
            receipts.append(message.split(" | ", 1)[0])
    expected = ["PASS " + name for name in CONTROL + ([] if control_only else CONTRACT)] + ["DONE"]
    if status != 0 or receipts != expected or any(re.match(r"^\[L[34]\]", line) for line in lines):
        diagnostics = [line for line in lines if re.match(r"^\[L[234]\]", line)]
        evidence = "\n".join(diagnostics + lines[-12:])
        raise RuntimeError(f"Player exit={status}; received {len(receipts)}/{len(expected)} receipts."
                           f"\n{evidence}\n{stderr}".rstrip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/release",
                        help="configured Release build with CMakeCache.txt and the probe toolchain")
    parser.add_argument("--package", type=Path, help=f"release directory containing {PLAYER_NAME}")
    parser.add_argument("--control-only", action="store_true", help="run just the existing draw_image controls")
    parser.add_argument("--lua-jit", action="store_true", help="run the same player contracts with the JIT enabled")
    parser.add_argument("--prepare-only", action="store_true", help="stage all inputs without launching a player")
    args = parser.parse_args()
    package = args.package
    if package is None:
        matches = list((args.build_dir / "bin").glob(f"*/{PLAYER_NAME}"))
        if len(matches) != 1:
            parser.error(f"found {len(matches)} release players; select the directory with --package")
        package = matches[0].parent
    print(f"Player package: {package.resolve()}", flush=True)
    with tempfile.TemporaryDirectory(prefix="luawag-instance-") as folder:
        player = stage(Path(folder), package, args.build_dir)
        if args.prepare_only:
            print("Built the test probe and staged the player, fixture, textures and light shaders. Player was not started.")
        else:
            run(player, args.control_only, args.lua_jit)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
