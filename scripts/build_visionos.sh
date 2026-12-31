#!/usr/bin/env bash
# Build build/bvisionos.elf and build/bvisionos.bin. Uses a BriansSoftwareNet
# checkout next to this one if there is one, and the submodule otherwise.
set -euo pipefail
cd "$(dirname "$0")/.."

net=deps/BriansSoftwareNet
if [ -d ../BriansSoftwareNet/src ]; then
    net=../BriansSoftwareNet
elif [ ! -f "$net/src/bs_net.c" ]; then
    git submodule update --init
fi
make NET="$net" "$@"
echo "Built build/bvisionos.elf and build/bvisionos.bin with $net"
