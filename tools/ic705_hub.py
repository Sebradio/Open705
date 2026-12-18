#!/usr/bin/env python3
"""The radio's USB console, shared: the user watches it (and types into it)
in a browser, Claude sends commands that show up there tagged [claude].

    python tools/ic705_hub.py serve            hold the radio's port, page on http://127.0.0.1:8766/
    python tools/ic705_hub.py cmd "dsp ver"    one command, its answer (up to the next prompt)

The hub owns the port (found by USB ID 1209:0001). tools/ic705_update.py asks
it to let go while it works (POST /api/release {"on": true}) and to take it
back after, so updates and screenshots go on as before. When the radio
restarts, the port goes away and comes back; the hub opens it again.

Windows does not always say that a port has gone: a read on the old handle
may just go on returning nothing. So the hub looks every half second for
the port in the system's list, and opens it again when it was missing; a
write that fails or takes over 2 s, or a command with no answer at all,
does the same.

Our firmware talks only once DTR is high (a CDC "port open"), so the hub
raises it. Needs pyserial; the rest is the standard library.
"""
import argparse
import json
import os
import re
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

USB_ID = (0x1209, 0x0001)
PROMPT = "ic705> "
LOOK_EVERY = 0.5                        # seconds: is the port still in the system's list?
WRITE_TIMEOUT = 2.0                     # seconds: a write that hangs this long is a dead port
NO_ANSWER = 1.5                         # seconds: a command with no byte back: port again
KEEP = 200_000                          # characters of history for a page that joins late

PAGE = r"""<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>IC-705 console</title>
<style>
body{margin:0;background:#10141c;color:#ebebeb;font:13px/1.35 Consolas,monospace;display:flex;flex-direction:column;height:100vh}
#bar{padding:4px 8px;background:#1c2230;color:#96a0af;display:flex;gap:12px;align-items:center}
#bar span.st{flex:1}
#bar button{background:#2a3242;color:#ebebeb;border:1px solid #3a4456;border-radius:3px;padding:1px 10px;font:inherit;cursor:pointer}
#bar label{cursor:pointer}
#log{flex:1;overflow-y:auto;padding:6px 8px;white-space:pre-wrap;word-break:break-all;outline:none;cursor:text}
#log:focus #cur{background:#ebebeb}
#cur{display:inline-block;width:.6em;height:1.1em;vertical-align:text-bottom;border:1px solid #ebebeb}
.claude{color:#ffc83c}.hub{color:#96a0af;font-style:italic}
</style></head><body>
<div id="bar"><span class="st">IC-705 console &mdash; <span id="st">...</span> &mdash; click below and type</span>
<label><input type="checkbox" id="auto" checked> auto-scroll</label><button id="clear">Clear</button></div>
<div id="log" tabindex="0"><span id="cur"></span></div>
<script>
const log=document.getElementById('log'),st=document.getElementById('st'),cur=document.getElementById('cur');
let tail=null;                                  // the text node radio output goes into
const auto=document.getElementById('auto');
function atEnd(){return auto.checked;}
document.getElementById('clear').onclick=()=>{
  while(log.firstChild!==cur) log.removeChild(log.firstChild);
  tail=null; log.focus();
};
// whole pieces at a time, into text nodes of at most 2 KB: a character at
// a time into one node that kept growing froze the page on a big output
function rx(text){
  const parts=text.split('\b');
  parts.forEach((p,i)=>{
    if(i>0&&tail&&tail.length) tail.deleteData(tail.length-1,1);   // a backspace
    if(!p) return;
    if(!tail||tail.length>2048){ tail=document.createTextNode(''); log.insertBefore(tail,cur); }
    tail.appendData(p);
  });
}
function tag(cls,text){
  const s=document.createElement('span'); s.className=cls; s.textContent=text;
  log.insertBefore(s,cur); tail=null;
}
let scrollAsked=false;                          // once a frame, however much came
function add(m){
  if(m.kind==='rx') rx(m.text);
  else if(m.kind==='hub') tag('hub','['+m.text+']\n');
  else tag(m.kind,'['+m.kind+'] ');
  while(log.childNodes.length>2000) log.removeChild(log.firstChild);
  if(atEnd()&&!scrollAsked){
    scrollAsked=true;
    requestAnimationFrame(()=>{scrollAsked=false; log.scrollTop=log.scrollHeight;});
  }
}
// reconnecting, the browser sends the last event's id: only newer ones come
const es=new EventSource('/api/stream');
es.onmessage=e=>{const m=JSON.parse(e.data); if(m.kind==='status') st.textContent=m.text; else add(m);};
function send(data){fetch('/api/send',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify({data:data,src:'user'})});}
log.addEventListener('keydown',e=>{
  let d=null;
  if(e.ctrlKey&&!e.altKey){
    if(e.key==='v'||e.key==='c'&&window.getSelection().toString()) return;   // paste / copy
    if(e.key.length===1) d=String.fromCharCode(e.key.toUpperCase().charCodeAt(0)-64);
  }
  else if(e.key==='Enter') d='\r';
  else if(e.key==='Backspace') d='\x7f';
  else if(e.key==='Tab') d='\t';
  else if(e.key==='Escape') d='\x1b';
  else if(e.key.length===1&&!e.altKey&&!e.metaKey) d=e.key;
  if(d!==null){ e.preventDefault(); send(d); if(auto.checked) log.scrollTop=log.scrollHeight; }
});
log.addEventListener('paste',e=>{e.preventDefault(); send(e.clipboardData.getData('text').replace(/\r?\n/g,'\r'));});
log.focus();
</script></body></html>
"""


class Hub:
    def __init__(self, port, logfile, password=None):
        self.port = port
        self.password = password
        self.ser = None
        self.paused = False
        # Only the reader thread closes or opens the port: on Windows,
        # pyserial closing a handle another thread is reading from frees
        # what that read still uses, and Python crashed (exit 139) when a
        # command's thread closed it so. The others ask (drop) and wait
        # for the next opening (opened counts them).
        self.drop = False
        self.opened = 0
        self.status = "starting"
        self.events = []                # (seq, kind, text)
        self.seq = 0
        self.rx = ""                    # recent text from the radio, for cmd
        self.rx_total = 0               # characters received so far: once
                                        # rx is KEEP long, its length no
                                        # longer tells where a command began
        self.cond = threading.Condition()
        self.wlock = threading.Lock()
        self.log = open(logfile, "a", encoding="utf-8") if logfile else None

    def push(self, kind, text):
        with self.cond:
            self.seq += 1
            self.events.append((self.seq, kind, text))
            if kind == "rx":
                self.rx = (self.rx + text)[-KEEP:]
                self.rx_total += len(text)
            size = sum(len(t) for _, _, t in self.events)
            while size > KEEP and len(self.events) > 1:
                size -= len(self.events.pop(0)[2])
            self.cond.notify_all()
        if self.log and kind != "status":
            self.log.write(text if kind == "rx" else f"[{kind}] {text}" + ("" if text.endswith("\n") else "\n"))
            self.log.flush()

    def set_status(self, text):
        if text != self.status:
            self.status = text
            self.push("status", text)
            self.push("hub", text)

    def find_port(self):
        import serial.tools.list_ports
        if self.port:
            return self.port
        for p in serial.tools.list_ports.comports():
            if (p.vid, p.pid) == USB_ID:
                return p.device
        return None

    def port_still_there(self, name):
        """The radio's USB port in the system's list now (a network port:
        always, its read says when it is gone)."""
        import serial.tools.list_ports
        if name.startswith("socket://") or self.port:
            return True
        return any(p.device == name and (p.vid, p.pid) == USB_ID
                   for p in serial.tools.list_ports.comports())

    def reader(self):
        import serial
        name, looked = None, 0.0
        while True:
            if self.drop or self.paused:
                self.drop = False
                if self.ser:
                    self.close()
            if self.paused:
                self.set_status("port lent to ic705_update")
                time.sleep(0.2)
                continue
            if self.ser is None:
                name = self.find_port()
                if not name:
                    self.set_status("waiting for the radio (USB 1209:0001)")
                    time.sleep(0.5)
                    continue
                try:
                    # a COM port, or socket://IP:7050: the network console
                    s = serial.serial_for_url(name, do_not_open=True)
                    s.baudrate, s.timeout = 115200, 0.1
                    s.write_timeout = WRITE_TIMEOUT
                    s.dtr = True        # our firmware talks once DTR is high
                    s.open()
                    if name.startswith("socket://") and self.password is not None:
                        s.write(self.password.encode() + b"\r")    # asked first
                    self.ser = s
                    self.opened += 1
                    self.set_status(f"open {name}")
                except Exception as e:
                    self.set_status(f"cannot open {name}: {e}")
                    time.sleep(1)
                    continue
            if time.time() - looked > LOOK_EVERY:
                looked = time.time()
                if not self.port_still_there(name):
                    self.close()        # the radio restarted: its new port next
                    self.set_status("the radio went away")
                    continue
            try:
                ser = self.ser
                data = ser.read(4096) if ser else b""
            except Exception:
                self.close()
                self.set_status("the radio went away")
                continue
            if data:
                self.push("rx", data.decode("utf-8", errors="replace").replace("\r", ""))

    def close(self):
        """The reader thread's alone (above); the others: reopen()."""
        try:
            if self.ser:
                self.ser.close()
        except Exception:
            pass
        self.ser = None

    def reopen(self, seconds):
        """The port closed and opened again by the reader, at most
        @seconds; True if it was."""
        n = self.opened
        self.drop = True
        end = time.time() + seconds
        while self.opened == n and not self.paused and time.time() < end:
            time.sleep(0.1)
        return self.opened != n

    def wait_open(self, seconds):
        """The port open again (after a restart of the radio), at most
        @seconds; True if it is."""
        end = time.time() + seconds
        while self.ser is None and not self.paused and time.time() < end:
            time.sleep(0.1)
        return self.ser is not None

    def write(self, text, src):
        if self.ser is None and not self.wait_open(3):
            raise RuntimeError(self.status)
        if src != "user":               # the radio echoes the user's keys itself
            self.push(src, text.replace("\r", "\n"))
        with self.wlock:
            ser = self.ser
            try:
                ser.write(text.encode())
            except Exception as e:
                self.drop = True        # dead: the reader opens it again
                self.set_status("write failed (%s): opening the port again" % e)
                raise RuntimeError(self.status)

    def release(self, on):
        self.paused = on
        if on:                          # the reader lets it go: wait for that
            end = time.time() + 2
            while self.ser is not None and time.time() < end:
                time.sleep(0.05)

    def cmd(self, line, src, wait):
        for attempt in (1, 2):
            with self.cond:
                start = self.rx_total
            self.write(line + "\r", src)
            sent = time.time()
            end = sent + wait
            with self.cond:
                while True:
                    n = self.rx_total - start   # received since the command
                    out = self.rx[-n:] if 0 < n < len(self.rx) else (self.rx if n else "")
                    # the answer: after the command's own echo (a session just
                    # opened sends its banner and log, with prompts, first)
                    # (its prompt came before the command, or after a log line)
                    i = 0 if out.startswith(line + "\n") else out.find(PROMPT + line + "\n")
                    if i >= 0:
                        ans = out[i + len(PROMPT):] if i or not out.startswith(line) else out
                        if ans.rstrip(" ").endswith(PROMPT.rstrip()) and "\n" in ans:
                            return ans, True
                    # (not with a long wait: the radio sends a command's
                    # echo with its output, when it ends; "key 40")
                    if n == 0 and attempt == 1 and wait <= 10 and time.time() - sent > NO_ANSWER:
                        break           # not even the echo: a dead handle
                    left = end - time.time()
                    if left <= 0:
                        return out, False
                    self.cond.wait(min(left, 0.2))
            self.set_status("no answer: opening the port again")
            if not self.reopen(5):
                raise RuntimeError(self.status)
        return "", False


def serve(a):
    hub = Hub(a.port, a.log, a.password)
    threading.Thread(target=hub.reader, daemon=True).start()

    class H(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def reply(self, obj, code=200):
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path == "/":
                body = PAGE.encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/api/status":
                self.reply({"status": hub.status, "paused": hub.paused})
            elif self.path == "/api/stream":
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Cache-Control", "no-cache")
                self.end_headers()
                # a page reconnecting gets only what it has not had (each
                # event carries its number as its id); a new page, all kept
                try:
                    last = int(self.headers.get("Last-Event-ID") or 0)
                except ValueError:
                    last = 0
                with hub.cond:
                    if last > hub.seq:
                        last = 0        # the hub was restarted: all again
                    backlog = [e for e in hub.events if e[0] > last]
                    seq = hub.seq

                def event(n, kind, text):
                    return b"id: %d\ndata: %s\n\n" % (n, json.dumps({"kind": kind, "text": text}).encode())
                try:
                    out = event(seq, "status", hub.status)
                    for n, k, t in backlog:
                        if k != "status":
                            out += event(n, k, t)
                    self.wfile.write(out)
                    self.wfile.flush()
                    while True:
                        with hub.cond:
                            hub.cond.wait_for(lambda: hub.seq > seq, timeout=15)
                            new = [e for e in hub.events if e[0] > seq]
                            seq = hub.seq
                        out = b"".join(event(n, k, t) for n, k, t in new) or b": keep-alive\n\n"
                        self.wfile.write(out)
                        self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError):
                    pass
            else:
                self.send_error(404)

        def do_POST(self):
            n = int(self.headers.get("Content-Length", 0))
            req = json.loads(self.rfile.read(n) or b"{}")
            try:
                if self.path == "/api/send":
                    hub.write(req["data"], req.get("src", "user"))
                    self.reply({"ok": True})
                elif self.path == "/api/cmd":
                    out, done = hub.cmd(req["cmd"], req.get("src", "claude"), float(req.get("wait", 5)))
                    self.reply({"ok": True, "done": done, "output": out})
                elif self.path == "/api/release":
                    hub.release(bool(req.get("on", True)))
                    self.reply({"ok": True, "paused": hub.paused})
                else:
                    self.send_error(404)
            except Exception as e:
                self.reply({"ok": False, "error": str(e)}, 500)

    srv = ThreadingHTTPServer(("127.0.0.1", a.http), H)
    srv.daemon_threads = True
    print(f"ic705_hub: http://127.0.0.1:{a.http}/", flush=True)
    srv.serve_forever()


def cmd(a):
    req = urllib.request.Request(f"http://127.0.0.1:{a.http}/api/cmd",
                                 data=json.dumps({"cmd": a.command, "wait": a.wait, "src": "claude"}).encode(),
                                 headers={"Content-Type": "application/json"})
    r = json.loads(urllib.request.urlopen(req, timeout=a.wait + 5).read())
    if not r.get("ok"):
        sys.exit("ic705_hub: " + r.get("error", "?"))
    sys.stdout.reconfigure(errors="replace")
    print(r["output"], end="" if r["output"].endswith("\n") else "\n")
    if not r["done"]:
        sys.exit("(no prompt within %g s)" % a.wait)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--http", type=int, default=int(os.environ.get("IC705_HUB_HTTP", 8766)))
    sub = ap.add_subparsers(dest="what", required=True)
    s = sub.add_parser("serve")
    s.add_argument("--port", help="serial port, or socket://IP:7050 for the radio's "
                   "command line over Wi-Fi (default: found by USB ID)")
    s.add_argument("--password", default=os.environ.get("IC705_CONSOLE_PASSWORD"),
                   help="the network console's password, if WIFI.TXT sets one")
    s.add_argument("--log", default=os.path.expanduser(r"~\ic705_console.log"))
    c = sub.add_parser("cmd")
    c.add_argument("command")
    c.add_argument("--wait", type=float, default=5)
    a = ap.parse_args()
    serve(a) if a.what == "serve" else cmd(a)


if __name__ == "__main__":
    main()
