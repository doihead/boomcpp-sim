#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <immintrin.h>
#include "kernel/module.hh"
#include "FAMicroBTBBranchPredictorBank_ports.hh"
#include "params.hh"

struct FAMicroBTBBranchPredictorBankModel : boomcpp::Module<FAMicroBTBBranchPredictorBankPorts> {
  // ---- derived from params.hh as in the Chisel ----
  static constexpr int NW = ubtb_params::nWays;
  static constexpr int BW = ubtb_params::fetchWidth / ubtb_params::nBanks;   // bankWidth
  static constexpr int TAG_SZ = ubtb_params::vaddrBitsExtended - ubtb_params::log2c(ubtb_params::fetchWidth) - 1;
  static constexpr int IDX_SHIFT = ubtb_params::log2c(ubtb_params::fetchWidth * 2);      // fetchIdx: pc >> log2(fetchBytes)
  static constexpr int WAY_BITS = ubtb_params::log2c(NW);
  static constexpr int OFF_SZ = ubtb_params::offsetSz;
  static constexpr uint64_t VMASK = (1ull << ubtb_params::vaddrBitsExtended) - 1;
  static constexpr uint64_t TAG_MASK = (1ull << TAG_SZ) - 1;
  static constexpr uint32_t WAY_MASK = (1u << WAY_BITS) - 1;
  static constexpr uint64_t OFF_MASK = (1ull << OFF_SZ) - 1;
  static_assert(WAY_BITS == 4, "fold4/rotl4 assume 4-bit way index");
  static_assert(NW <= 32 && BW <= 8, "state packing");

  // meta (RegInit 0) and btb (no reset)
  alignas(64) uint64_t tagl[BW][NW];  // lane-major for vectorised compare
  uint8_t is_br[NW][BW], ctr[NW][BW];
  uint16_t off[NW][BW];
  uint32_t tag_fold;  // XOR-fold contribution of all tags to alloc_way

  // pipeline regs
  uint64_t s1_idx, s1_pc; uint8_t s1_valid;
  struct Upd {
    uint8_t valid, mis, rep, btbm, br_mask, cfi_v, cfi_idx, cfi_taken, cfi_jal;
    uint32_t meta;
    uint64_t pc, target;
  } s1u;
  uint32_t meta_r1, meta_r2;

  // Response pipeline. f2/f3 are laid out exactly like their part of ports.out ({is_br, is_jal, v, pc} per lane);
  // f1 (combinational, memoized until s1 state or the table changes) is kept in the same 4-word lane format plus
  // the taken bits, so every lane moves as one aligned 32-byte block (no store-forwarding stalls).
  static constexpr int F1W = 5 * BW, F23W = 4 * BW, NRESP = F1W + 2 * F23W;
  alignas(64) uint64_t f1n[F23W];
  alignas(64) uint64_t pipe[2 * F23W];   // f2 then f3, as ports.out words [F1W, NRESP)
  uint64_t f1t[BW];
  uint32_t s1_meta;
  bool f1_ok;  // pipe[0,F1W) and s1_meta are valid for the current state (cleared in latch when inputs to them change)

  using Out = decltype(ports.out);
#define OFS(f) (offsetof(Out, f) / sizeof(uint64_t))
  static_assert(BW == 4, "port layout checks list bankWidth lanes");
  static_assert(OFS(io_resp_f1_0_taken) == 0 && OFS(io_resp_f1_1_taken) == 5 && OFS(io_resp_f1_3_predicted_pc_bits) == F1W - 1, "f1 layout");
  static_assert(OFS(io_resp_f1_2_is_br) == 11 && OFS(io_resp_f1_2_is_jal) == 12 && OFS(io_resp_f1_2_predicted_pc_valid) == 13 && OFS(io_resp_f1_2_predicted_pc_bits) == 14, "f1 lane layout");
  static_assert(OFS(io_resp_f2_0_is_br) == F1W && OFS(io_resp_f2_1_is_br) == F1W + 4 && OFS(io_resp_f2_3_predicted_pc_bits) == F1W + F23W - 1, "f2 layout");
  static_assert(OFS(io_resp_f2_2_is_jal) == F1W + 9 && OFS(io_resp_f2_2_predicted_pc_valid) == F1W + 10 && OFS(io_resp_f2_2_predicted_pc_bits) == F1W + 11, "f2 lane layout");
  static_assert(OFS(io_resp_f3_0_is_br) == F1W + F23W && OFS(io_resp_f3_2_is_jal) == F1W + F23W + 9 && OFS(io_resp_f3_3_predicted_pc_bits) == NRESP - 1, "f3 layout");
  static_assert(OFS(io_f3_meta) == NRESP, "meta layout");
#undef OFS

  // copy 4*N uint64 words with 32-byte moves (no libc call; matches the 32B-aligned pipe layout for store forwarding)
  template <int N> static inline void copy4w(uint64_t* d, const uint64_t* s) {
#ifdef __AVX2__
    for (int k = 0; k < N; k++)
      _mm256_storeu_si256((__m256i*)(d + 4 * k), _mm256_loadu_si256((const __m256i*)(s + 4 * k)));
#else
    for (int k = 0; k < 4 * N; k++) d[k] = s[k];
#endif
  }
  static_assert(F23W % 4 == 0, "copy4w granularity");

  // one-hot of the ways of lane i whose tag equals s1_idx
  uint32_t match(int i) const {
#if defined(__AVX512F__)
    static_assert(NW == 16, "two zmm per lane");
    __m512i k = _mm512_set1_epi64((long long)s1_idx);
    uint32_t lo = _mm512_cmpeq_epu64_mask(_mm512_loadu_si512((const void*)&tagl[i][0]), k);
    uint32_t hi = _mm512_cmpeq_epu64_mask(_mm512_loadu_si512((const void*)&tagl[i][8]), k);
    return lo | (hi << 8);
#else
    uint32_t oh = 0;
    for (int w = 0; w < NW; w++) oh |= (uint32_t)(tagl[i][w] == s1_idx) << w;
    return oh;
#endif
  }

  static uint32_t fold4(uint64_t x) {
    x ^= x >> 32; x ^= x >> 16; x ^= x >> 8; x ^= x >> 4; return x & 0xf;
  }
  static uint32_t rotl4(uint32_t v, int s) { s &= 3; return ((v << s) | (v >> (4 - s))) & 0xf; }
  // tag (w,i) sits at bit TAG_SZ + (w*BW+i)*TAG_SZ in Cat(meta.asUInt, s1_idx)
  static uint32_t tag_contrib(int w, int i, uint64_t t) {
    return rotl4(fold4(t), TAG_SZ + (w * BW + i) * TAG_SZ);
  }

  void init() override {
    for (int w = 0; w < NW; w++) for (int i = 0; i < BW; i++) { tagl[i][w] = 0; is_br[w][i] = 0; ctr[w][i] = 0; off[w][i] = 0; }
    tag_fold = 0;
    s1_idx = s1_pc = 0; s1_valid = 0; s1u = Upd{};
    for (int k = 0; k < 2 * F23W; k++) pipe[k] = 0;
    for (int k = 0; k < F23W; k++) f1n[k] = 0;
    for (int k = 0; k < BW; k++) f1t[k] = 0;
    meta_r1 = meta_r2 = 0; s1_meta = 0; f1_ok = false;
  }

  static inline void put_lane(uint64_t* d, uint64_t b, uint64_t j, uint64_t v, uint64_t pc) {
#ifdef __AVX2__
    _mm256_storeu_si256((__m256i*)d, _mm256_set_epi64x((long long)pc, (long long)v, (long long)j, (long long)b));
#else
    d[0] = b; d[1] = j; d[2] = v; d[3] = pc;
#endif
  }

  // computes f1 into f1n/f1t and the f1 output ports
  void compute_f1() {
    uint64_t* o = reinterpret_cast<uint64_t*>(&ports.out);
    uint32_t hits = 0, or_oh = 0;
    for (int i = 0; i < BW; i++) {
      uint32_t oh = match(i);
      or_oh |= oh;
      int hw = oh ? __builtin_ctz(oh) : NW - 1;
      bool hit = oh != 0;
      hits |= hit << i;
      uint64_t soff = off[hw][i]; if (soff >> (OFF_SZ - 1)) soff |= ~OFF_MASK;
      // branch-free: is_br is 0/1 and ctr is 2 bits, so these equal !br || ctr>>1, v && br, v && !br
      uint64_t v = (uint64_t)(s1_valid != 0) & hit, br = is_br[hw][i];
      uint64_t t = (br ^ 1) | (ctr[hw][i] >> 1), b = v & br, j = v & (br ^ 1), pc = (s1_pc + soff + 2 * i) & VMASK;
      f1t[i] = t; o[5 * i] = t;
      put_lane(&f1n[4 * i], b, j, v, pc);
      put_lane(&o[5 * i + 1], b, j, v, pc);
    }
    uint32_t write_way = hits ? (uint32_t)__builtin_ctz(or_oh) : (tag_fold ^ fold4(s1_idx));
    s1_meta = (hits << WAY_BITS) | write_way;
    f1_ok = true;
  }

  void evaluate() override {
    uint64_t* o = reinterpret_cast<uint64_t*>(&ports.out);
    copy4w<2 * F23W / 4>(o + F1W, pipe);
    if (f1_ok) {
      for (int i = 0; i < BW; i++) { o[5 * i] = f1t[i]; copy4w<1>(&o[5 * i + 1], &f1n[4 * i]); }
    } else compute_f1();
    ports.out.io_f3_meta[0] = meta_r2; ports.out.io_f3_meta[1] = 0;
  }

  void latch() override {
    const auto& in = ports.in;
    // response pipeline f1 -> f2 -> f3 from pre-edge values (f1 normally already computed by evaluate)
    if (!f1_ok) compute_f1();
    copy4w<F23W / 4>(&pipe[F23W], &pipe[0]);
    copy4w<F23W / 4>(&pipe[0], f1n);
    meta_r2 = meta_r1; meta_r1 = s1_meta;
    const Upd& u = s1u;
    bool upd_ok = u.valid && !(u.mis || u.rep || u.btbm);
    int ww = u.meta & WAY_MASK;
    if (in.reset) {
      for (int w = 0; w < NW; w++) for (int i = 0; i < BW; i++) { tagl[i][w] = 0; is_br[w][i] = 0; ctr[w][i] = 0; }
      tag_fold = 0;
      f1_ok = false;
    } else if (upd_ok) {
      f1_ok = false;
      for (int w = 0; w < BW; w++) {
        bool idx_match = u.cfi_idx == w;
        if (((u.br_mask >> w) & 1) || (idx_match && u.cfi_taken && u.cfi_v)) {
          bool was_taken = idx_match && u.cfi_v && (u.cfi_taken || u.cfi_jal);
          uint8_t c = ctr[ww][w], nc;
          if (!((u.meta >> (WAY_BITS + w)) & 1)) nc = was_taken ? 3 : 0;
          else if (c == 3 && was_taken) nc = 3;
          else if (c == 0 && !was_taken) nc = 0;
          else nc = (was_taken ? c + 1 : c - 1) & 3;
          uint64_t nt = (u.pc >> IDX_SHIFT) & TAG_MASK;
          tag_fold ^= tag_contrib(ww, w, tagl[w][ww]) ^ tag_contrib(ww, w, nt);
          tagl[w][ww] = nt;
          is_br[ww][w] = (u.br_mask >> w) & 1;
          ctr[ww][w] = nc;
        }
      }
    }
    if (upd_ok && u.cfi_taken && u.cfi_v)  // implies the update branch above (reset handled: off has no reset)
      f1_ok = false, off[ww][u.cfi_idx] = (uint16_t)((u.target - (u.pc + (u.cfi_idx << 1))) & OFF_MASK);
    uint64_t nidx = (in.io_f0_pc >> IDX_SHIFT) & TAG_MASK;
    if (in.io_f0_valid != s1_valid || in.io_f0_pc != s1_pc) f1_ok = false;  // s1_idx is a function of s1_pc
    s1_idx = nidx;
    s1_valid = in.io_f0_valid;
    s1_pc = in.io_f0_pc;
    s1u.valid = in.io_update_valid;
    s1u.mis = in.io_update_bits_is_mispredict_update;
    s1u.rep = in.io_update_bits_is_repair_update;
    s1u.btbm = in.io_update_bits_btb_mispredicts;
    s1u.br_mask = in.io_update_bits_br_mask;
    s1u.cfi_v = in.io_update_bits_cfi_idx_valid;
    s1u.cfi_idx = in.io_update_bits_cfi_idx_bits;
    s1u.cfi_taken = in.io_update_bits_cfi_taken;
    s1u.cfi_jal = in.io_update_bits_cfi_is_jal;
    s1u.meta = in.io_update_bits_meta[0] & ((1u << (WAY_BITS + BW)) - 1);
    s1u.pc = in.io_update_bits_pc;
    s1u.target = in.io_update_bits_target;
  }
};
