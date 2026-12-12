#!/usr/bin/env python3
"""Build our SHARC program (src/dsp) into the card's DSPPROG.BIN.

    python3 tools/sharc/build_dsp.py [--toolchain DIR] [--out DIR]

The SHARC C compiler comes from github.com/va3bpf/sharc-toolchain. Unless
--toolchain or $SHARC_TOOLCHAIN names a built one, the script clones it at
a fixed commit into ~/.cache/open705/sharc-toolchain-REV and builds it
(`./build.sh --c-only`, about half a minute) the first time; every copy of
the repository on the machine then uses that one. That needs Linux (x86-64) with git, gcc
with 32-bit support, g++, make and python3; on Debian or Ubuntu:

    sudo apt install build-essential gcc-multilib git python3

It runs on Linux. build.py at the top of the repository runs it with the
rest of the build, and on Windows runs the whole build in WSL.

One program for every mode: the analog modes' receivers and modulators,
and the digital voice modes' front end (armlink.c; their protocols and
vocoders run on the ARM, src/modes). The memory map is src/dsp/ic705.ach.

Steps: every .c of src/dsp compiled (g21k's C89), linked into dsp.exe,
its symbols dumped (the toolchain's runtime/tools/coff21k.py), then the
program put behind the boot kernel (src/dsp/kernel.s) as the SHARC boots
it (tools/sharc/sharc_boot.py).

Out, in src/build/dsp unless --out says otherwise:
  DSPPROG.BIN  for the card's \\IC-705\\DSPPROG.BIN
  dsp.dump     the program's symbols (for tools/sharc/test_dsp_boot.py)
  obj/         the objects and dsp.exe
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / "src" / "dsp"

TOOLCHAIN_URL = "https://github.com/va3bpf/sharc-toolchain.git"
TOOLCHAIN_REV = "0e55aca69568d8dfb5d52cb4c954e60b5a975e47"   # main, as published
# built once per machine, shared by every copy of the repository
TOOLCHAIN_DIR = Path.home() / ".cache" / "open705" / f"sharc-toolchain-{TOOLCHAIN_REV[:12]}"

CFLAGS = ["-mADSP21478", "-O2"]
LDFLAGS = ["-a", "ic705.ach", "-mstack-size=0xf00", "-mheap-size=0x10"]


def run(cmd, cwd=None, stdout=None):
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, stdout=stdout)
    if r.returncode:
        sys.exit(f"build_dsp: failed ({r.returncode})")


def built(tc):
    return (tc / "sharc-cc").exists() and (tc / "runtime" / "lib" / "21478").is_dir()


def get_toolchain(arg):
    """A built toolchain: --toolchain DIR, $SHARC_TOOLCHAIN, or our own
    clone in ~/.cache/open705, made the first time."""
    arg = arg or os.environ.get("SHARC_TOOLCHAIN")
    if arg:
        tc = Path(arg).expanduser().resolve()
        if not built(tc):
            sys.exit(f"build_dsp: {tc} is not a built sharc-toolchain (./build.sh --c-only there)")
        return tc
    tc = TOOLCHAIN_DIR
    if not (tc / ".git").exists():
        tc.mkdir(parents=True, exist_ok=True)
        run(["git", "init", "-q"], tc)
        run(["git", "remote", "add", "origin", TOOLCHAIN_URL], tc)
    head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=tc, capture_output=True, text=True).stdout.strip()
    if head != TOOLCHAIN_REV:
        run(["git", "fetch", "-q", "--depth", "1", "origin", TOOLCHAIN_REV], tc)
        run(["git", "-c", "advice.detachedHead=false", "checkout", "-q", "-f", TOOLCHAIN_REV], tc)
        (tc / ".built").unlink(missing_ok=True)
    if not (tc / ".built").exists():
        run(["sh", "build.sh", "--c-only"], tc)
        (tc / ".built").write_text(TOOLCHAIN_REV + "\n")
    return tc


def build(tc, out):
    cc = tc / "sharc-cc"
    obj = out / "obj"
    # the sources are compiled in obj/, as copies: sharc-cc writes its
    # objects into the current directory
    if obj.exists():
        shutil.rmtree(obj)
    obj.mkdir(parents=True)
    sources = sorted(SRC.glob("*.c"))
    for f in sources + sorted(SRC.glob("*.h")) + [SRC / "ic705.ach"]:
        shutil.copy2(f, obj)

    run(["sh", cc, *CFLAGS, "-c", *[f.name for f in sources]], obj)
    run(["sh", cc, *CFLAGS, *LDFLAGS, *[f.stem + ".o" for f in sources], "-o", "dsp.exe"], obj)
    with open(out / "dsp.dump", "w") as dump:
        run([sys.executable, tc / "runtime" / "tools" / "coff21k.py", "dump", "dsp.exe"], obj, dump)
    run([sys.executable, REPO / "tools" / "sharc" / "sharc_boot.py",
         out / "DSPPROG.BIN", SRC / "kernel.s", out / "dsp.dump"], REPO)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--toolchain", help="a built sharc-toolchain to use instead of our own clone")
    ap.add_argument("--out", type=Path, default=REPO / "src" / "build" / "dsp",
                    help="where DSPPROG.BIN goes (default src/build/dsp)")
    args = ap.parse_args()
    args.out = args.out.resolve()
    if os.name == "nt":
        sys.exit("build_dsp: runs on Linux; on Windows use build.py, which builds in WSL")
    build(get_toolchain(args.toolchain), args.out)


if __name__ == "__main__":
    main()
