#!/usr/bin/env python3
"""The migrated velocity parameters answer to the real note velocity (PLUG_EXT_NOTE) and only then.

    TOOLCHAIN=... python3 tools/vel_response_check.py --new DIR [--out DIR_FOR_WAVS]

One voice, note C4 (60), 96 blocks. For every parameter: render at note velocity 0.3 and 1.0, the parameter off (default) and on, on a
2.1.0 host (query answers the velocity) and on an old host (NULL query). The harness applies the velocity as Volume gain like the
framework, so the RMS of "off" already follows the velocity: the delta of "on" against "off" at the same velocity is what the
parameter adds. Level = RMS of the whole note in dB. Brightness = spectral centroid (Hz) of the first 40 blocks (the attack, where the
filter contour starts) of the mono sum. PASS = |delta| over the threshold on a 2.1.0 host at 0.3 and 0 (bit equal) at velocity 1.0 and
on an old host.
"""
import argparse
import os
import sys
import tempfile
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import numpy as np  # noqa: E402
import emu_render as R  # noqa: E402

BASE = 0x1FFF6000
BLOCKS, OFF = 96, 72


def measure(f):
    mono = (f[:, 0, :] + f[:, 1, :]).reshape(-1) * 0.5
    rms = float(np.sqrt(np.mean(mono ** 2)))
    att = mono[: 40 * 128] * np.hanning(40 * 128)
    sp = np.abs(np.fft.rfft(att))
    fr = np.fft.rfftfreq(len(att), 1.0 / 44117.647)
    cen = float((sp * fr).sum() / max(sp.sum(), 1e-12))
    return 20 * np.log10(max(rms, 1e-9)), cen, mono


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--new", required=True)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    tc = os.environ["TOOLCHAIN"]
    harness = os.path.join(tempfile.mkdtemp(prefix="velresp"), "harness.plg")
    R.build_harness(tc, harness)
    fails = 0
    # (engine, parameter, extra patch overrides by name, what it adds)
    cases = [("ju6", "Velocity", {}, "cutoff contour depth (brightness)"),
             ("ju6", "Velocity", {"Env": 1.0, "Cutoff": 600.0}, "cutoff contour depth, Env 1 Cutoff 600 Hz"),
             ("cstype", "Init->Level", {}, "level"),
             ("cstype", "Vel Bril", {}, "attack brightness"),
             ("cstype", "Init->Bril", {}, "must stay dead: Init->Bril keeps reading SynthNote.velocity (1.0)")]
    for eid, par, extra, what in cases:
        print("== %s %s (%s)" % (eid, par, what))
        runs = {"query": R.Run(os.path.join(a.new, eid + ".plg"), harness, BASE, note_vel=True),
                "oldhost": R.Run(os.path.join(a.new, eid + ".plg"), harness, BASE, note_vel=False)}
        for host, run in runs.items():
            ex = [(run.pidx(n), v) for n, v in extra.items()]
            ip = run.pidx(par)
            res = {}
            for vel in (0.3, 1.0):
                for on in (0.0, 1.0):
                    f, _, _ = run.run(BLOCKS, 1, [60], OFF, ex + [(ip, on)], vel=[vel])
                    res[(vel, on)] = (measure(f), f)
                    if a.out:
                        os.makedirs(a.out, exist_ok=True)
                        m = measure(f)[2]
                        w = wave.open(os.path.join(a.out, "%s_%s_%s_%s_vel%d.wav" % (eid, par.replace("->", "-").replace(" ", ""), "on" if on else "off", host, int(vel * 100))), "wb")
                        w.setnchannels(1)
                        w.setsampwidth(2)
                        w.setframerate(44100)
                        w.writeframes((np.clip(m, -1, 1) * 32767).astype("<i2").tobytes())
                        w.close()
            for vel in (0.3, 1.0):
                (l0, c0, _), f0 = res[(vel, 0.0)]
                (l1, c1, _), f1 = res[(vel, 1.0)]
                eq = np.array_equal(f0.view(np.uint32), f1.view(np.uint32))
                print("  %-8s vel %.1f  off: %7.2f dB %7.1f Hz   on: %7.2f dB %7.1f Hz   delta %+6.2f dB %+8.1f Hz   %s" % (
                    host, vel, l0, c0, l1, c1, l1 - l0, c1 - c0, "bit equal" if eq else "differs"))
            d_l = abs(res[(0.3, 1.0)][0][0] - res[(0.3, 0.0)][0][0])
            d_c = abs(res[(0.3, 1.0)][0][1] - res[(0.3, 0.0)][0][1])
            e1 = np.array_equal(res[(1.0, 0.0)][1].view(np.uint32), res[(1.0, 1.0)][1].view(np.uint32))
            e03 = np.array_equal(res[(0.3, 0.0)][1].view(np.uint32), res[(0.3, 1.0)][1].view(np.uint32))
            if par == "Init->Bril":
                ok = e03 and e1   # dead on both hosts, bit equal everywhere
            elif host == "query":
                ok = (d_l > 0.5 or d_c > 20.0) and e1 is not None   # a measurable response at 0.3
            else:
                ok = e03 and e1   # old host: nothing changes (Velocity/level read 1.0 as before)
            fails += not ok
            print("  -> %s on the %s host: %s" % (par, host, "PASS" if ok else "FAIL"))
    print("RESPONSE RESULT: %s (%d failures)" % ("GREEN" if not fails else "RED", fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
