#!/usr/bin/env python3
"""The card's programs on the emulated radio (docs/card.md, Tests: In the
emulator): the hook loads BOOT.BIN from the card, BOOT.BIN starts APP.BIN,
tools/ic705_update.py talks to it over the emulated USB socket.

    python3 tools/emu_test.py                   every scenario
    python3 tools/emu_test.py update inputs     some
    python3 tools/emu_test.py --list

Linux or WSL, with the programs built (make -C src), hook/705SDB40.dat made
(hook/build.sh) and the emulator: a checkout of ic-705-emu with its patched
QEMU built (build-qemu.sh), found with --emu, $IC705_EMU or ../ic-705-emu.
Everything it makes is in src/build/emu: the flash and EEPROM of its own
(XDG_STATE_HOME), a card for each scenario, the screenshots, QEMU's output.
The emulator's ic705_emu.py and QEMU are used as they are.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "src/build"             # --build
WORK = BUILD / "emu"
PACKAGE = ROOT / "hook/705SDB40.dat"
EMU = Path(os.environ.get("IC705_EMU", ROOT.parent / "ic-705-emu"))     # --emu
VNC = 99                                # QMP on TCP 4400 + 99
QMP_PORT = 4400 + VNC
USB_PORT = 4520

APP_BASE = 0x20100000                   # where BOOT.BIN loads APP.BIN (rtos/app.ld)
BOOT_BASE, BOOT_END = 0x20700000, 0x20800000
STBCR1 = 0xFCFE0020                     # 0xC0: deep standby

sdcard = None                           # the emulator's examples/sdboot/sdcard.py, from main()


def profile_eeprom():
    """ic705_emu.py's EEPROM for the package, in our state directory"""
    digest = hashlib.sha256(PACKAGE.read_bytes()).hexdigest()
    return WORK / "state/ic705" / digest / "eeprom.bin"


def say(*text):
    print(time.strftime("%H:%M:%S"), *text, flush=True)


class Qmp:
    def __init__(self, port, wait=60):
        end = time.time() + wait
        while True:
            try:
                self.s = socket.create_connection(("127.0.0.1", port), timeout=30)
                break
            except OSError:
                if time.time() > end:
                    raise RuntimeError("no QMP on port %d" % port)
                time.sleep(0.5)
        self.f = self.s.makefile("rw")
        self.f.readline()
        self.call("qmp_capabilities")

    def call(self, command, **args):
        self.f.write(json.dumps({"execute": command, "arguments": args}) + "\n")
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("QEMU closed QMP")
            reply = json.loads(line)
            if "error" in reply:
                raise RuntimeError(reply["error"]["desc"])
            if "return" in reply:
                return reply["return"]

    def hmp(self, line):
        return self.call("human-monitor-command", **{"command-line": line})

    def set(self, path, prop, value):
        self.call("qom-set", path=path, property=prop, value=value)

    def read(self, addr, size="w"):
        return int(self.hmp("xp /1x%s %#x" % (size, addr)).split(":")[1], 16)

    def read_bytes(self, addr, n):
        out = b""
        for line in self.hmp("xp /%dxb %#x" % (n, addr)).splitlines():
            out += bytes(int(v, 16) for v in line.split(":")[1].split())
        return out

    def pc(self):
        return int(re.search(r"R15=([0-9a-f]+)", self.hmp("info registers")).group(1), 16)


class Radio:
    """One emulator run: the card, QEMU, the inputs, the update tool."""

    def __init__(self, name):
        self.name = name
        self.card = WORK / ("card-%s.img" % name)
        self.app = (BUILD / "app/APP.BIN").read_bytes()
        self.make_card()
        # the EEPROM as a run that reached APP.BIN found it: a run where the
        # stock firmware started leaves it "on", and then it switches itself on
        eeprom = profile_eeprom()
        if (WORK / "eeprom.bin").is_file():
            shutil.copyfile(WORK / "eeprom.bin", eeprom)
        self.eeprom_before = eeprom.read_bytes() if eeprom.is_file() else None
        env = dict(os.environ, XDG_STATE_HOME=str(WORK / "state"), RZA1H_USB_CABLE="0")
        self.log = open(WORK / ("qemu-%s.log" % name), "w")
        # a short POWER press: held 0.5 s the hook starts the stock firmware
        self.proc = subprocess.Popen(
            [sys.executable, str(EMU / "ic705_emu.py"), str(PACKAGE), "--vnc", str(VNC),
             "--usb", str(USB_PORT), "--sd", str(self.card), "--press", "0.05"],
            env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.q = Qmp(QMP_PORT)
        self.shots = 0

    def keep_eeprom(self):
        """after a run that reached APP.BIN from POWER: its EEPROM as it was"""
        if self.eeprom_before is not None and not (WORK / "eeprom.bin").is_file():
            (WORK / "eeprom.bin").write_bytes(self.eeprom_before)

    def make_card(self):
        self.card.unlink(missing_ok=True)
        sdcard.make_sd_card(self.card, 64 << 20)
        with self.card.open("r+b") as f:
            card = sdcard.Fat32(f)
            when = datetime.datetime.now()
            folder = card.mkdir(sdcard.name83("IC-705"), when)
            card.put(sdcard.name83("BOOT.BIN"), (BUILD / "BOOT.BIN").read_bytes(), when, folder)
            card.put(sdcard.name83("APP.BIN"), self.app, when, folder)
            card.flush()

    def stop(self):
        try:
            self.q.call("quit")
        except (RuntimeError, OSError):
            pass
        try:
            self.proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()

    # ------------------------------------------------------------ state

    def in_app(self):
        """APP.BIN, as on the card, at its address, and the CPU in it"""
        pc = self.q.pc()
        size = len(self.app) - 512
        return APP_BASE <= pc < APP_BASE + size + 0x100000 and \
            self.q.read_bytes(APP_BASE, 16) == self.app[512:528]

    def in_boot(self):
        return BOOT_BASE <= self.q.pc() < BOOT_END

    def off(self):
        return self.q.read(STBCR1, "b") == 0xC0

    def wait(self, what, test, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if self.proc.poll() is not None:
                raise RuntimeError("QEMU stopped")
            if test():
                return True
            time.sleep(0.5)
        say("  waited %d s for %s" % (seconds, what))
        return False

    def shot(self, what):
        self.shots += 1
        path = WORK / "shots" / ("%s-%d-%s.png" % (self.name, self.shots, what))
        self.q.call("screendump", filename=str(path), format="png")

    # ----------------------------------------------------------- inputs

    def cable(self, on):
        self.q.set("/machine/usbf", "cable", on)

    def power(self, seconds):
        self.q.set("/machine/gpio", "pins", "8_7=0")
        time.sleep(seconds)
        self.q.set("/machine/gpio", "pins", "8_7=1")

    def sub_key(self, channel, level, seconds=1.5):
        """a front-panel key on a sub-CPU ADC ladder, pressed and let go"""
        self.q.set("/machine/subcpu", "adc", "%d=%#x" % (channel, level))
        time.sleep(seconds)
        self.q.set("/machine/subcpu", "adc", "%d=0xfff" % channel)
        time.sleep(seconds)

    def encoder(self, a, b, steps):
        """Gray steps on P8 pins a and b, + clockwise"""
        gray = [(0, 0), (1, 0), (1, 1), (0, 1)]
        phase = 0
        for _ in range(abs(steps)):
            phase = (phase + (1 if steps > 0 else -1)) % 4
            x, y = gray[phase]
            self.q.set("/machine/gpio", "pins", "8_%d=%d,8_%d=%d" % (a, x, b, y))
            time.sleep(0.05)

    def touch(self, x, y, seconds=1.5):
        self.q.set("/machine", "touch", "%d,%d" % (x, y))
        time.sleep(seconds)
        self.q.set("/machine", "touch", "")
        time.sleep(seconds)

    # ------------------------------------------------------ remote tool

    def tool(self, *args, timeout=120):
        r = subprocess.run([sys.executable, str(ROOT / "tools/ic705_update.py"),
                            "--port", "socket://127.0.0.1:%d" % USB_PORT, *args],
                           capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout + r.stderr

    def cmd(self, line):
        return self.tool("--cmd", line, "--timeout", "20")[1]


# ---------------------------------------------------------------- checks

class Result:
    def __init__(self):
        self.failed = []

    def check(self, ok, what, detail=""):
        say("  %s  %s" % ("ok  " if ok else "FAIL", what))
        if not ok:
            self.failed.append(what)
            if detail:
                print("        " + detail.strip().replace("\n", "\n        "), flush=True)
        return ok


def symbol(name):
    """the address of a symbol of the LVGL APP.BIN (static ones as name.N)"""
    out = subprocess.run(["arm-none-eabi-nm", str(BUILD / "app/APP.elf")],
                         capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        addr, _, sym = line.split()
        if sym == name or sym.startswith(name + "."):
            return int(addr, 16)
    raise RuntimeError("no symbol " + name)


APP_WAIT = 240                          # wall seconds, POWER to APP.BIN


def started(radio, r):
    """POWER on to APP.BIN with the cable in; False if it did not get there"""
    if not r.check(radio.wait("APP.BIN", radio.in_app, APP_WAIT), "APP.BIN runs"):
        radio.shot("stuck")
        return False
    radio.keep_eeprom()
    radio.shot("app")
    radio.cable(True)
    time.sleep(5)
    return True


def switch_off(radio, r):
    radio.power(8)                      # 1 s in the program's time
    r.check(radio.wait("deep standby", radio.off, 60), "POWER held: deep standby")
    radio.shot("off")


def info_has(radio, r, text, what):
    out = radio.cmd("info")
    r.check(text in out, what, out)
    return out


def scenario_start(radio, r):
    if started(radio, r):
        info_has(radio, r, "IC-705 LVGL", "info: the LVGL program")
        switch_off(radio, r)


def scenario_update(radio, r):
    if not started(radio, r):
        return
    info_has(radio, r, "IC-705 LVGL", "info: the LVGL program")
    rc, out = radio.tool(str(BUILD / "app/APP.BIN"), "--boot")
    r.check(rc == 0 and "APP.BIN" in out, "APP.BIN put, BOOT.BIN started", out)
    r.check(radio.wait("BOOT.BIN", radio.in_boot, 60), "BOOT.BIN runs")
    radio.shot("boot")
    info_has(radio, r, "IC-705 SD boot", "info: BOOT.BIN in remote mode")
    rc, out = radio.tool("--run")
    r.check(rc == 0, "run", out)
    if r.check(radio.wait("APP.BIN", radio.in_app, APP_WAIT), "APP.BIN runs again"):
        time.sleep(5)
        info_has(radio, r, "IC-705 LVGL", "info: the LVGL program")
        switch_off(radio, r)


def starts(radio):
    m = re.search(r"started (\d+) times", radio.cmd("info"))
    return int(m.group(1)) if m else None


def scenario_settings(radio, r):
    if not started(radio, r):
        return
    first = starts(radio)
    r.check(first == 1, "a new card: started 1 times (%s)" % first)
    for n in (2, 3):
        rc, out = radio.tool("--boot")
        ok = rc == 0 and radio.wait("BOOT.BIN", radio.in_boot, 60)
        rc, out2 = radio.tool("--run")
        ok = ok and rc == 0 and radio.wait("APP.BIN", radio.in_app, APP_WAIT)
        time.sleep(5)
        now = starts(radio) if ok else None
        r.check(now == n, "boot, run: started %d times (%s)" % (n, now), out + out2)
    out = radio.cmd("info")
    r.check("SETTINGS.BAK, saved 2 times" in out, "saved to SETTINGS.BIN and .BAK in turn", out)
    switch_off(radio, r)


def scenario_inputs(radio, r):
    if not started(radio, r):
        return
    radio.cmd("log")                    # from here on
    radio.sub_key(1, 0x0C0)             # MENU (ic705_panel.py)
    radio.sub_key(14, 0x400)            # M.SCOPE
    radio.q.set("/machine/mtu2", "dial", 5)
    radio.encoder(0, 1, 8)              # TWIN PBT, clockwise
    radio.touch(2000, 2000)
    time.sleep(2)
    log = radio.cmd("log")
    for line in ("key MENU down", "key MENU up", "key M.SCOPE down", "key M.SCOPE up",
                 "TOUCH down", "TOUCH up"):
        r.check(line in log, "log: " + line, log)
    turned = symbol("turned")
    main, pbt = radio.q.read(turned), radio.q.read(turned + 4)
    main, pbt = main - (main >> 31 << 32), pbt - (pbt >> 31 << 32)
    r.check(main > 0, "main dial: %d steps" % main)
    r.check(pbt > 0, "TWIN PBT: %d steps" % pbt)
    radio.shot("inputs")
    switch_off(radio, r)


def scenario_recover(radio, r):
    if not started(radio, r):
        return
    # an undefined instruction, called with "go" ("crash", an unaligned
    # register read, faults on the radio but not in QEMU)
    udf = WORK / "udf.bin"
    udf.write_bytes(bytes.fromhex("f000f0e7"))           # udf #0
    radio.tool("--load", "%s@20600000" % udf, "--go", "20600000", "--timeout", "5")
    if r.check(radio.wait("BOOT.BIN", radio.in_boot, 60), "an exception: BOOT.BIN"):
        time.sleep(3)
        radio.shot("crash")
        info_has(radio, r, "IC-705 SD boot", "info: BOOT.BIN")
    radio.tool("--run")
    if not r.check(radio.wait("APP.BIN", radio.in_app, APP_WAIT), "run: APP.BIN"):
        return
    time.sleep(5)
    radio.tool("--cmd", "hang", "--timeout", "5")
    if r.check(radio.wait("BOOT.BIN", radio.in_boot, 120), "hung: the watchdog, BOOT.BIN"):
        time.sleep(3)
        radio.shot("hang")
        info_has(radio, r, "IC-705 SD boot", "info: BOOT.BIN")
    radio.tool("--run")
    if r.check(radio.wait("APP.BIN", radio.in_app, APP_WAIT), "run: APP.BIN"):
        switch_off(radio, r)


def scenario_dsp(radio, r):
    """drivers/dsp.c against the emulator's FPGA and SHARC stand-ins: the
    FPGA configures, the SHARC boots, and it answers the version requests
    with the tags in the image flash (0x040000 "3060...": F0333036)"""
    if not started(radio, r):
        return
    out = radio.cmd("dsp up")
    r.check("fpga: ok" in out, "dsp: FPGA configured", out)
    r.check("boot: ok" in out, "dsp: SHARC booted", out)
    r.check("E0000000 -> f0333036" in out, "dsp: SHARC program version", out)
    say(out)
    switch_off(radio, r)


def scenario_fm(radio, r):
    """drivers/radio.c: the DSP starts at power-on, then WFM at 98.1 MHz;
    "fm" tunes. With RZA1H_DEBUG=sub the QEMU log shows what the sub-CPU
    made of it (its USART1 word to the front unit, its PLL lines)."""
    if not started(radio, r):
        return
    time.sleep(15)                      # the DSP start-up and radio_init
    out = radio.cmd("fm")
    r.check("WFM 102.100" in out, "fm: tuned at start-up", out)
    for mhz in ("102.3", "88.0"):
        out = radio.cmd("fm " + mhz)
        r.check(("WFM %.3f" % float(mhz)) in out, "fm: %s" % mhz, out)
        time.sleep(3)
    radio.shot("fm")
    switch_off(radio, r)


def scenario_ui(radio, r):
    """src/app/radio_ui.c and src/ui: the main screen once WFM is up,
    made-up scope lines ("ui demo"), the MULTI popup from the MULTI knob,
    the main dial tuning. Screenshots in src/build/emu/shots."""
    if not started(radio, r):
        return
    time.sleep(15)                      # the DSP start-up and radio_init
    radio.shot("main")
    r.check("ok" in radio.cmd("ui demo"), "ui demo")
    time.sleep(4)
    radio.shot("demo")
    radio.q.set("/machine/mtu2", "dial", 8)     # two cycles: +200 kHz
    time.sleep(2)
    out = radio.cmd("fm")
    r.check("WFM 102.300" in out, "main dial: 102.3 MHz", out)
    radio.encoder(8, 9, 6)              # AF: the AF GAIN box beside the knob
    time.sleep(0.5)
    radio.shot("af")
    time.sleep(10)                      # gone 2 s after the last turn (the emulator runs slow)
    radio.shot("af_gone")
    radio.sub_key(1, 0x400, 0.3)        # AF/RF-SQL pushed: RF GAIN / SQL, SQL selected
    radio.encoder(8, 9, 6)              # SQL up
    time.sleep(0.5)
    radio.shot("sql")
    time.sleep(10)
    radio.shot("sql_gone")
    radio.encoder(10, 11, 8)            # MULTI: opens the popup
    time.sleep(1)
    radio.shot("multi")
    time.sleep(6)                       # it closes by itself after 5 s
    radio.shot("closed")
    switch_off(radio, r)


SCENARIOS = {
    "dsp": scenario_dsp,
    "fm": scenario_fm,
    "ui": scenario_ui,
    "start": scenario_start,
    "update": scenario_update,
    "settings": scenario_settings,
    "inputs": scenario_inputs,
    "recover": scenario_recover,
}


def main():
    global BUILD, WORK, EMU, sdcard
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scenarios", nargs="*", metavar="SCENARIO", help=", ".join(SCENARIOS))
    ap.add_argument("--list", action="store_true", help="the scenarios")
    ap.add_argument("--build", type=Path, default=BUILD,
                    help="where make put the programs (default src/build)")
    ap.add_argument("--emu", type=Path, default=EMU,
                    help="the ic-705-emu checkout (default $IC705_EMU or ../ic-705-emu)")
    a = ap.parse_args()
    BUILD, WORK, EMU = a.build.resolve(), a.build.resolve() / "emu", a.emu.resolve()
    if a.list:
        print("\n".join(SCENARIOS))
        return 0
    names = a.scenarios or list(SCENARIOS)
    for n in names:
        if n not in SCENARIOS:
            ap.error("no scenario %s (%s)" % (n, ", ".join(SCENARIOS)))
    for need in (PACKAGE, BUILD / "BOOT.BIN", BUILD / "app/APP.BIN", BUILD / "app/APP.elf",
                 EMU / "ic705_emu.py", EMU / "examples/sdboot/sdcard.py"):
        if not need.is_file():
            sys.exit("emu_test: %s is missing" % need)
    sys.path.insert(0, str(EMU / "examples/sdboot"))
    import sdcard
    shutil.rmtree(WORK / "shots", ignore_errors=True)
    (WORK / "shots").mkdir(parents=True)

    failed = {}
    for n in names:
        say("%s:" % n)
        r = Result()
        radio = Radio(n)
        try:
            SCENARIOS[n](radio, r)
        except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
            r.check(False, "ran to the end", str(e))
        finally:
            radio.stop()
        say("%s: %s" % (n, "PASS" if not r.failed else "FAIL"))
        if r.failed:
            failed[n] = r.failed
    print("%d of %d scenarios passed; screenshots in %s" %
          (len(names) - len(failed), len(names), WORK / "shots"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
