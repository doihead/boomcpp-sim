#pragma once
#include "kernel/module.hh"
#include "BoomFrontend_ports.hh"
#include "params.hh"
#include "fe_common.hh"
#include "fe_decode.hh"
#include "fe_bpd.hh"
#ifdef BOOMCPP_SWBPD
#include "../tile.frontend.swbpd/swbpd.hh"
#endif
#ifdef BOOMCPP_RTLBPD
#include "../tile.frontend.rtlbpd/rtlbpd.hh"
#endif
#include "fe_parts.hh"
#include "fe_tlb.hh"
#include "kernel/sect_prof.hh"

struct BoomFrontendModel : boomcpp::Module<BoomFrontendPorts> {
    typedef fe::u64 u64; typedef fe::u32 u32;
    static constexpr int FW = fe::FW, NB = fe::NBANKS, BW = fe::BW, CW = fe::CW;
    static constexpr int DW = (FW * 16 + 63) / 64;   // 64-bit words of fetch data
    struct F3Data { u64 pc, data[DW]; u32 mask; bool pf, gf, ae; fe::GHist ghist; u32 fsrc, tsrc; };
    struct F3BData { u64 pc; fe::Pred preds[FW]; fe::U128 meta[NB]; };
    struct F4Data {
        u64 pc; bool edge_inst[NB]; u32 insts[FW], exp_insts[FW]; bool sfbs[FW]; bool cfi_valid; u32 cfi_idx, cfi_type;
        bool cfi_is_call, cfi_is_ret; u64 ras_top; u32 mask, br_mask; fe::GHist ghist; bool xcpt_pf, xcpt_ae;
        fe::U128 meta[NB]; u32 fsrc;
    };
    struct F4CData { u32 btb_mispredicts; u64 pc; fe::GHist ghist; fe::U128 meta[NB]; };
    struct S {
        bool REG;
        u64 s1_vpc; bool s1_valid; fe::GHist s1_ghist; bool s1_is_replay, s1_is_sfence; u32 s1_tsrc;
        bool s1r_pf, s1r_gf, s1r_ae; u64 s1_ppc_REG;
        bool s2_valid; u64 s2_vpc; fe::GHist s2_ghist; u64 s2_ppc; u32 s2_tsrc; bool s2_pf, s2_gf, s2_ae, s2_tlb_miss, s2_is_replay_REG;
        bool tsf_valid, tsf_rs1, tsf_rs2;
        u32 ras_read_idx; bool f3b_REG; u32 f3_prev_half; bool f3_prev_is_half;
        u64 ras[fe::RAS_N]; bool ras_hit_r; u64 ras_waddr_r, ras_rdata_r;
        bool f3_full; F3Data f3d;
        bool f3b_full; F3BData f3bd;
        bool f4_full; F4Data f4d;
        u32 f4c_enq, f4c_deq; bool f4c_mf; F4CData f4cd[2];
    } s;
#ifdef BOOMCPP_SWBPD
    fe::ICache ic; fe::SwBPD bpd; fe::FetchBuffer fb; fe::FTQ ftq; fe::ITLB tlb;   // SwBPDMegaBoomV3Config predictor
#elif defined(BOOMCPP_RTLBPD)
    fe::ICache ic; fe::RtlBPD bpd; fe::FetchBuffer fb; fe::FTQ ftq; fe::ITLB tlb;   // Verilator-built bank RTL (tile.frontend.rtlbpd)
#else
    fe::ICache ic; fe::BPD bpd; fe::FetchBuffer fb; fe::FTQ ftq; fe::ITLB tlb;
#endif
    fe::PMPIn pmp[fe::cfg::nPMPs];
    fe::DecodeCache dcache;   // pure memo (no model state)

    // Input aliasing (modules/tile/gen/split_wiring.py ALIAS, iteration 49): the PTW-fed range (io_ptw_req_ready ..
    // io_ptw_pmp_7_mask) is read through ptw_src_ (PI); the tile points it at the PTW's output struct shifted so that this
    // struct's own offsets land on the PTW's io_requestor_1_* words, and its copy of the range disappears.  Nothing in this
    // model writes the range; pre_snapshot() refreshes ports.in from the alias before a record is packed.
    using In = decltype(BoomFrontendPorts::in);
    static constexpr size_t PTW_RNG_OFF = offsetof(BoomFrontendPorts, in.io_ptw_req_ready) - offsetof(BoomFrontendPorts, in);
    static constexpr size_t PTW_RNG_LEN = offsetof(BoomFrontendPorts, in.io_ptw_pmp_7_mask) + 8 - offsetof(BoomFrontendPorts, in.io_ptw_req_ready);
    const In* ptw_src_ = &ports.in;
#define PI (*ptw_src_)
    void alias_in_ptw(const void* base, size_t doff, size_t n) {
      if (doff != PTW_RNG_OFF || n != PTW_RNG_LEN) { fprintf(stderr, "frontend alias_in_ptw: range mismatch (%zu, %zu)\n", doff, n); abort(); }
      ptw_src_ = static_cast<const In*>(base);
    }
    void pre_snapshot() {
      if (ptw_src_ != &ports.in) std::memcpy(reinterpret_cast<char*>(&ports.in) + PTW_RNG_OFF, reinterpret_cast<const char*>(ptw_src_) + PTW_RNG_OFF, PTW_RNG_LEN);
    }
    void init() override {
        memset((void*)&s, 0, sizeof s);
        ic.init(); bpd.init(); fb.init(); ftq.init(); tlb.init();
    }

    static constexpr int UOP_STRIDE = 15;   // valid + 14 bits fields per fetchpacket lane
    void evaluate() override {
        auto& I = ports.in; auto& O = ports.out;
        typedef decltype(ports.out) OT;
        static_assert(offsetof(OT, io_cpu_fetchpacket_bits_uops_1_valid) - offsetof(OT, io_cpu_fetchpacket_bits_uops_0_valid) == UOP_STRIDE * 8, "uop lane stride");
        static_assert(offsetof(OT, io_cpu_fetchpacket_bits_uops_0_bits_debug_fsrc) - offsetof(OT, io_cpu_fetchpacket_bits_uops_0_bits_inst) == 13 * 8, "uop port layout");
        static_assert(sizeof(fe::FBUop) == 14 * 8, "uop layout");
        static_assert(offsetof(OT, io_cpu_debug_fetch_pc_1) - offsetof(OT, io_cpu_debug_fetch_pc_0) == 8, "debug pc lanes");
        bool s2_is_replay = s.s2_is_replay_REG && s.s2_valid;
        bool s2_xcpt = s.s2_valid && (s.s2_ae || s.s2_pf) && !s2_is_replay;
        bool av = ic.a_valid(s2_xcpt);
        O.auto_icache_master_out_a_valid = av;
        O.auto_icache_master_out_a_bits_address = ic.a_addr();
        u32 dv = fb.deq_valids();
        O.io_cpu_fetchpacket_valid = dv != 0;
        bool rst = I.reset;
        {
            u64* lane = &O.io_cpu_fetchpacket_bits_uops_0_valid;
            u32 h = fb.head;
            bool oh = h && !(h & (h - 1));
            int r = oh ? __builtin_ctz(h) : 0;
            for (int k = 0; k < CW; k++, lane += UOP_STRIDE) {
                lane[0] = !rst && ((dv >> k) & 1);
                if (oh) memcpy(lane + 1, &fb.ram[CW * r + k], sizeof(fe::FBUop));
                else { fe::FBUop u; fb.deq_uop(k, u); memcpy(lane + 1, &u, sizeof(fe::FBUop)); }
            }
        }
        O.io_cpu_get_pc_0_entry_cfi_idx_valid = ftq.g0_cfi_valid;
        O.io_cpu_get_pc_0_entry_cfi_idx_bits = ftq.g0_cfi_idx;
        O.io_cpu_get_pc_0_entry_ras_idx = ftq.g0_ras_idx;
        O.io_cpu_get_pc_0_entry_start_bank = ftq.g0_start_bank;
        O.io_cpu_get_pc_0_pc = ftq.g0_pc;
        O.io_cpu_get_pc_0_com_pc = ftq.g0_com_pc;
        O.io_cpu_get_pc_0_next_val = ftq.g0_next_val;
        O.io_cpu_get_pc_0_next_pc = ftq.g0_next_pc;
        O.io_cpu_get_pc_1_entry_cfi_idx_bits = ftq.g1_cfi_idx;
        O.io_cpu_get_pc_1_entry_br_mask = ftq.g1_br_mask;
        O.io_cpu_get_pc_1_entry_cfi_is_call = ftq.g1_call;
        O.io_cpu_get_pc_1_entry_cfi_is_ret = ftq.g1_ret;
        O.io_cpu_get_pc_1_entry_start_bank = ftq.g1_start_bank;
        fe::GHist g1 = ftq.gh_rd(ftq.gh1_rd);
        O.io_cpu_get_pc_1_ghist_old_history = g1.old;
        O.io_cpu_get_pc_1_ghist_current_saw_branch_not_taken = g1.cs;
        O.io_cpu_get_pc_1_ghist_new_saw_branch_not_taken = g1.nsnt;
        O.io_cpu_get_pc_1_ghist_new_saw_branch_taken = g1.nst;
        O.io_cpu_get_pc_1_ghist_ras_idx = g1.ras;
        O.io_cpu_get_pc_1_pc = ftq.g1_pc;
        for (int k = 0; k < CW; k++) (&O.io_cpu_debug_fetch_pc_0)[k] = ftq.dbg_pc[k];
        O.io_cpu_perf_acquire = I.auto_icache_master_out_a_ready && av;
        O.io_cpu_perf_tlbMiss = PI.io_ptw_req_ready && tlb.ptw_req_valid();
        O.io_cpu_perf_lookups = ic.resp_valid() || ic.s2_miss();
        O.io_cpu_perf_icacheStall = s.s2_valid && !ic.resp_valid() && !s.s2_tlb_miss;
        O.io_cpu_perf_itlbStall = s.s2_valid && s.s2_tlb_miss;
        O.io_ptw_req_valid = tlb.ptw_req_valid();
        O.io_ptw_req_bits_bits_addr = tlb.r_refill_tag;
        O.io_ptw_req_bits_bits_need_gpa = tlb.r_need_gpa;
    }

    // Partial evaluation for the owner's scheduled pass (modules/tile/model.hh eval_pass): the outputs the tile glue
    // (icache A request -> xbar arbiter) and the PTW (ITLB request) read, which are pure functions of this module's
    // state (the same expressions as in evaluate()).  Outputs only: no state, no latch temporaries.  Exactness never
    // depends on it: evaluate() runs later in the same cycle and rewrites every output, and the owner's end-of-pass
    // check compares every child's inputs with those of its last full evaluation.
    void eval_partial(int which) {
        if (which != 0) return;
        auto& O = ports.out;
        bool s2_is_replay = s.s2_is_replay_REG && s.s2_valid;
        bool s2_xcpt = s.s2_valid && (s.s2_ae || s.s2_pf) && !s2_is_replay;
        O.auto_icache_master_out_a_valid = ic.a_valid(s2_xcpt);
        O.auto_icache_master_out_a_bits_address = ic.a_addr();
        O.io_ptw_req_valid = tlb.ptw_req_valid();
        O.io_ptw_req_bits_bits_addr = tlb.r_refill_tag;
        O.io_ptw_req_bits_bits_need_gpa = tlb.r_need_gpa;
    }

    // first-taken-prediction scan of an f1/f2 response
    struct PredSel { int idx; bool do_redir; u32 brs; };
    // Branch-free: the four bools of a Pred are the bytes taken, is_br, is_jal, pv (each 0 or 1; layout pinned in
    // fe_bpd.hh), read as one 32-bit word.  Same result as the sequential scan: the first hit under valid && mask is the
    // lowest set bit of the hit mask, and brs collects every slot with is_br && pv regardless of valid / mask.
    static PredSel scan_preds(const fe::Pred* p, bool valid, u32 mask) {
        static_assert(offsetof(fe::Pred, taken) == 0 && offsetof(fe::Pred, is_br) == 1 && offsetof(fe::Pred, is_jal) == 2 && offsetof(fe::Pred, pv) == 3, "Pred flag bytes");
        u32 hitm = 0, brs = 0;
        for (int i = 0; i < FW; i++) {
            u32 f; memcpy(&f, &p[i], 4);
            u32 pv = (f >> 24) & 1, is_jal = (f >> 16) & 1, is_br = (f >> 8) & 1, taken = f & 1;
            hitm |= (pv & (is_jal | (is_br & taken))) << i;
            brs |= (pv & is_br) << i;
        }
        hitm &= valid ? mask : 0u;
        PredSel r; r.do_redir = hitm != 0; r.idx = r.do_redir ? __builtin_ctz(hitm) : FW - 1; r.brs = brs;
        return r;
    }

    void latch() override {
        using namespace fe;
        auto& I = ports.in;
        bool reset = I.reset;
        bool GEN = s.REG && !reset;
        bool sfence = I.io_cpu_sfence_valid, flush = I.io_cpu_redirect_flush;
        FE_PROF_BEGIN(); FE_PROF_CYCLE();
        // ---- ITLB
        bool pmp_off = true;
        {
            const u64* pin = &PI.io_ptw_pmp_0_cfg_l;   // per entry: l, a, x, w, r, addr, mask
            for (int i = 0; i < cfg::nPMPs; i++) if (pin[7 * i + 1]) { pmp_off = false; break; }
            if (!pmp_off)
                for (int i = 0; i < cfg::nPMPs; i++) {
                    const u64* q = pin + 7 * i;
                    pmp[i].cfg_l = (u32)q[0]; pmp[i].cfg_a = (u32)q[1]; pmp[i].cfg_x = (u32)q[2]; pmp[i].cfg_w = (u32)q[3];
                    pmp[i].cfg_r = (u32)q[4]; pmp[i].addr = q[5]; pmp[i].mask = q[6];
                }
        }
        PtwResp pr;
        pr.valid = PI.io_ptw_resp_valid; pr.ae_ptw = PI.io_ptw_resp_bits_ae_ptw; pr.ae_final = PI.io_ptw_resp_bits_ae_final;
        pr.pf = PI.io_ptw_resp_bits_pf; pr.gf = PI.io_ptw_resp_bits_gf; pr.hr = PI.io_ptw_resp_bits_hr; pr.hw = PI.io_ptw_resp_bits_hw;
        pr.hx = PI.io_ptw_resp_bits_hx; pr.pte_ppn = PI.io_ptw_resp_bits_pte_ppn; pr.d = PI.io_ptw_resp_bits_pte_d; pr.a = PI.io_ptw_resp_bits_pte_a;
        pr.g = PI.io_ptw_resp_bits_pte_g; pr.u = PI.io_ptw_resp_bits_pte_u; pr.x = PI.io_ptw_resp_bits_pte_x; pr.w = PI.io_ptw_resp_bits_pte_w;
        pr.r = PI.io_ptw_resp_bits_pte_r; pr.v = PI.io_ptw_resp_bits_pte_v; pr.level = (u32)PI.io_ptw_resp_bits_level;
        pr.homogeneous = PI.io_ptw_resp_bits_homogeneous;
        u32 prv = (u32)PI.io_ptw_status_prv; bool dbgst = PI.io_ptw_status_debug; u32 ptbr_mode = (u32)PI.io_ptw_ptbr_mode;
        ITLB::Resp tr = tlb.resp(s.s1_vpc, prv, dbgst, ptbr_mode, pmp, pmp_off, pr);
        bool tlb_miss = tr.miss;
        bool s1_tlb_miss = !s.s1_is_replay && tlb_miss;
        bool s1_ae = s.s1_is_replay ? s.s1r_ae : tr.ae;
        bool s1_pf = s.s1_is_replay ? s.s1r_pf : tr.pf;
        u64 s1_ppc = s.s1_is_replay ? s.s1_ppc_REG : tr.paddr;
        FE_PROF_SECT(0, "tlb_resp");
        // ---- BPD outputs
        bpd.comb();
        FE_PROF_SECT(1, "bpd_comb");
        // ---- F1
        u32 f1_mask = fetch_mask(s.s1_vpc);
        PredSel p1 = scan_preds(bpd.f1, s.s1_valid, f1_mask);
        u64 f1_target = p1.do_redir ? bpd.f1[p1.idx].pc : next_fetch(s.s1_vpc);
        GHist f1_ghist = ghist_update(s.s1_ghist, p1.brs & f1_mask, bpd.f1[p1.idx].taken && p1.do_redir, bpd.f1[p1.idx].is_br,
                                      p1.idx, p1.do_redir, s.s1_vpc, false, false);
        bool GEN_5 = s.s1_valid && !s1_tlb_miss;
        // ---- F2
        bool s2_is_replay = s.s2_is_replay_REG && s.s2_valid;
        bool s2_xcpt = s.s2_valid && (s.s2_ae || s.s2_pf) && !s2_is_replay;
        bool ic_rv = ic.resp_valid(); u64 ic_data[ICache::RB]; ic.resp_data(ic_data);
        u32 f2_mask = fetch_mask(s.s2_vpc);
        PredSel p2 = scan_preds(bpd.f2, s.s2_valid, f2_mask);
        u64 f2_target = p2.do_redir ? bpd.f2[p2.idx].pc : next_fetch(s.s2_vpc);
        GHist f2_ghist = ghist_update(s.s2_ghist, p2.brs & f2_mask, bpd.f2[p2.idx].taken && p2.do_redir, bpd.f2[p2.idx].is_br,
                                      p2.idx, p2.do_redir, s.s2_vpc, false, false);
        bool f2_eq = ghist_eq(s.s1_ghist, f2_ghist);
        FE_PROF_SECT(2, "f1f2_scan");
        // ---- queue readiness
        bool f4_clear = sfence || flush;
        bool f4_enq_valid = s.f3_full && !f4_clear;
        const F4Data& F4 = s.f4d;
        bool f4_any_sfb = false; for (int i = 0; i < FW; i++) f4_any_sfb |= F4.sfbs[i];
        bool f4_delay = f4_any_sfb && !F4.cfi_valid && !f4_enq_valid && !F4.xcpt_pf && !F4.xcpt_ae;
        bool fb_ready = fb.enq_ready(); bool ftq_ready = ftq.enq_ready_REG;
        bool f4_deq_ready = fb_ready && ftq_ready && !f4_delay;
        bool f4_enq_ready = !s.f4_full || f4_deq_ready;
        bool f3_enq_ready = !s.f3_full || f4_enq_ready;
        bool GEN_12 = (s.s2_valid && !ic_rv) || (s.s2_valid && ic_rv && !f3_enq_ready);
        bool GEN_13 = s.s2_valid && f3_enq_ready;
        bool GEN_14 = (s.s1_valid && (s.s1_vpc != f2_target || !f2_eq)) || !s.s1_valid;
        bool GEN_16 = GEN_13 && GEN_14;
        // ---- F3
        const F3Data& D = s.f3d;
        bool f3v = s.f3_full;
        bool f3b_enq_valid = s.f3_full && s.f3b_REG;
        bool need_f3 = s.f3_full && (s.f3b_REG || !s.f3b_full);   // bpd f3 outputs consumed only on f3b enqueue / pass-through
        if (need_f3) bpd.comb3();
        FE_PROF_SECT(3, "bpd_comb3");
        const Pred* bq_preds = s.f3b_full ? s.f3bd.preds : bpd.f3;
        const U128* bq_meta = s.f3b_full ? s.f3bd.meta : bpd.f3_meta;
        // f3 predecode results are only consumed when f3 dequeues (GEN_45)
        bool GEN_45 = s.f3_full && f4_enq_ready;
        u64 apc = bank_align(D.pc);
        u32 inst[FW] = {}, exp[FW] = {}; BrSig dec[FW];
        bool edge[NB] = {};
        bool btbm[FW] = {}, sfbs[FW] = {};
        bool any_redir = false; u32 cfi_idx = FW - 1, br_mask = 0, mask_f = 0;
        bool cfi_is_call = false, cfi_is_ret = false, cfi_np4 = false;
        bool bpih = s.f3_prev_is_half; u32 bph = s.f3_prev_half;
        u64 ras_read_addr = s.ras_hit_r ? s.ras_waddr_r : s.ras_rdata_r;
        u64 f3_target = 0; GHist f3_ghist;
        if (GEN_45) {
            auto hw = [&](int k) -> u32 { return k < FW ? (u32)(D.data[k >> 2] >> (16 * (k & 3))) & 0xFFFF : 0; };
            auto isRVC = [](u32 x) { return (x & 3) != 3; };
            bool msk_[FW], redir[FW], np4[FW];
            u32 bmask = bank_mask(D.pc);
            bool found = false;
            u32 last_inst = 0;
            const u64 sfb_lim = is_last_bank(apc) ? (u64)(fetchBytes + bankBytes) : (u64)(2 * fetchBytes);
            for (int b = 0; b < NB; b++) {
                for (int w = 0; w < BW; w++) {
                    int i = b * BW + w;
                    u32 x; u64 ipc = (apc + 2 * i) & M40; bool vld;
                    if (w == 0) {
                        if (bpih) {
                            u32 lo = (b > 0 && ((bmask >> (b - 1)) & 1)) ? last_inst : (s.f3_prev_half & 0xFFFF);
                            x = (hw(i) << 16) | lo; ipc = (ipc - 2) & M40; edge[b] = true;
                        } else x = hw(i) | (hw(i + 1) << 16);
                        vld = true;
                    } else {
                        x = w == BW - 1 ? hw(i) : (hw(i) | (hw(i + 1) << 16));
                        bool prev32 = msk_[i - 1] && !isRVC(inst[i - 1]);
                        if (w == 1) vld = bpih || !prev32;
                        else if (w == BW - 1) vld = !(prev32 || !isRVC(x));
                        else vld = !prev32;
                    }
                    inst[i] = x;
                    dcache.decode(x, ipc, exp[i], dec[i]);
                    msk_[i] = f3v && ((D.mask >> i) & 1) && vld && !found;
                    const Pred& bp = bq_preds[i];
                    redir[i] = msk_[i] && (dec[i].cfi_type == CFI_JAL || dec[i].cfi_type == CFI_JALR || (dec[i].cfi_type == CFI_BR && bp.taken));
                    btbm[i] = dec[i].cfi_type == CFI_JAL && vld && bp.pv && bp.pc != dec[i].target;
                    np4[i] = w == 0 ? (!isRVC(x) && !bpih) : !isRVC(x);
                    u64 offs = ((u64)(i << 1) + dec[i].sfb_bits - ((bpih && w == 0) ? 2 : 0)) & 0x7F;
                    sfbs[i] = msk_[i] && dec[i].sfb_valid && offs <= sfb_lim;
                    found = found || redir[i];
                }
                last_inst = inst[b * BW + BW - 1] & 0xFFFF;
                if ((bmask >> b) & 1) {
                    bpih = !(msk_[b * BW + BW - 2] && !isRVC(inst[b * BW + BW - 2])) && !isRVC(last_inst);
                    bph = last_inst;
                }
            }
            {
                u32 redirm = 0;
                for (int i = 0; i < FW; i++) {
                    redirm |= (u32)redir[i] << i;
                    br_mask |= (u32)(msk_[i] && dec[i].cfi_type == CFI_BR) << i;
                    mask_f |= (u32)msk_[i] << i;
                }
                any_redir = redirm != 0; cfi_idx = any_redir ? __builtin_ctz(redirm) : FW - 1;
            }
            cfi_is_call = dec[cfi_idx].is_call; cfi_is_ret = dec[cfi_idx].is_ret;
            cfi_np4 = np4[cfi_idx];
            u64 targ = dec[cfi_idx].cfi_type == CFI_JALR ? bq_preds[cfi_idx].pc : dec[cfi_idx].target;
            f3_target = any_redir ? (cfi_is_ret ? ras_read_addr : targ) : next_fetch(D.pc);
            f3_ghist = ghist_update(D.ghist, br_mask, any_redir, (br_mask >> cfi_idx) & 1, cfi_idx, any_redir, D.pc, cfi_is_call, cfi_is_ret);
        }
        bool f3f1eq = ghist_eq(s.s1_ghist, f3_ghist), f3f2eq = ghist_eq(s.s2_ghist, f3_ghist);
        FE_PROF_SECT(4, "predecode");
        bool GEN_46 = s.s2_valid && s.s2_vpc == f3_target && f3f2eq;
        bool GEN_47 = GEN_45 && GEN_46;
        bool GEN_48 = !s.s2_valid && s.s1_valid;
        bool GEN_49 = GEN_48 && s.s1_vpc == f3_target && f3f1eq;
        bool GEN_50 = (s.s2_valid && (s.s2_vpc != f3_target || !f3f2eq)) || (GEN_48 && (s.s1_vpc != f3_target || !f3f1eq)) || (!s.s2_valid && !s.s1_valid);
        bool GEN_51 = GEN_46 || GEN_49;
        bool GEN_52 = !GEN_45 || GEN_51 || !GEN_50;
        bool GEN_53 = sfence || flush;
        bool f2_clear = GEN_53 || (GEN_45 && !GEN_51 && GEN_50);
        bool f1_clear = GEN_53 || ((!GEN_45 || GEN_51) ? (GEN_12 || GEN_16) : (GEN_50 || GEN_12 || GEN_16));
        bool GEN_54 = sfence || !flush;
        // ---- s0
        bool s0_valid; u64 s0_vpc; GHist s0_ghist; u32 s0_tsrc;
        GHist zero_g;
        GHist redir_g; redir_g.old = I.io_cpu_redirect_ghist_old_history & GHM; redir_g.cs = I.io_cpu_redirect_ghist_current_saw_branch_not_taken;
        redir_g.nsnt = I.io_cpu_redirect_ghist_new_saw_branch_not_taken; redir_g.nst = I.io_cpu_redirect_ghist_new_saw_branch_taken;
        redir_g.ras = (u32)I.io_cpu_redirect_ghist_ras_idx;
        if (sfence) s0_valid = false;
        else if (flush) s0_valid = I.io_cpu_redirect_val;
        else if (GEN_52) {
            if (GEN_12) s0_valid = (!s.s2_ae && !s.s2_pf) || s2_is_replay || s.s2_tlb_miss;
            else if (GEN_16) s0_valid = !((s.s2_ae || s.s2_pf) && !s2_is_replay);
            else if (GEN_5) s0_valid = !(s1_ae || s1_pf);
            else s0_valid = GEN;
        } else s0_valid = !(D.pf || D.ae);
        if (sfence) s0_vpc = I.io_cpu_sfence_bits_addr & msk(39);
        else if (flush) s0_vpc = I.io_cpu_redirect_pc & M40;
        else if (GEN_52) s0_vpc = GEN_12 ? s.s2_vpc : GEN_16 ? f2_target : GEN_5 ? f1_target : (GEN ? 0x10000ull : 0);
        else s0_vpc = f3_target;
        if (!GEN_54) s0_ghist = redir_g;
        else if (GEN_52) s0_ghist = GEN_12 ? s.s2_ghist : GEN_16 ? f2_ghist : GEN_5 ? f1_ghist : zero_g;
        else s0_ghist = f3_ghist;
        s0_tsrc = GEN_54 ? (GEN_52 ? (GEN_12 ? s.s2_tsrc : GEN_16 ? 1 : GEN_5 ? 0 : (GEN ? 3 : 0)) : 2) : 3;
        bool s0_is_replay = !GEN_53 && GEN_52 && GEN_12 && (s.s2_valid && ic_rv);
        // ---- f3 enq
        bool f3_enq_valid = s.s2_valid && !f2_clear && (ic_rv || ((s.s2_ae || s.s2_pf) && !s.s2_tlb_miss));
        F3Data e3;
        e3.pc = s.s2_vpc; for (int k = 0; k < DW; k++) e3.data[k] = s2_xcpt ? 0 : ic_data[k];
        e3.mask = f2_mask; e3.pf = s.s2_pf; e3.gf = s.s2_gf; e3.ae = s.s2_ae;
        e3.ghist = GEN_47 ? f3_ghist : s.s2_ghist;
        e3.fsrc = GEN_12 ? 0 : (GEN_16 ? 1 : 0); e3.tsrc = s.s2_tsrc;
        bool f3_enq_fire = f3_enq_ready && f3_enq_valid;
        u32 ras_ridx = f3_enq_fire ? e3.ghist.ras : s.ras_read_idx;
        bool f3b_enq_ready = !s.f3b_full || f4_enq_ready;
        bool bpd_f3_fire = f3b_enq_ready && f3b_enq_valid;
        // ---- FB / FTQ enq
        FBEnq fe_; fe_.valid = s.f4_full && ftq_ready && !f4_delay; fe_.pc = F4.pc;
        fe_.edge_inst = F4.edge_inst; fe_.insts = F4.insts; fe_.exp_insts = F4.exp_insts;   // F4 is rewritten only after fb.latch / ftq.latch
        fe_.shadowed = 0; fe_.cfi_valid = F4.cfi_valid; fe_.cfi_idx = F4.cfi_idx; fe_.ftq_idx = ftq.enq_ptr; fe_.mask = F4.mask;
        fe_.xcpt_pf = F4.xcpt_pf; fe_.xcpt_ae = F4.xcpt_ae; fe_.fsrc = F4.fsrc;
        FTQEnq qe; qe.valid = s.f4_full && fb_ready && !f4_delay; qe.pc = F4.pc; qe.cfi_idx_valid = F4.cfi_valid; qe.cfi_idx = F4.cfi_idx;
        qe.cfi_type = F4.cfi_type; qe.cfi_is_call = F4.cfi_is_call; qe.cfi_is_ret = F4.cfi_is_ret; qe.ras_top = F4.ras_top;
        qe.mask = F4.mask; qe.br_mask = F4.br_mask; qe.ghist = F4.ghist; qe.meta = F4.meta;
        // ---- RAS write
        bool ras_wv = ftq.ras_update_REG || (GEN_45 && any_redir && cfi_is_call);
        u32 ras_widx = ftq.ras_update_REG ? ftq.ras_update_idx_REG : ras_wrap_inc(D.ghist.ras);
        u64 ras_waddr = ftq.ras_update_REG ? ftq.ras_update_pc_REG : ((apc + (cfi_idx << 1) + (cfi_np4 ? 4 : 2)) & M40);
        // ---- btb corrections queue
        bool any_btbm = false; for (int i = 0; i < FW; i++) any_btbm |= btbm[i];
        bool f4c_empty = s.f4c_enq == s.f4c_deq && !s.f4c_mf, f4c_full2 = s.f4c_enq == s.f4c_deq && s.f4c_mf;
        bool f4c_enq_valid = GEN_45 && any_btbm;
        // ---- bpd update arbiter
        bool u0v = ftq.upd_valid();
        BpdUpdateFull upd;
        if (u0v) {
            upd.valid = true; upd.is_mispredict = ftq.ism_REG; upd.is_repair = ftq.isr_REG; upd.btb_mispredicts = 0;
            upd.pc = ftq.bpd_pc;
            u32 oh = 1u << ftq.be_cfi_idx;
            upd.br_mask = ((ftq.be_cfi_valid ? 0 : (u32)msk(FW)) | ((oh << 1) - 1)) & ftq.be_br_mask;
            upd.cfi_idx_valid = ftq.be_cfi_valid; upd.cfi_idx = ftq.be_cfi_idx; upd.cfi_taken = ftq.be_taken;
            upd.cfi_mispredicted = ftq.be_mispred; upd.cfi_is_br = (ftq.be_br_mask >> ftq.be_cfi_idx) & 1;
            upd.cfi_is_jal = ftq.be_type == CFI_JAL || ftq.be_type == CFI_JALR;
            upd.ghist = ftq.gh_rd(ftq.gh0_rd); upd.target = ftq.bpd_target;
            const U128* mo = ftq.meta_out(); for (int b = 0; b < NB; b++) upd.meta[b] = mo[b];
        } else if (!f4c_empty) {
            const F4CData& c = s.f4cd[s.f4c_deq];
            upd.valid = true; upd.btb_mispredicts = c.btb_mispredicts;
            upd.pc = c.pc; upd.ghist = c.ghist;
            for (int b = 0; b < NB; b++) upd.meta[b] = c.meta[b];
        } else upd.valid = false;   // the BPD reads no other field of an invalid update
        bool f4c_deq_ready = !u0v;
        FE_PROF_SECT(5, "s0_enq_upd");
        // ================= state updates =================
        u64 n_ras_rdata = s.ras[ras_ridx];
        bool n_ras_hit = ras_wv && ras_widx == ras_ridx;
        tlb.latch(reset, (s.s1_valid && !s.s1_is_replay && !f1_clear) || s.s1_is_sfence, s.s1_vpc, prv, dbgst, ptbr_mode, pmp, pmp_off,
                  pr, s.tsf_valid, s.tsf_rs1, s.tsf_rs2, PI.io_ptw_req_ready);
        s.tsf_valid = I.io_cpu_sfence_valid; s.tsf_rs1 = I.io_cpu_sfence_bits_rs1; s.tsf_rs2 = I.io_cpu_sfence_bits_rs2;
        FE_PROF_SECT(6, "tlb_latch");
        ic.latch(reset, s0_valid, s0_vpc & msk(39), s1_ppc, tlb_miss || f1_clear, s2_xcpt, I.io_cpu_flush_icache,
                 I.auto_icache_master_out_a_ready, I.auto_icache_master_out_d_valid, (u32)I.auto_icache_master_out_d_bits_opcode,
                 (u32)I.auto_icache_master_out_d_bits_size, I.auto_icache_master_out_d_bits_data.data());
        FE_PROF_SECT(7, "ic_latch");
#ifdef BOOMCPP_CBP
        {   // what this latch decided, for the CBP predictor host (modules/tile.frontend.swbpd/cbp_host.hh); observation only
            ::cbpsim::FeFacts& F = ::cbpsim::fe;
            F.valid = !reset;
            F.s1_go = s.s1_valid && !f1_clear;
            F.s1_hit = ic.s2_valid && ic.s2_hit;   // the I-cache lookup of the F1 packet, as F2 will see it
            F.s1_xcpt = s1_pf || s1_ae || s1_tlb_miss;
            F.s1_pc = s.s1_vpc; F.s1_mask = f1_mask; F.s1_bmask = bank_mask(s.s1_vpc);
            { u64 d[ICache::RB]; ic.resp_data(d); for (int k = 0; k < FW; k++) F.hw[k] = (uint16_t)(d[k >> 2] >> (16 * (k & 3))); }
            F.ras_guess = s.ras[s.s1_ghist.ras];
            F.s2_to_f3 = f3_enq_fire;
            F.f3_deq = GEN_45; F.f3_mask = mask_f;
            F.f4_deq = s.f4_full && f4_deq_ready;
            F.clear = f4_clear;
            F.dec_ready = I.io_cpu_fetchpacket_ready;
            F.dec_valid = fb.deq_valids();
            F.dec_deq = I.io_cpu_fetchpacket_ready && fb.slot_hit() == 0;   // FetchBuffer::latch do_deq
            F.dec_xcpt = 0;
            for (int k = 0; k < CW; k++) { fe::FBUop u; fb.deq_uop(k, u); F.dec_pc[k] = u.debug_pc; F.dec_xcpt |= (u32)(u.xcpt_pf || u.xcpt_ae) << k; }
        }
#endif
        bpd.latch(reset, s0_valid, s0_vpc, s0_ghist, bpd_f3_fire, upd);
        FE_PROF_SECT(8, "bpd_latch");
        fb.latch(reset, fe_, I.io_cpu_fetchpacket_ready, f4_clear);
        FE_PROF_SECT(9, "fb_latch");
        {
            u32 dbg[CW]; for (int k = 0; k < CW; k++) dbg[k] = (u32)(&I.io_cpu_debug_ftq_idx_0)[k];
            ftq.latch(reset, qe, I.io_cpu_commit_valid, (u32)I.io_cpu_commit_bits & FTQ::IM, (u32)I.io_cpu_get_pc_0_ftq_idx,
                      (u32)I.io_cpu_get_pc_1_ftq_idx, dbg, I.io_cpu_redirect_val, (u32)I.io_cpu_redirect_ftq_idx,
                      (u32)I.io_cpu_brupdate_b2_uop_ftq_idx, (u32)I.io_cpu_brupdate_b2_uop_pc_lob, I.io_cpu_brupdate_b2_mispredict,
                      I.io_cpu_brupdate_b2_taken);
        }
        FE_PROF_SECT(10, "ftq_latch");
        // RAS
        s.ras_hit_r = n_ras_hit; s.ras_waddr_r = ras_waddr; s.ras_rdata_r = n_ras_rdata;
        if (ras_wv) s.ras[ras_widx] = ras_waddr;
        // queues
        {   // f4c (Queue2, reset only)
            bool do_enq = f4c_enq_valid && !f4c_full2;
            bool do_deq = !f4c_empty && f4c_deq_ready;
            if (do_enq) {
                F4CData& c = s.f4cd[s.f4c_enq];
                c.btb_mispredicts = 0; for (int i = 0; i < FW; i++) c.btb_mispredicts |= (btbm[i] ? 1u : 0u) << i;
                c.pc = D.pc; c.ghist = D.ghist; for (int b = 0; b < NB; b++) c.meta[b] = bq_meta[b];
                s.f4c_enq ^= 1;
            }
            if (do_deq) s.f4c_deq ^= 1;
            if (do_enq != do_deq) s.f4c_mf = do_enq;
            if (reset) { s.f4c_enq = s.f4c_deq = 0; s.f4c_mf = false; }
        }
        {   // f4
            bool do_enq = f4_enq_ready && f4_enq_valid;
            bool do_deq = s.f4_full && f4_deq_ready;
            if (do_enq) {
                F4Data& d4 = s.f4d;
                d4.pc = D.pc; for (int b = 0; b < NB; b++) d4.edge_inst[b] = edge[b];
                for (int i = 0; i < FW; i++) { d4.insts[i] = inst[i]; d4.exp_insts[i] = exp[i]; d4.sfbs[i] = sfbs[i]; }
                d4.cfi_valid = any_redir; d4.cfi_idx = cfi_idx; d4.cfi_type = dec[cfi_idx].cfi_type; d4.cfi_is_call = cfi_is_call; d4.cfi_is_ret = cfi_is_ret;
                d4.ras_top = ras_read_addr; d4.mask = mask_f; d4.br_mask = br_mask; d4.ghist = D.ghist; d4.xcpt_pf = D.pf; d4.xcpt_ae = D.ae;
                for (int b = 0; b < NB; b++) d4.meta[b] = bq_meta[b];
                d4.fsrc = GEN_52 ? D.fsrc : 2;
            }
            if (do_enq != do_deq) s.f4_full = do_enq;
            if (reset || f4_clear) s.f4_full = false;
        }
        {   // f3b (flow + pipe)
            bool empty = !s.f3b_full;
            bool deq_ready = f4_enq_ready;
            bool do_enq = bpd_f3_fire && !(empty && deq_ready);
            bool deq_valid = s.f3b_full || f3b_enq_valid;
            bool do_deq = deq_ready && deq_valid && !empty;
            if (do_enq) {
                s.f3bd.pc = bpd.f3_pc; for (int i = 0; i < FW; i++) s.f3bd.preds[i] = bpd.f3[i];
                for (int b = 0; b < NB; b++) s.f3bd.meta[b] = bpd.f3_meta[b];
            }
            if (do_enq != do_deq) s.f3b_full = do_enq;
            if (reset || f4_clear) s.f3b_full = false;
        }
        bool f3_deq_fire = GEN_45;
        bool n_prev_is_half;
        {
            bool GEN_55 = f3_deq_fire ? bpih : s.f3_prev_is_half;
            n_prev_is_half = GEN_54 && (GEN_45 ? (!(any_redir || f4_clear) && GEN_55) : (!f4_clear && GEN_55));
        }
        if (f3_deq_fire) s.f3_prev_half = bph & 0xFFFF;
        {   // f3
            bool do_enq = f3_enq_fire;
            bool do_deq = s.f3_full && f4_enq_ready;
            if (do_enq) s.f3d = e3;
            if (do_enq != do_deq) s.f3_full = do_enq;
            if (reset || f4_clear) s.f3_full = false;
        }
        // s2 (capture old s2 values for the s1 replay registers first)
        bool o_s2_pf = s.s2_pf, o_s2_gf = s.s2_gf, o_s2_ae = s.s2_ae; u64 o_s2_ppc = s.s2_ppc;
        bool GEN_56 = GEN_12 || !(GEN_13 && s.s1_valid && s.s1_vpc == f2_target && f2_eq);
        bool GEN_57 = !GEN_45 || GEN_46 || !GEN_49;
        GHist n_s2g;
        if (GEN_57) n_s2g = GEN_56 ? s.s1_ghist : f2_ghist;
        else n_s2g = f3_ghist;
        s.s2_ghist = n_s2g;
        s.s2_vpc = s.s1_vpc; s.s2_ppc = s1_ppc; s.s2_tsrc = s.s1_tsrc;
        s.s2_pf = s1_pf; s.s2_gf = s.s1_is_replay && s.s1r_gf; s.s2_ae = s1_ae; s.s2_tlb_miss = s1_tlb_miss;
        s.s2_is_replay_REG = s.s1_is_replay;
        bool n_s2_valid = s.s1_valid && !f1_clear;
        // s1
        s.s1r_pf = o_s2_pf; s.s1r_gf = o_s2_gf; s.s1r_ae = o_s2_ae; s.s1_ppc_REG = o_s2_ppc;
        s.s1_vpc = s0_vpc; s.s1_ghist = s0_ghist; s.s1_is_replay = s0_is_replay; s.s1_is_sfence = sfence; s.s1_tsrc = s0_tsrc;
        s.f3b_REG = f3_enq_ready;
        if (reset) { s.s1_valid = false; s.s2_valid = false; s.ras_read_idx = 0; s.f3_prev_is_half = false; }
        else {
            s.s1_valid = s0_valid; s.s2_valid = n_s2_valid;
            if (f3_enq_fire) s.ras_read_idx = e3.ghist.ras;
            s.f3_prev_is_half = n_prev_is_half;
        }
        s.REG = reset;
        FE_PROF_SECT(11, "queues_s1s2");
    }
};
