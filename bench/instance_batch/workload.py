"""Read an offline GL trace. Match the instance attribute at draw time to its upload."""
import csv
import re
import struct
import subprocess
import tempfile
from pathlib import Path


def integer(line, field):
    match = re.search(rf"\b{field} = (NULL|0x[0-9a-fA-F]+|\d+)", line)
    if not match:
        raise ValueError(f"missing {field} in {line}")
    return 0 if match[1] == "NULL" else int(match[1], 0)


def instance_draws(dump, route, n):
    array_buffer = vao = 0
    attributes, divisors, uploads = {}, {}, {}
    frames, draws = [], []
    for line in dump.splitlines():
        event = re.match(r"(\d+) (\w+)\(", line)
        if not event:
            continue
        call, name = int(event[1]), event[2]
        if name.endswith("SwapBuffers"):
            frames.append(draws)
            draws = []
        elif name == "glBindBuffer" and "target = GL_ARRAY_BUFFER," in line:
            array_buffer = integer(line, "buffer")
        elif name in ("glBufferData", "glBufferSubData") and "target = GL_ARRAY_BUFFER," in line:
            uploads[array_buffer] = (call, "data = blob(" in line, integer(line, "size"),
                                     integer(line, "offset") if name == "glBufferSubData" else 0)
        elif name == "glBindVertexArray":
            vao = integer(line, "array")
        elif name == "glVertexAttribPointer":
            size = integer(line, "size")
            stride = integer(line, "stride") or size * 4
            attributes[vao, integer(line, "index")] = (
                array_buffer, stride, integer(line, "pointer"), size, "type = GL_FLOAT," in line)
        elif name == "glVertexAttribDivisor":
            divisors[vao, integer(line, "index")] = integer(line, "divisor")
        elif name in ("glDrawArraysInstanced", "glDrawElementsInstanced"):
            count = integer(line, "instancecount" if "instancecount =" in line else "primcount")
            vertices = integer(line, "count")
            quad = (("mode = GL_TRIANGLE_FAN," in line or "mode = GL_TRIANGLE_STRIP," in line) and vertices == 4 or
                    "mode = GL_TRIANGLES," in line and vertices == 6)
            if count != n or not quad:
                raise ValueError(f"unexpected instanced draw: {line}")
            layout = sorted((buffer, stride, pointer, size) for key, (buffer, stride, pointer, size, fp)
                            in attributes.items() if key[0] == vao and divisors.get(key) == 1 and fp)
            if not layout:
                raise ValueError(f"no per-instance float attribute at {line}")
            buffer = layout[0][0]
            wanted = [(buffer, 32, 0, 4), (buffer, 32, 16, 4)] if route == "godot" else [(buffer, 8, 0, 2)]
            if layout != wanted:
                raise ValueError(f"unexpected instance layout at {call}: {layout}")
            upload, populated, size, offset = uploads[buffer]
            if not populated or size != n * wanted[0][1] or offset != 0:
                raise ValueError(f"incomplete upload at {upload} for draw {call}")
            draws.append((call, upload))
    return frames


def check_blob(data, route, n):
    record = struct.Struct("<8f" if route == "godot" else "<2f")
    if len(data) != n * record.size:
        raise ValueError("wrong number of instance records")
    first = record.unpack_from(data)
    phase = first[3] if route == "godot" else first[0]
    if phase not in (0, 1, 2):
        raise ValueError(f"invalid motion phase at ID 1: {phase}")
    for index, actual in enumerate(record.iter_unpack(data)):
        row, col = divmod(index, 160)
        x = 4 * col + (phase + index) % 3
        top = 4 * (row % 90) + (phase + row) % 3
        expected = (1, 0, 0, x, 0, 1, 0, top) if route == "godot" else (x, 360 - top)
        if actual != expected:
            raise ValueError(f"phase {phase:g}, ID {index + 1}: {actual} != {expected}")
    return int(phase)


def inspect_trace(tool, trace, out, route, n, frozen=False):
    expr = "SwapBuffers|gl(BindBuffer|BufferData|BufferSubData|BindVertexArray|VertexAttribPointer|VertexAttribDivisor|Draw.*Instanced)"
    cmd = [tool, "dump", "--color=never"]
    dump = subprocess.check_output([*cmd, "--grep=" + expr, trace]).decode("utf-8", "replace")
    frames = instance_draws(dump, route, n)
    selected = frames[4:-2]
    if len(selected) < 3 or any(len(draws) != 1 for draws in selected):
        raise ValueError(f"missing or extra instanced draws per swap: {[len(f) for f in frames]}")
    calls = [draws[0][1] for draws in selected]
    if len(set(calls)) != len(calls):
        raise ValueError("an interior frame reused a stale upload")
    phases = []
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        subprocess.run([*cmd, "--blobs", "--calls=" + ",".join(map(str, calls)), trace],
                       cwd=tmp, stdout=subprocess.DEVNULL, check=True)
        with (out / "workload.csv").open("w", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(("swap", "draw_call", "upload_call", "phase", "checked_ids", "submitted_triangles"))
            for swap, ((draw, upload),) in enumerate(selected, start=4):
                data = (Path(tmp) / f"blob_call{upload}.bin").read_bytes()
                phase = check_blob(data, route, n)
                writer.writerow((swap, draw, upload, phase, n, 2 * n))
                phases.append(phase)
    if frozen:
        valid = all(p == 23 % 3 for p in phases)
    else:
        valid = all(p == (phases[0] + i) % 3 for i, p in enumerate(phases))
    if not valid:
        raise ValueError(f"unexpected phase sequence {phases}")
    return len(phases)
