// CSRFile model: rocket-chip CSRFile as elaborated for BOOM v3 (Medium/Mega)
// (xLen 64, S+U modes, Sv39, 8 PMPs, 16 HPM counters, debug, F/D, no hypervisor/NMI).
#pragma once
#include "glue_gen.hh"
#include "kernel/copy.hh"
#include "params.hh"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <vector>

// The CSR registers other than the counters (cycle, instret, hpm counters), the PMPs and the HPM event selectors: a
// plain block of 64-bit words so that latch() can detect "some register changed this cycle" with one byte compare
// against a copy taken at its entry (see CSRFileModel::latch / dirty).
struct CSRRegs {
  struct {
    uint64_t prv, mie, mpie, mpp, mprv, spp, spie, sie, tw, tsr, mxr, sum, tvm, fs;
  } ms{};
  uint64_t reg_debug = 0, reg_dpc = 0, reg_dscratch0 = 0, reg_singleStepped = 0;
  struct { uint64_t xdebugver, ebreakm, ebreaks, ebreaku, cause, step, prv; } dcsr{};
  uint64_t reg_mie = 0, reg_mideleg = 0, reg_medeleg = 0, mip_ssip = 0, mip_stip = 0, mip_seip = 0;
  uint64_t reg_mepc = 0, reg_mcause = 0, reg_mtval = 0, reg_mscratch = 0, reg_mtvec = 0;
  uint64_t reg_mcounteren = 0, reg_scounteren = 0;
  uint64_t reg_sepc = 0, reg_scause = 0, reg_stval = 0, reg_sscratch = 0, reg_stvec = 0;
  uint64_t satp_mode = 0, satp_ppn = 0;
  uint64_t reg_wfi = 0, reg_fflags = 0, reg_frm = 0, reg_mcountinhibit = 0;
  uint64_t menvcfg_fiom = 0, senvcfg_fiom = 0;
  uint64_t reg_custom = 0;  // 0x7c1 chicken bits (mask 0x8)
  uint64_t reg_cease = 0;
};
static_assert(sizeof(CSRRegs) % 8 == 0 && std::is_trivially_copyable_v<CSRRegs>, "CSRRegs is a padding-free block of words");

struct CSRFileModel : CSRRegs {
  U_csr_IO io;
  CSRFileModel() { build_dec_cubes(); }
  static constexpr int NPMP = boomcore_params::nPMPs, NHPM = boomcore_params::nPerfCounters;
  static constexpr uint64_t CNT_MASK = (1ULL << (3 + NHPM)) - 1;   // cycle, time, instret + hpm counters
  static constexpr uint64_t SUP_INT = 0xAAA, DELEG_INT = 0x222, DELEG_EXC = 0xB15D;
  static constexpr uint64_t MISA = 0x800000000014112DULL;
  static constexpr uint64_t M40 = (1ULL << 40) - 1, M39 = (1ULL << 39) - 1, M37 = (1ULL << 37) - 1;
  // ---- state (the rest is in CSRRegs)
  struct Pmp { uint64_t l, a, x, w, r, addr; } pmp[NPMP]{};
  uint64_t reg_instret = 0, reg_cycle = 0;
  uint64_t hpmevent[NHPM]{}, hpmcounter[NHPM]{};

  static uint64_t sext(uint64_t v, int w) { return (uint64_t)((int64_t)(v << (64 - w)) >> (64 - w)); }
  uint64_t readEPC(uint64_t x) const { return x & ~1ULL; }
  static uint64_t formTVec(uint64_t x) { return x & ~((x & 1) ? 0xFEULL : 2ULL); }
  uint64_t read_mideleg() const { return reg_mideleg & DELEG_INT; }
  uint64_t read_medeleg() const { return reg_medeleg & DELEG_EXC; }
  uint64_t read_mip() const {
    uint64_t m = (mip_ssip << 1) | (mip_stip << 5) | ((mip_seip | io.in.io_interrupts_seip) << 9) |
                 (io.in.io_interrupts_msip << 3) | (io.in.io_interrupts_mtip << 7) | (io.in.io_interrupts_meip << 11);
    return m & SUP_INT;
  }
  uint64_t read_mstatus() const {
    uint64_t sd = (ms.fs == 3);
    return ms.sie << 1 | ms.mie << 3 | ms.spie << 5 | ms.mpie << 7 | ms.spp << 8 | ms.mpp << 11 | ms.fs << 13 |
           ms.mprv << 17 | ms.sum << 18 | ms.mxr << 19 | ms.tvm << 20 | ms.tw << 21 | ms.tsr << 22 |
           2ULL << 32 | 2ULL << 34 | sd << 63;
  }
  uint64_t read_sstatus() const {
    uint64_t sd = (ms.fs == 3);
    return ms.sie << 1 | ms.spie << 5 | ms.spp << 8 | ms.fs << 13 | ms.sum << 18 | ms.mxr << 19 | 2ULL << 32 | sd << 63;
  }
  uint64_t read_dcsr() const {
    return dcsr.xdebugver << 30 | dcsr.ebreakm << 15 | dcsr.ebreaks << 13 | dcsr.ebreaku << 12 | dcsr.cause << 6 |
           dcsr.step << 2 | dcsr.prv;
  }
  uint64_t pmpcfg(int i) const { const Pmp& p = pmp[i]; return p.r | p.w << 1 | p.x << 2 | p.a << 3 | p.l << 7; }
  uint64_t pmp_mask(int i) const {
    uint64_t base = (pmp[i].addr << 1) | (pmp[i].a & 1);  // 36 bits
    uint64_t m36 = (1ULL << 36) - 1;
    uint64_t t = base & ~((base + 1) & m36) & m36;
    return ((t << 2) | 3) & M37;
  }
  // exact CSR read map; returns false if the CSR does not exist
  bool read_csr(uint64_t addr, uint64_t& v) const {
    switch (addr) {
      case 0x7a0: case 0x7a1: case 0x7a2: case 0x7a3: v = 0; return true;  // tselect/tdata (nBreakpoints=0)
      case 0x301: v = MISA; return true;
      case 0x300: v = read_mstatus(); return true;
      case 0x305: v = formTVec(reg_mtvec); return true;
      case 0x344: v = read_mip(); return true;
      case 0x304: v = reg_mie; return true;
      case 0x340: v = reg_mscratch; return true;
      case 0x341: v = sext(readEPC(reg_mepc), 40); return true;
      case 0x343: v = sext(reg_mtval, 40); return true;
      case 0x342: v = reg_mcause; return true;
      case 0xf14: v = io.in.io_hartid; return true;
      case 0x7b0: v = read_dcsr(); return true;
      case 0x7b1: v = sext(readEPC(reg_dpc), 40); return true;
      case 0x7b2: v = reg_dscratch0; return true;
      case 0x001: v = reg_fflags; return true;
      case 0x002: v = reg_frm; return true;
      case 0x003: v = reg_frm << 5 | reg_fflags; return true;
      case 0x320: v = reg_mcountinhibit; return true;
      case 0xb00: case 0xc00: v = reg_cycle; return true;
      case 0xb02: case 0xc02: v = reg_instret; return true;
      case 0x306: v = reg_mcounteren & CNT_MASK; return true;
      case 0x30a: v = menvcfg_fiom; return true;
      case 0x100: v = read_sstatus(); return true;
      case 0x144: v = read_mip() & read_mideleg(); return true;
      case 0x104: v = reg_mie & read_mideleg(); return true;
      case 0x140: v = reg_sscratch; return true;
      case 0x142: v = reg_scause; return true;
      case 0x143: v = sext(reg_stval, 40); return true;
      case 0x180: v = satp_mode << 60 | satp_ppn; return true;
      case 0x141: v = sext(readEPC(reg_sepc), 40); return true;
      case 0x105: v = sext(formTVec(reg_stvec), 39); return true;
      case 0x106: v = reg_scounteren & CNT_MASK; return true;
      case 0x303: v = read_mideleg(); return true;
      case 0x302: v = read_medeleg(); return true;
      case 0x10a: v = senvcfg_fiom; return true;
      case 0x3a0: { v = 0; for (int i = 0; i < NPMP; i++) v |= pmpcfg(i) << (8 * i); return true; }
      case 0x3a2: v = 0; return true;
      case 0x7c1: v = reg_custom; return true;
      case 0xf12: v = 2; return true;
      case 0xf11: case 0xf13: case 0xf15: v = 0; return true;
    }
    if (addr >= 0x3b0 && addr < 0x3c0) { v = addr < 0x3b8 ? pmp[addr - 0x3b0].addr : 0; return true; }
    if (addr >= 0x323 && addr < 0x340) { int i = addr - 0x323; v = i < NHPM ? hpmevent[i] : 0; return true; }
    if ((addr >= 0xb03 && addr < 0xb20) || (addr >= 0xc03 && addr < 0xc20)) {
      int i = (addr & 0x1f) - 3; v = i < NHPM ? hpmcounter[i] : 0; return true;
    }
    v = 0;
    return false;
  }
  // ---- system instruction decode: rocket DecodeLogic minimized by chisel's QMCMinimizer
  // (default = don't care), recovered with gen/qmc.py.  Valid only on the care set for
  // exact decoding, but this is what the RTL computes for arbitrary instruction bits.
  static bool is_ecall(uint64_t i) { return (i & 0xfff00000) == 0x00000000; }
  static bool is_ebreak(uint64_t i) { return (i & 0xfff00000) == 0x00100000; }
  static bool is_ret(uint64_t i) { return (i & 0xdfc00001) == 0x10000001 || (i & 0xc0000000) == 0x40000000; }
  static bool is_cease(uint64_t i) { return (i & 0xffc00000) == 0x30400000; }
  static bool is_wfi(uint64_t i) { return (i & 0xffc00000) == 0x10400000; }
  static bool is_sfence(uint64_t i) { return (i & 0xfe0003ff) == 0x12000073; }
  // decoded_addr: one-hot decode of the read map, minimized with don't-care default:
  // each key k matches addr when addr >> L(k) == k >> L(k).
  std::vector<std::pair<uint16_t, uint8_t>> dec_cubes;
  void build_dec_cubes() {
    std::vector<uint16_t> keys;
    for (uint64_t a = 0; a < 4096; a++) { uint64_t v; if (read_csr(a, v)) keys.push_back(a); }
    for (uint16_t k : keys) {
      int L = 0;
      while (L < 13) {
        bool hit = false;
        for (uint16_t j : keys) if (j != k && ((k ^ j) >> (L + 1)) == 0) { hit = true; break; }
        if (hit) break;
        L++;
      }
      dec_cubes.push_back({k, (uint8_t)L});
    }
    // per 12-bit address: the keys whose cube it matches (a pure function of the constant cube table), so that
    // rdata_raw() visits only those instead of scanning every cube on every call
    dec_match_off.assign(4097, 0); dec_match.clear();
    rd_cache_val.assign(4096, 0); rd_cache_gen.assign(4096, 0); rd_volatile.assign(4096, 0);
    for (uint64_t a = 0; a < 4096; a++) {
      for (auto& [k, L] : dec_cubes) if ((a >> L) == ((uint64_t)k >> L)) { dec_match.push_back(k); if (volatile_key(k)) rd_volatile[a] = 1; }
      dec_match_off[a + 1] = (uint32_t)dec_match.size();
    }
  }
  std::vector<uint32_t> dec_match_off; std::vector<uint16_t> dec_match;
  // ---- rdata cache.  rdata_raw(addr) is the OR of read_csr over the keys matching addr; every key reads only CSRRegs,
  // the PMPs or the HPM event selectors (state that changes only when latch() sets `dirty`, which bumps rd_gen) except the
  // "volatile" keys: the counters (cycle / instret / hpm counters, which advance every cycle) and the keys that read
  // input ports (mip / sip: the interrupt lines; mhartid).  Addresses matching a volatile key are never cached.
  static bool volatile_key(uint64_t k) {
    return k == 0xb00 || k == 0xc00 || k == 0xb02 || k == 0xc02 || (k >= 0xb03 && k < 0xb20) || (k >= 0xc03 && k < 0xc20) ||
           k == 0x344 || k == 0x144 || k == 0xf14;
  }
  std::vector<uint64_t> rd_cache_val; std::vector<uint32_t> rd_cache_gen; std::vector<uint8_t> rd_volatile; uint32_t rd_gen = 1;
  uint64_t rdata_raw(uint64_t addr) {
    uint64_t r = 0;
    if (addr >= 4096) return 0;   // no cube matches a wider value (the port is 12 bits wide)
    const uint64_t a = addr;
    if (!rd_volatile[a] && rd_cache_gen[a] == rd_gen) return rd_cache_val[a];
    for (uint32_t i = dec_match_off[a]; i < dec_match_off[a + 1]; i++) { uint64_t v; read_csr(dec_match[i], v); r |= v; }
    if (!rd_volatile[a]) { rd_cache_val[a] = r; rd_cache_gen[a] = rd_gen; }
    return r;
  }

  void decode_one(uint64_t inst, uint64_t& fp_ill, uint64_t& rd_ill, uint64_t& wr_ill, uint64_t& wr_flush, uint64_t& sys_ill) {
    uint64_t addr = (inst >> 20) & 0xfff;
    uint64_t prv = ms.prv;
    bool is_counter = (addr >= 0xc00 && addr < 0xc20) || (addr >= 0xc80 && addr < 0xca0);
    bool allow_wfi = prv > 1 || !ms.tw;
    bool allow_sfence_vma = prv > 1 || !ms.tvm;
    bool allow_sret = prv > 1 || !ms.tsr;
    uint64_t ca = addr & 0x1f;
    bool allow_counter = (prv > 1 || ((reg_mcounteren & CNT_MASK) >> ca & 1)) && (prv >= 1 || ((reg_scounteren & CNT_MASK) >> ca & 1));
    fp_ill = ms.fs == 0;
    bool csr_addr_legal = prv >= ((addr >> 8) & 3);
    uint64_t dummy;
    bool csr_exists = read_csr(addr, dummy);
    bool is_dbg = addr == 0x7b0 || addr == 0x7b1 || addr == 0x7b2;
    bool is_fp = addr == 1 || addr == 2 || addr == 3;
    rd_ill = !csr_addr_legal || !csr_exists || ((addr == 0x180 || addr == 0x680) && !allow_sfence_vma) ||
             (is_counter && !allow_counter) || (is_dbg && !reg_debug) || (is_fp && fp_ill);
    wr_ill = ((addr >> 10) & 3) == 3;
    uint64_t addr_m = addr | 0x300;
    wr_flush = !(addr_m >= 0x340 && addr_m <= 0x343);
    bool ret = is_ret(inst);
    sys_ill = !csr_addr_legal || (is_wfi(inst) && !allow_wfi) || (ret && !allow_sret) ||
              (ret && ((addr >> 10) & 1) && ((addr >> 7) & 1) && !reg_debug) || (is_sfence(inst) && !allow_sfence_vma);
  }
  // decode_one(inst) is a pure function of the instruction bits and of (prv, tw, tvm, tsr, fs, mcounteren, scounteren,
  // debug) -- read_csr's existence result depends on the address only -- so each lane's five outputs are recomputed only
  // when its instruction or that state changed (the decode lanes hold the same instruction for several cycles while stalled).
  struct DecKey { uint64_t prv, tw, tvm, tsr, fs, mcen, scen, dbg; bool operator==(const DecKey&) const = default; };
  DecKey dec_key{}; bool dec_key_valid = false;
  uint64_t dec_inst[boomcore_params::decodeWidth] = {}, dec_res[boomcore_params::decodeWidth][5] = {};
  // Direct-mapped cache of decode_one() over instruction words (the five results are booleans, packed in 5 bits) for the
  // current key: entries carry the key generation (bumped whenever the key changes; the cache is cleared on a wrap so a
  // stale entry can never match).  A lane whose instruction changed (every cycle on a running core) then costs a
  // hash + compare instead of a decode_one() (read_csr existence scan, address range tests).
  static constexpr int DEC_CACHE_LG = 10;
  struct DecEnt { uint32_t inst, gen; uint8_t res; uint8_t pad_[7]; };
  std::vector<DecEnt> dec_cache; uint32_t dec_gen = 1;
  static uint32_t dec_hash(uint64_t inst) { uint32_t x = (uint32_t)inst; x ^= x >> 12; x ^= x >> 20; return x & ((1u << DEC_CACHE_LG) - 1); }
  void eval_decode() {
    using IO = U_csr_IO;
    const DecKey k{ms.prv, ms.tw, ms.tvm, ms.tsr, ms.fs, reg_mcounteren, reg_scounteren, reg_debug};
    const bool same_key = dec_key_valid && k == dec_key;
    if (!same_key) {
      dec_key = k; dec_key_valid = true;
      if (dec_cache.empty()) dec_cache.assign(1u << DEC_CACHE_LG, DecEnt{});
      if (++dec_gen == 0) { dec_cache.assign(1u << DEC_CACHE_LG, DecEnt{}); dec_gen = 1; }   // wrap: no entry may carry gen 0.. again
    }
    for (int w = 0; w < boomcore_params::decodeWidth; w++) {
      const uint64_t inst = io.in.*IO::IN_io_decode_N_inst[w];
      if (!same_key || inst != dec_inst[w]) {
        dec_inst[w] = inst;
        DecEnt& e = dec_cache[dec_hash(inst)];
        if ((inst >> 32) == 0 && e.gen == dec_gen && e.inst == (uint32_t)inst) {
          for (int i = 0; i < 5; i++) dec_res[w][i] = (e.res >> i) & 1;
        } else {
          decode_one(inst, dec_res[w][0], dec_res[w][1], dec_res[w][2], dec_res[w][3], dec_res[w][4]);
          if ((inst >> 32) == 0) {
            uint8_t r = 0; for (int i = 0; i < 5; i++) r |= (uint8_t)((dec_res[w][i] & 1) << i);
            e = DecEnt{(uint32_t)inst, dec_gen, r, {}};
          }
        }
      }
      io.out.*IO::OUT_io_decode_N_fp_illegal[w] = dec_res[w][0]; io.out.*IO::OUT_io_decode_N_read_illegal[w] = dec_res[w][1];
      io.out.*IO::OUT_io_decode_N_write_illegal[w] = dec_res[w][2]; io.out.*IO::OUT_io_decode_N_write_flush[w] = dec_res[w][3];
      io.out.*IO::OUT_io_decode_N_system_illegal[w] = dec_res[w][4];
    }
  }
  uint64_t rdata() { return rdata_raw(io.in.io_rw_addr); }
  void eval_rdata() { io.out.io_rw_rdata = rdata(); }

  // ---- trap logic (combinational on io.rw / io.exception / io.cause)
  struct Trap {
    bool system_insn, insn_call, insn_break, insn_ret, insn_cease, insn_wfi, exception;
    uint64_t cause, cause_lsbs; bool trapToDebug, delegate, causeIsDebugInt, causeIsDebugTrigger;
    uint64_t tvec, evec;
  };
  Trap trap() const {
    Trap t{};
    uint64_t addr = io.in.io_rw_addr;
    t.system_insn = io.in.io_rw_cmd == 4;
    uint64_t insn = 0x73 | (addr << 20);
    t.insn_call = t.system_insn && is_ecall(insn);
    t.insn_break = t.system_insn && is_ebreak(insn);
    t.insn_ret = t.system_insn && is_ret(insn);
    t.insn_cease = t.system_insn && is_cease(insn);
    t.insn_wfi = t.system_insn && is_wfi(insn);
    t.exception = t.insn_call || t.insn_break || io.in.io_exception;
    t.cause = t.insn_call ? 8 + ms.prv : t.insn_break ? 3 : io.in.io_cause;
    t.cause_lsbs = t.cause & 0xff;
    bool cmsb = t.cause >> 63;
    t.causeIsDebugInt = cmsb && t.cause_lsbs == 14;
    t.causeIsDebugTrigger = !cmsb && t.cause_lsbs == 14;
    uint64_t eb = dcsr.ebreakm << 3 | dcsr.ebreaks << 1 | dcsr.ebreaku;
    bool causeIsDebugBreak = !cmsb && t.insn_break && ((eb >> ms.prv) & 1);
    t.trapToDebug = reg_singleStepped || t.causeIsDebugInt || t.causeIsDebugTrigger || causeIsDebugBreak || reg_debug;
    uint64_t debugTVec = reg_debug ? (t.insn_break ? 0x800 : 0x808) : 0x800;
    uint64_t dl = cmsb ? read_mideleg() : read_medeleg();
    t.delegate = ms.prv <= 1 && t.cause_lsbs < 64 && ((dl >> t.cause_lsbs) & 1);
    uint64_t base = t.delegate ? sext(formTVec(reg_stvec), 39) : formTVec(reg_mtvec);
    uint64_t interruptVec = ((base >> 8) << 8) | ((t.cause & 0x3f) << 2);
    bool doVector = (base & 1) && cmsb && (t.cause_lsbs >> 6) == 0;
    uint64_t notDebugTVec = doVector ? interruptVec : (base & ~3ULL);
    t.tvec = (t.trapToDebug ? debugTVec : notDebugTVec) & M40;
    t.evec = t.tvec;
    if (t.insn_ret) {
      if (!((addr >> 9) & 1)) t.evec = readEPC(reg_sepc) & M40;
      else if (((addr >> 10) & 1) && ((addr >> 7) & 1)) t.evec = readEPC(reg_dpc) & M40;
      else t.evec = readEPC(reg_mepc) & M40;
    }
    return t;
  }
  uint64_t pending_interrupts() const { return read_mip() & reg_mie; }
  void interrupt_out() {
    uint64_t pend = pending_interrupts();
    uint64_t m_int = (ms.prv <= 1 || ms.mie) ? pend & ~read_mideleg() : 0;
    uint64_t s_int = (ms.prv < 1 || (ms.prv == 1 && ms.sie)) ? pend & read_mideleg() : 0;
    uint64_t d_int = io.in.io_interrupts_debug << 14;
    static const int prio[16] = {15, 14, 13, 12, 11, 3, 7, 9, 1, 5, 10, 2, 6, 8, 0, 4};
    bool any = false; int which = 4;
    const uint64_t masks[3] = {d_int, m_int, s_int};
    if (d_int | m_int | s_int)   // nothing pending (the common case): no bit can match, any/which keep their defaults
      for (int k = 0; k < 3 && !any; k++)
        for (int j = 0; j < 16; j++) if ((masks[k] >> prio[j]) & 1) { any = true; which = prio[j]; break; }
    uint64_t singleStep = dcsr.step && !reg_debug;
    io.out.io_interrupt = ((any && !singleStep) || reg_singleStepped) && !(reg_debug || reg_cease);
    io.out.io_interrupt_cause = (1ULL << 63) + which;
  }
  // The outputs that are pure functions of the registers (CSRRegs, PMPs, HPM event selectors): written once at the
  // first evaluation and then only by latch() when some register changed (`dirty`), instead of 80-odd stores per pass.
  void write_state_outputs() {
    io.out.io_csr_stall = reg_wfi || reg_cease;
    io.out.io_singleStep = dcsr.step && !reg_debug;
    io.out.io_status_debug = reg_debug;
    io.out.io_status_dprv = (ms.mprv && !reg_debug) ? ms.mpp : ms.prv;
    io.out.io_status_prv = ms.prv;
    io.out.io_status_mxr = ms.mxr;
    io.out.io_status_sum = ms.sum;
    io.out.io_ptbr_mode = satp_mode;
    io.out.io_ptbr_ppn = satp_ppn;
    io.out.io_fcsr_rm = reg_frm;
    using IO = U_csr_IO;
    for (int i = 0; i < NPMP; i++) {
      io.out.*IO::OUT_io_pmp_N_cfg_l[i] = pmp[i].l; io.out.*IO::OUT_io_pmp_N_cfg_a[i] = pmp[i].a; io.out.*IO::OUT_io_pmp_N_cfg_x[i] = pmp[i].x;
      io.out.*IO::OUT_io_pmp_N_cfg_w[i] = pmp[i].w; io.out.*IO::OUT_io_pmp_N_cfg_r[i] = pmp[i].r; io.out.*IO::OUT_io_pmp_N_addr[i] = pmp[i].addr;
      io.out.*IO::OUT_io_pmp_N_mask[i] = pmp_mask(i);
    }
    for (int i = 0; i < NHPM; i++) io.out.*IO::OUT_io_counters_N_eventSel[i] = hpmevent[i];
    io.out.io_customCSRs_0_value = reg_custom;
    state_outs_valid = true;
  }
  bool state_outs_valid = false;
  // group eval_state (vgen.py UNTAPPED_GROUPS, block 0 of the pass): the state-only outputs, so csr_stall / fcsr_rm / the
  // status fields are final before any child of the core is evaluated
  void eval_state() { if (__builtin_expect(!state_outs_valid, 0)) write_state_outputs(); }
  // per pass: the input-dependent outputs (evec from the trap logic, the interrupt request) and the cycle counter
  void eval_main() {
    if (__builtin_expect(!state_outs_valid, 0)) write_state_outputs();
    io.out.io_evec = trap().evec;
    io.out.io_time = reg_cycle;
    interrupt_out();
  }
  uint64_t counter_inc(int i) const { return io.in.*U_csr_IO::IN_io_counters_N_inc[i]; }
  static uint64_t legalize(uint64_t p) { return p == 2 ? 0 : p; }

  // Next-state counters (cycle, instret, HPM) from the pre-edge state: the only state the counters-only fast path below
  // changes; the full latch uses the same function and then applies the CSR-write overrides (0xb00, 0xb02, 0xb03..).
  void step_counters(uint64_t& n_cycle, uint64_t& n_instret, uint64_t* n_hpm) const {
    const bool csr_stall = reg_wfi || reg_cease;
    n_cycle = reg_cycle; n_instret = reg_instret;
    if (!(reg_mcountinhibit & 1)) n_cycle = reg_cycle + (csr_stall ? 0 : 1);
    if (!((reg_mcountinhibit >> 2) & 1)) n_instret = reg_instret + io.in.io_retire;
    for (int i = 0; i < NHPM; i++) {
      n_hpm[i] = hpmcounter[i];
      if (!((reg_mcountinhibit >> (3 + i)) & 1)) n_hpm[i] = (hpmcounter[i] + counter_inc(i)) & ((1ULL << 40) - 1);
    }
  }
  // Counters-only cycle (iteration 63): with no system instruction and no CSR write (io_rw_cmd < 4: none or a plain read),
  // no exception, no reset, no fflags write, no fs-dirty request, wfi and singleStepped clear and single-step off, the
  // full latch changes only the counters: trap() reports no exception / ret / wfi / cease, new_prv stays ms.prv (legalize
  // is the identity on a legal prv), n_wfi and n_ss stay 0, csr_wen is false, set_fs_dirty is false, so every register of
  // CSRRegs, the PMPs and the HPM event selectors keep their value and `dirty` is false (no output refresh, no rdata-cache
  // invalidation).  The timed build then steps only the counters (same step_counters as the full latch); the check build
  // runs the full latch on such a cycle and aborts if it reports a dirty cycle, so every lockstep cycle verifies the claim.
  bool counters_only() const {
    const auto& in = io.in;
    return in.io_rw_cmd < 4 && !in.io_exception && !in.reset && !in.io_fcsr_flags_valid && !in.io_set_fs_dirty &&
           !reg_wfi && !reg_singleStepped && !(dcsr.step && !reg_debug);
  }
  // ---- Checkpoint loading (modules/harness/spike_ckpt.hh).  The restore program writes every CSR with csrw; these set,
  // between two cycles, what it cannot: the M-mode trap state its own mret and trap handler overwrite, and the counters,
  // which kept counting while it ran.  The masks are those of the csrw path in latch_full().  The change detection in
  // latch_full() only sees changes made inside it, so the refresh it does on a dirty cycle is done here.
  void restore_m_trap_state(uint64_t mepc, uint64_t mcause, uint64_t mtval, uint64_t mstatus) {
    reg_mepc = (mepc & ~1ULL) & M40; reg_mcause = mcause & 0x800000000000000FULL; reg_mtval = mtval & M40;
    ms.mpp = legalize((mstatus >> 11) & 3); ms.mpie = (mstatus >> 7) & 1; ms.mprv = (mstatus >> 17) & 1;
    registers_written();
  }
  void restore_counters(uint64_t mcycle, uint64_t minstret, const uint64_t* mhpmcounter /* [NHPM], 3.. */) {
    reg_cycle = mcycle; reg_instret = minstret;
    for (int i = 0; i < NHPM; i++) hpmcounter[i] = mhpmcounter[i] & ((1ULL << 40) - 1);
    registers_written();
  }
  void registers_written() {
    write_state_outputs();
    if (++rd_gen == 0) { std::fill(rd_cache_gen.begin(), rd_cache_gen.end(), 0u); rd_gen = 1; }
  }
  bool last_dirty = false;   // the full latch's dirty verdict (check build: verifies counters_only())
  void latch() {
    if (counters_only()) {
#ifdef BOOMCPP_TRUST_SCHEDULE
      uint64_t n_cycle, n_instret, n_hpm[NHPM];
      step_counters(n_cycle, n_instret, n_hpm);
      reg_cycle = n_cycle; reg_instret = n_instret;
      for (int i = 0; i < NHPM; i++) hpmcounter[i] = n_hpm[i];
      return;
#else
      latch_full();
      if (last_dirty) { fprintf(stderr, "CSRFileModel: counters_only() claimed a counters-only cycle but the full latch changed other state\n"); abort(); }
      return;
#endif
    }
    latch_full();
  }
  void latch_full() {
    const auto& in = io.in;
    static_assert(sizeof(CSRRegs) % 8 == 0 && std::is_trivially_copyable<CSRRegs>::value, "CSRRegs is a plain register image");
    CSRRegs regs0; boomcpp::copy_words<sizeof(CSRRegs)>(&regs0, static_cast<const CSRRegs*>(this));   // pre-edge copy for the change detection below (inline copy, kernel/copy.hh)
    Trap t = trap();
    uint64_t cmd = in.io_rw_cmd;
    uint64_t rd = ((cmd >> 1) & 1) ? rdata() : 0;   // only the read-modify-write forms read the old value
    uint64_t wdata = (((cmd >> 1) & 1 ? rd : 0) | in.io_rw_wdata) & ~((cmd & 3) == 3 ? in.io_rw_wdata : 0);
    uint64_t pend = pending_interrupts();
    uint64_t singleStep = dcsr.step && !reg_debug;
    uint64_t new_prv = ms.prv;
    auto ms0 = ms;  // values read by the logic are pre-update
    // counters
    uint64_t n_cycle, n_instret, n_hpm[NHPM];
    step_counters(n_cycle, n_instret, n_hpm);
    // wfi
    uint64_t n_wfi = reg_wfi;
    if (t.insn_wfi && !singleStep && !reg_debug) n_wfi = 1;
    if (pend || in.io_interrupts_debug || t.exception) n_wfi = 0;
    uint64_t n_ss = reg_singleStepped;
    if ((in.io_retire & 1) || t.exception) n_ss = 1;
    if (!singleStep) n_ss = 0;
    uint64_t epc = (in.io_pc & ~1ULL) & M40;
    uint64_t tval = t.insn_break ? epc : in.io_tval;
    if (t.exception) {
      if (t.trapToDebug) {
        if (!reg_debug) {
          reg_debug = 1;
          reg_dpc = epc;
          dcsr.cause = reg_singleStepped ? 4 : t.causeIsDebugInt ? 3 : t.causeIsDebugTrigger ? 2 : 1;
          dcsr.prv = ms0.prv;
          new_prv = 3;
        }
      } else if (t.delegate) {
        reg_sepc = epc;
        reg_scause = t.cause;
        reg_stval = tval & M40;
        ms.spie = ms0.sie;
        ms.spp = ms0.prv & 1;
        ms.sie = 0;
        new_prv = 1;
      } else {
        reg_mepc = epc;
        reg_mcause = t.cause;
        reg_mtval = tval & M40;
        ms.mpie = ms0.mie;
        ms.mpp = ms0.prv;
        ms.mie = 0;
        new_prv = 3;
      }
    }
    if (t.insn_ret) {
      uint64_t addr = in.io_rw_addr, ret_prv;
      if (!((addr >> 9) & 1)) {
        ms.sie = ms0.spie; ms.spie = 1; ms.spp = 0; ret_prv = ms0.spp;
      } else if (((addr >> 10) & 1) && ((addr >> 7) & 1)) {
        ret_prv = dcsr.prv; reg_debug = 0;
      } else {
        ms.mie = ms0.mpie; ms.mpie = 1; ms.mpp = 0; ret_prv = ms0.mpp;
      }
      new_prv = ret_prv;
      if (ret_prv <= 1) ms.mprv = 0;
    }
    ms.prv = legalize(new_prv);
    if (t.insn_cease) reg_cease = 1;
    bool set_fs_dirty = in.io_set_fs_dirty;
    if (in.io_fcsr_flags_valid) { reg_fflags |= in.io_fcsr_flags_bits; set_fs_dirty = true; }
    bool csr_wen = cmd == 5 || cmd == 6 || cmd == 7;
    if (csr_wen) {
      uint64_t a = in.io_rw_addr;
      switch (a) {
        case 0x300:
          ms.mie = (wdata >> 3) & 1; ms.mpie = (wdata >> 7) & 1; ms.mprv = (wdata >> 17) & 1;
          ms.mpp = legalize((wdata >> 11) & 3); ms.spp = (wdata >> 8) & 1; ms.spie = (wdata >> 5) & 1;
          ms.sie = (wdata >> 1) & 1; ms.tw = (wdata >> 21) & 1; ms.tsr = (wdata >> 22) & 1;
          ms.mxr = (wdata >> 19) & 1; ms.sum = (wdata >> 18) & 1; ms.tvm = (wdata >> 20) & 1;
          ms.fs = (wdata >> 13) & 3;
          break;
        case 0x344: {
          uint64_t regmip = mip_ssip << 1 | mip_stip << 5 | mip_seip << 9;
          uint64_t nm = (((cmd >> 1) & 1 ? regmip : 0) | in.io_rw_wdata) & ~((cmd & 3) == 3 ? in.io_rw_wdata : 0);
          mip_ssip = (nm >> 1) & 1; mip_stip = (nm >> 5) & 1; mip_seip = (nm >> 9) & 1;
          break;
        }
        case 0x304: reg_mie = wdata & SUP_INT; break;
        case 0x341: reg_mepc = (wdata & ~1ULL) & M40; break;
        case 0x340: reg_mscratch = wdata; break;
        case 0x305: reg_mtvec = wdata & M37; break;
        case 0x342: reg_mcause = wdata & 0x800000000000000FULL; break;
        case 0x343: reg_mtval = wdata & M40; break;
        case 0x320: reg_mcountinhibit = wdata & ~2ULL & CNT_MASK; break;
        case 0xb00: n_cycle = wdata; break;
        case 0xb02: n_instret = wdata; break;
        case 0x001: set_fs_dirty = true; reg_fflags = wdata & 0x1f; break;
        case 0x002: set_fs_dirty = true; reg_frm = wdata & 7; break;
        case 0x003: set_fs_dirty = true; reg_fflags = wdata & 0x1f; reg_frm = (wdata >> 5) & 7; break;
        case 0x7b0:
          dcsr.step = (wdata >> 2) & 1; dcsr.ebreakm = (wdata >> 15) & 1; dcsr.ebreaks = (wdata >> 13) & 1;
          dcsr.ebreaku = (wdata >> 12) & 1; dcsr.prv = legalize(wdata & 3);
          break;
        case 0x7b1: reg_dpc = (wdata & ~1ULL) & M40; break;
        case 0x7b2: reg_dscratch0 = wdata; break;
        case 0x100:
          ms.sie = (wdata >> 1) & 1; ms.spie = (wdata >> 5) & 1; ms.spp = (wdata >> 8) & 1;
          ms.fs = (wdata >> 13) & 3; ms.mxr = (wdata >> 19) & 1; ms.sum = (wdata >> 18) & 1;
          break;
        case 0x144: {
          uint64_t ns = (read_mip() & ~read_mideleg()) | (wdata & read_mideleg());
          mip_ssip = (ns >> 1) & 1;
          break;
        }
        case 0x180: {
          uint64_t mode = wdata >> 60;
          if (mode == 0 || mode == 8) { satp_mode = mode & 8; satp_ppn = wdata & ((1ULL << 25) - 1); }
          break;
        }
        case 0x104: reg_mie = (reg_mie & ~read_mideleg()) | (wdata & read_mideleg()); break;
        case 0x140: reg_sscratch = wdata; break;
        case 0x141: reg_sepc = (wdata & ~1ULL) & M40; break;
        case 0x105: reg_stvec = wdata & M39; break;
        case 0x142: reg_scause = wdata & 0x800000000000001FULL; break;
        case 0x143: reg_stval = wdata & M40; break;
        case 0x303: reg_mideleg = wdata; break;
        case 0x302: reg_medeleg = wdata; break;
        case 0x106: reg_scounteren = wdata & 0xffffffffULL; break;
        case 0x10a: senvcfg_fiom = wdata & 1; break;
        case 0x306: reg_mcounteren = wdata & 0xffffffffULL; break;
        case 0x30a: menvcfg_fiom = wdata & 1; break;
        case 0x7c1: reg_custom = (wdata & 8) | (reg_custom & ~8ULL); break;
        case 0x3a0: {
          Pmp old[NPMP];
          for (int i = 0; i < NPMP; i++) old[i] = pmp[i];
          for (int i = 0; i < NPMP; i++) {
            if (old[i].l) continue;
            uint64_t c = (wdata >> (8 * i)) & 0xff;
            pmp[i].r = c & 1; pmp[i].w = ((c >> 1) & 1) && (c & 1); pmp[i].x = (c >> 2) & 1;
            pmp[i].a = (c >> 3) & 3; pmp[i].l = (c >> 7) & 1;
          }
          break;
        }
      }
      if (a >= 0x3b0 && a < 0x3b8) {
        int i = a - 0x3b0;
        const Pmp& nx = i < 7 ? pmp[i + 1] : pmp[i];
        bool locked = pmp[i].l || (nx.l && nx.a == 1);
        if (!locked) pmp[i].addr = wdata & ((1ULL << 35) - 1);
      }
      if (a >= 0xb03 && a < 0xb13) n_hpm[a - 0xb03] = wdata & ((1ULL << 40) - 1);
      if (a >= 0x323 && a < 0x333) hpmevent[a - 0x323] = wdata & 0xFF07;
    }
    if (set_fs_dirty) ms.fs = 3;
    reg_cycle = n_cycle; reg_instret = n_instret;
    for (int i = 0; i < NHPM; i++) hpmcounter[i] = n_hpm[i];
    reg_wfi = n_wfi; reg_singleStepped = n_ss;
    if (in.reset) {
      ms = {}; ms.prv = 3; ms.mpp = 3;
      dcsr = {}; dcsr.xdebugver = 1; dcsr.prv = 3;
      reg_debug = 0; reg_mcause = 0; reg_mtvec = 0; reg_wfi = 0; reg_mcountinhibit = 0;
      reg_cycle = 0; reg_instret = 0;
      for (int i = 0; i < 16; i++) hpmevent[i] = 0;
      menvcfg_fiom = senvcfg_fiom = 0; reg_custom = 0; reg_cease = 0; satp_mode = 0;
      for (int i = 0; i < 8; i++) { pmp[i].a = 0; pmp[i].l = 0; }
    }
    // Some register other than the counters changed: refresh the state-only outputs and invalidate the rdata cache.
    // The PMPs and HPM event selectors are written only under csr_wen or reset, every other non-counter register lives
    // in CSRRegs, and the counters are excluded from both (io_time is written every pass, counter reads are "volatile").
    const bool dirty = csr_wen || in.reset || !boomcpp::equal_words<sizeof(CSRRegs)>(&regs0, static_cast<const CSRRegs*>(this));
    last_dirty = dirty;
    if (dirty) {
      write_state_outputs();
      if (++rd_gen == 0) { std::fill(rd_cache_gen.begin(), rd_cache_gen.end(), 0u); rd_gen = 1; }
    }
  }
};
