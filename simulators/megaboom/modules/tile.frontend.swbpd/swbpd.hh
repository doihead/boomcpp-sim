// SwBPD: the BranchPredictor of SwBPDMegaBoomV3Config (boom.v3.common.WithSWBPD), a drop-in replacement for fe::BPD in
// the BoomFrontend model, selected at compile time with -DBOOMCPP_SWBPD (make run_soc_swbpd).
//
// The RTL predictor is two SwBranchPredictorBanks.  Each bank has bankWidth (4) lanes, and each lane has one
// BTBHarness and one BranchPredictorHarness: DPI blackboxes that call the C functions in btb_sw.cc and
// predictor_sw.cc.  This model links those two files unchanged and calls them exactly as the Verilator-built RTL
// simulator does.
//
//  * The request and update steering of the BranchPredictor top (bank of the first half, valid of the second half,
//    per-bank update slices) is the same as for the baseline banks, see fe::BPD::latch.
//  * Each harness is a register stage.  On a posedge it calls predict_* if req_valid (s1_valid), then update_* if
//    update_valid, into blocking temporaries.  Those temporaries keep their value on a cycle without a request.  The
//    output registers then take the temporaries.  Reset zeroes temporaries and outputs and makes no call.
//  * f2 lane outputs: taken = pred.req_taken; is_br / is_jal = btb.req_is_* & btb.req_target_valid;
//    predicted_pc = btb.req_target_{valid,pc[39:0]}.  f3: taken = is_br = RegNext(pred.req_taken); is_jal,
//    predicted_pc and the f1 responses come from the zero resp_in.  meta is zero (bpdMaxMetaLength = 1, never written).
//  * Only lane 0's BTB harness has an update port (update pc = update.pc + cfi_idx * 2).  Lane w's predictor
//    harness updates pc + 2w when br_mask(w) is set.  Both update only on a commit update: no mispredict, no repair,
//    no btb mispredict in this bank's half.
//  * The C tables are process-global and shared by the harness instances, so the order of the calls within one clock
//    edge can matter.  The bimodal index ip % 256 keeps pc bits [3:1], which are (bank, lane): each predictor
//    instance owns its own entries, so its order relative to the other instances is unobservable.  For the BTB, only
//    lane 0 updates, and an update can insert or (FIFO) evict an entry that another lane's lookup of the same edge
//    would see.  What is observable is therefore: the six lane 1-3 lookups precede both lane-0 blocks, and bank 1's
//    lane-0 block (lookup, then update) precedes bank 0's.  CALL ORDER below is the full order of the Verilator 5 build
//    of SwBPDMegaBoomV3Config (chipyard-bmark generated-src/.../VTestDriver___024root__DepSet_h662e1026__72.cpp,
//    nba_sequent functions called from DepSet_hbb6e3b65__132.cpp).  A standalone Verilator build of the
//    BranchPredictor (tests/swbpd) orders the instances differently, but the same in the observable respects.
//  * On a BTB miss predict_target writes only *valid.  The Verilator DPI wrapper's target / is_br / is_jal outputs
//    are then uninitialized locals.  Here they keep the lane's previous temporaries.  Either way they are masked:
//    is_br / is_jal by valid, and the frontend reads predicted_pc only under predicted_pc.valid.
//  * hist arguments carry the 32-bit (globalHistoryLength = 32) bank histories, zero-extended.  The C code ignores them.
//
// Only one SwBPD may exist per process: the C tables are globals.
//
// With -DBOOMCPP_CBP (make run_soc_cbp) the direction comes from a CBP2025-style predictor instead of
// predictor_sw.cc: the harness lanes of a requested bank predict not-taken here, and the CBP host
// (cbp_host.hh, after the cycle's latch) writes the predictions of the packet it notifies into pr_tmp / pr_reg of
// its lanes.  The BTB harnesses are unchanged.
#pragma once
#include "../tile.frontend/fe_bpd.hh"   // Pred, BpdUpdateFull, U128, bank helpers

// btb_sw.cc / predictor_sw.cc (linked unchanged; signatures as defined there)
extern "C" {
void initialize_branch_predictor();
void predict_branch(unsigned long long ip, unsigned long long hist, unsigned char* pred);
void update_branch(unsigned long long ip, unsigned long long hist, unsigned char taken);
void initialize_btb();
void predict_target(unsigned long long ip, unsigned long long hist, unsigned char* valid, unsigned long long* target,
                    unsigned char* is_br, unsigned char* is_jal);
void update_btb(unsigned long long ip, unsigned long long hist, unsigned long long target, unsigned char is_br,
                unsigned char is_jal);
}

namespace fe {

static_assert(NBANKS == 2 && BW == 4, "SwBPD: CALL ORDER is that of the 2-bank, 4-lane SwBPDMegaBoomV3Config build");
static_assert(cfg::globalHistoryLength == 32, "SwBPD: WithSWBPD sets globalHistoryLength = 32 (build with -DBOOMCPP_SWBPD)");

struct SwBPD {
    struct Btb { u64 target; bool valid, is_br, is_jal; };
    struct Bank {
        bool s1_valid = 0; u64 s1_pc = 0;   // SwBranchPredictorBank s1 registers (no reset)
        u64 f1_hist = 0;                    // BranchPredictor's io_f1_ghist registers for this bank (no reset)
        Btb btb_tmp[BW] = {}, btb_reg[BW] = {};   // BTBHarness blocking temporaries / output registers
        bool pr_tmp[BW] = {}, pr_reg[BW] = {};    // BranchPredictorHarness blocking temporaries / output registers
        bool f3_taken[BW] = {};                   // RegNext(pred_harness.req_taken) (no reset)
    };
    struct Upd { bool valid; u64 pc; u32 br_mask; bool cfi_idx_valid; u32 cfi_idx; };   // per-bank update after steering
    Bank bk[NBANKS];
    u64 f1_pc = 0, f2_pc = 0, f3_pc = 0;   // io_resp_f{1,2,3}_pc registers (full f0 pc)
    Pred f1[FW], f2[FW], f3[FW]; U128 f3_meta[NBANKS];

    // (bank, lane) per call, in the order the RTL simulator makes them within one posedge.  Each entry is one
    // harness instance's always block: predict (if s1_valid), then update (if its update_valid).
    // tests/swbpd overrides them with the order of its standalone Verilator build of the BranchPredictor.
#ifndef SWBPD_BTB_ORDER
#define SWBPD_BTB_ORDER {{1, 3}, {0, 3}, {1, 2}, {1, 1}, {0, 2}, {0, 1}, {1, 0}, {0, 0}}
#endif
#ifndef SWBPD_PRED_ORDER
#define SWBPD_PRED_ORDER {{1, 3}, {0, 3}, {1, 2}, {1, 1}, {1, 0}, {0, 2}, {0, 1}, {0, 0}}
#endif
    static constexpr int BTB_ORDER[NBANKS * BW][2] = SWBPD_BTB_ORDER;
    static constexpr int PRED_ORDER[NBANKS * BW][2] = SWBPD_PRED_ORDER;
    static constexpr u64 HM = (1ull << cfg::globalHistoryLength) - 1;

    void init() {
        for (auto& b : bk) b = Bank();
        f1_pc = f2_pc = f3_pc = 0;
        for (int i = 0; i < FW; i++) f1[i] = f2[i] = f3[i] = Pred();   // f1 stays zero: no bank drives resp.f1
        for (auto& m : f3_meta) m = U128();
#ifndef BOOMCPP_CBP
        initialize_branch_predictor();   // the harnesses' initial blocks
#endif
        initialize_btb();
    }
    static int phys(u64 pc, int h) { return (int)(bank_of(pc) ^ (u32)h); }
    void comb() {
        for (int h = 0; h < NBANKS; h++) {
            const Bank& b = bk[phys(f2_pc, h)];
            for (int w = 0; w < BW; w++) {
                const Btb& t = b.btb_reg[w];
                Pred& p = f2[h * BW + w];
                p.taken = b.pr_reg[w]; p.is_br = t.is_br && t.valid; p.is_jal = t.is_jal && t.valid; p.pv = t.valid;
                p.pc = t.target & M40;
            }
        }
    }
    void comb3() {
        for (int h = 0; h < NBANKS; h++) {
            const Bank& b = bk[phys(f3_pc, h)];
            for (int w = 0; w < BW; w++) { Pred& p = f3[h * BW + w]; p = Pred(); p.taken = p.is_br = b.f3_taken[w]; }
        }
    }
    void latch(bool reset, bool f0_valid, u64 f0_pc, const GHist& f0_ghist, bool /*f3_fire*/, const BpdUpdateFull& u) {
        f0_pc &= M40;
        // ---- per-bank update (BranchPredictor top steering, as fe::BPD::latch) and the harness update enables
        Upd bu[NBANKS] = {};
        bool commit[NBANKS] = {};
        u64 uhist[NBANKS] = {};
        if (u.valid) {
            const int b = (int)bank_of(u.pc);
            const u64 ua = bank_align(u.pc & M40);
            for (int h = 0; h < NBANKS; h++) {
                const int pb = b ^ h;
                Upd& x = bu[pb];
                x.br_mask = (u.br_mask >> (h * BW)) & (u32)msk(BW);
                x.cfi_idx = u.cfi_idx & (BW - 1);
                const u32 btbm = (u.btb_mispredicts >> (h * BW)) & (u32)msk(BW);
                if (h == 0) { x.valid = true; x.pc = ua; x.cfi_idx_valid = u.cfi_idx_valid && u.cfi_idx < (u32)BW; }
                else {
                    x.valid = (b == 0 || !is_last_bank(u.pc)) && (!u.cfi_idx_valid || u.cfi_idx >= (u32)BW);
                    x.pc = (ua + bankBytes) & M40;
                    x.cfi_idx_valid = u.cfi_idx_valid && u.cfi_idx >= (u32)BW;
                }
                commit[pb] = x.valid && !u.is_mispredict && !u.is_repair && btbm == 0;
                uhist[pb] = ghist_hist(u.ghist, h) & HM;
            }
        }
        // ---- harness always blocks, in the RTL simulator's order (reads the s1 registers before they latch)
        for (const auto& o : BTB_ORDER) {
            Bank& k = bk[o[0]]; const int w = o[1];
            Btb& t = k.btb_tmp[w];
            if (reset) { t = Btb(); k.btb_reg[w] = Btb(); continue; }
            if (k.s1_valid) {
                unsigned char v = 0, br = t.is_br, jal = t.is_jal; unsigned long long tg = t.target;
                predict_target((bank_align(k.s1_pc) + 2 * w) & M40, k.f1_hist, &v, &tg, &br, &jal);
                t.valid = v & 1; t.target = tg; t.is_br = br & 1; t.is_jal = jal & 1;
            }
            const Upd& x = bu[o[0]];
            if (w == 0 && commit[o[0]] && x.cfi_idx_valid)
                update_btb((x.pc + 2 * x.cfi_idx) & M40, uhist[o[0]], u.target & M40, u.cfi_is_br, u.cfi_is_jal);
            k.btb_reg[w] = t;
        }
        bool pr_prev[NBANKS][BW];
        for (int b = 0; b < NBANKS; b++) for (int w = 0; w < BW; w++) pr_prev[b][w] = bk[b].pr_reg[w];
        for (const auto& o : PRED_ORDER) {
            Bank& k = bk[o[0]]; const int w = o[1];
            if (reset) { k.pr_tmp[w] = k.pr_reg[w] = false; continue; }
            if (k.s1_valid) {
#ifdef BOOMCPP_CBP
                k.pr_tmp[w] = false;   // run_soc_cbp: the CBP host writes the lanes of the packet it predicts (cbp_host.hh)
#else
                unsigned char p = k.pr_tmp[w];
                predict_branch((bank_align(k.s1_pc) + 2 * w) & M40, k.f1_hist, &p);
                k.pr_tmp[w] = p & 1;
#endif
            }
#ifndef BOOMCPP_CBP   // a CBP predictor trains from its own execute / commit notifications
            const Upd& x = bu[o[0]];
            if (commit[o[0]] && ((x.br_mask >> w) & 1))
                update_branch((x.pc + 2 * w) & M40, uhist[o[0]], x.cfi_idx == (u32)w && x.cfi_idx_valid && u.cfi_taken);
#endif
            k.pr_reg[w] = k.pr_tmp[w];
        }
        // ---- registers without reset: f3 taken, s1 request, f1 histories, response pcs
        for (int b = 0; b < NBANKS; b++) for (int w = 0; w < BW; w++) bk[b].f3_taken[w] = pr_prev[b][w];
        const int fb = (int)bank_of(f0_pc);
        const u64 aligned = bank_align(f0_pc);
        bk[fb].s1_valid = f0_valid; bk[fb].s1_pc = aligned; bk[fb].f1_hist = ghist_hist(f0_ghist, 0) & HM;
        bk[fb ^ 1].s1_valid = f0_valid && (fb == 0 || !is_last_bank(f0_pc));
        bk[fb ^ 1].s1_pc = (aligned + bankBytes) & M40; bk[fb ^ 1].f1_hist = ghist_hist(f0_ghist, 1) & HM;
        f3_pc = f2_pc; f2_pc = f1_pc; f1_pc = f0_pc;
    }
};

} // namespace fe
