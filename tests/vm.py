# SPDX-License-Identifier: AGPL-3.0-or-later
"""Boot the OS in QEMU and drive it: serial log, keys, pointer and screenshots."""
import json, os, re, shutil, socket, subprocess, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class VM:
    def __init__(self, *extra, image="build/bvisionos.elf", machine="virt", display=True, net=True, disk=None):
        self.dir = tempfile.mkdtemp(prefix="bvos")
        qmp = os.path.join(self.dir, "qmp")
        cmd = ["qemu-system-aarch64", "-M", machine, "-cpu", "cortex-a53", "-m", "128M",
               "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
               "-qmp", f"unix:{qmp},server=on,wait=off", "-kernel", os.path.join(ROOT, image)]
        if display:
            cmd += ["-device", "ramfb", "-device", "virtio-keyboard-device", "-device", "virtio-tablet-device"]
        if net:
            forward = f",hostfwd={net}" if isinstance(net, str) else ""
            cmd += ["-netdev", "user,id=net0" + forward, "-device", "virtio-net-device,netdev=net0"]
        if disk:
            cmd += ["-drive", f"file={disk},format=raw,if=none,id=d0", "-device", "virtio-blk-device,drive=d0"]
        self.proc = subprocess.Popen(cmd + list(extra), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, bufsize=0)
        self.log = ""
        self.mark = 0
        threading.Thread(target=self._read, daemon=True).start()
        self.sock = socket.socket(socket.AF_UNIX)
        for _ in range(100):
            try:
                self.sock.connect(qmp)
                break
            except OSError:
                time.sleep(0.1)
        self.file = self.sock.makefile("rw")
        self.file.readline()
        self.qmp("qmp_capabilities")

    def _read(self):
        while chunk := self.proc.stdout.read(4096):
            self.log += chunk.decode("latin-1").replace("\r", "")

    def qmp(self, name, **args):
        self.file.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.file.flush()
        while True:
            r = json.loads(self.file.readline())
            if "error" in r:
                raise RuntimeError(r["error"])
            if "return" in r:
                return r["return"]

    def wait(self, pattern, timeout=60):
        """Wait for a regex in the serial log after the previous match."""
        end = time.time() + timeout
        while time.time() < end:
            if m := re.search(pattern, self.log[self.mark:]):
                self.mark += m.end()
                return m
            if self.proc.poll() is not None:
                time.sleep(0.2)
                if m := re.search(pattern, self.log[self.mark:]):
                    self.mark += m.end()
                    return m
                break
            time.sleep(0.03)
        raise AssertionError(f"never saw {pattern!r}; log was:\n{self.log}")

    def serial(self, text, gap=0.03):
        for c in text:
            self.proc.stdin.write(c.encode())
            time.sleep(gap)

    def events(self, *ev):
        self.qmp("input-send-event", events=list(ev))

    def key(self, *codes):
        """Press a chord of QEMU key names, such as key('shift', 'a')."""
        down = [{"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": c}}} for c in codes]
        up = [{"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": c}}} for c in reversed(codes)]
        self.events(*down)
        time.sleep(0.03)
        self.events(*up)
        time.sleep(0.03)

    def point(self, x, y):
        """Look at a pixel of the 1280x720 picture."""
        self.events(*[{"type": "abs", "data": {"axis": a, "value": int((v + 0.5) * 32767 / n)}}
                      for a, v, n in (("x", x, 1280), ("y", y, 720))])
        time.sleep(0.05)

    def button(self, name, down):
        self.events({"type": "btn", "data": {"down": down, "button": name}})
        time.sleep(0.05)

    def pinch(self, x, y):
        self.point(x, y)
        self.button("left", True)
        self.button("left", False)

    def screenshot(self, path=None):
        """Return (width, height, rgb bytes), and save a PNG or PPM if asked."""
        ppm = os.path.join(self.dir, "shot.ppm")
        self.qmp("screendump", filename=ppm)
        for _ in range(100):
            if os.path.exists(ppm) and os.path.getsize(ppm) > 100:
                break
            time.sleep(0.05)
        raw = open(ppm, "rb").read()
        m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", raw)
        w, h = int(m[1]), int(m[2])
        px = raw[m.end():]
        assert len(px) == w * h * 3
        if path and path.endswith(".png"):
            from PIL import Image
            Image.frombytes("RGB", (w, h), px).save(path)
        elif path:
            shutil.copy(ppm, path)
        return w, h, px

    def settle(self, timeout=60, still=2.5):
        """Wait until the picture stops changing, and return it."""
        # Opening a window can hold the picture still for 1.5 s on a busy machine.
        last, since, end = None, 0, time.time() + timeout
        while time.time() < end:
            now = self.screenshot()
            if now != last:
                last, since = now, time.time()
            elif time.time() - since > still:
                return now
            time.sleep(0.25)
        raise AssertionError("the picture never settled")

    def exited(self, timeout=20):
        return self.proc.wait(timeout)

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        shutil.rmtree(self.dir, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
