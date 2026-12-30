#!/usr/bin/env bash
set -euo pipefail

mkdir -p build
SHARED_DIR="deps/BriansSoftwareNet"
if [ -d "../BriansSoftwareNet/src" ]; then
    SHARED_DIR="../BriansSoftwareNet"
fi

aarch64-elf-gcc -ffreestanding -fno-builtin -nostdlib \
    -Wl,--no-warn-rwx-segments \
    -Ikernel -I"$SHARED_DIR/include" \
    -T kernel/linker.ld \
    kernel/boot.S kernel/kernel.c \
    "$SHARED_DIR/drivers/ramfb.c" \
    "$SHARED_DIR/drivers/virtio_kbd.c" \
    "$SHARED_DIR/drivers/virtio_net.c" \
    "$SHARED_DIR/src/bs_net.c" \
    ui/vision_shell.c \
    -o build/bvisionos.elf

aarch64-elf-objcopy -O binary build/bvisionos.elf build/bvisionos.bin
echo "Built build/bvisionos.elf and build/bvisionos.bin"
