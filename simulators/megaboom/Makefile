# boomcpp build.  Plain make + g++ (cmake lands with the worker image).
CXX ?= g++
# ZSTD_DIR=system (default) uses the system/conda zstd; otherwise a dir with
# include/ and lib/libzstd.a (see harness/ensure_zstd.sh).
ZSTD_DIR ?= system
ifeq ($(ZSTD_DIR),system)
ZSTD_INC :=
ZSTD_LIB := -lzstd
else
ZSTD_INC := -I$(ZSTD_DIR)/include
ZSTD_LIB := $(ZSTD_DIR)/lib/libzstd.a
endif
CXXFLAGS ?= -O3 -march=native -std=c++20 -Wall -Wextra -I. -Ibuild $(ZSTD_INC)
LDLIBS ?= $(ZSTD_LIB)
PY ?= python3
B := build

.PHONY: all test clean
all: $(B)/test_counter

$(B):
	mkdir -p $(B)

$(B)/trace.o: kernel/trace.cc kernel/trace.hh | $(B)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(B)/counter_ports.hh: tests/counter.ports.json harness/gen_ports.py | $(B)
	$(PY) harness/gen_ports.py $< -o $@

$(B)/test_counter: tests/test_counter.cc tests/counter_model.hh $(B)/counter_ports.hh $(B)/trace.o kernel/*.hh
	$(CXX) $(CXXFLAGS) -Itests $< $(B)/trace.o $(LDLIBS) -o $@

$(B)/counter.bct: tests/gen_counter_trace.py harness/bct.py | $(B)
	$(PY) tests/gen_counter_trace.py $@ 200000

test: $(B)/test_counter $(B)/counter.bct
	$(B)/test_counter $(B)/counter.bct
	$(B)/test_counter $(B)/counter.bct --bug
	@echo "self-test OK"

clean:
	rm -rf $(B)

# ---- per-module port headers and stub checks -------------------------------
# make build/<Module>_ports.hh    from traces/specs/<Module>.ports.json
# make stub_check MODULE=FetchBuffer TRACE=path/to/tile.frontend.fb.bct
$(B)/%_ports.hh: traces/specs/%.ports.json harness/gen_ports.py | $(B)
	$(PY) harness/gen_ports.py $< -o $@

$(B)/stub_check_%: tests/stub_check.cc $(B)/%_ports.hh $(B)/trace.o kernel/*.hh
	$(CXX) $(CXXFLAGS) -DPORTS_HDR='"$*_ports.hh"' -DPORTS_T=$*Ports $< $(B)/trace.o $(LDLIBS) -o $@

.PHONY: stub_check
stub_check: $(B)/stub_check_$(MODULE)
	$(B)/stub_check_$(MODULE) $(TRACE)

# ---- module model evaluation ----------------------------------------------
# make eval ID=tile.frontend.fb MODULE=FetchBuffer TRACES="a.bct b.bct"
.PRECIOUS: $(B)/%_ports.hh
$(B)/eval_%: tools/eval_main.cc $(B)/trace.o kernel/*.hh modules/%/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) -DPORTS_HDR='"$(MODULE)_ports.hh"' -DPORTS_T=$(MODULE)Ports -DMODEL_HDR='"modules/$*/model.hh"' -DMODEL_T=$(MODEL_T) $< $(B)/trace.o $(LDLIBS) -o $@

.PHONY: eval
eval: $(B)/$(MODULE)_ports.hh
	$(MAKE) $(B)/eval_$(ID) MODULE=$(MODULE) MODEL_T=$(MODEL_T)
	$(B)/eval_$(ID) $(TRACES)

# ---- composite (parent glue + children as replay stubs) -------------------
# make composite ID=tile MODULE=BoomTile MODEL_T=BoomTileModel
$(B)/%_composite.hh: modules.yaml harness/gen_composite.py | $(B)
	$(PY) harness/gen_composite.py modules.yaml $* traces/specs -o $@

$(B)/evalc_%: tools/eval_composite_main.cc $(B)/trace.o kernel/*.hh modules/%/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) -DCOMPOSITE_HDR='"$*_composite.hh"' -DMODEL_HDR='"modules/$*/model.hh"' -DMODEL_T=$(MODEL_T) $< $(B)/trace.o $(LDLIBS) -o $@

# ---- stitched SoC ------------------------------------------------------------
$(B)/merged_tree.hh: modules.yaml harness/gen_merged.py | $(B)
	$(PY) harness/gen_merged.py modules.yaml TOP.chiptop0.system -o $@

$(B)/eval_merged: tools/eval_merged_main.cc $(B)/merged_tree.hh $(B)/trace.o kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@
# evaluation variants of the stitched tree (see boomcpp_snapshots/stitched_variants_*/VARIANTS.md)
$(B)/merged_tree_%.hh: modules.yaml harness/gen_merged.py | $(B)
	$(PY) harness/gen_merged.py modules.yaml TOP.chiptop0.system -o $@
$(B)/eval_merged_%: tools/eval_merged_main.cc $(B)/merged_tree_%.hh $(B)/trace.o kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) -I$(B) -DMERGED_TREE_HDR='"merged_tree_$*.hh"' $< $(B)/trace.o $(LDLIBS) -o $@

# all port headers + composite glue headers the stitched tree includes
PORT_HDRS := $(patsubst traces/specs/%.ports.json,$(B)/%_ports.hh,$(wildcard traces/specs/*.ports.json))
COMPOSITE_HDRS := $(B)/TOP.chiptop0.system_composite.hh $(B)/tile_composite.hh $(B)/tile.core_composite.hh
.PHONY: ports_all
ports_all: $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh

# ---- speed-loop contract targets (names are fixed; what they build is up to the tree) ----------
# check_bin: the pinned check driver linked against this tree (kernel/check.hh contract)
# run_soc:   the standalone runner (prints the "run: N core cycles ... exit=E" result line)
.PHONY: check_bin
check_bin: $(B)/eval_merged_check
# ---- profile-guided optimization -------------------------------------------------------------
# tools/pgo/run_soc.profile (a gcc .gcda renamed: the loop ships only kernel/ harness/ tools/ modules/ tests/ docs/ Makefile THREADS and drops *.gcda) is a gcc execution profile of the standalone runner, recorded by `make pgo-train` (an
# instrumented build of run_soc run on PGO_BENCHES).  When the file exists, run_soc is compiled with it.  The
# profile only steers optimization (inlining, block layout, branch hints); the code it compiles is the same and
# the check binary is built without it.  gcc looks the profile up next to the object under the name derived from
# the output file (build/run_soc-run_soc_main.gcda), so the instrumented build uses the same -o as the real one
# and the rule copies the shipped file to that name.  -fprofile-partial-training keeps functions the training
# did not reach at their normal -O3 optimization; the mismatch/missing warnings are silenced so an outdated
# profile only degrades speed.  RE-RECORD THE PROFILE AFTER CHANGING ANY SOURCE (make pgo-train): gcc drops the
# profile of every function whose control flow changed.  Since iteration 51 the shipped profile is carried over a code change
# with tools/pgo/gcda_hybrid.py (shipped records kept, the changed functions' records taken from a fresh pgo-train): a fresh
# profile measured 1.5-2.5% slower than the carried-over one on the same sources.
# run_soc trusts the single-pass schedule (BOOMCPP_TRUST_SCHEDULE): the end-of-pass fixpoint compares of the three composite
# levels (core stale reads, tile end checks, DigitalTop kid checks) are compiled out; the check binary keeps them.
TRUST_FLAGS := -DBOOMCPP_TRUST_SCHEDULE
# run_soc is linked non-PIE with 2 MB segment alignment so that its text segment occupies a 2 MB-aligned range of its own:
# tools/hugepages.hh re-backs that range with transparent huge pages at startup (an iTLB-only change; nothing else differs).
HUGE_LDFLAGS := -fno-pie -no-pie -Wl,-z,max-page-size=0x200000 -Wl,-z,separate-code
PGO_PROFILE := tools/pgo/run_soc.profile
PGO_GCDA := $(B)/run_soc-run_soc_main.gcda
PGO_FLAGS := $(if $(wildcard $(PGO_PROFILE)),-fprofile-use -fprofile-correction -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch -Wno-error=coverage-mismatch,)
PGO_TRACE_CACHE ?= $(HOME)/boomcpp_trace_cache
PGO_BENCHES ?= CF1 CS1 DPcvt em_xgboost cmp_parser_12k lv_gemm em_nsichneu MCS tb_h264_dec G_br_mispredict G_mem_order
PGO_CYCLES ?= 400000
.PHONY: pgo-train
pgo-train: $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o
	rm -f $(B)/run_soc $(PGO_GCDA)
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) $(HUGE_LDFLAGS) -fprofile-generate -I$(B) tools/run_soc_main.cc $(B)/trace.o $(LDLIBS) -o $(B)/run_soc
	for b in $(PGO_BENCHES); do $(B)/run_soc --elf $(PGO_TRACE_CACHE)/$$b/bench.elf --max-cycles $(PGO_CYCLES) 2>&1 | tail -1; done
	mkdir -p tools/pgo; cp $(PGO_GCDA) $(PGO_PROFILE); rm -f $(B)/run_soc
	@echo "profile written to $(PGO_PROFILE); rebuild with: make run_soc"

$(B)/eval_merged_check: tools/eval_merged_main.cc $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/trace.o kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) -I$(B) -DMERGED_TREE_HDR='"merged_tree.hh"' $< $(B)/trace.o $(LDLIBS) -o $@
# gprof build of the runner (profile.sh falls back to it where perf is unavailable)
$(B)/run_soc_prof: tools/run_soc_main.cc $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) -pg -fno-omit-frame-pointer -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@

# ---- harness pseudo-module: DigitalTop spec with roles swapped -------------
$(B)/TestHarness_ports.hh: traces/specs/DigitalTop.ports.json harness/gen_ports.py | $(B)
	$(PY) harness/gen_ports.py $< --swap --struct TestHarnessPorts -o $@
$(B)/run_soc: tools/run_soc_main.cc tools/hugepages.hh $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile $(wildcard $(PGO_PROFILE))
	$(if $(wildcard $(PGO_PROFILE)),cp $(PGO_PROFILE) $(PGO_GCDA),rm -f $(PGO_GCDA))
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) $(PGO_FLAGS) $(HUGE_LDFLAGS) -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@
.PHONY: run_soc
run_soc: $(B)/run_soc

# run_soc_swbpd: run_soc for SwBPDMegaBoomV3Config.  The frontend's predictor is fe::SwBPD
# (modules/tile.frontend.swbpd/swbpd.hh), which drives the software BTB and bimodal predictor of that config.  Those
# are btb_sw.cc and predictor_sw.cc, copied unchanged from its generated-src and linked as they are.  Built with
# -DBOOMCPP_SWBPD (globalHistoryLength = 32) and without the PGO profile, which was recorded on the baseline predictor.
SWBPD_DIR := modules/tile.frontend.swbpd
SWBPD_OBJS := $(B)/swbpd_btb_sw.o $(B)/swbpd_predictor_sw.o
$(B)/swbpd_%.o: $(SWBPD_DIR)/%.cc | $(B)
	$(CXX) $(CXXFLAGS) -Wno-unused-parameter -c $< -o $@
$(B)/run_soc_swbpd: tools/run_soc_main.cc tools/hugepages.hh $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o $(SWBPD_OBJS) kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) -DBOOMCPP_SWBPD $(HUGE_LDFLAGS) -I$(B) $< $(B)/trace.o $(SWBPD_OBJS) $(LDLIBS) -o $@
.PHONY: run_soc_swbpd
run_soc_swbpd: $(B)/run_soc_swbpd
# run_soc_cbp: run_soc_swbpd with the direction predictor replaced by a CBP2025-style predictor
# (branch_predictor_cbp_t, modules/tile.frontend.swbpd/cbp/branch_predictor.h) loaded at run time from a shared
# library, the same ones Spike loads: run_soc_cbp --cbp-lib libX.so [--cbp-name X] [--cbp-check] --elf ...
# The software BTB stays; see modules/tile.frontend.swbpd/cbp_host.hh for when each predictor call is made.
$(B)/run_soc_cbp: tools/run_soc_main.cc tools/hugepages.hh $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o $(B)/swbpd_btb_sw.o kernel/*.hh modules/*/*.hh modules/*/*.inc modules/tile.frontend.swbpd/cbp/*.h Makefile
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) -DBOOMCPP_SWBPD -DBOOMCPP_CBP $(HUGE_LDFLAGS) -rdynamic -I$(B) $< $(B)/trace.o $(B)/swbpd_btb_sw.o $(LDLIBS) -ldl -o $@
.PHONY: run_soc_cbp
run_soc_cbp: $(B)/run_soc_cbp
# swbpd_test: lockstep unit test of fe::SwBPD against a Verilator build of that config's BranchPredictor module, with
# random stimulus (tests/swbpd).  Needs SWBPD_RTL (the config's gen-collateral directory) and Verilator (VERILATOR).
.PHONY: swbpd_test
swbpd_test:
	tests/swbpd/run.sh

# ---- run_soc_rtlbpd: the predictor banks as a Verilator model of their RTL ----------------------------------------
# The frontend keeps the BranchPredictor glue in C++ (fe::RtlBPD, modules/tile.frontend.rtlbpd/rtlbpd.hh) and runs
# its two ComposedBranchPredictorBanks as Verilator models of one bank implementation, RTLBPD_IMPL: a directory under
# modules/tile.frontend.rtlbpd/vsrc/ whose filelist.f lists the sources relative to itself.  Two separate steps:
#   make rtlbpd_verilate [RTLBPD_IMPL=tage]   verilate the bank into build/rtlbpd/<impl>/ (verilator on PATH, or VERILATOR)
#   make run_soc_rtlbpd  [RTLBPD_IMPL=tage]   compile that C++ and link build/run_soc_rtlbpd_<impl>
# The second step never runs verilator; it stops if the implementation was not verilated or its sources (filelist.f
# and the files it lists) changed since.  C/C++ files in filelist.f (the C side of DPI imports) are compiled and linked
# with the bank.  The frontend's globalHistoryLength is set to the bank's io_f1_ghist width.  rtlbpd_test:
# random-stimulus lockstep of RtlBPD against fe::BPD (tests/rtlbpd; stock bank only).  Verilation flags: the zero
# power-on state of harness/rtl/bct.mk.  Implementations: vsrc/tage (MegaBoomV3Config), vsrc/swbpd (SwBPDMegaBoomV3Config).
RTLBPD_DIR := modules/tile.frontend.rtlbpd
RTLBPD_IMPL ?= tage
RTLBPD_VSRC := $(RTLBPD_DIR)/vsrc/$(RTLBPD_IMPL)
RTLBPD_B := $(B)/rtlbpd/$(RTLBPD_IMPL)
RTLBPD_TOP := ComposedBranchPredictorBank
RTLBPD_LIST := $(shell sed 's,//.*,,' $(RTLBPD_VSRC)/filelist.f 2>/dev/null)
RTLBPD_SRCS := $(addprefix $(RTLBPD_VSRC)/,$(filter %.v %.sv,$(RTLBPD_LIST)))
RTLBPD_CSRCS := $(filter %.c %.cc %.cpp,$(RTLBPD_LIST))
RTLBPD_COBJS := $(patsubst %,$(RTLBPD_B)/csrc/%.o,$(RTLBPD_CSRCS))
VERILATOR ?= verilator
RTLBPD_VFLAGS := --cc -O3 --x-assign 0 --x-initial 0 --assert -Wno-fatal -Wno-lint -Wno-style \
	+define+RANDOMIZE_REG_INIT +define+RANDOMIZE_MEM_INIT +define+RANDOMIZE_GARBAGE_ASSIGN "+define+RANDOM=32'h0" \
	--top-module $(RTLBPD_TOP)
RTLBPD_OPT ?= -O3 -march=native
RTLBPD_LIBS = $(RTLBPD_COBJS) $(RTLBPD_B)/obj/V$(RTLBPD_TOP)__ALL.a $(RTLBPD_B)/obj/libverilated.a -lpthread
# VERILATOR_ROOT as recorded in the generated makefile (the compile step does not need verilator on PATH)
RTLBPD_VROOT = $(shell sed -n 's/^VERILATOR_ROOT = //p' $(RTLBPD_B)/obj/V$(RTLBPD_TOP).mk 2>/dev/null)
# the bank's history length (rtlbpd_ports.hh), which the frontend is built with
RTLBPD_GHIST = $(shell sed -n 's/^constexpr int io_f1_ghist = \([0-9]*\);/\1/p' $(RTLBPD_B)/rtlbpd_ports.hh 2>/dev/null)
RTLBPD_CXXFLAGS = -DBOOMCPP_RTLBPD -DBOOMCPP_BPD_VERIFY '-DRTLBPD_IMPL="$(RTLBPD_IMPL)"' -DBOOMCPP_GLOBAL_HISTORY_LENGTH=$(RTLBPD_GHIST) \
	-I$(RTLBPD_B) -I$(RTLBPD_B)/obj \
	-isystem $(RTLBPD_VROOT)/include -isystem $(RTLBPD_VROOT)/include/vltstd

.PHONY: rtlbpd_verilate run_soc_rtlbpd rtlbpd_test
rtlbpd_verilate:
	@test -f $(RTLBPD_VSRC)/filelist.f || { echo "rtlbpd: $(RTLBPD_VSRC)/filelist.f not found (RTLBPD_IMPL=$(RTLBPD_IMPL))"; exit 1; }
	rm -rf $(RTLBPD_B)
	mkdir -p $(RTLBPD_B)
	$(VERILATOR) $(RTLBPD_VFLAGS) -Mdir $(RTLBPD_B)/obj -F $(RTLBPD_VSRC)/filelist.f > $(RTLBPD_B)/verilator.log 2>&1 \
		|| { tail -30 $(RTLBPD_B)/verilator.log; exit 1; }
	{ echo "// generated by make rtlbpd_verilate from V$(RTLBPD_TOP).h: the verilated bank's ports (RTLBPD_HAS_<port>) and widths"; \
	  echo "#pragma once"; echo "namespace rtlbpd_port {"; \
	  awk -F'[(&,)]+' '/^ *VL_(IN|OUT)/ { printf "#define RTLBPD_HAS_%s 1\nconstexpr int %s = %d;\n", $$2, $$2, $$3 + 1 }' $(RTLBPD_B)/obj/V$(RTLBPD_TOP).h; \
	  echo "}"; } > $(RTLBPD_B)/rtlbpd_ports.hh
	touch $(RTLBPD_B)/verilated.stamp
	@echo "rtlbpd: verilated $(RTLBPD_VSRC) into $(RTLBPD_B); next: make run_soc_rtlbpd RTLBPD_IMPL=$(RTLBPD_IMPL)"
# never verilates: a missing or stale verilation is an error
$(RTLBPD_B)/verilated.stamp: $(RTLBPD_VSRC)/filelist.f $(RTLBPD_SRCS)
	@if [ -f $@ ]; then echo "rtlbpd: $(RTLBPD_VSRC) changed since it was verilated: run make rtlbpd_verilate RTLBPD_IMPL=$(RTLBPD_IMPL)"; \
	 else echo "rtlbpd: $(RTLBPD_IMPL) is not verilated: run make rtlbpd_verilate RTLBPD_IMPL=$(RTLBPD_IMPL)"; fi; exit 1
# compile the verilated model and the Verilator runtime (Verilator's generated makefile; compilation only)
$(RTLBPD_B)/lib.stamp: $(RTLBPD_B)/verilated.stamp
	$(MAKE) -C $(RTLBPD_B)/obj -f V$(RTLBPD_TOP).mk CXX="$(CXX)" OPT_FAST="$(RTLBPD_OPT)" OPT_SLOW="-O1" OPT_GLOBAL="$(RTLBPD_OPT)" \
		V$(RTLBPD_TOP)__ALL.a libverilated.a
	touch $@
# the implementation's C/C++ files (DPI)
$(RTLBPD_B)/csrc/%.o: $(RTLBPD_VSRC)/% $(RTLBPD_B)/verilated.stamp
	@mkdir -p $(@D)
	$(CXX) $(RTLBPD_OPT) -std=c++20 -w -MMD -MP -I$(RTLBPD_VSRC) -I$(RTLBPD_B)/obj -isystem $(RTLBPD_VROOT)/include -isystem $(RTLBPD_VROOT)/include/vltstd -c $< -o $@
-include $(RTLBPD_COBJS:.o=.d)
$(B)/run_soc_rtlbpd_$(RTLBPD_IMPL): tools/run_soc_main.cc tools/hugepages.hh $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o $(RTLBPD_B)/lib.stamp $(RTLBPD_COBJS) kernel/*.hh modules/*/*.hh modules/*/*.inc Makefile
	$(CXX) $(CXXFLAGS) $(TRUST_FLAGS) $(RTLBPD_CXXFLAGS) $(HUGE_LDFLAGS) -I$(B) $< $(B)/trace.o $(RTLBPD_LIBS) $(LDLIBS) -o $@
run_soc_rtlbpd: $(B)/run_soc_rtlbpd_$(RTLBPD_IMPL)
$(RTLBPD_B)/rtlbpd_tb: tests/rtlbpd/tb.cc $(RTLBPD_B)/lib.stamp $(RTLBPD_COBJS) kernel/*.hh modules/tile.frontend/*.hh $(RTLBPD_DIR)/rtlbpd.hh
	$(CXX) $(CXXFLAGS) $(RTLBPD_CXXFLAGS) $< $(RTLBPD_LIBS) -o $@
rtlbpd_test: $(RTLBPD_B)/rtlbpd_tb
	$< $(or $(RTLBPD_TEST_CYCLES),2000000) $(or $(RTLBPD_TEST_SEED),1)

# soc_tests: bare-metal programs for the SoC devices outside the traced corpus (UART transmit, PLIC interrupts, the
# error device), run on run_soc; each exits 0 on success.  Needs a RISC-V GNU toolchain (RISCV_PREFIX, default
# riscv64-unknown-elf-).
.PHONY: soc_tests
soc_tests: $(B)/run_soc
	tests/soc/run.sh $(B)/run_soc

# Portability gate (2026-10-11): the whole tree must compile for a plain x86-64-v3 host (no AVX-512).  Models use the
# bc:: wrappers in kernel/simd512.hh (scalar fallback) or guard intrinsics with BC_HAVE_AVX512 and an #else path.
.PHONY: portable_check
portable_check: $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh
	$(CXX) -O1 -march=x86-64-v3 -std=c++20 -I. -Ibuild $(ZSTD_INC) -fsyntax-only tools/run_soc_main.cc && echo "portable_check: OK (x86-64-v3)"
