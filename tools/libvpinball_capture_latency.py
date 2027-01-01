#!/usr/bin/env python3
# license:GPLv3+
"""Measures the latency of VPinballCaptureFrame: time from request to callback, and how many frames per second can be delivered.
usage: libvpinball_capture_latency.py <libvpinball.so> <table.vpx> [seconds]"""
import ctypes, os, sys, time

lib = ctypes.CDLL(sys.argv[1])
table = os.path.abspath(sys.argv[2])
seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 10.0
seen, stamps = [], []

@ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_char_p)
def on_event(ev, data):
    seen.append(ev)

@ctypes.CFUNCTYPE(None, ctypes.c_float, ctypes.c_float, ctypes.c_uint)
def on_rumble(lo, hi, ms):
    pass

@ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p)
def on_frame(px, w, h, user):
    stamps.append(time.perf_counter())

if not os.environ.get("VPX_SHOW_WINDOWS"):
    lib.VPinballSetHint(b"VPX_HIDE_WINDOWS", b"1")
    if os.environ.get("VPX_NO_PRESENT"):
        lib.VPinballSetHint(b"VPX_NO_PRESENT", b"1")
lib.VPinballAppInit()
lib.VPinballInit(on_event, on_rumble)
lib.VPinballSaveValueInt(b"Player", b"StartupWizardVersion", 1)
lib.VPinballSaveValueInt(b"Player", b"PlayfieldFullScreen", 0)
lib.VPinballSaveValueInt(b"Player", b"PlayfieldWidth", 540)
lib.VPinballSaveValueInt(b"Player", b"PlayfieldHeight", 960)
lib.VPinballPlay(table.encode())
while 3 not in seen:
    lib.VPinballAppIterate(); time.sleep(0.002)
for _ in range(400):  # let the renderer settle
    lib.VPinballAppIterate(); time.sleep(0.004)

# (a) one request at a time: latency of a single capture
lat = []
for _ in range(10):
    n = len(stamps); t0 = time.perf_counter()
    lib.VPinballCaptureFrame(on_frame, None)
    while len(stamps) == n:
        lib.VPinballAppIterate(); time.sleep(0.001)
        if time.perf_counter() - t0 > 10:
            print("no frame delivered within 10 s"); os._exit(1)
    lat.append(stamps[-1] - t0)
print("single-request latency ms: min %.0f  median %.0f  max %.0f" % (min(lat) * 1e3, sorted(lat)[len(lat) // 2] * 1e3, max(lat) * 1e3))

# (b) a request every iteration for N seconds: delivered frames per second
stamps.clear(); t0 = time.perf_counter(); iters = 0
while time.perf_counter() - t0 < seconds:
    lib.VPinballAppIterate(); lib.VPinballCaptureFrame(on_frame, None); iters += 1; time.sleep(0.001)
print("requests every iteration: %d iterations, %d frames delivered in %.1fs = %.1f fps" % (iters, len(stamps), seconds, len(stamps) / seconds))
lib.VPinballStop()
for _ in range(300):
    lib.VPinballAppIterate(); time.sleep(0.005)
