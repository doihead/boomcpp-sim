// Idle-lane evaluation memo for the execution units (iteration 68).
//
// An execution unit's outputs are a pure function of its request words (valid, uop and operands, written into its
// inputs only by the register-read stage's latch), its pipeline state, and the kill / branch-update inputs the glue
// rewrites every pass.  When the request is the NULL uop (valid 0, fu_code 0, br_mask 0) nothing fires, so the kill
// and branch-update inputs cannot change any output, and once the unit's pipeline has drained (K consecutive edges
// with that same null request) its latch leaves every output-relevant state word unchanged.  The unit then produces
// exactly the outputs of its last full evaluation, which already sit in ports.out: the evaluation is skipped.
//
// Change detection is the producer's write generation: register read counts, per lane, the edges at which it writes
// the lane's request words (modules/tile.core.iregister_read/model.hh exe_gen_), and the glue hands the unit a pointer
// to its lane's counter at tree construction (modules/tile.core/gen/vgen_sched.py fixup_setup, bind_req_gen).  An
// unchanged counter means unchanged request words: the fast-path test is one load and compare.
//
//   evaluate():  fast() -> true: skip (outputs already hold evaluate(request, state));
//                otherwise evaluate fully and call after_full(null).
//   latch():     after_latch(K, steady): K = edges with the same null request after which the output-relevant state
//                is at its fixed point; steady = the model's own extra condition (e.g. an idle divider).
//
// Exact by construction: `ok` means "ports.out == evaluate(request, state) and the output-relevant state has not
// changed since", maintained only while the request counter is unchanged and the request is null.  The check build
// (no BOOMCPP_TRUST_SCHEDULE) takes the same decisions, verifies on every skipped cycle that the request words are
// byte-identical to those of the last full evaluation (the producer's guarantee) and that the full evaluation would
// not change a byte of the model object, aborting otherwise: every lockstep trace verifies the claim.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "merged.hh"

namespace boomcpp {
struct ExeMemo {
    const uint64_t* gen = nullptr;   // the producer's write generation of this lane's request words (bind_req_gen)
    uint64_t seen = ~0ull;           // generation at the last full evaluation
    bool ok = false;                 // ports.out == evaluate(request, state), state steady since
    bool eq_null = false;            // last evaluate(): request unchanged since the last full evaluation and null
    uint8_t nrun = 0;                // consecutive edges so far with that same null request (saturating)
#ifndef BOOMCPP_TRUST_SCHEDULE
    std::vector<uint8_t> snap;       // check build: request words at the last full evaluation
#endif
    void init() { seen = ~0ull; ok = eq_null = false; nrun = 0; }
    bool fast(const void* req, size_t n) {
        const bool same = gen != nullptr && *gen == seen;
#ifndef BOOMCPP_TRUST_SCHEDULE
        if (same && (snap.size() != n || std::memcmp(snap.data(), req, n) != 0)) { fprintf(stderr, "ExeMemo: request words changed without a write-generation step\n"); abort(); }
#else
        (void)req; (void)n;
#endif
        eq_null = ok && same;   // (ok implies the request at the last full evaluation was null)
        return eq_null;
    }
    void after_full(const void* req, size_t n, bool null_req) {
        const uint64_t g = gen != nullptr ? *gen : ~0ull;
        if (g != seen) { seen = g; nrun = 0; }
#ifndef BOOMCPP_TRUST_SCHEDULE
        snap.assign(static_cast<const uint8_t*>(req), static_cast<const uint8_t*>(req) + n);
#else
        (void)req; (void)n;
#endif
        eq_null = null_req; ok = null_req && gen != nullptr;
    }
    void after_latch(unsigned K, bool steady) {
        if (eq_null && gen != nullptr && *gen == seen) { ok = ok && nrun >= K && steady; if (nrun < 255) ++nrun; }
        else { ok = false; nrun = 0; }
    }
};

// Check build: run the full evaluation on a skipped cycle and abort if it would change anything.
template <class M, class F>
inline void exe_memo_verify(M& m, F&& full, const char* id) {
    { static uint64_t& hits = iter_stats()[std::string("exe idle eval ") + id]; ++hits; }
    static std::vector<unsigned char> snap;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(&m);
    snap.assign(p, p + sizeof(M));
    full();
    if (std::memcmp(snap.data(), p, sizeof(M)) != 0) {
        size_t off = 0; while (off < sizeof(M) && snap[off] == p[off]) ++off;
        fprintf(stderr, "exe_memo: %s skipped an evaluation whose full computation differs (first byte %zu of %zu)\n", id, off, sizeof(M));
        abort();
    }
}
}  // namespace boomcpp
