// Lockstep unit test of fe::SwBPD (modules/tile.frontend.swbpd/swbpd.hh) against a Verilator build of the
// SwBPDMegaBoomV3Config BranchPredictor module (BranchPredictor.sv and its banks / DPI harnesses), driven by
// random stimulus.  The two sides each have their own copy of btb_sw.cc / predictor_sw.cc: the Verilator side's
// copy is compiled with its symbols renamed (see run.sh).  Every cycle the f2 / f3 responses and f3 pc of the two
// are compared; predicted_pc_bits only when predicted_pc_valid (on a BTB miss the RTL's value is an uninitialized
// DPI output).  Usage: tb <cycles> <seed>.  Exit 0 = no mismatch.
#include "VBranchPredictor.h"
#include "verilated.h"
#include "modules/tile.frontend.swbpd/swbpd.hh"
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace fe;

#define P(i, f) top.io_resp_f2_preds_##i##_##f
#define Q(i, f) top.io_resp_f3_preds_##i##_##f

int main(int argc, char** argv) {
    const long cycles = argc > 1 ? atol(argv[1]) : 1000000;
    const unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    VerilatedContext ctx;
    VBranchPredictor top(&ctx);
    SwBPD sw; sw.init();
    std::mt19937_64 rng(seed);
    auto rnd = [&](u64 n) { return rng() % n; };
    auto pct = [&](int p) { return (int)rnd(100) < p; };
    // a small pc space so that the 256-entry bimodal table and the 32-entry BTB see hits, conflicts and evictions;
    // pc 0 (BTB entry 0 initially holds address 0) and the last bank of a 64-byte block are included
    auto pc_gen = [&]() -> u64 {
        if (pct(1)) return 2 * rnd(8);
        return 0x80000000ull + 2 * rnd(256);
    };
    long mism = 0, chk = 0, f2hits = 0, f3taken = 0;
    top.clock = 0; top.reset = 1; top.eval();
    for (long t = 0; t < cycles; t++) {
        const bool reset = t < 4 || rnd(5000) == 0;
        // ---- inputs of this cycle
        const bool f0v = pct(85);
        const u64 f0pc = pc_gen() & M40;
        GHist g; g.old = rng() & 0xffffffffull;
        const int gs = (int)rnd(3); g.nst = gs == 1; g.nsnt = gs == 2;
        BpdUpdateFull u;
        u.valid = pct(40);
        u.is_mispredict = pct(10); u.is_repair = pct(5);
        u.btb_mispredicts = pct(85) ? 0 : (u32)rnd(256);
        u.pc = pc_gen() & M40;
        u.br_mask = (u32)rnd(256);
        u.cfi_idx_valid = pct(70); u.cfi_idx = (u32)rnd(8);
        u.cfi_taken = pct(50); u.cfi_is_br = pct(60); u.cfi_is_jal = !u.cfi_is_br && pct(50);
        if (u.cfi_is_br && u.cfi_idx_valid) u.br_mask |= 1u << u.cfi_idx;   // predictor.scala:468 assertion
        u.ghist.old = rng() & 0xffffffffull;
        const int us = (int)rnd(3); u.ghist.nst = us == 1; u.ghist.nsnt = us == 2;
        u.target = pct(50) ? pc_gen() : (rng() & M40);
        // ---- compare the responses of the current state
        sw.comb(); sw.comb3();
        if (t >= 4) {
            ++chk;
            struct R { bool taken, is_br, is_jal, pv; u64 pc; } f2r[8] = {
                {P(0, taken), P(0, is_br), P(0, is_jal), P(0, predicted_pc_valid), P(0, predicted_pc_bits)},
                {P(1, taken), P(1, is_br), P(1, is_jal), P(1, predicted_pc_valid), P(1, predicted_pc_bits)},
                {P(2, taken), P(2, is_br), P(2, is_jal), P(2, predicted_pc_valid), P(2, predicted_pc_bits)},
                {P(3, taken), P(3, is_br), P(3, is_jal), P(3, predicted_pc_valid), P(3, predicted_pc_bits)},
                {P(4, taken), P(4, is_br), P(4, is_jal), P(4, predicted_pc_valid), P(4, predicted_pc_bits)},
                {P(5, taken), P(5, is_br), P(5, is_jal), P(5, predicted_pc_valid), P(5, predicted_pc_bits)},
                {P(6, taken), P(6, is_br), P(6, is_jal), P(6, predicted_pc_valid), P(6, predicted_pc_bits)},
                {P(7, taken), P(7, is_br), P(7, is_jal), P(7, predicted_pc_valid), P(7, predicted_pc_bits)}};
            const bool f3r[8][2] = {{Q(0, taken), Q(0, is_br)}, {Q(1, taken), Q(1, is_br)}, {Q(2, taken), Q(2, is_br)},
                                    {Q(3, taken), Q(3, is_br)}, {Q(4, taken), Q(4, is_br)}, {Q(5, taken), Q(5, is_br)},
                                    {Q(6, taken), Q(6, is_br)}, {Q(7, taken), Q(7, is_br)}};
            bool bad = top.io_resp_f3_pc != sw.f3_pc;
            for (int i = 0; i < 8; i++) {
                const Pred& a = sw.f2[i];
                bad |= a.taken != f2r[i].taken || a.is_br != f2r[i].is_br || a.is_jal != f2r[i].is_jal || a.pv != f2r[i].pv ||
                       (a.pv && a.pc != f2r[i].pc);
                const Pred& b = sw.f3[i];
                bad |= b.taken != f3r[i][0] || b.is_br != f3r[i][1] || b.is_jal || b.pv || b.pc;
                bad |= sw.f1[i].taken || sw.f1[i].is_br || sw.f1[i].is_jal || sw.f1[i].pv;
                f2hits += a.pv; f3taken += b.taken;
            }
            if (bad && ++mism <= 10) {
                printf("MISMATCH cycle %ld\n  rtl f3_pc %010llx  sw %010llx\n", t, (unsigned long long)top.io_resp_f3_pc,
                       (unsigned long long)sw.f3_pc);
                for (int i = 0; i < 8; i++)
                    printf("  f2[%d] rtl t%d b%d j%d v%d %010llx  sw t%d b%d j%d v%d %010llx | f3 rtl t%d b%d sw t%d b%d\n", i,
                           f2r[i].taken, f2r[i].is_br, f2r[i].is_jal, f2r[i].pv, (unsigned long long)f2r[i].pc, sw.f2[i].taken,
                           sw.f2[i].is_br, sw.f2[i].is_jal, sw.f2[i].pv, (unsigned long long)sw.f2[i].pc, f3r[i][0], f3r[i][1],
                           sw.f3[i].taken, sw.f3[i].is_br);
            }
        }
        // ---- clock edge
        top.reset = reset;
        top.io_f0_req_valid = f0v; top.io_f0_req_bits_pc = f0pc;
        top.io_f0_req_bits_ghist_old_history = (u32)g.old;
        top.io_f0_req_bits_ghist_new_saw_branch_taken = g.nst; top.io_f0_req_bits_ghist_new_saw_branch_not_taken = g.nsnt;
        top.io_update_valid = u.valid;
        top.io_update_bits_is_mispredict_update = u.is_mispredict; top.io_update_bits_is_repair_update = u.is_repair;
        top.io_update_bits_btb_mispredicts = u.btb_mispredicts; top.io_update_bits_pc = u.pc;
        top.io_update_bits_br_mask = u.br_mask;
        top.io_update_bits_cfi_idx_valid = u.cfi_idx_valid; top.io_update_bits_cfi_idx_bits = u.cfi_idx;
        top.io_update_bits_cfi_taken = u.cfi_taken; top.io_update_bits_cfi_is_br = u.cfi_is_br;
        top.io_update_bits_cfi_is_jal = u.cfi_is_jal;
        top.io_update_bits_ghist_old_history = (u32)u.ghist.old;
        top.io_update_bits_ghist_new_saw_branch_taken = u.ghist.nst;
        top.io_update_bits_ghist_new_saw_branch_not_taken = u.ghist.nsnt;
        top.io_update_bits_target = u.target;
        top.eval();
        top.clock = 1; top.eval();
        top.clock = 0; top.eval();
        sw.latch(reset, f0v, f0pc, g, false, u);
    }
    printf("swbpd lockstep: %ld cycles compared, %ld mismatching; %ld f2 BTB hits, %ld f3 taken lanes (seed %u)\n", chk, mism,
           f2hits, f3taken, seed);
    top.final();
    return mism ? 1 : 0;
}
