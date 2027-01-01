#!/usr/bin/env python3
# license:GPLv3+
"""Smoke test for a host-driven libvpinball (patches 0002-0004): init, play a table, step N iterations
while requesting frame captures, stop. Writes the last captured frame to a PNG (if given).

usage: libvpinball_smoke.py <libvpinball.so> <table.vpx> [iterations] [out.png]
Env: VPX_HIDE_WINDOWS=1 keeps VPX windows hidden. Set SDL_VIDEODRIVER/SDL_AUDIODRIVER and LD_LIBRARY_PATH as needed.
"""
import ctypes, os, struct, sys, time, zlib

lib = ctypes.CDLL(sys.argv[1])
table = os.path.abspath(sys.argv[2])
iters = int(sys.argv[3]) if len(sys.argv) > 3 else 600
out_png = sys.argv[4] if len(sys.argv) > 4 else None

EVENTS = ["INIT_COMPLETE", "EXTRACT_SCRIPT", "LOADING", "PLAYER_READY", "PLAYER_CLOSED",
          "PLAYER_FAILED", "WEB_SERVER", "COMMAND"]
seen = []
frames = {"n": 0, "last": None}

@ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_char_p)
def on_event(ev, data):
    seen.append(EVENTS[ev])
    print("event", EVENTS[ev], data.decode() if data else "", flush=True)

@ctypes.CFUNCTYPE(None, ctypes.c_float, ctypes.c_float, ctypes.c_uint)
def on_rumble(lo, hi, ms):
    pass

@ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p)
def on_frame(pixels, w, h, user):
    frames["n"] += 1
    frames["last"] = (w, h, ctypes.string_at(pixels, w * h * 4))

def write_png(path, w, h, rgba):
    raw = b"".join(b"\x00" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

lib.VPinballAppInit.restype = ctypes.c_int
lib.VPinballPlay.restype = ctypes.c_int
lib.VPinballStop.restype = ctypes.c_int
lib.VPinballCaptureFrame.restype = ctypes.c_int

if os.environ.get("VPX_HIDE_WINDOWS"):
    lib.VPinballSetHint(b"VPX_HIDE_WINDOWS", b"1")
print("AppInit ->", lib.VPinballAppInit(), flush=True)
lib.VPinballInit(on_event, on_rumble)
# Embedded output: windowed playfield of a fixed size (the host presents the captured frames itself)
view_w, view_h = (int(v) for v in os.environ.get("VPX_VIEW", "540x960").split("x"))
lib.VPinballSaveValueInt(b"Player", b"StartupWizardVersion", 1)  # no first-run wizard in the captured frames
lib.VPinballSaveValueInt(b"Player", b"NumberOfTimesToShowTouchMessage", 0)  # no touch hint in captured frames
lib.VPinballSaveValueInt(b"Player", b"PlayfieldFullScreen", 0)
lib.VPinballSaveValueInt(b"Player", b"PlayfieldWidth", view_w)
lib.VPinballSaveValueInt(b"Player", b"PlayfieldHeight", view_h)
print("Play ->", lib.VPinballPlay(table.encode()), flush=True)

t0 = time.time()
n = 0
for n in range(iters):
    lib.VPinballAppIterate()
    if "PLAYER_READY" in seen and n % 4 == 0:
        lib.VPinballCaptureFrame(on_frame, None)
    if "PLAYER_FAILED" in seen:
        break
    time.sleep(0.004)
print("iterations", n + 1, "in %.2fs" % (time.time() - t0), flush=True)
print("Stop ->", lib.VPinballStop(), flush=True)
for _ in range(200):
    lib.VPinballAppIterate()
    if "PLAYER_CLOSED" in seen:
        break
    time.sleep(0.005)

print("frames received:", frames["n"])
frame_ok = False
if frames["last"]:
    w, h, px = frames["last"]
    distinct = len(set(px[i:i + 4] for i in range(0, len(px), 4 * 97)))
    print("last frame %dx%d, distinct sampled colors: %d" % (w, h, distinct))
    frame_ok = distinct > 16
    if out_png:
        write_png(out_png, w, h, px)
        print("wrote", out_png)
print("events:", seen)
ok = "PLAYER_READY" in seen and "PLAYER_FAILED" not in seen and frame_ok
print("RESULT", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
