#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Deterministic worker smoke test, not a Python runtime dependency.
import math
import os
import struct
import subprocess
import sys

WORKER = sys.argv[1] if len(sys.argv) > 1 else "./rrgnuradio"

def label(s):
    b = s.encode("ascii")
    return struct.pack("<H", len(b)) + b

def bound(inside, port, outside, other, kind, inp):
    return (label(inside) + label(port) + label(outside) + label(other) +
            struct.pack("<II4B", kind, 48000, int(inp), 0, 0, 0))

manifest = (b"RRGI" + struct.pack("<HHIHHHH", 1, 0, 42, 1, 0, 2, 0) +
            label("demod") + label("gr:complex_to_mag") +
            bound("demod", "in", "sdr", "out", 7, True) +
            bound("demod", "out", "af", "in", 8, False))

def send(proc, kind, seq, data=b"", typ=0, rate=0):
    head = (b"RRGR" + struct.pack("<HBBIIQII",
                                 1, kind, 0, 42, len(data), seq, typ, rate))
    proc.stdin.write(head + data)
    proc.stdin.flush()

def read(proc):
    head = proc.stdout.read(32)
    if len(head) != 32 or head[:4] != b"RRGR":
        raise AssertionError("worker closed before response: " + repr(head))
    version, kind, flags, island, length, seq, typ, rate =         struct.unpack("<HBBIIQII", head[4:])
    assert version == 1 and island == 42 and length < 65536
    payload = proc.stdout.read(length)
    assert len(payload) == length
    if kind == 9:
        raise AssertionError("GNU Radio worker rejected request: " + payload.decode(errors="replace"))
    return kind, seq, typ, rate, payload

with subprocess.Popen([WORKER], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.PIPE) as proc:
    send(proc, 1, 1)
    assert read(proc)[0] == 2
    send(proc, 3, 2, manifest)
    assert read(proc)[0] == 4
    send(proc, 5, 3)
    assert read(proc)[0] == 8
    values = [complex(math.cos(i / 10), math.sin(i / 10)) for i in range(128)]
    packed = b"".join(struct.pack("<ff", z.real, z.imag) for z in values)
    send(proc, 7, 4, packed, 7, 48000)
    kind, seq, typ, rate, data = read(proc)
    assert (kind, seq, typ, rate) == (7, 4, 8, 48000)
    result = struct.unpack("<128f", data)
    assert max(abs(z - 1.0) for z in result) < 2e-5
    send(proc, 6, 5)
    assert read(proc)[0] == 8
    proc.stdin.close()
    assert proc.wait(timeout=5) == 0, proc.stderr.read().decode(errors="replace")
print("PASS: native GNU Radio IQ -> magnitude flowgraph, binary activation and stop")
