# How it works

```
kernel/    boot, exception vectors, MMU, timer interrupt, power off, main loop
drivers/   virtio transport, keyboard/tablet/mouse, ramfb display, saved state on disk
net/       non-blocking DNS + TCP + HTTP client, URL and HTML handling
ui/        3D compositor, environments, window shell, apps
link/      the messages exchanged with BriansSoftwareWatchOS
lib/       string, formatting, date and maths helpers
deps/      BriansSoftwareNet: virtio-net driver, DHCP, ARP replies
```

**Boot.** `boot.S` drops from EL2 if needed, enables FP/SIMD, sets the vectors and
clears BSS. `mmu.c` maps RAM as cacheable memory and 0x08000000-0x0fffffff as
devices, and leaves address 0 unmapped. Any CPU fault prints ESR, ELR, FAR and
LR to the serial port and powers off.

**Main loop.** One thread, woken by a 100 Hz timer interrupt, with `wfi` in
between. Each pass polls the network, delivers input, updates the shell and
draws a frame if something changed. Interrupt code uses general registers only,
so FP/SIMD state is never saved.

**Compositor.** Every app draws into its own 800x520 surface, which is a quad
somewhere in the room. For each screen row the exact span covered by a quad is
solved from the inverse of its plane matrix, so no polygon clipping is needed,
and the texture is sampled with perspective correction every 16 pixels. In
stereo the scene is drawn twice, with the eyes 63 mm apart. Photos draws three
picture layers behind its window, clipped to the window opening.

**Gaze and pinch.** The pointer is the gaze and the button is the pinch. The
gaze is cast as a ray from between the eyes and mapped to window coordinates.
Apps use an immediate-mode UI: a control reports whether it is looked at or was
pinched while it is being drawn.

**Surroundings.** Two 4096x1536 panoramas, the simulated room and the chosen
environment, are painted in the idle time of the main loop and blended by the
angle from straight ahead according to the immersion level.

**Network.** BriansSoftwareNet brings the link up. Its DNS and HTTP calls
busy-wait, so `net/netstack.c` does those itself as a state machine that never
blocks: one connection at a time, in-order data only, retransmission with
back-off, and up to 256 KiB per page.

**Watch.** `link/` is shared with BriansSoftwareWatchOS and must be the same in
both repositories; `make watch-test` checks that. It turns UDP port 5558 into
two streams of events, each delivered once and in order, plus a state that each
side repeats every second. The watch always speaks first, so the two can sit
behind separate NATs, as two QEMU machines do. `ui/watch.c` lists the messages.

**Saved state.** Settings and the note are written to the first 16 KiB of a
virtio-blk disk, alternating between two checksummed slots. A disk that holds
anything else there is not written to.
