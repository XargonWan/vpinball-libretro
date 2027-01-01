#!/usr/bin/env python3
# license:GPLv3+
"""Smoke test for a host-driven libvpinball (patches 0002-0004): init, play a table, step N iterations
while requesting frame captures, stop. Writes the last captured frame to a PNG (if given).

VPX_TEST_INPUT=1 needs a table whose script reacts to the flipper keys (docs/"Nudge Test and Calibration.vpx").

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

audio = {"frames": 0, "peak": 0, "format": None, "rate": None, "channels": None, "sources": set()}

@ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_int, ctypes.c_uint, ctypes.c_void_p)
def on_audio(samples, frames, channels, rate, fmt, source, user):
    audio["frames"] += frames
    audio["format"], audio["rate"], audio["channels"] = fmt, rate, channels
    audio["sources"].add(source)
    n = frames * channels
    if fmt == 1:
        data = struct.unpack("<%df" % n, ctypes.string_at(samples, n * 4))
        peak = max((abs(v) for v in data), default=0) * 32767
    else:
        data = struct.unpack("<%dh" % n, ctypes.string_at(samples, n * 2))
        peak = max((abs(v) for v in data), default=0)
    audio["peak"] = max(audio["peak"], peak)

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
    lib.VPinballSetHint(b"VPX_NO_PRESENT", b"1")
if os.environ.get("VPX_TEST_AUDIO"):
    lib.VPinballSetAudioCallback(on_audio, None)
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
# Input phase: hold the left flipper key (SDL scancode 225, VPX default binding) and check that the playfield changes
def grab():
    """Latest playfield content: let captures still in flight drain, then request one frame at a time and keep the 2nd."""
    for _ in range(250):
        lib.VPinballAppIterate(); time.sleep(0.004)
    got = None
    for want in (1, 2):
        frames["n"] = 0
        lib.VPinballCaptureFrame(on_frame, None)
        for _ in range(600):
            lib.VPinballAppIterate(); time.sleep(0.004)
            if frames["n"] >= 1:
                break
        got = frames["last"][2] if frames["last"] else b""
    return got

input_ok = True
if os.environ.get("VPX_TEST_INPUT"):
    lib.VPinballPushKey.restype = ctypes.c_int
    before = grab()
    for _ in range(120):
        lib.VPinballAppIterate(); time.sleep(0.004)
    control = grab()  # same wait without input: what changes by itself (ball, animations)
    before_input = control
    print("PushKey down ->", lib.VPinballPushKey(225, 1))
    for _ in range(120):
        lib.VPinballAppIterate(); time.sleep(0.004)
    during = grab()
    lib.VPinballPushKey(225, 0)
    for _ in range(200):
        lib.VPinballAppIterate(); time.sleep(0.004)
    after = grab()
    # Count clearly different pixels inside a region of interest (temporal dithering changes low bits everywhere, and the
    # table animates by itself elsewhere). Default: the left flipper of the Nudge Test table in a 540x960 frame.
    x0, y0, x1, y1 = (int(v) for v in os.environ.get("VPX_TEST_ROI", "150,525,250,600").split(","))
    fw = frames["last"][0]
    def diff(a, b):
        n = 0
        for y in range(y0, y1):
            for x in range(x0, x1):
                i = (y * fw + x) * 4
                if max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2])) > 40:
                    n += 1
        return n
    d_control, d_press, d_release = diff(before, control), diff(control, during), diff(during, after)
    print("flipper-region pixels changed without input: %d, on press: %d, on release: %d (sampled)" % (d_control, d_press, d_release))
    input_ok = d_press > 100 and d_release > 100 and d_press > 5 * max(d_control, 1)
    if out_png:
        w_, h_ = frames["last"][0], frames["last"][1]
        for name, data in (("control", control), ("down", during), ("released", after)):
            write_png(out_png.replace(".png", "-" + name + ".png"), w_, h_, data)
print("iterations", n + 1, "in %.2fs" % (time.time() - t0), flush=True)
print("Stop ->", lib.VPinballStop(), flush=True)
for _ in range(200):
    lib.VPinballAppIterate()
    if "PLAYER_CLOSED" in seen:
        break
    time.sleep(0.005)

if os.environ.get("VPX_TEST_AUDIO"):
    print("audio: %d frames, rate %s, channels %s, format %s, %d source(s), peak %d" % (audio["frames"], audio["rate"], audio["channels"], audio["format"], len(audio["sources"]), audio["peak"]))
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
audio_ok = not os.environ.get("VPX_TEST_AUDIO") or (audio["frames"] > 44100)
ok = audio_ok and "PLAYER_READY" in seen and "PLAYER_FAILED" not in seen and frame_ok and input_ok
print("RESULT", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
