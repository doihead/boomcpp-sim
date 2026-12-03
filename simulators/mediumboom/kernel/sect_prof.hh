// rdtsc section profiling of a model's latch (BOOMCPP_TIMING builds only; no-ops otherwise).  The struct must live at
// global scope (module sources are included inside per-module namespaces): tools/run_soc_main.cc includes this header
// first; the modules' includes then only pick up the macros.
#ifdef BOOMCPP_TIMING
#ifndef SECT_PROF_STRUCT
#define SECT_PROF_STRUCT
#include <x86intrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
struct SectProf {
    uint64_t t[64] = {}; const char* name[64] = {}; uint64_t n = 0;
    static SectProf& get() { static SectProf p; return p; }
    static void dump() {
        SectProf& p = get(); if (!p.n) return;
        fprintf(stderr, "  SECT-PROF (%llu cycles)\n", (unsigned long long)p.n);
        for (int i = 0; i < 64; i++) if (p.name[i]) fprintf(stderr, "  SECT-PROF %-28s %8.1f tsc/cycle\n", p.name[i], (double)p.t[i] / p.n);
    }
    SectProf() { atexit(dump); }
};
#endif
#ifndef FE_PROF_BEGIN
#define FE_PROF_BEGIN() uint64_t fe_prof_t0_ = __rdtsc(); (void)fe_prof_t0_
#define FE_PROF_SECT(i, nm) do { uint64_t fe_t1_ = __rdtsc(); ::SectProf& fp_ = ::SectProf::get(); fp_.t[i] += fe_t1_ - fe_prof_t0_; fp_.name[i] = nm; fe_prof_t0_ = fe_t1_; } while (0)
#define FE_PROF_CYCLE() (::SectProf::get().n++)
#endif
#else
#ifndef FE_PROF_BEGIN
#define FE_PROF_BEGIN() do {} while (0)
#define FE_PROF_SECT(i, nm) do {} while (0)
#define FE_PROF_CYCLE() do {} while (0)
#endif
#endif
