#pragma once
#include "kernel/module.hh"
#include "LoopBranchPredictorBank_ports.hh"
#include <cstddef>
#include <cstring>

// ---- configuration (BOOM / LoopBranchPredictor parameters) ----
namespace loopcfg {
constexpr int vaddrBits     = 40;
constexpr int fetchWidth    = 8;
constexpr int nBanks        = 2;   // frontendBanks
constexpr int coreInstBytes = 2;   // RVC
constexpr int nSets         = 16;  // LoopBranchPredictorBank columns
constexpr int tagSz         = 10;
constexpr int cntSz         = 10;  // s_cnt / p_cnt width (= per-column meta width)
constexpr int confSz        = 3;
constexpr int ageSz         = 3;

constexpr int log2c(int x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }
constexpr int fetchBytes = fetchWidth * coreInstBytes;
constexpr int bankWidth  = fetchWidth / nBanks;            // columns per bank
constexpr int idxShift   = log2c(fetchBytes);              // fetchIdx = pc >> log2(fetchBytes)
constexpr int idxBits    = vaddrBits - idxShift;
constexpr int setBits    = log2c(nSets);
constexpr uint64_t idxMask = (1ull << idxBits) - 1;
constexpr uint16_t tagMask = (1u << tagSz) - 1;
constexpr uint16_t cntMask = (1u << cntSz) - 1;
constexpr uint8_t  confMax = (1u << confSz) - 1;
constexpr uint8_t  ageMax  = (1u << ageSz) - 1;
}  // namespace loopcfg

// LoopBranchPredictorBank: bankWidth LoopBranchPredictorColumns, nSets sets each.
struct LoopBranchPredictorBankModel : boomcpp::Module<LoopBranchPredictorBankPorts> {
  static constexpr int W = loopcfg::bankWidth;

  // One lane of a BranchPrediction bundle as laid out in the port struct.
  struct Lane { uint64_t taken, is_br, is_jal, pc_valid, pc_bits; };
  using In = decltype(LoopBranchPredictorBankPorts::in);
  using Out = decltype(LoopBranchPredictorBankPorts::out);
  static_assert(offsetof(In, io_resp_in_0_f1_1_taken) - offsetof(In, io_resp_in_0_f1_0_taken) == sizeof(Lane));
  static_assert(offsetof(In, io_resp_in_0_f2_0_taken) - offsetof(In, io_resp_in_0_f1_0_taken) == W * sizeof(Lane));
  static_assert(offsetof(In, io_resp_in_0_f3_0_taken) - offsetof(In, io_resp_in_0_f2_0_taken) == W * sizeof(Lane));
  static_assert(offsetof(Out, io_resp_f1_1_taken) - offsetof(Out, io_resp_f1_0_taken) == sizeof(Lane));
  static_assert(offsetof(Out, io_resp_f2_0_taken) - offsetof(Out, io_resp_f1_0_taken) == W * sizeof(Lane));
  static_assert(offsetof(Out, io_resp_f3_0_taken) - offsetof(Out, io_resp_f2_0_taken) == W * sizeof(Lane));
  static_assert(W * loopcfg::cntSz <= 64, "meta packing assumes one word");
  const Lane* in_f1() const { return reinterpret_cast<const Lane*>(&ports.in.io_resp_in_0_f1_0_taken); }
  const Lane* in_f2() const { return reinterpret_cast<const Lane*>(&ports.in.io_resp_in_0_f2_0_taken); }
  const Lane* in_f3() const { return reinterpret_cast<const Lane*>(&ports.in.io_resp_in_0_f3_0_taken); }
  Lane* out_f1() { return reinterpret_cast<Lane*>(&ports.out.io_resp_f1_0_taken); }
  Lane* out_f2() { return reinterpret_cast<Lane*>(&ports.out.io_resp_f2_0_taken); }
  Lane* out_f3() { return reinterpret_cast<Lane*>(&ports.out.io_resp_f3_0_taken); }

  struct Entry { uint16_t tag; uint8_t conf, age; uint16_t p_cnt, s_cnt; };
  struct Col {
    Entry e[loopcfg::nSets];
    bool doing_reset; uint8_t reset_idx;
    Entry f3_entry; bool f4_fire; Entry f4_entry; uint16_t f4_scnt;
  };
  Col col[W];
  // bank-level regs
  uint64_t s1_idx, s2_idx, f3_idx, f4_idx;
  bool s1_valid, s2_valid, s3_valid; uint8_t s1_mask, s2_mask, s3_mask;
  bool u_valid, u_misp, u_rep, u_cfi; uint8_t u_brmask; uint64_t u_meta_lo; uint64_t u_idx;
  bool fire_reg[W];
  // evaluate temporaries
  uint16_t f3_scnt[W];

  void init() override { std::memset((void*)col, 0, sizeof(col));
    s1_idx = s2_idx = f3_idx = f4_idx = 0; s1_valid = s2_valid = s3_valid = 0;
    s1_mask = s2_mask = s3_mask = 0; u_valid = u_misp = u_rep = u_cfi = 0; u_brmask = 0;
    u_meta_lo = 0; u_idx = 0; for (auto& f : fire_reg) f = 0; }

  static inline uint16_t tag_of(uint64_t idx) { return (idx >> loopcfg::setBits) & loopcfg::tagMask; }
  static inline unsigned set_of(uint64_t idx) { return idx & (loopcfg::nSets - 1); }
  inline uint16_t umeta(int w) const { return (u_meta_lo >> (loopcfg::cntSz * w)) & loopcfg::cntMask; }
  inline bool urep(int w) const { return u_valid && ((u_brmask >> w) & 1) && u_rep; }
  inline bool umis(int w) const { return u_valid && ((u_brmask >> w) & 1) && u_misp && u_cfi; }

  void evaluate() override {
    const Lane *if1 = in_f1(), *if2 = in_f2(), *if3 = in_f3();
    Lane *of1 = out_f1(), *of2 = out_f2(), *of3 = out_f3();
    const uint16_t f3_tag = tag_of(f3_idx);
    uint64_t meta = 0;
    for (int w = 0; w < W; w++) {
      of1[w] = if1[w]; of2[w] = if2[w]; of3[w] = if3[w];
      const Col& c = col[w];
      uint16_t s = (urep(w) && u_idx == f3_idx) ? umeta(w) : c.f3_entry.s_cnt;
      f3_scnt[w] = s;
      bool flip = c.f3_entry.tag == f3_tag && s == c.f3_entry.p_cnt && c.f3_entry.conf == loopcfg::confMax;
      of3[w].taken = flip ? !if3[w].taken : if3[w].taken;
      meta |= (uint64_t)s << (loopcfg::cntSz * w);
    }
    ports.out.io_f3_meta[0] = meta;
    ports.out.io_f3_meta[1] = 0;
  }

  void latch() override {
    using namespace loopcfg;
    auto& i = ports.in;
    const Lane* if2 = in_f2();
    const uint16_t f4_tag = tag_of(f4_idx);
    const uint16_t utag = tag_of(u_idx);
    for (int w = 0; w < W; w++) {
      Col& c = col[w];
      const bool rep = urep(w), mis = umis(w);
      const uint16_t um = umeta(w);
      // f2 read with bypass
      Entry f2e = c.e[set_of(s2_idx)];
      if (rep && u_idx == s2_idx) f2e.s_cnt = um;
      else if (mis && u_idx == s2_idx) f2e.s_cnt = 0;
      const bool f3_fire = s3_valid && ((s3_mask >> w) & 1) && i.io_f3_fire && fire_reg[w];
      // update path reads pre-write entries
      const Entry entry = c.e[set_of(u_idx)];
      Entry we = entry;
      bool uwrite = false;
      if (mis && !c.doing_reset) {
        bool tm = entry.tag == utag, cm = entry.p_cnt == um;
        if (entry.conf == confMax && tm) { we.s_cnt = 0; we.conf = 0; }
        else if (entry.conf == confMax && !tm) {}
        else if (entry.conf != 0 && tm && cm) { we.conf = (entry.conf + 1) & confMax; we.s_cnt = 0; }
        else if (entry.conf != 0 && tm && !cm) { we.conf = 0; we.s_cnt = 0; we.p_cnt = um; }
        else if (entry.conf != 0 && !tm && entry.age == 0) { we.tag = utag; we.conf = 1; we.s_cnt = 0; we.p_cnt = um; }
        else if (entry.conf != 0 && !tm && entry.age != 0) { we.age = entry.age - 1; }
        else if (entry.conf == 0 && tm && cm) { we.conf = 1; we.age = ageMax; we.s_cnt = 0; }
        else if (entry.conf == 0 && tm && !cm) { we.p_cnt = um; we.age = ageMax; we.s_cnt = 0; }
        else if (entry.conf == 0 && !tm) { we.tag = utag; we.conf = 1; we.age = ageMax; we.s_cnt = 0; we.p_cnt = um; }
        uwrite = true;
      } else if (rep && !c.doing_reset) {
        if (entry.tag == utag && !(c.f4_fire && u_idx == f4_idx)) { we.s_cnt = um; uwrite = true; }
      }
      // f4 write
      if (c.f4_fire && c.f4_entry.tag == f4_tag) {
        Entry& t = c.e[set_of(f4_idx)];
        if (c.f4_scnt == c.f4_entry.p_cnt && c.f4_entry.conf == confMax) { t.age = ageMax; t.s_cnt = 0; }
        else { t.s_cnt = (c.f4_scnt + 1) & cntMask; t.age = c.f4_entry.age == ageMax ? ageMax : c.f4_entry.age + 1; }
      }
      if (uwrite) c.e[set_of(u_idx)] = we;
      if (c.doing_reset) c.e[c.reset_idx] = Entry{0, 0, 0, 0, 0};
      // pipeline regs
      c.f4_fire = f3_fire;
      c.f4_entry = c.f3_entry;
      c.f4_scnt = f3_scnt[w];
      c.f3_entry = f2e;
      if (i.reset) { c.doing_reset = true; c.reset_idx = 0; }
      else {
        bool wasLast = c.reset_idx == nSets - 1;
        c.reset_idx = (c.reset_idx + c.doing_reset) & (nSets - 1);
        if (wasLast) c.doing_reset = false;
      }
      fire_reg[w] = if2[w].pc_valid & if2[w].is_br;
    }
    f4_idx = f3_idx; f3_idx = s2_idx;
    s2_idx = s1_idx; s1_idx = (i.io_f0_pc >> idxShift) & idxMask;
    s3_valid = s2_valid; s2_valid = s1_valid; s1_valid = i.io_f0_valid;
    s3_mask = s2_mask; s2_mask = s1_mask; s1_mask = i.io_f0_mask;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update;
    u_rep = i.io_update_bits_is_repair_update; u_brmask = i.io_update_bits_br_mask;
    u_cfi = i.io_update_bits_cfi_mispredicted; u_meta_lo = i.io_update_bits_meta[0];
    u_idx = (i.io_update_bits_pc >> idxShift) & idxMask;
  }
};
