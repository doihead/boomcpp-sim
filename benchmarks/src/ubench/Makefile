# ubench/Makefile — build the microbenchmarks for the gem5<->BOOM alignment loop.
#
# For each benchmark <B> (a subdirectory containing bench.c) this produces:
#   build/<B>.gem5.elf          bare-metal gem5 image (UART @0x10000000, RAM @0x80000000)
#   build/<B>.verilator.riscv   Chipyard/Verilator image via HTIF
# plus a .dump disassembly for each.  All outputs land in build/ (gitignored).
# These are the same sources (common.h ROI markers) the alignment loop's
# run_compare.py was validated against.
#
# Toolchain: the riscv64-unknown-elf-* GCC from the conda env (see ../env.yml):
#     conda env create -f ../env.yml && conda activate benchmarks-build
# Self-contained: the riscv-tools package ships htif_nano.specs + htif.ld for the
# verilator link, and gem5's m5 ops (m5_work_begin/end + m5_exit) are vendored
# here (m5op.S + gem5/, BSD, from gem5's util/m5) and assembled straight into the
# gem5 images — no gem5 checkout needed.
#
# Usage (run from this directory):
#     make                       # gem5.elf + verilator.riscv for every bench
#     make gem5 | make verilator # one target family
#     make build/MCS.gem5.elf    # a single artifact
#     make regen-rand            # regenerate randArr.h
#     make clean

RISCV_PREFIX ?= riscv64-unknown-elf-
CC      := $(RISCV_PREFIX)gcc
OBJDUMP := $(RISCV_PREFIX)objdump
PYTHON  ?= python3

BUILD   := build

ARCH    ?= rv64imafd_zicsr_zifencei
ABI     ?= lp64d
CMODEL  ?= medany

COMMON_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -fno-common -fno-builtin-printf \
                 -march=$(ARCH) -mabi=$(ABI) -mcmodel=$(CMODEL) \
                 -ffunction-sections -fdata-sections -I. -DWARMUP_HEAT=1 -DGLOBAL_SCALE_FACTOR=1

# Verilator (Chipyard): HTIF newlib.  htif_nano.specs pulls in htif.ld and
# libgloss_htif, so no explicit linker script / -L is needed.  The verilator
# ROI path reads CSR perf counters via riscv.h / riscv_encoding.h (vendored).
VER_CFLAGS  := $(COMMON_CFLAGS) -DTARGET_VERILATOR=1
# htif_nano.specs / htif.ld / libgloss_htif.a are vendored in this dir (the
# riscv-tools conda package does NOT ship them); -L. lets ld find libgloss_htif.a.
# -T htif.ld: the specs file's `-dT htif.ld%s` resolves against the toolchain's
# startfile dirs, NOT this directory, so the pinned local script must be passed
# explicitly (-T overrides -dT).
VER_LDFLAGS := -static -specs=htif_nano.specs -T htif.ld -L. -lm

# gem5 bare-metal: local startup (crt0.S) + syscalls (UART putc, sbrk, exit) +
# linker script, on newlib nano/nosys.  common.h's gem5 ROI markers
# (m5_work_begin/end, m5_exit) come from the vendored m5op.S + gem5/ headers,
# assembled straight into each image — no gem5 checkout / libm5 needed.
GEM5_CFLAGS  := $(COMMON_CFLAGS) -DTARGET_GEM5=1 -DPLATFORM_GEM5=1
GEM5_LDFLAGS := -static -nostartfiles -specs=nano.specs -specs=nosys.specs \
                -T link_gem5.ld -lm
GEM5_SUPPORT := crt0.S syscalls_nosemi.c m5op.S
SHARED_HDRS  := common.h riscv.h riscv_encoding.h
GEM5_DEPS    := crt0.S syscalls_nosemi.c link_gem5.ld m5op.S roi_gem5.c \
                gem5/m5ops.h gem5/asm/generic/m5ops.h
VER_DEPS     := htif.ld htif_nano.specs roi_verilator.c

# Pinned layout: bench.c is compiled to a NAMED object (<B>.<target>.bench.o)
# and the ROI markers to <target>.roi.o so the linker scripts can place them
# (and libm) at target-independent addresses -- see link_gem5.ld / htif.ld.
# `make check` verifies, per bench, that every bench function and data symbol
# has identical bytes/addresses in both images and that sp at kernel entry
# matches (check_pinned_layout.py).
OBJ       := $(BUILD)/obj
BENCHES   := $(notdir $(patsubst %/bench.c,%,$(wildcard */bench.c)))
GEM5_ELFS := $(addprefix $(BUILD)/,$(addsuffix .gem5.elf,$(BENCHES)))
VER_ELFS  := $(addprefix $(BUILD)/,$(addsuffix .verilator.riscv,$(BENCHES)))

.PHONY: all gem5 verilator check clean regen-rand
all: gem5 verilator
gem5: $(GEM5_ELFS)
verilator: $(VER_ELFS)
check: all
	$(PYTHON) check_pinned_layout.py $(BENCHES)

$(BUILD) $(OBJ):
	mkdir -p $@

$(OBJ)/gem5.roi.o: roi_gem5.c gem5/m5ops.h | $(OBJ)
	$(CC) $(GEM5_CFLAGS) -c $< -o $@
$(OBJ)/verilator.roi.o: roi_verilator.c riscv.h riscv_encoding.h | $(OBJ)
	$(CC) $(VER_CFLAGS) -c $< -o $@

define UBENCH_RULE
# every source in the bench dir becomes a named object (<B>.<src>.<target>.bench.o)
# so the linker scripts can pin all of them (multi-file holdout benches included)
$(OBJ)/$(1).%.gem5.bench.o: $(1)/%.c $(wildcard $(1)/*.h) $(SHARED_HDRS) | $(OBJ)
	$(CC) $(GEM5_CFLAGS) -I$(1) -c $$< -o $$@
$(OBJ)/$(1).%.verilator.bench.o: $(1)/%.c $(wildcard $(1)/*.h) $(SHARED_HDRS) | $(OBJ)
	$(CC) $(VER_CFLAGS) -I$(1) -c $$< -o $$@
$(BUILD)/$(1).gem5.elf: $(patsubst $(1)/%.c,$(OBJ)/$(1).%.gem5.bench.o,$(wildcard $(1)/*.c)) $(OBJ)/gem5.roi.o $(GEM5_DEPS) | $(BUILD)
	$(CC) $(GEM5_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $(GEM5_LDFLAGS) -o $$@
	$(OBJDUMP) -D $$@ > $(BUILD)/$(1).gem5.dump
$(BUILD)/$(1).verilator.riscv: $(patsubst $(1)/%.c,$(OBJ)/$(1).%.verilator.bench.o,$(wildcard $(1)/*.c)) $(OBJ)/verilator.roi.o $(VER_DEPS) | $(BUILD)
	$(CC) $(VER_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/verilator.roi.o $(VER_LDFLAGS) -o $$@
	$(OBJDUMP) -D $$@ > $(BUILD)/$(1).verilator.dump
endef
$(foreach b,$(BENCHES),$(eval $(call UBENCH_RULE,$(b))))

clean:
	rm -rf $(BUILD)

regen-rand:
	@for d in $(BENCHES); do \
	    if [ -f $$d/rand_arr_args.txt ]; then \
	        echo "[gen] $$d/randArr.h"; \
	        (cd $$d && $(PYTHON) ../rand_c_arr.py $$(cat rand_arr_args.txt)); \
	    fi; \
	done
