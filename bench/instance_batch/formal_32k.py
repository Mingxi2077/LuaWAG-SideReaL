"""32K release gate. prepare and score are offline. Only run starts players."""
import argparse
import csv
import ctypes
from datetime import datetime
from fractions import Fraction
import json
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess
import sys

sys.dont_write_bytecode = True
import compare as bench

COUNT = 32768
SIDE, GODOT = "batch-count", "godot"
METRICS = ("p50_ms", "p95_ms", "p99_ms")
# Each block contains one head-to-head. Its starting side alternates.
BLOCKS = ("SGXSG", "GXS", "SGXGS", "GSXSG", "SXG", "GSXSG")


def schedule():
    slots = []
    for block, sequence in enumerate(BLOCKS, 1):
        for kind in sequence:
            if kind == "X":
                routes = (SIDE, GODOT) if block % 2 else (GODOT, SIDE)
            else:
                routes = (SIDE, SIDE) if kind == "S" else (GODOT, GODOT)
            pair = len(slots) // 2 + 1
            for leg, route in enumerate(routes, 1):
                slots.append(dict(block=block, pair=pair, kind=kind, leg=leg, route=route,
                                  folder=f"p{pair:02}-{kind}-{leg}-{route}"))
    return slots


def rows(path):
    with path.open(newline="", encoding="utf-8-sig") as f:
        return list(csv.DictReader(f))


def power():
    # AC/battery state and active Windows power plan; observe without changing either.
    status = (ctypes.c_ubyte * 12)()
    if not ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(status)):
        raise ctypes.WinError()
    raw = subprocess.check_output(["powercfg", "/getactivescheme"])
    guid = re.search(rb"[\da-fA-F]{8}-(?:[\da-fA-F]{4}-){3}[\da-fA-F]{12}", raw)
    return dict(ac_line=int(status[0]), scheme=guid[0].decode().lower())


def prepare(engine, lua_jit=False, godot=None):
    godot = godot or bench.GODOT
    bench.inputs(engine, godot)
    run = bench.BUILD / "instance-batch" / ("formal-32k-" + datetime.now().strftime("%Y%m%d-%H%M%S-%f"))
    run.mkdir(parents=True)
    archive = run / "godot-player"
    archive.mkdir()
    for p in (godot, godot.with_suffix(".pck")):
        shutil.copy2(p, archive / p.name)
    bench.stage(run, engine, archive / godot.name, (SIDE, GODOT), lua_jit=lua_jit)
    (run / "runtime").mkdir()
    bench.write_csv(run / "schedule.csv", schedule())
    print(run)


def noise_p90(pairs):
    if len(pairs) != 10:
        raise ValueError("need ten same-package pairs")
    return sorted(max(a, b) / min(a, b) for a, b in pairs)[8]


def verdict(adjusted):
    if len(adjusted) != 6:
        raise ValueError("need six head-to-head pairs")
    if sum(x < 1 for x in adjusted) >= 5:
        return "领先"
    if sum(x <= Fraction(105, 100) for x in adjusted) >= 5:
        return "预算内持平"
    return "待定"


def pair_needs_repeat(run, slots, specs):
    for slot in slots:
        try:
            bench.read_observation(run / slot["folder"], "run", slot["route"], COUNT,
                                   specs[slot["route"]])
        except (OSError, ValueError, KeyError):
            return True
    return False


def scoring_slots(run, specs):
    plan = schedule()
    originals, repeats = [], []
    attempts = sorted((run / "repeat").glob("attempt-*"))
    expected_power = bench.read_json(run / "power-start.json")
    for start in range(0, len(plan), 2):
        pair = plan[start:start+2]
        if pair_needs_repeat(run, pair, specs):
            for attempt in attempts:
                end = attempt / "power-end.json"
                if not end.exists() or bench.read_json(end) != expected_power:
                    continue
                if bench.read_json(attempt / "power-start.json") != expected_power:
                    continue
                if not pair_needs_repeat(attempt, pair, specs):
                    repeats.append((attempt.name, [dict(s, folder=str((attempt / s["folder"]).relative_to(run)))
                                                   for s in pair]))
                    break
            else:
                originals.extend(pair)
        else:
            originals.extend(pair)
    return originals + [slot for _, pair in sorted(repeats, key=lambda r: r[0]) for slot in pair]


def repeat_invalid_pairs(run):
    specs = {r: bench.read_json(run / r / "launch.json") for r in (SIDE, GODOT)}
    expected_power = bench.read_json(run / "power-start.json")
    if power() != expected_power or bench.read_json(run / "power-end.json") != expected_power:
        raise ValueError("power state changed; start a fresh session")
    plan = scoring_slots(run, specs)
    pending = [pair for pair in (plan[i:i+2] for i in range(0, len(plan), 2))
               if pair_needs_repeat(run, pair, specs)]
    if pending:
        attempt = run / "repeat" / ("attempt-" + datetime.now().strftime("%Y%m%d-%H%M%S-%f"))
        attempt.mkdir(parents=True)
        (attempt / "power-start.json").write_text(json.dumps(expected_power))
        env = dict(bench.environment(run / "runtime"), SIDEREAL_GODOT=specs[GODOT]["expected_player"])
        for pair in pending:
            for slot in pair:
                try:
                    bench.observe(run, attempt / slot["folder"], "run", slot["route"], COUNT, specs[slot["route"]], env)
                except (OSError, ValueError, KeyError) as exc:
                    print(f"{slot['folder']}: {exc}", flush=True)
        (attempt / "power-end.json").write_text(json.dumps(power()))
    results(run)


def results(run):
    specs = {r: bench.read_json(run / r / "launch.json") for r in (SIDE, GODOT)}
    samples, exact, issues = [], {}, []
    for route in specs:
        bench.read_observation(run / f"pixels-{route}", "verify", route, COUNT, specs[route])
        witness = rows(run / f"gl-{COUNT}-{route}" / "workload.csv")
        phases = [int(r["phase"]) for r in witness]
        if (set(phases) != {0, 1, 2} or any(p != (phases[0]+i) % 3 for i,p in enumerate(phases))
                or any(int(r["checked_ids"]) != COUNT or int(r["submitted_triangles"]) != 2*COUNT for r in witness)):
            raise ValueError(f"incomplete GL workload: {route}")

    last_exit = 0
    for slot in scoring_slots(run, specs):
        route, folder = slot["route"], run / slot["folder"]
        row = dict(**slot, raw=str(folder / "frames.csv"))
        try:
            bench.read_observation(folder, "run", route, COUNT, specs[route])
            receipt = bench.read_json(folder / "run.json")
            if (Path(receipt["engine_folder"]) != run / route
                    or receipt["launch_lower_qpc"] <= last_exit):
                raise ValueError("wrong session or overlapping/out-of-order observation")
            last_exit = receipt["actual_player_exit_observed_qpc"]
            times = sorted(Fraction(r["ms"]) for r in rows(folder / "frames.csv"))
            values = (median(times), times[569], times[593])
            exact[slot["pair"], slot["leg"]] = values
            row.update(status="ok", reason="", **dict(zip(METRICS, map(float, values))))
        except (OSError, ValueError, KeyError) as exc:
            issues.append(f"{slot['folder']}: {exc}")
            row.update(status="invalid", reason=str(exc), **dict.fromkeys(METRICS, ""))
        samples.append(row)
    bench.write_csv(run / "observations.csv", samples)
    if bench.read_json(run / "power-start.json") != bench.read_json(run / "power-end.json"):
        issues.append("power plan or AC state changed between session endpoints")
    if issues:
        bench.write_csv(run / "verdict.csv", [dict(metric=m, verdict="待定", reason=" | ".join(issues)) for m in METRICS])
        print("待定", *issues, sep="\n")
        return
    noise, crosses, summary = [], [], []
    firsts = schedule()[::2]
    for index, metric in enumerate(METRICS):
        groups = {"S": [], "G": [], "X": []}
        for first in firsts:
            pair, kind = first["pair"], first["kind"]
            a, b = (exact[pair, leg][index] for leg in (1, 2))
            if kind == "X" and first["route"] == GODOT:
                a, b = b, a
            groups[kind].append((a, b))
            if kind != "X":
                noise.append(dict(metric=metric, pair=pair, route=first["route"], first_ms=float(a),
                                  second_ms=float(b), slower_over_faster=float(max(a,b)/min(a,b))))
        ns, ng = noise_p90(groups["S"]), noise_p90(groups["G"])
        n = max(ns, ng)
        adjusted = []
        for first, (side, godot) in zip((f for f in firsts if f["kind"] == "X"), groups["X"]):
            r = side / godot
            adjusted.append(r*n)
            crosses.append(dict(metric=metric, pair=first["pair"], first=first["route"], side_ms=float(side),
                                godot_ms=float(godot), R=float(r), N=float(n), adjusted=float(r*n),
                                below_one=r*n < 1, within_budget=r*n <= Fraction(105, 100)))
        summary.append(dict(metric=metric, side_ms=float(median(a for a,b in groups["X"])),
                            godot_ms=float(median(b for a,b in groups["X"])), side_p90=float(ns),
                            godot_p90=float(ng), N=float(n), wins=sum(v < 1 for v in adjusted),
                            within_budget=sum(v <= Fraction(105, 100) for v in adjusted), verdict=verdict(adjusted)))
    bench.write_csv(run / "noise.csv", noise)
    bench.write_csv(run / "pairs.csv", crosses)
    bench.write_csv(run / "verdict.csv", summary)
    for row in summary:
        print(row)


def measure(run):
    specs = {r: bench.read_json(run / r / "launch.json") for r in (SIDE, GODOT)}
    env = dict(bench.environment(run / "runtime"), SIDEREAL_GODOT=specs[GODOT]["expected_player"])
    with (run / "power-start.json").open("x") as f:
        json.dump(power(), f)
    for route, spec in specs.items():
        bench.observe(run, run / f"pixels-{route}", "verify", route, COUNT, spec, env)
        bench.capture_workload(run, route, COUNT, spec, env)
    for slot in schedule():
        route = slot["route"]
        try:
            bench.observe(run, run / slot["folder"], "run", route, COUNT, specs[route], env)
        except (OSError, ValueError, KeyError) as exc:
            print(f"{slot['folder']}: {exc}", flush=True)
    (run / "power-end.json").write_text(json.dumps(power()))
    results(run)


def check():
    slots = schedule()
    assert len(slots) == len({s["folder"] for s in slots}) == 52
    firsts = slots[::2]
    assert [s["kind"] for s in firsts].count("S") == [s["kind"] for s in firsts].count("G") == 10
    assert [s["route"] for s in firsts if s["kind"] == "X"] == [SIDE, GODOT]*3
    values = [(Fraction(10), Fraction(10+i)) for i in range(10)]
    assert noise_p90(values[::-1]) == Fraction(18, 10)
    assert noise_p90([(b,a) for a,b in values]) == Fraction(18, 10)
    assert verdict([Fraction(99,100)]*5 + [2]) == "领先"
    assert verdict([Fraction(99,100)]*4 + [1,2]) == "预算内持平"
    assert verdict([Fraction(105,100)]*5 + [2]) == "预算内持平"
    assert verdict([Fraction(99,100)]*4 + [Fraction(106,100),2]) == "待定"
    print("offline checks passed: 52 processes; 6 balanced cross-pairs; 10+10 noise pairs; rank and verdict boundaries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("check")
    prepare_parser = actions.add_parser("prepare")
    prepare_parser.add_argument("--engine", type=Path, default=bench.SIDEREAL)
    prepare_parser.add_argument("--godot", type=Path, default=bench.GODOT)
    prepare_parser.add_argument("--side-route", choices=("batch-count", "batch-f32"), default=SIDE)
    prepare_parser.add_argument("--lua-jit", action="store_true")
    for name in ("run", "score", "repeat-invalid"):
        actions.add_parser(name).add_argument("session", type=Path)
    args = parser.parse_args()
    if args.action in ("run", "score", "repeat-invalid"):
        saved_routes = {r["route"] for r in rows(args.session / "schedule.csv") if r["kind"] == "S"}
        if saved_routes not in ({"batch-count"}, {"batch-f32"}):
            parser.error(f"Unexpected SideReaL route in {args.session}/schedule.csv")
        SIDE, = saved_routes
    if args.action == "prepare":
        SIDE = args.side_route
        prepare(args.engine.resolve(), args.lua_jit, args.godot.resolve())
    elif args.action == "run":
        measure(args.session.resolve())
    elif args.action == "repeat-invalid":
        repeat_invalid_pairs(args.session.resolve())
    elif args.action == "score":
        results(args.session.resolve())
    else:
        check()
