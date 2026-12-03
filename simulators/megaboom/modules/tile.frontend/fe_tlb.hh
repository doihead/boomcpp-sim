// rocket ITLB (Sv39, no hypervisor; 1 set x 8 sectored entries x 4 sectors, 4 superpage
// entries, 1 special entry) + PMPChecker (lgMaxSize 3, granularity 4) + PMA (x only).
#pragma once
#include "fe_common.hh"

namespace fe {

struct PMPIn { u32 cfg_l, cfg_a, cfg_x, cfg_w, cfg_r; u64 addr, mask; };

// PMA executable + legal check on a physical address (40-bit view: ppn = addr[39:12])
static inline bool pma_x(u64 paddr) {
    u64 p = (paddr >> 12) & ((1ull << 28) - 1);
    auto B = [&](int hi, int lo) { return bits(p, hi, lo); };
    bool legal = p == 0 || p == 1 || p == 3 || (B(27, 5) == 0 && B(4, 4)) || p == 0x100 || p == 0x110 ||
                 B(27, 4) == 0x200 || p == 0x2010 || B(27, 4) == 0x800 || (B(27, 16) == 0 && B(15, 14) == 3) ||
                 p == 0x10020 || p == 0x10030 || B(27, 19) == 1 || B(27, 20) == 1 || B(27, 21) == 1 ||
                 B(27, 22) == 1 || B(27, 23) == 1 || B(27, 19) == 0x20;
    u64 hi6 = B(24, 19);
    bool x = (hi6 == 0 && B(16, 13) == 0 && B(8, 8) == 0 && B(4, 4) == 0 && B(1, 0) == 0) ||
             (hi6 == 0 && B(16, 13) == 0 && B(8, 8) == 0 && B(4, 4) == 0 && B(1, 0) == 3) ||
             (hi6 == 0 && B(16, 13) == 0 && B(8, 8) == 0 && B(4, 4) == 1) ||
             (hi6 == 0 && B(16, 16) == 0 && (B(15, 13) ^ 4) == 0 && B(8, 8) == 0 && B(4, 4) == 0) ||
             (B(24, 20) == 0 && B(19, 19) == 1) || (B(24, 21) == 0 && B(20, 20) == 1) || (B(24, 22) == 0 && B(21, 21) == 1) ||
             (B(24, 23) == 0 && B(22, 22) == 1) || (B(24, 24) == 0 && B(23, 23) == 1) || hi6 == 0x20;
    return legal && x;
}

// PMPChecker x permission. addr: paddr (37 bits), size = lgMaxSize = log2(fetchBytes).
static inline bool pmp_x(const PMPIn* pmp, u32 prv, u64 addr, bool all_off) {
    bool deflt = (prv & 3) > 1;
    if (all_off) return deflt;
    const u64 PM = msk(37);
    addr &= PM;
    const u32 lgMax = LG_FETCH;   // TLB lgMaxSize = log2(fetchBytes)
    const u64 lsbMask = msk(LG_FETCH);   // UIntToOH1(size=lgMax, lgMax)
    bool res_x = deflt;      // pmp0
    // fold from pmp7 down to pmp0: lowest index hit wins
    for (int i = 7; i >= 0; i--) {
        const PMPIn& c = pmp[i];
        u64 comp = (c.addr << 2) & PM & ~3ull;
        u64 pcomp = i == 0 ? 0 : ((pmp[i - 1].addr << 2) & PM & ~3ull);
        bool napot = (c.cfg_a >> 1) & 1, tor = c.cfg_a & 1;
        // pow2Match
        u64 lsbm = c.mask | lsbMask;
        bool msbMatch = (((addr >> lgMax) ^ (comp >> lgMax)) & ~(c.mask >> lgMax) & (PM >> lgMax)) == 0;
        bool lsbMatch = (((addr ^ comp) & ~lsbm) & lsbMask) == 0;
        bool pow2 = msbMatch && lsbMatch;
        auto boundMatch = [&](u64 cmpd, u64 lm) {
            bool msbsLess = (addr >> lgMax) < (cmpd >> lgMax);
            bool msbsEq = ((addr >> lgMax) ^ (cmpd >> lgMax)) == 0;
            bool lsbsLess = ((addr & lsbMask) | lm) < (cmpd & lsbMask);
            return msbsLess || (msbsEq && lsbsLess);
        };
        bool lower = !boundMatch(pcomp, lsbMask);
        bool upper = boundMatch(comp, 0);
        bool hit = napot ? pow2 : (tor && lower && upper);
        bool straddleLo = ((addr >> lgMax) ^ (pcomp >> lgMax)) == 0 && ((pcomp & lsbMask) & ~(addr & lsbMask)) != 0;
        bool straddleHi = ((addr >> lgMax) ^ (comp >> lgMax)) == 0 && ((comp & lsbMask) & ((addr & lsbMask) | lsbMask)) != 0;
        bool rangeAligned = !(straddleLo || straddleHi);
        bool pow2Aligned = (lsbMask & ~(c.mask & lsbMask)) == 0;
        bool aligned = napot ? pow2Aligned : rangeAligned;
        bool ignore = deflt && !c.cfg_l;
        bool cx = aligned && (c.cfg_x || ignore);
        if (hit) res_x = cx;
    }
    return res_x;
}

struct TLBData { u64 ppn; bool u, g, ae_ptw, ae_final, pf, gf, sx, px, frag; };
struct TLBEnt {
    u64 tag_vpn; bool tag_v; u32 level; bool valid[4]; TLBData data[4];
};

struct PtwResp {
    bool valid, ae_ptw, ae_final, pf, gf, hr, hw, hx; u64 pte_ppn; bool d, a, g, u, x, w, r, v; u32 level; bool homogeneous;
};

struct ITLB {
    TLBEnt sec[8], sup[4], spc;
    u32 state;   // 0 ready 1 request 2 wait 3 wait_invalidate
    u64 r_refill_tag; u32 r_sup_repl, r_sec_repl; bool r_sec_hit_v; u32 r_sec_hit; bool r_sup_hit_v; u32 r_sup_hit;
    bool r_need_gpa, r_gpa_valid; u64 r_gpa_vpn;
    u32 plru8, plru4;
    void init() { memset(this, 0, sizeof(*this)); px_key = ~0ull; }

    static bool sec_tag_match(const TLBEnt& e, u64 vpn) { return ((e.tag_vpn ^ vpn) >> 2) == 0 && !e.tag_v; }
    static bool sec_hit(const TLBEnt& e, u64 vpn) { return e.valid[vpn & 3] && sec_tag_match(e, vpn); }
    static bool sec_sector_hit(const TLBEnt& e, u64 vpn) { return (e.valid[0] || e.valid[1] || e.valid[2] || e.valid[3]) && sec_tag_match(e, vpn); }
    static bool sp_hit(const TLBEnt& e, u64 vpn, bool superpageOnly) {
        bool m = e.valid[0] && !e.tag_v;
        for (int j = 0; j < 3; j++) {
            int base = (2 - j) * 9;
            bool ignore = e.level < (u32)j || (superpageOnly && j == 2);
            m = m && (ignore || (((e.tag_vpn ^ vpn) >> base) & 0x1FF) == 0);
        }
        return m;
    }
    static u64 sp_ppn(const TLBEnt& e, u64 vpn, const TLBData& d, bool superpageOnly) {
        u64 res = d.ppn >> 18;
        for (int j = 1; j < 3; j++) {
            bool ignore = e.level < (u32)j || (superpageOnly && j == 2);
            int hi = 27 - j * 9;
            u64 seg = (((ignore ? vpn : 0) | d.ppn) >> (hi - 9)) & 0x1FF;
            res = (res << 9) | seg;
        }
        return res;
    }
    // PseudoLRU helpers
    static u32 plru_next(u32 st, u32 touch, int n) {
        if (n == 2) return (~touch) & 1;
        int rn = n / 2;
        int lb = 0; while ((1 << lb) < n) lb++;
        bool set_left_older = !((touch >> (lb - 1)) & 1);
        u32 left = (st >> (rn - 1)) & ((1u << (n - rn - 1)) - 1);
        u32 right = st & ((1u << (rn - 1)) - 1);
        u32 nl = set_left_older ? left : plru_next(left, touch & ((1u << (lb - 1)) - 1), n - rn);
        u32 nr = set_left_older ? plru_next(right, touch & ((1u << (lb - 1)) - 1), rn) : right;
        return ((set_left_older ? 1u : 0u) << (n - 2)) | (nl << (rn - 1)) | nr;
    }
    static u32 plru_way(u32 st, int n) {
        if (n == 2) return st & 1;
        int rn = n / 2;
        int lb = 0; while ((1 << lb) < n) lb++;
        bool left_older = (st >> (n - 2)) & 1;
        u32 left = (st >> (rn - 1)) & ((1u << (n - rn - 1)) - 1);
        u32 right = st & ((1u << (rn - 1)) - 1);
        return ((left_older ? 1u : 0u) << (lb - 1)) | (left_older ? plru_way(left, n - rn) : plru_way(right, rn));
    }

    struct Resp { bool miss, pf, ae; u64 paddr; };
    mutable u64 px_key = ~0ull; mutable bool px_val = false;   // memo of the PMA/PMP x check (pure function)
    // combinational response + (optionally) next-state
    Resp resp(u64 vaddr, u32 prv, bool debug, u32 ptbr_mode, const PMPIn* pmp, bool pmp_off, const PtwResp& pr) const {
        Resp r;
        u64 vpn = (vaddr >> 12) & msk(27);
        bool stage1_en = (ptbr_mode >> 3) & 1;
        bool vm = stage1_en && (prv <= 1);
        bool do_refill = pr.valid;
        u64 mpu_ppn;
        if (do_refill) mpu_ppn = pr.pte_ppn & msk(25);
        else if (vm) mpu_ppn = sp_ppn(spc, vpn, spc.data[0], false);
        else mpu_ppn = (vaddr >> 12) & msk(28);
        u64 mpu_pa = (mpu_ppn << 12) | (vaddr & 0xFFF);
        u32 mpu_priv = do_refill ? 1 : ((debug ? 4u : 0u) | (prv & 3));
        bool prot_x;
        u64 key = ((mpu_pa >> 12) << 4) | mpu_priv;
        if (pmp_off && key == px_key) prot_x = px_val;
        else {
            bool deny = mpu_priv <= 3 && mpu_pa < 0x1000;
            prot_x = pma_x(mpu_pa) && !deny && pmp_x(pmp, mpu_priv & 3, mpu_pa, pmp_off);
            if (pmp_off) { px_key = key; px_val = prot_x; }
        }
        if (!vm) {
            r.miss = do_refill;
            r.paddr = vaddr & msk(37);
            r.pf = false;
            r.ae = !prot_x;
            return r;
        }
        // entries: 0..7 sectored, 8..11 superpage, 12 special
        u32 hits = 0; u64 ppn = 0; bool pf = false, ae = false;
        bool priv_s = prv & 1;
        for (int i = 0; i < 13; i++) {
            const TLBEnt& e = i < 8 ? sec[i] : i < 12 ? sup[i - 8] : spc;
            bool h = i < 8 ? sec_hit(e, vpn) : sp_hit(e, vpn, i < 12);
            const TLBData& d = i < 8 ? e.data[vpn & 3] : e.data[0];
            if (!h) continue;
            hits |= 1u << i;
            ppn |= i < 8 ? (d.ppn & msk(25)) : sp_ppn(e, vpn, d, i < 12);
            bool xok = (priv_s ? !d.u : d.u) && d.sx;
            bool pfi = ((!xok && !d.ae_ptw) || d.pf) && !d.gf;
            bool px = (i < 12 ? d.px : prot_x) && !(d.ae_ptw || d.ae_final);
            pf |= pfi; ae |= !px;
        }
        u64 top = vaddr & (3ull << 38);
        bool bad_va = !(top == 0 || top == (3ull << 38));
        bool tlb_hit = hits != 0;
        bool tlb_miss = !bad_va && !tlb_hit;
        bool multi = __builtin_popcount(hits) >= 2;
        r.miss = do_refill || tlb_miss || multi;
        r.paddr = ((ppn << 12) | (vaddr & 0xFFF)) & msk(37);
        r.pf = bad_va || pf;
        r.ae = ae;
        return r;
    }
    bool ptw_req_valid() const { return state == 1; }

    void latch(bool reset, bool req_valid, u64 vaddr, u32 prv, bool debug, u32 ptbr_mode, const PMPIn* pmp, bool pmp_off,
               const PtwResp& pr, bool sf_valid, bool sf_rs1, bool sf_rs2, bool ptw_req_ready) {
        (void)debug;
        u64 vpn = (vaddr >> 12) & msk(27);
        bool stage1_en = (ptbr_mode >> 3) & 1;
        bool vm = stage1_en && (prv <= 1);
        bool do_refill = pr.valid;
        if (!vm && !do_refill && !sf_valid && !reset && state == 0) return;   // nothing can change
        // ---- everything below reads the pre-update state
        u32 hits = 0, sec_hits = 0, sup_hits = 0;
        for (int i = 0; i < 8; i++) { if (sec_hit(sec[i], vpn)) hits |= 1u << i; if (sec_sector_hit(sec[i], vpn)) sec_hits |= 1u << i; }
        for (int i = 0; i < 4; i++) if (sp_hit(sup[i], vpn, true)) { hits |= 1u << (8 + i); sup_hits |= 1u << i; }
        if (sp_hit(spc, vpn, false)) hits |= 1u << 12;
        if (!vm) hits = 0;
        bool multi = __builtin_popcount(hits) >= 2;
        u64 top = vaddr & (3ull << 38);
        bool bad_va = vm && !(top == 0 || top == (3ull << 38));
        bool tlb_miss = vm && !bad_va && hits == 0;
        bool req_fire = req_valid && state == 0;
        auto ohtou = [](u32 oh) { u32 r = 0; for (int i = 0; i < 8; i++) if ((oh >> i) & 1) r |= i; return r; };
        const u32 o_state = state;
        bool invalidate_refill = o_state == 1 || o_state == 3 || sf_valid;
        u32 sv = 0; for (int i = 0; i < 4; i++) if (sup[i].valid[0]) sv |= 1u << i;
        u32 cv = 0; for (int i = 0; i < 8; i++) if (sec[i].valid[0] | sec[i].valid[1] | sec[i].valid[2] | sec[i].valid[3]) cv |= 1u << i;
        u32 n_sup_repl = sv == 0xF ? plru_way(plru4, 4) : (u32)__builtin_ctz(~sv);
        u32 n_sec_repl = cv == 0xFF ? plru_way(plru8, 8) : (u32)__builtin_ctz(~cv);
        // sfence invalidation masks (conditions on pre-update entries)
        bool sf_sec[8][4] = {}, sf_sup[4] = {}, sf_spc = false;
        if (sf_valid) {
            for (int i = 0; i < 8; i++) {
                const TLBEnt& e = sec[i];
                if (sf_rs1) {
                    if (sec_tag_match(e, vpn)) sf_sec[i][vpn & 3] = true;
                    if (((e.tag_vpn ^ vpn) >> 18) == 0) for (int k = 0; k < 4; k++) if (!e.tag_v && e.data[k].frag) sf_sec[i][k] = true;
                } else for (int k = 0; k < 4; k++) if (!e.tag_v && (sf_rs2 ? !e.data[k].g : true)) sf_sec[i][k] = true;
            }
            for (int i = 0; i < 5; i++) {
                const TLBEnt& e = i < 4 ? sup[i] : spc;
                bool& f = i < 4 ? sf_sup[i] : sf_spc;
                if (sf_rs1) {
                    if (sp_hit(e, vpn, i < 4)) f = true;
                    if (((e.tag_vpn ^ vpn) >> 18) == 0 && !e.tag_v && e.data[0].frag) f = true;
                } else if (!e.tag_v && (sf_rs2 ? !e.data[0].g : true)) f = true;
            }
        }
        // ---- refill
        if (do_refill) {
            TLBData nd;
            nd.ppn = pr.pte_ppn & msk(25);
            nd.u = pr.u; nd.g = pr.g && pr.v; nd.ae_ptw = pr.ae_ptw; nd.ae_final = pr.ae_final; nd.pf = pr.pf; nd.gf = pr.gf;
            bool leaf = pr.v && (pr.r || (pr.x && !pr.w)) && pr.a;
            nd.sx = leaf && pr.x;
            u64 mpu_pa = (nd.ppn << 12) | (vaddr & 0xFFF);
            bool deny = mpu_pa < 0x1000;   // mpu_priv = S on refill
            nd.px = pma_x(mpu_pa) && !deny && pmp_x(pmp, 1, mpu_pa, pmp_off);
            nd.frag = false;
            if (!pr.homogeneous) {
                spc.tag_vpn = r_refill_tag; spc.tag_v = false; spc.level = pr.level & 3; spc.valid[0] = true; spc.data[0] = nd;
            } else if (pr.level < 2) {
                TLBEnt& e = sup[r_sup_repl & 3];
                e.tag_vpn = r_refill_tag; e.tag_v = false; e.level = pr.level & 1; e.valid[0] = true; e.data[0] = nd;
                if (invalidate_refill) e.valid[0] = false;
            } else {
                u32 waddr = r_sec_hit_v ? r_sec_hit : r_sec_repl;
                TLBEnt& e = sec[waddr & 7];
                if (!r_sec_hit_v) for (int k = 0; k < 4; k++) e.valid[k] = false;
                e.tag_vpn = r_refill_tag; e.tag_v = false; e.level = 0;
                e.valid[r_refill_tag & 3] = true; e.data[r_refill_tag & 3] = nd;
                if (invalidate_refill) for (int k = 0; k < 4; k++) e.valid[k] = false;
            }
        }
        // ---- plru
        if (req_valid && vm) {
            if (sec_hits) plru8 = plru_next(plru8, ohtou(sec_hits), 8);
            if (sup_hits) plru4 = plru_next(plru4, ohtou(sup_hits), 4);
        }
        if (o_state == 1 && ptw_req_ready) { r_gpa_valid = false; r_gpa_vpn = r_refill_tag; }
        // ---- state machine
        if (req_fire && tlb_miss) {
            state = 1;
            r_refill_tag = vpn;
            r_need_gpa = hits != 0;
            r_sup_repl = n_sup_repl; r_sec_repl = n_sec_repl;
            r_sec_hit_v = sec_hits != 0; r_sec_hit = ohtou(sec_hits);
            r_sup_hit_v = sup_hits != 0; r_sup_hit = ohtou(sup_hits);
        }
        if (o_state == 1) {
            if (sf_valid) state = 0;
            if (ptw_req_ready) state = sf_valid ? 3 : 2;
        }
        if (o_state == 2 && sf_valid) state = 3;
        if (do_refill) state = 0;
        if (sf_valid) {
            for (int i = 0; i < 8; i++) for (int k = 0; k < 4; k++) if (sf_sec[i][k]) sec[i].valid[k] = false;
            for (int i = 0; i < 4; i++) if (sf_sup[i]) sup[i].valid[0] = false;
            if (sf_spc) spc.valid[0] = false;
        }
        if (multi || reset) {
            for (int i = 0; i < 8; i++) for (int k = 0; k < 4; k++) sec[i].valid[k] = false;
            for (int i = 0; i < 4; i++) sup[i].valid[0] = false;
            spc.valid[0] = false;
        }
        if (reset) { state = 0; plru8 = 0; plru4 = 0; }
    }
};

} // namespace fe
