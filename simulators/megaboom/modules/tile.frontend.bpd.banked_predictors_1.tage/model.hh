#pragma once
#include "kernel/module.hh"
#include "TageBranchPredictorBank_ports.hh"
#include <cstring>
#include <memory>
// TageBranchPredictorBank with 6 TageTables + 4 (identical) alloc LFSRs absorbed.
// The f3 read registers of all tables are kept as per-way bitmasks in the bank; the f3 prediction/meta is
// precomputed at the edge (precompute()) for both values of each way's incoming taken bit, so evaluate() only selects.
namespace tagebank {
// ---- configuration (Chisel parameters) ----
constexpr unsigned fetchWidth = 8;        // BoomCoreParams.fetchWidth
constexpr unsigned coreInstBytes = 2;     // RVC
constexpr unsigned nBanks = 2;            // frontendBanks
constexpr unsigned fetchBytes = fetchWidth * coreInstBytes;
constexpr unsigned bankWidth = fetchWidth / nBanks;
constexpr unsigned log2c(unsigned x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }
constexpr unsigned fetchIdxShift = log2c(fetchBytes);  // fetchIdx(addr) = addr >> log2Ceil(fetchBytes)
constexpr unsigned nTables = 6;           // BoomTageParams.tableInfo (nRows, histLen, tagSz)
constexpr unsigned tableInfo[nTables][3] = {{128, 2, 7}, {128, 4, 7}, {256, 8, 8}, {256, 16, 8}, {128, 32, 9}, {128, 64, 9}};
constexpr unsigned maxRows = 256;
constexpr unsigned uBitPeriod = 2048;
constexpr unsigned logUBit = log2c(uBitPeriod);
// TageMeta bit offsets (asUInt order: allocate | provider_ctr | provider_u | altpred_differs | provider)
constexpr unsigned M_ALLOC = 0, M_CTR = M_ALLOC + 4 * bankWidth, M_U = M_CTR + 3 * bankWidth,
                   M_ALTD = M_U + 2 * bankWidth, M_PROV = M_ALTD + bankWidth;
static_assert(M_PROV + 4 * bankWidth <= 64 && nTables <= 7 && bankWidth <= 8, "meta must fit io_f3_meta[0]");
static constexpr uint64_t mk(unsigned w) { return w >= 64 ? ~0ull : ((1ull << w) - 1); }

// compressed-history fold (constant geometry: fully unrolled)
template <unsigned HL, unsigned L>
static inline uint64_t cfold(uint64_t hist) {
  uint64_t h = hist & mk(HL), r = 0;
  for (unsigned i = 0; i < HL; i += L) r ^= (h >> i) & mk(L);
  return r;
}
template <unsigned T>
static inline void chash(uint64_t pc, uint64_t hist, uint32_t &idx, uint32_t &tag) {
  constexpr unsigned logN = log2c(tableInfo[T][0]), HL = tableInfo[T][1], TS = tableInfo[T][2];
  uint64_t u = pc >> fetchIdxShift;
  idx = (uint32_t)((u ^ cfold<HL, logN>(hist)) & mk(logN));
  tag = (uint32_t)(((u >> logN) ^ cfold<HL, TS>(hist)) & mk(TS));
}

// per table-hit-mask facts for the f3 prediction: provider (highest hit), altpred source (next highest hit),
// and the allocatable-table mask before the u==0 filter (tables above the provider that missed)
struct HitInfo { uint8_t prov, second, has_rest, smask; };
struct HitLut {
  HitInfo e[1u << nTables];
  constexpr HitLut() : e{} {
    for (unsigned h = 0; h < (1u << nTables); h++) {
      unsigned prov = 0, second = 0, rest = 0;
      for (unsigned t = 0; t < nTables; t++) if ((h >> t) & 1) prov = t;
      rest = h & ~(1u << prov);
      for (unsigned t = 0; t < nTables; t++) if ((rest >> t) & 1) second = t;
      unsigned sm = ~h & ((1u << nTables) - 1);
      if (h) sm &= ~((2u << prov) - 1);
      e[h] = HitInfo{(uint8_t)prov, (uint8_t)second, (uint8_t)(rest != 0), (uint8_t)sm};
    }
  }
};
inline constexpr HitLut hitLut{};

// update input registers shared by all tables (in parent)
struct Shared {
  uint8_t taken;              // bankWidth-bit mask
  uint8_t old[bankWidth];
  uint64_t pc, hist;
};

struct Table {
  unsigned nRows, logN, tagSz, histLen;
  // registers
  uint8_t doing_reset, wb_enq;
  uint32_t reset_idx, clear_u_ctr, raddr, s2_tag;
  uint32_t wb_tags[2], wb_idxs[2];
  uint8_t wb[2][bankWidth];
  // per-table update input registers (in parent): bankWidth-bit way masks; new u value of way w = uhi.w:ulo.w
  uint8_t u_mask, u_alloc, u_umask, u_uhi, u_ulo;
  // memories: entry = valid<<(tagSz+3) | tag<<3 | ctr
  uint8_t hi[maxRows], lo[maxRows];  // bankWidth-bit way masks
  uint32_t tbl[maxRows * bankWidth];

  void setup(unsigned n, unsigned h, unsigned t) {
    nRows = n; histLen = h; tagSz = t; logN = __builtin_ctz(n);
    memset(tbl, 0, sizeof tbl); memset(hi, 0, sizeof hi); memset(lo, 0, sizeof lo);
    doing_reset = wb_enq = 0; reset_idx = clear_u_ctr = raddr = s2_tag = 0;
    memset(wb_tags, 0, sizeof wb_tags); memset(wb_idxs, 0, sizeof wb_idxs); memset(wb, 0, sizeof wb);
    u_mask = u_alloc = u_umask = u_uhi = u_ulo = 0;
  }
  uint64_t fold(uint64_t hist, unsigned l) const {
    uint64_t h = hist & mk(histLen), r = 0;
    for (unsigned i = 0; i < histLen; i += l) r ^= (h >> i) & mk(l);
    return r;
  }
  void hash(uint64_t pc, uint64_t hist, uint32_t &idx, uint32_t &tag) const {
    uint64_t u = pc >> fetchIdxShift;
    idx = (uint32_t)((u ^ fold(hist, logN)) & mk(logN));
    tag = (uint32_t)(((u >> logN) ^ fold(hist, tagSz)) & mk(tagSz));
  }
  static uint8_t inc_ctr(uint8_t c, bool t) { return !t ? (c == 0 ? 0 : c - 1) : (c == 7 ? 7 : c + 1); }

  // memory/u-bit/write-buffer updates of this edge (reset sweep, update, periodic u clear)
  inline void writes(bool doing_clear_u, const Shared &S) {
    unsigned cb = logUBit + logN;
    bool clr_hi = doing_clear_u && ((clear_u_ctr >> cb) & 1);
    bool clr_lo = doing_clear_u && !((clear_u_ctr >> cb) & 1);
    uint32_t clear_idx = (clear_u_ctr >> logUBit) & mk(logN);
    if (doing_reset) {
      for (unsigned w = 0; w < bankWidth; w++) tbl[reset_idx * bankWidth + w] = 0;
      hi[reset_idx] = 0; lo[reset_idx] = 0;
    }
    if (doing_reset ? u_mask : (u_mask | u_umask)) {
      uint32_t uidx, utag;
      hash(S.pc, S.hist, uidx, utag);
      bool hits[2];
      for (int i = 0; i < 2; i++) hits[i] = !doing_reset && wb_tags[i] == utag && wb_idxs[i] == uidx;
      bool wb_hit = hits[0] || hits[1];
      int hidx = hits[0] ? 0 : 1;
      uint8_t nctr[bankWidth];
      for (unsigned w = 0; w < bankWidth; w++) {
        bool tk = (S.taken >> w) & 1;
        nctr[w] = ((u_alloc >> w) & 1) ? (tk ? 4 : 3) : (wb_hit ? inc_ctr(wb[hidx][w], tk) : inc_ctr(S.old[w], tk));
      }
      if (!doing_reset) {
        for (unsigned w = 0; w < bankWidth; w++)
          if ((u_mask >> w) & 1) tbl[uidx * bankWidth + w] = (1u << (tagSz + 3)) | (utag << 3) | nctr[w];
        if (!clr_hi) hi[uidx] = (hi[uidx] & ~u_umask) | (u_uhi & u_umask);
        if (!clr_lo) lo[uidx] = (lo[uidx] & ~u_umask) | (u_ulo & u_umask);
      }
      if (u_mask) {
        if (wb_hit) memcpy(wb[hidx], nctr, bankWidth);
        else {
          memcpy(wb[wb_enq], nctr, bankWidth); wb_tags[wb_enq] = utag; wb_idxs[wb_enq] = uidx;
          wb_enq ^= 1;
        }
      }
    }
    if (!doing_reset) {
      if (clr_hi) hi[clear_idx] = 0;
      if (clr_lo) lo[clear_idx] = 0;
    }
  }

  // one edge; s1_idx/s1_tag: this cycle's f1 read hash.  Returns the f3 read: hit way mask, the 4 counters
  // (3 bits per way) and the u bits (hi/lo way masks).
  inline void latch(bool reset, bool f1v, uint32_t s1_idx, uint32_t s1_tag, const Shared &S, uint8_t &f3hit,
                    uint16_t &f3ctr, uint8_t &f3hi, uint8_t &f3lo) {
    // s2 -> f3
    {
      const uint32_t *row = &tbl[raddr * bankWidth];
      unsigned want = (1u << tagSz) | s2_tag, hm = 0, cw = 0;
      for (unsigned w = 0; w < bankWidth; w++) {
        uint32_t e = row[w];
        hm |= (unsigned)((e >> 3) == want) << w;
        cw |= (e & 7) << (3 * w);
      }
      f3hit = doing_reset ? 0 : hm; f3ctr = cw; f3hi = hi[raddr]; f3lo = lo[raddr];
    }
    s2_tag = s1_tag;
    if (f1v) raddr = s1_idx;
    unsigned cb = logUBit + logN;
    bool doing_clear_u = (clear_u_ctr & mk(logUBit)) == 0;
    if (doing_reset | u_mask | u_umask | doing_clear_u) writes(doing_clear_u, S);
    // control regs
    uint8_t ndr = doing_reset;
    if (reset_idx == nRows - 1) ndr = 0;
    uint32_t nri = (reset_idx + doing_reset) & mk(logN);
    uint32_t ncu = doing_reset ? 1 : ((clear_u_ctr + 1) & mk(cb + 1));
    if (reset) { ndr = 1; nri = 0; ncu = 0; wb_enq = 0; }
    doing_reset = ndr; reset_idx = nri; clear_u_ctr = ncu;
  }
};
}  // namespace tagebank
using tagebank::bankWidth; using tagebank::nTables; using tagebank::tableInfo;
using tagebank::M_ALLOC; using tagebank::M_CTR; using tagebank::M_U; using tagebank::M_ALTD; using tagebank::M_PROV;

struct TageBranchPredictorBankModel : boomcpp::Module<TageBranchPredictorBankPorts> {
  std::unique_ptr<tagebank::Table[]> T;  // tables on the heap (allocated in init()): keeps the model object small
  // f3 registers of all tables: hit way mask, counters (3 bits per way), u bits (hi/lo way masks)
  uint8_t f3hit[nTables], f3hi[nTables], f3lo[nTables];
  uint16_t f3ctr[nTables];
  tagebank::Shared S;
  // s1_update regs
  uint64_t s1_valid, s1_mispred, s1_repair, s1_btbm, s1_pc, s1_br_mask, s1_cfi_v, s1_cfi_idx, s1_cfi_taken,
      s1_cfi_mis, s1_ghist;
  uint64_t s1_meta[2];
  uint64_t f1v, f1pc;
  uint8_t lfsr;
  // evaluate() results as a function of state, indexed by the way's incoming f3 taken bit (bit k = result for in=k)
  uint8_t p_taken[bankWidth], p_altd[bankWidth];
  uint64_t p_meta;  // meta without the altpred_differs bits

  void init() override {
    if (!T) T.reset(new tagebank::Table[nTables]);
    for (unsigned t = 0; t < nTables; t++) T[t].setup(tableInfo[t][0], tableInfo[t][1], tableInfo[t][2]);
    memset(f3hit, 0, sizeof f3hit); memset(f3hi, 0, sizeof f3hi); memset(f3lo, 0, sizeof f3lo);
    memset(f3ctr, 0, sizeof f3ctr);
    memset(&S, 0, sizeof S);
    s1_valid = s1_mispred = s1_repair = s1_btbm = s1_pc = s1_br_mask = s1_cfi_v = s1_cfi_idx = s1_cfi_taken =
        s1_cfi_mis = s1_ghist = 0;
    s1_meta[0] = s1_meta[1] = 0;
    f1v = f1pc = 0; lfsr = 0;
    precompute();
  }

  static unsigned pe8(unsigned x) { return x ? __builtin_ctz(x) : 7; }

  void precompute() {
    unsigned hm[bankWidth] = {}, um[bankWidth] = {};  // per way: table hit mask, table u==0 mask
    for (unsigned t = 0; t < nTables; t++) {
      unsigned h = f3hit[t], z = ~(f3hi[t] | f3lo[t]);
      for (unsigned w = 0; w < bankWidth; w++) { hm[w] |= ((h >> w) & 1) << t; um[w] |= ((z >> w) & 1) << t; }
    }
    uint64_t meta = 0;
    for (unsigned w = 0; w < bankWidth; w++) {
      const tagebank::HitInfo &L = tagebank::hitLut.e[hm[w]];
      unsigned provided = hm[w] != 0, provider = L.prov;
      unsigned cp = (f3ctr[provider] >> (3 * w)) & 7, weak = cp == 3 || cp == 4;
      // both incoming-taken cases at once: bit k = value for incoming taken k
      unsigned alt = L.has_rest ? ((f3ctr[L.second] >> (3 * w + 2)) & 1) * 3u : 2u;
      unsigned taken = provided ? (weak ? alt : (cp >> 2) * 3u) : 2u;
      unsigned final_alt = provided ? alt : 2u;
      p_taken[w] = taken; p_altd[w] = final_alt ^ taken;
      unsigned slots = L.smask & um[w];
      unsigned first = pe8(slots), masked = pe8(slots & lfsr);
      unsigned alloc = ((slots >> masked) & 1) ? masked : first;
      unsigned pu = (((f3hi[provider] >> w) & 1) << 1) | ((f3lo[provider] >> w) & 1);
      meta |= (uint64_t)(((slots != 0) << 3) | alloc) << (M_ALLOC + 4 * w);
      meta |= (uint64_t)cp << (M_CTR + 3 * w);
      meta |= (uint64_t)pu << (M_U + 2 * w);
      meta |= (uint64_t)((provided << 3) | provider) << (M_PROV + 4 * w);
    }
    p_meta = meta;
  }

  __attribute__((noinline)) void evaluate() override {
    auto &i = ports.in; auto &o = ports.out;
    // scalar field copies (the register barrier keeps the compiler from merging them into wide vector moves, which
    // would load ports.in across the harness's/glue's 8-byte stores and defeat store-to-load forwarding)
#define CP1(dst, src) { uint64_t v_ = i.src; asm("" : "+r"(v_)); o.dst = v_; }
#define CP(st, w) \
    CP1(io_resp_##st##_##w##_taken, io_resp_in_0_##st##_##w##_taken) \
    CP1(io_resp_##st##_##w##_is_br, io_resp_in_0_##st##_##w##_is_br) \
    CP1(io_resp_##st##_##w##_is_jal, io_resp_in_0_##st##_##w##_is_jal) \
    CP1(io_resp_##st##_##w##_predicted_pc_valid, io_resp_in_0_##st##_##w##_predicted_pc_valid) \
    CP1(io_resp_##st##_##w##_predicted_pc_bits, io_resp_in_0_##st##_##w##_predicted_pc_bits)
#define CPW(st) CP(st, 0) CP(st, 1) CP(st, 2) CP(st, 3)
    CPW(f1) CPW(f2) CPW(f3)
#undef CPW
#undef CP
#undef CP1
    // f3 prediction precomputed in precompute(); per way only the incoming taken bit selects between two results
    unsigned it0 = i.io_resp_in_0_f3_0_taken & 1, it1 = i.io_resp_in_0_f3_1_taken & 1, it2 = i.io_resp_in_0_f3_2_taken & 1,
             it3 = i.io_resp_in_0_f3_3_taken & 1;
    o.io_resp_f3_0_taken = (p_taken[0] >> it0) & 1; o.io_resp_f3_1_taken = (p_taken[1] >> it1) & 1;
    o.io_resp_f3_2_taken = (p_taken[2] >> it2) & 1; o.io_resp_f3_3_taken = (p_taken[3] >> it3) & 1;
    uint64_t meta = p_meta | ((uint64_t)((p_altd[0] >> it0) & 1) << (M_ALTD + 0)) | ((uint64_t)((p_altd[1] >> it1) & 1) << (M_ALTD + 1)) |
                    ((uint64_t)((p_altd[2] >> it2) & 1) << (M_ALTD + 2)) | ((uint64_t)((p_altd[3] >> it3) & 1) << (M_ALTD + 3));
    o.io_f3_meta[0] = meta; o.io_f3_meta[1] = 0;
  }

  __attribute__((noinline)) void latch() override {
    auto &i = ports.in;
    // scalar port loads (see evaluate())
    auto ld = [](const uint64_t &x) { uint64_t v = x; asm("" : "+r"(v)); return v; };
    // tables commit with the pre-edge update registers
    bool rst = ld(i.reset) & 1, fv = f1v & 1;
    uint64_t gh = ld(i.io_f1_ghist);
    uint32_t s1_idx[nTables], s1_tag[nTables];
    tagebank::chash<0>(f1pc, gh, s1_idx[0], s1_tag[0]); tagebank::chash<1>(f1pc, gh, s1_idx[1], s1_tag[1]);
    tagebank::chash<2>(f1pc, gh, s1_idx[2], s1_tag[2]); tagebank::chash<3>(f1pc, gh, s1_idx[3], s1_tag[3]);
    tagebank::chash<4>(f1pc, gh, s1_idx[4], s1_tag[4]); tagebank::chash<5>(f1pc, gh, s1_idx[5], s1_tag[5]);
    static_assert(nTables == 6, "hash list");
    for (unsigned t = 0; t < nTables; t++) T[t].latch(rst, fv, s1_idx[t], s1_tag[t], S, f3hit[t], f3ctr[t], f3hi[t], f3lo[t]);
    // s1 update -> table update regs.  Without a commit every mask is 0 and the tables read no other update
    // register, so only the masks need writing.
    bool commit = s1_valid && !s1_mispred && !s1_repair && s1_btbm == 0;
    if (!commit) {
      for (unsigned t = 0; t < nTables; t++) { auto &X = T[t]; X.u_mask = 0; X.u_alloc = 0; X.u_umask = 0; }
    } else {
      uint64_t m = s1_meta[0];
      auto B = [&](unsigned b) -> unsigned { return (m >> b) & 1; };
      uint8_t mask[nTables] = {}, umask[nTables] = {}, alloc[nTables] = {}, uzero[nTables] = {};
      unsigned taken = 0, nuhi = 0, nulo = 0;
      for (unsigned w = 0; w < bankWidth; w++) {
        taken |= (unsigned)(s1_cfi_v && s1_cfi_idx == (uint64_t)w && s1_cfi_taken) << w;
        S.old[w] = (m >> (M_CTR + 3 * w)) & 7;
        unsigned pu = (m >> (M_U + 2 * w)) & 3;
        bool mis = s1_cfi_idx == (uint64_t)w && s1_cfi_mis;
        unsigned nu = !B(M_ALTD + w) ? pu : (mis ? (pu == 0 ? 0 : pu - 1) : (pu == 3 ? 3 : pu + 1));
        nuhi |= (nu >> 1) << w; nulo |= (nu & 1) << w;
        if (((s1_br_mask >> w) & 1) && B(M_PROV + 4 * w + 3)) {
          unsigned p = (m >> (M_PROV + 4 * w)) & 7;
          if (p < nTables) { mask[p] |= 1u << w; umask[p] |= 1u << w; }
        }
      }
      S.taken = taken; S.pc = s1_pc; S.hist = s1_ghist;
      // ways whose u is cleared to 0 by allocation/decay
      if (s1_cfi_mis && s1_cfi_v) {
        unsigned idx = s1_cfi_idx & (bankWidth - 1);
        if (B(M_ALLOC + 4 * idx + 3)) {
          unsigned a = (m >> (M_ALLOC + 4 * idx)) & 7;
          if (a < nTables) { mask[a] |= 1u << idx; alloc[a] |= 1u << idx; umask[a] |= 1u << idx; uzero[a] |= 1u << idx; }
        } else if (B(M_PROV + 4 * idx + 3)) {
          unsigned p = (m >> (M_PROV + 4 * idx)) & 7;
          for (unsigned t = p + 1; t < nTables; t++) { umask[t] |= 1u << idx; uzero[t] |= 1u << idx; }
        }
      }
      for (unsigned t = 0; t < nTables; t++) {
        auto &X = T[t];
        X.u_mask = mask[t]; X.u_alloc = alloc[t]; X.u_umask = umask[t];
        X.u_uhi = nuhi & ~uzero[t]; X.u_ulo = nulo & ~uzero[t];
      }
    }
    s1_valid = ld(i.io_update_valid); s1_mispred = ld(i.io_update_bits_is_mispredict_update);
    s1_repair = ld(i.io_update_bits_is_repair_update); s1_btbm = ld(i.io_update_bits_btb_mispredicts);
    s1_pc = ld(i.io_update_bits_pc); s1_br_mask = ld(i.io_update_bits_br_mask); s1_cfi_v = ld(i.io_update_bits_cfi_idx_valid);
    s1_cfi_idx = ld(i.io_update_bits_cfi_idx_bits); s1_cfi_taken = ld(i.io_update_bits_cfi_taken);
    s1_cfi_mis = ld(i.io_update_bits_cfi_mispredicted); s1_ghist = ld(i.io_update_bits_ghist);
    s1_meta[0] = ld(i.io_update_bits_meta[0]); s1_meta[1] = ld(i.io_update_bits_meta[1]);
    f1v = ld(i.io_f0_valid); f1pc = ld(i.io_f0_pc);
    if (rst) lfsr = 1;
    else lfsr = (uint8_t)((((lfsr >> 5) ^ (lfsr >> 4)) & 1) | ((lfsr << 1) & 0x3f));
    precompute();
  }
};
