#!/usr/bin/env python3
# license:GPLv3+
"""Smoke test for a host-driven libvpinball (patch 0002): init, play a table, step N iterations, stop.

usage: libvpinball_smoke.py <libvpinball.so> <table.vpx> [iterations]
Run with SDL_VIDEODRIVER/SDL_AUDIODRIVER set as needed (e.g. dummy) and LD_LIBRARY_PATH on the runtime libs.
"""
import ctypes, os, sys, time

lib = ctypes.CDLL(sys.argv[1])
table = os.path.abspath(sys.argv[2])
iters = int(sys.argv[3]) if len(sys.argv) > 3 else 600

EVENTS = ["INIT_COMPLETE", "EXTRACT_SCRIPT", "LOADING", "PLAYER_READY", "PLAYER_CLOSED",
          "PLAYER_FAILED", "WEB_SERVER", "COMMAND"]
seen = []

@ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_char_p)
def on_event(ev, data):
    seen.append(EVENTS[ev])
    print("event", EVENTS[ev], data.decode() if data else "", flush=True)

@ctypes.CFUNCTYPE(None, ctypes.c_float, ctypes.c_float, ctypes.c_uint)
def on_rumble(lo, hi, ms):
    pass

lib.VPinballAppInit.restype = ctypes.c_int
lib.VPinballPlay.restype = ctypes.c_int
lib.VPinballStop.restype = ctypes.c_int

if os.environ.get("VPX_HIDE_WINDOWS"):
    lib.VPinballSetHint(b"VPX_HIDE_WINDOWS", b"1")
print("AppInit ->", lib.VPinballAppInit(), flush=True)
lib.VPinballInit(on_event, on_rumble)
print("Play ->", lib.VPinballPlay(table.encode()), flush=True)

t0 = time.time()
n = 0
for n in range(iters):
    lib.VPinballAppIterate()
    if "PLAYER_FAILED" in seen:
        break
    time.sleep(0.001)
print("iterations", n + 1, "in %.2fs" % (time.time() - t0), flush=True)
print("Stop ->", lib.VPinballStop(), flush=True)
for _ in range(200):
    lib.VPinballAppIterate()
    if "PLAYER_CLOSED" in seen:
        break
    time.sleep(0.005)
print("events:", seen)
ok = "PLAYER_READY" in seen and "PLAYER_FAILED" not in seen
print("RESULT", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
