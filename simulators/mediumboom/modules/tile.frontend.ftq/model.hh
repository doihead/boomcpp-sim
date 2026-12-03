#pragma once
#include <array>
#include <cstring>
#include "kernel/module.hh"
#include "FetchTargetQueue_ports.hh"
#include "params.hh"
// FetchTargetQueue (tile.frontend.ftq) model, transliterated from FetchTargetQueue.sv.
// All outputs depend on state only; evaluate() just exposes registers / SyncReadMem outputs.
struct FetchTargetQueueModel : boomcpp::Module<FetchTargetQueuePorts> {
  static constexpr unsigned N = ftq_params::ftqEntries;
  static constexpr unsigned MEMD = ftq_params::memDepth;
  static constexpr unsigned NB = ftq_params::nBanks;
  static constexpr unsigned CW = ftq_params::coreWidth;
  static constexpr uint64_t PCM = ftq_params::pcMask;
  struct Entry {
    uint8_t cfi_idx_valid, cfi_idx_bits, cfi_taken, cfi_mispredicted, cfi_type, br_mask;
    uint8_t cfi_is_call, cfi_is_ret, ras_idx, start_bank;
    uint64_t ras_top;
  };
  struct Ghist {
    uint64_t old_history;
    uint8_t cur_nt, new_nt, new_t, ras_idx;
  };
  using Meta = std::array<std::array<uint64_t, 2>, NB>;

  // Register-file storage (Reg(Vec)): out-of-range indices read element 0 (as elaborated).
  uint64_t pcs[N];
  Entry ram[N];
  // SyncReadMem storage: addressable by the full index width; never-written rows read 0.
  Meta meta[MEMD];
  Ghist ghist[MEMD];
  struct State {
    uint8_t bpd_ptr, deq_ptr, enq_ptr;
    uint8_t meta_addr, ghist0_addr, ghist1_addr;
    Ghist prev_ghist;
    uint8_t prev_cfi_idx_valid, prev_cfi_idx_bits, prev_cfi_taken, prev_br_mask, prev_is_call, prev_is_ret;
    uint64_t prev_pc;
    uint8_t first_empty;
    uint8_t ras_update; uint64_t ras_update_pc; uint8_t ras_update_idx;
    uint8_t bpd_update_mispredict, bpd_update_repair, bpd_repair_idx, bpd_end_idx;
    uint64_t bpd_repair_pc;
    Entry bpd_entry;
    uint64_t bpd_pc, bpd_target;
    uint8_t REG, bpd_repair_idx_REG, bpd_end_idx_REG, REG_1, do_commit_update_REG, REG_2;
    uint8_t bpdupd_valid_REG, bpdupd_mispred_REG, bpdupd_repair_REG, enq_ready_REG, REG_3, REG_4;
    Entry prev_entry_REG;
    Entry ram_REG;
    Entry gp0_entry, gp1_entry;
    uint64_t gp0_pc, gp0_next_pc, gp0_com_pc, gp1_pc;
    uint8_t gp0_next_val;
    uint64_t dbg_pc[CW];
  } s;

  static uint8_t rd(uint64_t idx) { return idx < N ? (uint8_t)idx : 0; }
  static uint8_t wrap_inc(uint8_t x) { return x == N - 1 ? 0 : (uint8_t)((x + 1) & ftq_params::ftqIdxMask); }
  static unsigned mask_lower_idx(unsigned idx) { return ((2u << idx) - 1) & ftq_params::fetchMask; }
  static uint8_t bank_of(uint64_t pc) {
    return NB == 1 ? 0 : (uint8_t)((pc >> ftq_params::log2c(ftq_params::bankBytes)) & 1);
  }
  static bool may_not_be_dual_banked(uint64_t pc) {
    constexpr unsigned per_block = ftq_params::cacheBlockBytes / ftq_params::bankBytes;
    return ((pc >> ftq_params::log2c(ftq_params::bankBytes)) & (per_block - 1)) == per_block - 1;
  }

  void init() override {
    std::memset(&s, 0, sizeof(s));
    std::memset(pcs, 0, sizeof(pcs)); std::memset(ram, 0, sizeof(ram));
    std::memset(meta, 0, sizeof(meta)); std::memset(ghist, 0, sizeof(ghist));
  }

  void evaluate() override {
    auto& o = ports.out;
    o.io_enq_ready = s.enq_ready_REG;
    o.io_enq_idx = s.enq_ptr;
    o.io_get_ftq_pc_0_entry_cfi_idx_valid = s.gp0_entry.cfi_idx_valid;
    o.io_get_ftq_pc_0_entry_cfi_idx_bits = s.gp0_entry.cfi_idx_bits;
    o.io_get_ftq_pc_0_entry_ras_idx = s.gp0_entry.ras_idx;
    o.io_get_ftq_pc_0_entry_start_bank = s.gp0_entry.start_bank;
    o.io_get_ftq_pc_0_pc = s.gp0_pc;
    o.io_get_ftq_pc_0_com_pc = s.gp0_com_pc;
    o.io_get_ftq_pc_0_next_val = s.gp0_next_val;
    o.io_get_ftq_pc_0_next_pc = s.gp0_next_pc;
    o.io_get_ftq_pc_1_entry_cfi_idx_bits = s.gp1_entry.cfi_idx_bits;
    o.io_get_ftq_pc_1_entry_br_mask = s.gp1_entry.br_mask;
    o.io_get_ftq_pc_1_entry_cfi_is_call = s.gp1_entry.cfi_is_call;
    o.io_get_ftq_pc_1_entry_cfi_is_ret = s.gp1_entry.cfi_is_ret;
    o.io_get_ftq_pc_1_entry_start_bank = s.gp1_entry.start_bank;
    const Ghist& g1 = ghist[s.ghist1_addr];
    o.io_get_ftq_pc_1_ghist_old_history = g1.old_history;
    o.io_get_ftq_pc_1_ghist_current_saw_branch_not_taken = g1.cur_nt;
    o.io_get_ftq_pc_1_ghist_new_saw_branch_not_taken = g1.new_nt;
    o.io_get_ftq_pc_1_ghist_new_saw_branch_taken = g1.new_t;
    o.io_get_ftq_pc_1_ghist_ras_idx = g1.ras_idx;
    o.io_get_ftq_pc_1_pc = s.gp1_pc;
#define X(w) &o.io_debug_fetch_pc_##w,
    uint64_t* dbg_out[] = {FTQ_CORE_LANES(X)};
#undef X
    static_assert(sizeof(dbg_out) / sizeof(dbg_out[0]) == CW, "debug_fetch_pc lanes != coreWidth");
    for (unsigned w = 0; w < CW; ++w) *dbg_out[w] = s.dbg_pc[w];
    const Entry& be = s.bpd_entry;
    o.io_bpdupdate_valid = s.REG_2 && !s.first_empty && (be.cfi_idx_valid || be.br_mask) &&
                           !(s.bpdupd_valid_REG && s.bpd_pc == s.bpd_repair_pc);
    o.io_bpdupdate_bits_is_mispredict_update = s.bpdupd_mispred_REG;
    o.io_bpdupdate_bits_is_repair_update = s.bpdupd_repair_REG;
    o.io_bpdupdate_bits_pc = s.bpd_pc;
    o.io_bpdupdate_bits_br_mask =
        (be.cfi_idx_valid ? mask_lower_idx(be.cfi_idx_bits) : ftq_params::fetchMask) & be.br_mask;
    o.io_bpdupdate_bits_cfi_idx_valid = be.cfi_idx_valid;
    o.io_bpdupdate_bits_cfi_idx_bits = be.cfi_idx_bits;
    o.io_bpdupdate_bits_cfi_taken = be.cfi_taken;
    o.io_bpdupdate_bits_cfi_mispredicted = be.cfi_mispredicted;
    o.io_bpdupdate_bits_cfi_is_br = (be.br_mask >> be.cfi_idx_bits) & 1;
    o.io_bpdupdate_bits_cfi_is_jal = be.cfi_type == 2 || be.cfi_type == 3;
    const Ghist& g0 = ghist[s.ghist0_addr];
    o.io_bpdupdate_bits_ghist_old_history = g0.old_history;
    o.io_bpdupdate_bits_target = s.bpd_target;
#define X(b) &o.io_bpdupdate_bits_meta_##b,
    std::array<uint64_t, 2>* meta_out[] = {FTQ_BANK_LANES(X)};
#undef X
    static_assert(sizeof(meta_out) / sizeof(meta_out[0]) == NB, "bpd meta lanes != nBanks");
    for (unsigned b = 0; b < NB; ++b) *meta_out[b] = meta[s.meta_addr][b];
    o.io_ras_update = s.ras_update;
    o.io_ras_update_idx = s.ras_update_idx;
    o.io_ras_update_pc = s.ras_update_pc;
  }

  // GlobalHistory.update(prev_entry.br_mask, prev_entry.cfi_taken, is_br, cfi_idx, cfi_valid, prev_pc, call, ret)
  static Ghist ghist_update(const State& c) {
    using namespace ftq_params;
    const Ghist& g = c.prev_ghist;
    unsigned idx = c.prev_cfi_idx_bits & cfiIdxMask;
    unsigned oh = 1u << idx;
    bool valid = c.prev_cfi_idx_valid, taken = c.prev_cfi_taken;
    bool is_br = (c.prev_br_mask >> idx) & 1;
    unsigned ntb = c.prev_br_mask & (valid ? (mask_lower_idx(idx) & ~((is_br && taken) ? oh : 0u)) : fetchMask);
    Ghist n{};
    n.cur_nt = 0;
    if constexpr (NB == 1) {
      uint64_t h = g.old_history;
      bool saw_nt = ntb != 0 || g.cur_nt;
      n.old_history = (is_br && taken && valid) ? (h << 1 | 1) : saw_nt ? (h << 1) : h;
      n.new_nt = 0; n.new_t = 0;
    } else {
      uint64_t base = g.new_t ? (g.old_history << 1 | 1) : g.new_nt ? (g.old_history << 1) : g.old_history;
      bool in0 = valid && taken && idx < bankWidth;
      bool ignore = in0 || may_not_be_dual_banked(c.prev_pc);
      bool fbsnt = (ntb & bankMask) != 0 || g.cur_nt;
      if (ignore) {
        n.old_history = base;
        n.new_nt = fbsnt;
        n.new_t = is_br && in0;
      } else {
        n.old_history = (is_br && in0) ? (base << 1 | 1) : fbsnt ? (base << 1) : base;
        n.new_nt = (ntb >> bankWidth) != 0;
        n.new_t = valid && taken && is_br && !in0;
      }
    }
    if (valid && c.prev_is_call) n.ras_idx = (g.ras_idx + 1) & rasIdxMask;
    else if (valid && c.prev_is_ret) n.ras_idx = (g.ras_idx - 1) & rasIdxMask;
    else n.ras_idx = g.ras_idx;
    return n;
  }

  // In-place commit: every register's new value is computed from pre-edge values (read into locals
  // or read before the field is overwritten), so the result equals a full next-state copy.
  void latch() override {
    using namespace ftq_params;
    const auto& i = ports.in;

    // pre-edge scalars
    const bool redir = i.io_redirect_valid;
    const uint8_t rb = i.io_redirect_bits & ftqIdxMask;
    const bool do_enq = s.enq_ready_REG && i.io_enq_valid;
    const uint8_t o_bpd_ptr = s.bpd_ptr, o_deq_ptr = s.deq_ptr, o_enq_ptr = s.enq_ptr;
    const bool o_upd_mis = s.bpd_update_mispredict, o_upd_rep = s.bpd_update_repair;
    const uint8_t o_repair_idx = s.bpd_repair_idx;
    const bool o_REG = s.REG, o_REG_1 = s.REG_1, o_REG_2 = s.REG_2, o_REG_3 = s.REG_3;
    const uint64_t o_bpd_pc = s.bpd_pc;
    const uint8_t bpd_idx = redir ? rb : (o_upd_rep || o_upd_mis) ? o_repair_idx : o_bpd_ptr;
    const uint8_t o_bpd_ptr_inc = wrap_inc(o_bpd_ptr), o_enq_inc = wrap_inc(o_enq_ptr);
    const bool do_commit_update = !o_upd_mis && !o_upd_rep && o_bpd_ptr != o_deq_ptr &&
                                  o_enq_ptr != o_bpd_ptr_inc && !i.io_brupdate_b2_mispredict && !redir &&
                                  !s.do_commit_update_REG;

    const uint8_t new_br_mask = (i.io_enq_bits_br_mask & i.io_enq_bits_mask) & fetchMask;
    Ghist ng;
    if (do_enq) {
      if (i.io_enq_bits_ghist_current_saw_branch_not_taken) {
        ng.old_history = i.io_enq_bits_ghist_old_history;
        ng.cur_nt = 1;
        ng.new_nt = i.io_enq_bits_ghist_new_saw_branch_not_taken;
        ng.new_t = i.io_enq_bits_ghist_new_saw_branch_taken;
        ng.ras_idx = i.io_enq_bits_ghist_ras_idx & rasIdxMask;
      } else {
        ng = ghist_update(s);
      }
    }

    // ram/pcs/ghist reads (pre-edge contents)
    const Entry& re = ram[rd(rb)];
    const bool g51 = redir && i.io_brupdate_b2_mispredict;
    Entry rne = re;
    if (g51) {
      uint8_t new_cfi_idx = ((i.io_brupdate_b2_uop_pc_lob ^ (re.start_bank ? bankBytes : 0u)) >> 1) & cfiIdxMask;
      rne.cfi_idx_valid = 1;
      rne.cfi_idx_bits = new_cfi_idx;
      rne.cfi_mispredicted = 1;
      rne.cfi_taken = i.io_brupdate_b2_taken & 1;
      rne.cfi_is_call = re.cfi_is_call && re.cfi_idx_bits == new_cfi_idx;
      rne.cfi_is_ret = re.cfi_is_ret && re.cfi_idx_bits == new_cfi_idx;
    }
    s.ras_update = redir;
    s.ras_update_pc = redir ? re.ras_top : 0;
    s.ras_update_idx = redir ? re.ras_idx : 0;

    if (i.reset) {
      s.bpd_ptr = 0; s.deq_ptr = 0; s.enq_ptr = 1;
      s.prev_ghist = Ghist{};
      s.prev_cfi_idx_valid = 0; s.prev_cfi_idx_bits = 0; s.prev_cfi_taken = 0; s.prev_br_mask = 0;
      s.prev_is_call = 0; s.prev_is_ret = 0; s.prev_pc = 0;
      s.first_empty = 1; s.bpd_update_mispredict = 0; s.bpd_update_repair = 0;
    } else {
      if (do_commit_update) s.bpd_ptr = o_bpd_ptr_inc;
      if (i.io_deq_valid) s.deq_ptr = i.io_deq_bits & ftqIdxMask;
      if (redir) s.enq_ptr = wrap_inc(rb);
      else if (do_enq) s.enq_ptr = o_enq_inc;
      if (redir || !o_REG_3) {
        if (do_enq) {
          s.prev_ghist = ng;
          s.prev_cfi_idx_valid = i.io_enq_bits_cfi_idx_valid;
          s.prev_cfi_idx_bits = i.io_enq_bits_cfi_idx_bits;
          s.prev_cfi_taken = i.io_enq_bits_cfi_idx_valid;
          s.prev_br_mask = new_br_mask;
          s.prev_is_call = i.io_enq_bits_cfi_is_call;
          s.prev_is_ret = i.io_enq_bits_cfi_is_ret;
          s.prev_pc = i.io_enq_bits_pc & PCM;
        }
      } else {
        const Entry& pe = s.prev_entry_REG;  // read before prev_entry_REG is written below
        s.prev_ghist = ghist[s.ghist0_addr];  // read before ghist0_addr / ghist[] are written below
        s.prev_cfi_idx_valid = pe.cfi_idx_valid;
        s.prev_cfi_idx_bits = pe.cfi_idx_bits;
        s.prev_cfi_taken = pe.cfi_taken;
        s.prev_br_mask = pe.br_mask;
        s.prev_is_call = pe.cfi_is_call;
        s.prev_is_ret = pe.cfi_is_ret;
        s.prev_pc = o_bpd_pc;
      }
      s.first_empty = !o_REG_2 && s.first_empty;
      s.bpd_update_mispredict = !redir && o_REG;
      bool g45 = o_upd_rep && o_REG_1;
      s.bpd_update_repair = !redir && (o_REG ? o_upd_rep
          : (o_upd_mis ||
             ((g45 || !(o_upd_rep && (wrap_inc(o_repair_idx) == s.bpd_end_idx || o_bpd_pc == s.bpd_repair_pc)))
              && o_upd_rep)));
    }
    {
      bool g45 = o_upd_rep && o_REG_1;
      if (redir) {
      } else if (o_REG) s.bpd_repair_idx = s.bpd_repair_idx_REG;
      else if (o_upd_mis || g45 || o_upd_rep) s.bpd_repair_idx = wrap_inc(o_repair_idx);
      if (!redir && o_REG) s.bpd_end_idx = s.bpd_end_idx_REG;
      if (!(redir || o_REG || o_upd_mis || !g45)) s.bpd_repair_pc = o_bpd_pc;
    }
    s.meta_addr = bpd_idx;
    s.ghist0_addr = bpd_idx;
    s.ghist1_addr = i.io_get_ftq_pc_1_ftq_idx & ftqIdxMask;
    s.bpd_entry = ram[rd(bpd_idx)];
    s.bpd_pc = pcs[rd(bpd_idx)];
    // WrapInc of a power-of-two size is a bare `idx + 1` inlined into the index expression; the sim
    // evaluates it unwrapped, so idx N-1 reads past the end of the vector (value 0).
    if constexpr ((N & (N - 1)) == 0) s.bpd_target = bpd_idx + 1u < N ? pcs[bpd_idx + 1u] : 0;
    else s.bpd_target = pcs[rd(wrap_inc(bpd_idx))];
    s.REG = i.io_brupdate_b2_mispredict;
    s.bpd_repair_idx_REG = i.io_brupdate_b2_uop_ftq_idx & ftqIdxMask;
    s.bpd_end_idx_REG = o_enq_ptr;
    s.REG_1 = o_upd_mis;
    s.do_commit_update_REG = redir;
    s.REG_2 = do_commit_update || o_upd_rep || o_upd_mis;
    s.bpdupd_valid_REG = o_upd_rep;
    s.bpdupd_mispred_REG = o_upd_mis;
    s.bpdupd_repair_REG = o_upd_rep;
    s.enq_ready_REG = !(wrap_inc(o_enq_inc) == o_bpd_ptr || o_enq_inc == o_bpd_ptr) || do_commit_update;
    s.REG_3 = redir;
    s.prev_entry_REG = rne;

    const uint8_t i0 = i.io_get_ftq_pc_0_ftq_idx & ftqIdxMask, i1 = i.io_get_ftq_pc_1_ftq_idx & ftqIdxMask;
    const uint8_t ni = wrap_inc(i0);
    const bool next_is_enq = ni == o_enq_ptr && do_enq;
    s.gp0_entry = ram[rd(i0)];
    s.gp0_pc = pcs[rd(i0)];
    s.gp0_next_pc = next_is_enq ? (i.io_enq_bits_pc & PCM) : pcs[rd(ni)];
    s.gp0_next_val = ni != o_enq_ptr || next_is_enq;
    s.gp0_com_pc = pcs[rd(i.io_deq_valid ? i.io_deq_bits : o_deq_ptr)];
    s.gp1_entry = ram[rd(i1)];
    s.gp1_pc = pcs[rd(i1)];
#define X(w) i.io_debug_ftq_idx_##w,
    const uint64_t dbg_idx[] = {FTQ_CORE_LANES(X)};
#undef X
    static_assert(sizeof(dbg_idx) / sizeof(dbg_idx[0]) == CW, "debug_ftq_idx lanes != coreWidth");
    for (unsigned w = 0; w < CW; ++w) s.dbg_pc[w] = pcs[rd(dbg_idx[w])];

    // ram / pcs / mems (enq_ptr is always < ftqEntries); all reads above saw pre-edge contents
    if (do_enq) {
      pcs[o_enq_ptr] = i.io_enq_bits_pc & PCM;
#define X(b) &i.io_enq_bits_bpd_meta_##b,
      const std::array<uint64_t, 2>* meta_in[] = {FTQ_BANK_LANES(X)};
#undef X
      static_assert(sizeof(meta_in) / sizeof(meta_in[0]) == NB, "bpd meta lanes != nBanks");
      for (unsigned b = 0; b < NB; ++b) meta[o_enq_ptr][b] = *meta_in[b];
      ghist[o_enq_ptr] = ng;
    }
    if (!redir && o_REG_3) {
      if (s.REG_4 < N) ram[s.REG_4] = s.ram_REG;
    } else if (do_enq) {
      Entry& e = ram[o_enq_ptr];
      e.cfi_idx_valid = i.io_enq_bits_cfi_idx_valid;
      e.cfi_idx_bits = i.io_enq_bits_cfi_idx_bits;
      e.cfi_taken = i.io_enq_bits_cfi_idx_valid;
      e.cfi_mispredicted = 0;
      e.cfi_type = i.io_enq_bits_cfi_type;
      e.br_mask = new_br_mask;
      e.cfi_is_call = i.io_enq_bits_cfi_is_call;
      e.cfi_is_ret = i.io_enq_bits_cfi_is_ret;
      e.ras_top = i.io_enq_bits_ras_top & PCM;
      e.ras_idx = i.io_enq_bits_ghist_ras_idx & rasIdxMask;
      e.start_bank = bank_of(i.io_enq_bits_pc);
    }
    s.REG_4 = rb;
    s.ram_REG = rne;
  }
};
