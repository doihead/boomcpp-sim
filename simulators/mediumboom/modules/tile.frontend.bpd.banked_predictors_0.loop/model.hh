#pragma once
#include "kernel/module.hh"
#include "LoopBranchPredictorBank_ports.hh"
#include <cstring>
#include "params.hh"
// LoopBranchPredictorBank: bankWidth LoopBranchPredictorColumns, nSets sets each.
namespace P = loopbank_params;
struct LoopBranchPredictorBankModel : boomcpp::Module<LoopBranchPredictorBankPorts> {
  static constexpr int W = P::bankWidth;
  struct Entry { uint16_t tag; uint8_t conf, age; uint16_t p_cnt, s_cnt; };
  struct Col {
    Entry e[P::nSets];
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

  inline uint16_t umeta(int w) const { return (u_meta_lo >> (P::nCtrBits * w)) & P::ctrMask; }
  inline bool urep(int w) const { return u_valid && ((u_brmask >> w) & 1) && u_rep; }
  inline bool umis(int w) const { return u_valid && ((u_brmask >> w) & 1) && u_misp && u_cfi; }

  using In = decltype(LoopBranchPredictorBankPorts::in);
  using Out = decltype(LoopBranchPredictorBankPorts::out);
  using IP = uint64_t In::*; using OP = uint64_t Out::*;
#define LB_PT(st, f) {&In::io_resp_in_0_##st##_0_##f, &In::io_resp_in_0_##st##_1_##f, &In::io_resp_in_0_##st##_2_##f, &In::io_resp_in_0_##st##_3_##f}
#define LB_PO(st, f) {&Out::io_resp_##st##_0_##f, &Out::io_resp_##st##_1_##f, &Out::io_resp_##st##_2_##f, &Out::io_resp_##st##_3_##f}
  // per-lane passthrough port tables: (in, out) pairs
  static constexpr int NPASS = 14;
  static inline const IP pass_in[NPASS][W] = {
    LB_PT(f1, taken), LB_PT(f1, is_br), LB_PT(f1, is_jal), LB_PT(f1, predicted_pc_valid), LB_PT(f1, predicted_pc_bits),
    LB_PT(f2, taken), LB_PT(f2, is_br), LB_PT(f2, is_jal), LB_PT(f2, predicted_pc_valid), LB_PT(f2, predicted_pc_bits),
    LB_PT(f3, is_br), LB_PT(f3, is_jal), LB_PT(f3, predicted_pc_valid), LB_PT(f3, predicted_pc_bits)};
  static inline const OP pass_out[NPASS][W] = {
    LB_PO(f1, taken), LB_PO(f1, is_br), LB_PO(f1, is_jal), LB_PO(f1, predicted_pc_valid), LB_PO(f1, predicted_pc_bits),
    LB_PO(f2, taken), LB_PO(f2, is_br), LB_PO(f2, is_jal), LB_PO(f2, predicted_pc_valid), LB_PO(f2, predicted_pc_bits),
    LB_PO(f3, is_br), LB_PO(f3, is_jal), LB_PO(f3, predicted_pc_valid), LB_PO(f3, predicted_pc_bits)};
  static inline const IP f3_taken_in[W] = LB_PT(f3, taken);
  static inline const OP f3_taken_out[W] = LB_PO(f3, taken);
  static inline const IP f2_isbr_in[W] = LB_PT(f2, is_br);
  static inline const IP f2_pcv_in[W] = LB_PT(f2, predicted_pc_valid);
#undef LB_PT
#undef LB_PO
  static_assert(P::bankWidth == 4, "port tables list 4 lanes; regenerate for a different bankWidth");

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    for (int k = 0; k < NPASS; k++) for (int w = 0; w < W; w++) o.*pass_out[k][w] = i.*pass_in[k][w];
    const uint16_t f3_tag = (f3_idx >> P::setBits) & P::tagMask;
    for (int w = 0; w < W; w++) {
      const Col& c = col[w];
      uint16_t s = (urep(w) && u_idx == f3_idx) ? umeta(w) : c.f3_entry.s_cnt;
      f3_scnt[w] = s;
      bool flip = c.f3_entry.tag == f3_tag && s == c.f3_entry.p_cnt && c.f3_entry.conf == P::confMax;
      const uint64_t pin = i.*f3_taken_in[w];
      o.*f3_taken_out[w] = flip ? !pin : pin;
    }
    uint64_t meta = 0;
    for (int w = 0; w < W; w++) meta |= (uint64_t)f3_scnt[w] << (P::nCtrBits * w);
    o.io_f3_meta[0] = meta;
    o.io_f3_meta[1] = 0;
  }

  void latch() override {
    auto& i = ports.in;
    const uint16_t f4_tag = (f4_idx >> P::setBits) & P::tagMask;
    const uint16_t utag = (u_idx >> P::setBits) & P::tagMask;
    for (int w = 0; w < W; w++) {
      Col& c = col[w];
      const bool rep = urep(w), mis = umis(w);
      const uint16_t um = umeta(w);
      // f2 read with bypass
      Entry f2e = c.e[s2_idx & P::setMask];
      if (rep && u_idx == s2_idx) f2e.s_cnt = um;
      else if (mis && u_idx == s2_idx) f2e.s_cnt = 0;
      const bool f3_fire = s3_valid && ((s3_mask >> w) & 1) && i.io_f3_fire && fire_reg[w];
      // update path reads pre-write entries
      const Entry entry = c.e[u_idx & P::setMask];
      Entry we = entry;
      bool uwrite = false;
      if (mis && !c.doing_reset) {
        bool tm = entry.tag == utag, cm = entry.p_cnt == um;
        if (entry.conf == P::confMax && tm) { we.s_cnt = 0; we.conf = 0; }
        else if (entry.conf == P::confMax && !tm) {}
        else if (entry.conf != 0 && tm && cm) { we.conf = (entry.conf + 1) & P::confMax; we.s_cnt = 0; }
        else if (entry.conf != 0 && tm && !cm) { we.conf = 0; we.s_cnt = 0; we.p_cnt = um; }
        else if (entry.conf != 0 && !tm && entry.age == 0) { we.tag = utag; we.conf = 1; we.s_cnt = 0; we.p_cnt = um; }
        else if (entry.conf != 0 && !tm && entry.age != 0) { we.age = entry.age - 1; }
        else if (entry.conf == 0 && tm && cm) { we.conf = 1; we.age = P::ageMax; we.s_cnt = 0; }
        else if (entry.conf == 0 && tm && !cm) { we.p_cnt = um; we.age = P::ageMax; we.s_cnt = 0; }
        else if (entry.conf == 0 && !tm) { we.tag = utag; we.conf = 1; we.age = P::ageMax; we.s_cnt = 0; we.p_cnt = um; }
        uwrite = true;
      } else if (rep && !c.doing_reset) {
        if (entry.tag == utag && !(c.f4_fire && u_idx == f4_idx)) { we.s_cnt = um; uwrite = true; }
      }
      // f4 write
      if (c.f4_fire && c.f4_entry.tag == f4_tag) {
        Entry& t = c.e[f4_idx & P::setMask];
        if (c.f4_scnt == c.f4_entry.p_cnt && c.f4_entry.conf == P::confMax) { t.age = P::ageMax; t.s_cnt = 0; }
        else { t.s_cnt = (c.f4_scnt + 1) & P::ctrMask; t.age = c.f4_entry.age == P::ageMax ? P::ageMax : c.f4_entry.age + 1; }
      }
      if (uwrite) c.e[u_idx & P::setMask] = we;
      if (c.doing_reset) c.e[c.reset_idx] = Entry{0, 0, 0, 0, 0};
      // pipeline regs
      c.f4_fire = f3_fire;
      c.f4_entry = c.f3_entry;
      c.f4_scnt = f3_scnt[w];
      c.f3_entry = f2e;
      if (i.reset) { c.doing_reset = true; c.reset_idx = 0; }
      else {
        bool was_last = c.reset_idx == P::nSets - 1;
        c.reset_idx = (c.reset_idx + c.doing_reset) & P::setMask;
        if (was_last) c.doing_reset = false;
      }
      fire_reg[w] = (i.*f2_pcv_in[w]) & (i.*f2_isbr_in[w]);
    }
    f4_idx = f3_idx; f3_idx = s2_idx;
    s2_idx = s1_idx; s1_idx = (i.io_f0_pc >> P::idxShift) & P::idxMask;
    s3_valid = s2_valid; s2_valid = s1_valid; s1_valid = i.io_f0_valid;
    s3_mask = s2_mask; s2_mask = s1_mask; s1_mask = i.io_f0_mask;
    u_valid = i.io_update_valid; u_misp = i.io_update_bits_is_mispredict_update;
    u_rep = i.io_update_bits_is_repair_update; u_brmask = i.io_update_bits_br_mask;
    u_cfi = i.io_update_bits_cfi_mispredicted; u_meta_lo = i.io_update_bits_meta[0];
    u_idx = (i.io_update_bits_pc >> P::idxShift) & P::idxMask;
  }
};
