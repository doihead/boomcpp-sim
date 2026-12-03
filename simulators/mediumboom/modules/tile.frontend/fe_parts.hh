// ICache, FetchBuffer, FetchTargetQueue.
#pragma once
#include "fe_common.hh"

namespace fe {

// ---------------------------------------------------------------- ICache
// Data arrays: per way, IC_BANKS banks of 64 bits (one bank of 64 bits when unbanked).
// Bank 0 holds the low 64 bits of a row; when the request starts in bank 1, bank 0 reads the next row.
struct ICache {
    static constexpr int RB = IC_ROWBYTES * 8 / 64;    // 64-bit words per row (== IC_BANKS)
    static_assert(RB == IC_BANKS, "icache row = banks x 64 bits");
    static constexpr u32 RMASK = IC_ROWS - 1;
    static constexpr int CNTW = clog2(IC_REFILL) + 0;
    bool s1_valid, s2_valid, s2_hit, invalidated, refill_valid, s2_miss_REG;
    bool s1_bankid, s2_bankid;
    u64 refill_paddr; u32 r_counter;
    u64 vb[IC_WAYS];                 // vb_array: bit (way*IC_SETS + set)
    u64 s2_resp[RB];                 // OR of the hitting ways' registered data rows (bank order)
#ifndef IC_LFSR
#define IC_LFSR LFSR<16, 16, 14, 13, 11>
#endif
    IC_LFSR lfsr;
    u32 tags[IC_SETS][IC_WAYS];
    bool tag_ren; u32 tag_addr;
    u64 data[IC_WAYS][RB][IC_ROWS];
    // data read port registers: identical for every way in the RTL (the same enable and address are driven to all ways;
    // a refill beat never updates them), so kept once
    bool d_ren; u32 d_addr[RB];
    void init() { memset(this, 0, sizeof(*this)); }
    bool vbit(int way, u32 set) const { return (vb[way] >> set) & 1; }
    bool s2_miss() const { return s2_valid && !s2_hit && !s2_miss_REG; }
    bool resp_valid() const { return s2_valid && s2_hit; }
    void resp_data(u64* out) const {   // RB words
        for (int k = 0; k < RB; k++) out[k] = s2_resp[(k + (s2_bankid ? 1 : 0)) % RB];
    }
    bool a_valid(bool s2_kill) const { return s2_miss() && !refill_valid && !s2_kill; }
    u64 a_addr() const { return refill_paddr & ~(u64)(blockBytes - 1); }
    void latch(bool reset, bool req_valid, u64 req_addr, u64 s1_paddr, bool s1_kill, bool s2_kill, bool invalidate,
               bool a_ready, bool d_valid, u32 d_opcode, u32 d_size, const u64* d_data) {
        const int RL = clog2(IC_ROWBYTES);
        const u32 BMASK = (u32)msk(clog2(IC_ROWS));
        bool one_beat = d_valid && (d_opcode & 1);
        bool req_ready = !one_beat;
        bool s0_valid = req_ready && req_valid;
        u32 beats1 = (d_opcode & 1) ? (~(u32)(((0xFFFull << d_size) >> RL) & BMASK) & BMASK) : 0;
        u32 cnt = beats1 & ~((r_counter - 1) & BMASK);
        bool done = one_beat && (r_counter == 1 || beats1 == 0);
        u32 repl = lfsr.s & (IC_WAYS - 1);
        u32 set1 = (u32)bits(s1_paddr, IC_UNTAG - 1, LG_BLOCK);
        u64 tag1 = (s1_paddr >> IC_UNTAG) & msk(IC_TAGW);
        u32 hitm = 0;
        for (int w = 0; w < IC_WAYS; w++) {
            u32 t = (FE_SRAM_HOLD || tag_ren) ? tags[tag_addr][w] : 0;
            hitm |= (u32)(vbit(w, set1) && t == tag1) << w;
        }
        bool any_hit = hitm != 0;
        bool s2m = s2_miss();
        bool fire = a_ready && a_valid(s2_kill);
        // data read outputs (before writes)
        {
            u64 r[RB] = {};
            if (FE_SRAM_HOLD || d_ren)
                for (u32 hm = hitm; hm; hm &= hm - 1) { const int w = __builtin_ctz(hm); for (int k = 0; k < RB; k++) r[k] |= data[w][k][d_addr[k]]; }
            for (int k = 0; k < RB; k++) s2_resp[k] = r[k];
        }
        // SRAM tag
        {
            u32 rset = (u32)bits(refill_paddr, IC_UNTAG - 1, LG_BLOCK);
            u32 addr = done ? rset : (u32)bits(req_addr, IC_UNTAG - 1, LG_BLOCK);
            bool en = (!done && s0_valid) || done;
            if (en && one_beat) tags[addr][repl] = (u32)((refill_paddr >> IC_UNTAG) & msk(IC_TAGW));
            if (!FE_SRAM_HOLD || (en && !one_beat)) tag_addr = addr;
            tag_ren = en && !one_beat;
        }
        {
            u32 waddr = ((u32)bits(refill_paddr, IC_UNTAG - 1, LG_BLOCK) << clog2(IC_REFILL)) | cnt;
            u32 row = (u32)bits(req_addr, IC_UNTAG - 1, RL);
            u32 bk = RB > 1 ? (u32)bit(req_addr, RL - 1) : 0;
            // RTL per way: wen = one_beat && !invalidated && repl == w; en = (!wen && s0_valid) || wen.  s0_valid implies
            // !one_beat (req_ready = !one_beat), so a write (en && one_beat) happens only in way repl when !invalidated,
            // and the read-port update (en && !one_beat) is s0_valid for every way with the same address.
            if (one_beat) { if (!invalidated) for (int k = 0; k < RB; k++) data[repl][k][waddr] = d_data[k]; }
            for (int k = 0; k < RB; k++) {
                u32 raddr = (row + (k < (int)bk ? 1 : 0)) & RMASK;   // bank k < start bank reads the next row
                u32 addr = one_beat ? waddr : raddr;
                if (!FE_SRAM_HOLD || (s0_valid && !one_beat)) d_addr[k] = addr;
            }
            d_ren = s0_valid && !one_beat;
        }
        bool n_inv = refill_valid && (invalidate || invalidated);
        bool n_s2m = refill_valid;
        u32 rset = (u32)bits(refill_paddr, IC_UNTAG - 1, LG_BLOCK);
        if (s1_valid && !(refill_valid || s2m)) refill_paddr = s1_paddr & msk(cfg::paddrBits);
        bool n_s2v = s1_valid && !s1_kill;
        s2_hit = any_hit;
        s2_bankid = s1_bankid; s1_bankid = RB > 1 && bit(req_addr, RL - 1);
        s1_valid = s0_valid; s2_valid = n_s2v;
        if (reset) { refill_valid = false; r_counter = 0; memset(vb, 0, sizeof vb); }
        else {
            bool nrv = !done && (fire || refill_valid);
            if (d_valid) r_counter = r_counter == 0 ? beats1 : ((r_counter - 1) & BMASK);
            if (invalidate) memset(vb, 0, sizeof vb);
            else if (one_beat) {
                if (done && !invalidated) vb[repl] |= 1ull << rset;   // uses old refill_paddr (same cycle)
                else vb[repl] &= ~(1ull << rset);
            }
            refill_valid = nrv;
        }
        invalidated = n_inv; s2_miss_REG = n_s2m;
        if (reset) lfsr.reset(); else if (fire) lfsr.step();
    }
};

// ---------------------------------------------------------------- FetchBuffer
// laid out as the 14 consecutive u64 output ports uops_k_bits_inst .. uops_k_bits_debug_fsrc
struct FBUop {
    u64 inst, debug_inst, is_rvc, debug_pc, is_sfb, ftq_idx, edge_inst, pc_lob;
    u64 taken, xcpt_pf, xcpt_ae, bp_debug, bp_xcpt, fsrc;
};
struct FBEnq {   // edge_inst / insts / exp_insts point at the frontend's F4 register arrays (NBANKS / FW / FW entries)
    bool valid; u64 pc; const bool* edge_inst; const u32* insts; const u32* exp_insts; u32 shadowed; bool cfi_valid; u32 cfi_idx;
    u32 ftq_idx; u32 mask; bool xcpt_pf, xcpt_ae; u32 fsrc;
};
struct FetchBuffer {
    typedef u64 TailT;                // one-hot over FB_N entries
    FBUop ram[FB_N];
    u32 head; TailT tail; bool maybe_full;
    static constexpr TailT TMASK = FB_N >= 64 ? ~0ull : ((1ull << FB_N) - 1);
    void init() { memset(this, 0, sizeof(*this)); }
    static TailT rotl(TailT x, int k) { return k == 0 ? x : (((x << k) | (x >> (FB_N - k))) & TMASK); }
    static u32 row_bits(TailT x) {    // bits at i % CW == 0
        u32 r = 0;
        for (int j = 0; j < FB_ROWS; j++) r |= (u32)((x >> (j * CW)) & 1) << j;
        return r;
    }
    bool enq_ready() const {
        if (head && !(head & (head - 1)) && tail && !(tail & (tail - 1))) {   // one-hot head row / tail slot
            u32 d = ((u32)__builtin_ctz(head) * CW - (u32)__builtin_ctzll(tail)) & (u32)(FB_N - 1);
            if (d == 0) return !maybe_full;
            return d >= (u32)FW;
        }
        u32 mh = 0;
        for (int k = 1; k < FW; k++) mh |= row_bits(rotl(tail, k)) & head;
        bool at_head = (row_bits(tail) & head) != 0;
        return !((at_head && maybe_full) || mh != 0);
    }
    u32 slot_hit() const {
        if (head && !(head & (head - 1))) {
            u32 t = (u32)((tail >> (__builtin_ctz(head) * CW)) & msk(CW));
            return maybe_full ? (t & ~1u) : t;
        }
        u32 s = 0;
        for (int j = 0; j < FB_ROWS; j++) if ((head >> j) & 1) {
            u32 t = (u32)((tail >> (j * CW)) & msk(CW));
            if (maybe_full) t &= ~1u;
            s |= t;
        }
        return s;
    }
    u32 deq_valids() const {
        u32 s = slot_hit(), mu = 0, acc = 0;
        for (int k = 0; k < CW; k++) { acc |= (s >> k) & 1; mu |= acc << k; }
        return ~mu & (u32)msk(CW);
    }
    void deq_uop(int k, FBUop& o) const {
        if (head && !(head & (head - 1))) { o = ram[CW * __builtin_ctz(head) + k]; return; }
        memset(&o, 0, sizeof o);
        for (int r = 0; r < FB_ROWS; r++) if ((head >> r) & 1) {
            const u64* u = &ram[CW * r + k].inst; u64* d = &o.inst;
            for (int f = 0; f < 14; f++) d[f] |= u[f];
        }
    }
    void latch(bool reset, const FBEnq& e, bool deq_ready, bool clear) {
        bool do_enq = enq_ready();
        bool do_deq = deq_ready && slot_hit() == 0;
        TailT idx = tail; bool anym = false;
        u64 apc = bank_align(e.pc);
        for (int i = 0; i < FW; i++) {
            bool m = e.valid && ((e.mask >> i) & 1);
            if (m) {
                anym = true;
                if (do_enq && idx) {
                    int j = __builtin_ctzll(idx);
                    FBUop& u = ram[j];
                    u64 pc = (apc + 2 * i) & M40;
                    u.edge_inst = false; u.debug_pc = pc; u.pc_lob = pc & 63;
                    u.is_sfb = (e.shadowed >> i) & 1;
                    if (i % BW == 0 && e.edge_inst[i / BW]) {
                        u64 bpc = apc + (u64)(i / BW) * bankBytes;
                        u.debug_pc = (bpc - 2) & M40; u.pc_lob = bpc & 63; u.edge_inst = true;
                    }
                    u.ftq_idx = e.ftq_idx; u.inst = e.exp_insts[i]; u.debug_inst = e.insts[i];
                    u.is_rvc = (e.insts[i] & 3) != 3;
                    u.taken = e.cfi_idx == (u32)i && e.cfi_valid;
                    u.xcpt_pf = e.xcpt_pf; u.xcpt_ae = e.xcpt_ae; u.bp_debug = false; u.bp_xcpt = false; u.fsrc = e.fsrc;
                }
                idx = rotl(idx, 1);
            }
        }
        if (do_enq) { tail = idx; if (anym) maybe_full = true; }
        if (do_deq) { head = ((head << 1) | (head >> (FB_ROWS - 1))) & (u32)msk(FB_ROWS); maybe_full = false; }
        if (clear || reset) { head = 1; tail = 1; maybe_full = false; }
    }
};

// ---------------------------------------------------------------- FTQ
struct FTQEntry {
    bool cfi_idx_valid; u32 cfi_idx; bool cfi_taken, cfi_mispredicted; u32 cfi_type, br_mask;
    bool cfi_is_call, cfi_is_ret; u64 ras_top; u32 ras_idx; bool start_bank;
};
struct FTQEnq {   // meta points at the frontend's F4 meta array (NBANKS entries)
    bool valid; u64 pc; bool cfi_idx_valid; u32 cfi_idx, cfi_type; bool cfi_is_call, cfi_is_ret; u64 ras_top;
    u32 mask, br_mask; GHist ghist; const U128* meta;
};
struct FTQMeta { U128 m[NBANKS]; };
struct FTQ {
    static constexpr u32 IM = (1u << FTQ_W) - 1;
    static u32 winc(u32 x) { return x == (u32)(FTQ_N - 1) ? 0 : (x + 1) & IM; }   // WrapInc
    static u32 ix(u32 x) { return x < (u32)FTQ_N ? x : 0; }                         // out-of-range Vec reads see entry 0
    // bpd_target <= pcs(WrapInc(bpd_idx, ftqSz)).  With a power-of-two ftqSz WrapInc is a plain +1 that firtool inlines
    // into the array index (pcs[bpd_idx + 1]); the simulated RTL does not wrap it there, so the last entry reads past the
    // array and gets 0.  Otherwise WrapInc is a mux and wraps to entry 0.
    u64 target_pc(u32 x) const {
        if ((FTQ_N & (FTQ_N - 1)) == 0) return x + 1 < (u32)FTQ_N ? pcs[x + 1] : 0;
        return pcs[ix(winc(x))];
    }
    u32 bpd_ptr, deq_ptr, enq_ptr;
    u64 pcs[FTQ_N]; FTQEntry ram[FTQ_N];
    FTQMeta meta[FTQ_N]; GHist gh[FTQ_N];
    RdPort meta_rd, gh0_rd, gh1_rd;
    GHist prev_g; u64 prev_pc;
    bool pe_cfi_valid; u32 pe_cfi_idx; bool pe_taken; u32 pe_br_mask; bool pe_call, pe_ret;
    bool first_empty, ras_update_REG; u64 ras_update_pc_REG; u32 ras_update_idx_REG;
    bool M, R; u32 RI, EI; u64 RPC;
    bool be_cfi_valid; u32 be_cfi_idx; bool be_taken, be_mispred; u32 be_type, be_br_mask;
    u64 bpd_pc, bpd_target;
    bool REG; u32 repair_idx_REG, end_idx_REG; bool REG_1, dcu_REG, REG_2, bv_REG, ism_REG, isr_REG, enq_ready_REG, REG_3;
    bool peR_cfi_valid; u32 peR_cfi_idx; bool peR_taken; u32 peR_br_mask; bool peR_call, peR_ret; u32 REG_4;
    FTQEntry ramR;
    bool g0_cfi_valid; u32 g0_cfi_idx, g0_ras_idx; bool g0_start_bank; u64 g0_pc, g0_next_pc; bool g0_next_val; u64 g0_com_pc;
    u32 g1_cfi_idx, g1_br_mask; bool g1_call, g1_ret, g1_start_bank; u64 g1_pc;
    u64 dbg_pc[CW];
    void init() { memset(this, 0, sizeof(*this)); }
    GHist gh_rd(const RdPort& p) const { if (p.on() && p.addr_d < (u32)FTQ_N) return gh[p.addr_d]; return GHist(); }
    const U128* meta_out() const {
        static const FTQMeta zero = {};
        return (meta_rd.on() && meta_rd.addr_d < (u32)FTQ_N) ? meta[meta_rd.addr_d].m : zero.m;
    }
    bool upd_valid() const {
        return REG_2 && !first_empty && (be_cfi_valid || be_br_mask != 0) && !(bv_REG && bpd_pc == RPC);
    }
    void latch(bool reset, const FTQEnq& e, bool deq_valid, u32 deq_bits, u32 g0_idx, u32 g1_idx, const u32* dbg,
               bool rv, u32 ridx, u32 b2_ftq_idx, u32 b2_pc_lob, bool b2_mispredict, bool b2_taken) {
        bool do_enq = enq_ready_REG && e.valid;
        u32 enq_old = enq_ptr;
        u32 bpd_idx = rv ? ridx : ((R || M) ? RI : bpd_ptr);
        bool do_commit = !M && !R && bpd_ptr != deq_ptr && enq_ptr != winc(bpd_ptr) && !b2_mispredict && !rv && !dcu_REG;
        GHist gh0 = gh_rd(gh0_rd);
        u32 nbr = e.br_mask & e.mask;
        GHist ug = ghist_update(prev_g, pe_br_mask, pe_taken, (pe_br_mask >> pe_cfi_idx) & 1, pe_cfi_idx, pe_cfi_valid,
                                prev_pc, pe_call, pe_ret);
        GHist ng = e.ghist.cs ? e.ghist : ug;
        const FTQEntry& re = ram[ix(ridx)];   // read before any RAM write below (its scalars are copied out before them)
        FTQEntry rn = re;
        const u32 re_br_mask = re.br_mask, re_ras_idx = re.ras_idx; const u64 re_ras_top = re.ras_top;
        bool G51 = rv && b2_mispredict;
        u32 ncfi = (u32)bits(b2_pc_lob ^ (re.start_bank ? (u32)bankBytes : 0u), FW_LG, 1);
        if (G51) {
            rn.cfi_idx_valid = true; rn.cfi_idx = ncfi; rn.cfi_mispredicted = true; rn.cfi_taken = b2_taken;
            rn.cfi_is_call = re.cfi_is_call && re.cfi_idx == ncfi; rn.cfi_is_ret = re.cfi_is_ret && re.cfi_idx == ncfi;
        }
        // registered reads (pre-write)
        u32 n0 = winc(g0_idx);
        bool next_is_enq = n0 == enq_ptr && do_enq;
        u64 n_g0_next_pc = next_is_enq ? e.pc : pcs[ix(n0)];
        bool n_g0_next_val = n0 != enq_ptr || next_is_enq;
        u64 n_g0_com = pcs[ix(deq_valid ? deq_bits : deq_ptr)];
        u64 n_bpd_pc = pcs[ix(bpd_idx)], n_bpd_target = target_pc(bpd_idx);
        // repair state machine
        bool G45 = R && REG_1;
        bool n_M = !rv && REG;
        bool n_R = !rv && (REG ? R : (M || ((G45 || !(R && ((winc(RI) == EI) || bpd_pc == RPC))) && R)));
        u32 n_RI = rv ? RI : REG ? repair_idx_REG : (M || G45 || R) ? winc(RI) : RI;
        u32 n_EI = (rv || !REG) ? EI : end_idx_REG;
        u64 n_RPC = (rv || REG || M || !G45) ? RPC : bpd_pc;
        bool n_enq_ready = !((winc(winc(enq_ptr)) == bpd_ptr) || (winc(enq_ptr) == bpd_ptr)) || do_commit;
        // ---- registered RAM reads (pre-write values; none of these registers is read again in this latch)
        {
            const FTQEntry& G0 = ram[ix(g0_idx)]; const FTQEntry& G1 = ram[ix(g1_idx)]; const FTQEntry& BE = ram[ix(bpd_idx)];
            be_cfi_valid = BE.cfi_idx_valid; be_cfi_idx = BE.cfi_idx; be_taken = BE.cfi_taken; be_mispred = BE.cfi_mispredicted;
            be_type = BE.cfi_type; be_br_mask = BE.br_mask;
            g0_cfi_valid = G0.cfi_idx_valid; g0_cfi_idx = G0.cfi_idx; g0_ras_idx = G0.ras_idx; g0_start_bank = G0.start_bank; g0_pc = pcs[ix(g0_idx)];
            g0_next_pc = n_g0_next_pc; g0_next_val = n_g0_next_val; g0_com_pc = n_g0_com;
            g1_cfi_idx = G1.cfi_idx; g1_br_mask = G1.br_mask; g1_call = G1.cfi_is_call; g1_ret = G1.cfi_is_ret; g1_start_bank = G1.start_bank; g1_pc = pcs[ix(g1_idx)];
            for (int k = 0; k < CW; k++) dbg_pc[k] = pcs[ix(dbg[k])];
        }
        // ---- writes
        if (do_enq && enq_ptr < (u32)FTQ_N) {
            pcs[enq_ptr] = e.pc;
            FTQEntry& ne = ram[enq_ptr];
            ne.cfi_idx_valid = e.cfi_idx_valid; ne.cfi_idx = e.cfi_idx; ne.cfi_taken = e.cfi_idx_valid; ne.cfi_mispredicted = false;
            ne.cfi_type = e.cfi_type; ne.br_mask = nbr; ne.cfi_is_call = e.cfi_is_call; ne.cfi_is_ret = e.cfi_is_ret;
            ne.ras_top = e.ras_top; ne.ras_idx = e.ghist.ras; ne.start_bank = bank_of(e.pc);
            gh[enq_ptr] = ng; for (int b = 0; b < NBANKS; b++) meta[enq_ptr].m[b] = e.meta[b];
        }
        if (!rv && REG_3 && REG_4 < (u32)FTQ_N) ram[REG_4] = ramR;
        if (rv || !REG_3) {
            if (do_enq) {
                prev_g = ng; prev_pc = e.pc;
                pe_cfi_valid = e.cfi_idx_valid; pe_cfi_idx = e.cfi_idx; pe_taken = e.cfi_idx_valid; pe_br_mask = nbr;
                pe_call = e.cfi_is_call; pe_ret = e.cfi_is_ret;
            }
        } else {
            prev_g = gh0; prev_pc = bpd_pc;
            pe_cfi_valid = peR_cfi_valid; pe_cfi_idx = peR_cfi_idx; pe_taken = peR_taken; pe_br_mask = peR_br_mask;
            pe_call = peR_call; pe_ret = peR_ret;
        }
        meta_rd.read(true, bpd_idx); gh0_rd.read(true, bpd_idx); gh1_rd.read(true, g1_idx);
        // ---- regs
        bool oM = M, oR = R;
        M = n_M; R = n_R; RI = n_RI; EI = n_EI; RPC = n_RPC;
        first_empty = !REG_2 && first_empty;
        if (do_commit) bpd_ptr = winc(bpd_ptr);
        if (deq_valid) deq_ptr = deq_bits & IM;
        if (rv) enq_ptr = winc(ridx); else if (do_enq) enq_ptr = winc(enq_ptr);
        bpd_pc = n_bpd_pc; bpd_target = n_bpd_target;   // read above (prev_pc) before being updated here
        REG_2 = do_commit || oR || oM;
        REG = b2_mispredict; repair_idx_REG = b2_ftq_idx; end_idx_REG = enq_old;
        REG_1 = oM; dcu_REG = rv; bv_REG = oR; ism_REG = oM; isr_REG = oR;
        enq_ready_REG = n_enq_ready; REG_3 = rv;
        peR_cfi_valid = rn.cfi_idx_valid; peR_cfi_idx = rn.cfi_idx; peR_taken = rn.cfi_taken; peR_br_mask = re_br_mask;
        peR_call = rn.cfi_is_call; peR_ret = rn.cfi_is_ret; REG_4 = ridx; ramR = rn;
        ras_update_REG = rv; ras_update_pc_REG = rv ? re_ras_top : 0; ras_update_idx_REG = rv ? re_ras_idx : 0;
        if (reset) {
            bpd_ptr = 0; deq_ptr = 0; enq_ptr = 1; prev_g = GHist(); prev_pc = 0;
            pe_cfi_valid = false; pe_cfi_idx = 0; pe_taken = false; pe_br_mask = 0; pe_call = pe_ret = false;
            first_empty = true; M = false; R = false;
        }
    }
};

} // namespace fe
