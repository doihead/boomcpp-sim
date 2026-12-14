// Lockstep unit test of fe::RtlBPD (modules/tile.frontend.rtlbpd/rtlbpd.hh) against fe::BPD, with random stimulus.
// Build and run: make rtlbpd_verilate; make rtlbpd_test [RTLBPD_TEST_CYCLES=N] [RTLBPD_TEST_SEED=S].
// Valid only for the stock MegaBoomV3Config bank (vsrc/tage), which fe::BPD models.
//
//  * RtlBPD runs in check mode: an fe::BPD steps with the same inputs and the per-bank f1/f2/f3/meta outputs are
//    compared every cycle (RtlBPD::check).  This test also compares what the frontend reads after the half/bank
//    selection: f1/f2/f3[8], f3_meta[2] and f3_pc.
//  * Every 16 cycles, after the posedge, the inputs of both banks are randomized and re-evaluated with the clock held:
//    no output may move (RtlBPD samples the outputs right after the posedge, which needs that).
//  * Requests walk a small program (64 packets, sequential runs with jumps).  The history is a shift register of
//    branch outcomes that follow a per-packet pattern of the recent history, so (pc, history) pairs recur and TAGE
//    tags hit; with random histories TAGE would never provide and its history inputs would go untested.
//  * Updates replay recent predictions: pc, history and meta of a packet whose f3 response was seen, mostly with the
//    pattern's outcome, sometimes with random ones (mispredict / repair / taken / cfi lane).  The meta is the
//    predictor's own, as in the core; arbitrary meta could index fe::BPD's tables out of range.
// Exit 0 = no mismatch and no combinational dependence.
#include "modules/tile.frontend.rtlbpd/rtlbpd.hh"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>
#include <algorithm>

using namespace fe;
static_assert(RtlBPD::can_check, "tests/rtlbpd compares against fe::BPD: build it for the stock bank (RTLBPD_IMPL=tage)");

static bool pred_eq(const Pred& a, const Pred& b) {
    return a.taken == b.taken && a.is_br == b.is_br && a.is_jal == b.is_jal && a.pv == b.pv && a.pc == b.pc;
}

int main(int argc, char** argv) {
    const long cycles = argc > 1 ? atol(argv[1]) : 2000000;
    const unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    rtlbpd::options().check = true;
    auto rp = std::make_unique<RtlBPD>();
    RtlBPD& r = *rp;
    r.init();
    BPD& ref = *r.ref_;
    std::mt19937_64 rng(seed);
    auto rnd = [&](u64 n) { return rng() % n; };
    auto pct = [&](int p) { return (int)rnd(100) < p; };
    // a few hundred packets of code, so the BTB / uBTB / TAGE / loop tables see hits, conflicts and evictions; pc 0 and
    // the last bank of a 64-byte block are included
    auto pc_gen = [&]() -> u64 {
        if (pct(1)) return 2 * rnd(32);
        return (0x80000000ull + 2 * rnd(4096)) & M40;
    };
    // the requests of the last 4 cycles (the f3 response at cycle t is that of the request latched at t - 3)
    struct Req { bool valid; u64 pc; GHist g; bool taken; } req[4] = {};
    // the program: 64 packets in a 4 KiB region; branch outcome = a per-packet function of the last 6 outcomes
    u64 prog[64]; for (auto& p : prog) p = pc_gen();
    auto outcome = [&](u64 pc, u64 h) { const u32 k = (u32)(pc >> 1) * 0x9E3779B1u; return (bool)((k >> ((h & 63) % 29)) & 1); };
    u64 H = 0; int cur = 0;
    // recent predictions, replayed as updates
    struct Seen { u64 pc; GHist g; U128 meta[NBANKS]; u32 br; bool taken; };
    std::vector<Seen> seen(256); size_t n_seen = 0;
    long mism = 0, chk = 0, combdep = 0, probes = 0, f3taken = 0, f2hits = 0, upds = 0, tage_hits = 0;
    for (long t = 0; t < cycles; t++) {
        const bool reset = t < 4 || rnd(50000) == 0;
        // ---- responses of the current state
        r.comb(); r.comb3();   // (check mode: also ref.comb() / ref.comb3() and the per-bank comparison)
        if (t >= 4) {
            ++chk;
            bool bad = r.f3_pc != ref.f3_pc;
            for (int i = 0; i < FW; i++) {
                bad |= !pred_eq(r.f1[i], ref.f1[i]) || !pred_eq(r.f2[i], ref.f2[i]) || !pred_eq(r.f3[i], ref.f3[i]);
                f3taken += r.f3[i].taken; f2hits += r.f2[i].pv;
            }
            for (int b = 0; b < NBANKS; b++) bad |= !(r.f3_meta[b] == ref.f3_meta[b]);
            if (bad && ++mism <= 10) {
                printf("MISMATCH (frontend view) cycle %ld: f3_pc rtl %010llx ref %010llx\n", t, (unsigned long long)r.f3_pc,
                       (unsigned long long)ref.f3_pc);
                for (int i = 0; i < FW; i++)
                    printf("  [%d] f1 %d%d%d%d/%d%d%d%d f2 %d%d%d%d %010llx / %d%d%d%d %010llx f3 %d%d%d%d %010llx / %d%d%d%d %010llx\n", i,
                           r.f1[i].taken, r.f1[i].is_br, r.f1[i].is_jal, r.f1[i].pv, ref.f1[i].taken, ref.f1[i].is_br, ref.f1[i].is_jal, ref.f1[i].pv,
                           r.f2[i].taken, r.f2[i].is_br, r.f2[i].is_jal, r.f2[i].pv, (unsigned long long)r.f2[i].pc,
                           ref.f2[i].taken, ref.f2[i].is_br, ref.f2[i].is_jal, ref.f2[i].pv, (unsigned long long)ref.f2[i].pc,
                           r.f3[i].taken, r.f3[i].is_br, r.f3[i].is_jal, r.f3[i].pv, (unsigned long long)r.f3[i].pc,
                           ref.f3[i].taken, ref.f3[i].is_br, ref.f3[i].is_jal, ref.f3[i].pv, (unsigned long long)ref.f3[i].pc);
            }
            // remember the f3 packet (request of t - 3) for later updates
            const Req& q = req[(t + 1) & 3];
            if (q.valid && !reset) {
                Seen& s = seen[n_seen++ % seen.size()];
                s.pc = q.pc; s.g = q.g; s.br = 0;
                for (int b = 0; b < NBANKS; b++) s.meta[b] = r.f3_meta[b];
                for (int i = 0; i < FW; i++) s.br |= (u32)r.f3[i].is_br << i;
                s.taken = q.taken;
            }
            // TAGE provider hits (bank meta {loop, tage[55:0] at 17, ...}; tage lane w: provided at 40 + 4w + 3)
            for (int b = 0; b < NBANKS; b++) for (int w = 0; w < BW; w++) tage_hits += r.f3_meta[b].slice(60 + 4 * w, 1);
        }
        // ---- inputs of this cycle
        const bool f0v = pct(85);
        cur = pct(80) ? (cur + 1) & 63 : (int)rnd(64);
        const u64 f0pc = pct(2) ? pc_gen() : prog[cur];
        GHist g; g.old = H;
        { const int gs = pct(90) ? 0 : (int)rnd(3); g.nst = gs == 1; g.nsnt = gs == 2; }
        const bool tk = outcome(f0pc, H);
        if (f0v) H = (H << 1) | tk;
        req[t & 3] = Req{ f0v, f0pc, g, tk };
        BpdUpdateFull u;
        u.valid = n_seen > 0 && pct(35);
        if (n_seen) {
            const Seen& s = seen[rnd(std::min(n_seen, seen.size()))];
            u.pc = s.pc; u.ghist = s.g;
            for (int b = 0; b < NBANKS; b++) u.meta[b] = s.meta[b];
            u.br_mask = pct(70) ? s.br : (u32)rnd(256);
            u.cfi_taken = pct(85) ? s.taken : pct(50);
        } else u.cfi_taken = pct(55);
        u.is_mispredict = pct(15); u.is_repair = !u.is_mispredict && pct(5);
        u.btb_mispredicts = pct(90) ? 0 : (u32)rnd(256);
        u.cfi_idx_valid = pct(75); u.cfi_idx = (u32)rnd(8);
        u.cfi_mispredicted = pct(u.is_mispredict ? 80 : 30);   // commit updates carry it too (TAGE allocates on them)
        u.cfi_is_br = pct(65); u.cfi_is_jal = !u.cfi_is_br && pct(50);
        if (u.cfi_is_br && u.cfi_idx_valid) u.br_mask |= 1u << u.cfi_idx;   // predictor.scala:468 assertion
        u.target = pct(70) ? pc_gen() : (rng() & M40);
        upds += u.valid;
        const bool f3_fire = pct(60);
        // ---- clock edge
        r.latch(reset, f0v, f0pc, g, f3_fire, u);
        // ---- no output may depend combinationally on an input
        if (t % 16 == 0) {
            for (int b = 0; b < NBANKS; b++) {
                ++probes;
                Pred s1[BW], s2[BW], s3[BW]; const U128 sm = r.ometa[b];
                for (int w = 0; w < BW; w++) { s1[w] = r.o1[b][w]; s2[w] = r.o2[b][w]; s3[w] = r.o3[b][w]; }
                auto& m = *r.bk[b];
                m.io_f0_valid = rng() & 1; m.io_f0_pc = rng() & M40; m.io_f0_mask = rng() & 15; m.io_f1_ghist = rng();
                m.io_f3_fire = rng() & 1; m.io_update_valid = rng() & 1;
                m.io_update_bits_is_mispredict_update = rng() & 1; m.io_update_bits_is_repair_update = rng() & 1;
                m.io_update_bits_btb_mispredicts = rng() & 15; m.io_update_bits_pc = rng() & M40; m.io_update_bits_br_mask = rng() & 15;
                m.io_update_bits_cfi_idx_valid = rng() & 1; m.io_update_bits_cfi_idx_bits = rng() & 3;
                m.io_update_bits_cfi_taken = rng() & 1; m.io_update_bits_cfi_mispredicted = rng() & 1;
                m.io_update_bits_cfi_is_br = rng() & 1; m.io_update_bits_cfi_is_jal = rng() & 1;
                m.io_update_bits_ghist = rng(); m.io_update_bits_target = rng() & M40;
                U128 rm; rm.lo = rng(); rm.hi = rng() & 0xffffffffffffffull; RtlBPD::from_u128(rm, m.io_update_bits_meta);
                m.eval();   // clock still 1: no edge
                r.sample(b);
                bool moved = !(sm == r.ometa[b]);
                for (int w = 0; w < BW; w++) moved |= !pred_eq(s1[w], r.o1[b][w]) || !pred_eq(s2[w], r.o2[b][w]) || !pred_eq(s3[w], r.o3[b][w]);
                if (moved && ++combdep <= 5) printf("COMB DEPENDENCE: bank %d outputs moved with the clock held (cycle %ld)\n", b, t);
            }
        }
    }
    printf("rtlbpd lockstep (%s): %ld cycles compared, %ld mismatching (frontend view), %llu (per bank); %ld comb probes, "
           "%ld moved; %ld updates, %ld f2 BTB hits, %ld f3 taken lanes, %ld TAGE provider hits (seed %u)\n", RTLBPD_IMPL, chk,
           mism, (unsigned long long)r.n_mism_, probes, combdep, upds, f2hits, f3taken, tage_hits, seed);
    return (mism || r.n_mism_ || combdep) ? 1 : 0;
}
