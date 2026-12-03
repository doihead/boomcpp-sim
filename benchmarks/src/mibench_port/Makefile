# mibench_port/Makefile -- MiBench holdout ports, PINNED-LAYOUT recipe (see
# ubench/README_PINNED.md and ../cmp_port/Makefile).  HOST=1 builds native.
# Paths are relative to this Makefile; override on the command line if needed.
BENCH   ?= $(abspath $(CURDIR)/..)
UBENCH  ?= $(BENCH)/ubench
# Toolchain: riscv64-unknown-elf-* from PATH, or set TOOLS=<dir holding the binaries>.
TOOLS   ?=
TOOL_PREFIX := $(if $(TOOLS),$(TOOLS)/,)riscv64-unknown-elf-
PYTHON  ?= python3

WORKLOADS := adpcm gsm dijkstra basicmath bitcount susan \
	mad ispell rsynth lame tiff2bw tiff2rgba tiffdither tiffmedian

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
PORT_DEFS := -DMB_RISCV -I$(UBENCH)
# pinned stdio shim (ubench/port_io.h, 2026-09-16): every kernel source gets
# it via -include so no libc stdio / write() runs inside the ROI (ispell's
# in-memory redirect keeps working: its vsnprintf becomes the pinned one).
# The main.c driver is compiled WITHOUT it and prints the checksum line with
# the real printf after ROI_END.
INCLUDE_SHIM := -include $(UBENCH)/port_io.h
SHIM_CFLAGS  := -fno-builtin -fno-tree-loop-distribute-patterns
endif
OBJ := $(BUILD)/obj

CFLAGS := -std=gnu99 -O2 -fcommon -w -fno-builtin-printf \
	$(ARCH_FLAGS) \
	-ffunction-sections -fdata-sections \
	$(PORT_DEFS)
GEM5_CFLAGS  := $(CFLAGS) -DTARGET_GEM5=1 -DPLATFORM_GEM5=1
VER_CFLAGS   := $(CFLAGS) -DTARGET_VERILATOR=1
GEM5_LDFLAGS := -static -nostartfiles -specs=nano.specs -specs=nosys.specs \
	-T $(UBENCH)/link_gem5.ld -u _printf_float -Wl,--gc-sections -lm
GEM5_SUPPORT := $(UBENCH)/crt0.S $(UBENCH)/syscalls_nosemi.c $(UBENCH)/m5op.S
ifeq ($(HOST),1)
LDFLAGS := -lm
else
LDFLAGS := -static -specs=$(UBENCH)/htif_nano.specs -T $(UBENCH)/htif.ld -L$(UBENCH) \
	-u _printf_float -Wl,--gc-sections -lm
endif

$(BUILD) $(OBJ):
	mkdir -p $@

$(OBJ)/gem5.roi.o: $(UBENCH)/roi_gem5.c | $(OBJ)
	$(CC) $(GEM5_CFLAGS) -I$(UBENCH) -c $< -o $@
$(OBJ)/verilator.roi.o: $(UBENCH)/roi_verilator.c | $(OBJ)
	$(CC) $(VER_CFLAGS) -I$(UBENCH) -c $< -o $@
$(OBJ)/port_io.gem5.bench.o: $(UBENCH)/port_io.c $(UBENCH)/port_io.h | $(OBJ)
	$(CC) $(GEM5_CFLAGS) $(SHIM_CFLAGS) -c $< -o $@
$(OBJ)/port_io.verilator.bench.o: $(UBENCH)/port_io.c $(UBENCH)/port_io.h | $(OBJ)
	$(CC) $(VER_CFLAGS) $(SHIM_CFLAGS) -c $< -o $@

# per-workload rules: every variants/<w>/*.c -> $(OBJ)/<w>.<src>.<target>.bench.o
define WORKLOAD_RULE
$(OBJ)/$(1).%.gem5.bench.o: variants/$(1)/%.c $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$(GEM5_CFLAGS) $$(if $$(filter main.c,$$(notdir $$<)),,$$(INCLUDE_SHIM)) -Ivariants/$(1) -c $$< -o $$@
$(OBJ)/$(1).%.verilator.bench.o: variants/$(1)/%.c $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$(VER_CFLAGS) $$(if $$(filter main.c,$$(notdir $$<)),,$$(INCLUDE_SHIM)) -Ivariants/$(1) -c $$< -o $$@
$(BUILD)/$(1).gem5.elf: $(patsubst variants/$(1)/%.c,$(OBJ)/$(1).%.gem5.bench.o,$(wildcard variants/$(1)/*.c)) $(OBJ)/port_io.gem5.bench.o $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $(UBENCH)/link_gem5.ld | $(BUILD)
	$$(CC) $$(GEM5_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $$(GEM5_LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).gem5.dump
$(BUILD)/$(1).verilator.riscv: $(patsubst variants/$(1)/%.c,$(OBJ)/$(1).%.verilator.bench.o,$(wildcard variants/$(1)/*.c)) $(OBJ)/port_io.verilator.bench.o $(OBJ)/verilator.roi.o $(UBENCH)/htif.ld | $(BUILD)
	$$(CC) $$(VER_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/verilator.roi.o $$(LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).verilator.dump
$(BUILD)/$(1).exe: $(wildcard variants/$(1)/*.c) | $(BUILD)
	$$(CC) $$(CFLAGS) $$^ -o $$@ $$(LDFLAGS)
endef
$(foreach w,$(WORKLOADS),$(eval $(call WORKLOAD_RULE,$(w))))

ifeq ($(HOST),1)
ALL := $(foreach w,$(WORKLOADS),$(BUILD)/$(w).exe)
else
ALL := $(foreach w,$(WORKLOADS),$(BUILD)/$(w).verilator.riscv $(BUILD)/$(w).gem5.elf)
endif
.PHONY: all check clean
all: $(ALL)
check: all
	cd $(UBENCH) && PINNED_BUILD_DIR=$(CURDIR)/$(BUILD) $(PYTHON) check_pinned_layout.py $(WORKLOADS)
clean:
	rm -rf build build-host
