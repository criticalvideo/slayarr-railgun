#!/usr/bin/env python3
"""The board's reading of a railgun's link (src/link.cpp), run on a Mac: links as slayarr's page
makes them (JavaScript's encodeURIComponent, which Python's quote(safe="-_.!~*'()") matches), what
people do to a link when they copy it, and things that aren't one. Broken input must not crash it."""
import os, random, subprocess, sys, tempfile
from urllib.parse import quote

here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.join(tempfile.mkdtemp(), "link")
subprocess.run(["c++", "-std=c++17", "-O2", "-fsanitize=address,undefined", "-o", exe, os.path.join(here, "link_test.cpp"), os.path.join(here, "../src/link.cpp")], check=True)

def read(text):
    r = subprocess.run([exe, text], capture_output=True)
    if r.returncode:
        return "CRASHED " + r.stderr.decode(errors="replace")[-300:]
    out = r.stdout.decode(errors="replace").split("\n")
    return tuple(out[1:4]) if out[0] == "ok" else None

js = lambda s: quote(s, safe="-_.!~*'()")
link = lambda base, key, house: f"{base}#railgun={js(key)}&house={js(house)}"
bad = 0
def check(text, want):
    global bad
    got = read(text)
    if got != want:
        bad += 1
        print(f"WRONG {text!r}\n   got  {got!r}\n   want {want!r}")

KEY = "Ab3_dE-6gH9jK2mN5pQ8sT1v"
check(link("https://tv.example.com/tv/", KEY, "Bob's"), ("https://tv.example.com/cast", KEY, "Bob's"))
check(link("https://tv.example.com:8443/tv/", KEY, "Mom & Dad"), ("https://tv.example.com:8443/cast", KEY, "Mom & Dad"))
check(link("http://192.168.1.20:8080/tv/", KEY, "Lake house"), ("http://192.168.1.20:8080/cast", KEY, "Lake house"))
check(link("https://tv.example.com/tv/", KEY, "Café Zoë 🏠"), ("https://tv.example.com/cast", KEY, "Café Zoë 🏠"))
check("  \n" + link("https://tv.example.com/tv/", KEY, "Bob's") + " \r\n", ("https://tv.example.com/cast", KEY, "Bob's"))  # pasted with spaces around
check(f"https://tv.example.com/tv/#house=Bob&railgun={KEY}", ("https://tv.example.com/cast", KEY, "Bob"))  # either order
check(f"https://tv.example.com#railgun={KEY}", ("https://tv.example.com/cast", KEY, ""))                   # no path, no name
check(f"https://tv.example.com/tv/?x=1#railgun={KEY}&house=", ("https://tv.example.com/cast", KEY, ""))
check(link("https://tv.example.com/tv/", KEY, "x" * 60), ("https://tv.example.com/cast", KEY, "x" * 40))    # a long name is cut
check(link("https://tv.example.com/tv/", KEY, "é" * 30), ("https://tv.example.com/cast", KEY, "é" * 20))    # and never inside a letter
check(link("https://tv.example.com/tv/", KEY, "100%"), ("https://tv.example.com/cast", KEY, "100%"))
check(f"https://tv.example.com/tv/#railgun={KEY}&house=50%", ("https://tv.example.com/cast", KEY, "50%"))   # a % that escapes nothing
check(f"https://tv.example.com/tv/#railgun={KEY}&house=a%0Ab", ("https://tv.example.com/cast", KEY, "ab"))  # no line breaks in a name
for no in ["", "   ", "hello", "tv.example.com/tv/#railgun=" + KEY, "ftp://tv.example.com/#railgun=" + KEY,
           "https://tv.example.com/tv/#key=" + KEY,            # an invite link: a person's, not a board's
           "https://tv.example.com/tv/", "https://#railgun=" + KEY, "https:///tv/#railgun=" + KEY,
           "https://tv.example.com/tv/#railgun=short", "https://tv.example.com/tv/#railgun=", "https://tv.example.com/tv/#railgun=has%20space%20in%20it",
           "https://tv.example.com/tv/#railgun=" + "k" * 300, "https://evil.example@tv.example.com/#railgun=" + KEY, "#railgun=" + KEY, "%", "%%%", "https://a/#railgun=%"]:
    check(no, None)
rnd = random.Random(3)
for _ in range(400):  # nonsense in, no crash out
    junk = "".join(rnd.choice("htps:/#&=%railgunhouse.x 0aF\t\"é") for _ in range(rnd.randrange(80)))
    got = read(junk)
    if isinstance(got, str):
        bad += 1
        print("CRASH on", repr(junk), got)
print("link: ok" if not bad else f"link: {bad} wrong")
sys.exit(1 if bad else 0)
