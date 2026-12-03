#pragma once
#include <cstddef>
#include <cstring>
#include "kernel/module.hh"
#include "BIMBranchPredictorBank_ports.hh"
#include "params.hh"
struct BIMBranchPredictorBankModel : boomcpp::Module<BIMBranchPredictorBankPorts> {
  static constexpr int W = bim_params::bankWidth;
  static constexpr int SH = bim_params::fetchIdxShift;
  static constexpr uint32_t IM = bim_params::idxMask;
  static constexpr uint8_t ROW_MASK = (1u << (2 * W)) - 1;
  static constexpr uint8_t RESET_ROW = 0xAA & ROW_MASK;  // all counters = 2
  using In = decltype(Ports::in);
  using Out = decltype(Ports::out);
  // Lane strides (in uint64_t fields) of the flattened port struct.
  static constexpr size_t IN_F1_STRIDE = 5, IN_F23_STRIDE = 4, OUT_STRIDE = 5;
  static_assert(offsetof(In, io_resp_in_0_f1_1_taken) - offsetof(In, io_resp_in_0_f1_0_taken) == IN_F1_STRIDE * 8);
  static_assert(offsetof(In, io_resp_in_0_f2_1_is_br) - offsetof(In, io_resp_in_0_f2_0_is_br) == IN_F23_STRIDE * 8);
  static_assert(offsetof(In, io_resp_in_0_f3_1_is_br) - offsetof(In, io_resp_in_0_f3_0_is_br) == IN_F23_STRIDE * 8);
  static_assert(offsetof(Out, io_resp_f1_1_taken) - offsetof(Out, io_resp_f1_0_taken) == OUT_STRIDE * 8);
  static_assert(offsetof(Out, io_resp_f2_1_taken) - offsetof(Out, io_resp_f2_0_taken) == OUT_STRIDE * 8);
  static_assert(offsetof(Out, io_resp_f3_1_taken) - offsetof(Out, io_resp_f3_0_taken) == OUT_STRIDE * 8);

  uint8_t mem[bim_params::bimNSets];
  uint16_t r_addr_d0;  // SRAM read address, latched only when R0_en
  bool s1_valid, s2_valid;
  bool u_valid, u_misp, u_repair, u_cfi_valid, u_taken, u_is_br, u_is_jal;
  uint8_t u_btb_misp, u_br_mask, u_cfi_idx, u_meta;
  uint16_t u_idx;
  bool doing_reset; uint16_t reset_idx;
  uint8_t s2_rdata;  // W x 2 bits
  uint16_t wb_idx[2]; uint8_t wb[2]; bool wb_enq;
  uint8_t f3_taken; uint8_t f3_meta;

  void init() override {
    memset(mem, 0, sizeof mem);
    r_addr_d0 = 0; s1_valid = s2_valid = false;
    u_valid = u_misp = u_repair = u_cfi_valid = u_taken = u_is_br = u_is_jal = false;
    u_btb_misp = u_br_mask = u_cfi_idx = u_meta = 0; u_idx = 0;
    doing_reset = false; reset_idx = 0; s2_rdata = 0;
    wb_idx[0] = wb_idx[1] = 0; wb[0] = wb[1] = 0; wb_enq = false;
    f3_taken = 0; f3_meta = 0;
  }
  uint8_t s2_resp() const {
    if (!s2_valid || doing_reset) return 0;
    uint8_t r = 0;
    for (int k = 0; k < W; k++) r |= ((s2_rdata >> (2 * k + 1)) & 1) << k;
    return r;
  }
  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    const uint64_t* in1 = &i.io_resp_in_0_f1_0_taken;
    const uint64_t* in2 = &i.io_resp_in_0_f2_0_is_br;
    const uint64_t* in3 = &i.io_resp_in_0_f3_0_is_br;
    uint64_t* o1 = &o.io_resp_f1_0_taken;
    uint64_t* o2 = &o.io_resp_f2_0_taken;
    uint64_t* o3 = &o.io_resp_f3_0_taken;
    uint8_t r2 = s2_resp();
    for (int k = 0; k < W; k++) {
      // fields per out lane: taken, is_br, is_jal, predicted_pc_valid, predicted_pc_bits
      const uint64_t* a = in1 + k * IN_F1_STRIDE;
      uint64_t* b = o1 + k * OUT_STRIDE;
      for (int f = 0; f < 5; f++) b[f] = a[f];
      const uint64_t* a2 = in2 + k * IN_F23_STRIDE;
      uint64_t* b2 = o2 + k * OUT_STRIDE;
      b2[0] = (r2 >> k) & 1;
      for (int f = 0; f < 4; f++) b2[1 + f] = a2[f];
      const uint64_t* a3 = in3 + k * IN_F23_STRIDE;
      uint64_t* b3 = o3 + k * OUT_STRIDE;
      b3[0] = (f3_taken >> k) & 1;
      for (int f = 0; f < 4; f++) b3[1 + f] = a3[f];
    }
    o.io_f3_meta[0] = f3_meta; o.io_f3_meta[1] = 0;
  }
  void latch() override {
    auto& i = ports.in;
    uint8_t rdata = mem[r_addr_d0];
    uint16_t uidx = u_idx & IM;
    bool hit0 = !doing_reset && wb_idx[0] == uidx;
    bool hit1 = !doing_reset && wb_idx[1] == uidx;
    bool hit = hit0 || hit1;
    uint8_t wmask = 0, wdata = 0;
    for (int k = 0; k < W; k++) {
      bool sel = u_cfi_valid && u_cfi_idx == k;
      bool br = (u_br_mask >> k) & 1;
      if (br || sel) wmask |= 1 << k;
      bool taken = sel && ((u_is_br && br && u_taken) || u_is_jal);
      uint8_t old = hit ? ((hit0 ? wb[0] : wb[1]) >> (2 * k)) & 3 : (u_meta >> (2 * k)) & 3;
      uint8_t nv;
      if (old == 3 && taken) nv = 3;
      else if (old == 0 && !taken) nv = 0;
      else nv = taken ? (old + 1) & 3 : (old - 1) & 3;
      wdata |= nv << (2 * k);
    }
    bool gen = !(u_misp || u_repair) && u_btb_misp == 0;
    bool gen0 = wmask && u_valid && gen;
    if (doing_reset) mem[reset_idx] = RESET_ROW;
    else if (u_valid && gen) {
      uint8_t m = 0;
      for (int k = 0; k < W; k++) if ((wmask >> k) & 1) m |= 3 << (2 * k);
      mem[uidx] = (mem[uidx] & ~m) | (wdata & m);
    }
    if (gen0 && !hit) wb_idx[wb_enq] = uidx;
    if (gen0) {
      if (hit) wb[hit0 ? 0 : 1] = wdata;
      else wb[wb_enq] = wdata;
    }
    f3_taken = s2_resp();
    f3_meta = s2_rdata;
    s2_rdata = rdata;
    if (i.reset) { doing_reset = true; reset_idx = 0; wb_enq = false; }
    else {
      bool dr = reset_idx != IM && doing_reset;
      reset_idx = (reset_idx + doing_reset) & IM;
      doing_reset = dr;
      if (gen0 && !hit) wb_enq = !wb_enq;
    }
    s2_valid = s1_valid; s1_valid = i.io_f0_valid;
    if (i.io_f0_valid) r_addr_d0 = (i.io_f0_pc >> SH) & IM;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update;
    u_repair = i.io_update_bits_is_repair_update; u_btb_misp = i.io_update_bits_btb_mispredicts;
    u_br_mask = i.io_update_bits_br_mask; u_cfi_valid = i.io_update_bits_cfi_idx_valid;
    u_cfi_idx = i.io_update_bits_cfi_idx_bits; u_taken = i.io_update_bits_cfi_taken;
    u_is_br = i.io_update_bits_cfi_is_br; u_is_jal = i.io_update_bits_cfi_is_jal;
    u_meta = i.io_update_bits_meta[0] & ROW_MASK;
    u_idx = (i.io_update_bits_pc >> SH) & IM;
  }
};
