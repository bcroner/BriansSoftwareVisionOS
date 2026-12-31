#!/usr/bin/env bash
# Boot the OS in a QEMU window. Settings and notes are kept in build/disk.img
# (or in the file named by DISK). A watch running on this computer connects through
# UDP port 5558, which is open to this computer only. Extra arguments go to QEMU.
set -euo pipefail
cd "$(dirname "$0")/.."

[ -f build/bvisionos.elf ] || ./scripts/build_visionos.sh
disk=${DISK:-build/disk.img}
[ -e "$disk" ] || dd if=/dev/zero of="$disk" bs=1024 count=1024 2>/dev/null

exec qemu-system-aarch64 -M virt -cpu cortex-a53 -m 128M \
    -device ramfb \
    -device virtio-keyboard-device -device virtio-tablet-device \
    -netdev "user,id=net0,hostfwd=udp:127.0.0.1:${BVISION_PORT:-5558}-:5558" -device virtio-net-device,netdev=net0 \
    -drive "file=$disk,format=raw,if=none,id=disk0" -device virtio-blk-device,drive=disk0 \
    -serial stdio -kernel build/bvisionos.elf "$@"
