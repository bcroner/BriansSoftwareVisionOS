# SPDX-License-Identifier: AGPL-3.0-or-later
# make            build/bvisionos.elf and build/bvisionos.bin
# make run        boot it in QEMU with a window
# make test       unit tests on this machine, then boot tests in QEMU
NET ?= deps/BriansSoftwareNet
BUILD := build

# First cross toolchain found: Homebrew's, a bare-metal one, or Debian's.
CROSS ?= $(shell for p in aarch64-elf- aarch64-none-elf- aarch64-linux-gnu-; do \
	command -v $${p}gcc >/dev/null 2>&1 && { echo $$p; break; }; done)
CC := $(CROSS)gcc

CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-builtin -fno-common \
	-fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
	-fno-strict-aliasing -mcpu=cortex-a53 -mno-outline-atomics \
	-Ikernel -Idrivers -Inet -Iui -Ilib -Ilink -I$(NET)/include
LDFLAGS := -nostdlib -static -no-pie -T kernel/linker.ld \
	-Wl,--build-id=none -Wl,-z,max-page-size=4096

SRC := kernel/boot.S kernel/vectors.S kernel/exception.c kernel/mmu.c kernel/kernel.c \
	$(wildcard drivers/*.c net/*.c ui/*.c lib/*.c) link/bs_link.c assets/font.S \
	$(NET)/drivers/virtio_net.c $(NET)/src/bs_net.c
OBJ := $(patsubst %,$(BUILD)/obj/%.o,$(notdir $(SRC)))
VPATH := $(sort $(dir $(SRC)))

.PHONY: all run test unit boot-test watch-test clean
all: $(BUILD)/bvisionos.bin

$(NET)/src/bs_net.c:
	git submodule update --init

$(BUILD)/obj/%.o: % | $(BUILD)/obj
	@test -n "$(CROSS)" || { echo "No AArch64 GCC found. See README.md."; exit 1; }
	$(CC) $(CFLAGS) $(EXTRA) -MMD -MP -c $< -o $@

# Interrupt code runs without saving FP/SIMD state, so it must not use any.
$(BUILD)/obj/exception.c.o: EXTRA := -mgeneral-regs-only
# Do not let GCC turn memcpy into a call to itself.
$(BUILD)/obj/klib.c.o: EXTRA := -fno-tree-loop-distribute-patterns
# Per-pixel code is worth the extra size.
$(BUILD)/obj/environment.c.o $(BUILD)/obj/photos.c.o $(BUILD)/obj/scene.c.o: EXTRA := -O3 -ffast-math
$(BUILD)/obj/font.S.o: assets/font.bin

$(BUILD)/obj:
	mkdir -p $@

$(BUILD)/bvisionos.elf: $(OBJ) kernel/linker.ld
	$(CC) $(LDFLAGS) $(OBJ) -o $@

$(BUILD)/bvisionos.bin: $(BUILD)/bvisionos.elf
	$(CROSS)objcopy -O binary $< $@

run: all
	./scripts/run_qemu.sh

HOST_CC ?= cc
unit: | $(BUILD)/obj
	$(HOST_CC) -std=gnu11 -g -Wall -Wextra -fsanitize=address,undefined -DBV_HOST_TEST \
		-Ilib -Inet -Iui tests/unit_tests.c lib/klib.c net/http.c ui/scene.c -lm -o $(BUILD)/unit_tests
	$(BUILD)/unit_tests
	$(HOST_CC) -g -Wall -Wextra -fsanitize=address,undefined \
		link/test_bs_link.c link/bs_link.c -o $(BUILD)/link_tests
	$(BUILD)/link_tests

boot-test: all
	python3 tests/boot_test.py

watch-test: all
	python3 tests/watch_test.py

test: unit boot-test

clean:
	rm -rf $(BUILD)

-include $(OBJ:.o=.d)
