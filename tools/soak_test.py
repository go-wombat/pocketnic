"""Long unattended run of a client_suite board. Counts every request, also missed ones.

Usage: python tools/soak_test.py PORT --log FILE [--hours H | --count N] [--away MIN MAX]
       [--gap MIN MAX] [--url URL] [--deadline 30]
Each round waits a random time (--gap, seconds) and makes one HTTPS request. With --away the
board first goes silent for a random time and restarts, as if it had left the room.
Opening the port restarts the board.
"""
import argparse
import random
import statistics
import time

import serial

a = argparse.ArgumentParser()
a.add_argument("port")
a.add_argument("--log", required=True)
a.add_argument("--hours", type=float, default=1000)
a.add_argument("--count", type=int, default=10**9)
a.add_argument("--away", type=float, nargs=2)
a.add_argument("--gap", type=float, nargs=2, default=(0, 0))
a.add_argument("--url", default="https://api.github.com/zen")
a.add_argument("--deadline", type=float, default=30)
o = a.parse_args()

out = open(o.log, "w")
s = serial.Serial(baudrate=115200, timeout=0.1)
s.port, s.dtr, s.rts = o.port, False, False
s.open()
begin = time.monotonic()


def say(text):
    line = f"{time.strftime('%H:%M:%S')} {time.monotonic() - begin:8.1f} {text}"
    out.write(line + "\n")
    out.flush()


def read_until(prefix, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        line = s.readline().decode(errors="replace").strip()
        if line and "NimBLE" not in line and not line.startswith("LINK,"):
            say(line)
        if prefix and line.startswith(prefix):
            return line
    return None


def p95(v):
    return sorted(v)[max(0, -(-len(v) * 95 // 100) - 1)] if v else None


ups, requests, missed_up, missed = [], [], 0, 0
if not read_until("UP,", 60):
    say("never came up at the start")
s.write(b"sntp time.apple.com\n")  # certificates need the date; it survives "away"
read_until("SNTP,", 20)
rounds = 0
while rounds < o.count and time.monotonic() - begin < o.hours * 3600:
    rounds += 1
    if o.away:
        away = round(random.uniform(*o.away))
        say(f"> away {away}")
        s.write(f"away {away}\n".encode())
        up = read_until("UP,", away + 90)
        if up:
            ups.append(int(up.split(",")[2]) / 1000)
        else:
            missed_up += 1
            say("MISSED: no connection within 90 s")
    gap = random.uniform(*o.gap)
    if gap:
        say(f"> quiet for {gap:.0f} s")
        read_until(None, gap)
    sent = time.monotonic()
    say(f"> get {o.url}")
    s.write(f"get {o.url}\n".encode())
    r = read_until("GET,", 60)
    took = time.monotonic() - sent
    if r and r.split(",")[1] == "ESP_OK" and took <= o.deadline:
        requests.append(took)
    else:
        missed += 1
        say(f"MISSED after {took:.1f} s of waiting, {gap:.0f} s quiet before")
    s.write(b"status\n")
    read_until("STATUS,", 5)
    n = len(requests)
    say(f"SO FAR {n}/{n + missed} requests in time"
        + (f", median {statistics.median(requests):.1f} s, P95 {p95(requests):.1f} s" if requests else "")
        + (f"; back online {len(ups)}/{len(ups) + missed_up}, median {statistics.median(ups):.1f} s, P95 {p95(ups):.1f} s" if ups else ""))
say("FINISHED")
