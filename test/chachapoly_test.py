#!/usr/bin/env python3
"""The board's ChaCha20-Poly1305 (src/chachapoly.cpp) against slayarr's (cast/hap.py, itself checked
against RFC 8439): built for this Mac, then the same random keys and texts through both.
python3 test/chachapoly_test.py [path to slayarr/cast, if slayarr isn't in the folder next to this one]"""
import os, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "../../slayarr/cast"))
import hap

exe = os.path.join(tempfile.mkdtemp(), "cp")
subprocess.run(["c++", "-std=c++17", "-O2", "-o", exe, os.path.join(here, "chachapoly_test.cpp"), os.path.join(here, "../src/chachapoly.cpp")], check=True)
hx = lambda b: b.hex() or "-"
bad = 0
sizes = [0, 1, 15, 16, 17, 63, 64, 65, 255, 256, 1023, 1024] + [int.from_bytes(os.urandom(2), "big") % 1025 for _ in range(60)]
for n in sizes:
    key, nonce, aad, pt = os.urandom(32), os.urandom(12), os.urandom(n % 7 if n % 3 else 2), os.urandom(n)
    got = subprocess.run([exe, hx(key), hx(nonce), hx(aad), hx(pt)], capture_output=True, text=True).stdout.split()
    if got != [hap.seal(key, nonce, pt, aad).hex(), "ok"]:
        bad += 1
        print("differs at", n, "bytes")
# RFC 8439 2.8.2, the standard's own example
key = bytes(range(0x80, 0xA0)); nonce = bytes.fromhex("070000004041424344454647"); aad = bytes.fromhex("50515253c0c1c2c3c4c5c6c7")
pt = b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it."
got = subprocess.run([exe, hx(key), hx(nonce), hx(aad), hx(pt)], capture_output=True, text=True).stdout.split()
if not got or not got[0].endswith("1ae10b594f09e26a7e902ecbd0600691"):
    bad += 1
    print("the RFC's example differs")
print(f"{len(sizes) + 1} cases, {bad} wrong")
sys.exit(1 if bad else 0)
