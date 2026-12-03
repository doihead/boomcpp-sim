// Idle latch fast paths (iteration 56).  A model whose latch() provably leaves every state register unchanged under a
// cheap condition on its inputs and a few state words (its latch_idle() predicate) returns before doing the work in the
// timed build.  The check build (no BOOMCPP_TRUST_SCHEDULE) takes the predicate's verdict, runs the FULL latch anyway and
// aborts if a single byte of the model object changed (the evaluate memo flag, which the fast path keeps as it was, is
// restored before the compare): every idle cycle of every lockstep trace is thereby a proof obligation of the predicate,
// while the models run on exactly the state the timed build has.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include "merged.hh"

namespace boomcpp {
// Returns true if the caller should return from latch() (the idle cycle has been handled).
// Timed build: returns `idle`.  Check build: when idle, runs full() and verifies it changed nothing.
template <class M, class F>
inline bool idle_latch(M& m, bool idle, F&& full, const char* id) {
    if (!idle) return false;
#ifdef BOOMCPP_TRUST_SCHEDULE
    return true;
#else
    { static uint64_t& hits = iter_stats()[std::string("idle latch ") + id]; ++hits; }   // check build: idle cycles per model (BOOMCPP_ITER_STATS)
    static std::vector<unsigned char> snap;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(&m);
    snap.assign(p, p + sizeof(M));
    const bool mv = m.memo_valid;
    full();
    m.memo_valid = mv;
    if (std::memcmp(snap.data(), p, sizeof(M)) != 0) {
        size_t off = 0; while (off < sizeof(M) && snap[off] == p[off]) ++off;
        fprintf(stderr, "idle_latch: %s latch_idle() claimed an idle cycle but the full latch changed the state (first byte %zu of %zu)\n", id, off, sizeof(M));
        abort();
    }
    return true;
#endif
}
}
