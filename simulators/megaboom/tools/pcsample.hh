// PC sampler for profiling builds of run_soc (diagnostic only; not part of any contract build):
//   g++ ... -g -include tools/pcsample.hh tools/run_soc_main.cc ...
// Samples the program counter on SIGPROF (every 200 us of CPU time) and writes "count pc" lines, most frequent first,
// to $PCSAMPLE_OUT (default /tmp/pcsample.txt) at exit; resolve with addr2line -e <binary> -i.
#pragma once
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <algorithm>
#include <vector>
#include <cstring>
extern "C" char __executable_start;   // link-time start of the executable: samples are written relative to it (PIE)
namespace pcsample {
static constexpr int BITS = 22; static constexpr uintptr_t MASK = (1u << BITS) - 1;
static uint32_t counts[1u << BITS]; static uintptr_t pc_of[1u << BITS];
static void handler(int, siginfo_t*, void* ucv) {
    uintptr_t pc = (uintptr_t)((ucontext_t*)ucv)->uc_mcontext.gregs[REG_RIP];
    uintptr_t i = (pc >> 1) & MASK; counts[i]++; pc_of[i] = pc;
}
struct Map { uintptr_t lo, hi, off; char name[256]; };
static void dump() {
    std::vector<std::pair<uint32_t, uintptr_t>> v;
    for (uintptr_t i = 0; i <= MASK; ++i) if (counts[i]) v.push_back({counts[i], pc_of[i]});
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<Map> maps; { FILE* m = fopen("/proc/self/maps", "r"); char line[512];
      while (m && fgets(line, sizeof line, m)) { Map mp{}; unsigned long lo, hi, off; char perm[8];
        if (sscanf(line, "%lx-%lx %7s %lx %*s %*s %255s", &lo, &hi, perm, &off, mp.name) >= 4) { mp.lo = lo; mp.hi = hi; mp.off = off; maps.push_back(mp); } }
      if (m) fclose(m); }
    const char* out = getenv("PCSAMPLE_OUT"); FILE* f = fopen(out ? out : "/tmp/pcsample.txt", "w");
    uint64_t tot = 0; for (auto& p : v) tot += p.first;
    fprintf(f, "# total %llu samples\n", (unsigned long long)tot);
    const uintptr_t base = (uintptr_t)&__executable_start;
    for (auto& p : v) {
        const Map* mp = nullptr; for (auto& m : maps) if (p.second >= m.lo && p.second < m.hi) { mp = &m; break; }
        if (mp && strstr(mp->name, "run_soc")) fprintf(f, "%u 0x%llx\n", p.first, (unsigned long long)(p.second - base));
        else fprintf(f, "%u 0x%llx %s+0x%llx\n", p.first, (unsigned long long)(p.second - base), mp ? mp->name : "?", mp ? (unsigned long long)(p.second - mp->lo + mp->off) : 0ull);
    }
    fclose(f);
}
struct Init { Init() {
    struct sigaction sa{}; sa.sa_sigaction = handler; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigaction(SIGPROF, &sa, nullptr);
    struct itimerval tv{}; tv.it_interval.tv_usec = 200; tv.it_value.tv_usec = 200; setitimer(ITIMER_PROF, &tv, nullptr);
    atexit(dump);
} } init_;
}
