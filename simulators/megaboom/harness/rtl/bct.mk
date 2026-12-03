# boomcpp trace build for the Chipyard Verilator flow.  Include from
# sims/verilator/Makefile (after the debug rules):   include $(BOOMCPP)/harness/rtl/bct.mk
# Build:  make trace CONFIG=... BOOMCPP=/path/to/boomcpp
# Run:    $(sim_trace) +permissive +bct_dir=... +bct_specs=... +permissive-off <binary>
BOOMCPP ?= $(abspath $(sim_dir)/../../../../boomcpp)
sim_trace = $(sim_dir)/$(sim_prefix)-$(MODEL_PACKAGE)-$(CONFIG)-trace
model_dir_trace = $(build_dir)/$(long_name).trace
model_mk_trace = $(model_dir_trace)/V$(TB).mk
BCT_SRCS = $(BOOMCPP)/harness/rtl/bct_hook.sv $(BOOMCPP)/harness/rtl/bct_sampler.cc $(BOOMCPP)/kernel/trace.cc $(BOOMCPP)/harness/rtl/bct_main.cc
# --public-flat-rw: every signal stays addressable in the symbol table (and is
# not optimized away), which is what the sampler resolves ports against.
# --x-initial 0 / --x-assign 0: deterministic power-on state (the stock sim
# randomizes uninitialized registers; a model cannot reproduce that).  Verilator
# takes the last occurrence of an option, so these override VERILATOR_OPT_FLAGS.
# Chipyard also passes +define+RANDOMIZE_REG_INIT/+RANDOMIZE_MEM_INIT/
# +RANDOMIZE_GARBAGE_ASSIGN, which make firtool's initial blocks load every
# register from `RANDOM ($random, seeded).  Defining RANDOM as a constant zero
# keeps those blocks but makes the power-on state all zeros.
# --public + -fno-inline: every module stays its own Verilated class with its
# real port variables (public_flat_rw on an inlined design gave port samples
# that lagged the logic by a cycle, 2026-10-06).
# (tap metacomments are injected into gen-collateral by inject_taps.py instead)
BCT_PUBLIC ?=
BCT_VERILATOR_OPTS = $(BCT_PUBLIC) --x-initial 0 --x-assign 0 "+define+RANDOM=32'h0" -CFLAGS "-I$(BOOMCPP) -O2" -LDFLAGS "-lzstd"

.PHONY: trace clean-sim-trace
trace: $(sim_trace)

# Only the SV hook and this file force re-verilation; the C++ sources are
# compiled by the generated VTestDriver.mk, so editing them just relinks.
$(model_mk_trace): $(sim_common_files) $(EXTRA_SIM_REQS) $(BOOMCPP)/harness/rtl/bct_hook.sv $(BOOMCPP)/harness/rtl/bct.mk
	$(call require_cmd,verilator)
	rm -rf $(model_dir_trace)
	mkdir -p $(model_dir_trace)
	python3 $(BOOMCPP)/harness/rtl/inject_taps.py $(GEN_COLLATERAL_DIR) $(BOOMCPP)/modules.yaml
	$(VERILATOR_DEBUG) $(VERILATOR_OPTS) $(BCT_VERILATOR_OPTS) $(EXTRA_SIM_SOURCES) $(BCT_SRCS) -o $(sim_trace) -Mdir $(model_dir_trace)
	touch $@

$(sim_trace): $(model_mk_trace) $(dramsim_lib) $(BCT_SRCS)
	$(require_riscv)
	$(MAKE) VM_PARALLEL_BUILDS=1 -C $(model_dir_trace) -f V$(TB).mk

clean-sim-trace:
	rm -rf $(model_dir_trace) $(sim_trace)
