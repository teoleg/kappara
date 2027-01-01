# Single-arch build: QEMU `virt` (generic aarch64) -- the on-ramp to
# AWS EC2 Graviton (see docs/AWS.md).  Pi-specific drivers used to
# live alongside this in arch/aarch64/; they're now in attic/raspi3b/
# for history.  Reinstating them means copying the files back and
# restoring the aarch64 ARCH branch that was here.
BUILD   := build

# The cross compiler.  On Debian and Ubuntu it is the package
# gcc-aarch64-linux-gnu.  A computer that has none (a Mac has no such
# package) gets one with `make cross`, which unpacks it into cross/.
# When cross/ holds a compiler, that one is used.
CROSS_VERSION := 15.2.1-1.1
CROSS_DIR     := cross/xpack-aarch64-none-elf-gcc-$(CROSS_VERSION)
ifneq ($(wildcard $(CROSS_DIR)/bin/aarch64-none-elf-gcc),)
CROSS   ?= $(abspath $(CROSS_DIR))/bin/aarch64-none-elf-
endif
CROSS   ?= aarch64-linux-gnu-
ARCH_CFLAGS := -mcpu=cortex-a72 -mgeneral-regs-only \
               -Iuts/aarch64 -DPLATFORM_VIRT
LINKER_LD   := uts/virt/linker.ld
USER_BUILD  := build/user
USER_BIN    := $(USER_BUILD)/init.bin
USERBLOB_EXTRA_DEP := $(USER_BIN)
ARCH_OBJS   := \
    $(BUILD)/uts/virt/boot.o \
    $(BUILD)/uts/aarch64/uart.o \
    $(BUILD)/uts/aarch64/vectors.o \
    $(BUILD)/uts/aarch64/trap.o \
    $(BUILD)/uts/aarch64/mmu.o \
    $(BUILD)/uts/aarch64/switch.o \
    $(BUILD)/uts/aarch64/thread.o \
    $(BUILD)/uts/aarch64/fpsimd.o \
    $(BUILD)/uts/aarch64/fpsimd_asm.o \
    $(BUILD)/uts/aarch64/copyinout.o \
    $(BUILD)/uts/virt/timer.o \
    $(BUILD)/uts/virt/ipi.o \
    $(BUILD)/uts/virt/psci.o \
    $(BUILD)/uts/virt/fdt.o \
    $(BUILD)/uts/virt/gic.o \
    $(BUILD)/uts/virt/framebuffer.o \
    $(BUILD)/uts/virt/fbcon.o \
    $(BUILD)/uts/virt/mailbox.o \
    $(BUILD)/uts/virt/miniuart.o \
    $(BUILD)/uts/virt/slip-stubs.o \
    $(BUILD)/uts/virt/virtio_net.o \
    $(BUILD)/uts/virt/virtio_blk.o \
    $(BUILD)/uts/virt/virtio_model.o \
    $(BUILD)/uts/virt/virtio_console.o \
    $(BUILD)/uts/virt/telnetd.o \
    $(BUILD)/uts/virt/efi_main.o \
    $(BUILD)/uts/virt/acpi.o \
    $(BUILD)/uts/virt/pcie.o \
    $(BUILD)/uts/virt/nvme.o \
    $(BUILD)/uts/virt/ena.o \
    $(BUILD)/uts/virt/pl031.o \
    $(BUILD)/uts/aarch64/userblob.o \
    $(BUILD)/uts/aarch64/helloblob.o \
    $(BUILD)/uts/aarch64/usrblobs.o \
    $(BUILD)/usrsrc.o
KERNEL_OBJS := \
    $(BUILD)/uts/os/core/printk.o \
    $(BUILD)/uts/os/core/clock.o \
    $(BUILD)/uts/os/core/pmm.o \
    $(BUILD)/uts/os/core/string.o \
    $(BUILD)/uts/os/core/kmem.o \
    $(BUILD)/uts/os/core/klog.o \
    $(BUILD)/uts/os/core/uaccess.o \
    $(BUILD)/uts/os/core/kallsyms.o \
    $(BUILD)/uts/os/core/ftrace.o \
    $(BUILD)/uts/os/proc/process.o \
    $(BUILD)/uts/os/proc/sched.o \
    $(BUILD)/uts/os/proc/eevdf.o \
    $(BUILD)/uts/os/proc/signal.o \
    $(BUILD)/uts/os/proc/syscall.o \
    $(BUILD)/uts/os/fs/vfs.o \
    $(BUILD)/uts/os/fs/ramdisk.o \
    $(BUILD)/uts/os/fs/kfs.o \
    $(BUILD)/uts/os/fs/procfs.o \
    $(BUILD)/uts/os/io/streams.o \
    $(BUILD)/uts/os/io/cdevsw.o \
    $(BUILD)/uts/os/io/bdevsw.o \
    $(BUILD)/uts/os/io/buf.o \
    $(BUILD)/uts/os/io/bram.o \
    $(BUILD)/uts/os/io/modeldev.o \
    $(BUILD)/uts/os/io/stream_head.o \
    $(BUILD)/uts/os/io/poll.o \
    $(BUILD)/uts/os/io/vt.o \
    $(BUILD)/uts/os/io/vt_test.o \
    $(BUILD)/uts/os/io/ldterm.o \
    $(BUILD)/uts/os/io/tty.o \
    $(BUILD)/uts/os/net/netif.o \
    $(BUILD)/uts/os/net/arp.o \
    $(BUILD)/uts/os/net/dl.o \
    $(BUILD)/uts/os/net/ipv4.o \
    $(BUILD)/uts/os/net/icmp.o \
    $(BUILD)/uts/os/net/udp.o \
    $(BUILD)/uts/os/net/tcp.o \
    $(BUILD)/uts/os/net/pktfilter.o \
    $(BUILD)/uts/os/net/lo.o \
    $(BUILD)/uts/os/user/user.o \
    $(BUILD)/uts/os/main.o
KSYM_STUB_OBJ := $(BUILD)/uts/aarch64/kallsyms_stub.o
KSYM_OBJ      := $(BUILD)/uts/aarch64/kallsyms.o
KSYM_SRC      := $(BUILD)/uts/aarch64/kallsyms.S
ELF           := $(BUILD)/kernel.elf
KERNEL        := $(BUILD)/kernel.img
QEMU          := qemu-system-aarch64
# FTP needs the control port (21 -> host 2121) plus a small range
# of data ports (30000..30007 -> host 30000..30007) for PASV.  The
# range must match cmd/ftpd.c's PASV_BASE / PASV_N.
# CPUs of the virtual machine; kappara uses up to 4.
SMP           ?= 4
QEMU_ARGS     := -M virt,gic-version=3 -cpu cortex-a72 -smp $(SMP) -nographic -m 256 \
                 -global virtio-mmio.force-legacy=false \
                 -netdev user,id=n0,hostfwd=tcp::2323-:23,hostfwd=tcp::2121-:21,hostfwd=tcp::30000-:30000,hostfwd=tcp::30001-:30001,hostfwd=tcp::30002-:30002,hostfwd=tcp::30003-:30003,hostfwd=tcp::30004-:30004,hostfwd=tcp::30005-:30005,hostfwd=tcp::30006-:30006,hostfwd=tcp::30007-:30007 \
                 -device virtio-net-device,netdev=n0

CC      := $(CROSS)gcc
LD      := $(CROSS)ld
OBJCOPY := $(CROSS)objcopy

CFLAGS  := -Wall -Wextra -Werror -std=gnu11 \
           -ffreestanding -nostdlib -nostartfiles \
           -fno-stack-protector -fno-pie -fno-pic \
           $(ARCH_CFLAGS) \
           -Iinclude \
           -MMD -MP \
           -O2 -g

# Function tracing: `make TRACE=1` turns on gcc's -finstrument-functions
# so every C function entry/exit calls into uts/os/core/ftrace.c.  A handful
# of TUs MUST opt out -- otherwise the hook recurses through them while
# recording or while dumping the trace itself.  The opt-out list is the
# trace plumbing + everything it uses transitively:
#   ftrace.c    the tracer itself (would recurse on its own hooks)
#   printk.c    used by kprintf-based dump path
#   uart.c      used by printk
#   string.c    kmemset/kmemcpy are called from every code path; tracing
#               them would multiply event volume for zero diagnostic value
#   kallsyms.c  used by the dump's symbol-name formatter
TRACE ?= 0
ifeq ($(TRACE),1)
    CFLAGS += -finstrument-functions
endif

# Files that must NEVER be instrumented (whether TRACE is on or off):
NOINST_OBJS := \
    $(BUILD)/uts/os/core/ftrace.o \
    $(BUILD)/uts/os/core/printk.o \
    $(BUILD)/uts/os/core/string.o \
    $(BUILD)/uts/os/core/kallsyms.o
NOINST_OBJS += $(BUILD)/uts/aarch64/uart.o

$(NOINST_OBJS): CFLAGS += -fno-instrument-functions

# Strip -finstrument-functions from .S compilation: it is a C-only
# pass that GCC complains about when asked to handle an assembly file.
ASFLAGS := $(filter-out -finstrument-functions, $(CFLAGS))
LDFLAGS := -nostdlib -static

LIBGCC  := $(shell $(CC) -print-libgcc-file-name 2>/dev/null)
ifeq ($(LIBGCC)$(filter cross clean,$(MAKECMDGOALS)),)
$(info There is no cross compiler: $(CC) does not run.  "make cross" fetches one, see docs/DEVELOP.md.)
endif

OBJS := $(ARCH_OBJS) $(KERNEL_OBJS)
DEPS := $(OBJS:.o=.d)

# Version: 0.<number of commits>, so every push is newer than the last.  A
# shallow clone cannot count them (CI checks out with fetch-depth 0); it and
# a tree without git say 0.0 rather than something wrong.
VERSION := 0.$(shell [ "$$(git rev-parse --is-shallow-repository 2>/dev/null)" = false ] \
                     && git rev-list --count HEAD || echo 0)

.PHONY: all run clean FORCE

# Pin the default goal explicitly -- the `-include $(DEPS)` below would
# otherwise promote whichever .d file loads first to be the default
# target (its first rule wins).
.DEFAULT_GOAL := all

# In every build: nothing crosses the border between kappara and the iPhone app (docs/APP.md).
.PHONY: check-border
check-border:
	@python3 tools/check-border.py

all: check-border $(KERNEL)

# Rewritten only when the version changed, so nothing rebuilds otherwise.
$(BUILD)/version.h: FORCE
	@mkdir -p $(BUILD)
	@echo '#define KAPPARA_VERSION "$(VERSION)"' | cmp -s - $@ \
	    || echo '#define KAPPARA_VERSION "$(VERSION)"' > $@

$(BUILD)/uts/os/main.o: $(BUILD)/version.h
$(BUILD)/uts/os/main.o: CFLAGS += -I$(BUILD)

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Two-pass link for kallsyms.  Pass 1 uses the stub (empty table) so
# we have an ELF to nm; tools/gen_kallsyms.sh emits the populated
# table; pass 2 relinks with the real .kallsyms object.  The .kallsyms
# section is placed after BSS in the linker script so growing it does
# not shift any code/data addresses between passes -- the addresses
# captured in pass 1 stay valid in pass 2.

$(BUILD)/kernel.tmp.elf: $(OBJS) $(KSYM_STUB_OBJ) $(LINKER_LD)
	$(LD) $(LDFLAGS) -T $(LINKER_LD) -o $@ $(OBJS) $(KSYM_STUB_OBJ) $(LIBGCC)

$(KSYM_SRC): $(BUILD)/kernel.tmp.elf tools/gen_kallsyms.sh
	@mkdir -p $(dir $@)
	./tools/gen_kallsyms.sh $(CROSS)nm $< > $@

$(KSYM_OBJ): $(KSYM_SRC)
	$(CC) $(ASFLAGS) -c $< -o $@

$(ELF): $(OBJS) $(KSYM_OBJ) $(LINKER_LD)
	$(LD) $(LDFLAGS) -T $(LINKER_LD) -o $@ $(OBJS) $(KSYM_OBJ) $(LIBGCC)

$(KERNEL): $(ELF) | check-border
	$(OBJCOPY) -O binary $< $@
	@# AWS.md stage B: pad the file so its size matches the PE
	@# SizeOfImage we baked into the header.  Without this the
	@# .text section's SizeOfRawData (= __kernel_end - __kernel_start
	@# - 0x1000) extends past the actual file end (objcopy doesn't
	@# carry trailing BSS bytes), and EDK II's PE loader refuses
	@# with EFI_UNSUPPORTED.
	@./tools/pad_pe.py $@

# Foreground exec so QEMU owns the controlling TTY -- otherwise
# `-nographic` shows the boot splash + shell prompt but stdin
# keystrokes never reach QEMU (they go to whatever's in the
# terminal's foreground process group, which would be `wait`,
# not us).  Quit with Ctrl-A x (QEMU's `-nographic` escape).
run: $(KERNEL)
	@exec $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL)

# AWS.md stage G: produce a single GPT-partitioned raw image with an
# ESP (FAT32) carrying our kernel as \EFI\BOOT\BOOTAA64.EFI.  Upload
# the result to S3 and import as an AMI on EC2.  Locally the same
# image boots under QEMU + AAVMF -- see `make ami-run`.
AMI_IMG := $(BUILD)/kappara-ami.img

.PHONY: ami ami-run
ami: $(AMI_IMG)
$(AMI_IMG): $(KERNEL) tools/make-ami.sh
	@./tools/make-ami.sh $(KERNEL) $@

# Smoke-boot the AMI under AAVMF.  Needs qemu-efi-aarch64 +
# parted/dosfstools/mtools installed.  Brings up a second NVMe
# namespace as /home so kappara's stage F.1 mount finds it; a
# real EC2 instance would attach this as a second EBS volume.
AMI_HOME    := $(BUILD)/kappara-ami-home.img
AMI_VARS    := $(BUILD)/kappara-ami-vars.fd
AAVMF_CODE  := /usr/share/AAVMF/AAVMF_CODE.fd
AAVMF_VARS  := /usr/share/AAVMF/AAVMF_VARS.fd

ami-run: $(AMI_IMG)
	@cp $(AAVMF_VARS) $(AMI_VARS)
	@[ -f $(AMI_HOME) ] || truncate -s 64M $(AMI_HOME)
	@exec $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic -m 256 \
	    -global virtio-mmio.force-legacy=false \
	    -drive if=pflash,format=raw,readonly=on,file=$(AAVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(AMI_VARS) \
	    -drive id=ami,format=raw,if=none,file=$(AMI_IMG) \
	    -device virtio-blk-device,drive=ami,bootindex=1 \
	    -drive id=home,format=raw,if=none,file=$(AMI_HOME) \
	    -device nvme,drive=home,serial=kappara-home \
	    -netdev user,id=n0 \
	    -device virtio-net-device,netdev=n0

# A ready-made UTM virtual machine, for running kappara on an iPhone
# (UTM SE from the App Store).  See docs/PHONE.md.
# The version is part of the VM name because UTM refuses to install a
# second VM under a name it already has.
UTM_NAME := kappara-$(VERSION)

UTM_ZIP := $(BUILD)/kappara.utm.zip
$(UTM_ZIP): $(KERNEL) tools/make-utm.py
	@python3 tools/make-utm.py $(KERNEL) $@ $(UTM_NAME)

# The model of tellme, Gemma 4 E2B (ADR-0014, models/gemma4/README.md), is not in the repository.
# `make model` makes it from Google's weights: a download of 10 GB into $(MODEL_FROM), NumPy,
# 16 GB of memory and an hour or two.  `make fetch-model` takes the published file instead, 3 GB.
# The app's emulator uses it as a device (smoke-emu-model).  For QEMU it is a part of the kernel
# file (run-big, smoke-big), which then needs $(BIG_MB) MB of memory.
MODEL_FROM := $(BUILD)/gemma4
MODEL      := $(BUILD)/gemma4.model
BIG_ELF    := $(BUILD)/kappara-big.elf
BIG_MB     := 3584

# A compiler may round a * b + c once or twice.  Always twice, and the big model gives
# exactly the same numbers in kappara and on a PC (docs/BENCHMARK.md).
SAME_MATHS := -ffp-contract=off
HOST_CPU   := $(if $(filter x86_64,$(shell uname -m)),-march=native,-march=armv8.2-a+dotprod -DBIG_NEON)
HOST_TOOL   = cc -O3 $(HOST_CPU) $(SAME_MATHS) -fno-math-errno -Wall -Wextra \
              -Wno-unused-function -Wno-unused-variable -pthread
$(BUILD)/ask-model: tools/ask-model.c cmd/bigmodel.h cmd/maths.h
	@mkdir -p $(BUILD)
	@$(HOST_TOOL) -o $@ $<
$(BUILD)/serve-model: tools/serve-model.c cmd/completions.h cmd/bigmodel.h cmd/maths.h
	@mkdir -p $(BUILD)
	@$(HOST_TOOL) -o $@ $<
# Do the loops for this machine compute the same as the plain ones?  With the model, also:
# is it the published file, is every score the same as on other machines, and how fast is it?
MODEL_SUM  := bee3bcb8
.PHONY: check-loops model-check model fetch-model
check-loops:
	@mkdir -p $(BUILD)
	@$(HOST_TOOL) -o $(BUILD)/loops tools/test-loops.c
	@$(HOST_TOOL) -DBIG_PLAIN -o $(BUILD)/loops-plain tools/test-loops.c
	@$(BUILD)/loops > $(BUILD)/loops.txt; $(BUILD)/loops-plain | cmp - $(BUILD)/loops.txt
	@echo "==> check-loops PASS"
model-check: check-loops $(BUILD)/ask-model
	@tools/model-parts.sh check $(MODEL)
	@$(BUILD)/ask-model -c $(MODEL) | tee $(BUILD)/check.txt
	@grep -q "checksum $(MODEL_SUM)" $(BUILD)/check.txt || { echo "not the same as elsewhere"; exit 1; }
	@echo "==> model-check PASS"
model: $(MODEL)
$(MODEL): tools/convert-model.py tools/get-model.sh models/gemma4/calibration
	@tools/get-model.sh $(MODEL_FROM)
	@python3 tools/convert-model.py $(MODEL_FROM) models/gemma4/calibration $@.new
	@mv $@.new $@
fetch-model:
	@mkdir -p $(BUILD)
	@tools/model-parts.sh fetch $(MODEL)
$(BIG_ELF): $(KERNEL) $(MODEL) tools/join-model.py
	@python3 tools/join-model.py $(KERNEL) $(MODEL) $@

.PHONY: phone phone-run run-big smoke-big
phone: $(UTM_ZIP)
phone-run: $(UTM_ZIP)
	@rm -rf $(BUILD)/phone && mkdir -p $(BUILD)/phone
	@python3 tools/make-utm.py --args $(UTM_ZIP) $(BUILD)/phone \
	    | tr '\n' '\0' | xargs -0 -o $(QEMU)
run-big: $(BIG_ELF)
	@exec $(QEMU) $(QEMU_ARGS) -cpu max -m $(BIG_MB) -kernel $<

# A small machine of its own that shows what a phone can give one: speed on 1, 2
# and 4 CPUs, and how much memory iOS allows.  See docs/PHONE.md.
PHONETEST_ZIP := $(BUILD)/phonetest.utm.zip
PHONETEST_SRC := tools/phonetest/start.S tools/phonetest/main.c
PHONETEST_MB  := 3072

.PHONY: phonetest phonetest-run
phonetest: $(PHONETEST_ZIP)
$(PHONETEST_ZIP): $(PHONETEST_SRC) tools/make-utm.py
	@mkdir -p $(BUILD)
	@$(CC) -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-pie -no-pie \
	    -fno-stack-protector -mgeneral-regs-only -mstrict-align -mno-outline-atomics \
	    -DTEST_MB=$$(($(PHONETEST_MB) - 256)) -nostdlib -static \
	    -Wl,-Ttext=0x40080000,--build-id=none -o $(BUILD)/phonetest.elf $(PHONETEST_SRC)
	@python3 tools/make-utm.py --test $(PHONETEST_MB) $(BUILD)/phonetest.elf $@ \
	    phonetest-$(VERSION)
	@echo "$@: $$(du -h $@ | cut -f1), VM phonetest-$(VERSION)"

phonetest-run: $(PHONETEST_ZIP)
	@rm -rf $(BUILD)/phonetest && mkdir -p $(BUILD)/phonetest
	@python3 tools/make-utm.py --args $(PHONETEST_ZIP) $(BUILD)/phonetest \
	    | tr '\n' '\0' | xargs -0 -o $(QEMU)

# ARCH=virt only: boot QEMU virt headless in the background, wait
# for the in-kernel telnetd to come up on hostfwd port 2323, then
# launch an `nc` client in the foreground, which sends each key at
# once (stty raw).  After `exit` in the shell both the client and the
# background QEMU get torn down so you don't leave a dangling vCPU
# thread behind.
#
# Use this when you want to drive the shell over telnet -- the kernel
# splash + boot trace go to /tmp/kappara-virt.log instead of stdout,
# and stdin/stdout belong to the telnet session on tty4.
.PHONY: run-telnet run-ftp smoke-ftp smoke-sdk smoke-linux smoke-linux-mmap smoke-tcp smoke-telnet smoke-loss smoke-tellme smoke-disk smoke-files smoke-load smoke-model smoke-jobs smoke-clock smoke-terminal test
run-telnet: $(KERNEL)
	@command -v nc >/dev/null 2>&1 || { \
		echo "run-telnet: need 'nc' on PATH (apt install netcat-openbsd)"; \
		exit 1; }
	@echo "==> booting kappara virt in background (log: /tmp/kappara-virt.log)"
	@$(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > /tmp/kappara-virt.log 2>&1 & \
	  QPID=$$!; \
	  trap "echo; echo '==> killing qemu (pid '$$QPID')'; kill $$QPID 2>/dev/null; wait 2>/dev/null" EXIT INT TERM; \
	  echo "==> waiting for telnetd on localhost:2323"; \
	  for i in 1 2 3 4 5 6 7 8 9 10; do \
	      sleep 1; \
	      if grep -q 'telnetd: listening' /tmp/kappara-virt.log 2>/dev/null; then \
	          break; \
	      fi; \
	  done; \
	  if ! grep -q 'telnetd: listening' /tmp/kappara-virt.log 2>/dev/null; then \
	      echo "run-telnet: telnetd did not come up; tail of log:"; \
	      tail -20 /tmp/kappara-virt.log; \
	      exit 1; \
	  fi; \
	  echo "==> connecting (nc localhost 2323) -- exit or Ctrl-D ends it"; \
	  stty raw -echo; nc localhost 2323; stty sane

# Boot kappara virt in the background and launch `ftp` in passive mode
# against the in-kernel ftpd.  Use this to interactively push binaries
# from the host into /home and run them via `exec /home/<name>` from a
# separate telnet session.  Cleans up the bg QEMU on exit.
run-ftp: $(KERNEL)
	@command -v ftp >/dev/null 2>&1 || { \
		echo "run-ftp: need 'ftp' on PATH (apt install ftp)"; \
		exit 1; }
	@echo "==> booting kappara virt in background (log: /tmp/kappara-virt.log)"
	@$(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > /tmp/kappara-virt.log 2>&1 & \
	  QPID=$$!; \
	  trap "echo; echo '==> killing qemu (pid '$$QPID')'; kill $$QPID 2>/dev/null; wait 2>/dev/null" EXIT INT TERM; \
	  echo "==> waiting for ftpd on localhost:2121"; \
	  for i in 1 2 3 4 5 6 7 8 9 10; do \
	      sleep 1; \
	      if grep -q 'ftpd: listening' /tmp/kappara-virt.log 2>/dev/null; then \
	          break; \
	      fi; \
	  done; \
	  if ! grep -q 'ftpd: listening' /tmp/kappara-virt.log 2>/dev/null; then \
	      echo "run-ftp: ftpd did not come up; tail of log:"; \
	      tail -20 /tmp/kappara-virt.log; \
	      exit 1; \
	  fi; \
	  echo "==> connecting (ftp -p 127.0.0.1 2121)"; \
	  echo "==> hints: USER any / PASS any / cd /home / put <file> / bye"; \
	  HOME=/tmp ftp -pinv 127.0.0.1 2121

# Scripted host-side smoke test: boot virt, upload an embedded ELF via
# FTP, download it back, byte-compare, then exec it over telnet and
# check the output looks sane.  All-or-nothing: any failure exits
# nonzero so CI can flag regressions.  See docs/FTPD.md "Operating
# recipe" for what this verifies.
smoke-ftp: $(KERNEL) build/cmd/ifconfig.elf build/cmd/tellme.elf
	@command -v ftp >/dev/null 2>&1 || { \
		echo "smoke-ftp: need 'ftp' on PATH"; exit 1; }
	@command -v nc >/dev/null 2>&1 || { \
		echo "smoke-ftp: need 'nc' on PATH"; exit 1; }
	@LOG=/tmp/kappara-smoke.log; \
	 DOWN=/tmp/kappara-smoke-elf-back; \
	 rm -f $$LOG $$DOWN; \
	 echo "==> boot kappara virt (log: $$LOG)"; \
	 $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > $$LOG 2>&1 & \
	 QPID=$$!; \
	 trap "kill $$QPID 2>/dev/null; wait 2>/dev/null" EXIT INT TERM; \
	 for i in 1 2 3 4 5 6 7 8 9 10; do \
	     sleep 1; \
	     if grep -q 'ftpd: listening' $$LOG 2>/dev/null \
	        && grep -q 'telnetd: listening' $$LOG 2>/dev/null; then \
	         break; \
	     fi; \
	 done; \
	 grep -q 'ftpd: listening' $$LOG 2>/dev/null || { \
	     echo "smoke-ftp: ftpd did not come up"; tail -20 $$LOG; exit 1; }; \
	 echo "==> upload ifconfig.elf, RETR back, byte-compare"; \
	 printf 'user anonymous any\nbinary\ncd /home\nput build/cmd/ifconfig.elf foo\nget foo %s\nquit\n' \
	        $$DOWN \
	     | HOME=/tmp ftp -pinv 127.0.0.1 2121 > /dev/null 2>&1 \
	     || { echo "smoke-ftp: ftp client failed"; exit 1; }; \
	 cmp build/cmd/ifconfig.elf $$DOWN \
	     || { echo "smoke-ftp: roundtripped ELF differs from original"; exit 1; }; \
	 printf 'user anonymous any\nbinary\nget /bin/tellme %s\nquit\n' $$DOWN \
	     | HOME=/tmp ftp -pinv 127.0.0.1 2121 > /dev/null 2>&1; \
	 cmp build/cmd/tellme.elf $$DOWN \
	     || { echo "smoke-ftp: 90 KB did not arrive"; exit 1; }; \
	 echo "==> the server is still there after clients that hang up without QUIT"; \
	 for i in 1 2 3; do printf 'NOOP\r\n' | timeout 3 nc -N 127.0.0.1 2121 | grep -q '^200' \
	     || { echo "smoke-ftp: ftpd does not answer client $$i"; exit 1; }; done; \
	 echo "==> exec uploaded ELF over telnet"; \
	 OUT=$$( ( sleep 1; printf 'exec /home/foo\r'; sleep 5 ) \
	          | timeout 10 nc localhost 2323 2>&1 ); \
	 echo "$$OUT" | grep -q 'eth0' \
	     || { echo "smoke-ftp: uploaded ELF did not produce expected eth0 output"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "==> smoke-ftp PASS"

# INDIE.md stage 1 deliverable: build hello.c outside the kappara tree
# via kappara-cc, upload it via FTP, exec it via telnet, check output.
# Proves "external developer can ship code for kappara" end-to-end.
# The same for a shared library of one's own and the program that loads
# it, and nm has to read what the SDK made (docs/DEVELOP.md).
smoke-sdk: $(KERNEL) sdk
	@command -v ftp >/dev/null 2>&1 || { \
		echo "smoke-sdk: need 'ftp' on PATH"; exit 1; }
	@command -v curl >/dev/null 2>&1 || { \
		echo "smoke-sdk: need 'curl' on PATH"; exit 1; }
	@command -v nc >/dev/null 2>&1 || { \
		echo "smoke-sdk: need 'nc' on PATH"; exit 1; }
	@TMPDIR=$$(mktemp -d); \
	 LOG=/tmp/kappara-sdk.log; \
	 trap "rm -rf $$TMPDIR" EXIT INT TERM; \
	 echo "==> build hello.c from $$TMPDIR (no uts/ access)"; \
	 cp tools/sdk-test/hello.c $$TMPDIR/hello.c; \
	 ( cd $$TMPDIR && $(abspath $(SDK_BUILD))/bin/kappara-cc hello.c -o hello ) \
	     2>&1 | grep -v "^$$" | grep -v "build-id"; \
	 test -f $$TMPDIR/hello || { echo "smoke-sdk: build failed"; exit 1; }; \
	 file $$TMPDIR/hello | grep -q "ELF 64-bit LSB pie executable" \
	     || { echo "smoke-sdk: wrong ELF type"; file $$TMPDIR/hello; exit 1; }; \
	 cp tools/sdk-test/libtwice.c tools/sdk-test/usetwice.c $$TMPDIR/; \
	 ( cd $$TMPDIR && $(abspath $(SDK_BUILD))/bin/kappara-cc -shared libtwice.c -o libtwice.so \
	     && $(abspath $(SDK_BUILD))/bin/kappara-cc usetwice.c -o usetwice ) \
	     2>&1 | grep -v "^$$" | grep -v "build-id"; \
	 test -f $$TMPDIR/libtwice.so && test -f $$TMPDIR/usetwice \
	     || { echo "smoke-sdk: the shared library or its program was not built"; exit 1; }; \
	 echo "==> build float.c without a flag, and once more for this computer"; \
	 cp tools/sdk-test/float.c $$TMPDIR/; \
	 ( cd $$TMPDIR && $(abspath $(SDK_BUILD))/bin/kappara-cc float.c -o float -lm ) \
	     2>&1 | grep -v "^$$" | grep -v "build-id"; \
	 $(HOST_TOOL) -o $$TMPDIR/float-here tools/sdk-test/float.c -lm \
	     && $$TMPDIR/float-here 20000 0.75 > $$TMPDIR/expected && test -f $$TMPDIR/float \
	     || { echo "smoke-sdk: the program with floating point was not built"; exit 1; }; \
	 echo "==> boot kappara virt"; \
	 rm -f $$LOG; \
	 $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > $$LOG 2>&1 & \
	 QPID=$$!; \
	 trap "kill $$QPID 2>/dev/null; rm -rf $$TMPDIR; wait 2>/dev/null" EXIT INT TERM; \
	 for i in 1 2 3 4 5 6 7 8 9 10; do \
	     sleep 1; \
	     grep -q 'ftpd: listening' $$LOG 2>/dev/null \
	      && grep -q 'telnetd: listening' $$LOG 2>/dev/null && break; \
	 done; \
	 grep -q 'ftpd: listening' $$LOG 2>/dev/null || { \
	     echo "smoke-sdk: ftpd did not come up"; tail -20 $$LOG; exit 1; }; \
	 echo "==> upload hello to /home"; \
	 printf 'user anonymous any\nbinary\ncd /home\nput %s/hello hello\nquit\n' $$TMPDIR \
	     | HOME=/tmp ftp -pinv 127.0.0.1 2121 > /dev/null 2>&1 \
	     || { echo "smoke-sdk: ftp upload failed"; exit 1; }; \
	 for f in libtwice.so usetwice float; do \
	     curl -sS --max-time 20 -T $$TMPDIR/$$f ftp://127.0.0.1:2121/ \
	         || { echo "smoke-sdk: curl could not send $$f, as docs/DEVELOP.md says to"; exit 1; }; \
	 done; \
	 echo "==> exec /home/hello and /home/usetwice over telnet, nm on both files"; \
	 : > $$TMPDIR/out; \
	 ( sleep 1; printf 'exec /home/hello 42\r'; sleep 3; \
	   printf 'exec /home/usetwice\r'; sleep 2; \
	   printf 'nm /home/libtwice.so /home/usetwice\r'; sleep 2; \
	   printf 'exec /home/float 20000 0.75\r'; \
	   for i in $$(seq 40); do sleep 0.5; grep -q 'in one line' $$TMPDIR/out && break; done; \
	   printf 'uptime\r'; sleep 1; printf 'exit\r'; sleep 1 ) \
	  | timeout 40 nc localhost 2323 > $$TMPDIR/out 2>&1; \
	 OUT=$$(tr -d '\0' < $$TMPDIR/out); \
	 echo "$$OUT" | grep -q 'hello from outside the tree' \
	     || { echo "smoke-sdk: expected hello message not seen"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "$$OUT" | grep -q 'first arg: 42 (atoi: 42)' \
	     || { echo "smoke-sdk: argv/atoi didn't work"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "$$OUT" | grep -q 'twice 21 is 42' && echo "$$OUT" | grep -q 'four times 21 is 84' \
	     || { echo "smoke-sdk: the program did not get its answer from its own shared library"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "$$OUT" | grep -q ' T twice' && echo "$$OUT" | grep -q ' U dlopen' \
	     && ! grep -q 'SIGSEGV' $$LOG && echo "$$OUT" | grep -q '[ap]m  up [0-9]' \
	     || { echo "smoke-sdk: nm did not show the symbols of the two files, or faulted"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "$$OUT" | tr -d '\r' | grep -xFf $$TMPDIR/expected | cmp -s - $$TMPDIR/expected \
	     || { echo "smoke-sdk: the program with floating point must write this:"; \
	          cat $$TMPDIR/expected; echo "and wrote:"; echo "$$OUT"; exit 1; }; \
	 echo "==> smoke-sdk PASS"

# INDIE.md Path B stage 1: run a Linux-ABI static-pie binary.  Builds
# a tiny C file that uses raw Linux syscall numbers (write=64,
# exit=93) -- no kappara headers, no libc.  Uploads via FTP, exec's,
# checks the binary printed its "hello".
smoke-linux: $(KERNEL)
	@command -v ftp >/dev/null 2>&1 || { \
		echo "smoke-linux: need 'ftp' on PATH"; exit 1; }
	@command -v nc >/dev/null 2>&1 || { \
		echo "smoke-linux: need 'nc' on PATH"; exit 1; }
	@TMPDIR=$$(mktemp -d); \
	 LOG=/tmp/kappara-linux.log; \
	 trap "rm -rf $$TMPDIR" EXIT INT TERM; \
	 echo "==> build linux-abi hello.c using raw aarch64 syscalls"; \
	 cp tools/sdk-test/linux-hello.c $$TMPDIR/hello.c; \
	 aarch64-linux-gnu-gcc -static-pie -nostdlib -nostartfiles \
	     -ffreestanding -fno-stack-protector -mgeneral-regs-only \
	     -Wl,-e,_start \
	     -o $$TMPDIR/hello $$TMPDIR/hello.c 2>&1 | grep -v "^$$" || true; \
	 test -f $$TMPDIR/hello || { echo "smoke-linux: build failed"; exit 1; }; \
	 echo "==> boot kappara virt"; \
	 rm -f $$LOG; \
	 $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > $$LOG 2>&1 & \
	 QPID=$$!; \
	 trap "kill $$QPID 2>/dev/null; rm -rf $$TMPDIR; wait 2>/dev/null" EXIT INT TERM; \
	 for i in 1 2 3 4 5 6 7 8 9 10; do \
	     sleep 1; \
	     grep -q 'ftpd: listening' $$LOG 2>/dev/null && break; \
	 done; \
	 grep -q 'ftpd: listening' $$LOG 2>/dev/null || { \
	     echo "smoke-linux: ftpd did not come up"; tail -20 $$LOG; exit 1; }; \
	 echo "==> upload Linux-ABI binary to /home"; \
	 printf 'user anonymous any\nbinary\ncd /home\nput %s/hello hello\nquit\n' $$TMPDIR \
	     | HOME=/tmp ftp -pinv 127.0.0.1 2121 > /dev/null 2>&1 \
	     || { echo "smoke-linux: ftp upload failed"; exit 1; }; \
	 echo "==> exec /home/hello over telnet"; \
	 OUT=$$( ( sleep 1; printf 'exec /home/hello\r'; sleep 5 ) \
	          | timeout 10 nc localhost 2323 2>&1 ); \
	 echo "$$OUT" | grep -q 'hello from Linux-ABI' \
	     || { echo "smoke-linux: expected hello not seen"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "==> smoke-linux PASS"

# INDIE.md Path B stage 3: mmap/munmap round-trip via Linux ABI.
smoke-linux-mmap: $(KERNEL)
	@TMPDIR=$$(mktemp -d); \
	 LOG=/tmp/kappara-linux-mmap.log; \
	 trap "rm -rf $$TMPDIR" EXIT INT TERM; \
	 echo "==> build linux-mmap.c"; \
	 aarch64-linux-gnu-gcc -static-pie -nostdlib -nostartfiles \
	     -ffreestanding -fno-stack-protector -mgeneral-regs-only \
	     -Wl,-e,_start \
	     -o $$TMPDIR/mmap tools/sdk-test/linux-mmap.c \
	     2>&1 | grep -v "^$$" || true; \
	 test -f $$TMPDIR/mmap || { echo "smoke-linux-mmap: build failed"; exit 1; }; \
	 echo "==> boot kappara virt"; \
	 rm -f $$LOG; \
	 $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > $$LOG 2>&1 & \
	 QPID=$$!; \
	 trap "kill $$QPID 2>/dev/null; rm -rf $$TMPDIR; wait 2>/dev/null" EXIT INT TERM; \
	 for i in 1 2 3 4 5 6 7 8 9 10; do \
	     sleep 1; \
	     grep -q 'ftpd: listening' $$LOG 2>/dev/null && break; \
	 done; \
	 grep -q 'ftpd: listening' $$LOG 2>/dev/null || { \
	     echo "smoke-linux-mmap: ftpd did not come up"; tail -20 $$LOG; exit 1; }; \
	 echo "==> upload + exec"; \
	 printf 'user anonymous any\nbinary\ncd /home\nput %s/mmap mmap\nquit\n' $$TMPDIR \
	     | HOME=/tmp ftp -pinv 127.0.0.1 2121 > /dev/null 2>&1 \
	     || { echo "smoke-linux-mmap: ftp upload failed"; exit 1; }; \
	 OUT=$$( ( sleep 1; printf 'exec /home/mmap\r'; sleep 5 ) \
	          | timeout 10 nc localhost 2323 2>&1 ); \
	 echo "$$OUT" | grep -q 'page contents OK' \
	     || { echo "smoke-linux-mmap: mmap roundtrip failed"; \
	          echo "$$OUT"; exit 1; }; \
	 echo "==> smoke-linux-mmap PASS"

# Dial OUT of kappara.  Every other smoke target connects in, so a bug
# in the active-open path goes unseen by them -- and loopback delivers
# segments in an order that hides it too.  SLIRP plays the server: it
# pipes 10.0.2.100:7 through sed, which answers "hello" with "Hello".
# No host ports are used.
smoke-tcp: $(KERNEL)
	@echo "==> learn the router's address, connect out to an echo server"; \
	 OUT=$$( ( sleep 4; echo "cat - /proc/arp"; echo "tcpconnect 10.0.2.100 7"; sleep 2; \
	           echo hello; sleep 2 ) \
	     | timeout 10 $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic \
	         -m 256 -global virtio-mmio.force-legacy=false \
	         -netdev 'user,id=n0,guestfwd=tcp:10.0.2.100:7-cmd:sed -u s/h/H/' \
	         -device virtio-net-device,netdev=n0 -kernel $(KERNEL) 2>&1 ); \
	 echo "$$OUT" | grep -q '^Hello' \
	     || { echo "smoke-tcp: no reply over an outgoing connection"; \
	          echo "$$OUT" | tail -5; exit 1; }; \
	 echo "$$OUT" | grep -qE '^10\.0\.2\.2 +52:55:' \
	     || { echo "smoke-tcp: the router is not in /proc/arp"; exit 1; }; \
	 echo "==> smoke-tcp PASS"

# The disk of the iPhone bundle: files are there after QEMU was killed without a
# warning, as iOS does, and a disk with something else on it is left alone.  One of the
# files is new and written with vi.
# The filesystem itself, on this PC, with a disk that stops at any moment.
.PHONY: check-kfs
$(BUILD)/test-kfs: tools/test-kfs.c uts/os/fs/kfs.c $(wildcard include/kappara/fs/*.h) include/kappara/abi/syscall.h
	@mkdir -p $(@D)
	$(HOSTCC) -O2 -g -std=gnu11 -Wall -Wextra -Wno-sign-compare -Wno-format-truncation \
	    -Iinclude -include stdint.h -include stdarg.h -o $@ $<

check-kfs: $(BUILD)/test-kfs
	@P=; for part in random full stops convert damage rename phone incomplete settings; do $< $$part & P="$$P $$!"; done; \
	 for p in $$P; do wait $$p || BAD=1; done; [ -z "$$BAD" ] && echo "==> check-kfs PASS"

smoke-disk: $(UTM_ZIP) check-kfs
	@echo "==> /home of the iPhone bundle survives a kill; an unknown disk is not formatted"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; \
	 python3 tools/make-utm.py --args $(UTM_ZIP) $$D | tr '\n' '\0' > $$D/args; \
	 boot() { ( sleep 4; for c in "$$@"; do echo "$$c"; sleep 1; done; sleep 1 ) \
	     | xargs -0 -a $$D/args timeout -s KILL $$((6 + $$#)) $(QEMU) 2>&1 | tr -d '\0'; }; \
	 boot "teach who is rex = A dog that survives." "cp /etc/motd /home/m2" "dispadmin -d EEVDF" \
	     "vi /home/v" "iTyped in vi" "$$(printf '\033'):wq" > $$D/1 || true; \
	 boot "teach -l" "ls /home" "cat /home/v" "dispadmin -d" > $$D/2 || true; \
	 python3 -c "open('$$D/other', 'w').write('Somebody\'s files. ' * 100000)"; \
	 cp $$D/other $$D/$(UTM_NAME).utm/Data/home.qcow2; \
	 boot "touch /home/x" "mount" > $$D/3 || true; \
	 grep -q 'vioblk0 formatted' $$D/1 && ! grep -q formatted $$D/2 \
	     && grep -q '^who is rex = A dog that survives' $$D/2 && grep -q '^m2' $$D/2 \
	     || { echo "smoke-disk: files did not survive"; tail -8 $$D/1 $$D/2; exit 1; }; \
	 grep -q '^Typed in vi' $$D/2 \
	     || { echo "smoke-disk: vi did not save a new file"; tail -8 $$D/2; exit 1; }; \
	 grep -q '^EEVDF' $$D/2 \
	     || { echo "smoke-disk: the scheduler is not the one of /etc/scheduler.conf"; tail -8 $$D/2; exit 1; }; \
	 grep -q '^ramdisk1  on  /home' $$D/3 && cmp $$D/other $$D/$(UTM_NAME).utm/Data/home.qcow2 \
	     || { echo "smoke-disk: the unknown disk was used"; tail -8 $$D/3; exit 1; }; \
	 raw() { F=$$1; shift; ( sleep 4; for c in "$$@"; do echo "$$c"; sleep 1; done ) \
	     | timeout -s KILL $$((5 + $$#)) $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic -m 256 \
	         -nic none -global virtio-mmio.force-legacy=false -drive if=none,id=h,format=raw,file=$$F \
	         -device virtio-blk-device,drive=h -kernel $(KERNEL) 2>&1 | tr -d '\0'; }; \
	 $(BUILD)/test-kfs old $$D/old; \
	 raw $$D/old "cat /home/d/hello" "cp /bin/tellme /home/d/a_copy_of_tellme" > $$D/4 & \
	 ( raw $$D/other "mkfs /dev/vioblk0" "yes" > $$D/5; raw $$D/other "mkfs /dev/vioblk0" > $$D/6 ) & wait; \
	 raw $$D/old "/home/d/a_copy_of_tellme is there swap" "cat /home/d/hello" > $$D/7; \
	 grep -q 'vioblk0 has the new format' $$D/4 && ! grep -q 'new format' $$D/7 && grep -q '^cp: ' $$D/4 \
	     && grep -q '^Written by an old' $$D/4 && grep -q '^Written by an old' $$D/7 \
	     && grep -q 'has no language model' $$D/7 \
	     || { echo "smoke-disk: an old disk"; tail -8 $$D/4 $$D/7; exit 1; }; \
	 grep -q 'empty now' $$D/5 && grep -q 'vioblk0 formatted' $$D/6 && grep -q 'is in use' $$D/6 \
	     || { echo "smoke-disk: mkfs"; tail -8 $$D/5 $$D/6; exit 1; }; \
	 echo "==> smoke-disk PASS"

# The text that vi and ked work on.
.PHONY: check-text
check-text:
	@mkdir -p $(BUILD)
	@cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o $(BUILD)/test-text tools/test-text.c
	@T=$$(mktemp); $(BUILD)/test-text $$T; R=$$?; rm -f $$T; exit $$R

# No command loses part of a file (ADR-0011).
smoke-files: $(KERNEL) check-text
	@echo "==> cp, mv, vi and ked do not lose anything"; python3 tools/test-files.py $(KERNEL)

# load (man load) on a fresh disk: every test passes, and one that cannot work says WRONG.
# `load all` starts some thousand programs, more than kappara could find before their
# numbers were used again (ADR-0020), and it writes into pipes faster than anybody could
# read without a limit (ADR-0037).
smoke-load: $(KERNEL)
	@echo "==> load: every test passes, and a wrong one is told"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; truncate -s 64M $$D/home; : > $$D/out; \
	 seen() { i=0; while [ $$i -lt $$2 ] && ! grep -aq "$$1" $$D/out; do sleep 1; i=$$((i + 1)); done; }; \
	 ( sleep 5; echo "load all"; seen '^load: \(all ok\|[0-9]* WRONG\)' 120; \
	   echo "load -q fs write -d /nodisk"; seen '^fs write: WRONG' 30; echo halt; sleep 2 ) \
	 | timeout 200 $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -smp $(SMP) -nographic -m 256 \
	     -netdev user,id=n0 -device virtio-net-device,netdev=n0 -global virtio-mmio.force-legacy=false \
	     -drive if=none,id=h,format=raw,file=$$D/home -device virtio-blk-device,drive=h \
	     -kernel $(KERNEL) > $$D/out 2>&1; \
	 grep -aq '^load: all ok' $$D/out && grep -aq '^fs write: WRONG, /nodisk is not on a disk' $$D/out \
	     || { echo "smoke-load: FAIL"; tr -d '\0\r' < $$D/out | tail -40; exit 1; }; \
	 echo "==> smoke-load PASS"

# What `test all` says at its end when each of its tests has passed, however many there are.
ALL_PASSED := ^test: \([0-9][0-9]*\) passed, 0 failed (of \1)
# The kernel says this when a clock tick ran beside a change of the scheduler (sched_use, ADR-0035).
WRONG_PRI := a thread had a wrong priority

# The shortest test of all: kappara starts in QEMU and passes `test all`.  It asks nothing of
# the machine but QEMU and a shell, not even `timeout`, which a Mac does not have: the keys
# Ctrl-A x end QEMU when the waiting is over.
.PHONY: smoke-boot
smoke-boot: $(KERNEL)
	@echo "==> kappara starts in QEMU and passes test all"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; : > $$D/out; \
	 seen() { i=0; while [ $$i -lt $$2 ] && ! grep -aq "$$1" $$D/out; do sleep 1; i=$$((i + 1)); done; }; \
	 ( seen 'kappara:/# ' 180; sleep 2; echo "test all"; seen '^test: ' 300; sleep 1; printf '\001x' ) \
	 | $(QEMU) $(QEMU_ARGS) -kernel $(KERNEL) > $$D/out 2>&1; \
	 grep -a '^test: ' $$D/out | tail -1; \
	 grep -aq '$(ALL_PASSED)' $$D/out \
	     || { echo "smoke-boot: test all did not pass"; \
	          tr -d '\0\r' < $$D/out | grep -a 'FAIL' | cut -c1-300; tr -d '\0\r' < $$D/out | tail -5; exit 1; }; \
	 echo "==> smoke-boot PASS"

# The image for AWS (docs/AWS.md), started as EC2 starts it: the firmware (UEFI) loads the
# kernel from the EFI partition of the image, and /home is a second disk on NVMe.  It is
# started twice: the first time /home is empty, gets its format and a file, and `test all`
# runs; the second time the file has to be there, and nothing is formatted.  What this cannot
# show: QEMU has no ENA card, the network card of EC2, and here the kernel and /home are on
# two disks (the note at the top of docs/AWS.md is about the one disk of EC2).
.PHONY: smoke-ami
smoke-ami: $(AMI_IMG)
	@echo "==> the AWS image starts by UEFI, keeps /home on an NVMe disk, passes test all"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; truncate -s 64M $$D/home; \
	 seen() { i=0; while [ $$i -lt $$2 ] && ! grep -aq "$$1" $$3; do sleep 1; i=$$((i + 1)); done; }; \
	 boot() { cp $(AAVMF_VARS) $$D/vars; \
	     timeout 420 $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -smp 2 -nographic -m 256 \
	         -global virtio-mmio.force-legacy=false \
	         -drive if=pflash,format=raw,readonly=on,file=$(AAVMF_CODE) \
	         -drive if=pflash,format=raw,file=$$D/vars \
	         -drive id=ami,format=raw,if=none,readonly=on,file=$(AMI_IMG) \
	         -device virtio-blk-device,drive=ami,bootindex=1 \
	         -drive id=home,format=raw,if=none,file=$$D/home \
	         -device nvme,drive=home,serial=kappara-home \
	         -netdev user,id=n0 -device virtio-net-device,netdev=n0 > $$1 2>&1; }; \
	 : > $$D/1; ( seen 'kappara:/# ' 180 $$D/1; sleep 2; echo "cp /etc/motd /home/kept"; sleep 1; \
	     echo "test all"; seen '^test: ' 240 $$D/1; echo "dispadmin -d EEVDF"; sleep 1; echo halt; sleep 3 ) \
	     | boot $$D/1; \
	 : > $$D/2; ( seen 'kappara:/# ' 180 $$D/2; sleep 2; echo "ls /home"; sleep 1; echo "mount"; \
	     sleep 1; echo "dispadmin -d"; sleep 1; echo halt; sleep 3 ) | boot $$D/2; \
	 bad=0; \
	 grep -aq 'kappara: efi_main' $$D/1 && grep -aq 'kappara: ExitBootServices' $$D/1 \
	     || { echo "smoke-ami: the firmware did not start the kernel"; tr -d '\0\r' < $$D/1 | tail -20; exit 1; }; \
	 grep -aq 'nvme: selftest PASS' $$D/1 && grep -aq 'exec: nvme0n1p1 formatted' $$D/1 \
	     && grep -aq '/home mounted from nvme0n1' $$D/1 \
	     || { echo "smoke-ami: no /home on the NVMe disk"; tr -d '\0\r' < $$D/1 | grep -a 'nvme\|kfs\|home' | tail -20; bad=1; }; \
	 grep -aq '^kept' $$D/2 && grep -aq '^nvme0n1p1  on  /home' $$D/2 \
	     && ! grep -aq 'nvme0n1p1 formatted\|new format' $$D/2 \
	     || { echo "smoke-ami: the file in /home did not survive"; tr -d '\0\r' < $$D/2 | tail -20; bad=1; }; \
	 grep -aq '^EEVDF' $$D/2 \
	     || { echo "smoke-ami: the scheduler is not the one of /etc/scheduler.conf"; bad=1; }; \
	 grep -a '^test: ' $$D/1 | tail -1; \
	 grep -aq '$(ALL_PASSED)' $$D/1 \
	     || { echo "smoke-ami: test all did not pass"; tr -d '\0\r' < $$D/1 | grep -a 'FAIL' | cut -c1-300; bad=1; }; \
	 [ $$bad = 0 ] || exit 1; \
	 echo "==> smoke-ami PASS"

# The emulator of the iPhone app (docs/APP.md), as a program for a PC.  It needs
# clang: gcc does not promise the tail calls that it is made of.
EMU     := $(BUILD)/emu
EMUCC   ?= clang
EMU_SRC := $(wildcard ios/emu/*.c ios/emu/dev/*.c)
EMU_HDR := $(wildcard ios/emu/*.h ios/emu/dev/*.h) cmd/bigmodel.h cmd/maths.h include/kappara/abi/elf.h \
           include/kappara/io/model_req.h include/kappara/io/modeldev.h uts/aarch64/platform/virt.h
EMU_CFLAGS := -O2 -g -Wall -Wextra -Werror -std=gnu11 -fno-strict-aliasing -fno-math-errno \
              $(SAME_MATHS) $(HOST_CPU)

.PHONY: emu run-emu smoke-emu emu-speed
emu: $(EMU)
$(EMU): $(EMU_SRC) $(EMU_HDR) | check-border
	@mkdir -p $(@D)
	$(EMUCC) $(EMU_CFLAGS) -o $@ $(EMU_SRC) -lm -lpthread

run-emu: $(EMU) $(KERNEL)
	$(EMU) -smp $(SMP) -net $(KERNEL)

$(BUILD)/emu-speed.elf: ios/emu/test/speed.c
	@mkdir -p $(@D)
	$(CROSS)gcc -O2 -fno-tree-vectorize -mcpu=cortex-a72 -ffreestanding -nostdlib -static \
	    -fno-stack-protector -fno-pic -no-pie -Wall -Wextra -Wl,-Ttext-segment=0x40200000 \
	    -Wl,--omagic,--build-id=none,--no-warn-rwx-segments -o $@ $<

emu-speed: $(EMU) $(BUILD)/emu-speed.elf
	@echo "==> ios/emu"; $(EMU) $(BUILD)/emu-speed.elf < /dev/null
	@echo "==> QEMU"; $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic -nic none -m 128 \
	    -kernel $(BUILD)/emu-speed.elf < /dev/null

# The terminal of the iPhone app: kappara's, with ios/app/history.c.
.PHONY: check-vt
check-vt:
	@mkdir -p $(BUILD)
	@cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Iinclude -o $(BUILD)/test-vt \
	    tools/test-vt.c ios/app/history.c ios/app/dots.c && $(BUILD)/test-vt

# The numbers of the app's dashboard, asked from a real kappara.
.PHONY: check-status
check-status: $(EMU) $(KERNEL)
	@$(EMUCC) $(EMU_CFLAGS) -o $(BUILD)/test-status tools/test-status.c ios/app/status.c ios/app/runq.c \
	    $(filter-out %/main.c,$(EMU_SRC)) -lm -lpthread && timeout 120 $(BUILD)/test-status $(KERNEL)

# The app's test whether a bigger model fits into the phone's memory.
.PHONY: check-memtest
check-memtest:
	@mkdir -p $(BUILD)
	@cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o $(BUILD)/test-memtest tools/test-memtest.c \
	    ios/app/memtest.c -lpthread && D=$$(mktemp -d) && trap "rm -rf $$D" EXIT && timeout 60 $(BUILD)/test-memtest $$D

# The network of the emulator, against Linux's TCP.  Root, to make a network card.
.PHONY: smoke-net
smoke-net:
	@mkdir -p $(BUILD)
	@$(EMUCC) $(EMU_CFLAGS) -o $(BUILD)/test-net tools/test-net.c ios/emu/net.c -lpthread
	@$$([ $$(id -u) = 0 ] || echo sudo -n) timeout 100 $(BUILD)/test-net

# Single instructions against QEMU; then kappara itself, with one and four CPUs.  The one with four
# also changes the scheduler 500,000 times; nobody says how long that takes, so it waits for the result.
smoke-emu: $(EMU) $(KERNEL) check-vt check-status check-memtest smoke-net
	@echo "==> the iPhone app's emulator: instructions as in QEMU, test all, man, the window, a disk, the network"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; truncate -s 64M $$D/home; \
	 python3 tools/test-emulator.py $(EMU) --count 150 > $$D/instructions 2>&1 & ISA=$$!; \
	 boot() { ( sleep 3; while read -r t c; do echo "$$c"; sleep $$t; done; echo halt; sleep 1 ) \
	     | timeout 60 $(EMU) $$ARGS $(KERNEL) 2>&1 | tr -d '\0'; }; \
	 seen() { i=0; while [ $$i -lt 60 ] && ! grep -aq "$$1" $$D/four; do sleep 1; i=$$((i + 1)); done; }; \
	 : > $$D/four; \
	 ( sleep 3; echo "test all"; seen '^test: '; echo "test eevdf"; seen ' 500051 changes'; echo halt; sleep 1 ) \
	     | timeout 140 $(EMU) -smp 4 $(KERNEL) > $$D/four 2>&1 & A=$$!; \
	 ( printf '18 test all\n2 man scheduler\n2 tellme are you there\n' | ARGS="" boot > $$D/one ) & B=$$!; \
	 ( echo "1 cp /etc/motd /home/m2" | ARGS="-disk $$D/home" boot > $$D/disk1; \
	   echo "1 ls /home" | ARGS="-disk $$D/home" boot > $$D/disk2 ) & C=$$!; \
	 python3 tools/echo-server.py 7007 & E=$$!; \
	 ( printf '2 ping 10.0.2.2 2\n1 host localhost\n2 tcpconnect 10.0.2.2 7007\n2 hello\n' \
	     | ARGS="-net" boot > $$D/net ) & F=$$!; \
	 timeout 100 python3 tools/test-window.py $(EMU) $(KERNEL) $(BUILD)/test-vt \
	     "$$(ls -S $$(cat $(BUILD)/usrsrc.list) | head -1)" & W=$$!; \
	 wait $$A $$B $$C $$F; kill $$E 2>/dev/null; \
	 wait $$W || exit 1; \
	 wait $$ISA || { echo "smoke-emu: differs from QEMU"; cat $$D/instructions; head -3 /proc/cpuinfo | tail -1; $(QEMU) --version | head -1; exit 1; }; \
	 grep instructions: $$D/instructions; \
	 for f in one four; do grep -aq '$(ALL_PASSED)' $$D/$$f \
	     || { echo "smoke-emu: test all with $$f CPU"; tail -40 $$D/$$f; exit 1; }; done; \
	 grep -aq '^eevdf: PASS.* 500051 changes' $$D/four && ! grep -a '$(WRONG_PRI)' $$D/four \
	     || { echo "smoke-emu: 500000 changes of the scheduler"; tail -5 $$D/four; exit 1; }; \
	 $(BARE) < $$D/one | tr -s '\r\n ' ' ' > $$D/one.bare; \
	 grep -q 'preemptive, with 64 priorities' $$D/one.bare && grep -q 'has no language model' $$D/one.bare \
	     || { echo "smoke-emu: man, or tellme without a model"; tail $$D/one; exit 1; }; \
	 grep -q '^m2' $$D/disk2 || { echo "smoke-emu: disk"; tail $$D/disk1 $$D/disk2; exit 1; }; \
	 grep -q '^2 transmitted, 2 received' $$D/net && grep -q '^127.0.0.1' $$D/net \
	     && grep -q '^HELLO' $$D/net || { echo "smoke-emu: network"; tail -30 $$D/net; exit 1; }; \
	 echo "==> smoke-emu PASS"

# The big model as a device of our emulator (ADR-0007).
.PHONY: smoke-emu-model
smoke-emu-model: $(EMU) $(KERNEL)
	@test -f $(MODEL) || { echo "make $(MODEL) first"; exit 1; }
	@python3 tools/test-emu-model.py $(EMU) $(KERNEL) $(MODEL)

# The shell from another computer, as nc and as a telnet client see it.
smoke-telnet: $(KERNEL)
	@echo "==> telnetd: nc sees each line once, a telnet client sees its keys"; \
	 LOG=$$(mktemp); \
	 $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic -m 256 \
	     -global virtio-mmio.force-legacy=false \
	     -netdev user,id=n0,hostfwd=tcp:127.0.0.1:2323-:23,hostfwd=tcp:127.0.0.1:2121-:21 \
	     -device virtio-net-device,netdev=n0 -kernel $(KERNEL) < /dev/null > $$LOG 2>&1 & QPID=$$!; \
	 trap "kill $$QPID 2>/dev/null; rm -f $$LOG" EXIT; \
	 python3 tools/test-telnet.py 127.0.0.1 2323 2121 || { tail -20 $$LOG; exit 1; }; \
	 echo "==> smoke-telnet PASS"

# TCP on a network that drops and swaps packets.  Uses ports of its own.
smoke-loss: $(KERNEL) build/cmd/ifconfig.elf build/cmd/tellme.elf
	@echo "==> TCP when packets get lost or swapped"; \
	 python3 tools/test-loss.py $(KERNEL) build/cmd/ifconfig.elf build/cmd/tellme.elf

# tellme without a language model, teach and man.  QEMU after a plain `make` has no model:
# tellme has to say that it cannot answer, and to name man.  What the model answers is
# tested where there is one (smoke-emu-model, smoke-big).  Also a program that reads lines,
# which the terminal has to show as they are typed, a pipe, which has to end, and cp to a
# name without a directory.
define TELLME_ASK
tellme how much ram is left
tellme -v is there swap
man
man tail
man cpu
man ftpd
man scheduler
status
teach whats my favourite colour = Blue like the sky in $$version.
teach -l
tellme
are you a program that reads lines

tellme what is the mtu | more
cd /home
touch a
cp a copied
ls | more
halt
endef
define TELLME_EXPECT
I cannot answer: this kappara has no language model.
Type man for the list of its pages
These are not commands, only pages to read:
head, tail - show the first or last lines of a file
A page to read. There is no command cpu.
ftp, ftpd - copy files from and to another computer
The scheduler is preemptive, with 64 priorities
status - what the system is doing now The state of the system now: it has been running for
Learned. Now ask me: whats my favourite colour
whats my favourite colour = Blue like the sky in $$version.
cp: 0 bytes
copied
? are you a program that reads lines
halt: switching off
endef
export TELLME_ASK TELLME_EXPECT
# tellme's lines end where the screen does, and some are bold (cmd/paper.h): take that away.
BARE = sed 's/\x1b\[[0-9;]*[mK]//g'
smoke-tellme: $(KERNEL)
	@echo "==> tellme without a model, teach, man and halt; at EL2 as on a phone, and at EL1"; \
	 TMPDIR=$$(mktemp -d); trap "rm -rf $$TMPDIR" EXIT; \
	 for cpu in max,on cortex-a76,on cortex-a72,off; do \
	     el2=$${cpu#*,}; cpu=$${cpu%,*}; \
	     ( sleep 4; echo "$$TELLME_ASK" | while read -r q; do echo "$$q"; sleep 0.8; done; sleep 2 ) \
	       | timeout 50 $(QEMU) -M virt,gic-version=3,virtualization=$$el2 -cpu $$cpu -nographic \
	         -m 256 -nic none -kernel $(KERNEL) 2>&1 | tr -d '\0' | tr '\r' '\n' > $$TMPDIR/$$cpu & \
	 done; wait; \
	 for cpu in max cortex-a76 cortex-a72; do \
	     $(BARE) < $$TMPDIR/$$cpu | grep -v '^kappara:/[a-z]*# ' | tr -s '\n ' ' ' > $$TMPDIR/$$cpu.bare; \
	     [ "$$(sed -n '/tellme how much ram/,/# tellme -v is there/p' $$TMPDIR/$$cpu | $(BARE) | grep -c '^──────')" = 2 ] \
	         || { echo "smoke-tellme: no line around an answer on $$cpu"; exit 1; }; \
	     $(BARE) < $$TMPDIR/$$cpu | sed -n '/tellme how much ram/,/# man$$/p' | grep -v '^kappara' \
	         | LC_ALL=C.UTF-8 grep -E '.{59}' && { echo "smoke-tellme: too wide on $$cpu"; exit 1; }; \
	     grep -qF "There is no command ftpd" $$TMPDIR/$$cpu.bare \
	         && { echo "smoke-tellme: man ftpd says that there is no ftpd on $$cpu"; exit 1; }; \
	     echo "$$TELLME_EXPECT" | while read -r want; do \
	         grep -qF "$$want" $$TMPDIR/$$cpu.bare \
	             || { echo "smoke-tellme: no \"$$want\" on $$cpu"; \
	                  tail -30 $$TMPDIR/$$cpu; exit 1; }; \
	     done || exit 1; \
	 done; \
	 echo "==> smoke-tellme PASS"

# /dev/weights with a file that only has the right start, and the module `model` on a pipe.
# The real model is in smoke-big, and the machine that computes it in smoke-emu-model.
smoke-model: $(KERNEL) tools/join-model.py
	@echo "==> /dev/weights: map, share, refuse writes, give the memory back"; \
	 TMPDIR=$$(mktemp -d); trap "rm -rf $$TMPDIR" EXIT; \
	 python3 tools/join-model.py $(KERNEL) test:5 $$TMPDIR/k.elf; \
	 ( sleep 4; echo "test model"; sleep 4; echo "test model"; sleep 4; \
	   echo "cat /proc/meminfo"; sleep 1 ) \
	   | timeout 30 $(QEMU) -M virt,gic-version=3 -cpu cortex-a72 -nographic -m 640 \
	     -nic none -kernel $$TMPDIR/k.elf > $$TMPDIR/out 2>&1; \
	 [ $$(grep -ac '^model: PASS (5 MB' $$TMPDIR/out) = 2 ] \
	     && grep -aq 'model_KiB: *5120' $$TMPDIR/out \
	     || { echo "smoke-model: failed"; tail -30 $$TMPDIR/out; exit 1; }; \
	 echo "==> smoke-model PASS"

smoke-jobs: $(KERNEL) $(EMU)
	@echo "==> &, Ctrl-Z, jobs, fg, bg in QEMU, over telnet and in the app's emulator"; \
	 python3 tools/test-jobs.py $(EMU) $(KERNEL)

smoke-terminal: $(KERNEL)
	@echo "==> another console and back, in QEMU: the same screen again, with signs of up to four bytes"; \
	 python3 tools/test-terminal.py $(KERNEL)

# kappara's calendar, compiled for this computer under other names.
CALENDAR := gmtime localtime mktime strftime asctime ctime tzset timezone altzone daylight tzname \
            getenv open errno
$(BUILD)/test-calendar: tools/test-calendar.c lib/libc/src/calendar.c $(wildcard lib/libc/include/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) -O2 -g -std=gnu11 -Wall -Wextra -ffreestanding -Ilib/libc/include \
	    $(foreach f,$(CALENDAR),-D$f=k_$f) -c lib/libc/src/calendar.c -o $@.o
	$(HOSTCC) -O2 -g -std=gnu11 -Wall -Wextra tools/test-calendar.c $@.o -o $@

smoke-clock: $(KERNEL) $(EMU) $(BUILD)/test-calendar
	@echo "==> the calendar; the clock and ntpd with a time server, in QEMU; the clock in the app's emulator"; \
	 D=$$(mktemp -d); trap "rm -rf $$D" EXIT; \
	 $(BUILD)/test-calendar $$D & C=$$!; \
	 python3 tools/test-clock.py $(KERNEL) $(EMU) && wait $$C && echo "==> smoke-clock PASS"

# The big model in kappara in QEMU, where a program computes it itself (ADR-0005): tellme, the
# mapping, modeld over the network, and the same scores as on this machine.  QEMU is slow at that.
smoke-big: $(BIG_ELF) $(BUILD)/serve-model
	@echo "==> the big model in kappara: tellme, test model, modeld, the same scores as here"
	@python3 tools/test-big.py $(QEMU) $(BIG_ELF) $(BIG_MB) $(BUILD)/serve-model $(MODEL)
	@echo "==> smoke-big PASS"

# Unified test runner.  Runs every smoke target in sequence + cmd/test
# all under QEMU.  This is the canonical "is HEAD healthy?" check.
#
# The last step types "test all" into two QEMUs at one time.  It gives them no fixed time: the
# self-tests take 10 to 20 seconds on a fast PC, and more on a slow or busy one.  in.sh waits
# for the prompt, types, waits until the result line is in the output file, and then types
# Ctrl-A x, which ends QEMU.  Without a result line it gives up after two minutes.
test: smoke-ftp smoke-sdk smoke-linux smoke-linux-mmap smoke-tcp smoke-telnet smoke-loss smoke-tellme smoke-disk smoke-files smoke-load smoke-model smoke-jobs smoke-clock smoke-terminal smoke-emu
	@TMPDIR=$$(mktemp -d); \
	 trap "rm -rf $$TMPDIR" EXIT; \
	 printf '%s\n' '#!/bin/sh' \
	     'seen() { n=0; while [ $$n -lt $$1 ] && ! grep -aq "$$2" "$$3"; do sleep 0.5; n=$$((n+1)); done; }' \
	     'sleep 5; seen 110 "kappara:/# " "$$1"' \
	     'echo "test all"; seen 240 "^test: " "$$1"' \
	     'printf "\001x"' > $$TMPDIR/in.sh; \
	 chmod +x $$TMPDIR/in.sh; \
	 echo "==> cmd/test all under QEMU, without and with SVE"; \
	 $$TMPDIR/in.sh $$TMPDIR/default | timeout 200 $(QEMU) $(QEMU_ARGS) \
	         -kernel $(KERNEL) > $$TMPDIR/default 2>&1 & \
	 $$TMPDIR/in.sh $$TMPDIR/max | timeout 200 $(QEMU) -M virt,gic-version=3,virtualization=on \
	         -cpu max -nographic -m 256 -nic none \
	         -kernel $(KERNEL) > $$TMPDIR/max 2>&1 & \
	 wait; \
	 for cpu in default max; do \
	     grep -aE '^test:' $$TMPDIR/$$cpu | tail -1; \
	     grep -aq '$(ALL_PASSED)' $$TMPDIR/$$cpu \
	         || { echo "test: cmd/test all did not pass ($$cpu)"; \
	              tail -20 $$TMPDIR/$$cpu; exit 1; }; \
	     ! grep -a '$(WRONG_PRI)' $$TMPDIR/$$cpu || exit 1; \
	 done; \
	 echo "==> ALL TESTS PASS"

clean:
	rm -rf build

# Last-resort QEMU killer for when Ctrl-A x doesn't work because
# your terminal multiplexer (screen, tmux) is eating Ctrl-A first.
# Use exact process name (-x) to avoid matching shells that happen
# to have the qemu binary path in their environment.
.PHONY: stop
stop:
	@pkill -x qemu-system-aarch64 2>/dev/null || true
	@pkill -x qemu-system-arm     2>/dev/null || true
	@echo "QEMU killed (if any was running)."

# --- User-side init binary (AArch64 only) ----------------------------
# Compile user/init.c with the same cross toolchain as the kernel,
# link with user/linker.ld at VA 0x10000000, objcopy to a raw .bin,
# then uts/aarch64/userblob.S incbin's the result into the kernel.

USER_CC     := $(CROSS)gcc
HOSTCC      ?= cc
# Both tables of symbol hashes: ld-kappara, the kernel and nm count the names in a
# file with the old one (DT_HASH), and the ld of binutils 2.46 writes only the new one.
USER_LD     := $(CROSS)ld --hash-style=both
USER_CFLAGS := -Wall -Wextra -Werror -std=gnu11 \
               -ffreestanding -nostdlib -nostartfiles \
               -fno-stack-protector -fno-pie -fno-pic \
               -mcpu=cortex-a53 -mgeneral-regs-only \
               -O2 -g

$(USER_BUILD)/init.o: user/init.c user/syscall.h user/kc.c \
                      include/kappara/io/termios.h $(BUILD)/version.h | $(USER_BUILD)
	$(USER_CC) $(USER_CFLAGS) -I$(BUILD) -Iinclude -c $< -o $@

$(USER_BUILD)/init.elf: $(USER_BUILD)/init.o user/linker.ld
	$(USER_LD) -nostdlib -static -T user/linker.ld -o $@ $<

$(USER_BIN): $(USER_BUILD)/init.elf
	$(OBJCOPY) -O binary $< $@

# ---- Standalone ELF user programs (loaded via sys_execve) ---------------
# hello: minimal "Hello from exec'd ELF" smoke test.
# Linked at 0x20000000 (EXEC_VA) via prog_linker.ld, kept as a full ELF
# (not stripped to binary) so the kernel ELF loader can parse program
# headers and map PT_LOAD segments.  Stripped to remove debug sections
# so the 256 KB elf_read_buf in sys_execve_impl is more than sufficient.

HELLO_ELF := $(USER_BUILD)/hello.elf

$(USER_BUILD)/hello.o: user/hello.c user/syscall.h | $(USER_BUILD)
	$(USER_CC) $(USER_CFLAGS) -c $< -o $@

$(HELLO_ELF): $(USER_BUILD)/hello.o user/hello_linker.ld
	$(USER_LD) -nostdlib -static -s -z max-page-size=4096 -T user/hello_linker.ld -o $@ $<

$(USER_BUILD):
	mkdir -p $@

# ---- ld-kappara.so: stage 5 user-space dynamic linker (DYNAMIC.md) ----
# Loaded by the kernel at LD_VA = 0x30000000 alongside any ET_DYN
# application.  Trap frame enters here; it links the program with its
# libraries and jumps to AT_ENTRY.  See lib/ld-kappara/ld_start.S.
LDK_BUILD   := build/ld-kappara
LDK_ELF     := $(LDK_BUILD)/ld-kappara.so
LDK_OBJS    := $(LDK_BUILD)/ld_start.o $(LDK_BUILD)/ld_main.o

LDK_CFLAGS  := -Wall -Wextra -Werror -std=gnu11 \
               -ffreestanding -nostdlib -nostartfiles \
               -fno-stack-protector -fno-pie -fno-pic \
               -mcpu=cortex-a53 -mgeneral-regs-only \
               -O2 -g -Iinclude

$(LDK_BUILD):
	mkdir -p $@

$(LDK_BUILD)/ld_start.o: lib/ld-kappara/ld_start.S | $(LDK_BUILD)
	$(USER_CC) $(LDK_CFLAGS) -c $< -o $@

$(LDK_BUILD)/ld_main.o: lib/ld-kappara/ld_main.c | $(LDK_BUILD)
	$(USER_CC) $(LDK_CFLAGS) -c $< -o $@

$(LDK_ELF): $(LDK_OBJS) lib/ld-kappara/linker.ld
	$(USER_LD) -nostdlib -static -s -z max-page-size=4096 \
	           -T lib/ld-kappara/linker.ld -o $@ $(LDK_OBJS)

# ---- libc + /usr/bin standalone ELF programs -----------------------
CMD_BUILD  := build/cmd
LIBC_DIR    := lib/libc
LIBC_SRCS   := $(LIBC_DIR)/src/string.c \
               $(LIBC_DIR)/src/printf.c  \
               $(LIBC_DIR)/src/varargs.c \
               $(LIBC_DIR)/src/decimal.c \
               $(LIBC_DIR)/src/strtod.c  \
               $(LIBC_DIR)/src/stdlib.c  \
               $(LIBC_DIR)/src/io.c      \
               $(LIBC_DIR)/src/poll.c    \
               $(LIBC_DIR)/src/proc.c    \
               $(LIBC_DIR)/src/signal.c  \
               $(LIBC_DIR)/src/malloc.c  \
               $(LIBC_DIR)/src/file.c    \
               $(LIBC_DIR)/src/ctype.c   \
               $(LIBC_DIR)/src/errno.c   \
               $(LIBC_DIR)/src/time.c    \
               $(LIBC_DIR)/src/calendar.c \
               $(LIBC_DIR)/src/dlfcn.c   \
               $(LIBC_DIR)/src/resolv.c
LIBC_OBJS   := $(patsubst $(LIBC_DIR)/src/%.c,$(CMD_BUILD)/libc/%.o,$(LIBC_SRCS)) \
               $(CMD_BUILD)/libc/varargs_fp.o
LIBC_CRT0   := $(CMD_BUILD)/libc/crt0.o
LIBC_SETJMP := $(CMD_BUILD)/libc/setjmp.o
LIBC_A      := $(CMD_BUILD)/libc/libc.a
LIBC_SO     := $(CMD_BUILD)/libc/libc.so

LIBC_CFLAGS := -Wall -Wextra -Werror -std=gnu11 \
               -ffreestanding -nostdlib -nostartfiles \
               -fno-stack-protector -fPIC \
               -mcpu=cortex-a53 -mgeneral-regs-only \
               -O2 -g -MMD -MP \
               -I$(LIBC_DIR)/include
LIBC_FP_CFLAGS := $(filter-out -mgeneral-regs-only,$(LIBC_CFLAGS))

$(CMD_BUILD)/libc $(CMD_BUILD)/libm:
	mkdir -p $@

$(CMD_BUILD)/libc/%.o: $(LIBC_DIR)/src/%.c | $(CMD_BUILD)/libc
	$(USER_CC) $(LIBC_CFLAGS) -c $< -o $@

# The functions of printf with "..." a second time, for programs with floating
# point: <stdio.h> gives them another name then (ADR-0031).  strtod returns a double.
$(CMD_BUILD)/libc/varargs_fp.o: $(LIBC_DIR)/src/varargs.c | $(CMD_BUILD)/libc
	$(USER_CC) $(LIBC_FP_CFLAGS) -c $< -o $@
$(CMD_BUILD)/libc/strtod.o: LIBC_CFLAGS := $(LIBC_FP_CFLAGS)

# <math.h>: Sun's fdlibm, a part of libc.so too.  Its formulas count on every
# operation being rounded, so none may be joined with the next.  The files are
# Sun's and FreeBSD's: what a newer compiler finds in them does not stop the build.
LIBM_DIR    := lib/libm
LIBM_OBJS   := $(patsubst $(LIBM_DIR)/%.c,$(CMD_BUILD)/libm/%.o,$(sort $(wildcard $(LIBM_DIR)/*.c)))
LIBM_CFLAGS := $(filter-out -Werror,$(LIBC_FP_CFLAGS)) -Wno-sign-compare -Wno-maybe-uninitialized \
               -ffp-contract=off -fno-math-errno -fno-asynchronous-unwind-tables -fvisibility=hidden

$(CMD_BUILD)/libm/%.o: $(LIBM_DIR)/%.c | $(CMD_BUILD)/libm
	$(USER_CC) $(LIBM_CFLAGS) -c $< -o $@

# The resolver talks TPI to /dev/udp, so it needs the kernel's net headers.
$(CMD_BUILD)/libc/resolv.o: LIBC_CFLAGS += -Iinclude

$(LIBC_CRT0): $(LIBC_DIR)/aarch64/crt0.S | $(CMD_BUILD)/libc
	$(USER_CC) $(filter-out -finstrument-functions,$(LIBC_CFLAGS)) \
	           -c $< -o $@

$(LIBC_SETJMP): $(LIBC_DIR)/aarch64/setjmp.S | $(CMD_BUILD)/libc
	$(USER_CC) $(filter-out -finstrument-functions,$(LIBC_CFLAGS)) \
	           -c $< -o $@

$(LIBC_A): $(LIBC_OBJS) $(LIBM_OBJS) $(LIBC_SETJMP)
	$(CROSS)ar rcs $@ $^

# DYNAMIC.md stage 6: libc.so shared object.  Same .o files (already
# -fPIC from stage 2), linked with -shared and a proper soname so cmd
# binaries can DT_NEEDED it.  Loaded by the kernel at LIBC_VA = 0x38000000
# for every ET_DYN exec; ld-kappara.so applies its R_AARCH64_RELATIVE relocs
# and resolves cmd binaries' GLOB_DAT / JUMP_SLOT entries against its
# dynsym.
$(LIBC_SO): $(LIBC_OBJS) $(LIBM_OBJS) $(LIBC_SETJMP)
	$(USER_LD) -shared -nostdlib -soname libc.so \
	           -Bsymbolic \
	           -z max-page-size=4096 -s \
	           -o $@ $(LIBC_OBJS) $(LIBM_OBJS) $(LIBC_SETJMP)

# DYNAMIC.md stage 7: tiny shared object for testing
# dlopen / dlsym end-to-end.  It needs libc.so, and has two exported functions
# and one RELATIVE-relocated string pointer.
DLTEST_BUILD := build/dltest
DLTEST_SO    := $(DLTEST_BUILD)/libdltest.so

$(DLTEST_BUILD):
	mkdir -p $@

$(DLTEST_BUILD)/dltest.o: lib/libdltest/dltest.c | $(DLTEST_BUILD)
	$(USER_CC) -Wall -Wextra -Werror -std=gnu11 \
	           -ffreestanding -nostdlib -nostartfiles \
	           -fno-stack-protector -fPIC \
	           -mcpu=cortex-a53 -mgeneral-regs-only \
	           -O2 -g \
	           -I$(LIBC_DIR)/include \
	           -c $< -o $@

# libdltest.so DT_NEEDED's libc.so so its printf / strlen calls go
# through the dlopen resolver's cross-DSO path.
$(DLTEST_SO): $(DLTEST_BUILD)/dltest.o $(LIBC_SO)
	$(USER_LD) -shared -nostdlib -soname libdltest.so \
	           -z max-page-size=4096 -s \
	           --no-dynamic-linker \
	           -o $@ $< -L$(CMD_BUILD)/libc -l:libc.so

# ---- INDIE.md stage 1: publishable SDK ------------------------------
# Collect the artefacts an external build needs (libc.so, crt0.o,
# headers, linker scripts, the kappara-cc wrapper) into build/sdk/
# so people can build cmd-shaped binaries without checking out uts/.
SDK_BUILD := build/sdk

$(SDK_BUILD)/.stamp: $(LIBC_SO) $(LIBC_CRT0) $(LDK_ELF) COPYRIGHT $(LIBM_DIR)/COPYRIGHT \
                    tools/kappara-cc.in user/prog_linker.ld
	rm -rf $(SDK_BUILD)
	mkdir -p $(SDK_BUILD)/sysroot/include
	mkdir -p $(SDK_BUILD)/sysroot/lib
	mkdir -p $(SDK_BUILD)/bin
	# libc headers
	cp -r $(LIBC_DIR)/include/. $(SDK_BUILD)/sysroot/include/
	# selected kernel ABI headers (syscall numbers, ELF types)
	mkdir -p $(SDK_BUILD)/sysroot/include/kappara/abi
	cp include/kappara/abi/syscall.h $(SDK_BUILD)/sysroot/include/kappara/abi/
	cp include/kappara/abi/elf.h     $(SDK_BUILD)/sysroot/include/kappara/abi/
	# libc.so + crt0
	cp $(LIBC_SO)   $(SDK_BUILD)/sysroot/lib/libc.so
	cp $(LIBC_CRT0) $(SDK_BUILD)/sysroot/lib/crt0.o
	cp user/prog_linker.ld $(SDK_BUILD)/sysroot/lib/prog_linker.ld
	# <math.h> is in libc.so.  This one is empty: -lm, as everywhere else, works.
	$(CROSS)ar rcs $(SDK_BUILD)/sysroot/lib/libm.a
	{ cat COPYRIGHT; printf '\n\n--- lib/libm/COPYRIGHT ---\n\n'; cat $(LIBM_DIR)/COPYRIGHT; } \
	    > $(SDK_BUILD)/COPYRIGHT
	# ld-kappara.so for completeness (kernel currently embeds its own
	# copy, but binaries that ship via PT_INTERP -> /lib/ld-kappara.so
	# would reference this artefact).
	cp $(LDK_ELF) $(SDK_BUILD)/sysroot/lib/ld-kappara.so
	# kappara-cc wrapper.  SDK_ROOT is filled in at install time
	# (or pointed at $(SDK_BUILD) when used in-tree).
	sed -e 's,@SDK_ROOT@,$(abspath $(SDK_BUILD)),g' \
	    -e 's,@SDK_CC@,$(USER_CC),g' \
	    tools/kappara-cc.in > $(SDK_BUILD)/bin/kappara-cc
	chmod +x $(SDK_BUILD)/bin/kappara-cc
	touch $@

sdk: $(SDK_BUILD)/.stamp
	@echo "==> SDK ready: $(SDK_BUILD)"
	@echo "    kappara-cc: $(SDK_BUILD)/bin/kappara-cc"
	@echo "    sysroot:    $(SDK_BUILD)/sysroot"

sdk-tarball: sdk
	tar -C $(SDK_BUILD) -czf $(SDK_BUILD)/../kappara-sdk.tar.gz .
	@echo "==> SDK tarball: build/kappara-sdk.tar.gz ($$(du -h build/kappara-sdk.tar.gz | cut -f1))"

# ---- the cross compiler for a computer that has none -----------------
# xPack's build of GNU's compiler for 64-bit ARM without a system
# (aarch64-none-elf), one archive for each kind of computer.  The sums
# are the SHA-256 that xPack publishes beside each archive.  The Mac
# ones need macOS 11 or newer.  curl leaves no quarantine mark on what
# it fetches, so macOS runs the compiler without asking.
CROSS_URL  := https://github.com/xpack-dev-tools/aarch64-none-elf-gcc-xpack/releases/download/v$(CROSS_VERSION)
CROSS_HOST := $(shell uname -s | sed -e 's/Darwin/darwin/' -e 's/Linux/linux/')-$(shell uname -m | sed -e 's/x86_64/x64/' -e 's/aarch64/arm64/')
CROSS_SUM_darwin-x64   := d410f9f73d194e57704fea04e5ceeede992790f901e43614bbba4fcc173dd2ee
CROSS_SUM_darwin-arm64 := d7efeab33982bb4a50be816b9a327045b93678940aee872501233a34e0ba41a2
CROSS_SUM_linux-x64    := 052e1aadd7b3adde960299f50da956eb34c1503a7299b5bea3a330d9407bf250
CROSS_SUM_linux-arm64  := 94ea26098d0f63c3d845b7368d9ad971c1cf9c7f13019722d820c165e7331248
CROSS_FILE := xpack-aarch64-none-elf-gcc-$(CROSS_VERSION)-$(CROSS_HOST).tar.gz

cross:
	@if [ -x $(CROSS_DIR)/bin/aarch64-none-elf-gcc ]; then \
	     echo "==> the cross compiler is there: $(CROSS_DIR)"; exit 0; fi; \
	 [ -n "$(CROSS_SUM_$(CROSS_HOST))" ] || { \
	     echo "make cross: there is no compiler for this kind of computer ($(CROSS_HOST))"; exit 1; }; \
	 mkdir -p cross; \
	 echo "==> fetching $(CROSS_FILE), about 150 MB"; \
	 curl -L --fail --retry 3 -o cross/$(CROSS_FILE) $(CROSS_URL)/$(CROSS_FILE) || { \
	     echo "make cross: the download failed"; rm -f cross/$(CROSS_FILE); exit 1; }; \
	 sum=$$( { sha256sum cross/$(CROSS_FILE) 2>/dev/null || shasum -a 256 cross/$(CROSS_FILE); } | cut -d' ' -f1 ); \
	 [ "$$sum" = "$(CROSS_SUM_$(CROSS_HOST))" ] || { \
	     echo "make cross: $(CROSS_FILE) is not the file that was expected, and is deleted"; \
	     rm -f cross/$(CROSS_FILE); exit 1; }; \
	 echo "==> unpacking, about 430 MB"; \
	 tar xzf cross/$(CROSS_FILE) -C cross && rm -f cross/$(CROSS_FILE) || exit 1; \
	 $(CROSS_DIR)/bin/aarch64-none-elf-gcc --version | head -n 1 || { \
	     echo "make cross: the compiler does not run on this computer"; exit 1; }; \
	 echo "==> the cross compiler is ready in $(CROSS_DIR); make uses it from now on"

.PHONY: sdk sdk-tarball cross

# ---- /usr/bin standalone ELF programs --------------------------------
CMD_BUILD  := build/cmd
CMD_NAMES  := ps ping ifconfig netstat test tcpconnect ftpd \
              ls ll cat cp mv rm head tail wc grep echo uptime \
              nm ldd objdump host mount more dhcpagent mkfs date ntpd
# These go to /bin instead.
BIN_NAMES  := tellme modeld load mknod strsetup dispadmin vi ked
CMD_ELFS   := $(addprefix $(CMD_BUILD)/, $(addsuffix .elf, $(CMD_NAMES) $(BIN_NAMES)))

CMD_CFLAGS := -Wall -Wextra -Werror -std=gnu11 -mno-outline-atomics \
              -ffreestanding -nostdlib -nostartfiles \
              -fno-stack-protector -fPIE \
              -mcpu=cortex-a53 -mgeneral-regs-only \
              -O2 -g \
              -I$(LIBC_DIR)/include \
              -Iinclude

# Only the programs with a language model use floating point (ADR-0002).
$(CMD_BUILD)/tellme.o $(CMD_BUILD)/modeld.o: \
    CMD_CFLAGS := $(filter-out -mgeneral-regs-only,$(CMD_CFLAGS)) \
                  -O3 -fno-math-errno $(SAME_MATHS) -Ibuild
$(CMD_BUILD)/tellme.o: cmd/manual.h cmd/maths.h cmd/bigmodel.h cmd/devmodel.h cmd/wording.h \
                       cmd/rules.h cmd/paper.h build/version.h
# It does not need all of the headers it shares with tellme.
$(CMD_BUILD)/modeld.o: CMD_CFLAGS += -Wno-unused-function
$(CMD_BUILD)/modeld.o: cmd/completions.h cmd/bigmodel.h cmd/devmodel.h cmd/maths.h cmd/tpi.h
$(CMD_BUILD)/ftpd.o: cmd/tpi.h

# What man and tellme read (cmd/manual.h): kappara's texts, packed, and the index of them
# that the language model makes (ADR-0028).  The texts are the manual, the documents and all
# of the source code (ADR-0029).  A program that runs here cuts them into pieces and lets the
# model read each piece that has no entry in the index yet, when the model is here ($(MODEL):
# make fetch-model).  That is more than a second for a piece: an hour and a half for all of
# them the first time, and after that only what changed.  Without the model the build goes on,
# and tellme does not find the pieces that have no entry.
#
# The index is not in the repository.  GitHub keeps one at the release `phone`, beside the
# model: `make fetch-index` takes it, and the next `make` uses every entry of it that fits.
MAN_PAGES := $(sort $(wildcard man/*.txt))
SOURCE    := $(sort $(shell find uts lib cmd user include ios -type f -name '*.[chSm]'))
TEXTS     := $(MAN_PAGES) README.md $(sort $(wildcard docs/*.md)) $(sort $(wildcard docs/adr/*.md)) \
             $(SOURCE)
INDEX     := build/kappara.index
INDEX_AT  := https://github.com/teoleg/kappara/releases/download/phone/kappara.index

build/index-manual: tools/index-manual.c cmd/manual.h cmd/rules.h cmd/bigmodel.h cmd/maths.h \
                    include/kappara/io/model_req.h
	@mkdir -p $(@D)
	$(HOST_TOOL) -o $@ $<

# Everything one can type.  man shows the pages of commands first.
build/commands.txt: tools/check-pages.py user/init.c uts/os/user/user.c $(wildcard cmd/*.c)
	@mkdir -p $(@D)
	@python3 tools/check-pages.py --commands > $@.new
	@cmp -s $@.new $@ && rm $@.new && touch $@ || mv $@.new $@

# One rule writes both files.  The index is also what it reads, so the rule runs again when
# pieces have no entry and the model is here now, or when an index was fetched since.  The
# model is no prerequisite: make must never try to make that file (`make model`, 10 GB).
INDEX_AGAIN := $(shell { test -f $(INDEX).missing && test -f $(MODEL); } \
                       || test $(INDEX).fetched -nt build/manual && echo again)
.PHONY: index-again
build/manual: $(TEXTS) build/index-manual build/commands.txt models/gemma4/sha256 tools/check-pages.py \
              man docs docs/adr $(if $(INDEX_AGAIN),index-again)
	@python3 tools/check-pages.py
	@build/index-manual $@ $(INDEX) models/gemma4/sha256 $(MODEL) build/commands.txt $(TEXTS)
$(INDEX): build/manual
	@test -f $@ || { rm -f $<; $(MAKE) --no-print-directory $<; }

# /usr/src in kappara: the source code and the documents that this kernel is made from, byte for
# byte as they are here now.  Only these kinds of files, so that a key or a picture that lies in
# one of the directories does not get in.  Left out is what belongs to Claude or to git: .claude,
# CLAUDE.md, .github and .gitignore, which are not named here, and NOT_IN_SRC.  Of attic/ only the
# letters are in use: the app's green terminal draws with them (ios/app/dots.c).
SRC_KINDS  := %.c %.h %.S %.m %.ld %.py %.sh %.in %.txt %.md \
              %.plist %.json %.xcprivacy %.pbxproj ios/release ios/store %/COPYRIGHT %/LICENSE
NOT_IN_SRC := tools/adr-gate.py docs/adr/0001-% docs/adr/0017-% \
              tools/ci-changed.sh tools/ci-run.sh tools/take-kernel.sh docs/releases/%
USR_SRC := Makefile README.md COPYRIGHT attic/raspi3b/font8x8.c \
           $(filter-out $(NOT_IN_SRC),$(filter $(SRC_KINDS),$(sort $(shell \
             find uts lib cmd user include ios tools man docs models -type f ! -name '.*' ! -path '*/xcuserdata/*'))))

# The list is a file, so that a file that is gone starts this too.
.PHONY: src-list
build/usrsrc.list: src-list
	@mkdir -p $(@D)
	@printf '%s\n' $(USR_SRC) | cmp -s - $@ || printf '%s\n' $(USR_SRC) > $@
build/usrsrc.S: build/usrsrc.list tools/make-src.py build/manual $(USR_SRC)
	@python3 tools/make-src.py $@ build/manual $(USR_SRC)
$(BUILD)/usrsrc.o: build/usrsrc.S
	$(CC) $(ASFLAGS) -c $< -o $@

# It asks for half a minute: GitHub removes the old file some seconds before the new one is there.
.PHONY: fetch-index
fetch-index:
	@mkdir -p $(BUILD)
	@curl -fL --retry 6 --retry-delay 5 --retry-all-errors --no-progress-meter -o $(INDEX).fetched.new $(INDEX_AT) \
	    && mv $(INDEX).fetched.new $(INDEX).fetched \
	    || { rm -f $(INDEX).fetched.new; echo "fetch-index: GitHub has no index at $(INDEX_AT)"; exit 1; }
	@echo "==> $(INDEX).fetched is here; the next make takes every entry of it that fits"

$(CMD_BUILD)/%.o: cmd/%.c | $(CMD_BUILD)
	$(USER_CC) $(CMD_CFLAGS) -MMD -MP -c $< -o $@

$(CMD_BUILD)/%.elf: $(CMD_BUILD)/%.o $(LIBC_CRT0) $(LIBC_SO) user/prog_linker.ld
	$(USER_LD) -nostdlib -pie -s -z max-page-size=4096 \
	           --no-dynamic-linker \
	           -T user/prog_linker.ld -o $@ $(LIBC_CRT0) $< \
	           -L$(CMD_BUILD)/libc -l:libc.so

$(CMD_BUILD):
	mkdir -p $@

$(BUILD)/uts/aarch64/usrblobs.o: $(CMD_ELFS) $(LDK_ELF) $(LIBC_SO) $(DLTEST_SO) uts/aarch64/usrblobs.S \
                                  build/manual $(INDEX)
	$(CC) $(ASFLAGS) -c uts/aarch64/usrblobs.S -o $@

# Tell make that userblob.o / helloblob.o depend on the files they incbin.
$(BUILD)/uts/aarch64/userblob.o:  $(USER_BIN)
$(BUILD)/uts/aarch64/helloblob.o: $(HELLO_ELF)

# Pull in compiler-emitted header deps so editing a header forces a
# rebuild of every .o that includes it.  Placed at the very end so
# the .d files' rules don't poison the default-goal selection.
-include $(DEPS) $(wildcard $(CMD_BUILD)/*.d $(CMD_BUILD)/libc/*.d $(CMD_BUILD)/libm/*.d)
