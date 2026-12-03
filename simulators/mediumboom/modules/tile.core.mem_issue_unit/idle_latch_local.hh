#pragma once
// Same contract as kernel/idle_latch.hh (timed build: trust latch_idle(); check build: run the full latch and abort if it
// changed the model), without kernel/merged.hh, so model.hh still builds when wrapped in a namespace (the merged build's
// namespace check).  The check-build idle-hit counter (iter_stats) is the only thing left out.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace iuc1 {
template <class M, class F>
inline bool idle_latch(M& m, bool idle, F&& full, const char* id) {
    if (!idle) return false;
#ifdef BOOMCPP_TRUST_SCHEDULE
    (void)m; (void)full; (void)id;
    return true;
#else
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
