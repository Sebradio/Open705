"""The SHARC simulator and disassembler the tests here use: sharc_sim.py,
sharc_dis.py and sharc_ldr.py from github.com/nemanjan00/ic-705 (its
tools/). That repository has no licence, so they are not copied into
Open705: tools() clones it at a fixed commit into .upstream/reference
(gitignored) the first time, and puts its tools/ on sys.path."""
import os
import subprocess
import sys

URL = "https://github.com/nemanjan00/ic-705.git"
REV = "66290787f8e2345270539755c9035c6a240bcb9a"
HERE = os.path.dirname(os.path.abspath(__file__))
DIR = os.path.join(HERE, '..', '..', '.upstream', 'reference')


def _git(*args):
    subprocess.run(["git", *args], cwd=DIR, check=True)


def tools():
    """The simulator's tools/ directory, fetched if missing; on sys.path."""
    path = os.path.join(DIR, 'tools')
    if not os.path.exists(os.path.join(path, 'sharc_sim.py')):
        print(f"fetching the SHARC simulator: {URL} at {REV[:7]}", file=sys.stderr)
        os.makedirs(DIR, exist_ok=True)
        if not os.path.isdir(os.path.join(DIR, '.git')):
            _git("init", "-q")
        _git("fetch", "-q", "--depth", "1", URL, REV)
        _git("-c", "advice.detachedHead=false", "checkout", "-q", "FETCH_HEAD")
    if path not in sys.path:
        sys.path.insert(0, path)
    return path
