"""Compare 4K/32K moving sprites on Windows. 'check' uses Lua and saved data.
'run' needs an exclusive desktop. It keeps per-process CSVs under build/instance-batch.
The default Godot is the original release MultiMesh. To compare the archived textured
MultiMesh, pass its GodotDuel.exe via --godot. Both SideReaL paths use the same EXE.
Use --suite prefix to compare strict and explicit-count batches against the same Godot.
The packed suite builds an optional uint32 producer. Its frame times include recomputing
all sprite positions, packing a little-endian binary32 XY string and submitting it.
"""
import argparse
import csv
from datetime import datetime
import json
import math
import os
from pathlib import Path
import shutil
from statistics import median
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from workload import inspect_trace

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build"
ARCHIVE = ROOT.parent / "Sunder-stage1-publish/build"
DUEL = ARCHIVE / "duel-1130/extra/p/engine-duel-20261127-231347"
GODOT = DUEL / "Godot/player/GodotDuel.exe"
SIDEREAL = BUILD / "release/bin/LuaWAG-Luminosa-ver0.2.1/LuaWAG.exe"
ASSETS = DUEL / "Sunder/player/Luminosa/Project"
OBSERVER = DUEL / "harness.py"
TRACE_TOOL = ARCHIVE / "container-instance-trial/checks/run/trace-tools/apitrace-14.0-win64/bin/apitrace.exe"
LUA = ROOT.parent / "LuaWAG-main/build/stage1-frame-trace/tools/ucrt64/bin/luajit.exe"
COUNTS = (4096, 32768)
SUITES = {"image": ("image", "batch", "godot"), "prefix": ("batch-strict", "batch-count", "godot"),
          "packed": ("batch-count", "batch-f32", "godot")}
ORDERS = ((0, 1, 2), (2, 1, 0), (1, 2, 0), (0, 2, 1), (2, 0, 1), (1, 0, 2))
GODOT_ARGS = ["--rendering-method", "gl_compatibility", "--rendering-driver", "opengl3",
              "--audio-driver", "Dummy"]


def read_json(path):
    return json.loads(path.read_bytes())


def write_csv(path, records):
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, records[0])
        w.writeheader()
        w.writerows(records)


def environment(path):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("DUEL_", "SIDEREAL_", "WAG_", "SDL_"))}
    env.update(TMP=str(path), TEMP=str(path), APPDATA=str(path), LOCALAPPDATA=str(path),
               PYTHONDONTWRITEBYTECODE="1", SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0",
               SDL_WINDOW_ACTIVATE_WHEN_RAISED="0")
    return env


def metrics(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        if reader.fieldnames != ["ms"]:
            raise ValueError(f"unexpected CSV header in {path}")
        values = sorted(float(row["ms"]) for row in reader)
    if len(values) != 600 or not all(math.isfinite(t) and t > 0 for t in values):
        raise ValueError(f"expected 600 positive finite intervals in {path}")
    return dict(p50_ms=median(values), p95_ms=values[569], p99_ms=values[593])


def inputs(engine, godot):
    for path in (engine, godot, godot.with_suffix(".pck"), OBSERVER, TRACE_TOOL,
                 ASSETS / "duel_clock.dll", ASSETS / "black.bmp", ASSETS / "white.bmp",
                 engine.parent / "Luminosa/WagLib/init.lua"):
        if not path.is_file():
            raise FileNotFoundError(path)


def packed_producer(engine, project):
    # Reuse the CPU fixture's Lua ABI and Release toolchain to build the optional producer.
    previous = sys.path.copy()
    sys.path.insert(0, str(ROOT / "bench/cpu"))
    try:
        from compare_players import build_u32_module
        build_u32_module(engine.parent, project.resolve())
    finally:
        sys.path[:] = previous
    shutil.copy2(HERE / "packed_positions.lua", project)


def check(engine, godot, suite):
    inputs(engine, godot)
    history = ARCHIVE / "duel-1130/extra/results/slot01/frames"
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        out = Path(tmp)
        luminosa = ASSETS.parent
        if suite == "packed":
            luminosa = out / "Luminosa"
            project = luminosa / "Project"
            project.mkdir(parents=True)
            shutil.copy2(ASSETS / "duel_clock.dll", project)
            packed_producer(engine, project)
        for n, label in zip(COUNTS, ("4k", "32k")):
            archive_dir = history / "intervals" / f"r1-{label}-Godot"
            times = metrics(archive_dir / "frames.csv")
            ref = read_json(archive_dir / "run.json")
            if times["p50_ms"] != ref["timing"]["median_ms"] or times["p95_ms"] != ref["timing"]["p95_ms"]:
                raise ValueError(f"historical percentiles disagree for {archive_dir}")
            for route in SUITES[suite][:2]:
                env = environment(out)
                env.update(DUEL_OUT=str(out), DUEL_N=str(n), SIDEREAL_ROUTE=route, SIDEREAL_TRACE="1")
                subprocess.run([LUA, HERE / "check.lua", HERE / "main.lua", luminosa],
                               env=env, cwd=out, check=True)
                check_route(out, route, n)
            print(f"offline {n}: both Lua submission paths, all IDs, all three phases; archived CSV OK")
        historical_gl = ARCHIVE / "dense-gap-study/godot/results/slot01/gl/original/scene.trace"
        swaps = inspect_trace(TRACE_TOOL, historical_gl, out, "godot", 32768, frozen=True)
        print(f"archived frozen Godot GL trace: {swaps} swaps x 32768 IDs OK")
        env = dict(environment(out), DUEL_OUT=str(out), DUEL_N="4096", SIDEREAL_ROUTE=SUITES[suite][1],
                   DUEL_QPC_HZ="10000000", DUEL_START_GATE=str(out / "focus-ready"))
        (out / "focus-ready").touch()
        subprocess.run([LUA, HERE / "check.lua", HERE / "main.lua", luminosa, "timing"], env=env, cwd=out, check=True)
        metrics(out / "frames.csv")
        bounds = read_json(out / "measurement-window.json")
        with (out / "frames.csv").open() as f:
            elapsed = sum(float(r["ms"]) for r in csv.DictReader(f))
        if not (out / "focus-gate.ack").exists() or abs(elapsed - (bounds["qpc_end"] - bounds["qpc_start"]) / 10000) > .001:
            raise ValueError("the 600 saved hook intervals disagree with their QPC endpoints")
        print("headless frame hooks: 240 warm intervals, 600 samples, matching QPC endpoints")
    print(f"Godot: {godot}\nSideReaL: {engine}\nnew API name in player: "
          f"{b'new_instance_batch' in engine.read_bytes()} (static check)")


def stage(run, engine, godot, routes, *, lua_jit=False):
    # Freeze one copy of the shared Release for every image and batch process.
    player = run / "player"
    player.mkdir()
    for path in (engine, *engine.parent.glob("*.dll")):
        shutil.copy2(path, player / path.name)
    lume = player / "Luminosa"
    shutil.copytree(engine.parent / "Luminosa", lume, ignore=shutil.ignore_patterns("Project"))
    project = lume / "Project"
    project.mkdir()
    for path in (HERE / "main.lua", ASSETS / "duel_clock.dll", ASSETS / "black.bmp", ASSETS / "white.bmp"):
        shutil.copy2(path, project / path.name)
    if "batch-f32" in routes:
        packed_producer(engine, project)
    exe = player / engine.name
    specs = {}
    for route in routes:
        folder = run / route
        folder.mkdir()
        if route == "godot":
            # Same console-less launcher convention as the November release benchmark.
            (folder / "launch.cmd").write_text(
                '@echo off\n"%SIDEREAL_GODOT%" ' + " ".join(GODOT_ARGS)
                + ' --log-file "%DUEL_OUT%\\godot.log"\nexit /b %ERRORLEVEL%\n', encoding="ascii")
            spec = dict(exe=os.environ["ComSpec"], args=["/d", "/c", "launch.cmd"], expected_player=str(godot))
        else:
            spec = dict(exe=str(exe), args=["--no-focus-pause", "--non-interactive"], expected_player=str(exe))
            if lua_jit:
                spec["args"].append("--lua-jit")
        spec["cwd"] = str(folder)
        (folder / "launch.json").write_text(json.dumps(spec, indent=2), encoding="utf-8")
        specs[route] = spec
    return specs


def check_route(dest, route, n):
    if route in ("batch-strict", "batch-count", "batch-f32"):
        with (dest / "route.csv").open(newline="") as f:
            if list(csv.DictReader(f)) != [dict(route=route, count=str(n))]:
                raise ValueError(f"{dest}: route or active count mismatch")


def observe(run, dest, mode, route, n, spec, env):
    subprocess.run([sys.executable, "-B", OBSERVER, mode, run / route, str(n), dest,
                    "--focus-policy", "visible", "--verify-delay", "2", "--sample-ms", "16"],
                   env=dict(env, SIDEREAL_ROUTE=route), cwd=run, check=False)
    return read_observation(dest, mode, route, n, spec)


def read_observation(dest, mode, route, n, spec):
    r = read_json(dest / f"{mode}.json")
    if not r["ok"]:
        raise ValueError(f"{dest}: {r.get('error')}")
    if r["n"] != n or Path(r["player"]["image"]) != Path(spec["expected_player"]) or r["player"]["physical_size"] != [640, 360]:
        raise ValueError(f"{dest}: wrong player, count or physical size")
    check_route(dest, route, n)
    if route == "godot":
        runtime = (dest / "godot.log").read_text(encoding="utf-8-sig", errors="replace")
        flag = str(mode == "verify").lower()
        if (f"N={n} verify={flag} release=true method=gl_compatibility driver=opengl3" not in runtime
                or "vsync=0 fps_limit=0" not in runtime):
            raise ValueError(f"{dest}: unexpected Godot runtime settings")
    if mode == "verify":
        if [(c["bad_pixels"], c["focus_observed"]) for c in r["captures"]] != [(0, "background")] * 2:
            raise ValueError(f"{dest}: expected two unobscured background captures matching the reference")
        return
    if r["focus_stratum"] != "background" or r["actual_player_exit_code"] != 0:
        raise ValueError(f"{dest}: unqualified timing, focus={r['focus_stratum']}")
    return metrics(dest / "frames.csv")


def capture_workload(run, route, n, spec, env):
    out = run / f"gl-{n}-{route}"
    out.mkdir()
    trace = out / "scene.trace"
    args = [*GODOT_ARGS, "--log-file", out / "godot.log", "--quit-after", "16"] if route == "godot" else spec["args"]
    with (out / "trace.log").open("wb") as log:
        subprocess.run([TRACE_TOOL, "trace", "--api", "gl", "--output", trace, spec["expected_player"], *args],
                       cwd=out, env=dict(env, SIDEREAL_ROUTE=route, SIDEREAL_TRACE="1", DUEL_N=str(n),
                                         DUEL_OUT=str(out)), stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)
    check_route(out, route, n)
    swaps = inspect_trace(TRACE_TOOL, trace, out, route, n)
    print(f"{route}: {swaps} consecutive swaps, all {n} ID positions and {2*n} submitted triangles per swap", flush=True)


def measure(engine, godot, rounds, suite, lua_jit=False):
    inputs(engine, godot)
    if b"new_instance_batch" not in engine.read_bytes():
        raise ValueError(f"Release player lacks new_instance_batch: {engine}")
    run = BUILD / "instance-batch" / (suite + "-" + datetime.now().strftime("%Y%m%d-%H%M%S-%f"))
    run.mkdir(parents=True)
    print(f"attribution run: {run}", flush=True)
    routes = SUITES[suite]
    specs = stage(run, engine, godot, routes, lua_jit=lua_jit)
    runtime = run / "runtime"
    runtime.mkdir()
    env = dict(environment(runtime), SIDEREAL_GODOT=str(godot))
    for n in COUNTS:
        for route in specs:
            observe(run, run / f"pixels-{n}-{route}", "verify", route, n, specs[route], env)
    for route in routes:
        if route != "image":
            capture_workload(run, route, 32768, specs[route], env)
    records, pairs = [], []
    for index in range(rounds):
        order = [routes[i] for i in ORDERS[index]]
        for n in (COUNTS if index % 2 == 0 else reversed(COUNTS)):
            results = {}
            for slot, route in enumerate(order, 1):
                dest = run / f"r{index+1}-{n}-{route}"
                stats = observe(run, dest, "run", route, n, specs[route], env)
                results[route] = stats
                records.append(dict(round=index+1, slot=slot, count=n, route=route, **stats, raw=str(dest / "frames.csv")))
                write_csv(run / "rounds.csv", records)
                print(f"r{index+1} {n} {route} {stats}", flush=True)
            comparisons = [(routes[1], routes[0]), (routes[1], "godot")]
            if suite == "prefix":
                comparisons.append((routes[0], "godot"))
            for numerator, denominator in comparisons:
                ratios = {key.replace("_ms", "_ratio"): value / results[denominator][key]
                          for key, value in results[numerator].items()}
                pairs.append(dict(round=index+1, count=n, numerator=numerator, denominator=denominator, **ratios))
            write_csv(run / "pairs.csv", pairs)
    summary = []
    for n in COUNTS:
        for route in specs:
            rows = [r for r in records if r["count"] == n and r["route"] == route]
            summary.append(dict(count=n, route=route, rounds=rounds,
                                **{k: median(r[k] for r in rows) for k in ("p50_ms", "p95_ms", "p99_ms")}))
    write_csv(run / "summary.csv", summary)
    print(f"Attribution only; same-package noise controls were not measured. Results: {run}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["check", "run"])
    parser.add_argument("--engine", type=Path, default=SIDEREAL)
    parser.add_argument("--lua-jit", action="store_true", help="enable JIT for SideReaL players during a run")
    parser.add_argument("--godot", type=Path, default=GODOT)
    parser.add_argument("--rounds", type=int, choices=[2, 4, 6], default=6)
    parser.add_argument("--suite", choices=SUITES, default="image")
    args = parser.parse_args()
    engine, godot = args.engine.resolve(), args.godot.resolve()
    if args.command == "check":
        check(engine, godot, args.suite)
    else:
        measure(engine, godot, args.rounds, args.suite, args.lua_jit)
