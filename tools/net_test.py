"""Runs console commands on an client_suite board and checks each result.

Usage: python tools/net_test.py PORT [--limit 60] [--log FILE] [--gateway CMD]
       -c "get https://host/ => ok" ...
After "=>": "ok" (completed), "tls" (certificate rejected), "fail" (any error),
or "same" (completed, and the body matches a download made by this computer).
"sleep N" stays silent for N seconds. The command "wait" pauses until the interface comes up again.
Opening the port restarts the board.
"""
import argparse
import shlex
import subprocess
import sys
import threading
import time
import urllib.request

import serial

a = argparse.ArgumentParser()
a.add_argument("port")
a.add_argument("--limit", type=float, default=60)
a.add_argument("--log")
a.add_argument("--gateway", help="command to run as the gateway for this test")
a.add_argument("-c", action="append", required=True, dest="commands")
o = a.parse_args()

start, lock = time.monotonic(), threading.Lock()
out = open(o.log, "w") if o.log else None


def say(text):
    with lock:
        text = f"{time.monotonic() - start:7.2f} {text}"
        print(text, flush=True)
        if out:
            out.write(text + "\n")


def fnv(data):
    h = 2166136261
    for b in data:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return f"{h:08x}"


s = serial.Serial()
s.port, s.baudrate, s.timeout = o.port, 115200, 0.1
s.dtr = s.rts = False
s.open()
gw = None
if o.gateway:
    gw = subprocess.Popen(shlex.split(o.gateway), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    threading.Thread(target=lambda: [say("  gw: " + x.rstrip()) for x in gw.stdout], daemon=True).start()


def wait(*prefixes):
    while time.monotonic() - start < o.limit:
        line = s.readline().decode(errors="replace").strip()
        if line:
            say(line)
        if line.startswith(prefixes):
            return line
    return None


def run():
    # Opening the port restarted the board, so UP is always announced.
    begin = time.monotonic()
    while not (s.in_waiting or time.monotonic() - begin > o.limit):
        time.sleep(0.05)
    if wait("UP") is None:
        return ["interface never came up"] * len(o.commands)
    bad = []
    for c in o.commands:
        cmd, _, want = (x.strip() for x in c.partition("=>"))
        say(f"> {cmd}")
        if cmd.startswith("sleep "):
            end = time.monotonic() + float(cmd.split()[1])
            while time.monotonic() < end:
                line = s.readline().decode(errors="replace").strip()
                if line:
                    say(line)
            continue
        if cmd == "wait":
            if wait("UP") is None:
                bad.append("interface did not come back")
                break
            continue
        s.write(cmd.encode() + b"\n")
        r = wait("GET,", "SNTP,", "WS,", "MQTT,") if want else wait("LINK,")
        if r is None:
            bad.append(f"{cmd}: no result")
            break
        if not want:
            continue
        f = r.split(",")
        ok = f[1] == "ESP_OK"
        if want == "tls":
            good = not ok and f[7] in ("-0x2700", "-0x3000")  # mbedTLS: certificate not accepted
        elif want == "fail":
            good = not ok
        else:
            good = ok
        if good and want == "same":
            data = urllib.request.urlopen(cmd.split()[1], timeout=20).read()
            good = len(data) == int(f[3]) and fnv(data) == f[4]
            say(f"same body: {good}; {len(data) / 1024 / (int(f[6]) / 1000):.1f} KiB/s including setup")
        say("PASS" if good else "FAIL")
        if not good:
            bad.append(cmd)
    return bad


bad = run()
if gw:
    gw.terminate()
    gw.wait()
say(f"RESULT {len(o.commands) - len(bad)}/{len(o.commands)} {'; '.join(dict.fromkeys(bad))}")
sys.exit(bool(bad))
