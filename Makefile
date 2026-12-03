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
CXXFLAGS ?= -O2 -std=c++20 -Wall -Wextra -I. -Ibuild $(ZSTD_INC)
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

$(B)/eval_merged: tools/eval_merged_main.cc $(B)/merged_tree.hh $(B)/trace.o kernel/*.hh modules/*/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@
# evaluation variants of the stitched tree (see boomcpp_snapshots/stitched_variants_*/VARIANTS.md)
$(B)/merged_tree_%.hh: modules.yaml harness/gen_merged.py | $(B)
	$(PY) harness/gen_merged.py modules.yaml TOP.chiptop0.system --variant $* -o $@
$(B)/eval_merged_%: tools/eval_merged_main.cc $(B)/merged_tree_%.hh $(B)/trace.o kernel/*.hh modules/*/model.hh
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
$(B)/eval_merged_check: tools/eval_merged_main.cc $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/trace.o kernel/*.hh modules/*/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) -DMERGED_TREE_HDR='"merged_tree.hh"' $< $(B)/trace.o $(LDLIBS) -o $@
# cosim_merged: the same check against a LIVE Verilator run streamed through a FIFO, no trace files (harness/cosim.py)
$(B)/cosim_merged: tools/cosim_main.cc kernel/stream.hh $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/trace.o kernel/*.hh modules/*/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) -DMERGED_TREE_HDR='"merged_tree.hh"' $< $(B)/trace.o $(LDLIBS) -o $@
# gprof build of the runner (profile.sh falls back to it where perf is unavailable)
$(B)/run_soc_prof: tools/run_soc_main.cc $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o kernel/*.hh modules/*/model.hh
	$(CXX) $(CXXFLAGS) -pg -fno-omit-frame-pointer -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@

# ---- harness pseudo-module: DigitalTop spec with roles swapped -------------
$(B)/TestHarness_ports.hh: traces/specs/DigitalTop.ports.json harness/gen_ports.py | $(B)
	$(PY) harness/gen_ports.py $< --swap --struct TestHarnessPorts -o $@
$(B)/run_soc: tools/run_soc_main.cc $(B)/merged_tree.hh $(PORT_HDRS) $(COMPOSITE_HDRS) $(B)/TestHarness_ports.hh $(B)/trace.o kernel/*.hh modules/*/model.hh
	$(CXX) $(CXXFLAGS) -I$(B) $< $(B)/trace.o $(LDLIBS) -o $@
.PHONY: run_soc
run_soc: $(B)/run_soc
