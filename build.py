#!/usr/bin/env python3
"""Build everything Open705 puts on the SD card, compilers included.

    python3 build.py [--test] [--system-gcc] [--distro NAME]

Fetches what it needs the first time, into src/third_party/ (not in git):

  - the ARM compiler: Arm's GNU Arm Embedded Toolchain 9-2020-q2-update,
    the version the radio is tested with, checked by its SHA-256 (one of
    that version on the PATH is used instead; the download is kept in
    ~/.cache/open705);
  - FreeRTOS and LVGL (src/Makefile does that);
  - the SHARC compiler, github.com/va3bpf/sharc-toolchain, cloned at a
    fixed commit and built (tools/sharc/build_dsp.py).

Then builds BOOT.BIN and APP.BIN (src/Makefile) and DSPPROG.BIN, and puts
them in build/card/IC-705/, ready to copy to the card. With an official
package in firmware/ (705E140.dat, see docs/install.md) it also makes
FPGA.BIN and the patched package 705SDB40.dat (build/card/IC-705/Firmware/).

Runs on Linux (x86-64 or aarch64) with git, make, gcc with 32-bit
support, g++, curl or wget and python3; on Debian or Ubuntu:

    sudo apt install build-essential gcc-multilib git curl python3

On Windows it runs in WSL. It never builds on the Windows drive (slow, and
WSL's access to it can drop): it copies the repository's files to WSL's own
disk (~/open705), builds there and copies build/card/ and src/build/ back.

  --test        also run the host tests (make -C src test)
  --system-gcc  use the arm-none-eabi-gcc on the PATH instead of fetching one
  --distro      Windows: the WSL distribution (default: WSL's default)
"""
import argparse
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

REPO = Path(__file__).resolve().parent
THIRD = REPO / "src" / "third_party"
CARD = REPO / "build" / "card" / "IC-705"

GCC_NAME = "gcc-arm-none-eabi-9-2020-q2-update"
GCC_URL = "https://developer.arm.com/-/media/Files/downloads/gnu-rm/9-2020q2/" + GCC_NAME + "-{}.tar.bz2"
GCC_SHA256 = {
    "x86_64": ("x86_64-linux", "5adc2ee03904571c2de79d5cfc0f7fe2a5c5f54f44da5b645c17ee57b217f11f"),
    "aarch64": ("aarch64-linux", "1f4165c25e2cff80e29870f409862487ba470afd436e245ba3c743108e17b8ac"),
}

# kept in the WSL copy between builds: fetched and built things
WSL_KEEP = ("src/third_party", "src/build", "build", "firmware")


def run(cmd, cwd=None, env=None):
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, env=env)
    if r.returncode:
        sys.exit(f"build: failed ({r.returncode})")


# ------------------------------------------------------------ Linux: the build

def download(url, dest):
    """url into dest, with a progress line; a .part file until it is whole."""
    print(f"+ download {url}", flush=True)
    part = dest.with_name(dest.name + ".part")
    with urllib.request.urlopen(url) as r, open(part, "wb") as f:
        total = int(r.headers.get("Content-Length") or 0)
        done = 0
        while True:
            block = r.read(1 << 20)
            if not block:
                break
            f.write(block)
            done += len(block)
            if total:
                print(f"\r  {done >> 20} of {total >> 20} MB", end="", flush=True)
    print(flush=True)
    part.rename(dest)


def arm_gcc():
    """The bin/ directory of the pinned ARM compiler: one already on the PATH
    when it is that version, else our own, fetched the first time. The
    download is kept in ~/.cache/open705, for other copies of the repo."""
    home = THIRD / GCC_NAME
    if (home / "bin" / "arm-none-eabi-gcc").exists():
        return home / "bin"
    on_path = shutil.which("arm-none-eabi-gcc")
    if on_path:
        v = subprocess.run([on_path, "--version"], capture_output=True, text=True).stdout
        if "9-2020-q2-update" in v:
            print(f"+ using {on_path} (9-2020-q2-update)", flush=True)
            return Path(on_path).parent
    machine = platform.machine()
    if machine not in GCC_SHA256:
        sys.exit(f"build: no ARM compiler download for {machine}; install arm-none-eabi-gcc "
                 "and use --system-gcc")
    arch, sha = GCC_SHA256[machine]
    cache = Path.home() / ".cache" / "open705"
    cache.mkdir(parents=True, exist_ok=True)
    tar = cache / f"{GCC_NAME}-{arch}.tar.bz2"
    if not tar.exists():
        download(GCC_URL.format(arch), tar)
    h = hashlib.sha256()
    with open(tar, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    if h.hexdigest() != sha:
        tar.unlink()
        sys.exit(f"build: {tar.name}: SHA-256 {h.hexdigest()}, expected {sha}; deleted, run again")
    print(f"+ unpack {tar.name}", flush=True)
    THIRD.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tar) as t:
        t.extractall(THIRD)
    return home / "bin"


def find_package():
    """The official package in firmware/: 705E140.dat (or another 1.40/1.41)."""
    found = sorted((REPO / "firmware").glob("705[EJ]14[01].dat"))
    return found[0] if found else None


def build_linux(args):
    env = dict(os.environ)
    if not args.system_gcc:
        env["PATH"] = f"{arm_gcc()}{os.pathsep}{env['PATH']}"
    elif not shutil.which("arm-none-eabi-gcc"):
        sys.exit("build: --system-gcc, but no arm-none-eabi-gcc on the PATH")
    jobs = str(os.cpu_count() or 1)

    run(["make", "-C", REPO / "src", "-j" + jobs, "all"], env=env)
    if args.test:
        run(["make", "-C", REPO / "src", "test"], env=env)

    sys.path.insert(0, str(REPO / "tools" / "sharc"))
    import build_dsp
    build_dsp.build(build_dsp.get_toolchain(None), REPO / "src" / "build" / "dsp")

    if CARD.exists():
        shutil.rmtree(CARD)
    CARD.mkdir(parents=True)
    for f in ("BOOT.BIN", "app/APP.BIN", "dsp/DSPPROG.BIN"):
        shutil.copy2(REPO / "src" / "build" / f, CARD)

    package = find_package()
    if package:
        run(["sh", REPO / "hook" / "build.sh", package.relative_to(REPO)], cwd=REPO, env=env)
        (CARD / "Firmware").mkdir()
        shutil.copy2(REPO / "hook" / "705SDB40.dat", CARD / "Firmware")
        with tempfile.TemporaryDirectory() as d:
            run([sys.executable, REPO / "decoder" / "ic705_decode.py", package, Path(d) / "dec"])
            run([sys.executable, REPO / "tools" / "dsp_split.py", Path(d) / "dec" / "dsp.image.bin",
                 Path(d) / "split"])
            shutil.copy2(Path(d) / "split" / "FPGA.BIN", CARD)

    print("\nbuild/card/IC-705/:")
    for f in sorted(CARD.rglob("*")):
        if f.is_file():
            print(f"  {f.relative_to(CARD)}  {f.stat().st_size} bytes")
    if not package:
        print("  (no firmware/705E140.dat: FPGA.BIN and 705SDB40.dat not made; see docs/install.md)")


# ------------------------------------------------------------ Windows: in WSL

def wsl_run(wsl, script, capture=False):
    r = subprocess.run(wsl + ["--cd", "~", "-e", "bash", "-c", script],
                       capture_output=capture, text=capture)
    return r


def mirror(src_files, dst):
    """Copy the listed files into dst where they differ; remove dst's other
    files, except in what WSL_KEEP names."""
    want = set(src_files)
    for rel in src_files:
        s, d = REPO / rel, dst / rel
        st = s.stat()
        if d.exists():
            dt = d.stat()
            if dt.st_size == st.st_size and int(dt.st_mtime) == int(st.st_mtime):
                continue
        d.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(s, d)
    for d in sorted(dst.rglob("*"), reverse=True):
        rel = d.relative_to(dst).as_posix()
        if any(rel == k or rel.startswith(k + "/") for k in WSL_KEEP) or rel.startswith(".git"):
            continue
        if d.is_file() and rel not in want:
            d.unlink()
        elif d.is_dir() and not any(d.iterdir()):
            d.rmdir()


def build_windows(args):
    wsl = ["wsl"] + (["-d", args.distro] if args.distro else [])
    r = wsl_run(wsl, "echo $HOME; echo $WSL_DISTRO_NAME", capture=True)
    if r.returncode or len(r.stdout.split()) < 2:
        sys.exit("build: needs WSL on Windows (wsl --install), with the packages build.py names")
    home, distro = r.stdout.split()[:2]
    root = Path(f"\\\\wsl.localhost\\{distro}" + home.replace("/", "\\")) / "open705"

    files = subprocess.run(["git", "ls-files", "-co", "--exclude-standard"], cwd=REPO,
                           capture_output=True, text=True, check=True).stdout.splitlines()
    files = [f for f in files if (REPO / f).is_file()]
    files += [f.relative_to(REPO).as_posix() for f in (REPO / "firmware").glob("*.dat")]
    print(f"+ copy {len(files)} files to {root}", flush=True)
    root.mkdir(exist_ok=True)
    mirror(files, root)

    opts = (" --test" if args.test else "") + (" --system-gcc" if args.system_gcc else "")
    print(f"+ wsl: python3 build.py{opts}", flush=True)
    if wsl_run(wsl, f"cd ~/open705 && python3 build.py{opts}").returncode:
        sys.exit("build: failed in WSL")

    for sub in ("build/card", "src/build"):
        src, dst = root / sub, REPO / sub
        for f in src.rglob("*"):
            if f.is_file() and (sub == "build/card" or f.suffix in (".BIN", ".dump")):
                t = dst / f.relative_to(src)
                t.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(f, t)
    print(f"\ncopied back: {REPO / 'build' / 'card'}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--test", action="store_true", help="also run the host tests")
    ap.add_argument("--system-gcc", action="store_true", help="use arm-none-eabi-gcc from the PATH")
    ap.add_argument("--distro", help="Windows: the WSL distribution")
    args = ap.parse_args()
    if os.name == "nt":
        build_windows(args)
    else:
        build_linux(args)


if __name__ == "__main__":
    main()
