#pragma once
#include <cstring>
#include <cstddef>
#include "kernel/module.hh"
#include "BTBBranchPredictorBank_ports.hh"

// ---- configuration (the only place configuration values live) ----
namespace btbp {
constexpr int log2c(uint64_t x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }
constexpr int fetchWidth = 8;        // BoomCoreParams.fetchWidth
constexpr int nBanks = 2;            // frontendBanks
constexpr int coreInstBytes = 2;     // RVC
constexpr int vaddrBits = 40;
// BTB params (BoomBTBParams defaults)
constexpr int nSets = 128, nWays = 2, offsetSz = 13, extendedNSets = 128;
// derived (as in the Chisel)
constexpr int bankWidth = fetchWidth / nBanks;
constexpr int fetchBytes = fetchWidth * coreInstBytes;
constexpr int idxShift = log2c(fetchBytes);           // fetchIdx = pc >> log2(fetchBytes)
constexpr int setBits = log2c(nSets);
constexpr int tagSz = vaddrBits - setBits - idxShift;
constexpr uint64_t VMASK = (vaddrBits == 64) ? ~0ull : ((1ull << vaddrBits) - 1);
constexpr uint32_t TAGMASK = (1u << tagSz) - 1;
constexpr uint32_t SETMASK = nSets - 1;
constexpr uint32_t LANEMASK = (1u << bankWidth) - 1;
static_assert(nWays == 2, "alloc_way below is the l=1 parity fold; generalize for nWays>2");
constexpr int64_t maxOff = (1ll << (offsetSz - 1)) - 1, minOff = -(1ll << (offsetSz - 1));
}

// BOOM v3 BTB bank: nSets x nWays x bankWidth, sync-read SRAMs.
struct BTBBranchPredictorBankModel : boomcpp::Module<BTBBranchPredictorBankPorts> {
  using P = BTBBranchPredictorBankPorts;
  // a response lane in the port struct: 5 consecutive fields
  struct Lane { uint64_t taken, is_br, is_jal, valid, bits; };
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f1_1_taken) - offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) == sizeof(Lane), "lane stride");
  static_assert(offsetof(decltype(P::out), io_resp_f1_1_taken) - offsetof(decltype(P::out), io_resp_f1_0_taken) == sizeof(Lane), "lane stride");

  // memories
  uint32_t meta[btbp::nWays][btbp::nSets][btbp::bankWidth];  // {is_br, tag}
  uint16_t btb[btbp::nWays][btbp::nSets][btbp::bankWidth];   // {offset, extended}
  uint64_t ebtb[btbp::extendedNSets];
  uint32_t r_addr;  // SRAM read address register (loads only when read enabled)
  // regs
  uint64_t s1_idx, s1_pc; bool s1_valid;
  bool u_valid, u_misp, u_repair, u_cfi_valid, u_cfi_taken;
  uint32_t u_btb_misp, u_br_mask, u_cfi_idx;
  uint64_t u_pc, u_target, u_idx; uint32_t u_way;
  uint32_t f3_reg_way, f3_way;
  bool doing_reset; uint32_t reset_idx;
  struct Slot {
    bool hit2, f2_valid, f2_br, f2_jal, jal2, hit2b, hit3, f3_valid, f3_br, f3_jal, jal3a, jal3;
    uint64_t f2_bits, f3_bits;
  } sl[btbp::bankWidth];

  void init() override {
    std::memset((void*)meta, 0, sizeof(meta)); std::memset(btb, 0, sizeof(btb)); std::memset(ebtb, 0, sizeof(ebtb));
    r_addr = 0; s1_idx = s1_pc = 0; s1_valid = false;
    u_valid = u_misp = u_repair = u_cfi_valid = u_cfi_taken = false; u_btb_misp = u_br_mask = u_cfi_idx = 0;
    u_pc = u_target = u_idx = 0; u_way = 0; f3_reg_way = f3_way = 0; doing_reset = false; reset_idx = 0;
    std::memset((void*)sl, 0, sizeof(sl));
  }

  const Lane* inl(int stage) const { return reinterpret_cast<const Lane*>(&ports.in.io_resp_in_0_f1_0_taken) + stage * btbp::bankWidth; }
  Lane* outl(int stage) { return reinterpret_cast<Lane*>(&ports.out.io_resp_f1_0_taken) + stage * btbp::bankWidth; }

  // f2 combinational values (mux of own regs vs incoming)
  bool f2v[btbp::bankWidth], f2br[btbp::bankWidth], f2jal[btbp::bankWidth]; uint64_t f2bits[btbp::bankWidth];

  void evaluate() override {
    const Lane* i1 = inl(0); const Lane* i2 = inl(1); const Lane* i3 = inl(2);
    Lane* o1 = outl(0); Lane* o2 = outl(1); Lane* o3 = outl(2);
    for (int k = 0; k < btbp::bankWidth; k++) {
      o1[k] = i1[k];
      const Slot& s = sl[k];
      f2v[k] = s.hit2 ? s.f2_valid : (bool)i2[k].valid;
      f2bits[k] = s.hit2 ? s.f2_bits : i2[k].bits;
      f2br[k] = s.hit2 ? s.f2_br : (bool)i2[k].is_br;
      f2jal[k] = s.hit2 ? s.f2_jal : (bool)i2[k].is_jal;
      o2[k].taken = (s.hit2 && s.jal2) | i2[k].taken;
      o2[k].is_br = f2br[k]; o2[k].is_jal = f2jal[k]; o2[k].valid = f2v[k]; o2[k].bits = f2bits[k];
      o3[k].taken = (s.hit3 && s.jal3) | i3[k].taken;
      o3[k].is_br = s.hit3 ? s.f3_br : (bool)i3[k].is_br;
      o3[k].is_jal = s.hit3 ? s.f3_jal : (bool)i3[k].is_jal;
      o3[k].valid = s.hit3 ? s.f3_valid : (bool)i3[k].valid;
      o3[k].bits = s.hit3 ? s.f3_bits : i3[k].bits;
    }
    ports.out.io_f3_meta[0] = f3_way; ports.out.io_f3_meta[1] = 0;
  }

  void latch() override {
    using namespace btbp;
    auto& i = ports.in;
    // ---- s1 stage (read data from SRAMs) ----
    const uint64_t e = ebtb[r_addr % extendedNSets];
    const uint32_t tag = (uint32_t)(s1_idx >> setBits) & TAGMASK;
    uint32_t hit_ways = 0;  // OR over slots of the per-way hit vectors
    bool alloc = __builtin_parityll(s1_idx >> setBits);
    for (int k = 0; k < bankWidth; k++) {
      int way = -1;
      for (int w = 0; w < nWays; w++) {
        alloc ^= __builtin_parity(meta[w][r_addr][k] & TAGMASK);
        if ((meta[w][r_addr][k] & TAGMASK) == tag) { hit_ways |= 1u << w; if (way < 0) way = w; }
      }
      bool hit = way >= 0;
      // Mux1H over ways; with no hit the RTL selects the last way's data
      int sw = hit ? way : nWays - 1;
      bool rv = !doing_reset && s1_valid && hit;
      uint16_t bd = btb[sw][r_addr][k];
      bool isbr = (meta[sw][r_addr][k] >> tagSz) & 1;
      bool jal = rv && !isbr;
      int64_t off = (int64_t)((uint64_t)(bd >> 1) << (64 - offsetSz)) >> (64 - offsetSz);
      Slot& s = sl[k];
      s.hit3 = s.hit2b; s.jal3 = s.jal3a;
      s.f3_valid = f2v[k]; s.f3_bits = f2bits[k]; s.f3_br = f2br[k]; s.f3_jal = f2jal[k];
      s.hit2 = hit; s.f2_valid = rv;
      s.f2_bits = (bd & 1) ? e : ((s1_pc + (uint64_t)off + (uint64_t)coreInstBytes * k) & VMASK);
      s.f2_br = rv && isbr; s.f2_jal = jal; s.jal2 = jal;
      s.hit2b = hit; s.jal3a = jal;
    }
    // write_way = PriorityEncoder(OR of hit_ohs) on a hit; alloc way (1-bit parity fold, nWays == 2) otherwise
    uint32_t nway = hit_ways ? (uint32_t)__builtin_ctz(hit_ways) : (uint32_t)alloc;
    f3_way = f3_reg_way; f3_reg_way = nway;

    // ---- writes ----
    uint64_t diff = (u_target - (u_pc + (uint64_t)coreInstBytes * u_cfi_idx)) & VMASK;
    int64_t sd = (int64_t)(diff << (64 - vaddrBits)) >> (64 - vaddrBits);
    bool ext = sd > maxOff || sd < minOff;
    bool gen0 = !(u_misp | u_repair) && u_btb_misp == 0;
    uint32_t wbtb = (u_cfi_valid && u_valid && u_cfi_taken && gen0) ? (1u << u_cfi_idx) & LANEMASK : 0;
    uint32_t addr = doing_reset ? reset_idx : (uint32_t)(u_idx & SETMASK);
    uint32_t mask1 = doing_reset ? LANEMASK : wbtb;
    uint32_t mask6 = doing_reset ? LANEMASK : ((wbtb | u_br_mask) & (((u_valid && gen0) ? LANEMASK : 0) | ((u_valid ? LANEMASK : 0) & u_btb_misp)));
    uint16_t bdat = doing_reset ? 0 : (uint16_t)(((diff & ((1u << offsetSz) - 1)) << 1) | ext);
    uint32_t utag = (uint32_t)(u_idx >> setBits) & TAGMASK;
    for (int w = 0; w < nWays; w++) {
      if (!(doing_reset || (uint32_t)w == u_way)) continue;
      for (int k = 0; k < bankWidth; k++) {
        if ((mask1 >> k) & 1) btb[w][addr][k] = bdat;
        if ((mask6 >> k) & 1) meta[w][addr][k] = doing_reset ? 0 : ((((u_br_mask >> k) & 1u) << tagSz) | (((u_btb_misp >> k) & 1) ? 0 : utag));
      }
    }
    if (wbtb && ext) ebtb[u_idx % extendedNSets] = u_target;

    // ---- registers ----
    if (i.io_f0_valid) r_addr = (uint32_t)(i.io_f0_pc >> idxShift) & SETMASK;
    s1_idx = (i.io_f0_pc & VMASK) >> idxShift; s1_valid = i.io_f0_valid; s1_pc = i.io_f0_pc;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update; u_repair = i.io_update_bits_is_repair_update;
    u_btb_misp = i.io_update_bits_btb_mispredicts; u_pc = i.io_update_bits_pc; u_br_mask = i.io_update_bits_br_mask;
    u_cfi_valid = i.io_update_bits_cfi_idx_valid; u_cfi_idx = i.io_update_bits_cfi_idx_bits; u_cfi_taken = i.io_update_bits_cfi_taken;
    u_target = i.io_update_bits_target; u_way = i.io_update_bits_meta[0] & ((1u << log2c(nWays)) - 1);
    u_idx = (i.io_update_bits_pc & VMASK) >> idxShift;
    if (i.reset) { doing_reset = true; reset_idx = 0; }
    else { bool d = doing_reset; doing_reset = reset_idx != SETMASK && d; reset_idx = (reset_idx + d) & SETMASK; }
  }
};
