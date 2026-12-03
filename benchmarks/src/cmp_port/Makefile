# cmp_port/Makefile -- CoreMark-PRO holdout ports, PINNED-LAYOUT recipe.
# Every source becomes a named `<bench>.<mangled-src>.<target>.bench.o` object
# and the link uses the ubench pinned linker scripts, so the gem5 and Verilator
# images place all benchmark code/data at identical addresses (see
# ubench/README_PINNED.md).  `make check` verifies it.  HOST=1 builds native.
# Paths are relative to this Makefile; override on the command line if needed.
BENCH   ?= $(abspath $(CURDIR)/..)
UBENCH  ?= $(BENCH)/ubench
# Toolchain: riscv64-unknown-elf-* from PATH, or set TOOLS=<dir holding the binaries>.
TOOLS   ?=
TOOL_PREFIX := $(if $(TOOLS),$(TOOLS)/,)riscv64-unknown-elf-
CMP     ?= $(BENCH)/coremark-pro
PYTHON  ?= python3

ifeq ($(HOST),1)
CC      := gcc
OBJDUMP := objdump
BUILD   := build-host
EXT     := .exe
ARCH_FLAGS :=
else
CC      := $(TOOL_PREFIX)gcc
OBJDUMP := $(TOOL_PREFIX)objdump
BUILD   := build
EXT     := .verilator.riscv
ARCH   ?= rv64imafd_zicsr_zifencei
ABI    ?= lp64d
CMODEL ?= medany
ARCH_FLAGS := -march=$(ARCH) -mabi=$(ABI) -mcmodel=$(CMODEL)
endif
OBJ := $(BUILD)/obj

PORT_DEFS := \
	-DHOST_EXAMPLE_CODE=1 -DUSE_CLOCK=1 -DNO_ALIGNED_ALLOC=1 \
	-DUSE_SINGLE_CONTEXT=1 \
	-DEE_SIZEOF_LONG=8 -DEE_SIZEOF_PTR=8

INC := -I$(CMP)/mith/include -I$(CMP)/mith/al/include -I$(CMP)/mith/src

# Vendored ubench checkout: single source for common.h ROI markers, riscv
# CSR headers, and the gem5 bare-metal support (crt0/syscalls/m5op/ldscript).

# riscv only: MITH ticks = raw mcycle (th_al.c CMP_RDCYCLE_TICKS branch) and
# ROI markers around MITH's timed section (th_al.c CMP_HOLDOUT_ROI branch,
# using $(UBENCH)/common.h).  Host keeps clock() and no ROI.
ifneq ($(HOST),1)
PORT_DEFS += -DCMP_RDCYCLE_TICKS -DCMP_HOLDOUT_ROI -I$(UBENCH)
# pinned stdio shim (ubench/port_io.h, 2026-09-16): every MITH/benchmark
# source gets it via -include so no libc stdio / write() runs inside the ROI;
# th_al.c flushes it right after ROI_END.  Never applied to port_io.c itself.
INCLUDE_SHIM := -include $(UBENCH)/port_io.h
SHIM_CFLAGS  := -fno-builtin -fno-tree-loop-distribute-patterns
endif

# -fmacro-prefix-map: the goldens' binaries were built from tmp/cmp_port with
# CMP := ../coremark-pro, so their __FILE__ strings (MITH embeds 5 of them)
# read "../coremark-pro/...".  Rebuilding from the vendored absolute path
# would lengthen those strings, shift .rodata (+248B), and change every data
# address — a different-layout, different-cycle-count binary.  Mapping the
# prefix back reproduces the installed images byte-for-byte.
MITH_SRCS := $(wildcard $(CMP)/mith/src/*.c)
AL_SRCS   := $(CMP)/mith/al/src/th_al.c $(CMP)/mith/al/src/al_single.c \
	$(CMP)/mith/al/src/al_smp.c $(CMP)/mith/al/src/al_file.c
HARNESS   := $(MITH_SRCS) $(AL_SRCS)

# --- per-workload kernel sources + macros (app note CMP01 table 1) ----------
B := $(CMP)/benchmarks

SRCS_core   := $(wildcard $(B)/core/core_*.c)
DEFS_core   :=

SRCS_cjpeg-rose7-preset := $(wildcard $(B)/consumer_v2/cjpeg/*.c) \
	$(B)/consumer_v2/cjpeg/data/Rose256_bmp.c
DEFS_cjpeg-rose7-preset := -DSELECT_PRESET_ID=1 -DUSE_PRESET \
	-I$(B)/consumer_v2/cjpeg -I$(B)/consumer_v2/cjpeg/data

SRCS_linear_alg-mid-100x100-sp := $(B)/fp/linpack/linpack.c \
	$(B)/fp/linpack/ref/inputs_f32.c
DEFS_linear_alg-mid-100x100-sp := -DUSE_FP32=1 -I$(B)/fp/linpack

SRCS_loops-all-mid-10k-sp := $(B)/fp/loops/loops.c \
	$(wildcard $(B)/fp/loops/ref-sp/*.c)
DEFS_loops-all-mid-10k-sp := -DUSE_FP32=1 -I$(B)/fp/loops

SRCS_nnet_test := $(B)/fp/nnet/nnet.c $(wildcard $(B)/fp/nnet/ref/*.c)
DEFS_nnet_test := -DUSE_FP64=1 -I$(B)/fp/nnet

SRCS_parser-125k := $(wildcard $(B)/darkmark/parser/*.c)
DEFS_parser-125k := -I$(B)/darkmark/parser

SRCS_radix2-big-64k := $(B)/fp/fft_radix2/fft_radix2.c \
	$(wildcard $(B)/fp/fft_radix2/ref/*.c)
DEFS_radix2-big-64k := -DUSE_FP64=1 -I$(B)/fp/fft_radix2

SRCS_sha-test := $(wildcard $(B)/darkmark/sha/*.c)
DEFS_sha-test := -I$(B)/darkmark/sha

ZLIB := $(B)/darkmark/zip/zlib-1.2.8
SRCS_zip-test := $(B)/darkmark/zip/zip_darkmark.c \
	$(filter-out $(ZLIB)/gzread.c $(ZLIB)/gzwrite.c,$(wildcard $(ZLIB)/*.c))
DEFS_zip-test := -DMITH_MEMORY_ONLY_VERSION -DZLIB_COMPAT_ALL -DZLIB_ANSI \
	-I$(B)/darkmark/zip -I$(ZLIB)

WORKLOADS := core cjpeg-rose7-preset linear_alg-mid-100x100-sp \
	loops-all-mid-10k-sp nnet_test parser-125k radix2-big-64k \
	sha-test zip-test

# --- downscaled variants (variants/<name>.c, our own workload files: the
# original auto-generated workload .c with only shortname + default-dataset
# edits; kernels/macros identical to the base workload unless noted).  Sizes
# picked so a single verification iteration fits the ~2-3 kHz effective sim
# speed of the TMA-instrumented target (envelope: <~1.5ms host CPU).
# All verify (fails=0) on the host build:
#   core-sml              -I2    official preset 2 (100 iters, small structs)
#   loops-all-sml-100-sp  -i3    preset 3 = the 100 dataset
#   nnet-sml              -i1    preset 1 = 1letter dataset
#   parser-12k            -n=12k generated-XML size override
#   radix2-sml            -i5    preset 5 = data5_small
#   linear_alg-sml-40x40-sp -n40 40x40 matrix (verify is self-consistent)
#   sha-sml               -i2    preset 2 (small; only sub-ms verified preset)
#   zip-sml               -i3    preset 3 (509-byte dataset)
#   cjpeg-rose64          custom 64x42 image under the Rose256 symbols
#                         (variants/cjpeg_data shadow + variant bmark_lite.c
#                         with recomputed expected CRC)
VARIANTS := core-sml loops-all-sml-100-sp nnet-sml parser-12k \
	radix2-sml linear_alg-sml-40x40-sp sha-sml zip-sml cjpeg-rose64
BASE_core-sml            := core
BASE_loops-all-sml-100-sp := loops-all-mid-10k-sp
BASE_nnet-sml            := nnet_test
BASE_parser-12k          := parser-125k
BASE_radix2-sml          := radix2-big-64k
BASE_linear_alg-sml-40x40-sp := linear_alg-mid-100x100-sp
BASE_sha-sml             := sha-test
BASE_zip-sml             := zip-test
BASE_cjpeg-rose64        := cjpeg-rose64

# cjpeg-rose64: swap in the downscaled image (same symbols, shadow header
# first on the include path) and the CRC-patched bmark_lite variant.
SRCS_cjpeg-rose64 := \
	$(filter-out $(B)/consumer_v2/cjpeg/bmark_lite.c,$(wildcard $(B)/consumer_v2/cjpeg/*.c)) \
	variants/cjpeg_bmark_lite.c variants/cjpeg_data/Rose256_bmp.c
DEFS_cjpeg-rose64 := -DSELECT_PRESET_ID=1 -DUSE_PRESET \
	-Ivariants/cjpeg_data -I$(B)/consumer_v2/cjpeg -I$(B)/consumer_v2/cjpeg/data


CFLAGS := -std=gnu99 -O2 -fno-common -fno-builtin-printf \
	$(ARCH_FLAGS) \
	-fmacro-prefix-map=$(CMP)=../coremark-pro \
	-ffunction-sections -fdata-sections \
	$(PORT_DEFS) $(INC)
GEM5_CFLAGS  := $(CFLAGS) -DTARGET_GEM5=1 -DPLATFORM_GEM5=1
VER_CFLAGS   := $(CFLAGS) -DTARGET_VERILATOR=1
# Pinned layout: heap/stack come from the linker scripts (94 MiB heap, 1 MiB
# stack on both sides) -- the old --defsym heap/stack overrides are gone.
GEM5_LDFLAGS := -static -nostartfiles -specs=nano.specs -specs=nosys.specs \
	-T $(UBENCH)/link_gem5.ld -u _printf_float -Wl,--gc-sections -lm
GEM5_SUPPORT := $(UBENCH)/crt0.S $(UBENCH)/syscalls_nosemi.c $(UBENCH)/m5op.S
ifeq ($(HOST),1)
LDFLAGS := -lm
else
LDFLAGS := -static -specs=$(UBENCH)/htif_nano.specs -T $(UBENCH)/htif.ld -L$(UBENCH) \
	-u _printf_float -Wl,--gc-sections -lm
endif

# ---- pinned-layout rules (RISC-V) ------------------------------------------
# mangle: source path -> object-name fragment
mangle = $(subst /,_,$(subst .c,,$(subst $(CMP)/,,$(1))))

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

# $(1)=image name  $(2)=source  $(3)=target (gem5|verilator)  $(4)=cflags var  $(5)=defs
define OBJ_RULE
$(OBJ)/$(1).$(call mangle,$(2)).$(3).bench.o: $(2) $(UBENCH)/port_io.h | $(OBJ)
	$$(CC) $$($(4)) $(5) $$(INCLUDE_SHIM) -c $(2) -o $$@
endef

# $(1)=image name  $(2)=source list  $(3)=defs
define IMAGE_RULE
$(foreach s,$(2),$(eval $(call OBJ_RULE,$(1),$(s),gem5,GEM5_CFLAGS,$(3))))
$(foreach s,$(2),$(eval $(call OBJ_RULE,$(1),$(s),verilator,VER_CFLAGS,$(3))))
$(BUILD)/$(1).gem5.elf: $(foreach s,$(2),$(OBJ)/$(1).$(call mangle,$(s)).gem5.bench.o) $(OBJ)/port_io.gem5.bench.o $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $(UBENCH)/link_gem5.ld | $(BUILD)
	$$(CC) $$(GEM5_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/gem5.roi.o $(GEM5_SUPPORT) $$(GEM5_LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).gem5.dump
$(BUILD)/$(1).verilator.riscv: $(foreach s,$(2),$(OBJ)/$(1).$(call mangle,$(s)).verilator.bench.o) $(OBJ)/port_io.verilator.bench.o $(OBJ)/verilator.roi.o $(UBENCH)/htif.ld | $(BUILD)
	$$(CC) $$(VER_CFLAGS) $$(filter %.bench.o,$$^) $(OBJ)/verilator.roi.o $$(LDFLAGS) -o $$@
	$$(OBJDUMP) -D $$@ > $(BUILD)/$(1).verilator.dump
endef

ifeq ($(HOST),1)
IMAGES := $(addprefix $(BUILD)/,$(addsuffix $(EXT),$(WORKLOADS) $(VARIANTS)))
$(BUILD)/%.exe: | $(BUILD)
	$(CC) $(CFLAGS) $(DEFS_$(BASE_$*)) $(DEFS_$*) $(if $(SRCS_$*),$(SRCS_$*),variants/$*.c $(SRCS_$(BASE_$*))) $(HARNESS) $(LDFLAGS) -o $@
else
$(foreach w,$(WORKLOADS),$(eval $(call IMAGE_RULE,$(w),$(CMP)/workloads/$(w)/$(w).c $(SRCS_$(w)) $(HARNESS),$(DEFS_$(w)))))
$(foreach v,$(filter-out cjpeg-rose64,$(VARIANTS)),$(eval $(call IMAGE_RULE,$(v),variants/$(v).c $(SRCS_$(BASE_$(v))) $(HARNESS),$(DEFS_$(BASE_$(v))))))
$(eval $(call IMAGE_RULE,cjpeg-rose64,variants/cjpeg-rose64.c $(SRCS_cjpeg-rose64) $(HARNESS),$(DEFS_cjpeg-rose64)))
IMAGES := $(foreach v,$(VARIANTS),$(BUILD)/$(v).verilator.riscv $(BUILD)/$(v).gem5.elf)
endif

.PHONY: all variants variants-gem5 check clean
all: $(IMAGES)
variants: $(foreach v,$(VARIANTS),$(BUILD)/$(v).verilator.riscv)
variants-gem5: $(foreach v,$(VARIANTS),$(BUILD)/$(v).gem5.elf)
check: all
	cd $(UBENCH) && PINNED_BUILD_DIR=$(CURDIR)/$(BUILD) $(PYTHON) check_pinned_layout.py $(VARIANTS)
clean:
	rm -rf $(BUILD) build-host
