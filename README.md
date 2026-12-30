# BriansSoftwareVisionOS

Clean-room, **GNU AGPL-3.0-or-later** spatial computing operating system for ARM64 hardware and QEMU emulation, powered by `BriansSoftwareNet`.

## Build & Run in QEMU
```bash
./scripts/build_visionos.sh
qemu-system-aarch64 -M virt -cpu cortex-a53 -m 128M \
    -device ramfb \
    -device virtio-keyboard-device \
    -netdev user,id=net0 -device virtio-net-device,netdev=net0 \
    -serial stdio \
    -kernel build/bvisionos.elf
```
