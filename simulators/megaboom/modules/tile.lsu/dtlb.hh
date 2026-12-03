#pragma once
// NBDTLB (lsu.dtlb) model, absorbed into the LSU: memWidth request ports, nTLBSectoredEntries x nTLBSectors
// sectored + nTLBSuperpageEntries superpage + 1 special entry, Sv39, PMA/PMP checks, PTW refill state machine,
// tree pseudo-LRU replacement.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "params.hh"
#include "lanes.hh"

namespace lsu {

struct DtlbData {
  uint64_t ppn; bool u, g, ae, sw, sx, sr, pw, pr, pal, paa, eff, c;
};

struct DtlbReq { bool valid; uint64_t vaddr; bool passthrough; uint32_t size, cmd; };
struct DtlbSfence { bool valid, rs1, rs2; };

struct DtlbResp {
  bool miss, pf_ld, pf_st, ae_ld, ae_st, ma_ld, ma_st, cacheable; uint64_t paddr;
  bool vm, tlb_miss, multiple_hits; uint64_t vpn;
  uint64_t sec_hits; uint32_t sp_hits;  // sectorHit / superpage hit vectors (not gated by vm)
};

// rocket PseudoLRU over n (power of two) ways: n-1 state bits, the top bit set = upper half is older.
static inline uint32_t plru_next(uint32_t s, uint32_t way, int n) {
  if (n <= 1) return 0;
  if (n == 2) return !(way & 1);
  const int half = n / 2; const uint32_t m = (1u << (half - 1)) - 1;
  const bool up = (way >> (log2Ceil(n) - 1)) & 1;
  uint32_t upper = (s >> (half - 1)) & m, lower = s & m;
  if (up) upper = plru_next(upper, way & (half - 1), half); else lower = plru_next(lower, way & (half - 1), half);
  return ((uint32_t)!up << (n - 2)) | (upper << (half - 1)) | lower;
}
static inline uint32_t plru_way(uint32_t s, int n) {
  if (n <= 1) return 0;
  if (n == 2) return s & 1;
  const int half = n / 2; const uint32_t m = (1u << (half - 1)) - 1;
  return ((s >> (n - 2)) & 1) ? (half | plru_way((s >> (half - 1)) & m, half)) : plru_way(s & m, half);
}
static inline uint32_t oh_to_uint(uint64_t oh) { uint32_t r = 0; while (oh) { r |= __builtin_ctzll(oh); oh &= oh - 1; } return r; }

template <class In>
struct Dtlb {
  static constexpr int NSEC = nTLBSectoredEntries, NSECT = nTLBSectors, NSP = nTLBSuperpageEntries;
  static constexpr int SECT_BITS = log2Ceil(nTLBSectors);
  // ---- state ----
  uint64_t sec_tag[NSEC]; DtlbData sec_data[NSEC][NSECT]; bool sec_valid[NSEC][NSECT];
  uint32_t sp_level[NSP]; uint64_t sp_tag[NSP]; DtlbData sp_data[NSP]; bool sp_valid[NSP];
  uint32_t spc_level; uint64_t spc_tag; DtlbData spc_data; bool spc_valid;
  uint32_t state; uint64_t r_refill_tag; uint32_t r_sp_repl, r_sec_repl, r_sec_hit_addr; bool r_sec_hit;
  uint32_t plru_sec, plru_sp;

  // ---- outputs / temporaries ----
  DtlbResp r[memWidth];
  DtlbData new_entry;
  // per-port memo of pma(): pma() is a pure function of its page number, so the last (key, result) pair of a port
  // is exact for a repeated key.  Key ~0 (not a 28-bit page number) never matches.
  uint64_t pma_key[memWidth]; uint8_t pma_val[memWidth];

  void init() {
    for (int i = 0; i < NSEC; ++i) { sec_tag[i] = 0; for (int j = 0; j < NSECT; ++j) { sec_data[i][j] = DtlbData{}; sec_valid[i][j] = false; } }
    for (int i = 0; i < NSP; ++i) { sp_level[i] = 0; sp_tag[i] = 0; sp_data[i] = DtlbData{}; sp_valid[i] = false; }
    spc_level = 0; spc_tag = 0; spc_data = DtlbData{}; spc_valid = false;
    state = 0; r_refill_tag = 0; r_sp_repl = r_sec_repl = r_sec_hit_addr = 0; r_sec_hit = false;
    plru_sec = plru_sp = 0;
    for (auto& x : r) x = DtlbResp{};
    new_entry = DtlbData{};
    for (int w = 0; w < memWidth; ++w) { pma_key[w] = ~0ull; pma_val[w] = 0; }
  }

  static bool b(uint64_t x, int i) { return (x >> i) & 1; }

  // Physical memory attributes for page number m (28 bits).
  static void pma(uint64_t m, bool& legal, bool& c, bool& pal, bool& eff) {
    legal = m == 0 || m == 1 || m == 3 || (m >> 4) == 1 || m == 0x100 || m == 0x110 || (m >> 4) == 0x200 ||
            m == 0x2010 || (m >> 4) == 0x800 || (m >> 14) == 3 || m == 0x10020 || m == 0x10030 ||
            (m >> 19) == 1 || (m >> 20) == 1 || (m >> 21) == 1 || (m >> 22) == 1 || (m >> 23) == 1 || (m >> 19) == 0x20;
    uint64_t m24_19 = (m >> 19) & 0x3f;
    bool g3 = ((m >> 20) & 0x1f) == 0 && b(m, 19);
    bool g4 = ((m >> 21) & 0xf) == 0 && b(m, 20);
    bool g5 = ((m >> 22) & 0x7) == 0 && b(m, 21);
    bool g6 = ((m >> 23) & 0x3) == 0 && b(m, 22);
    bool g7 = b(m, 24) == 0 && b(m, 23);
    bool g8n = m24_19 == 0x20;
    bool hiz = m24_19 == 0;
    c = legal && ((hiz && b(m, 15) && !b(m, 14) && !b(m, 4)) || g3 || g4 || g5 || g6 || g7 || g8n);
    bool t10 = hiz && !b(m, 16) && !b(m, 15) && !b(m, 8) && !b(m, 4);
    bool t11 = hiz && !b(m, 16) && !b(m, 15) && !b(m, 13) && b(m, 8) && !b(m, 0);
    bool t12 = hiz && !b(m, 16) && !b(m, 15) && b(m, 13) && !b(m, 8) && b(m, 4) && !b(m, 0);
    bool t13 = hiz && !b(m, 16) && b(m, 15);
    bool t14 = hiz && !b(m, 16) && b(m, 15) && !b(m, 13) && !b(m, 8) && !b(m, 4);
    bool t15 = hiz && b(m, 16) && !b(m, 15) && !b(m, 13) && !b(m, 8) && !b(m, 0);
    pal = legal && (t10 || t11 || t12 || t13 || t14 || t15 || g3 || g4 || g5 || g6 || g7 || g8n);
    uint64_t m16_13 = (m >> 13) & 0xf;
    eff = legal && (
      (hiz && m16_13 == 0 && !b(m, 8) && !b(m, 4) && !b(m, 1)) ||
      (hiz && m16_13 == 0 && b(m, 8) && !b(m, 1) && !b(m, 0)) ||
      (hiz && ((m >> 14) & 7) == 0 && b(m, 13) && !b(m, 8) && !b(m, 4)) ||
      (hiz && ((m >> 14) & 7) == 0 && b(m, 13) && !b(m, 8) && b(m, 4) && !b(m, 1) && !b(m, 0)) ||
      (hiz && !b(m, 16) && b(m, 15) && b(m, 14)) ||
      (hiz && m16_13 == 8 && !b(m, 8) && !b(m, 1) && !b(m, 0)));
  }

  // rocket PMPChecker, lgMaxSize = 3, pmpGranularity = 4, paddrBits = 37.
  // any_cfg_a: OR of every entry's cfg_a (computed once per evaluation); when it is zero no entry is NAPOT or TOR, so no
  // entry can hit and the result is the default for the privilege level (the scan below finds no hit).
  static void pmp_check(const In& in, uint64_t addr, uint32_t size, uint32_t prv, bool& r, bool& w, bool any_cfg_a = true) {
    const uint64_t M37 = (1ull << 37) - 1;
    const bool dflt = prv > 1;
    if (!any_cfg_a) { r = dflt; w = dflt; return; }
    struct P { uint64_t l, a, w, r, addr, mask; };
    constexpr size_t S = LSU_LANE_STRIDE(In, io_ptw_pmp_0_cfg_l, io_core_exe_0_req_valid, nPMPs);
    P p[nPMPs];
    for (int i = 0; i < nPMPs; ++i)
      p[i] = P{lane(in.io_ptw_pmp_0_cfg_l, S, i), lane(in.io_ptw_pmp_0_cfg_a, S, i), lane(in.io_ptw_pmp_0_cfg_w, S, i),
               lane(in.io_ptw_pmp_0_cfg_r, S, i), lane(in.io_ptw_pmp_0_addr, S, i), lane(in.io_ptw_pmp_0_mask, S, i)};
    const uint64_t x = addr & M37;
    const uint64_t lsb_mask = ((1ull << size) - 1) & 7;  // UIntToOH1(size, 3)
    // Entry 0 has the highest priority: scan from 0 and take the first hit.
    uint64_t prev_cmp = 0;
    for (int i = 0; i < nPMPs; ++i) {
      const uint64_t cmp = (p[i].addr << 2) & M37 & ~3ull;
      const uint64_t mask = p[i].mask & M37;
      const bool napot = (p[i].a >> 1) & 1, tor = p[i].a & 1;
      bool hit;
      if (napot) {
        bool msb = (((x >> 3) ^ (cmp >> 3)) & ~(mask >> 3) & (M37 >> 3)) == 0;
        bool lsb = (((x ^ cmp) & 7) & ~((mask | lsb_mask) & 7)) == 0;
        hit = msb && lsb;
      } else if (tor) {
        auto bound = [&](uint64_t c, uint64_t lm) {
          bool less = (x >> 3) < (c >> 3);
          bool eq = (x >> 3) == (c >> 3);
          bool lsbl = ((x & 7) | lm) < (c & 7);
          return less || (eq && lsbl);
        };
        hit = !bound(prev_cmp, lsb_mask) && bound(cmp, 0);
      } else hit = false;
      if (hit) {
        bool aligned;
        if (napot) aligned = (lsb_mask & ~(mask & 7)) == 0;
        else {
          bool sl = (x >> 3) == (prev_cmp >> 3) && ((prev_cmp & 7) & ~(x & 7)) != 0;
          bool su = (x >> 3) == (cmp >> 3) && ((cmp & 7) & ((x & 7) | lsb_mask)) != 0;
          aligned = !(sl || su);
        }
        bool ignore = dflt && !p[i].l;
        r = aligned && (p[i].r || ignore);
        w = aligned && (p[i].w || ignore);
        return;
      }
      prev_cmp = cmp;
    }
    r = dflt; w = dflt;
  }

  // Superpage-style ppn composition (superpage_only: level-2 bits always come from the vpn).
  static uint64_t sp_ppn(uint64_t ppn, uint32_t level, uint64_t vpn, bool superpage_only) {
    uint64_t res = (ppn >> 18) & 0x7f;
    bool ign1 = level < 1;
    bool ign2 = level < 2 || superpage_only;
    res = (res << 9) | (((ign1 ? vpn : 0) | ppn) >> 9 & 0x1ff);
    res = (res << 9) | (((ign2 ? vpn : 0) | ppn) & 0x1ff);
    return res;
  }
  static bool sp_hit(bool valid, uint64_t tag, uint32_t level, uint64_t vpn, bool superpage_only) {
    if (!valid) return false;
    if (((tag >> 18) & 0x1ff) != ((vpn >> 18) & 0x1ff)) return false;
    if (!(level < 1) && ((tag >> 9) & 0x1ff) != ((vpn >> 9) & 0x1ff)) return false;
    if (!(level < 2 || superpage_only) && (tag & 0x1ff) != (vpn & 0x1ff)) return false;
    return true;
  }
  bool sec_any_valid(int i) const { for (int j = 0; j < NSECT; ++j) if (sec_valid[i][j]) return true; return false; }
  static bool sec_tag_match(uint64_t tag, uint64_t vpn) { return ((tag ^ vpn) >> SECT_BITS) == 0; }
  static bool any_pmp_cfg_a(const In& in) {
    constexpr size_t S = LSU_LANE_STRIDE(In, io_ptw_pmp_0_cfg_l, io_core_exe_0_req_valid, nPMPs);
    uint64_t a = 0; for (int i = 0; i < nPMPs; ++i) a |= lane(in.io_ptw_pmp_0_cfg_a, S, i);
    return a != 0;
  }

  // One request port.  compute_entry: also produce new_entry (port 0 computes the refill entry's PMA/PMP).
  // FAST (timed build and the primary computation of the check build): with vm false (bare / M-mode / passthrough) no
  // sectored, superpage or special entry can hit (every hv[] is vm && ...), so the entry scans and the per-entry
  // permission accumulation are skipped: sec_hits is left 0 (it is consumed by latch() only under r.vm / tlb_miss,
  // both false here), sp_hits is still computed (consumed by an sfence.vma rs1 regardless of vm); pma() is memoized
  // per port and the PMP scan is skipped when no entry is enabled.  The check build runs the FAST=false original
  // alongside and aborts on any difference (see evaluate()).
  template <bool FAST>
  void eval_port(const In& in, const DtlbReq& q, DtlbResp& o, bool compute_entry, int port, bool pmp_any) {
    const uint64_t vaddr = q.vaddr & ((1ull << 40) - 1);
    const uint64_t cmd = q.cmd;
    const uint64_t vpn = (vaddr >> 12) & ((1ull << 27) - 1);
    o.vpn = vpn;
    const uint32_t dprv = in.io_ptw_status_dprv;
    const bool vm = ((in.io_ptw_ptbr_mode >> 3) & 1) && !((dprv >> 1) & 1) && !q.passthrough;
    o.vm = vm;
    const bool do_refill = in.io_ptw_resp_valid;
    const uint32_t sidx = vpn & (NSECT - 1);
    constexpr int NE = NSEC + NSP + 1;
    bool hv[NE]; const DtlbData* e[NE]; uint64_t eppn[NE];
    o.sec_hits = 0; o.sp_hits = 0;
    const bool scan = !FAST || vm;
    if (scan) {
      for (int i = 0; i < NSEC; ++i) {
        const bool tm = sec_tag_match(sec_tag[i], vpn);
        if (tm && sec_any_valid(i)) o.sec_hits |= 1ull << i;
        hv[i] = vm && sec_valid[i][sidx] && tm;
        e[i] = &sec_data[i][sidx]; eppn[i] = e[i]->ppn;
      }
      for (int i = 0; i < NSP; ++i) {
        const bool h = sp_hit(sp_valid[i], sp_tag[i], sp_level[i], vpn, true);
        if (h) o.sp_hits |= 1u << i;
        hv[NSEC + i] = vm && h;
        e[NSEC + i] = &sp_data[i]; eppn[NSEC + i] = sp_ppn(sp_data[i].ppn, sp_level[i], vpn, true);
      }
      hv[NE - 1] = vm && sp_hit(spc_valid, spc_tag, spc_level, vpn, false);
      e[NE - 1] = &spc_data; eppn[NE - 1] = sp_ppn(spc_data.ppn, spc_level, vpn, false);
    } else {
      for (int i = 0; i < NSP; ++i) if (sp_hit(sp_valid[i], sp_tag[i], sp_level[i], vpn, true)) o.sp_hits |= 1u << i;
    }

    int nh = 0; uint64_t ppn = vm ? 0 : (vpn & ((1ull << 25) - 1));
    if (scan) for (int i = 0; i < NE; ++i) if (hv[i]) { ++nh; ppn |= eppn[i]; }
    o.multiple_hits = nh >= 2;
    const bool bad_va = vm && !(((vaddr >> 38) & 3) == 0 || ((vaddr >> 38) & 3) == 3);
    o.tlb_miss = vm && !bad_va && nh == 0;
    o.paddr = (ppn << 12) | (vaddr & 0xfff);
    o.miss = do_refill || o.tlb_miss || o.multiple_hits;

    if (!q.valid && !compute_entry) {
      // No request: only the hit / multiple-hit state is consumed (everything else is gated by q.valid).
      o.pf_ld = o.pf_st = o.ae_ld = o.ae_st = o.ma_ld = o.ma_st = o.cacheable = false;
      return;
    }
    uint64_t mpu_ppn = do_refill ? (in.io_ptw_resp_bits_pte_ppn & ((1ull << 25) - 1))
                     : vm ? sp_ppn(spc_data.ppn, spc_level, vpn, false)
                     : (vaddr >> 12);
    bool legal, c, pal, eff;
    if (FAST) {
      if (pma_key[port] != mpu_ppn) {
        pma(mpu_ppn, legal, c, pal, eff);
        pma_key[port] = mpu_ppn; pma_val[port] = (uint8_t)(legal | (c << 1) | (pal << 2) | (eff << 3));
      }
      const uint8_t v = pma_val[port];
      legal = v & 1; c = (v >> 1) & 1; pal = (v >> 2) & 1; eff = (v >> 3) & 1;
    } else pma(mpu_ppn, legal, c, pal, eff);
    uint32_t prv = (do_refill || q.passthrough) ? 1 : dprv;
    bool pmp_r, pmp_w;
    pmp_check(in, ((mpu_ppn & ((1ull << 25) - 1)) << 12) | (vaddr & 0xfff), q.size, prv, pmp_r, pmp_w, !FAST || pmp_any);
    const bool prot_r = legal && pmp_r, prot_w = pal && pmp_w;
    if (compute_entry) {
      new_entry.ppn = in.io_ptw_resp_bits_pte_ppn & ((1ull << 25) - 1);
      new_entry.c = c; new_entry.u = in.io_ptw_resp_bits_pte_u; new_entry.g = in.io_ptw_resp_bits_pte_g;
      new_entry.ae = in.io_ptw_resp_bits_ae_final;
      bool v = in.io_ptw_resp_bits_pte_v, rr = in.io_ptw_resp_bits_pte_r, w = in.io_ptw_resp_bits_pte_w,
           x = in.io_ptw_resp_bits_pte_x, a = in.io_ptw_resp_bits_pte_a, d = in.io_ptw_resp_bits_pte_d;
      bool leaf = v && (rr || (x && !w)) && a;
      new_entry.sr = leaf && rr; new_entry.sw = leaf && w && d; new_entry.sx = leaf && x;
      new_entry.pr = prot_r; new_entry.pw = prot_w; new_entry.pal = pal; new_entry.paa = pal; new_entry.eff = eff;
    }

    const bool misaligned = (vaddr & ((1ull << q.size) - 1)) != 0;
    const bool lrsc = cmd == 6 || cmd == 7;
    const bool amo_log = cmd == 4 || cmd == 9 || cmd == 10 || cmd == 11;
    const bool amo_ari = cmd == 8 || cmd == 12 || cmd == 13 || cmd == 14 || cmd == 15;
    const bool rd = cmd == 0 || cmd == 0x10 || lrsc || amo_log || amo_ari;
    const bool wr = cmd == 1 || cmd == 0x11 || cmd == 7 || amo_log || amo_ari;
    const bool priv_s = dprv & 1, sum = in.io_ptw_status_sum, mxr = in.io_ptw_status_mxr;

    bool o_pf_ld = bad_va && rd, o_pf_st = bad_va && wr, o_ae_ld = false, o_ae_st = false, o_c = false, o_ma_ld = false, o_ma_st = false;
    auto acc = [&](bool hit, bool ptw_ae, bool rok, bool wok, bool pr, bool pw, bool ef, bool cc, bool pl, bool pa, bool aev) {
      if (!hit) return;
      if (rd && !(rok || ptw_ae)) o_pf_ld = true;
      if (wr && !(wok || ptw_ae)) o_pf_st = true;
      bool ae_arr = (misaligned && ef) || (lrsc && !cc);
      if (aev && rd && (ae_arr || !(pr && !ptw_ae))) o_ae_ld = true;
      if (aev && ((wr && (ae_arr || !(pw && !ptw_ae))) || (amo_log && !(pl || cc)) || (amo_ari && !(pa || cc)))) o_ae_st = true;
      if (misaligned && rd && !ef) o_ma_ld = true;
      if (misaligned && wr && !ef) o_ma_st = true;
      if (cc) o_c = true;
    };
    if (scan) for (int i = 0; i < NE; ++i) {
      const DtlbData& d = *e[i];
      bool rw_ok = ((!priv_s || sum) && d.u) || (priv_s && !d.u);
      bool rok = rw_ok && (d.sr || (mxr && d.sx)), wok = rw_ok && d.sw;
      if (i < NE - 1) acc(hv[i], d.ae, rok, wok, d.pr, d.pw, d.eff, d.c, d.pal, d.paa, true);
      else acc(hv[i], d.ae, rok, wok, prot_r, prot_w, eff, c, pal, pal, !do_refill);
    }
    acc(!vm, false, true, true, prot_r, prot_w, eff, c, pal, pal, true);
    o.pf_ld = o_pf_ld; o.pf_st = o_pf_st; o.ae_ld = o_ae_ld; o.ae_st = o_ae_st; o.cacheable = o_c;
    o.ma_ld = o_ma_ld; o.ma_st = o_ma_st;
  }

  void evaluate(const In& in, const DtlbReq* q) {
    const bool do_refill = in.io_ptw_resp_valid;
    const bool pmp_any = any_pmp_cfg_a(in);
    for (int w = 0; w < memWidth; ++w) eval_port<true>(in, q[w], r[w], w == 0 && do_refill, w, pmp_any);
#ifndef BOOMCPP_TRUST_SCHEDULE
    // check build: the original (unguarded, unmemoized) computation must agree on every consumed field
    for (int w = 0; w < memWidth; ++w) {
      DtlbResp ref{}; const DtlbData ne = new_entry;
      eval_port<false>(in, q[w], ref, w == 0 && do_refill, w, pmp_any);
      const DtlbResp& g = r[w];
      const bool same = g.miss == ref.miss && g.pf_ld == ref.pf_ld && g.pf_st == ref.pf_st && g.ae_ld == ref.ae_ld && g.ae_st == ref.ae_st &&
          g.ma_ld == ref.ma_ld && g.ma_st == ref.ma_st && g.cacheable == ref.cacheable && g.paddr == ref.paddr && g.vm == ref.vm &&
          g.tlb_miss == ref.tlb_miss && g.multiple_hits == ref.multiple_hits && g.vpn == ref.vpn && g.sp_hits == ref.sp_hits &&
          (!g.vm || g.sec_hits == ref.sec_hits);   // sec_hits is dead when !vm (consumed under r.vm / tlb_miss only)
      const bool same_ne = ne.ppn == new_entry.ppn && ne.u == new_entry.u && ne.g == new_entry.g && ne.ae == new_entry.ae && ne.sw == new_entry.sw &&
          ne.sx == new_entry.sx && ne.sr == new_entry.sr && ne.pw == new_entry.pw && ne.pr == new_entry.pr && ne.pal == new_entry.pal &&
          ne.paa == new_entry.paa && ne.eff == new_entry.eff && ne.c == new_entry.c;
      if (!same || !same_ne) { fprintf(stderr, "Dtlb: fast eval_port differs from the reference on port %d\n", w); abort(); }
    }
#endif
  }

  void latch(const In& in, const DtlbReq* q, const DtlbSfence& sf, bool kill, bool reset) {
    const bool do_refill = in.io_ptw_resp_valid;
    // sfence invalidation decisions, from the pre-update entries
    bool k_sec[NSEC][NSECT] = {}, k_sp[NSP] = {}, k_spc = false;
    if (sf.valid) {
      for (int w = 0; w < memWidth; ++w) {
        const uint64_t vpn = r[w].vpn;
        for (int i = 0; i < NSEC; ++i) for (int j = 0; j < NSECT; ++j) {
          if (sf.rs1) { if (sec_tag_match(sec_tag[i], vpn) && j == (int)(vpn & (NSECT - 1))) k_sec[i][j] = true; }
          else if (sf.rs2) { if (!sec_data[i][j].g) k_sec[i][j] = true; }
          else k_sec[i][j] = true;
        }
        for (int i = 0; i < NSP; ++i) {
          if (sf.rs1) { if (r[w].sp_hits >> i & 1) k_sp[i] = true; }
          else if (sf.rs2) { if (!sp_data[i].g) k_sp[i] = true; }
          else k_sp[i] = true;
        }
        if (sf.rs1) { if (sp_hit(spc_valid, spc_tag, spc_level, vpn, false)) k_spc = true; }
        else if (sf.rs2) { if (!spc_data.g) k_spc = true; }
        else k_spc = true;
      }
    }
    // PLRU (each access computes from the register value: the last port's access wins)
    const uint32_t o_plru_sec = plru_sec, o_plru_sp = plru_sp;
    for (int w = 0; w < memWidth; ++w) {
      if (q[w].valid && r[w].vm) {
        if (r[w].sec_hits) plru_sec = plru_next(o_plru_sec, oh_to_uint(r[w].sec_hits), NSEC);
        if (r[w].sp_hits) plru_sp = plru_next(o_plru_sp, oh_to_uint(r[w].sp_hits), NSP);
      }
    }
    // miss capture (pre-refill valids, pre-access PLRU state; the last missing port wins)
    const uint32_t os = state;
    bool any_capture = false;
    for (int w = 0; w < memWidth; ++w) {
      if (!(q[w].valid && r[w].tlb_miss && os == 0)) continue;
      any_capture = true;
      r_refill_tag = r[w].vpn;
      uint32_t spv = 0; for (int i = 0; i < NSP; ++i) spv |= (uint32_t)sp_valid[i] << i;
      r_sp_repl = spv == (1u << NSP) - 1 ? plru_way(o_plru_sp, NSP) : (uint32_t)__builtin_ctz(~spv);
      uint64_t secv = 0; for (int i = 0; i < NSEC; ++i) secv |= (uint64_t)sec_any_valid(i) << i;
      const uint64_t all = NSEC >= 64 ? ~0ull : (1ull << NSEC) - 1;
      r_sec_repl = secv == all ? plru_way(o_plru_sec, NSEC) : (uint32_t)__builtin_ctzll(~secv);
      r_sec_hit_addr = oh_to_uint(r[w].sec_hits);
      r_sec_hit = r[w].sec_hits != 0;
    }
    // refill
    if (do_refill) {
      uint32_t lvl = in.io_ptw_resp_bits_level;
      if (!in.io_ptw_resp_bits_homogeneous) {
        spc_tag = r_refill_tag; spc_level = lvl & 3; spc_valid = true; spc_data = new_entry;
      } else if (lvl < 2) {
        uint32_t k = r_sp_repl; sp_tag[k] = r_refill_tag; sp_level[k] = lvl & 1; sp_valid[k] = true; sp_data[k] = new_entry;
      } else {
        uint32_t k = r_sec_hit ? r_sec_hit_addr : r_sec_repl;
        if (!r_sec_hit) for (int j = 0; j < NSECT; ++j) sec_valid[k][j] = false;
        const uint32_t j = r_refill_tag & (NSECT - 1);
        sec_tag[k] = r_refill_tag; sec_valid[k][j] = true; sec_data[k][j] = new_entry;
      }
    }
    // state machine
    if (any_capture) state = 1;
    if (os == 1) {
      if (sf.valid) state = 0;
      if (in.io_ptw_req_ready) state = sf.valid ? 3 : 2;
      if (kill) state = 0;
    }
    if (os == 2 && sf.valid) state = 3;
    if (do_refill) state = 0;
    // sfence
    if (sf.valid) {
      for (int i = 0; i < NSEC; ++i) for (int j = 0; j < NSECT; ++j) if (k_sec[i][j]) sec_valid[i][j] = false;
      for (int i = 0; i < NSP; ++i) if (k_sp[i]) sp_valid[i] = false;
      if (k_spc) spc_valid = false;
    }
    bool mh = false; for (int w = 0; w < memWidth; ++w) mh |= r[w].multiple_hits;
    if (mh || reset) {
      for (int i = 0; i < NSEC; ++i) for (int j = 0; j < NSECT; ++j) sec_valid[i][j] = false;
      for (int i = 0; i < NSP; ++i) sp_valid[i] = false;
      spc_valid = false;
    }
    if (reset) { state = 0; plru_sec = 0; plru_sp = 0; }
  }
};

}  // namespace lsu
