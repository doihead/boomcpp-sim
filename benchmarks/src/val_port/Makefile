# val_port/Makefile -- validation-suite "long half" ports (TACLeBench + LLVM
# test-suite programs), PINNED-LAYOUT recipe: same family as ../mibench_port
# and ../cmp_port (see ubench/README_PINNED.md).  HOST=1 builds native.
#
# Extra vs mibench_port:
#  * every non-driver source is compiled with `-Dmain=vp_main` and
#    `-include $(UBENCH)/port_io.h` (the shim shared with cmp_port/mibench_port),
#    so pristine program sources are used
#    unmodified (main() becomes vp_main(), stdio/rand calls become the pinned,
#    libc-free vp_* shims that fold output into a checksum -- nothing from the
#    unpinned runtime runs inside the ROI on their account).  main.c is the
#    ROI driver (see README.md).  variants/<w>/port.mk may add <w>_CFLAGS.
#  * a third image, <w>.spike.elf (plain newlib + pk, rdinstret ROI), for
#    exact RISC-V instruction sizing on the head node: `make size`.
# Paths are relative to this Makefile; override on the command line if needed.
BENCH   ?= $(abspath $(CURDIR)/..)
UBENCH  ?= $(BENCH)/ubench
# Toolchain: riscv64-unknown-elf-* from PATH, or set TOOLS=<dir holding the binaries>.
TOOLS   ?=
TOOL_PREFIX := $(if $(TOOLS),$(TOOLS)/,)riscv64-unknown-elf-
# spike + pk for `make size` (instruction sizing only; not needed to build)
PK      ?= pk
PYTHON  ?= python3

# Benches moved into the TRAINING suite (2026-09-24 alternating split; see
# moved_to_train-20260924.json and ../move_val_to_train.py) keep their sources
# here but are no longer val workloads: their images live in
# ../generated_bench/build.  Rebuild one with `make WORKLOADS=<w>` and copy.
MOVED_TO_TRAIN := $(shell cat moved_to_train.txt 2>/dev/null)
WORKLOADS := $(filter-out $(MOVED_TO_TRAIN),$(notdir $(wildcard variants/*)))

ifeq ($(HOST),1)
CC      := gcc
OBJDUMP := objdump
BUILD   := build-host
ARCH_FLAGS :=
PORT_DEFS  :=
else
CC      := $(TOOL_PREFIX)gcc
OBJDUMP := $(TOOL_PREFIX)objdump
BUILD   := build
ARCH   ?= rv64imafd_zicsr_zifencei
ABI    ?= lp64d
CMODEL ?= medany
ARCH_FLAGS := -march=$(ARCH) -mabi=$(ABI) -mcmodel=$(CMODEL)
PORT_DEFS := -DVP_RISCV -I$(UBENCH)
endif
OBJ := $(BUILD)/obj

CFLAGS := -std=gnu99 -O2 -fcommon -w -fno-builtin-printf \
	$(ARCH_FLAGS) \
	-ffunction-sections -fdata-sections \
	$(PORT_DEFS) -I$(CURDIR)/support
GEM5_CFLAGS  := $(CFLAGS) -DTARGET_GEM5=1 -DPLATFORM_GEM5=1
VER_CFLAGS   := $(CFLAGS) -DTARGET_VERILATOR=1
# sizing image: the toolchain has no non-C newlib multilib for a plain link,
# so it uses rv64gc (instruction COUNT is unaffected; only encoding).
SPIKE_CFLAGS := $(filter-out $(ARCH_FLAGS),$(CFLAGS)) -march=rv64gc -mabi=lp64d -mcmodel=medany -DTARGET_SPIKE=1
GEM5_LDFLAGS := -static -nostartfiles -specs=nano.specs -specs=nosys.specs \
	-T $(UBENCH)/link_gem5.ld -u _printf_float -Wl,--gc-sections -lm
GEM5_SUPPORT := $(UBENCH)/crt0.S $(UBENCH)/syscalls_nosemi.c $(UBENCH)/m5op.S
ifeq ($(HOST),1)
LDFLAGS := -lm
else
LDFLAGS := -static -specs=$(UBENCH)/htif_nano.specs -T $(UBENCH)/htif.ld -L$(UBENCH) \
	-u _printf_float -Wl,--gc-sections -lm
endif
# pristine program sources (everything except the main.c driver)
PORT_SRC_FLAGS := -Dmain=vp_main -include $(UBENCH)/port_io.h

-include $(wildcard variants/*/port.mk)

$(BUILD) $(OBJ):
	mkdir -p $@

$(OBJ)/gem5.roi.o: $(UBENCH)/roi_gem5.c | $(OBJ)
	$(CC) $(GEM5_CFLAGS) -I$(UBENCH) -c $< -o $@
# boomcpp: the ports in benchmarks/bin/ were built with the TMA-dump variant of roi_end
$(OBJ)/verilator.roi.o: $(UBENCH)/roi_verilator_tma.c | $(OBJ)
	$(CC) $(VER_CFLAGS) -I$(UBENCH) -c $< -o $@
$(OBJ)/spike.roi.o: support/roi_spike.c | $(OBJ)
	$(CC) $(SPIKE_CFLAGS) -c $< -o $@
# shared pinned shim (a *.bench.o so the linker scripts place it with bench code);
# -fno-builtin & co. keep gcc from turning its loops into unpinned libc calls
SHIM_CFLAGS := -fno-builtin -fno-tree-loop-distribute-patterns
$(OBJ)/port_io.gem5.bench.o: $(UBENCH)/port_io.c $(UBENCH)/port_io.h | $(OBJ)
	$(CC) $(GEM5_CFLAGS) $(SHIM_CFLAGS) -c $< -o $@
$(OBJ)/port_io.verilator.bench.o: $(UBENCH)/port_io.c $(UBENCH)/port_io.h | $(OBJ)
	$(CC) $(VER_CFLAGS) $(SHIM_CFLAGS) -c $< -o $@
$(OBJ)/port_io.spike.bench.o: $(UBENCH)/port_io.c $(UBENCH)/port_io.h | $(OBJ)
	$(CC) $(SPIKE_CFLAGS) $(SHIM_CFLAGS) -c $< -o $@

# per-workload rules: every variants/<w>/*.c -> $(OBJ)/<w>.<src>.<target>.bench.o
define WORKLOAD_RULE
$(OBJ)/$(1).%.gem5.bench.o: variants/$(1)/%.c $(wildcard variants/$(1)/*.h) $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$(GEM5_CFLAGS) $$(if $$(filter main.c,$$(notdir $$<)),,$$(PORT_SRC_FLAGS)) $$($(1)_CFLAGS) -Ivariants/$(1) -c $$< -o $$@
$(OBJ)/$(1).%.verilator.bench.o: variants/$(1)/%.c $(wildcard variants/$(1)/*.h) $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$(VER_CFLAGS) $$(if $$(filter main.c,$$(notdir $$<)),,$$(PORT_SRC_FLAGS)) $$($(1)_CFLAGS) -Ivariants/$(1) -c $$< -o $$@
$(OBJ)/$(1).%.spike.bench.o: variants/$(1)/%.c $(wildcard variants/$(1)/*.h) $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$(SPIKE_CFLAGS) $$(if $$(filter main.c,$$(notdir $$<)),,$$(PORT_SRC_FLAGS)) $$($(1)_CFLAGS) -Ivariants/$(1) -c $$< -o $$@
$(BUILD)/$(1).gem5.elf: $(patsubst variants/$(1)/%.c,$(OBJ)/$(1).%.gem5.bench.o,$(wildcard variants/$(1)/*.c)) $(OBJ)/port_io.gem5.bench.o $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $(UBENCH)/link_gem5.ld | $(BUILD)
	$$(CC) $$(GEM5_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $$(GEM5_LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).gem5.dump
$(BUILD)/$(1).verilator.riscv: $(patsubst variants/$(1)/%.c,$(OBJ)/$(1).%.verilator.bench.o,$(wildcard variants/$(1)/*.c)) $(OBJ)/port_io.verilator.bench.o $(OBJ)/verilator.roi.o $(UBENCH)/htif.ld | $(BUILD)
	$$(CC) $$(VER_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/verilator.roi.o $$(LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).verilator.dump
$(BUILD)/$(1).spike.elf: $(patsubst variants/$(1)/%.c,$(OBJ)/$(1).%.spike.bench.o,$(wildcard variants/$(1)/*.c)) $(OBJ)/port_io.spike.bench.o $(OBJ)/spike.roi.o | $(BUILD)
	$$(CC) $$(SPIKE_CFLAGS) $$^ -o $$@ -lm
$(BUILD)/$(1).exe: $(wildcard variants/$(1)/*.c) $(UBENCH)/port_io.c support/roi_spike.c | $(BUILD)
	$$(CC) $$(CFLAGS) $$(PORT_SRC_FLAGS) $$($(1)_CFLAGS) -Ivariants/$(1) $$(filter-out %/main.c,$$(filter %.c,$$^)) -c -o /dev/null 2>/dev/null || true
	$$(CC) $$(CFLAGS) $$($(1)_CFLAGS) -Ivariants/$(1) -c variants/$(1)/main.c -o $(BUILD)/$(1).host.main.o
	$$(CC) $$(CFLAGS) $$(PORT_SRC_FLAGS) $$($(1)_CFLAGS) -Ivariants/$(1) $$(filter-out %/main.c %/port_io.c %/roi_spike.c,$$(filter %.c,$$^)) -c -o $(BUILD)/$(1).host.src.o 2>/dev/null || true
	$$(CC) $$(CFLAGS) $$($(1)_CFLAGS) -Ivariants/$(1) $$(filter-out %/main.c,$$(filter %.c,$$^)) $(BUILD)/$(1).host.main.o -o $$@ $$(LDFLAGS) $$(PORT_SRC_FLAGS)
size-$(1): $(BUILD)/$(1).spike.elf
	@printf "%-18s " $(1); timeout 1800 spike $(PK) $$< 2>&1 | tr '\n' ' ' | sed -E 's/.*instret=([0-9]+).*(checksum = 0x[0-9a-f]+).*/\1 instret  \2/'; echo
endef
$(foreach w,$(WORKLOADS),$(eval $(call WORKLOAD_RULE,$(w))))

ifeq ($(HOST),1)
ALL := $(foreach w,$(WORKLOADS),$(BUILD)/$(w).exe)
else
ALL := $(foreach w,$(WORKLOADS),$(BUILD)/$(w).verilator.riscv $(BUILD)/$(w).gem5.elf)
endif
SPIKE_ALL := $(foreach w,$(WORKLOADS),$(BUILD)/$(w).spike.elf)
.PHONY: all spike size check clean
all: $(ALL)
spike: $(SPIKE_ALL)
# exact RISC-V ROI instruction count of every workload (spike + pk, head node)
size: $(foreach w,$(WORKLOADS),size-$(w))
check: all
	cd $(UBENCH) && RISCV_PREFIX=$(TOOL_PREFIX) PINNED_BUILD_DIR=$(CURDIR)/$(BUILD) $(PYTHON) check_pinned_layout.py $(WORKLOADS)
clean:
	rm -rf build build-host
