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

At the end every --expect line must be in the serial log, QEMU must power
off by itself, and the log must not contain PANIC or EXCEPTION.

Our own code. Uses only the Python standard library.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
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
        if args:
            req["arguments"] = args
        self.f.write((json.dumps(req) + "\n").encode())
        msg = self._read()
        if "error" in msg:
            raise RuntimeError("QMP %s: %s" % (name, msg["error"]))
        return msg.get("return")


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
        qmp = Qmp(qmp_path, deadline)
        ser.settimeout(0.2)
        buf = b""
        while time.time() < deadline:
            try:
                data = ser.recv(4096)
                if not data:
                    break
                buf += data
            except socket.timeout:
                if proc.poll() is not None:
                    break
                continue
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
                        if cmd.startswith("sleep "):
                            time.sleep(float(cmd.split()[1]))
                        elif cmd.startswith("send-key "):
                            qmp.cmd("send-key", keys=[{"type": "qcode", "data": k} for k in cmd.split()[1:]])
                        else:
                            qmp.cmd("input-send-event", events=json.loads(cmd))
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
        try:
            proc.wait(timeout=max(0.1, deadline - time.time()))
        except subprocess.TimeoutExpired:
            problems.append("timed out after %.0f s (no power-off)" % a.timeout)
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
    if proc.returncode not in (0, None):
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
    if "PANIC" in text or "EXCEPTION" in text:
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
