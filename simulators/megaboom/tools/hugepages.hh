// Transparent huge pages for the standalone runner (see tools/run_soc_main.cc).  Exact by construction: these functions only
// change the page size backing the code and the state, never a byte of either.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <link.h>
#include <sys/mman.h>

namespace boomcpp::hugepages {

constexpr uintptr_t HP = 2u << 20;
inline bool enabled() { static const bool e = [] { const char* v = getenv("BOOMCPP_HUGEPAGES"); return !(v && *v == '0'); }(); return e; }
inline bool verbose() { static const bool e = getenv("BOOMCPP_HUGEPAGES_VERBOSE") != nullptr; return e; }

struct Segs { uintptr_t tlo = 0, thi = 0, prev_end = 0, next = ~uintptr_t(0); bool done = false; };
inline int segs_cb(dl_phdr_info* info, size_t, void* data) {
    auto* s = static_cast<Segs*>(data);
    if (s->done) return 1;   // the first object reported is the executable itself
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X)) { s->tlo = info->dlpi_addr + ph.p_vaddr; s->thi = s->tlo + ph.p_memsz; }
    }
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD || (ph.p_flags & PF_X)) continue;
        uintptr_t lo = info->dlpi_addr + ph.p_vaddr, hi = lo + ph.p_memsz;
        if (lo >= s->thi && lo < s->next) s->next = lo;
        if (hi <= s->tlo && hi > s->prev_end) s->prev_end = hi;
    }
    s->done = true; return 1;
}

// Re-back the executable's text segment with an anonymous MADV_HUGEPAGE mapping holding a copy of it: the copy is built in
// a private mapping and moved over the original with mremap(MREMAP_FIXED), which replaces the file-backed pages atomically
// (same addresses, same bytes; the code executing the move lives in libc).  Requires the text's 2 MB-aligned range to hold
// no other segment (the link flags arrange that); otherwise nothing is changed.
inline void text() {
    if (!enabled()) return;
    Segs s; dl_iterate_phdr(segs_cb, &s);
    if (!s.thi) return;
    const uintptr_t lo = s.tlo & ~(HP - 1), hi = (s.thi + HP - 1) & ~(HP - 1);
    if (lo < s.prev_end || hi > s.next) { if (verbose()) fprintf(stderr, "hugepages: text range [%lx,%lx) shares its 2 MB range with another segment (prev_end %lx, next %lx); not remapped\n", (unsigned long)s.tlo, (unsigned long)s.thi, (unsigned long)s.prev_end, (unsigned long)s.next); return; }
    const size_t len = hi - lo;
    void* tmp = mmap(nullptr, len + HP, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tmp == MAP_FAILED) return;
    const uintptr_t a = (reinterpret_cast<uintptr_t>(tmp) + HP - 1) & ~(HP - 1);
    madvise(reinterpret_cast<void*>(a), len, MADV_HUGEPAGE);
    std::memcpy(reinterpret_cast<void*>(a + (s.tlo - lo)), reinterpret_cast<const void*>(s.tlo), s.thi - s.tlo);
    if (mprotect(reinterpret_cast<void*>(a), len, PROT_READ | PROT_EXEC) != 0) { munmap(tmp, len + HP); return; }
    void* r = mremap(reinterpret_cast<void*>(a), len, len, MREMAP_MAYMOVE | MREMAP_FIXED, reinterpret_cast<void*>(lo));
    if (r == MAP_FAILED) { munmap(tmp, len + HP); if (verbose()) perror("hugepages: mremap"); return; }
    // release the alignment slack around the (now moved) copy
    if (a > reinterpret_cast<uintptr_t>(tmp)) munmap(tmp, a - reinterpret_cast<uintptr_t>(tmp));
    const uintptr_t tail = a + len, end = reinterpret_cast<uintptr_t>(tmp) + len + HP;
    if (end > tail) munmap(reinterpret_cast<void*>(tail), end - tail);
    if (verbose()) fprintf(stderr, "hugepages: text [%lx,%lx) remapped as [%lx,%lx) with MADV_HUGEPAGE\n", (unsigned long)s.tlo, (unsigned long)s.thi, (unsigned long)lo, (unsigned long)hi);
}

// Construct a T in its own 2 MB-aligned MADV_HUGEPAGE mapping (the object is never destroyed: the runner ends with main).
template <class T> T* make() {
    const size_t len = (sizeof(T) + HP - 1) & ~(HP - 1);
    if (!enabled()) return new T();
    void* tmp = mmap(nullptr, len + HP, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tmp == MAP_FAILED) return new T();
    const uintptr_t a = (reinterpret_cast<uintptr_t>(tmp) + HP - 1) & ~(HP - 1);
    madvise(reinterpret_cast<void*>(a), len, MADV_HUGEPAGE);
    if (verbose()) fprintf(stderr, "hugepages: %zu-byte object at %lx (%zu bytes mapped)\n", sizeof(T), (unsigned long)a, len);
    return new (reinterpret_cast<void*>(a)) T();
}

} // namespace boomcpp::hugepages
