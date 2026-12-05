"""Measure payload-sized LuaJIT allocator requests and live VM blocks.

new_requests and resized_requests count successful calls with a null and non-null old
pointer respectively. requested_bytes sums their full requested sizes, in
[instances * 8, instances * 8 + 1024), during the 600 measured steps.
warmup_live_bytes, peak_live_bytes and end_live_bytes report VM block bytes
live at entry to the measured call, at its peak (including entry), and on return.
released_bytes counts full old sizes on measured frees and successful resizes
of in-range blocks, including resizes at the same address.
"""
import argparse
from collections import Counter
import csv
import ctypes as ct
import os
from pathlib import Path


HERE = Path(__file__).resolve().parent
COUNT, WARMUP, MEASURED = 32768, 240, 600
PAYLOAD = COUNT * 8
STATE = ct.c_void_p
ALLOC = ct.CFUNCTYPE(ct.c_void_p, ct.c_void_p, ct.c_void_p, ct.c_size_t, ct.c_size_t)
C_FUNCTION = ct.CFUNCTYPE(ct.c_int, STATE)


def bind_api(lua):
    def bind(name, result, *args):
        fn = getattr(lua, name)
        fn.restype = result
        fn.argtypes = args

    bind("luaL_newstate", STATE)
    bind("lua_close", None, STATE)
    bind("luaL_openlibs", None, STATE)
    bind("luaL_loadbuffer", ct.c_int, STATE, ct.c_char_p, ct.c_size_t, ct.c_char_p)
    bind("lua_pcall", ct.c_int, STATE, ct.c_int, ct.c_int, ct.c_int)
    bind("lua_tolstring", ct.c_char_p, STATE, ct.c_int, ct.POINTER(ct.c_size_t))
    bind("lua_pushcclosure", None, STATE, C_FUNCTION, ct.c_int)
    bind("lua_pushboolean", None, STATE, ct.c_int)
    bind("lua_pushinteger", None, STATE, ct.c_ssize_t)
    bind("lua_pushvalue", None, STATE, ct.c_int)
    bind("lua_getallocf", ALLOC, STATE, ct.POINTER(ct.c_void_p))
    bind("lua_setallocf", None, STATE, ALLOC, ct.c_void_p)


def measure(lua, open_column, motion, pack):
    vm = lua.luaL_newstate()
    if not vm:
        raise MemoryError("luaL_newstate")

    def check(status):
        if status:
            msg = lua.lua_tolstring(vm, -1, None)
            raise RuntimeError(msg.decode(errors="replace") if msg else f"Lua error {status}")

    def load(name):
        source = (HERE / name).read_bytes()
        check(lua.luaL_loadbuffer(vm, source, len(source), ("@" + name).encode()))

    def push_steps(first, length):
        lua.lua_pushvalue(vm, -1)
        lua.lua_pushinteger(vm, first)
        lua.lua_pushinteger(vm, first + length - 1)

    counts = Counter()
    blocks = {}
    live_bytes = peak_live_bytes = released_bytes = 0
    measuring = False
    opaque = ct.c_void_p()
    original = lua.lua_getallocf(vm, ct.byref(opaque))
    try:
        @ALLOC
        def counted(ud, ptr, before, after):
            nonlocal live_bytes, peak_live_bytes, released_bytes
            result = original(ud, ptr, before, after)
            if after and not result:
                return result  # A failed resize leaves the old block live.
            if ptr:
                live_bytes -= blocks.pop(ptr, 0)
                if measuring and PAYLOAD <= before < PAYLOAD + 1024:
                    released_bytes += before
            if result and PAYLOAD <= after < PAYLOAD + 1024:
                blocks[result] = after
                live_bytes += after
                if measuring:
                    counts[bool(ptr), after] += 1
                    peak_live_bytes = max(peak_live_bytes, live_bytes)
            return result

        lua.lua_setallocf(vm, counted, opaque)
        lua.luaL_openlibs(vm)
        load("packed_alloc.lua")
        load("packed_positions.lua")
        check(lua.lua_pcall(vm, 0, 1, 0))  # First argument to the harness is the dense factory.
        lua.lua_pushcclosure(vm, open_column, 0)
        lua.lua_pushboolean(vm, motion == "scroll")
        lua.lua_pushboolean(vm, pack)
        lua.lua_pushinteger(vm, COUNT)
        check(lua.lua_pcall(vm, 5, 1, 0))
        push_steps(0, WARMUP)
        check(lua.lua_pcall(vm, 2, 0, 0))

        push_steps(WARMUP, MEASURED)
        warmup_live_bytes = peak_live_bytes = live_bytes
        measuring = True
        status = lua.lua_pcall(vm, 2, 0, 0)
        measuring = False
        end_live_bytes = live_bytes
        check(status)
    finally:
        lua.lua_setallocf(vm, original, opaque)
        lua.lua_close(vm)

    if sum(blocks.values()) != end_live_bytes:
        raise RuntimeError("live block sizes disagree with the end-of-measurement total")
    requested_bytes = sum(size * n for (_, size), n in counts.items())
    if warmup_live_bytes + requested_bytes - released_bytes != end_live_bytes:
        raise RuntimeError(f"VM block bytes: {warmup_live_bytes} + {requested_bytes} "
                           f"- {released_bytes} != {end_live_bytes}")
    return dict(new_requests=sum(n for (resize, _), n in counts.items() if not resize),
                resized_requests=sum(n for (resize, _), n in counts.items() if resize),
                requested_bytes=requested_bytes, warmup_live_bytes=warmup_live_bytes,
                peak_live_bytes=peak_live_bytes, end_live_bytes=end_live_bytes,
                released_bytes=released_bytes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lua-dll", type=Path, required=True, help="release LuaJIT lua51.dll")
    parser.add_argument("--column-dll", type=Path, required=True, help="compiled column.dll")
    parser.add_argument("--output", type=Path, required=True, help="destination CSV")
    args = parser.parse_args()
    lua_path = args.lua_dll.resolve(strict=True)
    column_path = args.column_dll.resolve(strict=True)
    rows = []
    with os.add_dll_directory(str(lua_path.parent)):
        lua = ct.CDLL(str(lua_path))
        bind_api(lua)
        column = ct.CDLL(str(column_path))
        open_column = C_FUNCTION(("luaopen_column", column))
        for rep in range(1, 4):
            for motion in (("dense", "scroll") if rep % 2 else ("scroll", "dense")):
                for pack in (False, True):
                    try:
                        counts = measure(lua, open_column, motion, pack)
                    except Exception as exc:
                        raise RuntimeError(f"repeat={rep} motion={motion} pack={pack}: {exc}") from exc
                    rows.append(dict(repeat=rep, motion=motion, pack=pack, instances=COUNT,
                                     warmup_steps=WARMUP, measured_steps=MEASURED, **counts))
    with args.output.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    main()
