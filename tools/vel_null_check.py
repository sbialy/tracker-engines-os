#!/usr/bin/env python3
"""Velocity migration null test: every engine of a rebuilt set renders bit identical to the pinned .plg it replaces.

    TOOLCHAIN=.../arm-none-eabi- python3 tools/vel_null_check.py --old DIR_OF_PINNED_PLG --new DIR_OF_NEW_PLG [--py-only-engines ju6,cstype] [--log FILE]

Three renders per scenario, one harness (tools/render_harness.cpp, 4 voices, a chord, note velocity per voice as the framework applies it
to an engine with Volume: gain = Volume x vel):
  old   the pinned .plg
  newA  the new .plg on an old host (PLUG_EXT_NOTE answers NULL: an engine keeps SynthNote.velocity)
  newB  the new .plg on a 2.1.0 host (PLUG_EXT_NOTE answers the live velocity)
Scenarios: the defaults, seeded random "saved patches" (every parameter of the OLD parameter table moved), and velocity sweeps of both.
Gates: old == newA bit for bit in every scenario. old == newB in every scenario where the migrated parameters stay at their default
(JU6 Velocity, CS-Type Init->Level, Vel Bril = 0). A scenario that sets one of them above 0 is reported as an informational row (it may differ).
Exit 1 on any gate failure.
"""
import argparse
import os
import random
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import numpy as np  # noqa: E402
import emu_render as R  # noqa: E402

BASE = 0x1FFF6000
BLOCKS, OFF = 96, 64
NOTES = [48, 55, 60, 64]
# the migrated parameters, by name: at 0 an old patch's sound is unchanged with the query present
MIGRATED = {"ju6": ["Velocity"], "cstype": ["Init->Level", "Vel Bril"]}


def render(run, over, vel):
    f, _, _ = run.run(BLOCKS, 4, NOTES, OFF, over, vel=vel)
    return f


def same(a, b):
    return a.shape == b.shape and np.array_equal(a.view(np.uint32), b.view(np.uint32))


def patches(old, seed):
    rnd = random.Random(seed)
    out = []
    for k in range(6):
        over = []
        for i, (nm, df, mn, mx) in enumerate(old.params):
            if nm == "Volume" or rnd.random() < 0.35:
                continue
            over.append((i, mn + (mx - mn) * rnd.random()))
        out.append(("patch%d" % k, over))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--old", required=True)
    ap.add_argument("--new", required=True)
    ap.add_argument("--engines", default="")
    ap.add_argument("--full", default="ju6,cstype", help="engines that get the full scenario set (the others have identical bytes: a short set)")
    a = ap.parse_args()
    tc = os.environ.get("TOOLCHAIN")
    if not tc:
        sys.exit("set TOOLCHAIN")
    tmp = tempfile.mkdtemp(prefix="velnull")
    harness = os.path.join(tmp, "harness.plg")
    R.build_harness(tc, harness)
    names = [n for n in sorted(os.listdir(a.new)) if n.endswith(".plg")]
    if a.engines:
        names = [n for n in names if n[:-4] in a.engines.split(",")]
    full = a.full.split(",")
    fails = 0
    for fn in names:
        eid = fn[:-4]
        po, pn = os.path.join(a.old, fn), os.path.join(a.new, fn)
        ident = open(po, "rb").read() == open(pn, "rb").read()
        old = R.Run(po, harness, BASE)
        nA = R.Run(pn, harness, BASE, note_vel=False)
        nB = R.Run(pn, harness, BASE, note_vel=True)
        mig = [i for i, p in enumerate(nB.params) if p[0] in MIGRATED.get(eid, [])]
        scen = [("default", [], None)]
        sets = patches(old, 7) if eid in full else patches(old, 7)[:1]
        scen += [(n, o, None) for n, o in sets]
        vels = (0.2, 0.5, 0.8, 1.0) if eid in full else (0.3,)
        scen += [("default vel %.1f" % v, [], [v] * 4) for v in vels]
        scen += [("patch0 vel %.1f" % v, sets[0][1], [v] * 4) for v in ((0.3, 0.7) if eid in full else (0.3,))]
        if eid not in full:
            scen = scen[:1] + scen[1:2] + scen[-2:]
        print("== %s  (%s, nparams old %d new %d)" % (eid, "bytes identical" if ident else "bytes differ", old.nparams, nB.nparams), flush=True)
        for name, over, vel in scen:
            ro = render(old, over, vel)
            ra = render(nA, over, vel)
            rb = render(nB, over, vel)
            # newB: the migrated parameters at their default 0 (an old patch never had them live)
            ok_a = same(ro, ra)
            ok_b = same(ro, rb)
            row = "%-22s old==newA(old host) %s   old==newB(query) %s" % (name, "PASS" if ok_a else "FAIL", "PASS" if ok_b else "FAIL")
            if not ok_a:
                fails += 1
            if not ok_b:
                # a random patch may carry the migrated parameter above 0: that is an expected change, not a failure
                moved = [i for i in mig if any(j == i and v > 0 for j, v in over)]
                if moved:
                    row += "  (expected: %s set above 0 in this patch)" % ",".join(nB.params[i][0] for i in moved)
                else:
                    fails += 1
            print(row, flush=True)
        # the same random patches with the migrated parameters forced to 0 under the live query: must equal old
        if mig:
            for name, over in sets:
                o2 = [(i, v) for i, v in over if i not in mig]
                for vel in (None, [0.3] * 4):
                    ro = render(old, o2, vel)
                    rb = render(nB, o2 + [(i, 0.0) for i in mig], vel)
                    ok = same(ro, rb)
                    fails += not ok
                    print("%-22s migrated params 0, query on, vel %s: old==newB %s" % (name, "full" if vel is None else "0.3", "PASS" if ok else "FAIL"), flush=True)
    print("NULL RESULT: %s (%d failures)" % ("GREEN" if not fails else "RED", fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
