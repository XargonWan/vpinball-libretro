#!/usr/bin/env python3
# license:GPLv3+
"""Parity check: runs a table in the Libretro core (through tools/libretro_host_test) and in VPX's own standalone application, then
compares what both report: plugins, errors, warnings, script messages, plus what only the core can show (frames, input, audio).

usage: parity_check.py --core-dir <staged package dir> --standalone <VPinballX_BGFX> --host <libretro_host_test> [--out report.md] table.vpx ...

The standalone is started with the same hints the core uses (VPX_HIDE_WINDOWS, VPX_NO_PRESENT) so that no window is shown. A table that
needs a PinMAME ROM the machine does not have fails the same way in both, which is also a result."""
import argparse, collections, os, re, subprocess, sys, tempfile, time

LINE = re.compile(r"^\d{4}-\d\d-\d\d [\d:.]+ (\w+)\s+\[\d+\] \[([^\]]*)\] (.*)$")


def norm(msg):
    msg = re.sub(r"0x[0-9a-fA-F]+", "0xN", msg)
    msg = re.sub(r"/\S+", "<path>", msg)
    return re.sub(r"\d+", "N", msg)[:160]


def parse(log):
    plugins, problems = set(), collections.Counter()
    facts = {}
    for raw in log.splitlines():
        m = LINE.match(raw)
        if not m:
            continue
        level, where, msg = m.groups()
        if "Plugin" in where or "MsgPlugin" in where:
            pm = re.match(r"Plugin (\w+) loaded", msg)
            if pm:
                plugins.add(pm.group(1))
        if level in ("ERROR", "WARN"):
            problems[(level, norm(msg.split("\n")[0]))] += 1
        if "MsgBox" in msg:
            facts.setdefault("msgbox", norm(msg.split("prompt=")[-1].split("\n")[0]))
        if "Startup done" in msg:
            facts["startup"] = True
        if "Closing player" in msg:
            facts["closed"] = True
    return plugins, problems, facts


def run_core(host, core_dir, table, frames, env):
    save = tempfile.mkdtemp(prefix="vpx-parity-save-")
    dump = os.path.join(save, "frame.ppm")
    e = dict(env, VPX_TEST_PRESS="1", VPX_TEST_DUMP=dump)
    t0 = time.time()
    p = subprocess.run([host, os.path.join(core_dir, "vpinball_libretro.so"), table, "1", str(frames), save], capture_output=True, text=True, env=e, timeout=600, cwd=core_dir)
    out = p.stdout + p.stderr
    res = {"rc": p.returncode, "seconds": round(time.time() - t0, 1), "dump": dump if os.path.exists(dump) else None}
    for key, pat in (("cycle", r"^cycle 1: .*"), ("press", r"^press: .*"), ("frame", r"^frame: .*")):
        m = re.search(pat, out, re.M)
        res[key] = m.group(0) if m else ""
    return out, res


def run_standalone(app, table, seconds, env):
    e = dict(env, LD_LIBRARY_PATH=os.path.dirname(app))
    try:
        p = subprocess.run([app, "-Play", table], capture_output=True, text=True, env=e, timeout=seconds)
        return p.stdout + p.stderr, {"rc": p.returncode, "ended": "by itself"}
    except subprocess.TimeoutExpired as ex:
        out = (ex.stdout or b"").decode(errors="replace") + (ex.stderr or b"").decode(errors="replace")
        return out, {"rc": None, "ended": "still running at %ds" % seconds}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--core-dir", required=True)
    ap.add_argument("--standalone", required=True)
    ap.add_argument("--host", required=True)
    ap.add_argument("--frames", type=int, default=1500)
    ap.add_argument("--seconds", type=int, default=40)
    ap.add_argument("--out")
    ap.add_argument("tables", nargs="+")
    a = ap.parse_args()
    a.core_dir, a.host, a.standalone = (os.path.abspath(x) for x in (a.core_dir, a.host, a.standalone))
    a.tables = [os.path.abspath(t) for t in a.tables]
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", VPX_HIDE_WINDOWS="1", VPX_NO_PRESENT="1")
    env.setdefault("SDL_VIDEODRIVER", "wayland")
    report = ["# Parity: Libretro core vs standalone VPX\n"]
    failures = 0
    for table in a.tables:
        name = os.path.basename(table)
        cout, cres = run_core(a.host, a.core_dir, table, a.frames, env)
        sout, sres = run_standalone(a.standalone, table, a.seconds, dict(env, HOME=tempfile.mkdtemp(prefix="vpx-parity-home-")))
        cp, cprob, cfacts = parse(cout)
        sp, sprob, sfacts = parse(sout)
        only_core = {k: v for k, v in cprob.items() if k not in sprob}
        only_std = {k: v for k, v in sprob.items() if k not in cprob}
        same = not only_core and not only_std and cp == sp and cfacts.get("msgbox") == sfacts.get("msgbox")
        failures += 0 if same else 1
        report += ["## %s\n" % name, "- verdict: **%s**" % ("same" if same else "DIFFERENT"),
                   "- plugins loaded: core %s, standalone %s%s" % (sorted(cp), sorted(sp), "" if cp == sp else "  <-- differ"),
                   "- problems (ERROR/WARN lines, numbers normalised): core %d kinds / standalone %d kinds" % (len(cprob), len(sprob)),
                   "- script MsgBox: core `%s`, standalone `%s`" % (cfacts.get("msgbox", "-"), sfacts.get("msgbox", "-")),
                   "- standalone: %s" % sres["ended"],
                   "- core: %s" % cres["cycle"], "- core: %s" % cres["frame"], "- core: %s" % cres["press"]]
        for k, v in sorted(only_core.items()):
            report.append("- ONLY in core: %s x%d: %s" % (k[0], v, k[1]))
        for k, v in sorted(only_std.items()):
            report.append("- ONLY in standalone: %s x%d: %s" % (k[0], v, k[1]))
        report.append("")
        print("%s: %s" % (name, "same" if same else "DIFFERENT"), flush=True)
    text = "\n".join(report)
    if a.out:
        open(a.out, "w").write(text)
    print(text)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
