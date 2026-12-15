#!/usr/bin/env python3
r"""Verilog to FPGA.BIN in one command (docs/fpga/PLAN.md, step 0).

    python fpga\build.py listen

compiles the top module fpga/rtl/<design>.sv (SystemVerilog) with Quartus
in WSL and writes
fpga/build/<design>/FPGA.BIN, the bitstream as our loader takes it
(docs/fpga/TOOLS.md, "Bitstream for our loader"). It runs on Windows:
fpga\ is copied to ~/fpga/src in WSL and Quartus runs on that copy in
~/fpga/build/<design>, never from E:.

The top module's ports name the pins. A port is either a net of
fpga/pins.csv (FRM, DSPCS, ...) or X_<ball> for a pin with no net name
(X_T8). Before Quartus runs, every port is checked against the pin table:
an output only on a pin the table marks "out" or "bidir" (a shared line:
the design must let go of it in time) or "trial" (its use still being
found out: driven at the least current, 2 mA, which the fit report must
show), nothing on power, unused or
configuration pins. Every pin the design does not use stays an input with
a weak pull-up.

Also used: fpga/quartus/<design>.sdc, the timing constraints, which every
design must have. Timing that is not met is reported, not refused (listen
asks for more than it can do on purpose, to show its Fmax).
To try it on the radio, put it on the card as FPGATEST.BIN:

    python tools\ic705_update.py fpga\build\listen\FPGA.BIN=FPGATEST.BIN
"""
import csv
import re
import subprocess
import sys
from pathlib import Path

FPGA = Path(__file__).resolve().parent
DISTRO = "Ubuntu-22.04"
FAMILY = "Cyclone 10 LP"
DEVICE = "10CL025ZU256I8G"
FPGA_MAX = 0x80000                      # src/drivers/dsp.c: what the loader sends at most

# pins a design must never use: configuration and JTAG (by their pin name)
DEDICATED = re.compile(r"^(DCLK|DATA0|nCONFIG|nSTATUS|CONF_DONE|nCE|MSEL\d|TCK|TDI|TMS|TDO)$")
IO_STANDARD = {"1.8": "1.8 V", "3.3": "3.3-V LVCMOS", "3.3?": "3.3-V LVCMOS"}
# pins.csv's "trial" pins: driven only at the least current, so that if the
# other end drives too, a few mA flow and nothing is harmed
TRIAL_DRIVE = "2MA"


def wsl(cmd, **kw):
    return subprocess.run(["wsl", "-d", DISTRO, "--cd", "~", "--", "bash", "-c", cmd], **kw)


def wsl_home():
    home = wsl("echo $HOME", capture_output=True, text=True, check=True).stdout.strip()
    return home, Path(rf"\\wsl.localhost\{DISTRO}" + home.replace("/", "\\"))


def ports_of(path, top):
    """The ports of module @top in @path: [(direction, name)]. ANSI-style
    headers with one-bit ports only."""
    text = re.sub(r"//[^\n]*|/\*.*?\*/", "", path.read_text(), flags=re.S)
    m = re.search(r"\bmodule\s+%s\b\s*(?:#\s*\(.*?\)\s*)?\((.*?)\)\s*;" % re.escape(top), text, re.S)
    if not m:
        sys.exit(f"{path}: no module {top}")
    ports, direction = [], None
    for item in m.group(1).split(","):
        words = item.split()
        if not words:
            continue
        if words[0] in ("input", "output", "inout"):
            direction = words[0]
            words = words[1:]
        words = [w for w in words if w not in ("wire", "reg", "logic", "signed")]
        if len(words) != 1 or not re.fullmatch(r"\w+", words[0]) or not direction:
            sys.exit(f"{path}: port '{item.strip()}': only one-bit ports, one name each")
        ports.append((direction, words[0]))
    return ports


def place(ports):
    """Each port's row of pins.csv; stops on a port the table does not allow."""
    rows = list(csv.DictReader(open(FPGA / "pins.csv", newline="")))
    by_ball = {r["ball"]: r for r in rows}
    by_net = {}
    for r in rows:
        if r["net"] and r["net"] != "?":
            by_net.setdefault(r["net"], []).append(r)
    placed, bad = [], []
    for direction, name in ports:
        if name.startswith("X_"):
            r = by_ball.get(name[2:])
            if r and r["net"] not in ("", "?"):
                bad.append(f"{name}: ball {r['ball']} has a net, {r['net']}: use that name")
                continue
        else:
            found = by_net.get(name, [])
            if len(found) > 1:          # RBT_CK, RBT_DI: also on DCLK, DATA0
                found = [r for r in found if not DEDICATED.match(r["pin"])]
            if len(found) != 1:
                bad.append(f"{name}: {'no' if not found else 'more than one'} ball with that net")
                continue
            r = found[0]
        if not r:
            bad.append(f"{name}: no such ball")
        elif r["dir"] in ("power", "nc") or DEDICATED.match(r["pin"]):
            bad.append(f"{name}: ball {r['ball']} is {r['dir']} {r['pin']}, not for a design")
        elif direction != "input" and r["dir"] not in ("out", "bidir", "trial"):
            bad.append(f"{name}: {direction} on ball {r['ball']}, which the pin table has as "
                       f"'{r['dir']}': only 'out', 'bidir' and 'trial' pins may be driven")
        elif r["vccio"] not in IO_STANDARD:
            bad.append(f"{name}: ball {r['ball']}, bank voltage '{r['vccio']}' unknown")
        else:
            placed.append((direction, name, r))
    if bad:
        sys.exit("pin check failed:\n  " + "\n  ".join(bad))
    return placed


def project_tcl(design, placed, sources, sdc):
    t = [f"project_new {design} -overwrite",
         f'set_global_assignment -name FAMILY "{FAMILY}"',
         f"set_global_assignment -name DEVICE {DEVICE}",
         f"set_global_assignment -name TOP_LEVEL_ENTITY {design}",
         'set_global_assignment -name CYCLONEII_CONFIGURATION_SCHEME "PASSIVE SERIAL"',
         # unused pins: inputs, weak pull-up (PLAN.md, rules)
         'set_global_assignment -name RESERVE_ALL_UNUSED_PINS_WEAK_PULLUP '
         '"AS INPUT TRI-STATED WITH WEAK PULL-UP"',
         # INIT_DONE's ball, G16, is NASBS (TX ALC): never drive it as INIT_DONE
         "set_global_assignment -name ENABLE_INIT_DONE_OUTPUT OFF",
         # nCEO (F16) is not connected: an ordinary unused pin
         'set_global_assignment -name CYCLONEII_RESERVE_NCEO_AFTER_CONFIGURATION "USE AS REGULAR IO"',
         # the configuration pins after configuration. Quartus's default
         # for DCLK is "as output driving ground", but DCLK (H1) is
         # RBT_CK, which the ARM drives as RSPI4's clock to the image flash.
        # As a regular pin it is unused, so an input with a weak pull-up
         'set_global_assignment -name RESERVE_DCLK_AFTER_CONFIGURATION "USE AS REGULAR IO"',
         'set_global_assignment -name RESERVE_DATA0_AFTER_CONFIGURATION "AS INPUT TRI-STATED"',
         'set_global_assignment -name RESERVE_DATA1_AFTER_CONFIGURATION "AS INPUT TRI-STATED"',
         'set_global_assignment -name RESERVE_FLASH_NCE_AFTER_CONFIGURATION "AS INPUT TRI-STATED"']
    for s in sources:
        t.append(f"set_global_assignment -name SYSTEMVERILOG_FILE {s}")
    if sdc:
        t.append(f"set_global_assignment -name SDC_FILE {sdc}")
    for direction, name, r in placed:
        t.append(f"set_location_assignment PIN_{r['ball']} -to {name}")
        t.append(f'set_instance_assignment -name IO_STANDARD "{IO_STANDARD[r["vccio"]]}" -to {name}')
        if r["dir"] == "trial":         # driven while its use is found out: as weakly as can be
            t.append(f'set_instance_assignment -name CURRENT_STRENGTH_NEW "{TRIAL_DRIVE}" -to {name}')
    t.append("project_close")
    return "\n".join(t) + "\n"


def table(rpt, title):
    """The rows of a fit report table: lists of cells."""
    lines = rpt.splitlines()
    for i, line in enumerate(lines):
        if re.match(r"; %s\s*;" % re.escape(title), line):
            rows = []
            for row in lines[i + 4:]:           # title, rule, header, rule
                if row.startswith("+"):
                    break
                rows.append([c.strip() for c in row.strip().strip(";").split(";")])
            return rows
    return []


def header_of(rpt, title):
    """The column names of a fit report table."""
    lines = rpt.splitlines()
    for i, line in enumerate(lines):
        if re.match(r"; %s\s*;" % re.escape(title), line):
            return [c.strip() for c in lines[i + 2].strip().strip(";").split(";")]
    return []


def check_fit(rpt, placed):
    """What Quartus actually did with the pins, against what was asked: every
    driven pin is one of the design's outputs, on its ball. Problems, if any."""
    bad = []
    want = {n: r["ball"] for d, n, r in placed}
    outputs = {n for d, n, r in placed if d != "input"}
    trial = {n for d, n, r in placed if r["dir"] == "trial"}
    for title in ("Input Pins", "Output Pins", "Bidir Pins"):
        rows = table(rpt, title)
        header = header_of(rpt, title)
        for row in rows:
            name, ball = row[0], row[1]
            if want.get(name) != ball:
                bad.append(f"{title}: {name} on {ball}, asked for {want.get(name)}")
            if title != "Input Pins" and name not in outputs:
                bad.append(f"{title}: {name} on {ball} is driven, but the design has it as an input")
            if name in trial and title != "Input Pins":
                strength = row[header.index("Current Strength")] if "Current Strength" in header else "?"
                if strength.lower() != TRIAL_DRIVE.lower():
                    bad.append(f"{name} ({ball}) is a trial pin, but drives {strength}, not {TRIAL_DRIVE}")
    for row in table(rpt, "Dual Purpose and Dedicated Pins"):
        if "output" in row[2].lower():
            bad.append(f"{row[0]} ({row[1]}): {row[2]} after configuration")
    if not re.search(r"; Reserve all unused pins\s*; As input tri-stated with weak pull-up", rpt):
        bad.append("unused pins are not inputs with weak pull-ups")
    return bad


def summary(out):
    """The lines worth reading from Quartus's reports."""
    fit = out / f"{DESIGN}.fit.summary"
    if fit.exists():
        for line in fit.read_text().splitlines():
            if re.match(r"\s*(Total logic elements|Total registers|Total pins|Total PLLs)", line):
                print(" ", line.strip())
    sta = out / f"{DESIGN}.sta.rpt"
    if sta.exists():
        lines = sta.read_text().splitlines()
        for i, line in enumerate(lines):
            if re.match(r"; Slow \d+mV 100C Model Fmax Summary", line):
                rows = []
                for row in lines[i + 1:]:
                    m = re.match(r";\s*([\d.]+) MHz\s*;\s*([\d.]+) MHz\s*;\s*(\S+)\s*;", row)
                    if m:
                        rows.append((float(m.group(2)), m.group(3)))
                    elif not row.strip():
                        break
                print("  Fmax, slow corner (100 C), the lowest:")
                for mhz, clock in sorted(rows)[:4]:
                    print(f"    {mhz:7.1f} MHz  {clock}")
                break


def main():
    global DESIGN
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    DESIGN = design = sys.argv[1]
    top = FPGA / "rtl" / f"{design}.sv"
    if not top.exists():
        sys.exit(f"no {top}")
    placed = place(ports_of(top, design))
    print(f"{design}: {len(placed)} pins checked against pins.csv; outputs: "
          + (", ".join(f"{n} ({r['ball']})" for d, n, r in placed if d != "input") or "none"))

    home, unc = wsl_home()
    subprocess.run(["robocopy", str(FPGA), str(unc / "fpga" / "src"), "/MIR", "/XD", "build", "tools",
                    "/NJH", "/NJS", "/NP", "/NFL", "/NDL"], check=False,
                   stdout=subprocess.DEVNULL)
    sources = [f"{home}/fpga/src/rtl/{p.name}" for p in sorted((FPGA / "rtl").glob("*.sv"))]
    sdc = FPGA / "quartus" / f"{design}.sdc"
    if not sdc.exists():                # without one Quartus guesses every clock
        sys.exit(f"no {sdc}: every design needs its timing constraints")
    sdc = f"{home}/fpga/src/quartus/{sdc.name}"

    build = f"{home}/fpga/build/{design}"
    wsl(f"rm -rf {build} && mkdir -p {build}", check=True)
    win_build = unc / "fpga" / "build" / design
    (win_build / "project.tcl").write_text(project_tcl(design, placed, sources, sdc), newline="\n")
    script = f"""set -e
. ~/fpga/env.sh
cd {build}
cp ~/fpga/src/rtl/*.hex . 2>/dev/null || true   # ROM tables ($readmemh reads them from here)
quartus_sh -t project.tcl > project.log
quartus_sh --flow compile {design} > compile.log || {{ grep -E "^Error" compile.log | head -20; exit 1; }}
sof=$(ls output_files/{design}.sof {design}.sof 2>/dev/null | head -1)
quartus_cpf -c -o bitstream_compression=on $sof {design}.rbf > cpf.log
grep -E "Full Compilation was successful" compile.log
"""
    (win_build / "build.sh").write_text(script, newline="\n")
    if wsl(f"bash {build}/build.sh").returncode:
        sys.exit(f"Quartus failed: {build}/compile.log in WSL")

    fit = next(p for p in (win_build / "output_files" / f"{design}.fit.rpt",
                           win_build / f"{design}.fit.rpt") if p.exists())
    bad = check_fit(fit.read_text(), placed)
    if bad:
        sys.exit("the fitted design does not match the pin check; no FPGA.BIN:\n  " + "\n  ".join(bad))

    rbf = (win_build / f"{design}.rbf").read_bytes()
    out = FPGA / "build" / design
    out.mkdir(parents=True, exist_ok=True)
    # our loader sends each byte MSB first; passive serial takes it LSB first
    flip = bytes(int(f"{b:08b}"[::-1], 2) for b in range(256))
    data = rbf.translate(flip)
    if len(data) > FPGA_MAX:
        sys.exit(f"{len(data)} bytes: more than the loader sends ({FPGA_MAX})")
    (out / "FPGA.BIN").write_bytes(data)
    for name in (f"{design}.fit.summary", f"{design}.sta.rpt", f"{design}.fit.rpt", "compile.log"):
        for src in (win_build / "output_files" / name, win_build / name):
            if src.exists():
                (out / name).write_bytes(src.read_bytes())
    summary(out)
    if "Timing requirements not met" in (out / "compile.log").read_text():
        print("  TIMING NOT MET: see the Fmax above against the .sdc's clocks")
    print(f"{out / 'FPGA.BIN'}: {len(data)} bytes")


if __name__ == "__main__":
    main()
