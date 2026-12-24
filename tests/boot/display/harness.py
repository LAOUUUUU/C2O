#!/usr/bin/env python3
"""Display and input boot cases (G1-G3): run C2O in QEMU with a serial
socket and a QMP socket, and act on the guest's markers:

  c2o: display: frame done TAG   -> QMP screendump to OUT/TAG.ppm, compare its
                                    SHA-256 with goldens (tests/boot/display/
                                    goldens), then send a line back
  c2o: input: ready STEP         -> run the input script's STEP block (QMP
                                    input-send-event), then send a line back;
                                    --events FILE compares every "c2o: input:
                                    ev" line with FILE, in order
  c2o: display: resize WxH       -> ask QEMU's VNC server for that desktop
                                    size (vnc_resize.py), as a window resize
                                    would, then send a line back

G4 (the text console) adds actions keyed on the serial stream itself
(prompts end without a newline), each fired once, in order:
  --at 'TEXT|N|keys|STEP'   after TEXT was printed N times: play script STEP
  --at 'TEXT|N|type|STRING' ... type STRING on the serial line (\r = Enter)
  --at 'TEXT|N|dump|TAG'    ... screendump; it must equal console_replay's
                            frame for every byte printed from the "c2o: display:
                            console on" line on (and the golden TAG, if any)
  --at 'TEXT|N|vnc|WxH'     ... ask QEMU's VNC server for WxH (needs --vnc);
                            later replays draw at that size (valid while no
                            line wrapped or scrolled away before the resize)
  --at 'TEXT|N|frame|TAG'   ... screendump while a program shows: it must equal
                            the golden TAG
  --at 'TEXT|N|panic|TAG'   ... screendump the panic screen and decode its QR
                            code (screen-qr, CoreImage): it must hold the URL
                            the serial port printed ("c2o: panic url:")
With --fault the guest is expected to stop (a panic): no power-off, PANIC
allowed; QEMU is stopped once every action has run.

At the end every --expect line must be in the serial log, QEMU must power
off by itself, and the log must not contain PANIC or EXCEPTION.

Our own code. Uses only the Python standard library.
"""
import argparse
import hashlib
import json
import os
import queue
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def load_goldens(path):
    g = {}
    if path and os.path.exists(path):
        for line in open(path):
            line = line.split("#", 1)[0].split()
            if len(line) == 2:
                g[line[0]] = line[1]
    return g


def load_script(path):
    """Input script: blocks headed '[STEP]', one QMP event list per line
    (JSON), or 'sleep SECONDS'."""
    steps, cur = {}, None
    if not path:
        return steps
    for raw in open(path):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if re.fullmatch(r"\[\w+\]", line):
            cur = line[1:-1]
            steps[cur] = []
        elif cur is not None:
            steps[cur].append(line)
    return steps


class Qmp:
    def __init__(self, path, deadline):
        self.s = None
        self.deadline = deadline
        while time.time() < deadline:
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(path)
                break
            except OSError:
                self.s.close()
                self.s = None
                time.sleep(0.05)
        if not self.s:
            raise RuntimeError("no QMP socket")
        self.s.settimeout(max(0.1, deadline - time.time()))
        self.f = self.s.makefile("rwb", buffering=0)
        self._read()                      # greeting
        self.cmd("qmp_capabilities")

    def _read(self):
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("QMP closed")
            msg = json.loads(line)
            if "event" in msg:
                continue
            return msg

    def cmd(self, name, **args):
        req = {"execute": name}
        self.s.settimeout(max(0.1, self.deadline - time.time()))
        if args:
            req["arguments"] = args
        self.f.write((json.dumps(req) + "\n").encode())
        msg = self._read()
        if "error" in msg:
            raise RuntimeError("QMP %s: %s" % (name, msg["error"]))
        return msg.get("return")


# US layout: the QEMU key (qcode) and Shift for each character a script types.
_QPLAIN = {"-": "minus", "=": "equal", "[": "bracket_left", "]": "bracket_right", ";": "semicolon",
           "'": "apostrophe", "`": "grave_accent", "\\": "backslash", ",": "comma", ".": "dot", "/": "slash",
           " ": "spc", "\r": "ret", "\t": "tab"}
_QSHIFT = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7", "*": "8", "(": "9", ")": "0",
           "_": "minus", "+": "equal", "{": "bracket_left", "}": "bracket_right", ":": "semicolon",
           '"': "apostrophe", "~": "grave_accent", "|": "backslash", "<": "comma", ">": "dot", "?": "slash"}


def qcodes(ch):
    if ch.isalpha():
        return (["shift"] if ch.isupper() else []) + [ch.lower()]
    if ch.isdigit():
        return [ch]
    if ch in _QPLAIN:
        return [_QPLAIN[ch]]
    if ch in _QSHIFT:
        return ["shift", _QSHIFT[ch]]
    raise ValueError("no key for %r" % ch)


def run_script_line(qmp, cmd):
    """sleep S | send-key QCODE... | type TEXT (\\r = Enter) | an input-send-event JSON list."""
    if cmd.startswith("sleep "):
        time.sleep(float(cmd.split()[1]))
    elif cmd.startswith("send-key "):
        qmp.cmd("send-key", keys=[{"type": "qcode", "data": k} for k in cmd.split()[1:]])
    elif cmd.startswith("type "):
        for ch in cmd[5:].replace("\\r", "\r"):
            qmp.cmd("send-key", keys=[{"type": "qcode", "data": k} for k in qcodes(ch)])
            time.sleep(0.01)
    else:
        qmp.cmd("input-send-event", events=json.loads(cmd))


def ppm_to_png(path, png):
    sys.path.insert(0, HERE)
    import frames
    w, h, rgb = frames.read_ppm(path)
    frames.write_png(png, w, h, rgb)


def check_replay(a, raw, start, size, path, digest, out, tag, problems, log):
    if start is None:
        problems.append("dump %s: the console never said it was on" % tag)
        return
    ref = os.path.join(out, tag + "-replay.ppm")
    r = subprocess.run([a.replay, str(size[0]), str(size[1]), ref], input=bytes(raw[start:]), capture_output=True)
    if r.returncode:
        problems.append("dump %s: console_replay failed: %s" % (tag, r.stderr.decode(errors="replace")[-200:]))
        return
    want = hashlib.sha256(open(ref, "rb").read()).hexdigest()
    log.append("[harness] console %s sha256 %s, replay of %d serial bytes %s" %
               (tag, digest[:16], len(raw) - start, "matches" if want == digest else "DIFFERS"))
    if want != digest:
        problems.append("dump %s: the screen differs from the replay of the serial output (%s vs %s)" %
                        (tag, path, ref))


def check_panic_screen(a, stream, path, out, tag, problems, log):
    m = re.search(rb"c2o: panic url: (\S+)", stream)
    if not m:
        problems.append("panic %s: no 'c2o: panic url:' line" % tag)
        return
    png = os.path.join(out, tag + ".png")
    ppm_to_png(path, png)
    if not os.path.exists(a.screen_qr) and sys.platform != "darwin":
        # CoreImage exists only on macOS: elsewhere (the Linux CI runners) the
        # printed URL is still checked above, the on-screen decode is skipped.
        log.append("[harness] panic screen %s: QR decode skipped (no CoreImage on %s)" % (tag, sys.platform))
        return
    if not os.path.exists(a.screen_qr):
        problems.append("panic %s: %s is missing (make it; CoreImage, macOS only): the screen's code "
                        "was not read" % (tag, a.screen_qr))
        return
    r = subprocess.run([a.screen_qr, png], capture_output=True, text=True)
    text = r.stdout.strip()
    ok = r.returncode == 0 and text == "ok text=" + m.group(1).decode()
    log.append("[harness] panic screen %s: %s" % (tag, "the QR code on the screen holds the printed URL" if ok
                                                  else "QR DIFFERS: " + text[:120]))
    if not ok:
        problems.append("panic %s: the screen's QR code (%s) isn't the printed URL" % (tag, text[:80]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", required=True)
    ap.add_argument("--img", required=True)
    ap.add_argument("--machine", default="virt,gic-version=3")
    ap.add_argument("--cpu", default="cortex-a76")
    ap.add_argument("--accel", default="")
    ap.add_argument("--smp", default="2")
    ap.add_argument("--mem", default="512M")
    ap.add_argument("--append", default="")
    ap.add_argument("--device", action="append", default=[])
    ap.add_argument("--global", dest="glob", action="append", default=[])
    ap.add_argument("--vnc", action="store_true", help="give QEMU a VNC server (for resizes)")
    ap.add_argument("--type-on", default="", help="when a line starts with this, type --type")
    ap.add_argument("--type", default="", help="text to type (\\r for Enter)")
    ap.add_argument("--events", default="", help="file: the exact 'c2o: input: ev' lines expected, in order")
    ap.add_argument("--dump-device", default="", help="screendump this device id's console (default: the first)")
    ap.add_argument("--at", action="append", default=[], help="TEXT|N|ACTION|ARG (see above)")
    ap.add_argument("--fault", action="store_true", help="a panic is expected: no power-off")
    ap.add_argument("--replay", default=os.path.join(HERE, "..", "..", "..", "build", "host", "console_replay"))
    ap.add_argument("--screen-qr", default=os.path.join(HERE, "..", "..", "..", "build", "host", "screen-qr"))
    ap.add_argument("--goldens", default=os.path.join(HERE, "goldens"))
    ap.add_argument("--script", default="")
    ap.add_argument("--out", default="")
    ap.add_argument("--timeout", type=float, default=60)
    ap.add_argument("--expect", action="append", default=[])
    a = ap.parse_args()

    goldens = load_goldens(a.goldens)
    script = load_script(a.script)
    # Short socket paths: macOS allows about 104 bytes.
    tmp = tempfile.mkdtemp(prefix="c2od.", dir="/tmp")
    out = a.out or tmp
    os.makedirs(out, exist_ok=True)
    ser_path, qmp_path, vnc_path = (os.path.join(tmp, n) for n in ("s", "q", "v"))
    qemu = ["qemu-system-aarch64", "-machine", a.machine, "-cpu", a.cpu, "-smp", a.smp, "-m", a.mem,
            "-display", "none", "-monitor", "none", "-nic", "none", "-kernel", a.img,
            "-chardev", "socket,id=ser,path=%s,server=on,wait=on" % ser_path, "-serial", "chardev:ser",
            "-qmp", "unix:%s,server=on,wait=off" % qmp_path]
    if a.accel:
        qemu += ["-accel", a.accel]
    if a.vnc:
        qemu += ["-vnc", "unix:%s" % vnc_path]
    for g in a.glob:
        qemu += ["-global", g]
    for d in a.device:
        qemu += ["-device", d]
    if a.append:
        qemu += ["-append", a.append]

    log = []
    problems = []
    stream = bytearray()                  # every serial byte, for --at and the replay
    actions = []
    for spec in a.at:
        text, count, action, arg = spec.split("|", 3)
        actions.append({"text": text.encode(), "count": int(count), "action": action, "arg": arg, "done": False})
    console_from = None                   # offset in raw where the screen's text starts
    console_size = None
    proc = subprocess.Popen(qemu, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    deadline = time.time() + a.timeout
    ser = None
    try:
        while time.time() < deadline:
            try:
                ser = socket.socket(socket.AF_UNIX)
                ser.connect(ser_path)
                break
            except OSError:
                ser.close()
                ser = None
                if proc.poll() is not None:
                    raise RuntimeError("qemu exited: %s" % proc.stdout.read().decode(errors="replace"))
                time.sleep(0.05)
        if not ser:
            raise RuntimeError("no serial socket")
        serq = queue.Queue()               # serial bytes; None at the end

        def pump():
            try:
                while True:
                    d = ser.recv(65536)
                    if not d:
                        break
                    serq.put(d)
            except OSError:
                pass
            serq.put(None)
        threading.Thread(target=pump, daemon=True).start()
        qmp = Qmp(qmp_path, deadline)
        buf = b""
        while time.time() < deadline:
            try:
                data = serq.get(timeout=0.2)
                if data is None:
                    break
                buf += data
                stream += data
            except queue.Empty:
                if proc.poll() is not None:
                    break
                if a.fault and actions and all(x["done"] for x in actions):
                    break                     # the guest stopped; everything ran
                continue
            if console_from is None:
                m = re.search(rb"c2o: display: console on, \d+x\d+ cells on (\d+)x(\d+)\r?\n", stream)
                if m:
                    console_from = m.start()       # the marker line is on the screen too
                    console_size = (int(m.group(1)), int(m.group(2)))
            for act in actions:
                if act["done"] or stream.count(act["text"]) < act["count"]:
                    continue
                act["done"] = True
                if act["action"] == "type":
                    ser.sendall(act["arg"].replace("\\r", "\r").encode())
                elif act["action"] == "vnc":
                    w, h = act["arg"].split("x")
                    subprocess.run([sys.executable, os.path.join(HERE, "vnc_resize.py"), vnc_path, w, h],
                                   check=True, timeout=10)
                    console_size = (int(w), int(h))   # replays draw at the new size
                    log.append("[harness] asked the VNC server for %sx%s" % (w, h))
                elif act["action"] == "keys":
                    for cmd in script.get(act["arg"], []):
                        run_script_line(qmp, cmd)
                    log.append("[harness] keys step %s sent" % act["arg"])
                elif act["action"] in ("dump", "panic", "frame"):
                    time.sleep(0.6)            # the console's flusher (20 ms) and the panic screen
                    while True:                # everything printed so far, before the dump
                        try:
                            more = serq.get(timeout=0.05)
                        except queue.Empty:
                            break
                        if more is None:
                            serq.put(None)     # the main loop sees the end too
                            break
                        buf += more
                        stream += more
                    tag = act["arg"]
                    path = os.path.join(out, tag + ".ppm")
                    if os.path.exists(path):
                        os.unlink(path)
                    qmp.cmd("screendump", **({"filename": path, "device": a.dump_device} if a.dump_device
                                             else {"filename": path}))
                    digest = hashlib.sha256(open(path, "rb").read()).hexdigest()
                    if act["action"] == "frame":
                        want = goldens.get(tag)
                        if want != digest:
                            problems.append("frame %s: sha256 %s, golden %s (dump %s)" % (tag, digest, want, path))
                        log.append("[harness] frame %s sha256 %s %s" % (tag, digest[:16],
                                                                       "ok" if want == digest else "MISMATCH"))
                    elif act["action"] == "dump":
                        check_replay(a, stream, console_from, console_size, path, digest, out, tag, problems, log)
                        want = goldens.get(tag)
                        if want and want != digest:
                            problems.append("frame %s: sha256 %s, golden %s" % (tag, digest, want))
                    else:
                        check_panic_screen(a, stream, path, out, tag, problems, log)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode(errors="replace").rstrip("\r")
                log.append(line)
                answer = False
                if line.startswith("c2o: display: frame done "):
                    tag = line.split()[-1]
                    path = os.path.join(out, tag + ".ppm")
                    if os.path.exists(path):
                        os.unlink(path)
                    if a.dump_device:
                        qmp.cmd("screendump", filename=path, device=a.dump_device)
                    else:
                        qmp.cmd("screendump", filename=path)
                    digest = hashlib.sha256(open(path, "rb").read()).hexdigest()
                    want = goldens.get(tag)
                    if want is None:
                        problems.append("no golden for %s (got %s)" % (tag, digest))
                    elif want != digest:
                        problems.append("frame %s: sha256 %s, golden %s (dump %s)" % (tag, digest, want, path))
                    log.append("[harness] frame %s sha256 %s %s" % (tag, digest[:16],
                                                                   "ok" if want == digest else "MISMATCH"))
                    answer = True
                elif line.startswith("c2o: input: ready "):
                    step = line.split()[-1]
                    for cmd in script.get(step, []):
                        run_script_line(qmp, cmd)
                    time.sleep(0.3)
                    log.append("[harness] input step %s sent (%d lines)" % (step, len(script.get(step, []))))
                    answer = True
                elif line.startswith("c2o: display: resize "):
                    w, h = line.split()[-1].split("x")
                    subprocess.run([sys.executable, os.path.join(HERE, "vnc_resize.py"), vnc_path, w, h],
                                   check=True, timeout=10)
                    log.append("[harness] asked the VNC server for %sx%s" % (w, h))
                    answer = True
                if a.type_on and line.startswith(a.type_on):
                    ser.sendall(a.type.replace("\\r", "\r").encode())
                if answer:
                    try:
                        ser.sendall(b"\r")
                    except OSError as e:          # keep reading what's left
                        problems.append("serial answer failed: %s" % e)
        if a.fault:
            pending = [x["text"].decode() for x in actions if not x["done"]]
            if pending:
                problems.append("actions never ran: %s" % pending)
        else:
            try:
                proc.wait(timeout=max(0.1, deadline - time.time()))
            except subprocess.TimeoutExpired:
                problems.append("timed out after %.0f s (no power-off)" % a.timeout)
        pending = [x["text"].decode() for x in actions if not x["done"]]
        if pending and not a.fault:
            problems.append("actions never ran: %s (seen %s times; serial ends %r)" %
                            (pending, [stream.count(x["text"]) for x in actions if not x["done"]], bytes(stream[-80:])))
    except Exception as e:  # report, don't hang
        problems.append("harness: %s (qemu %s)" % (e, "running" if proc.poll() is None else
                                                   "exited %s" % proc.returncode))
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        if ser:
            ser.close()
        qemu_out = proc.stdout.read().decode(errors="replace") if proc.stdout else ""
    if proc.returncode not in (0, None) and not a.fault:
        problems.append("qemu exit %s" % proc.returncode)
    text = "\n".join(log)
    for want in a.expect:
        if want not in text:
            problems.append('missing "%s"' % want)
    if a.events:
        want_ev = [l.rstrip("\n") for l in open(a.events) if l.strip()]
        got_ev = [l for l in log if l.startswith("c2o: input: ev ")]
        if got_ev != want_ev:
            first = next((i for i, (g, w) in enumerate(zip(got_ev, want_ev)) if g != w), min(len(got_ev), len(want_ev)))
            problems.append("event log differs from %s at line %d (got %d events, want %d)" %
                            (os.path.basename(a.events), first + 1, len(got_ev), len(want_ev)))
    if ("PANIC" in text or "EXCEPTION" in text) and not a.fault:
        problems.append("kernel reported a problem")
    if "c2o: user: " in text and "FAIL" in text:
        problems.append("a check failed")
    if problems:
        print("FAIL %s: %s" % (a.name, "; ".join(problems)))
        for line in log + ([qemu_out] if qemu_out.strip() else []):
            print("     | " + line)
    else:
        print("ok   %s" % a.name)
    if a.out or not problems:
        shutil.rmtree(tmp, ignore_errors=True)       # sockets (and dumps, without --out)
    else:
        print("     | [harness] screendumps kept in %s" % tmp)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
