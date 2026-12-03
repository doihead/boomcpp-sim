#pragma once
#include <cstddef>
#include <cstring>
#include "kernel/module.hh"
#include "BTBBranchPredictorBank_ports.hh"

// ---- configuration (Chisel parameters) ----
namespace btbp {
constexpr int fetchWidth    = 8;    // BoomCoreParams.fetchWidth
constexpr int nBanks        = 2;    // frontendBanks
constexpr int coreInstBytes = 2;    // RVC
constexpr int vaddrBits     = 40;
constexpr int nSets         = 128;  // BoomBTBParams
constexpr int nWays         = 2;
constexpr int offsetSz      = 13;
constexpr int extendedNSets = 128;

constexpr int log2c(int x) { int r = 0; while ((1 << r) < x) r++; return r; }
constexpr int bankWidth  = fetchWidth / nBanks;
constexpr int fetchShift = log2c(fetchWidth * coreInstBytes);           // fetchIdx = pc >> fetchShift
constexpr int setBits    = log2c(nSets);
constexpr int tagSz      = vaddrBits - setBits - log2c(fetchWidth) - 1;
constexpr uint64_t vaddrMask = (1ull << vaddrBits) - 1;
constexpr uint32_t tagMask   = (1u << tagSz) - 1;
constexpr uint32_t setMask   = nSets - 1;
constexpr uint32_t laneMask  = (1u << bankWidth) - 1;
static_assert(nWays == 2, "way select / alloc logic below assumes 2 ways");
static_assert(bankWidth <= 8, "lane masks held in uint8_t");
}

// BOOM v3 BTB bank: nSets x nWays x bankWidth slots, sync-read SRAMs.
struct BTBBranchPredictorBankModel : boomcpp::Module<BTBBranchPredictorBankPorts> {
  using P = BTBBranchPredictorBankPorts;
  static constexpr int W = btbp::bankWidth;
  // one lane of a BranchPrediction bundle as laid out in the port struct
  struct Pred { uint64_t taken, is_br, is_jal, valid, bits; };
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f2_0_taken) - offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) == W * sizeof(Pred), "lane layout");
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f3_0_taken) - offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) == 2 * W * sizeof(Pred), "lane layout");
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f1_1_taken) - offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) == sizeof(Pred), "lane layout");
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f1_0_predicted_pc_bits) - offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) == offsetof(Pred, bits), "lane layout");
  static_assert(offsetof(decltype(P::out), io_resp_f2_0_taken) - offsetof(decltype(P::out), io_resp_f1_0_taken) == W * sizeof(Pred), "lane layout");
  static_assert(offsetof(decltype(P::out), io_resp_f3_0_taken) - offsetof(decltype(P::out), io_resp_f1_0_taken) == 2 * W * sizeof(Pred), "lane layout");
  static_assert(offsetof(decltype(P::out), io_resp_f1_1_taken) - offsetof(decltype(P::out), io_resp_f1_0_taken) == sizeof(Pred), "lane layout");
  typedef Pred Stages[3][W];
  const Stages& rin() { return *reinterpret_cast<const Stages*>(&ports.in.io_resp_in_0_f1_0_taken); }
  Stages& rout() { return *reinterpret_cast<Stages*>(&ports.out.io_resp_f1_0_taken); }

  // memories
  uint32_t meta[btbp::nSets][btbp::nWays][W];  // {is_br, tag}; both ways of a set adjacent
  uint16_t btb[btbp::nSets][btbp::nWays][W];   // {offset, extended}
  uint64_t ebtb[btbp::extendedNSets];
  // sram read-port address register (loads only when R0_en)
  uint32_t r_addr;
  // regs
  uint64_t s1_idx, s1_pc; bool s1_valid;
  bool u_valid, u_misp, u_repair, u_cfi_valid, u_cfi_taken;
  uint8_t u_btb_misp, u_br_mask, u_cfi_idx;
  uint64_t u_pc, u_target, u_idx; bool u_meta0;
  bool f3_reg_way, f3_way;
  bool doing_reset; uint32_t reset_idx;
  // per slot pipeline, held as Pred records:
  //  f2r[k]: own f2 prediction (taken = jal2), applied when hit2 bit k set
  //  f3r[k]: own f3 prediction (taken = jal3), applied when hit3 bit k set
  // (hit2b == hit2 and jal3a == jal2 in the RTL, so hit3/jal3 are the previous hit2/jal2)
  uint8_t hit2m, hit3m;
  Pred f2r[W], f3r[W];
  // f2 combinational mux output from evaluate() (taken field unused), registered into f3 in latch()
  Pred f2mux[W];

  void init() override { std::memset((void*)this->meta, 0, sizeof(meta)); std::memset(btb, 0, sizeof(btb)); std::memset(ebtb, 0, sizeof(ebtb));
    r_addr = 0; s1_idx = s1_pc = 0; s1_valid = false;
    u_valid = u_misp = u_repair = u_cfi_valid = u_cfi_taken = false; u_btb_misp = u_br_mask = u_cfi_idx = 0;
    u_pc = u_target = u_idx = 0; u_meta0 = false; f3_reg_way = f3_way = false; doing_reset = false; reset_idx = 0;
    hit2m = hit3m = 0; std::memset(f2r, 0, sizeof(f2r)); std::memset(f3r, 0, sizeof(f3r)); std::memset(f2mux, 0, sizeof(f2mux)); }

  void evaluate() override {
    const Stages& ri = rin(); Stages& ro = rout();
    for (int k = 0; k < W; k++) {
      ro[0][k] = ri[0][k];
      const Pred& a = ri[1][k]; const Pred& b = ri[2][k];
      if ((hit2m >> k) & 1) {
        const Pred& s = f2r[k];
        f2mux[k] = s;
        ro[1][k] = Pred{ s.taken | a.taken, s.is_br, s.is_jal, s.valid, s.bits };
      } else {
        f2mux[k] = Pred{ 0, (bool)a.is_br, (bool)a.is_jal, (bool)a.valid, a.bits };
        ro[1][k] = Pred{ a.taken, (bool)a.is_br, (bool)a.is_jal, (bool)a.valid, a.bits };
      }
      if ((hit3m >> k) & 1) { const Pred& s = f3r[k]; ro[2][k] = Pred{ s.taken | b.taken, s.is_br, s.is_jal, s.valid, s.bits }; }
      else ro[2][k] = b;
    }
    ports.out.io_f3_meta[0] = f3_way; ports.out.io_f3_meta[1] = 0;
  }

  void latch() override {
    using namespace btbp;
    auto& i = ports.in;
    // ---- f3 <= f2 (mux output of this cycle, jal3 <= jal2) ----
    hit3m = hit2m;
    for (int k = 0; k < W; k++) { uint64_t j = f2r[k].taken; f3r[k] = f2mux[k]; f3r[k].taken = j; }
    // ---- s1 stage (read data from SRAMs) -> f2 regs ----
    const uint32_t (&mr)[nWays][W] = meta[r_addr];
    const uint16_t (&br)[nWays][W] = btb[r_addr];
    uint64_t e = ebtb[r_addr & (extendedNSets - 1)];
    uint32_t tag = (uint32_t)(s1_idx >> setBits) & tagMask;
    bool rvalid = !doing_reset && s1_valid;
    uint32_t px = tag;
    uint8_t hm = 0, oh0m = 0;
    for (int k = 0; k < W; k++) {
      uint32_t m0 = mr[0][k], m1 = mr[1][k];
      px ^= (m0 ^ m1) & tagMask;
      bool oh0 = (m0 & tagMask) == tag;
      bool hit = oh0 || (m1 & tagMask) == tag;
      hm |= (uint8_t)hit << k; oh0m |= (uint8_t)oh0 << k;
      bool rv = rvalid && hit;
      uint16_t bd = oh0 ? br[0][k] : br[1][k];
      bool isbr = ((oh0 ? m0 : m1) >> tagSz) & 1;
      bool jal = rv && !isbr;
      int64_t off = (int64_t)((uint64_t)(bd >> 1) << (64 - offsetSz)) >> (64 - offsetSz);
      Pred& s = f2r[k];
      s.taken = jal; s.is_br = rv && isbr; s.is_jal = jal; s.valid = rv;
      s.bits = (bd & 1) ? e : ((s1_pc + (uint64_t)off + coreInstBytes * k) & vaddrMask);
    }
    hit2m = hm;
    bool nway = hm ? !oh0m : __builtin_parity(px);
    f3_way = f3_reg_way; f3_reg_way = nway;

    // ---- writes ----
    // reset sweep clears a whole set (all ways, all lanes); otherwise only the updated lanes of one way
    if (doing_reset) { std::memset(btb[reset_idx], 0, sizeof(btb[0])); std::memset(meta[reset_idx], 0, sizeof(meta[0])); }
    if (u_valid) {
      bool gen0 = !(u_misp | u_repair) && u_btb_misp == 0;
      uint8_t wbtb = (u_cfi_valid && u_cfi_taken && gen0) ? (1 << u_cfi_idx) : 0;
      uint8_t mask6 = (wbtb | u_br_mask) & (gen0 ? laneMask : u_btb_misp);
      if (wbtb | mask6) {
        uint64_t diff = (u_target - (u_pc + coreInstBytes * u_cfi_idx)) & vaddrMask;
        int64_t sd = (int64_t)(diff << (64 - vaddrBits)) >> (64 - vaddrBits);
        bool ext = sd > ((1 << (offsetSz - 1)) - 1) || sd < -(1 << (offsetSz - 1));
        if (!doing_reset) {
          uint32_t addr = u_idx & setMask;
          uint16_t bdat = (uint16_t)(((diff & ((1u << offsetSz) - 1)) << 1) | ext);
          uint32_t utag = (uint32_t)(u_idx >> setBits) & tagMask;
          int w = u_meta0;
          for (int k = 0; k < W; k++) {
            if ((wbtb >> k) & 1) btb[addr][w][k] = bdat;
            if ((mask6 >> k) & 1) meta[addr][w][k] = (((u_br_mask >> k) & 1u) << tagSz) | (((u_btb_misp >> k) & 1) ? 0 : utag);
          }
        }
        if (wbtb && ext) ebtb[u_idx & (extendedNSets - 1)] = u_target;  // extended table write is not gated by reset
      }
    }

    // ---- registers ----
    if (i.io_f0_valid) r_addr = (i.io_f0_pc >> fetchShift) & setMask;
    s1_idx = i.io_f0_pc >> fetchShift; s1_valid = i.io_f0_valid; s1_pc = i.io_f0_pc;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update; u_repair = i.io_update_bits_is_repair_update;
    u_btb_misp = i.io_update_bits_btb_mispredicts; u_pc = i.io_update_bits_pc; u_br_mask = i.io_update_bits_br_mask;
    u_cfi_valid = i.io_update_bits_cfi_idx_valid; u_cfi_idx = i.io_update_bits_cfi_idx_bits; u_cfi_taken = i.io_update_bits_cfi_taken;
    u_target = i.io_update_bits_target; u_meta0 = i.io_update_bits_meta[0] & 1; u_idx = i.io_update_bits_pc >> fetchShift;
    if (i.reset) { doing_reset = true; reset_idx = 0; }
    else { bool d = doing_reset; doing_reset = reset_idx != setMask && d; reset_idx = (reset_idx + d) & setMask; }
  }
};
