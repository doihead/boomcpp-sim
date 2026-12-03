// Stitched-SoC node interface (see harness/gen_merged.py).
#pragma once
#include <functional>
#include <immintrin.h>
#include <x86intrin.h>
#include <map>
#include <string>
#include <vector>
#include "bits.hh"
#include "copy.hh"
#include "module.hh"
#include "trace.hh"
#include "check.hh"

namespace boomcpp {

inline std::map<std::string, uint64_t>& iter_stats() { static std::map<std::string, uint64_t> s; return s; }

inline bool snapshot_update(uint8_t* last, const uint8_t* cur, size_t n);   // defined below

struct NodeBase : CheckNode {     // CheckNode (kernel/check.hh, pinned): id/record_bytes/snapshot/port_descs/unpack_inputs
    std::vector<uint8_t> last_in; uint64_t n_evals = 0;
    // "evaluated this cycle" is a stamp compared with a global cycle counter: begin_cycle() on the root bumps the
    // counter instead of walking the tree to clear a flag in every node.
    static inline uint64_t cycle_stamp = 1; uint64_t eval_stamp = 0;
    bool evaluated_this_cycle() const { return eval_stamp == cycle_stamp; }
    void begin_cycle() { ++cycle_stamp; }
    // stateless leaf (model declares STATELESS): latch() is a no-op, so its outputs are a pure function of its
    // inputs and even the first evaluation of a cycle is skipped when the inputs equal those of the last one.
    bool stateless = false;
#ifdef BOOMCPP_TIMING
    uint64_t t_eval = 0, t_latch = 0;   // rdtsc cycles spent in evaluate()/latch() (debug builds only)
#endif
    uint64_t n_iters = 0, n_cap_hits = 0, n_extra = 0; bool is_composite = false;   // fixpoint passes / iteration-cap hits / passes beyond the first (composite nodes)
    virtual ~NodeBase() = default;
    virtual const char* id() const = 0;
    virtual void init() = 0;
    virtual void evaluate() = 0;
    virtual bool inputs_changed_since_eval() = 0;         // memcmp of the input bundle vs last evaluation (and refreshes the snapshot)
    virtual bool inputs_differ() const = 0;               // same comparison without refreshing the snapshot
    std::vector<uint8_t> last_out;                        // outputs as of the last evaluate_if_changed_out() (sequential parents)
    virtual bool outputs_changed_update() = 0;            // memcmp of the output bundle vs last_out, then refresh last_out
    // Evaluate if needed (as evaluate_if_changed) and report whether the OUTPUTS changed since the previous call:
    // a parent only needs to re-run its glue when a child's outputs changed.
    bool evaluate_if_changed_out() { if (!evaluate_if_changed()) return false; return outputs_changed_update(); }
    // Evaluate only if this node has not run this cycle or its inputs changed: exact, since
    // evaluate() is a pure function of (state, inputs) within a cycle.
    // NOTE: the snapshot of the inputs must be refreshed on EVERY call, including the first evaluation of a cycle;
    // short-circuiting it there (the 2026-10-06 bug) left last_in at the previous cycle's settled inputs, so a later
    // pass whose inputs equalled those was wrongly treated as unchanged (gcc ckpt window, cycle 5,594,032, dcache).
#ifdef BOOMCPP_DIFF_STATS
    // debug build only: which input words change when a node is re-evaluated within a cycle (printed at exit)
    std::vector<uint64_t> diff_words; uint64_t n_reevals = 0;
    void diff_stats_update() {
        const uint8_t* cur = reinterpret_cast<const uint8_t*>(last_in.data()); (void)cur;
    }
#endif
    bool evaluate_if_changed() {
#ifdef BOOMCPP_DIFF_STATS
        if (evaluated_this_cycle()) {
            const PortDesc *in, *out; size_t ni, no; port_descs(in, ni, out, no);
            std::vector<uint8_t> cur(last_in.size()); snapshot_cur(cur.data());
            if (diff_words.size() < last_in.size() / 8) diff_words.resize(last_in.size() / 8);
            bool any = false;
            for (size_t w = 0; w < last_in.size() / 8; ++w) if (std::memcmp(cur.data() + 8 * w, last_in.data() + 8 * w, 8)) { ++diff_words[w]; any = true; }
            if (any) ++n_reevals;
        }
#endif
        if (!evaluated_this_cycle()) {   // first evaluation of the cycle: no compare, just refresh the snapshot (stateless: compare)
            eval_stamp = cycle_stamp;
            if (stateless && !last_in.empty()) { if (!inputs_changed_since_eval()) return false; }
            else snapshot_inputs();
            evaluate(); ++n_evals; return true; }
        if (inputs_changed_since_eval()) { evaluate(); ++n_evals; return true; }
        return false; }
    virtual void snapshot_inputs() = 0;                   // last_in <- current inputs (no compare)
    // Root entry of the timed runner (tools/run_soc_main.cc): the first and only evaluation of the cycle, without the
    // input snapshot evaluate_if_changed() takes for a possible re-evaluation within the cycle.
    void evaluate_root() { eval_stamp = cycle_stamp; evaluate(); ++n_evals; }
    // ---- range-limited change detection (scheduled glue passes, see modules/tile.core/gen/vgen_sched.py).
    // A glue pass evaluates a child at several slots; between two slots only the statements placed there can write
    // the child's inputs, and the generator knows which fields those are.  A later slot therefore compares (and
    // refreshes in last_in) only those byte ranges instead of the whole input bundle; the first slot of a cycle
    // snapshots only the union of the ranges the later slots compare (nothing else of last_in is ever read for
    // such a child).  On a second pass of the same cycle the first slot refreshes the whole snapshot and evaluates
    // unconditionally (evaluate() is idempotent), so a partially stale snapshot is never compared as a whole.
    // Ranges are pairs (byte offset into ports.in, byte length), multiples of 8.
    virtual const uint8_t* in_bytes() const = 0;          // raw bytes of the input bundle (ports.in)
    virtual size_t in_size() const = 0;
    // evaluate unconditionally; true iff the outputs may have changed (LeafNode: false on a model memo no-op)
    virtual bool evaluate_report() { evaluate(); ++n_evals; return true; }
    void snapshot_ranges(const uint32_t* r, int n) {
        if (last_in.size() != in_size()) last_in.assign(in_size(), 0);
        const uint8_t* cur = in_bytes();
        for (int i = 0; i < n; ++i) std::memcpy(last_in.data() + r[2 * i], cur + r[2 * i], r[2 * i + 1]);
    }
    bool evaluate_first_ranges(const uint32_t* r, int n) {
        if (stateless) return evaluate_if_changed_full();   // stateless leaves compare the whole bundle at their first slot
        if (!evaluated_this_cycle()) {
            eval_stamp = cycle_stamp;
#ifdef BOOMCPP_VERIFY_RANGES
            (void)r; (void)n; snapshot_inputs();
#else
            snapshot_ranges(r, n);
#endif
            return evaluate_report();
        }
        snapshot_inputs(); return evaluate_report();   // later pass of the cycle: full refresh, unconditional evaluation
    }
    // as inputs_differ() (no refresh), limited to the ranges that may have been written since the last evaluation
    bool inputs_differ_ranges(const uint32_t* r, int n) const {
        if (last_in.size() != in_size()) return true;
        const uint8_t* last = last_in.data(); const uint8_t* cur = in_bytes(); bool d = false;
        for (int i = 0; i < n && !d; ++i) d = std::memcmp(last + r[2 * i], cur + r[2 * i], r[2 * i + 1]) != 0;
#ifdef BOOMCPP_VERIFY_RANGES
        if (inputs_differ() != d) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES(check): %s full=%d ranges=%d\n", id(), (int)inputs_differ(), (int)d); abort(); }
#endif
        return d;
    }
    bool evaluate_if_ranges_changed(const uint32_t* r, int n) {
        if (!evaluated_this_cycle() || last_in.size() != in_size()) return evaluate_if_changed_full();
#ifdef BOOMCPP_VERIFY_RANGES
        const bool full = inputs_differ();
#endif
        uint8_t* last = last_in.data(); const uint8_t* cur = in_bytes(); bool ch = false;
        for (int i = 0; i < n; ++i) ch |= snapshot_update(last + r[2 * i], cur + r[2 * i], r[2 * i + 1]);
#ifdef BOOMCPP_VERIFY_RANGES
        if (full != ch) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES: %s full=%d ranges=%d\n", id(), (int)full, (int)ch); abort(); }
#endif
        if (!ch) return false;
        return evaluate_report();
    }
    // ---- write-tracked change detection (modules/tile.core/gen/vgen_sched.py): a later slot of a kid whose inputs
    // the glue writes with compare-on-write helpers (glue_rt.hh wr/set_arr_chg/move_chg).  Every input field of a
    // kid is written at most once per pass, so `wch` ("some write between the kid's previous slot and this one
    // stored a different value") is exactly "the inputs differ from those of the previous slot": no snapshot of
    // the inputs is needed for a stateful kid (its first slot of the pass evaluates unconditionally).  A stateless
    // kid's first slot compares the whole bundle with the snapshot of its last evaluation, so that snapshot is
    // refreshed here whenever the kid is evaluated.  Precondition: the kid was evaluated (or, stateless, compared)
    // at an earlier slot of this cycle.  BOOMCPP_VERIFY_RANGES builds keep a full snapshot and abort if `wch`
    // disagrees with the full compare.
    bool evaluate_tracked(bool wch) {
#ifdef BOOMCPP_VERIFY_RANGES
        if (!evaluated_this_cycle()) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES(tracked): %s not evaluated this cycle\n", id()); abort(); }
        if (inputs_differ() != wch) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES(tracked): %s full=%d tracked=%d\n", id(), (int)inputs_differ(), (int)wch); abort(); }
        if (!wch) return false;
        snapshot_inputs(); return evaluate_report();
#else
        if (!wch) return false;
        if (stateless) snapshot_inputs();
        return evaluate_report();
#endif
    }
    // ---- unconditional later slot (modules/tile.core/gen/vgen_sched.py, UNTRACKED_MIN_FIELDS): the kid is re-evaluated
    // whether or not its inputs changed since its previous slot.  Exact: evaluate() is a pure function of (state, inputs)
    // within a cycle, so an extra evaluation changes no value; the glue uses it where most of the kid's inputs are
    // rewritten between two slots and comparing them would cost more than the evaluations it saves.  Precondition as
    // evaluate_tracked (evaluated earlier this cycle); a stateless kid's snapshot is refreshed so that its first slot of
    // the next cycle compares against the inputs it last evaluated with.
    bool evaluate_always() { if (stateless) snapshot_inputs(); return evaluate_report(); }
    // As evaluate_if_changed(), but returns true only if the OUTPUTS may have changed: false when the node did not
    // evaluate, or when its model reports (via a n_full_evals counter) that the evaluation was a memo no-op.
    virtual bool evaluate_if_changed_full() { return evaluate_if_changed(); }
#ifdef BOOMCPP_DIFF_STATS
    virtual void snapshot_cur(uint8_t* buf) const = 0;   // raw bytes of ports.in
    void print_diff_stats(FILE* f) {
        const PortDesc *in, *out; size_t ni, no; port_descs(in, ni, out, no);
        std::vector<std::string> names; for (size_t i = 0; i < ni; ++i) for (uint32_t b = 0; b < in[i].width; b += 64) names.push_back(in[i].name);
        fprintf(f, "%s: re-evaluations with changed inputs: %llu\n", id(), (unsigned long long)n_reevals);
        std::vector<size_t> idx; for (size_t w = 0; w < diff_words.size(); ++w) if (diff_words[w]) idx.push_back(w);
        std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return diff_words[a] > diff_words[b]; });
        for (size_t k = 0; k < idx.size() && k < 25; ++k) fprintf(f, "   %8llu %s\n", (unsigned long long)diff_words[idx[k]], idx[k] < names.size() ? names[idx[k]].c_str() : "?");
    }
#endif
    // ---- diagnostic (check driver with BOOMCPP_ITER_STATS=1): a second fixpoint pass is an observable event, not a
    // silent fix.  Prints the input fields (spec names) whose current value differs from the snapshot taken at this
    // node's last evaluation, limited to the byte ranges r (n == 0: the whole bundle); returns the number of words
    // that differ.  Field k of the spec occupies ceil(width/64) consecutive 8-byte words of ports.in (gen_ports.py).
    int report_input_diff(FILE* f, const char* tag, const uint32_t* r, int n) const {
        const PortDesc *in, *out; size_t ni, no; port_descs(in, ni, out, no); (void)out; (void)no;
        const uint8_t* cur = in_bytes(); const size_t sz = in_size();
        if (last_in.size() != sz) { fprintf(f, "    %s %s: no snapshot\n", tag, id()); return 1; }
        std::vector<const PortDesc*> word_desc(sz / 8, nullptr); std::vector<uint32_t> word_sub(sz / 8, 0);
        size_t w = 0;
        for (size_t i = 0; i < ni && w < sz / 8; ++i) { uint32_t nw = (in[i].width + 63) / 64; for (uint32_t k = 0; k < nw && w < sz / 8; ++k, ++w) { word_desc[w] = &in[i]; word_sub[w] = k; } }
        int nd = 0;
        auto scan = [&](size_t off, size_t len) {
            for (size_t b = off; b + 8 <= off + len && b + 8 <= sz; b += 8) {
                uint64_t a, c; std::memcpy(&a, last_in.data() + b, 8); std::memcpy(&c, cur + b, 8);
                if (a == c) continue;
                ++nd; const PortDesc* d = word_desc[b / 8];
                fprintf(f, "    %s %s: %s%s evaluated with 0x%llx, now 0x%llx\n", tag, id(), d ? d->name : "?", (d && d->width > 64) ? ("[" + std::to_string(64 * word_sub[b / 8]) + "+]").c_str() : "", (unsigned long long)a, (unsigned long long)c);
            }
        };
        if (n <= 0) scan(0, sz); else for (int i = 0; i < n; ++i) scan(r[2 * i], r[2 * i + 1]);
        return nd;
    }
    static bool iter_diag() { static const bool e = getenv("BOOMCPP_ITER_STATS") != nullptr; return e; }
    static uint64_t diag_cycle() { return cycle_stamp >= 2 ? cycle_stamp - 2 : 0; }   // begin_cycle() bumps the stamp before cycle 0 (stamp 1 -> 2)
    virtual void latch() = 0;
#ifdef BOOMCPP_LATCH_IDLE_STATS
    virtual uint64_t idle_latches() const { return 0; }
#endif
    virtual void for_each_node(const std::function<void(NodeBase&)>& f) = 0;
    // optional hook used by the check driver with BOOMCPP_ITER_STATS=1
    void print_stats(FILE* f, uint64_t c) {
#ifdef BOOMCPP_DIFF_STATS
        for_each_node([&](NodeBase& n) { if (n.n_reevals) n.print_diff_stats(f); });
#endif
        for (auto& [k, v] : iter_stats()) fprintf(f, "  %s: %.2f per cycle\n", k.c_str(), c ? (double)v / c : 0.0);
        for_each_node([&](NodeBase& n) { if (n.is_composite) fprintf(f, "  fixpoint iterations at %s: %.2f per cycle (%llu extra passes)%s\n", n.id(), c ? (double)n.n_iters / c : 0.0, (unsigned long long)n.n_extra, n.n_cap_hits ? (" ITERATION CAP HITS: " + std::to_string(n.n_cap_hits)).c_str() : ""); });
        for_each_node([&](NodeBase& n) { if (&n != this) fprintf(f, "  evaluations of %-45s %.2f per cycle\n", n.id(), c ? (double)n.n_evals / c : 0.0); });
#ifdef BOOMCPP_LATCH_IDLE_STATS
        for_each_node([&](NodeBase& n) { fprintf(f, "  idle latches of %-45s %.3f per cycle\n", n.id(), c ? (double)n.idle_latches() / c : 0.0); });
#endif
#ifdef BOOMCPP_TIMING
        for_each_node([&](NodeBase& n) { fprintf(f, "  TIMING %-45s eval %8.1f latch %8.1f tsc/cycle\n", n.id(), c ? (double)n.t_eval / c : 0.0, c ? (double)n.t_latch / c : 0.0); });
#endif
    }
    int check(const uint8_t* rec, std::vector<std::string>* bad) const { return check_node(*this, rec, bad); }   // compare in+out with a record; returns #differing ports
};

template <class P>
int check_ports(P& ports, const uint8_t* rec, std::vector<std::string>* bad) {
    std::vector<uint8_t> buf(P::RECORD_BYTES, 0); ports.pack_inputs(buf.data()); ports.pack_outputs(buf.data());
    if (std::memcmp(buf.data(), rec, P::RECORD_BYTES) == 0) return 0;
    int n = 0;
    auto scan = [&](const PortDesc* d, size_t cnt, const char* k) {
        for (size_t i = 0; i < cnt; ++i) for (uint32_t b = 0; b < d[i].width; b += 64) {
            unsigned w = d[i].width - b > 64 ? 64 : d[i].width - b;
            uint64_t e = get_bits(rec, d[i].offset + b, w), g = get_bits(buf.data(), d[i].offset + b, w);
            if (e != g) { ++n; if (bad && bad->size() < 12) { char s[256]; snprintf(s, sizeof s, "%s %s exp=0x%llx got=0x%llx", k, d[i].name, (unsigned long long)e, (unsigned long long)g); bad->push_back(s); } }
        }
    };
    scan(P::INPUTS, P::N_IN, "in "); scan(P::OUTPUTS, P::N_OUT, "out");
    return n;
}

// Fused compare-and-refresh of a snapshot: one pass over both buffers, rewriting only the 64-byte chunks that
// differ (the plain memcmp + vector::assign did a second full copy of the snapshot on every change; the port
// structs are 8-byte fields, so n is a multiple of 8).  Returns true if any byte differed.
inline bool snapshot_update(uint8_t* last, const uint8_t* cur, size_t n) {
    bool changed = false; size_t i = 0;
#ifdef __AVX512BW__
    for (; i + 64 <= n; i += 64) {
        __m512i a = _mm512_loadu_si512(cur + i), b = _mm512_loadu_si512(last + i);
        if (_mm512_cmpneq_epi64_mask(a, b)) { changed = true; _mm512_storeu_si512(last + i, a); }
    }
#endif
    for (; i + 8 <= n; i += 8) { uint64_t a, b; std::memcpy(&a, cur + i, 8); std::memcpy(&b, last + i, 8); if (a != b) { changed = true; std::memcpy(last + i, &a, 8); } }
    for (; i < n; ++i) if (last[i] != cur[i]) { changed = true; last[i] = cur[i]; }
    return changed;
}
// Fixed-size variant of snapshot_update for whole port bundles (N = sizeof(ports.in/out), a compile-time multiple of 8):
// same compare-and-refresh, same result, but inlined and unrolled at the call site instead of a call with a runtime
// length (the L2 / UART / decode-unit compares run a few times per cycle).
template <size_t N> static inline bool snapshot_update_n(uint8_t* last, const uint8_t* cur) {
    static_assert(N % 8 == 0, "port bundles are whole 64-bit words");
    bool changed = false; size_t i = 0;
#ifdef __AVX512BW__
    for (; i + 64 <= N; i += 64) {
        __m512i a = _mm512_loadu_si512(cur + i), b = _mm512_loadu_si512(last + i);
        if (_mm512_cmpneq_epi64_mask(a, b)) { changed = true; _mm512_storeu_si512(last + i, a); }
    }
    if constexpr (N % 64 != 0) {
        constexpr __mmask8 m = static_cast<__mmask8>((1u << ((N % 64) / 8)) - 1);
        __m512i a = _mm512_maskz_loadu_epi64(m, cur + i), b = _mm512_maskz_loadu_epi64(m, last + i);
        if (_mm512_mask_cmpneq_epi64_mask(m, a, b)) { changed = true; _mm512_mask_storeu_epi64(last + i, m, a); }
    }
#else
    for (; i + 8 <= N; i += 8) { uint64_t a, b; std::memcpy(&a, cur + i, 8); std::memcpy(&b, last + i, 8); if (a != b) { changed = true; std::memcpy(last + i, &a, 8); } }
#endif
    return changed;
}
template <class P>
bool snapshot_inputs_differ(const P& ports, const std::vector<uint8_t>& last) {
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(&ports.in); size_t n = sizeof(ports.in);
    return !(last.size() == n && std::memcmp(last.data(), cur, n) == 0);
}
template <class P>
bool snapshot_outputs_changed(const P& ports, std::vector<uint8_t>& last) {
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(&ports.out); constexpr size_t n = sizeof(ports.out);
    if (__builtin_expect(last.size() != n, 0)) { last.assign(cur, cur + n); return true; }
    if constexpr (n % 8 == 0) return snapshot_update_n<n>(last.data(), cur); else return snapshot_update(last.data(), cur, n);
}
template <class P>
void snapshot_inputs_copy(const P& ports, std::vector<uint8_t>& last) {
    // fixed-size inline copy (kernel/copy.hh) instead of vector::assign's memmove call: the bundle size is a compile-time
    // constant and a multiple of 8 (64-bit port fields)
    constexpr size_t n = sizeof(ports.in); const uint8_t* cur = reinterpret_cast<const uint8_t*>(&ports.in);
    if (__builtin_expect(last.size() != n, 0)) last.resize(n);
    if constexpr (n % 8 == 0) copy_words<n>(last.data(), cur); else std::memcpy(last.data(), cur, n);
}
template <class P>
bool snapshot_inputs_changed(P& ports, std::vector<uint8_t>& last) {
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(&ports.in); constexpr size_t n = sizeof(ports.in);
    if (__builtin_expect(last.size() != n, 0)) { last.assign(cur, cur + n); return true; }
    if constexpr (n % 8 == 0) return snapshot_update_n<n>(last.data(), cur); else return snapshot_update(last.data(), cur, n);
}

template <class M> constexpr bool model_stateless() { if constexpr (requires { M::STATELESS; }) return M::STATELESS; else return false; }

// `final`: the scheduled glue calls the kids through their concrete node type (nd.<inst>.evaluate_*), so the compiler
// resolves evaluate()/latch()/evaluate_report()/snapshot_inputs() statically (no vtable dispatch, inlinable).
template <class M>
struct LeafNode final : NodeBase {
    M model; std::string id_;
    static constexpr bool kStateless = model_stateless<M>();
    const char* id() const override { return id_.c_str(); }
    LeafNode() { stateless = kStateless; }
    // ---- the scheduled-glue entry points (NodeBase::evaluate_first_ranges / evaluate_tracked / evaluate_always), same
    // semantics, with the stateless test a compile-time constant and the common path small enough to inline at the
    // ~30 call sites of a cycle.  Hides the NodeBase versions for calls through the concrete node type.
    bool evaluate_first_ranges(const uint32_t* r, int n) {
        if constexpr (kStateless) return evaluate_if_changed_full();   // stateless leaves compare the whole bundle at their first slot
        else {
            if (__builtin_expect(evaluated_this_cycle(), 0)) { snapshot_inputs(); return evaluate_report(); }   // later pass of the cycle: full refresh, unconditional evaluation
            eval_stamp = cycle_stamp;
#ifdef BOOMCPP_VERIFY_RANGES
            (void)r; (void)n; snapshot_inputs();
#else
            if (n) snapshot_ranges(r, n);
            else if (__builtin_expect(last_in.size() != sizeof(model.ports.in), 0)) last_in.assign(sizeof(model.ports.in), 0);
#endif
            return evaluate_report();
        }
    }
    bool evaluate_tracked(bool wch) {
#ifdef BOOMCPP_VERIFY_RANGES
        return NodeBase::evaluate_tracked(wch);
#else
        if (!wch) return false;
        if constexpr (kStateless) snapshot_inputs();
        return evaluate_report();
#endif
    }
    bool evaluate_always() { if constexpr (kStateless) snapshot_inputs(); return evaluate_report(); }
    // ---- memo-aware output-change reporting (iteration 59, modules/TOP.chiptop0.system/model.hh eval_pass).
    // evaluate_out_report(): as evaluate_if_changed_out(), but an evaluation the model reports as a memo no-op
    // (evaluate_report() false: the outputs are provably unchanged) skips the output compare.
    bool evaluate_out_report() {
        if (__builtin_expect(!evaluated_this_cycle(), 1)) {
            eval_stamp = cycle_stamp;
            if constexpr (kStateless) { if (!last_in.empty() && !inputs_changed_since_eval()) return false; }
            else snapshot_inputs();
            return out_report_(evaluate_report());
        }
        if (!inputs_changed_since_eval()) return false;
        return out_report_(evaluate_report());
    }
    // evaluate_unwritten_out(): the owner guarantees the inputs have not been written since this node's previous
    // evaluation (they equal last_in, so no snapshot is taken or compared); within the cycle of an earlier evaluation
    // nothing can have changed (outputs are a pure function of state and inputs within a cycle) and the call is a no-op.
    // A model with evaluate_unwritten() is told the inputs repeat (the l2 skips its key compare after a memo hit).
    // Check build: the claim is verified against the snapshot and a disagreement aborts.
    bool evaluate_unwritten_out() {
#ifndef BOOMCPP_TRUST_SCHEDULE
        if (last_in.size() != sizeof(model.ports.in) || inputs_differ()) { fprintf(stderr, "evaluate_unwritten_out: %s inputs were written since the previous evaluation\n", id()); abort(); }
#endif
        if (evaluated_this_cycle()) return false;
        eval_stamp = cycle_stamp;
        if constexpr (requires { model.evaluate_unwritten(); model.n_full_evals; }) {
            const uint64_t g = model.n_full_evals;
#ifdef BOOMCPP_TIMING
            { uint64_t t0 = __rdtsc(); model.evaluate_unwritten(); t_eval += __rdtsc() - t0; }
#else
            model.evaluate_unwritten();
#endif
            ++n_evals; return out_report_(model.n_full_evals != g);
        } else return out_report_(evaluate_report());
    }
    bool out_report_(bool full) {
#ifndef BOOMCPP_TRUST_SCHEDULE
        if (!full && outputs_changed_update()) { fprintf(stderr, "evaluate_out_report: %s reported a memo no-op but its outputs changed\n", id()); abort(); }
#endif
        return full && outputs_changed_update();
    }
    void init() override { model.init(); last_in.clear(); }
#ifdef BOOMCPP_TIMING
    void evaluate() override { uint64_t t0 = __rdtsc(); model.evaluate(); t_eval += __rdtsc() - t0; }
    void latch() override { uint64_t t0 = __rdtsc(); model.latch(); t_latch += __rdtsc() - t0; }
#else
    void evaluate() override { model.evaluate(); }
#ifdef BOOMCPP_LATCH_IDLE_STATS
    // diagnostic: count the cycles in which latch() leaves the whole model object byte-identical (a lower bound on the
    // idle cycles an exact latch fast path could skip; heap-held state is not seen)
    uint64_t n_idle_latches = 0; uint64_t idle_latches() const override { return n_idle_latches; }
    void latch() override { if constexpr (requires { model.memo_valid; }) model.memo_valid = false; static std::vector<uint8_t> snap; snap.assign(reinterpret_cast<const uint8_t*>(&model), reinterpret_cast<const uint8_t*>(&model) + sizeof(M)); model.latch(); if (std::memcmp(snap.data(), &model, sizeof(M)) == 0) ++n_idle_latches; else { static const char* want = getenv("BOOMCPP_IDLE_DIFF"); static int shown = 0; static const uint64_t from = getenv("BOOMCPP_IDLE_DIFF_FROM") ? strtoull(getenv("BOOMCPP_IDLE_DIFF_FROM"), 0, 10) : 0; if (want && !strcmp(want, id()) && shown < 40 && diag_cycle() >= from) { ++shown; fprintf(stderr, "IDLE-DIFF %s cycle %llu:", id(), (unsigned long long)diag_cycle()); int k = 0; const uint8_t* a = snap.data(); const uint8_t* b = reinterpret_cast<const uint8_t*>(&model); for (size_t i = 0; i < sizeof(M) && k < 12; i += 8) if (memcmp(a + i, b + i, 8)) { fprintf(stderr, " %zu", i); ++k; } fprintf(stderr, "\n"); } } }
#else
    void latch() override { model.latch(); }
#endif
#endif
    bool inputs_changed_since_eval() override { return snapshot_inputs_changed(model.ports, last_in); }
    bool inputs_differ() const override { return snapshot_inputs_differ(model.ports, last_in); }
    const uint8_t* in_bytes() const override { return reinterpret_cast<const uint8_t*>(&model.ports.in); }
    size_t in_size() const override { return sizeof(model.ports.in); }
    bool evaluate_report() override {
        if constexpr (requires { model.n_full_evals; }) { const uint64_t g = model.n_full_evals; evaluate(); ++n_evals; return model.n_full_evals != g; }
        else { evaluate(); ++n_evals; return true; }
    }
    void snapshot_inputs() override { snapshot_inputs_copy(model.ports, last_in); }
    bool outputs_changed_update() override { return snapshot_outputs_changed(model.ports, last_out); }
    bool evaluate_if_changed_full() override {
        if constexpr (requires { model.n_full_evals; }) { const uint64_t g = model.n_full_evals; const bool e = evaluate_if_changed(); return e && model.n_full_evals != g; }
        else return evaluate_if_changed();
    }
#ifdef BOOMCPP_DIFF_STATS
    void snapshot_cur(uint8_t* buf) const override { std::memcpy(buf, &model.ports.in, sizeof(model.ports.in)); }
#endif
    void for_each_node(const std::function<void(NodeBase&)>& f) override { f(*this); }
    uint32_t record_bytes() const override { return decltype(model.ports)::RECORD_BYTES; }
    // Record overlay (check build only; nothing calls snapshot() in timed runs).  An owner that skips the stores of input
    // fields the model provably does not read this cycle (modules/tile.core/gen/vgen_sched.py GATED: dispatch payloads of
    // lanes whose valid is 0) installs in_fixup; snapshot() then packs the inputs from a corrected copy of ports.in, so the
    // record holds the values the RTL has while the model itself keeps running on exactly the inputs the timed build gives
    // it (the lockstep check thereby exercises the gating, not just the record).
    void (*in_fixup)(const void*, void*) = nullptr; const void* in_fixup_ctx = nullptr;
    void snapshot(uint8_t* buf) const override {
        // a model that writes some of its output words elsewhere (forwarded straight into a consumer's input struct, see
        // modules/tile.core/gen/vgen_sched.py KID_FORWARD) refreshes ports.out from there first (check build only: nothing
        // calls snapshot() in timed runs)
        if constexpr (requires (M& m) { m.pre_snapshot(); }) const_cast<M&>(model).pre_snapshot();
        if (in_fixup) { auto tmp = model.ports; in_fixup(in_fixup_ctx, &tmp.in); tmp.pack_inputs(buf); }
        else model.ports.pack_inputs(buf);
        model.ports.pack_outputs(buf);
    }
    void port_descs(const PortDesc*& in, size_t& n_in, const PortDesc*& out, size_t& n_out) const override { using P = decltype(model.ports); in = P::INPUTS; n_in = P::N_IN; out = P::OUTPUTS; n_out = P::N_OUT; }
    void unpack_inputs(const uint8_t* rec) override { model.ports.unpack_inputs(rec); }
};

} // namespace boomcpp
