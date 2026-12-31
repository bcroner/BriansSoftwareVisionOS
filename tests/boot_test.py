#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Boot tests: start the real image in QEMU and use it. Run with `make boot-test`.
Name tests on the command line to run only those."""
import http.server, os, sys, tempfile, threading, time, traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fake_net import GUEST, IP, FakeNet
from vm import VM

READY = r"\[boot\] ready"
SHOTS = os.environ.get("SHOTS")             # a folder: keep the screenshots there


def shot(vm, name):
    if SHOTS:
        os.makedirs(SHOTS, exist_ok=True)
        vm.screenshot(os.path.join(SHOTS, name + ".png"))


class Site(http.server.BaseHTTPRequestHandler):
    seen = []
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def do_GET(self):
        Site.seen.append((self.path, self.headers.get("Host")))
        code, headers, body = 200, {"Content-Type": "text/html; charset=utf-8"}, b""
        if self.path == "/":
            body = ("<!doctype html><title>Test &amp; Garden</title><h1>Test garden</h1><p>Plants we grew this year. "
                    "<a href='beds/one?x=1&amp;y=2'>First bed</a>, <a href='/old'>an old address</a> and "
                    "<a href='https://secure.test/'>a secure one</a>.</p><ul>"
                    + "".join(f"<li>Row {i}: tomatoes, beans &mdash; caf\u00e9</li>" for i in range(40)) + "</ul>").encode()
        elif self.path == "/old":
            code, headers["Location"] = 302, "/beds/two"
        elif self.path == "/loop":
            code, headers["Location"] = 302, "/loop"
        elif self.path.startswith("/beds/"):
            body = f"<title>Bed {self.path}</title><p>Bed page</p>".encode()
        elif self.path == "/big":
            body = b"<title>Big</title>" + b"".join(b"<p>line %d</p>\n" % i for i in range(12000))
        elif self.path == "/huge":
            body = b"<title>Huge</title>" + b"x" * 900000
        elif self.path == "/image":
            headers["Content-Type"], body = "image/png", b"\x89PNG"
        else:
            code, body = 404, b"<title>Missing</title>Nothing here"
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except OSError:
            pass


def serve():
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_address[1]


def browse(vm, address):
    """Open the Web app and go to an address, all from the serial console."""
    vm.serial("2")
    time.sleep(0.5)
    vm.serial("\t\t\r")                     # Back, then the address field
    time.sleep(0.2)
    vm.serial(address + "\r")


# --- Boot ------------------------------------------------------------------

def test_headless_boot_and_shutdown():
    with VM(display=False) as vm:
        vm.wait(r"BriansSoftwareVisionOS v\d+\.\d+\.\d+")
        vm.wait(r"DHCP bound IP: 10\.0\.2\.15")
        vm.wait(r"no ramfb device")
        vm.wait(READY)
        vm.serial("q")
        vm.wait(r"shutting down")
        assert vm.exited() == 0


def test_raw_image_boots():
    with VM(image="build/bvisionos.bin") as vm:
        vm.wait(READY)


def test_modern_virtio_and_el2():
    disk = blank_disk()
    with VM("-global", "virtio-mmio.force-legacy=false", machine="virt,virtualization=on", disk=disk) as vm:
        vm.wait(r"new disk")
        vm.wait(r"2 virtio input")
        vm.wait(r"DHCP bound IP: 10\.0\.2\.15")
        vm.wait(READY)
        vm.key("5")
        vm.wait(r"open Notes")
        vm.key("h")
        vm.wait(r"\[store\] saved")
        vm.key("esc")
        time.sleep(0.2)
        vm.serial("q")                      # by serial: a key-up would find the machine gone
        vm.wait(r"shutting down")
        assert vm.exited() == 0
    assert b"BVS1" in open(disk, "rb").read()


def test_no_network():
    with VM(net=False) as vm:
        vm.wait(READY)
        browse(vm, "example.com")
        vm.wait(r"failed: There is no network")


# --- Spatial shell ---------------------------------------------------------

def test_picture_gaze_and_windows():
    with VM() as vm:
        vm.wait(r"\[env\] ready: Mount Hood", 120)
        w, h, home = vm.settle()
        assert (w, h) == (1280, 720)
        assert len({home[i:i + 3] for i in range(0, len(home), 303)}) > 200, "the picture looks blank"
        shot(vm, "home")

        vm.pinch(500, 370)                  # the Environments row
        vm.wait(r"open Environments")
        vm.settle()
        shot(vm, "environments")
        vm.pinch(800, 220)                  # the second card
        vm.wait(r"\[env\] ready: Desert Night", 120)
        assert vm.settle()[2] != home

        before = vm.settle()[2]             # turn the head by dragging the scenery
        vm.point(100, 650)
        vm.button("left", True)
        for x in range(150, 700, 50):
            vm.point(x, 650)
        vm.button("left", False)
        assert vm.settle()[2] != before

        vm.serial("r")
        vm.settle()
        vm.pinch(1016, 121)                 # the close box
        after = vm.settle()[2]
        vm.serial("x")
        assert vm.settle()[2] != after


def test_window_drag_moves_the_window():
    with VM() as vm:
        vm.wait(r"\[env\] ready", 120)
        vm.settle()

        def edge():                         # leftmost panel pixel on a row above the horizon
            _, _, px = vm.settle()
            row = px[180 * 1280 * 3:181 * 1280 * 3]
            return next(x for x in range(1280) if sum(row[x * 3:x * 3 + 3]) < 150)

        start = edge()
        vm.point(700, 121)
        vm.button("left", True)
        for x in range(720, 901, 20):
            vm.point(x, 121)
        vm.button("left", False)
        vm.point(5, 5)
        moved = edge() - start
        assert 120 < moved < 280, f"moved {moved} px"


def test_wheel():
    disk = blank_disk()

    def wheel(vm, name, n):
        for _ in range(n):
            vm.button(name, True)
            vm.button(name, False)

    with VM(disk=disk) as vm:
        vm.wait(r"\[env\] ready", 120)
        vm.settle()

        def width():                        # of the Home window, on its title bar row
            row = vm.settle()[2][250 * 1280 * 3:251 * 1280 * 3]
            dark = [x for x in range(1280) if sum(row[x * 3:x * 3 + 3]) < 190]
            return dark[-1] - dark[0]

        full = width()
        vm.point(700, 121)
        wheel(vm, "wheel-up", 8)            # push it from 1.6 m to 2.4 m
        assert 0.6 < width() / full < 0.72, (width(), full)
        time.sleep(0.8)
        vm.point(60, 60)
        wheel(vm, "wheel-down", 4)          # over the scenery: 100 % down to 80 %
        vm.wait(r"\[store\] saved")
        raw = open(disk, "rb").read()
        assert 80 in (int.from_bytes(raw[at + 20:at + 24], "little") for at in (0, 8192))


def test_stereo_depth():
    with VM() as vm:
        vm.wait(r"\[env\] ready", 120)
        vm.serial("3")
        vm.wait("open Photos")
        vm.serial("v")
        vm.wait("stereo on")
        _, _, px = vm.settle()
        shot(vm, "stereo")

        def row(eye, y):
            at = (y * 1280 + eye * 640) * 3
            return px[at:at + 640 * 3]

        def disparity(y, x0, x1):
            left, right = row(0, y), row(1, y)
            cost = {d: sum(abs(left[i] - right[i - d * 3]) for i in range(x0 * 3, x1 * 3)) for d in range(-5, 40)}
            return min(cost, key=cost.get)

        title = disparity(241, 130, 230)    # window title, 1.6 m away
        sky = disparity(100, 100, 540)      # scenery at infinity
        sun = disparity(312, 395, 440)      # picture layer 1.6 m behind the window
        assert sky == 0 and 11 <= title <= 18 and 3 < sun < title - 3, (title, sun, sky)


def test_photos_have_parallax():
    with VM() as vm:
        vm.wait(r"\[env\] ready", 120)
        vm.serial("3")
        vm.wait("open Photos")
        vm.settle()
        shot(vm, "photos")
        a = vm.settle()[2]
        vm.serial("d" * 6)
        time.sleep(0.5)
        assert vm.settle()[2] != a
        vm.serial("\t\t\r")
        time.sleep(1)
        vm.settle()


# --- Web -------------------------------------------------------------------

def test_web():
    port = serve()
    base = f"10.0.2.2:{port}"
    Site.seen.clear()
    with VM() as vm:
        vm.wait(READY)
        browse(vm, base)
        vm.wait(r"\[web\] 200 http://10\.0\.2\.2:\d+/ ")
        vm.wait(r'title "Test & Garden", 3 links')
        assert Site.seen[0] == ("/", base)
        vm.settle(120)
        shot(vm, "web")
        vm.serial("\t\t\r")                 # Go, then the first link
        vm.wait(r"\[web\] 200 \S+/beds/one\?x=1&y=2 ")
        browse(vm, base + "/old")
        vm.wait(r"\[web\] 302 ")
        vm.wait(r"\[web\] 200 \S+/beds/two ")
        browse(vm, base + "/loop")
        vm.wait(r"failed: The site redirected too many times")
        browse(vm, base + "/missing")
        vm.wait(r"\[web\] 404 ")
        vm.wait(r'title "Missing"')
        browse(vm, base + "/big")
        vm.wait(r"\[web\] 200 \S+/big \((2\d{5}) bytes\)")
        vm.wait(r'title "Big"')
        browse(vm, base + "/huge")
        vm.wait(r"\[web\] 200 \S+/huge ")
        vm.wait(r'title "Huge"')
        browse(vm, base + "/image")
        vm.wait(r"failed: That is not a text page")
        browse(vm, "https://example.com")
        vm.wait(r"failed: This site needs HTTPS")
        browse(vm, "10.0.2.2:1")
        vm.wait(r"failed: The site refused the connection")


def test_dns_and_bad_network():
    text = "".join(f"<p>paragraph {i}</p>" for i in range(1500))
    page = f"<title>Lossy</title>{text}"
    net = FakeNet(f"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n{page}".encode(), drop=0.12)
    with VM(*net.args(), display=False, net=False) as vm:
        vm.wait(r"DHCP bound IP: 10\.0\.2\.15", 90)
        vm.wait(READY)
        browse(vm, "nowhere.test")
        vm.wait(r"failed: No site was found")
        browse(vm, "site.test")
        vm.wait(rf"\[web\] 200 http://site\.test/ \({len(page)} bytes\)")
        net.lossy = True
        for _ in range(3):
            browse(vm, "site.test")
            vm.wait(rf"\[web\] 200 http://site\.test/ \({len(page)} bytes\)", 90)
        assert net.lost > 10, "the test network lost nothing"
        assert not net.bad, set(net.bad)


def test_outage_during_a_page():
    page = "<title>Long</title>" + "word " * 8000
    net = FakeNet(f"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n{page}".encode())
    net.outage_at = 20000
    with VM(*net.args(), display=False, net=False) as vm:
        vm.wait(READY, 90)
        browse(vm, "site.test")
        vm.wait(rf"\[web\] 200 http://site\.test/ \({len(page)} bytes\)", 40)
        assert net.outage_until, "there was no outage"


def test_watch_found_by_broadcast():
    """On a real network a watch has no gateway to go through: it calls out to everyone."""
    net = FakeNet(b"")
    with VM(*net.args(), display=False, net=False) as vm:
        vm.wait(READY, 90)
        for i, to in enumerate((b"\xff" * 4, bytes([10, 0, 2, 255]), GUEST)):
            net.others.clear()
            net.udp(b"\xff" * 6, IP, to, 5559, 5558, b"BSL1|W|abcd1234|%d|0|0|0|A|" % (100 + i))
            time.sleep(0.5)
            assert any(sp == 5558 and dp == 5559 and dst == IP and b"BSL1|V|abcd1234|" in data
                       for sp, dp, dst, data in net.others), f"no answer to a call to {list(to)}"
        net.others.clear()                  # not ours
        net.udp(b"\xff" * 6, IP, bytes([10, 0, 9, 255]), 5559, 5558, b"BSL1|W|abcd1234|200|0|0|0|A|")
        time.sleep(0.5)
        assert not any(b"|200|" in data for *_, data in net.others)


def test_address_lease():
    net = FakeNet(b"HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n<p>hi</p>", lease=6)
    with VM(*net.args(), display=False, net=False) as vm:
        vm.wait(r"DHCP bound IP", 90)
        vm.wait(READY)
        time.sleep(10)                      # well past the first lease
        assert net.renewals >= 2, "the lease was not renewed"
        browse(vm, "site.test")
        vm.wait(r"\[web\] 200 http://site\.test/")
        net.silent = True                   # the router goes away until the lease ends
        vm.wait(r"DHCP lease expired", 20)
        net.silent = False
        browse(vm, "site.test")             # asks for a new address first
        vm.wait(r"\[web\] 200 http://site\.test/")
        assert not net.bad, set(net.bad)


# --- Storage ---------------------------------------------------------------

def blank_disk(content=b""):
    f = tempfile.NamedTemporaryFile(suffix=".img", delete=False)
    f.write(content + bytes(1 << 20)[len(content):])
    f.close()
    return f.name


def note_in(disk):
    """The newest note on a disk image, read the way the OS lays it out."""
    raw, best = open(disk, "rb").read(), (0, b"")
    for at in (0, 8192):
        u = lambda i: int.from_bytes(raw[at + i * 4:at + i * 4 + 4], "little")
        if raw[at:at + 4] == b"BVS1" and u(2) > best[0]:
            best = (u(2), raw[at + 32:at + 32 + u(7)])
    return best[1]


def test_notes_survive_a_restart():
    disk = blank_disk()
    with VM(disk=disk) as vm:
        vm.wait(r"new disk")
        vm.wait(READY)
        vm.serial("5")
        vm.serial("Hello from space!\rq is not quit herex\x7f")
        vm.wait(r"\[store\] saved")
        vm.key("shift", "k")
        vm.key("1")
        vm.key("shift", "1")
        vm.key("left")
        vm.key("backspace")
        time.sleep(0.2)
        vm.settle()
        shot(vm, "notes")
        vm.key("esc")
        time.sleep(0.2)
        vm.serial("vq")                     # stereo on, then shut down at once
        assert vm.exited() == 0
    want = b"Hello from space!\nq is not quit hereK!"
    assert note_in(disk) == want, note_in(disk)

    with VM(disk=disk) as vm:               # then restore it, and damage the newest save
        vm.wait(r"settings and notes restored")
        vm.wait(READY)
        vm.serial("5")
        time.sleep(0.5)
        vm.serial("+")
        vm.wait(r"\[store\] saved")
    assert note_in(disk) == want + b"+"
    raw = bytearray(open(disk, "rb").read())
    newest = max((0, 8192), key=lambda at: int.from_bytes(raw[at + 8:at + 12], "little"))
    raw[newest + 40] ^= 1
    open(disk, "wb").write(raw)
    with VM(disk=disk) as vm:
        vm.wait(r"skipped a damaged save")
        vm.wait(r"settings and notes restored")


def test_older_saves_are_read():
    """A 0.2.0 disk, whose saves end right after the note."""
    data = b"".join(n.to_bytes(4, "little") for n in (2, 40, 0, 5)) + b"older".ljust(4000, b"\0")
    summed = (7).to_bytes(4, "little") + len(data).to_bytes(4, "little") + data
    h = 2166136261
    for b in summed:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    disk = blank_disk(b"BVS1" + h.to_bytes(4, "little") + summed)
    with VM(disk=disk) as vm:
        vm.wait(r"settings and notes restored")
        vm.wait(r"\[env\] ready: Ocean Morning", 120)
        vm.serial("5")
        time.sleep(0.5)
        vm.serial("+")
        vm.wait(r"\[store\] saved")
    assert note_in(disk) == b"older+"


def test_foreign_disk_is_left_alone():
    disk = blank_disk(b"somebody's file system")
    before = open(disk, "rb").read()
    with VM(disk=disk) as vm:
        vm.wait(r"leaving it untouched")
        vm.wait(READY)
        vm.serial("5abc")
        time.sleep(2)
        vm.serial("\x1b")
        time.sleep(0.3)
        vm.serial("q")
        assert vm.exited() == 0
    assert open(disk, "rb").read() == before


def main():
    tests = {n[5:]: f for n, f in globals().items() if n.startswith("test_")}
    wanted = sys.argv[1:] or list(tests)
    failed = 0
    for name in wanted:
        t = time.time()
        try:
            tests[name]()
            print(f"ok    {name} ({time.time() - t:.1f} s)", flush=True)
        except Exception:
            failed += 1
            print(f"FAIL  {name}\n{traceback.format_exc()}", flush=True)
    print(f"{len(wanted) - failed} of {len(wanted)} boot tests passed")
    sys.exit(failed != 0)


if __name__ == "__main__":
    main()
