#!/usr/bin/env python3
"""The board's set-up page (src/setup_page.h) in a browser on a Mac, with a pretend board behind
it: setup_page.py [port], then open http://localhost:8377. The link is read by the board's own
code (src/link.cpp). The pretend house has three networks; the password "wrong" doesn't join, and
a link whose key has "gone" in it is one the server doesn't know.
Start it with HAS=1 for a board that's already set up (what "Open its set-up page" shows)."""
import json, os, re, subprocess, sys, tempfile, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

here = os.path.dirname(os.path.abspath(__file__))
page = re.search(r'R"HTML\((.*)\)HTML"', open(os.path.join(here, "../src/setup_page.h"), encoding="utf-8").read(), re.S).group(1).encode()
exe = os.path.join(tempfile.mkdtemp(), "link")
subprocess.run(["c++", "-std=c++17", "-O2", "-o", exe, os.path.join(here, "link_test.cpp"), os.path.join(here, "../src/link.cpp")], check=True)
has = os.environ.get("HAS") == "1"
B = {"ssid": "HomeNet" if has else "", "pass": "x" if has else "", "server": "https://tv.example.com/cast" if has else "", "key": "k" * 24 if has else "",
     "name": "Bob's" if has else "away", "join": 0.0, "asked": 0.0, "was": "HomeNet" if has else ""}


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, body, ctype="application/json", code=200, **headers):
        body = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in headers.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlsplit(self.path).path
        if path == "/":
            return self.send(page, "text/html; charset=utf-8")
        if path == "/scan":
            B["asked"] = B["asked"] or time.time()
            if time.time() - B["asked"] < 2:
                return self.send({"scanning": True})
            return self.send({"nets": [{"ssid": "HomeNet", "rssi": -48, "open": False}, {"ssid": "A neighbour's network with a very long name indeed", "rssi": -71, "open": False},
                                       {"ssid": "CoffeeGuest", "rssi": -83, "open": True}]})
        if path == "/state":
            t = time.time() - B["join"]
            wifi = "none" if not B["ssid"] else "joining" if B["join"] and t < 3 else "failed" if B["pass"] == "wrong" else "ok"
            server = "none" if not B["server"] else "calling it…" if B["join"] and t < 5 else \
                "that server doesn't know this railgun's key (was it removed?)" if "gone" in B["key"] else "linked"
            # A board that worked before goes back to its old Wi-Fi when a new one won't join ("on").
            on = {"on": B["ssid"]} if wifi == "ok" else {"on": B["was"]} if wifi == "failed" and B["was"] else {}
            return self.send({"ap": "railgun-1a2b", "v": 5, "ssid": B["ssid"], "name": B["name"], "host": urlsplit(B["server"]).netloc, **on,
                              "known": 2 if B["ssid"] else 0, "has": {"wifi": bool(B["ssid"]), "link": bool(B["server"])}, "wifi": wifi, "server": server})
        self.send(b"", "text/plain", 302, Location="http://localhost/")  # everything else: to the page (a phone's "is this the internet?")

    def do_POST(self):
        q = {k: v[0] for k, v in parse_qs(self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode(), keep_blank_values=True).items()}
        ssid, link = q.get("ssid", "").strip(), q.get("link", "").strip()
        if link:
            out = subprocess.run([exe, link], capture_output=True, text=True).stdout.split("\n")
            if out[0] != "ok":
                return self.send({"error": out[1]})
            B["server"], B["key"] = out[1], out[2]
            B["name"] = out[3] or B["name"]
        if ssid:
            B["ssid"], B["pass"] = ssid, q.get("pass", "")
        if not B["ssid"]:
            return self.send({"error": "Pick this house's Wi-Fi first."})
        if not ssid and not link:
            return self.send({"error": "Nothing to change: pick a network or paste a link."})
        B["join"] = time.time()
        self.send({"ok": True})


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8377
    print(f"the set-up page, with a pretend board: http://localhost:{port}", flush=True)
    ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
