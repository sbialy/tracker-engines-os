#!/usr/bin/env python3
"""CPU of the 4 voice chord before and after the velocity migration: emulated cycles per block priced with devcost (engine_voice).

    TOOLCHAIN=... python3 tools/vel_cpu_check.py --old DIR --new DIR --devcost poly-devtools/tools/perfmodel [--engines ju6,cstype]

Method (kb runbook-synth-engines "CPU levers"): emu_render Run, 4 voices, the chord 48 55 60 64 held for 200 blocks, the per block
estimated cycles of the harness (instructions weighted by a Cortex-M4F cost table, query(1)), the note-on block dropped, mean and
worst block, then devcost engine_voice turns the emulated cycles into device microseconds (E(emu+devcost, +-X %)). No SDRAM stream or
scatter counts: JU6 and CS-Type keep all their state in SRAM. Rows: the defaults on an old host and on a 2.1.0 host (query), and the
migrated parameters on (JU6 Velocity 1, CS-Type Init->Level 1 and Vel Bril 1) at velocity 0.3 on a 2.1.0 host.
"""
import argparse
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import numpy as np  # noqa: E402
import emu_render as R  # noqa: E402

BASE = 0x1FFF6000
NOTES = [48, 55, 60, 64]
BLOCKS = 200


def blockstats(run, over, vel):
    _, _, est = run.run(BLOCKS, 4, NOTES, 10 ** 6, over, vel=vel)
    e = np.asarray(est[1:], dtype=np.float64)   # the note-on block holds the voice start
    return float(e.mean()), float(e.max()), float(est[0])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--old", required=True)
    ap.add_argument("--new", required=True)
    ap.add_argument("--devcost", required=True)
    ap.add_argument("--engines", default="ju6,cstype")
    a = ap.parse_args()
    sys.path.insert(0, a.devcost)
    import devcost  # noqa: E402
    model = devcost.load_model()
    tc = os.environ["TOOLCHAIN"]
    harness = os.path.join(tempfile.mkdtemp(prefix="velcpu"), "harness.plg")
    R.build_harness(tc, harness)
    live = {"ju6": ["Velocity"], "cstype": ["Init->Level", "Vel Bril"]}
    for eid in a.engines.split(","):
        old = R.Run(os.path.join(a.old, eid + ".plg"), harness, BASE)
        nA = R.Run(os.path.join(a.new, eid + ".plg"), harness, BASE, note_vel=False)
        nB = R.Run(os.path.join(a.new, eid + ".plg"), harness, BASE, note_vel=True)
        on = [(nB.pidx(n), 1.0) for n in live[eid]]
        rows = [("old (pinned) defaults", old, [], None), ("new, old host (NULL query) defaults", nA, [], None),
                ("new, 2.1.0 host (query) defaults", nB, [], None), ("new, 2.1.0 host, params on, vel 0.3", nB, on, [0.3] * 4),
                ("old (pinned), same params as on, vel 0.3", old, [(old.pidx(n), 1.0) for n in live[eid] if n in [p[0] for p in old.params]], [0.3] * 4)]
        print("== %s: 4 voices, %d blocks, emulated cycles per block (block = 522,240 cycles)" % (eid, BLOCKS))
        for name, run, over, vel in rows:
            mean, worst, first = blockstats(run, over, vel)
            us = model.predict("engine_voice", mean)[0] / devcost.US
            usw = model.predict("engine_voice", worst)[0] / devcost.US
            print("%-44s mean %10.0f (%5.2f %% of block)  worst %10.0f  note-on block %10.0f  devcost mean %7.1f us, worst %7.1f us  %s" % (
                name, mean, 100 * mean / devcost.BLOCK, worst, first, us, usw, model.label("engine_voice")), flush=True)


if __name__ == "__main__":
    main()
