# x86 OS build.
#
# Toolchain: clang/clang++ (any recent version, including Apple's) emits
# 32-bit ELF objects; tools/ld.py links them (no GNU ld / lld required);
# tools/mkext2.py builds the ext2 disk image.  QEMU runs the result.
#
# make — kernel, user programs, disk
# make run — QEMU window with serial output here
# make run-nographic — serial only
# make test — boot headless and check the disk
# make debug — GDB on port 1234
# make disk — reset the guest disk
# make demo-gif — record the demo
# make tools — fetch QEMU and e2fsprogs
# make clean
#
# make run APPEND=crash=stack — pass a kernel argument

CXX     := clang++
CC      := clang
PYTHON  := python3
LD      := $(PYTHON) tools/ld.py
MKEXT2  := $(PYTHON) tools/mkext2.py
QEMU    ?= $(firstword $(wildcard tools/brew/bin/qemu-system-i386) $(shell command -v qemu-system-i386 2>/dev/null))
E2FSCK  ?= $(firstword $(wildcard tools/brew/bin/e2fsck) $(shell command -v e2fsck 2>/dev/null))
RESDIR  := $(shell $(CXX) -print-resource-dir)

BUILD   := build
KERNEL  := $(BUILD)/kernel.elf
DISK    := $(BUILD)/disk.img
DISK_MB := 32

ARCH    := --target=i686-unknown-none-elf -march=i686 -mno-sse -mno-sse2 -mno-mmx -mno-80387
COMMON  := $(ARCH) -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-common \
           -fno-omit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables \
           -fno-addrsig -nostdinc -isystem $(RESDIR)/include -O2 -g0 -Wall -Wextra \
           -Wno-unused-parameter -MMD -MP
CXXSTD  := -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit

KERNEL_CXXFLAGS := $(COMMON) $(CXXSTD) -Ikernel -Iinclude
KERNEL_ASFLAGS  := $(ARCH) -Ikernel

KERNEL_CPP := $(shell find kernel -name '*.cpp' | sort)
KERNEL_ASM := $(shell find kernel -name '*.S' | sort)
KERNEL_OBJ := $(patsubst %.S,$(BUILD)/%.o,$(KERNEL_ASM)) $(patsubst %.cpp,$(BUILD)/%.o,$(KERNEL_CPP))

# User programs
USER_CXXFLAGS := $(COMMON) $(CXXSTD) -Iuser/lib -Iinclude
USER_LIB_CPP  := $(shell find user/lib -name '*.cpp' 2>/dev/null | sort)
USER_LIB_ASM  := $(shell find user/lib -name '*.S' 2>/dev/null | sort)
USER_LIB_OBJ  := $(patsubst %.S,$(BUILD)/%.o,$(USER_LIB_ASM)) $(patsubst %.cpp,$(BUILD)/%.o,$(USER_LIB_CPP))
USER_PROGS    := $(basename $(notdir $(wildcard user/bin/*.cpp)))
USER_BINS     := $(addprefix $(BUILD)/rootfs/bin/,$(USER_PROGS))
ROOTFS_FILES  := $(shell find rootfs -type f 2>/dev/null)

QEMU_COMMON := -m 128M -kernel $(KERNEL) \
               -drive file=$(DISK),format=raw,if=ide,index=0,media=disk \
               -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot

.PHONY: all run run-nographic test debug clean disk tools demo-gif
.SECONDARY:
all: $(KERNEL) $(BUILD)/.disk-programs

$(BUILD)/kernel/%.o: kernel/%.cpp
	@mkdir -p $(dir $@)
	@echo "  CXX     $<"
	@$(CXX) $(KERNEL_CXXFLAGS) -c $< -o $@

$(BUILD)/kernel/%.o: kernel/%.S
	@mkdir -p $(dir $@)
	@echo "  AS      $<"
	@$(CC) $(KERNEL_ASFLAGS) -c $< -o $@

$(KERNEL): $(KERNEL_OBJ) tools/ld.py
	@echo "  LD      $@"
	@$(LD) -o $@ --base 0xC0100000 --phys-offset 0xC0000000 --phys-entry \
	       --entry _start --ksyms --map $(BUILD)/kernel.map $(KERNEL_OBJ)

$(BUILD)/user/%.o: user/%.cpp
	@mkdir -p $(dir $@)
	@echo "  CXX     $<"
	@$(CXX) $(USER_CXXFLAGS) -c $< -o $@

$(BUILD)/user/%.o: user/%.S
	@mkdir -p $(dir $@)
	@echo "  AS      $<"
	@$(CC) $(ARCH) -c $< -o $@

$(BUILD)/rootfs/bin/%: $(BUILD)/user/bin/%.o $(USER_LIB_OBJ) tools/ld.py
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(LD) -o $@ --base 0x00400000 --entry _start $(USER_LIB_OBJ) $<
	@chmod 755 $@

# Stage the root file system: static files from rootfs/ plus /bin programs.
STAGE := $(BUILD)/rootfs-stage
$(STAGE)/.stamp: $(USER_BINS) $(ROOTFS_FILES)
	@rm -rf $(STAGE) && mkdir -p $(STAGE)/bin
	@if [ -d rootfs ]; then cp -R rootfs/. $(STAGE)/; fi
	@if [ -n "$(USER_BINS)" ]; then cp -p $(USER_BINS) $(STAGE)/bin/; fi
	@touch $@

# Reuse the guest disk between boots.
$(DISK): | $(STAGE)/.stamp
	@echo "  MKEXT2  $@"
	@$(MKEXT2) --size-mb $(DISK_MB) --block-size 1024 --label x86os --test-files $@ $(STAGE)

disk: $(STAGE)/.stamp
	@rm -f $(DISK)
	@$(MAKE) --no-print-directory $(DISK)

# Rebuilding after program changes wipes the old disk.
$(BUILD)/.disk-programs: $(STAGE)/.stamp
	@if [ -f $(DISK) ]; then echo "  NOTE    programs changed: rebuilding $(DISK)"; rm -f $(DISK); fi
	@$(MAKE) --no-print-directory $(DISK)
	@touch $@

KARGS := $(if $(APPEND),-append "$(APPEND)",)

# signal=off: Ctrl-C in this terminal goes to the OS (kills the foreground
# program) instead of killing QEMU.  Quit with `poweroff` or by closing the window.
run: all
	$(QEMU) $(QEMU_COMMON) $(KARGS) -chardev stdio,id=con,signal=off -serial chardev:con

run-nographic: all
	$(QEMU) $(QEMU_COMMON) $(KARGS) -nographic

debug: all
	$(QEMU) $(QEMU_COMMON) $(KARGS) -chardev stdio,id=con,signal=off -serial chardev:con -s -S

# Boots a pristine copy of the disk with "test" on the kernel command line:
# core + ext2 + ring-3 process tests, then e2fsck on the modified image.
test: $(KERNEL) $(STAGE)/.stamp
	@echo "  MKEXT2  $(BUILD)/test-disk.img"
	@$(MKEXT2) --size-mb $(DISK_MB) --block-size 1024 --label x86os --test-files $(BUILD)/test-disk.img $(STAGE)
	@$(PYTHON) tools/run_tests.py --qemu "$(QEMU)" --kernel $(KERNEL) --disk $(BUILD)/test-disk.img \
	    --e2fsck "$(E2FSCK)" --log $(BUILD)/test.log

# Records demo.gif: boots a fresh disk, types a scripted session on the
# emulated PS/2 keyboard and captures the VGA screen (about one minute).
demo-gif: $(KERNEL) $(STAGE)/.stamp
	@$(MKEXT2) --size-mb $(DISK_MB) --block-size 1024 --label x86os --test-files $(BUILD)/demo-disk.img $(STAGE)
	@$(PYTHON) tools/record_demo.py --qemu "$(QEMU)" --kernel $(KERNEL) --disk $(BUILD)/demo-disk.img \
	    --out demo.gif --workdir $(BUILD) --verify --stills

tools:
	$(PYTHON) tools/fetch_tools.py

clean:
	rm -rf $(BUILD)

-include $(KERNEL_OBJ:.o=.d) $(USER_LIB_OBJ:.o=.d)
