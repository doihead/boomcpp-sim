#pragma once
#include <cstddef>
#include <cstring>
#include "kernel/module.hh"
#include "BIMBranchPredictorBank_ports.hh"

// ---- configuration (Chisel parameters) ----
namespace bim_params {
constexpr int fetchWidth = 8;          // BoomCoreParams.fetchWidth
constexpr int nBanks = 2;              // frontendBanks
constexpr int coreInstBytes = 2;       // RVC
constexpr int nSets = 2048;            // BoomBIMParams.nSets
constexpr int nWrBypassEntries = 2;
// derived (HasBoomFrontendParameters)
constexpr int bankWidth = fetchWidth / nBanks;
constexpr int fetchBytes = fetchWidth * coreInstBytes;
constexpr int log2c(int x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }
constexpr int idxShift = log2c(fetchBytes);   // fetchIdx(pc) = pc >> log2(fetchBytes)
constexpr uint32_t idxMask = nSets - 1;
static_assert(bankWidth * 2 <= 32, "row packed in uint32_t");
}

struct BIMBranchPredictorBankModel : boomcpp::Module<BIMBranchPredictorBankPorts> {
  static constexpr int W = bim_params::bankWidth;
  using Row = uint32_t;  // bankWidth x 2-bit counters
  static constexpr Row rowMask = (W * 2 >= 32) ? ~Row(0) : ((Row(1) << (W * 2)) - 1);

  Row mem[bim_params::nSets];
  uint32_t r_addr_d0;  // SRAM read address, latched only when R0_en
  bool s1_valid, s2_valid;
  bool u_valid, u_misp, u_repair, u_cfi_valid, u_taken, u_is_br, u_is_jal;
  uint32_t u_btb_misp, u_br_mask, u_cfi_idx; Row u_meta;
  uint32_t u_idx;
  bool doing_reset; uint32_t reset_idx;
  Row s2_rdata;
  uint32_t wb_idx[bim_params::nWrBypassEntries]; Row wb[bim_params::nWrBypassEntries]; uint32_t wb_enq;
  uint32_t f3_taken; Row f3_meta;

  // Per-lane port fields are laid out as consecutive uint64_t groups.
  using In = decltype(ports.in); using Out = decltype(ports.out);
  static constexpr size_t kInF1 = offsetof(In, io_resp_in_0_f1_0_taken) / 8;
  static constexpr size_t kInF1S = (offsetof(In, io_resp_in_0_f1_1_taken) - offsetof(In, io_resp_in_0_f1_0_taken)) / 8;
  static constexpr size_t kInF2 = offsetof(In, io_resp_in_0_f2_0_is_br) / 8;
  static constexpr size_t kInF3 = offsetof(In, io_resp_in_0_f3_0_is_br) / 8;
  static constexpr size_t kInFS = (offsetof(In, io_resp_in_0_f2_1_is_br) - offsetof(In, io_resp_in_0_f2_0_is_br)) / 8;
  static constexpr size_t kOutF[3] = {offsetof(Out, io_resp_f1_0_taken) / 8, offsetof(Out, io_resp_f2_0_taken) / 8,
                                      offsetof(Out, io_resp_f3_0_taken) / 8};
  static constexpr size_t kOutS = (offsetof(Out, io_resp_f1_1_taken) - offsetof(Out, io_resp_f1_0_taken)) / 8;

  void init() override {
    memset(mem, 0, sizeof mem);
    r_addr_d0 = 0; s1_valid = s2_valid = false;
    u_valid = u_misp = u_repair = u_cfi_valid = u_taken = u_is_br = u_is_jal = false;
    u_btb_misp = u_br_mask = u_cfi_idx = 0; u_meta = 0; u_idx = 0;
    doing_reset = false; reset_idx = 0; s2_rdata = 0;
    for (int e = 0; e < bim_params::nWrBypassEntries; e++) { wb_idx[e] = 0; wb[e] = 0; }
    wb_enq = 0; f3_taken = 0; f3_meta = 0;
  }
  uint32_t s2_resp() const {
    if (!s2_valid || doing_reset) return 0;
    uint32_t r = 0;
    for (int w = 0; w < W; w++) r |= ((s2_rdata >> (2 * w + 1)) & 1) << w;
    return r;
  }
  void evaluate() override {
    const uint64_t* in = reinterpret_cast<const uint64_t*>(&ports.in);
    uint64_t* out = reinterpret_cast<uint64_t*>(&ports.out);
    // f1: taken, is_br, is_jal, pc_valid, pc_bits of all lanes pass straight through (one contiguous block)
    static_assert(kInF1S == 5 && kOutS == 5, "f1 lanes contiguous");
    memcpy(out + kOutF[0], in + kInF1, W * 5 * sizeof(uint64_t));
    const uint32_t t2 = s2_resp(), t3 = f3_taken;
    for (int w = 0; w < W; w++) {
      uint64_t* p2 = out + kOutF[1] + w * kOutS;
      uint64_t* p3 = out + kOutF[2] + w * kOutS;
      const uint64_t* b2 = in + kInF2 + w * kInFS;
      const uint64_t* b3 = in + kInF3 + w * kInFS;
      p2[0] = (t2 >> w) & 1; p3[0] = (t3 >> w) & 1;
      for (int k = 0; k < 4; k++) { p2[1 + k] = b2[k]; p3[1 + k] = b3[k]; }
    }
    ports.out.io_f3_meta[0] = f3_meta; ports.out.io_f3_meta[1] = 0;
  }
  void latch() override {
    using namespace bim_params;
    auto& i = ports.in;
    Row rdata = mem[r_addr_d0];
    bool gen0 = false, hit = false;
    if (doing_reset) {
      Row init = 0;
      for (int w = 0; w < W; w++) init |= Row(2) << (2 * w);
      mem[reset_idx] = init;
    }
    if (u_valid && !(u_misp || u_repair) && u_btb_misp == 0) {
      uint32_t uidx = u_idx & idxMask;
      int hit_e = -1;
      if (!doing_reset)
        for (int e = 0; e < nWrBypassEntries; e++) if (wb_idx[e] == uidx) { hit_e = e; break; }
      hit = hit_e >= 0;
      Row old_row = hit ? wb[hit_e] : u_meta;
      uint32_t wmask = 0; Row wdata = 0, bmask = 0;
      for (int w = 0; w < W; w++) {
        bool sel = u_cfi_valid && u_cfi_idx == (uint32_t)w;
        bool br = (u_br_mask >> w) & 1;
        if (br || sel) { wmask |= 1u << w; bmask |= Row(3) << (2 * w); }
        bool tk = sel && ((u_is_br && br && u_taken) || u_is_jal);
        uint32_t old = (old_row >> (2 * w)) & 3, nv;
        if (old == 3 && tk) nv = 3;
        else if (old == 0 && !tk) nv = 0;
        else nv = tk ? (old + 1) & 3 : (old - 1) & 3;
        wdata |= Row(nv) << (2 * w);
      }
      if (!doing_reset) mem[uidx] = (mem[uidx] & ~bmask) | (wdata & bmask);
      gen0 = wmask != 0;
      if (gen0) {
        if (hit) wb[hit_e] = wdata;
        else { wb_idx[wb_enq] = uidx; wb[wb_enq] = wdata; }
      }
    }
    f3_taken = s2_resp();
    f3_meta = s2_rdata;
    s2_rdata = rdata;
    if (i.reset) { doing_reset = true; reset_idx = 0; wb_enq = 0; }
    else {
      bool dr = reset_idx != idxMask && doing_reset;
      reset_idx = (reset_idx + doing_reset) & idxMask;
      doing_reset = dr;
      if (gen0 && !hit) wb_enq = (wb_enq + 1) % nWrBypassEntries;
    }
    s2_valid = s1_valid; s1_valid = i.io_f0_valid;
    if (i.io_f0_valid) r_addr_d0 = (i.io_f0_pc >> idxShift) & idxMask;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update;
    u_repair = i.io_update_bits_is_repair_update; u_btb_misp = i.io_update_bits_btb_mispredicts;
    u_br_mask = i.io_update_bits_br_mask; u_cfi_valid = i.io_update_bits_cfi_idx_valid;
    u_cfi_idx = i.io_update_bits_cfi_idx_bits; u_taken = i.io_update_bits_cfi_taken;
    u_is_br = i.io_update_bits_cfi_is_br; u_is_jal = i.io_update_bits_cfi_is_jal;
    u_meta = i.io_update_bits_meta[0] & rowMask;
    u_idx = (i.io_update_bits_pc >> idxShift) & idxMask;
  }
};
