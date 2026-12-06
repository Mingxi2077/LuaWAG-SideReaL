"""Compare a SideReaL release player with the existing Windows CPU duel fixtures."""
import argparse
import csv
import importlib.util
import json
import math
import os
from pathlib import Path
from statistics import median
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench/instance_batch"))
import formal_32k


def fixture_module(duel):
    spec = importlib.util.spec_from_file_location("cpu_fixture", duel / "compare.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write_rows(path, rows):
    with path.open("w", newline="", encoding="utf-8-sig") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)


def schedule(opponent):
    plan = []
    for source in formal_32k.schedule():
        slot = dict(source)
        side = source["route"] == formal_32k.SIDE
        slot["route"] = "side" if side else opponent
        slot["kind"] = "O" if source["kind"] == "G" else source["kind"]
        slot["folder"] = f'p{slot["pair"]:02}-{slot["kind"]}-{slot["leg"]}-{slot["route"]}'
        plan.append(slot)
    return plan


def build_u32_module(player, target):
    cache_path = player.parent.parent / "CMakeCache.txt"
    cache = {}
    for line in cache_path.read_text(encoding="utf-8-sig").splitlines():
        if "=" in line and not line.startswith(("#", "//")):
            key, value = line.split("=", 1)
            cache[key.partition(":")[0]] = value
    if cache["CMAKE_BUILD_TYPE"] != "Release":
        raise ValueError("u32 benchmark needs a configured Windows Release package")
    gcc = Path(cache["CMAKE_CXX_COMPILER"]).with_name("gcc.exe")
    include = Path(cache["WAG_LUAJIT_INCLUDE_DIR"]) / "luajit-2.1"
    source = Path(__file__).with_name("u32_column.c")
    env = dict(os.environ, PATH=str(gcc.parent) + os.pathsep + os.environ["PATH"],
               TMP=str(target), TEMP=str(target))
    subprocess.run([gcc, "-std=c11", "-O3", "-DNDEBUG", "-Wall", "-Wextra", "-shared",
                    "-I", include, source, cache["WAG_LUAJIT_LIBRARY"], "-o", target / "column.dll"],
                   env=env, check=True)


def stage(player, duel, target, integer_variant="original"):
    shutil.copytree(player, target)
    project = target / "Luminosa/Project"
    project.mkdir(exist_ok=True)
    if list(project.glob("*.lua")):
        raise ValueError("Expected a player package with an empty Project")
    clock = duel / "LuaWAG/build/bin/LuaWAG-Luminosa-ver0.2.0/benchclock.dll"
    shutil.copy2(clock, target / clock.name)
    shutil.copy2(duel / "LuaWAG/main.lua", project / "main.lua")
    if integer_variant in ("periodic", "u32"):
        path = project / "main.lua"
        source = path.read_text(encoding="utf-8")
        start = source.index("local function state(n)")
        end = source.index("local function positions()", start)
        state = source[start:end]
        before, timer, rest = state.partition("    local start = now()\n")
        loop, stop, after = rest.partition("    local elapsed = now()-start")
        if not timer or not stop or "for t=1,8 do" not in loop:
            raise ValueError("Cannot locate the timed state loop in the CPU fixture")
        module = integer_variant + "_step"
        prelude = f'local update_state = require("Project.{module}")\n'
        if integer_variant == "periodic":
            state = before + timer + "    update_state(x, n)\n" + stop + after
        else:
            build_u32_module(player, target)
            prelude += 'local parts = {"case,sample,upload_us,compute_us,download_us,total_us"}\n'
            state = (before + '    local elapsed, upload, compute, download = update_state(x, n, now)\n'
                     + '    parts[#parts+1] = ("%d,%d,%.5f,%.5f,%.5f,%.5f"):format('
                       'n, sample, upload, compute, download, elapsed)\n' + after)
            source += '''
local previous_exit = GameExit
function GameExit(...)
    local f = assert(io.open(assert(os.getenv("CPU_DUEL_OUT"))..".parts", "wb"))
    assert(f:write(table.concat(parts, "\\n"), "\\n")); assert(f:close())
    if previous_exit then return previous_exit(...) end
end
'''
        path.write_text(source[:start] + prelude + state + source[end:], encoding="utf-8")
        shutil.copy2(Path(__file__).with_name(module + ".lua"), project)
    elif integer_variant != "original":
        raise ValueError(f"Unknown integer fixture: {integer_variant}")


def check_u32(player, dest):
    main = player / "Luminosa/Project/main.lua"
    fixture_source = main.read_bytes()
    try:
        shutil.copy2(Path(__file__).with_name("u32_contract.lua"), main)
        for mode in ("interpreter", "jit"):
            work = dest / ("check-u32-" + mode)
            work.mkdir()
            receipt = work / "result.txt"
            cmd = [player / "LuaWAG.exe", "--no-focus-pause", "--non-interactive"]
            if mode == "jit":
                cmd.append("--lua-jit")
            env = dict(os.environ, CPU_U32_CHECK=str(receipt), TEMP=str(work), TMP=str(work))
            with (work / "console.log").open("wb") as log:
                subprocess.run(cmd, cwd=player, env=env, stdout=log, stderr=subprocess.STDOUT,
                               check=True, timeout=45, creationflags=subprocess.CREATE_NO_WINDOW)
            for name in ("engine.log", "engine.full.log"):
                (player / name).replace(work / name)
            if receipt.read_bytes() != b"u32 ok\n":
                raise ValueError(f"{mode}: u32 conversion or alias contract failed")
    finally:
        main.write_bytes(fixture_source)


def observe(folder, side, jit, player, duel, fixture, opponent):
    folder.mkdir()
    raw = folder / "samples.csv"
    env = dict(os.environ, CPU_DUEL_OUT=str(raw), CPU_DUEL_SMOKE="0", TEMP=str(folder), TMP=str(folder))
    env.pop("CPU_DUEL_VM_PROFILE", None)
    if side:
        exe = player / "LuaWAG.exe"
        cmd = [exe, "--no-focus-pause", "--non-interactive"]
        if jit:
            cmd.append("--lua-jit")
    elif opponent == "unity":
        exe = duel / "Unity/Player/UnityCpuDuel.exe"
        cmd = [exe, "-batchmode", "-nographics", "-logFile", folder / "engine.log"]
    else:
        exe = duel / "Godot/player/GodotCPU.exe"
        cmd = [exe, "--headless", "--audio-driver", "Dummy", "--log-file", folder / "engine.log"]
        env.update(GODOT_CPU_OUT=str(raw), GODOT_CPU_SMOKE="0", APPDATA=str(folder), LOCALAPPDATA=str(folder))
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 0
    with (folder / "console.log").open("xb") as log:
        subprocess.run(cmd, cwd=exe.parent, env=env, stdout=log, stderr=subprocess.STDOUT, check=True,
                       startupinfo=si, creationflags=subprocess.CREATE_NO_WINDOW, timeout=180)
    if side:
        for name in ("engine.log", "engine.full.log"):
            (player / name).replace(folder / name)
        log = (folder / "engine.full.log").read_text(encoding="utf-8-sig")
        expected = "执行模式为" + ("JIT" if jit else "解释执行")
    else:
        log = (folder / "engine.log").read_text(encoding="utf-8-sig")
        expected = "CPU duel completed: 5 cases, 24 sample(s) each" if opponent == "unity" else "Godot CPU release=true"
    if expected not in log:
        raise ValueError(f"{folder}: missing {expected}")
    rows = fixture.checked(raw)
    if [(r["case"], int(r["sample"])) for r in rows] != [(c, i) for c in fixture.CASES for i in range(24)]:
        raise ValueError(f"{raw}: unexpected workload order")


def run(args, config, fixture):
    dest = args.session
    dest.mkdir(parents=True)
    (dest / "config.json").write_text(json.dumps(config, indent=2))
    stage(args.player, args.duel, dest / "player", config.get("integer_variant", "original"))
    if config.get("integer_variant") == "u32":
        check_u32(dest / "player", dest)
    if args.continuous:
        script = dest / "player/Luminosa/Project/main.lua"
        source = script.read_text(encoding="utf-8")
        anchor = "function GameInit()"
        if source.count(anchor) != 1:
            raise ValueError("CPU fixture has no unique GameInit")
        script.write_text(source.replace(anchor, anchor + "\n    wag.time.set_target_fps(1000000)"), encoding="utf-8")
    (dest / "power-start.json").write_text(json.dumps(formal_32k.power()))
    slots = schedule(args.opponent)
    write_rows(dest / "schedule.csv", slots)
    for slot in slots:
        side = slot["route"] == "side"
        print(slot["folder"], "SideReaL" if side else args.opponent, flush=True)
        observe(dest / slot["folder"], side, args.jit, dest / "player", args.duel, fixture, args.opponent)
    (dest / "power-end.json").write_text(json.dumps(formal_32k.power()))


def score(dest, fixture):
    config = json.loads((dest / "config.json").read_text())
    if json.loads((dest / "power-start.json").read_text()) != json.loads((dest / "power-end.json").read_text()):
        raise ValueError("power state changed")
    slots = schedule(config["opponent"])
    with (dest / "schedule.csv").open(encoding="utf-8-sig", newline="") as stream:
        recorded = list(csv.DictReader(stream))
    if len(slots) != len(recorded):
        raise ValueError("incomplete CPU schedule")
    for slot, original in zip(slots, recorded):
        if any(str(slot[key]) != original[key] for key in ("block", "pair", "kind", "leg", "route")):
            raise ValueError(f"incorrect operand or order in pair {slot['pair']}")
        slot["folder"] = original["folder"]
    times = {}
    stage_rows = []
    for slot in slots:
        rows = fixture.checked(dest / slot["folder"] / "samples.csv")
        if slot["route"] == "side" and config.get("integer_variant") == "u32":
            with (dest / slot["folder"] / "samples.csv.parts").open(newline="") as stream:
                parts = list(csv.DictReader(stream))
            state_rows = [r for r in rows if r["case"] in ("state2048", "state32768")]
            for timing, raw in zip(parts, state_rows, strict=True):
                values = [float(timing[k]) for k in ("upload_us", "compute_us", "download_us")]
                total = float(timing["total_us"])
                if ("state"+timing["case"] != raw["case"] or timing["sample"] != raw["sample"]
                        or not math.isfinite(total) or not all(math.isfinite(v) and v >= 0 for v in values)
                        or abs(sum(values)-total) > 0.00004 or abs(float(raw["us"])-total) > 0.00051):
                    raise ValueError(f"{slot['folder']}: u32 stage timings disagree with sample")
                stage_rows.append(dict(pair=slot["pair"], leg=slot["leg"], kind=slot["kind"], **timing))
        for case in fixture.CASES:
            values = sorted(float(r["us"])/1000 for r in rows if r["case"] == case and int(r["sample"]) >= 4)
            if len(values) != 20:
                raise ValueError(f"missing samples for {case}")
            times[slot["pair"], slot["leg"], case] = (median(values), values[18], values[19])
    summary, pair_rows = [], []
    for case in fixture.CASES:
        for i, metric in enumerate(("p50", "p95", "p99")):
            groups = {"S": [], "O": [], "X": []}
            for slot in slots[::2]:
                a, b = (times[slot["pair"], leg, case][i] for leg in (1, 2))
                if slot["kind"] == "X" and slot["route"] != "side":
                    a, b = b, a
                groups[slot["kind"]].append((a, b))
            ns, no = (formal_32k.noise_p90(groups[k]) for k in ("S", "O"))
            n = max(ns, no)
            cross = groups["X"]
            budget = 1.50 if config["opponent"] == "unity" else 1.05
            for order, (a, b) in enumerate(cross, 1):
                pair_rows.append(dict(case=case, metric=metric, order=order, side_ms=a,
                                      opponent_ms=b, raw_ratio=a/b, noise=n, adjusted=a/b*n))
            summary.append(dict(case=case, metric=metric, mode=config["mode"], opponent=config["opponent"],
                                side_ms=median(a for a,b in cross), opponent_ms=median(b for a,b in cross),
                                side_noise=ns, opponent_noise=no, wins=sum(a/b*n < 1 for a,b in cross),
                                budget=budget, within_budget=sum(a/b*n <= budget for a,b in cross)))
    if config.get("integer_variant", "original") != "original":
        for row in summary + pair_rows:
            row["integer_variant"] = config["integer_variant"]
    write_rows(dest / "summary.csv", summary)
    write_rows(dest / "pairs.csv", pair_rows)
    if stage_rows:
        write_rows(dest / "u32-stages.csv", stage_rows)
    for row in summary:
        if row["case"] == "state32768":
            print(row)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("run", "score"))
    parser.add_argument("session", type=lambda p: Path(p).resolve())
    parser.add_argument("--duel", type=Path, default=ROOT.parent / "cpu-duel")
    parser.add_argument("--player", type=Path, default=ROOT / "build/release/bin/LuaWAG-Luminosa-ver0.2.1")
    parser.add_argument("--jit", action="store_true")
    parser.add_argument("--integer-variant", choices=("original", "periodic", "u32"), default="original",
                        help="SideReaL state fixture; u32 builds a benchmark module and times the full table round trip")
    parser.add_argument("--continuous", action="store_true",
                        help="run the SideReaL fixture at a target of one million Hz between CPU samples")
    parser.add_argument("--opponent", choices=("unity", "godot"), default="unity")
    args = parser.parse_args()
    fixture = fixture_module(args.duel)
    if args.action == "run":
        run(args, {"mode": "jit" if args.jit else "interpreter", "opponent": args.opponent,
                   "continuous": args.continuous, "player": str(args.player.resolve()),
                   "fixture": str(args.duel.resolve()), "integer_variant": args.integer_variant}, fixture)
    score(args.session, fixture)
