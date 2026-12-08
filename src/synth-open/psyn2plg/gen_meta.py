#!/usr/bin/env python3
"""psyn2plg metadata generator: compiles a tracker-ce CustomSynthVoice engine source for the host with -DPSYN2PLG_GEN, runs its
createMetadata and initDefaultMacros and writes the static plug_synth tables (<out>, a C++ header the engine definition includes).

  gen_meta.py SRC --count N --out META.h [--prefix kOxide] [--cxx c++]     write the header
  gen_meta.py SRC --count N --out META.h --check                          exit 1 when the committed header differs

Needs a C++20 host compiler (clang or gcc). The plugin build itself never runs this: the header is committed next to the engine."""
import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src")
    ap.add_argument("--count", type=int, required=True, help="the engine's parameter count (PSYN2PLG_PARAM_COUNT)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--prefix", default="k")
    ap.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="psyn2plg") as tmp:
        exe = os.path.join(tmp, "gen")
        cmd = [a.cxx, "-std=c++20", "-O0", "-w", "-DPSYN2PLG_GEN", "-DPSYN2PLG_PARAM_COUNT=%d" % a.count, "-I", os.path.join(HERE, "include"),
               "-I", HERE, a.src, "-o", exe]
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if r.returncode:
            sys.exit("gen_meta.py: host compile failed\n" + r.stderr)
        r = subprocess.run([exe, a.prefix], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        sys.stderr.write(r.stderr)
        if r.returncode:
            sys.exit("gen_meta.py: the generator reported errors")
    if a.check:
        old = open(a.out).read() if os.path.exists(a.out) else ""
        if old != r.stdout:
            sys.exit("gen_meta.py: %s is out of date, run without --check" % a.out)
        print("gen_meta.py: %s is current" % a.out)
        return 0
    with open(a.out, "w") as f:
        f.write(r.stdout)
    print("gen_meta.py: wrote %s" % a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
