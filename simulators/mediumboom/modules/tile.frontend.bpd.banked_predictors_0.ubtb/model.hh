#pragma once
#include <cstdint>
#include "kernel/module.hh"
#include "FAMicroBTBBranchPredictorBank_ports.hh"

struct FAMicroBTBBranchPredictorBankModel : boomcpp::Module<FAMicroBTBBranchPredictorBankPorts> {
  // ---- configuration (Chisel parameters) ----
  static constexpr int vaddrBits = 40;
  static constexpr int fetchWidth = 4, nBanks = 1;          // fetchWidth, frontendBanks
  static constexpr int fetchBytes = fetchWidth * 2;         // coreInstBytes = 2
  static constexpr int ubtbWays = 16;                       // MicroBTBParams.nWays
  static constexpr int ubtbOffsetSz = 13;                   // MicroBTBParams.offsetSz
  // ---- derived ----
  static constexpr int NW = ubtbWays, BW = fetchWidth / nBanks;  // bankWidth
  static constexpr int LOG_FB = __builtin_ctz(fetchBytes);
  static constexpr int TAGW = vaddrBits - LOG_FB;           // fetchIdx width
  static constexpr int LOG_NW = __builtin_ctz(NW);
  static_assert(LOG_NW == 4 && BW <= 4 && ubtbOffsetSz == 13, "fold/meta/offset helpers assume these");
  static constexpr uint64_t M40 = (1ull << vaddrBits) - 1, MTAG = (1ull << TAGW) - 1;

  // meta (RegInit 0) and btb (no reset)
  uint64_t tagl[BW][NW];  // lane-major for vectorised compare
  uint8_t is_br[NW][BW], ctr[NW][BW];
  uint16_t off[NW][BW];
  uint32_t tag_fold;  // XOR-fold contribution of all tags to alloc_way

  // pipeline regs
  uint64_t s1_idx, s1_pc; uint8_t s1_valid;
  struct Upd {
    uint8_t valid, mis, rep, btbm, br_mask, cfi_v, cfi_idx, cfi_taken, cfi_jal, meta;
    uint64_t pc, target;
  } s1u;
  struct Resp { uint8_t is_br, is_jal, v; uint64_t pc; } f2[BW], f3[BW];
  uint8_t meta_r1, meta_r2;

  // evaluate temporaries
  Resp f1[BW]; uint8_t s1_meta;

  static uint32_t fold4(uint64_t x) {
    x ^= x >> 32; x ^= x >> 16; x ^= x >> 8; x ^= x >> 4; return x & 0xf;
  }
  static uint32_t rotl4(uint32_t v, int s) { s &= 3; return ((v << s) | (v >> (4 - s))) & 0xf; }
  static uint32_t tag_contrib(int w, int i, uint64_t t) {
    return rotl4(fold4(t), TAGW + (w * BW + i) * TAGW);
  }

  void init() override {
    for (int w = 0; w < NW; w++) for (int i = 0; i < BW; i++) { tagl[i][w] = 0; is_br[w][i] = 0; ctr[w][i] = 0; off[w][i] = 0; }
    tag_fold = 0;
    s1_idx = s1_pc = 0; s1_valid = 0; s1u = Upd{};
    for (int i = 0; i < BW; i++) f2[i] = f3[i] = f1[i] = Resp{};
    meta_r1 = meta_r2 = 0; s1_meta = 0;
  }

  void evaluate() override {
    auto& o = ports.out;
    uint32_t hits = 0, or_oh = 0;
    for (int i = 0; i < BW; i++) {
      uint32_t oh = 0;
      for (int w = 0; w < NW; w++) oh |= (uint32_t)(tagl[i][w] == s1_idx) << w;
      or_oh |= oh;
      int hw = oh ? __builtin_ctz(oh) : NW - 1;
      bool hit = oh != 0;
      hits |= hit << i;
      uint64_t soff = off[hw][i]; if (soff & 0x1000) soff |= ~0x1fffull;
      Resp& r = f1[i];
      r.v = s1_valid && hit;
      r.pc = (s1_pc + soff + 2 * i) & M40;
      r.is_br = r.v && is_br[hw][i];
      r.is_jal = r.v && !is_br[hw][i];
      uint8_t taken = !is_br[hw][i] || (ctr[hw][i] >> 1);
      switch (i) {
        case 0: o.io_resp_f1_0_taken = taken; o.io_resp_f1_0_is_br = r.is_br; o.io_resp_f1_0_is_jal = r.is_jal; o.io_resp_f1_0_predicted_pc_valid = r.v; o.io_resp_f1_0_predicted_pc_bits = r.pc; break;
        case 1: o.io_resp_f1_1_taken = taken; o.io_resp_f1_1_is_br = r.is_br; o.io_resp_f1_1_is_jal = r.is_jal; o.io_resp_f1_1_predicted_pc_valid = r.v; o.io_resp_f1_1_predicted_pc_bits = r.pc; break;
        case 2: o.io_resp_f1_2_taken = taken; o.io_resp_f1_2_is_br = r.is_br; o.io_resp_f1_2_is_jal = r.is_jal; o.io_resp_f1_2_predicted_pc_valid = r.v; o.io_resp_f1_2_predicted_pc_bits = r.pc; break;
        case 3: o.io_resp_f1_3_taken = taken; o.io_resp_f1_3_is_br = r.is_br; o.io_resp_f1_3_is_jal = r.is_jal; o.io_resp_f1_3_predicted_pc_valid = r.v; o.io_resp_f1_3_predicted_pc_bits = r.pc; break;
      }
    }
    uint32_t write_way;
    if (hits) write_way = __builtin_ctz(or_oh);
    else write_way = tag_fold ^ fold4(s1_idx);
    s1_meta = (uint8_t)((hits << 4) | write_way);

#define F23(n, S, R) o.io_resp_##S##_##n##_is_br = R[n].is_br; o.io_resp_##S##_##n##_is_jal = R[n].is_jal; \
    o.io_resp_##S##_##n##_predicted_pc_valid = R[n].v; o.io_resp_##S##_##n##_predicted_pc_bits = R[n].pc;
    F23(0, f2, f2) F23(1, f2, f2) F23(2, f2, f2) F23(3, f2, f2)
    F23(0, f3, f3) F23(1, f3, f3) F23(2, f3, f3) F23(3, f3, f3)
#undef F23
    o.io_f3_meta[0] = meta_r2; o.io_f3_meta[1] = 0;
  }

  void latch() override {
    const auto& in = ports.in;
    // meta / btb updates from s1_update (uses current state)
    if (in.reset) {
      for (int w = 0; w < NW; w++) for (int i = 0; i < BW; i++) { tagl[i][w] = 0; is_br[w][i] = 0; ctr[w][i] = 0; }
      tag_fold = 0;
    } else {
      const Upd& u = s1u;
      bool commit = u.valid && !(u.mis || u.rep || u.btbm);
      if (commit) {
        int ww = u.meta & 0xf;
        for (int w = 0; w < BW; w++) {
          bool idx_match = u.cfi_idx == w;
          if (((u.br_mask >> w) & 1) || (idx_match && u.cfi_taken && u.cfi_v)) {
            bool was_taken = idx_match && u.cfi_v && (u.cfi_taken || u.cfi_jal);
            uint8_t c = ctr[ww][w], nc;
            if (!((u.meta >> (4 + w)) & 1)) nc = was_taken ? 3 : 0;
            else if (c == 3 && was_taken) nc = 3;
            else if (c == 0 && !was_taken) nc = 0;
            else nc = (was_taken ? c + 1 : c - 1) & 3;
            uint64_t nt = (u.pc >> LOG_FB) & MTAG;
            tag_fold ^= tag_contrib(ww, w, tagl[w][ww]) ^ tag_contrib(ww, w, nt);
            tagl[w][ww] = nt;
            is_br[ww][w] = (u.br_mask >> w) & 1;
            ctr[ww][w] = nc;
          }
        }
      }
    }
    {
      const Upd& u = s1u;
      if (u.valid && u.cfi_taken && u.cfi_v && !(u.mis || u.rep || u.btbm))
        off[u.meta & 0xf][u.cfi_idx] = (uint16_t)((u.target - (u.pc + (u.cfi_idx << 1))) & 0x1fff);
    }
    for (int i = 0; i < BW; i++) { f3[i] = f2[i]; f2[i] = f1[i]; }
    meta_r2 = meta_r1; meta_r1 = s1_meta;
    s1_idx = (in.io_f0_pc >> LOG_FB) & MTAG;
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
    s1u.meta = in.io_update_bits_meta[0] & 0xff;
    s1u.pc = in.io_update_bits_pc;
    s1u.target = in.io_update_bits_target;
  }
};
