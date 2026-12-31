# BriansSoftwareVisionOS

Clean-room, **GNU AGPL-3.0-or-later** spatial computing operating system for 64-bit ARM, powered by `BriansSoftwareNet`. It boots on bare (virtual) hardware in QEMU, with no Linux or other OS underneath.

![Home, in front of the Mount Hood environment](docs/home.png)

- **Windows in space**: each app is a window you can place anywhere around you, near or far. Lean and turn, and it stays put.
- **Look and pinch**: controls light up when you look at them. The mouse stands in for your eyes and its button for the pinch.
- **Stereo**: a side-by-side picture for each eye.
- **Environments**: Mount Hood, Desert Night, Ocean Morning and Northern Lights, with an immersion level that blends them into the room.
- **Apps**: Home, Web, Photos, Environments, Notes and Settings.

| Photos: layers with real depth | Stereo |
|---|---|
| ![Photos](docs/photos.png) | ![Stereo](docs/stereo.png) |

## Build and run

You need an AArch64 GCC and QEMU.

```bash
# macOS
brew install aarch64-elf-gcc qemu
# Debian or Ubuntu
sudo apt install gcc-aarch64-linux-gnu qemu-system-arm make

git clone --recurse-submodules https://github.com/bcroner/BriansSoftwareVisionOS.git
cd BriansSoftwareVisionOS
make run
```

`make run` keeps your settings and note in `build/disk.img`. `make clean` deletes that file along with the rest of `build/`; to keep it elsewhere, use `DISK=~/vision.img make run`.

## Controls

| | |
|---|---|
| Mouse | Look |
| Click | Pinch |
| Drag a title bar | Move a window |
| Wheel over a title bar | Push a window away or pull it closer |
| Drag the scenery, or arrow keys | Turn your head |
| Wheel over the scenery, or `-` and `=` | Immersion |
| Wheel, PgUp, PgDn | Scroll |
| `Tab` or `s`, `w`, Enter | Next control, previous control, pinch |
| `a` `d` `e` `c` | Lean left, right, forward, back |
| `1` to `6` | Home, Web, Photos, Environments, Notes, Settings |
| `h` or Esc, `x` | Home, close window |
| Space | Room or environment |
| `v`, `r` | Stereo, recenter |
| `q` | Shut down |

While you type an address or a note, letters go there; Esc gives the shortcuts back. All keys also work from the serial console.

## Limits

- It runs on QEMU's `virt` machine. There are no drivers for a physical headset, so head movement comes from the keyboard and mouse, and the "passthrough" room is drawn, not filmed.
- Web shows text, headings and links from `http://` pages. There is no HTTPS, so most of today's web is out of reach, and there are no images, styles or scripts.
- The clock shows UTC.

## Tests

`make test` runs the unit tests on your machine, then boots the real image in QEMU and uses it: windows, stereo depth, web pages over a clean and a deliberately bad network, notes across restarts, and damaged or foreign disks. Set `SHOTS=folder` to keep the screenshots.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for how it is put together.

## License

GNU AGPL-3.0-or-later, see [LICENSE](LICENSE). The bitmap font is made from Inter, under the SIL Open Font License; see [assets/README.md](assets/README.md).
