#!/usr/bin/env python3
"""The board's binary plists (src/bplist.cpp) against Python's plistlib: plists made here are read
by the board's code and written again, and what it wrote has to load as what went in. The ones an
AirPlay sender and a TV really exchange, then random ones. Broken input must not crash it."""
import os, plistlib, random, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.join(tempfile.mkdtemp(), "bp")
subprocess.run(["c++", "-std=c++17", "-O2", "-fsanitize=address,undefined", "-o", exe, os.path.join(here, "bplist_test.cpp"), os.path.join(here, "../src/bplist.cpp")], check=True)

def through(raw):
    r = subprocess.run([exe, raw.hex()], capture_output=True, text=True)
    if r.returncode:
        return "CRASHED " + r.stderr[-300:]
    out = r.stdout.strip()
    return None if out == "UNREADABLE" else bytes.fromhex(out)

time = lambda s: {"flags": 1, "value": int(s * 1000), "epoch": 0, "timescale": 1000}
inner = plistlib.dumps({"type": "insertPlayQueueItem", "item": {"uuid": "0A1B2C3D-0000-4000-8000-AABBCCDDEEFF",
    "Content-Location": "http://192.168.1.20:8765/hls/index.m3u8?" + "x" * 300, "mediaType": "streaming", "Start-Position": time(60.5),
    "playbackRestrictions": 0, "supportsIntegratedTimeline": False}}, fmt=plistlib.FMT_BINARY)
real = [
    {"deviceID": "AA:BB:CC:DD:EE:FF", "sessionUUID": "X", "name": "slayarr", "isMultiSelectAirPlay": True, "senderSupportsRelay": False},
    {"streams": [{"type": 130, "controlType": 1, "channelID": "X-RCS-2", "clientUUID": "Y", "clientTypeUUID": "Z"}]},
    {"params": {"data": inner}},
    {"eventPort": 49153, "timingPort": 0},
    {"streams": [{"streamID": 1234567890123, "type": 130}]},
    {"type": "playbackInfo", "info": {"playbackState": "playing", "position": time(72.3), "duration": time(733.8), "rate": 1.0}},
    {"type": "notification", "name": "itemPlayedToEnd", "item": {"uuid": "U"}},
    {"type": "setRate", "rate": 0.0}, {"n": -5, "big": 2 ** 40, "neg": -2 ** 40, "title": "Amélie 😀 – ünïcödé", "empty": "", "none": [], "d": {}},
    {"k%d" % i: i for i in range(300)},  # more than 255 objects: two-byte references
    ["a" * 14, "a" * 15, "a" * 16, b"\x00" * 15, b"", 0.5, -1.25, 255, 256, 65535, 65536],
]
rnd = random.Random(7)
def thing(depth=0):
    k = rnd.randrange(9 if depth < 4 else 6)
    if k == 0: return rnd.random() < 0.5
    if k == 1: return rnd.choice([0, 1, 14, 15, 255, 256, 2 ** 31, 2 ** 40, -1, -2 ** 33, rnd.randrange(10 ** 6)])
    if k == 2: return rnd.uniform(-1e6, 1e6)
    if k == 3: return "".join(rnd.choice("abc xyz/:?=&-_é漢😀") for _ in range(rnd.randrange(40)))
    if k == 4: return os.urandom(rnd.randrange(40))
    if k == 5: return "plain ascii " * rnd.randrange(5)
    if k == 6: return [thing(depth + 1) for _ in range(rnd.randrange(6))]
    return {"key%d%s" % (i, "é" * rnd.randrange(2)): thing(depth + 1) for i in range(rnd.randrange(6))}
cases = real + [{"top": thing()} for _ in range(150)]
bad = 0
for c in cases:
    raw = plistlib.dumps(c, fmt=plistlib.FMT_BINARY)
    got = through(raw)
    if not isinstance(got, bytes) or plistlib.loads(got) != c:
        bad += 1
        print("differs:", str(c)[:120], "->", str(got)[:120])
# Broken input: cut short, or with bytes changed. Unreadable is fine; a crash is not.
crashes = 0
raw = plistlib.dumps(real[2], fmt=plistlib.FMT_BINARY)
for i in range(200):
    b = bytearray(raw[:rnd.randrange(len(raw))] if i % 2 else raw)
    for _ in range(rnd.randrange(1, 6)):
        if b: b[rnd.randrange(len(b))] = rnd.randrange(256)
    got = through(bytes(b))
    if isinstance(got, str):
        crashes += 1
        print(got)
print(f"{len(cases)} plists, {bad} wrong; 200 broken ones, {crashes} crashes")
sys.exit(1 if bad or crashes else 0)
