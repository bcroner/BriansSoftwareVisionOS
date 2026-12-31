#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Boot BriansSoftwareVisionOS and BriansSoftwareWatchOS side by side and check that
they talk. Run with `make watch-test`. WATCHOS is a WatchOS checkout; the default is
one next to this repository."""
import glob, os, re, socket, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boot_test import blank_disk, shot
from vm import ROOT, VM

PORT = 5558                                 # fixed: it is where watches look


def watchos():
    here = [os.environ["WATCHOS"]] if os.environ.get("WATCHOS") else \
        [d for d in glob.glob(os.path.join(ROOT, "..", "*")) if os.path.basename(d).lower() == "brianssoftwarewatchos"]
    if not here:
        sys.exit("No WatchOS checkout found. Clone BriansSoftwareWatchOS next to this repository, or set WATCHOS.")
    here = os.path.abspath(here[0])
    for name in ("bs_link.h", "bs_link.c", "test_bs_link.c"):
        a, b = (open(os.path.join(d, "link", name)).read() for d in (ROOT, here))
        assert a == b, f"link/{name} differs between the two repositories"
    subprocess.run([os.path.join(here, "scripts/build_watch_image.sh")], check=True, stdout=subprocess.DEVNULL)
    return os.path.join(here, "build/bwatchos.elf")


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Phone:
    """Stands in for the phone, which the watch gets its data from."""
    def __init__(self):
        self.port = free_port()
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def tell(self, text):
        self.sock.sendto(text.encode(), ("127.0.0.1", self.port))
        time.sleep(0.05)


def main():
    image, disk, phone = watchos(), blank_disk(), Phone()

    def start_vision():
        vm = VM(disk=disk, net=f"udp:127.0.0.1:{PORT}-:5558")
        vm.wait(r"\[boot\] ready")
        return vm

    def start_watch():
        vm = VM(image=image, net=f"udp:127.0.0.1:{phone.port}-:5555")
        vm.wait(r"\[WatchOS\] Ready")
        return vm

    vision, watch = start_vision(), start_watch()
    try:
        # They find each other, but nothing personal moves before it is allowed.
        code = vision.wait(r"\[watch\] ([0-9A-F]{4}) connected, not paired")[1]
        watch.wait(r"\[Vision\] connected")
        phone.tell("@HR|72")
        phone.tell("OLD|From before pairing")
        watch.serial("  w\r")               # out of Messages to the grid, back one app: Vision
        time.sleep(1)
        assert "OLD" not in vision.log and "KEY" not in vision.log
        print(f"ok    found each other, code {code}")

        vision.serial("6")
        vision.wait(r"open Watch")
        vision.settle()
        shot(vision, "watch_asks")
        vision.serial("\t\r")
        vision.wait(r"\[watch\] paired")
        watch.wait(r"\[Vision\] paired")
        vision.wait(r"\[watch\] SYNC\|1")
        vision.wait(r"\[watch\] MSG\|1\|OLD\|From before pairing")
        assert "banner: OLD" not in vision.log
        print("ok    paired once, earlier messages came along quietly")

        phone.tell("@TIME|%d|-480" % time.time())
        vision.wait(r"local time set")
        phone.tell("@ACT|480|26|11")
        phone.tell("@HR|72")
        t = time.time()
        phone.tell("SOPHIE|Lunch at 12:30?")
        vision.wait(r"banner: SOPHIE")
        delay = time.time() - t
        vision.settle()
        shot(vision, "watch_connected")
        print(f"ok    time, heart rate, activity and messages ({delay * 1000:.0f} ms for a message)")

        # Headset to watch. Controls: close, workout, timer, messages..., note, send, find, unpair
        vision.serial("x6")
        time.sleep(0.5)
        vision.serial("\t\r")
        time.sleep(0.2)
        n = len(re.findall(r"\[Vision\] WORKOUT", watch.log))
        assert n >= 1, watch.log
        vision.serial("\t\t\r")             # timer, then the newest message
        watch.wait(r"\[Vision\] CLEAR\|2")
        watch.wait(r"cleared: SOPHIE")
        vision.wait(r"\[watch\] GONE\|2")
        vision.serial("x6")
        time.sleep(0.5)
        vision.serial("\t\t\t\t\r")         # workout, timer, OLD, the note field
        time.sleep(0.2)
        vision.serial("On my way, q|x\r")
        watch.wait(r"\[Vision\] NOTE\|VISION\|On my way, q\|x")
        vision.wait(r"\[watch\] MSG\|3\|VISION\|On my way, q\|x")
        assert "banner: VISION" not in vision.log
        print("ok    workout, clearing a message and a note, from the headset")

        # The watch steers.
        def at(name):
            return re.findall(r"screen=(\w+)", watch.log)[-1] == name

        while not at("VISION"):             # from anywhere: the grid, then app after app
            while not at("GRID"):
                watch.serial(" ")
                time.sleep(0.15)
            watch.serial("w\r")
            time.sleep(0.15)
        watch.serial("b")                   # Home
        time.sleep(6)                       # the banner goes away
        vision.serial("6")
        time.sleep(2)
        vision.settle(still=0.4)            # the workout's clock ticks every second
        shot(vision, "watch")
        watch.serial("b")
        time.sleep(0.6)
        watch.serial("ss")                  # Web, Photos
        time.sleep(0.6)
        shot(watch, "watch_remote")
        t = time.time()
        watch.serial("\r")
        vision.wait(r"open Photos")
        print(f"ok    the watch opened Photos ({(time.time() - t) * 1000:.0f} ms)")
        for _ in range(20):                 # a burst of presses all count
            watch.serial("-", gap=0.01)
        vision.wait(r"\[store\] saved")
        for _ in range(30):
            watch.serial("=", gap=0.01)
        time.sleep(1)
        phone.tell("@HR|75")

        # Restarts, one after the other: no second pairing, nothing announced twice.
        watch.close()
        vision.wait(r"\[watch\] out of reach", 15)
        watch = start_watch()
        vision.wait(rf"\[watch\] {code} connected\n")
        vision.wait(r"\[watch\] SYNC\|0")
        phone.tell("KEEP|this one")
        vision.wait(r"banner: KEEP")
        vision.serial("q")
        assert vision.exited() == 0
        vision.close()
        vision = start_vision()
        vision.wait(rf"\[watch\] {code} connected\n")
        vision.wait(r"MSG\|1\|KEEP\|this one")
        assert "banner" not in vision.log and "local time set" not in vision.log
        print("ok    both reconnect by themselves after a restart")

        # Find my watch; and the watch's own switch.
        vision.serial("6")
        time.sleep(0.5)
        vision.serial("\t" * 6 + "\r")      # workout, timer, KEEP, note, send, find
        watch.wait(r"\[Vision\] FIND\|1")
        time.sleep(0.3)
        shot(watch, "watch_found")
        watch.serial(" ")
        watch.wait(r"\[Vision\] found")
        for vm in (vision, watch):
            assert "PANIC" not in vm.log, vm.log
        print("ok    find my watch")

        # Unpairing puts it back to asking.
        vision.serial("x6")
        time.sleep(0.5)
        vision.serial("\t" * 7 + "\r")
        time.sleep(0.2)
        vision.serial("\r")
        vision.wait(r"\[watch\] unpaired")
        time.sleep(0.5)
        phone.tell("SECRET|not for the headset")
        time.sleep(1)
        assert "SECRET" not in vision.log
        print("ok    after unpairing the watch keeps to itself")
    except BaseException:
        print("--- vision ---\n" + vision.log[-1500:] + "\n--- watch ---\n" + watch.log[-1500:])
        raise
    finally:
        vision.close()
        watch.close()
    print("the two systems talk to each other")


if __name__ == "__main__":
    main()
