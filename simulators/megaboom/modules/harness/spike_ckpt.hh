#pragma once
// Loading a Spike whole-system checkpoint (riscv-isa-sim --checkpoint: <dir>/state.txt + mem0.bin.zst) into the SoC.
//
// Hybrid restore: the hart restores its architectural state itself, through a generated restore program (below), and
// the runner (tools/run_soc_main.cc) then writes directly into the models, between two cycles, the little that program
// cannot restore exactly (Fixup).
//
// The memory image goes straight into the harness's backing DRAM.  The architectural state cannot be written into
// the core model directly: BOOM keeps the integer and FP registers in renamed physical register files.  So the hart
// restores itself.  A generated M-mode restore program, at RESTORE_BASE (above the 16 GiB the checkpointed system
// knows), does the following:
//   0. Clears mie and mstatus.MIE (the bootrom leaves MIE set, and the CLINT's mtimecmp is 0 after reset).
//   1. Puts back the 16 bytes at DRAM_BASE.  The bootrom jumps to DRAM_BASE, where a 3-instruction stage 1 replaced
//      them to jump on to the restore program.  Then fence.i.
//   2. Restores the FP registers and fcsr (with mstatus.FS on), then the device registers through MMIO: PLIC
//      priority / enables / thresholds, SiFive UART, CLINT mtimecmp and msip.
//   3. Restores every saved CSR the core implements: the PMP addresses first, then the rest twice in address order, so
//      that CSRs whose legal values depend on others (sie on mideleg, ...) settle.  Then mip's software-writable bits,
//      mcycle and CLINT mtime.
//   4. Writes mstatus with MPP = saved privilege, MPIE = saved MIE and MIE = 0; mepc = saved pc; mtvec as saved;
//      minstret = saved - 32 (the 32 instructions below retire after the write).
//   5. Loads x1..x31 and executes mret: the hart continues at the saved pc and privilege with mstatus as saved.
// A trap inside the restore program (a CSR the core lacks) is skipped by its handler.
//
// Fixup, once the mret has retired (the hart has left M-mode): mepc, mcause, mtval and mstatus.MPP/MPIE/MPRV, which
// the mret and the handler overwrote, and the counters (mcycle, minstret, mhpmcounters) and CLINT mtime, which kept
// counting while the program ran, are set to the saved values.  Without the fixup (e.g. on the RTL), the restore is
// exact except for those M-mode fields, which are dead below M-mode (the next trap into M overwrites them before
// anything can read them), and the time and cycle counts, which run a few thousand cycles ahead.  Checkpoints taken in
// M-mode are refused, as the program's mret could not return there.
//
// Requirements (checked): one hart, no hypervisor or vector state, memory region 0 at DRAM_BASE, and the checkpoint
// taken with spike --no-time-csr --no-asid.  The core has neither the time CSR nor ASIDs, and OpenSBI and Linux chose
// at boot whether to use them.  HTIF's tohost / fromhost come from state.txt (spike records the booted program's).
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace spike_ckpt {

constexpr uint64_t DRAM_BASE = 0x80000000ull;
constexpr uint64_t RESTORE_BASE = 0x480000000ull;   // restore program (code); data follows at +DATA_OFF.
                                                    // DRAM_BASE + 16 GiB: checkpoints of systems with up to 16 GiB
                                                    // (the PMAs map DRAM up to 0x10_7fff_ffff)
constexpr uint64_t DATA_OFF = 0x4000, HANDLER_OFF = 0x3000;
constexpr uint64_t CLINT = 0x2000000, PLIC = 0xc000000, UART = 0x10020000;

[[noreturn]] inline void fail(const std::string& m) { fprintf(stderr, "checkpoint: %s\n", m.c_str()); exit(2); }

// ---- RV64 encoders
namespace enc {
inline uint32_t I(uint32_t op, uint32_t f3, int rd, int rs1, int32_t imm) { return op | rd << 7 | f3 << 12 | rs1 << 15 | (uint32_t)(imm & 0xfff) << 20; }
inline uint32_t S(uint32_t op, uint32_t f3, int rs1, int rs2, int32_t imm) {
  return op | (uint32_t)(imm & 0x1f) << 7 | f3 << 12 | rs1 << 15 | rs2 << 20 | (uint32_t)((imm >> 5) & 0x7f) << 25; }
inline uint32_t B(uint32_t f3, int rs1, int rs2, int32_t off) {
  return 0x63 | (uint32_t)((off >> 11) & 1) << 7 | (uint32_t)((off >> 1) & 0xf) << 8 | f3 << 12 | rs1 << 15 | rs2 << 20 |
         (uint32_t)((off >> 5) & 0x3f) << 25 | (uint32_t)((off >> 12) & 1) << 31; }
inline uint32_t blt(int rs1, int rs2, int32_t off) { return B(4, rs1, rs2, off); }
inline uint32_t addi(int rd, int rs, int32_t imm) { return I(0x13, 0, rd, rs, imm); }
inline uint32_t addiw(int rd, int rs, int32_t imm) { return I(0x1b, 0, rd, rs, imm); }
inline uint32_t slli(int rd, int rs, int sh) { return I(0x13, 1, rd, rs, sh); }
inline uint32_t lui(int rd, uint32_t imm20) { return 0x37 | rd << 7 | (imm20 & 0xfffff) << 12; }
inline uint32_t ld(int rd, int rs, int32_t off) { return I(0x03, 3, rd, rs, off); }
inline uint32_t fld(int fd, int rs, int32_t off) { return I(0x07, 3, fd, rs, off); }
inline uint32_t sd(int rs2, int rs1, int32_t off) { return S(0x23, 3, rs1, rs2, off); }
inline uint32_t sw(int rs2, int rs1, int32_t off) { return S(0x23, 2, rs1, rs2, off); }
inline uint32_t jalr(int rd, int rs, int32_t off) { return I(0x67, 0, rd, rs, off); }
inline uint32_t csrrw(int rd, uint32_t csr, int rs) { return I(0x73, 1, rd, rs, (int32_t)csr); }
inline uint32_t csrrs(int rd, uint32_t csr, int rs) { return I(0x73, 2, rd, rs, (int32_t)csr); }
constexpr uint32_t MRET = 0x30200073, FENCE = 0x0ff0000f, FENCE_I = 0x0000100f;
}

struct Checkpoint {
  // hart 0
  uint64_t pc = 0, prv = 3, mcycle = 0, minstret = 0, mip = 0;
  bool wfi = false;
  uint64_t x[32] = {}, f[32] = {};
  std::vector<std::pair<uint32_t, uint64_t>> csrs;   // in file (address) order
  // devices
  uint64_t mtime = 0; bool has_mtimecmp = false; uint64_t mtimecmp = 0;
  std::map<uint32_t, uint64_t> plic_prio;                       // source -> priority
  std::map<uint32_t, uint64_t> plic_thr;                        // context -> threshold
  std::map<std::pair<uint32_t, uint32_t>, uint64_t> plic_en;    // (context, word) -> bits
  std::vector<std::string> plic_other;                          // pending / claimed / level lines
  bool has_uart = false; uint64_t uart_ie = 0, uart_txctrl = 0, uart_rxctrl = 0, uart_div = 0; size_t uart_rx = 0;
  uint64_t time_csr = 1;   // checkpoints from before --no-time-csr have no key and were taken with the time CSR
  uint64_t asid = 2;       // spike --no-asid: 0; with ASIDs: 1; not recorded (spike before --no-asid): 2
  uint64_t tohost = 0, fromhost = 0;   // HTIF of the booted program (0: not recorded, or none)
};

inline std::map<std::string, std::string> read_sections(const std::string& path) {
  FILE* f = fopen(path.c_str(), "r");
  if (!f) fail("cannot read " + path);
  std::map<std::string, std::string> s; std::string name; char line[4096];
  while (fgets(line, sizeof line, f)) {
    std::string l(line);
    if (l.rfind("== ", 0) == 0) { name = l.substr(3); while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back(); }
    else s[name] += l;
  }
  fclose(f);
  return s;
}

inline Checkpoint parse(const std::string& dir) {
  Checkpoint c;
  auto sec = read_sections(dir + "/state.txt");
  {
    std::istringstream in(sec["meta"]); std::string k; uint64_t n;
    while (in >> k) {
      if (k == "version") { in >> n; if (n != 1) fail("unknown state.txt version " + std::to_string(n)); }
      else if (k == "harts") { in >> n; if (n != 1) fail("taken with " + std::to_string(n) + " harts; the SoC has one"); }
      else if (k == "mems") { in >> n; if (n != 1) fail("has " + std::to_string(n) + " memory regions; one (at DRAM_BASE) is supported"); }
      else if (k == "mem") { uint64_t i, base, size; in >> i >> base >> size;
        if (base != DRAM_BASE) fail("memory region at " + std::to_string(base) + ", not at DRAM_BASE");
        if (base + size > RESTORE_BASE) fail("memory region reaches the restore program at 0x480000000 (at most 16 GiB)"); }
      else if (k == "time_csr") in >> c.time_csr;
      else if (k == "asid") in >> c.asid;
      else if (k == "tohost") in >> c.tohost;
      else if (k == "fromhost") in >> c.fromhost;
    }
  }
  if (c.time_csr)
    fail("taken with the time CSR.  The core has none, and OpenSBI, which chose its time source at boot, would "
         "fault emulating rdtime.  Regenerate it with spike --no-time-csr");
  {
    if (!sec.count("hart 0")) fail("no hart 0 section");
    std::istringstream in(sec["hart 0"]); std::string k; uint64_t a, b, d;
    while (in >> k) {
      if (k == "pc") in >> c.pc;
      else if (k == "prv") in >> c.prv;
      else if (k == "v") { in >> a; if (a) fail("hart is in a virtualized mode (no hypervisor here)"); }
      else if (k == "wfi") { in >> a; c.wfi = a; }
      else if (k == "debug_mode") { in >> a; if (a) fail("hart is in debug mode"); }
      else if (k == "x") { in >> a >> b; if (a < 32) c.x[a] = b; }
      else if (k == "f") { in >> a >> b >> d; if (a < 32) c.f[a] = b; }
      else if (k == "csr") { in >> a >> b; c.csrs.push_back({(uint32_t)a, b}); }
      else if (k == "mcycle") in >> c.mcycle;
      else if (k == "minstret") in >> c.minstret;
      else if (k == "mip") in >> c.mip;
      else if (k == "vu" || k == "vregs") fail("has vector state (no vector unit here)");
    }
  }
  if (c.prv == 3) fail("taken in M-mode: mepc and mstatus.MPP/MPIE are live there, and the restore program's mret "
                       "overwrites them.  Take it at another position");
  if (c.prv != 0 && c.prv != 1) fail("bad privilege " + std::to_string(c.prv));
  {
    std::istringstream in(sec["clint"]); std::string k; uint64_t a, b;
    while (in >> k) {
      if (k == "mtime") in >> c.mtime;
      else if (k == "mtimecmp") { in >> a >> b; if (a == 0) { c.has_mtimecmp = true; c.mtimecmp = b; } }
    }
  }
  {
    std::istringstream in(sec["plic"]); std::string k, line; uint64_t a, b, d;
    while (in >> k) {
      if (k == "priority") { in >> a >> b; c.plic_prio[(uint32_t)a] = b; }
      else if (k == "threshold") { in >> a >> b; c.plic_thr[(uint32_t)a] = b; }
      else if (k == "enable") { in >> a >> b >> d; c.plic_en[{(uint32_t)a, (uint32_t)b}] = d; }
      else { std::getline(in, line); c.plic_other.push_back(k + line); }
    }
  }
  if (sec.count("sifive_uart 0")) {
    std::istringstream in(sec["sifive_uart 0"]); std::string k; uint64_t ip, v;
    while (in >> k) {
      if (k == "regs") { c.has_uart = true; in >> c.uart_ie >> ip >> c.uart_txctrl >> c.uart_rxctrl >> c.uart_div; }
      else if (k == "rx") { in >> v; c.uart_rx++; }
    }
  }
  return c;
}

// mem<i>.bin.zst / .gz: (u64 page number relative to the region base, 4 KiB) records of the non-zero pages
template <class WriteFn>
inline uint64_t load_memory(const std::string& dir, WriteFn&& write) {
  std::string base = dir + "/mem0.bin", cmd;
  struct stat st;
  if (stat((base + ".zst").c_str(), &st) == 0) cmd = "zstd -dcq '" + base + ".zst'";
  else if (stat((base + ".gz").c_str(), &st) == 0) cmd = "gzip -dc '" + base + ".gz'";
  else fail("missing " + base + ".zst or .gz");
  FILE* f = popen(cmd.c_str(), "r");
  if (!f) fail("cannot run " + cmd);
  std::vector<uint8_t> page(4096); uint64_t ppn, n = 0;
  while (fread(&ppn, 8, 1, f) == 1) {
    if (fread(page.data(), 1, 4096, f) != 4096) fail("truncated memory image");
    write(DRAM_BASE + (ppn << 12), page.data(), 4096);
    n++;
  }
  if (pclose(f) != 0) fail(cmd + " failed");
  return n;
}

// The restore program and its data, and what the loader learned building it.
struct Image {
  std::vector<uint32_t> code;      // at RESTORE_BASE
  std::vector<uint32_t> handler;   // at RESTORE_BASE + HANDLER_OFF
  std::vector<uint64_t> data;      // at RESTORE_BASE + DATA_OFF
  uint32_t stage1[4] = {};         // at DRAM_BASE
  uint64_t mret_pc = 0;
  std::vector<std::pair<uint32_t, uint64_t>> restored;   // CSRs written (address, saved value)
  std::vector<std::string> notes;                         // what is not restored, or only approximately
  struct Fixup {   // written into the models once the mret has retired
    uint64_t prv, mepc, mcause, mtval, mstatus, mcycle, minstret, mtime;
    uint64_t mhpmcounter[29];   // mhpmcounter3..31
  } fix{};
};

inline Image build(const Checkpoint& c, const uint8_t orig16[16], const std::function<bool(uint32_t)>& csr_exists) {
  using namespace enc;
  enum { ZERO = 0, T0 = 5, T1 = 6, T6 = 31 };
  Image im;
  auto& K = im.code;
  auto data = [&](uint64_t v) -> int32_t {            // offset of a new data word from t6 (= data base + 2048)
    im.data.push_back(v);
    int32_t o = (int32_t)(im.data.size() - 1) * 8 - 2048;
    if (o > 2047) fail("restore data exceeds 4 KiB");
    return o;
  };
  std::function<void(int, uint64_t)> li = [&](int rd, uint64_t v) {   // non-negative constants below 2^63
    int64_t lo = (int64_t)(v << 52) >> 52; uint64_t hi = (v - (uint64_t)lo) >> 12;
    if (v < 0x80000000ull) {
      if (hi) { K.push_back(lui(rd, (uint32_t)hi)); K.push_back(addiw(rd, rd, (int32_t)lo)); }
      else K.push_back(addi(rd, ZERO, (int32_t)lo));
    } else {
      li(rd, hi); K.push_back(slli(rd, rd, 12));
      if (lo) K.push_back(addi(rd, rd, (int32_t)lo));
    }
  };
  auto csrw_saved = [&](uint32_t a, uint64_t v) { K.push_back(ld(T0, T6, data(v))); K.push_back(csrrw(ZERO, a, T0)); };
  auto mmio = [&](uint64_t addr, uint64_t v, bool dword) {
    li(T1, addr); K.push_back(ld(T0, T6, data(v))); K.push_back(dword ? sd(T0, T1, 0) : sw(T0, T1, 0));
  };
  // stage 1 (at DRAM_BASE): t0 = RESTORE_BASE; jr t0
  // (RESTORE_BASE = k << shift with k < 2048, so two instructions build it)
  static_assert((RESTORE_BASE >> __builtin_ctzll(RESTORE_BASE)) < 2048, "stage 1 cannot build RESTORE_BASE");
  im.stage1[0] = addi(T0, ZERO, (int32_t)(RESTORE_BASE >> __builtin_ctzll(RESTORE_BASE)));
  im.stage1[1] = slli(T0, T0, __builtin_ctzll(RESTORE_BASE));
  im.stage1[2] = jalr(ZERO, T0, 0); im.stage1[3] = addi(ZERO, ZERO, 0);
  // t6 = data base + 2048
  li(T6, RESTORE_BASE + DATA_OFF + 2048);
  // 0. no interrupts in M-mode from here on (the bootrom leaves mstatus.MIE set); mstatus.FS on for step 2
  K.push_back(csrrw(ZERO, 0x304, ZERO));
  K.push_back(lui(T0, 0x6)); K.push_back(csrrw(ZERO, 0x300, T0));
  // 1. put DRAM_BASE back
  uint64_t o0, o1; memcpy(&o0, orig16, 8); memcpy(&o1, orig16 + 8, 8);
  li(T1, DRAM_BASE);
  K.push_back(ld(T0, T6, data(o0))); K.push_back(sd(T0, T1, 0));
  K.push_back(ld(T0, T6, data(o1))); K.push_back(sd(T0, T1, 8));
  K.push_back(FENCE); K.push_back(FENCE_I);
  // trap handler: skip the trapping instruction
  li(T0, RESTORE_BASE + HANDLER_OFF); K.push_back(csrrw(ZERO, 0x305, T0));
  // (an interrupt, which step 0 rules out, would return to the interrupted instruction)
  im.handler = {csrrs(T0, 0x342, ZERO), blt(T0, ZERO, 16), csrrs(T0, 0x341, ZERO), addi(T0, T0, 4), csrrw(ZERO, 0x341, T0), MRET};
  // 2. FP registers and fcsr (FS is on)
  for (int i = 0; i < 32; i++) K.push_back(fld(i, T6, data(c.f[i])));
  // devices: PLIC (source 1 = the UART; priority / threshold are 1 bit wide here), UART, CLINT mtimecmp
  for (auto& [src, p] : c.plic_prio) if (src == 1) mmio(PLIC + 4 * src, p, false);
  for (auto& [cw, bits] : c.plic_en) {
    if (bits & ~2ull) im.notes.push_back("PLIC context " + std::to_string(cw.first) + " enables sources other than 1 (only the UART, source 1, exists here)");
    mmio(PLIC + 0x2000 + 0x80 * cw.first + 4 * cw.second, bits, false);
  }
  for (auto& [ctx, t] : c.plic_thr) {
    mmio(PLIC + 0x200000 + 0x1000 * ctx, t, false);
    uint64_t p = c.plic_prio.count(1) ? c.plic_prio.at(1) : 0;
    if ((p > t) != (std::min<uint64_t>(p, 1) > std::min<uint64_t>(t, 1)))
      im.notes.push_back("PLIC context " + std::to_string(ctx) + ": priority " + std::to_string(p) + " vs threshold " + std::to_string(t) +
                         " does not survive the 1-bit priorities here");
  }
  for (auto& l : c.plic_other) im.notes.push_back("PLIC state not restored: " + l);
  if (c.has_uart) {
    mmio(UART + 0x18, c.uart_div, false); mmio(UART + 0x08, c.uart_txctrl, false);
    mmio(UART + 0x0c, c.uart_rxctrl, false); mmio(UART + 0x10, c.uart_ie, false);
    if (c.uart_rx) im.notes.push_back(std::to_string(c.uart_rx) + " received UART bytes dropped");
  }
  if (c.has_mtimecmp) mmio(CLINT + 0x4000, c.mtimecmp, true);
  mmio(CLINT, (c.mip >> 3) & 1, false);   // msip (spike keeps it in mip.MSIP)
  // 3. CSRs.  Handled elsewhere: mstatus/sstatus (final write), fflags/frm/fcsr (fcsr below), mtvec / mepc (final),
  // mip (below).
  auto special = [](uint32_t a) { return a == 0x300 || a == 0x100 || a == 0x001 || a == 0x002 || a == 0x003 || a == 0x305 || a == 0x341 || a == 0x344; };
  uint64_t mstatus = 0, mtvec = 0, fcsr = 0; bool have_ms = false;
  std::vector<std::pair<uint32_t, uint64_t>> pmpaddr, rest;
  for (auto& [a, v] : c.csrs) {
    if (a == 0x300) { mstatus = v; have_ms = true; }
    if (a == 0x305) mtvec = v;
    if (a == 0x003) fcsr = v;
    if (special(a)) continue;
    if (!csr_exists(a)) { if (v) im.notes.push_back("CSR 0x" + [&]{ char b[16]; snprintf(b, sizeof b, "%03x", a); return std::string(b); }() + " = " + std::to_string(v) + " does not exist here"); continue; }
    ((a >= 0x3b0 && a < 0x3f0) ? pmpaddr : rest).push_back({a, v});
  }
  if (!have_ms) fail("no mstatus in the checkpoint");
  K.push_back(ld(T0, T6, data(fcsr))); K.push_back(csrrw(ZERO, 0x003, T0));
  for (auto& [a, v] : pmpaddr) { csrw_saved(a, v); im.restored.push_back({a, v}); }
  for (int pass = 0; pass < 2; pass++) for (auto& [a, v] : rest) { csrw_saved(a, v); if (pass) im.restored.push_back({a, v}); }
  for (auto& [a, v] : rest) if (a >= 0x3a0 && a < 0x3b0 && (v & 0x8080808080808080ull)) im.notes.push_back("locked PMP entries: the restore program runs under them");
  csrw_saved(0x344, c.mip & 0x222);   // SSIP, STIP, SEIP; MTIP / MEIP / MSIP follow from the devices
  if (c.mip & ~0x222ull & ~0x888ull) im.notes.push_back("mip bits outside the standard interrupts not restored");
  csrw_saved(0xb00, c.mcycle);
  mmio(CLINT + 0xbff8, c.mtime, true);
  // 4. mstatus as mret will turn it into the saved one; mepc; mtvec; minstret
  const uint64_t MS_MIE = 8, MS_MPIE = 0x80, MS_MPP = 0x1800, MS_MPRV = 1ull << 17;
  uint64_t pre = (mstatus & ~(MS_MIE | MS_MPIE | MS_MPP | MS_MPRV)) | ((mstatus & MS_MIE) ? MS_MPIE : 0) | (c.prv << 11);
  csrw_saved(0x300, pre);
  csrw_saved(0x341, c.pc);
  csrw_saved(0x305, mtvec);
  constexpr uint64_t AFTER_MINSTRET = 32;   // 31 loads + mret retire after the write (which itself is not counted)
  csrw_saved(0xb02, c.minstret - AFTER_MINSTRET);
  // 5. x1..x30, then x31 (the data base), mret
  for (int i = 1; i < 31; i++) K.push_back(ld(i, T6, data(c.x[i])));
  K.push_back(ld(T6, T6, data(c.x[31])));
  im.mret_pc = RESTORE_BASE + 4 * K.size();
  K.push_back(MRET);
  if (4 * K.size() > HANDLER_OFF) fail("restore program too long");
  auto saved = [&](uint32_t a) { for (auto& [k, v] : c.csrs) if (k == a) return v; return (uint64_t)0; };
  im.fix.prv = c.prv; im.fix.mepc = saved(0x341); im.fix.mcause = saved(0x342); im.fix.mtval = saved(0x343);
  im.fix.mstatus = mstatus; im.fix.mcycle = c.mcycle; im.fix.minstret = c.minstret; im.fix.mtime = c.mtime;
  for (int i = 0; i < 29; i++) im.fix.mhpmcounter[i] = saved(0xb03 + i);
  if (c.wfi) im.notes.push_back("hart was in WFI: it resumes after the wfi (a spurious wakeup)");
  return im;
}

// The restored checkpoint as a self-restoring ELF (run_soc --checkpoint-export): the memory image with the stage-1 jump
// at DRAM_BASE, the restore program, its trap handler and data, and tohost / fromhost symbols, so that any harness
// that boots ELFs through the bootrom (chipyard's Verilator simulation with +loadmem=, or run_soc --elf) restores it.
// Runs of non-zero pages become PT_LOAD segments; gaps of up to 64 KiB between them are filled with zeros.
inline void export_elf(const std::string& path, const std::string& dir, const Image& im, uint64_t tohost, uint64_t fromhost) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) fail("cannot write " + path);
  struct Seg { uint64_t vaddr, off, size; };
  std::vector<Seg> segs;
  constexpr uint64_t EH = 64, MERGE = 64 << 10;
  std::vector<uint8_t> zeros(MERGE);
  fwrite(zeros.data(), 1, EH, f);   // the ELF header, written last
  uint64_t pos = EH;
  auto put = [&](uint64_t a, const uint8_t* p, size_t n) {
    if (!segs.empty()) {
      Seg& l = segs.back(); uint64_t end = l.vaddr + l.size;
      if (a >= end && a - end <= MERGE) {   // extend the last segment (zeros over the gap)
        fwrite(zeros.data(), 1, a - end, f); fwrite(p, 1, n, f); l.size += a - end + n; pos += a - end + n; return;
      }
    }
    segs.push_back({a, pos, n}); fwrite(p, 1, n, f); pos += n;
  };
  bool dram_page = false;
  load_memory(dir, [&](uint64_t a, const uint8_t* p, size_t n) {
    if (a != DRAM_BASE) { put(a, p, n); return; }
    std::vector<uint8_t> pg(p, p + n); memcpy(pg.data(), im.stage1, sizeof im.stage1); put(a, pg.data(), n); dram_page = true;
  });
  if (!dram_page) put(DRAM_BASE, (const uint8_t*)im.stage1, sizeof im.stage1);   // (pages arrive in address order)
  std::vector<uint8_t> rp(DATA_OFF + 8 * im.data.size(), 0);   // restore program, handler and data in one segment
  memcpy(rp.data(), im.code.data(), 4 * im.code.size());
  memcpy(rp.data() + HANDLER_OFF, im.handler.data(), 4 * im.handler.size());
  memcpy(rp.data() + DATA_OFF, im.data.data(), 8 * im.data.size());
  put(RESTORE_BASE, rp.data(), rp.size());
  // program headers, then .symtab / .strtab / .shstrtab and the section headers
  while (pos % 8) { fputc(0, f); pos++; }
  const uint64_t phoff = pos;
  for (auto& sg : segs) {
    uint8_t ph[56] = {}; uint32_t type = 1, flags = 7; uint64_t align = 1;
    memcpy(ph, &type, 4); memcpy(ph + 4, &flags, 4); memcpy(ph + 8, &sg.off, 8); memcpy(ph + 16, &sg.vaddr, 8);
    memcpy(ph + 24, &sg.vaddr, 8); memcpy(ph + 32, &sg.size, 8); memcpy(ph + 40, &sg.size, 8); memcpy(ph + 48, &align, 8);
    fwrite(ph, 1, 56, f); pos += 56;
  }
  const std::string strtab = std::string("\0tohost\0fromhost\0", 17), shstr = std::string("\0.symtab\0.strtab\0.shstrtab\0", 27);
  const bool htif = tohost && fromhost;   // without them fesvr loads the ELF but has no HTIF
  auto sym = [&](uint32_t name, uint64_t value) {
    uint8_t e[24] = {}; memcpy(e, &name, 4); e[4] = 0x10 /* STB_GLOBAL, STT_NOTYPE */; uint16_t shndx = 0xfff1 /* SHN_ABS */;
    memcpy(e + 6, &shndx, 2); memcpy(e + 8, &value, 8); fwrite(e, 1, 24, f); pos += 24; };
  const uint64_t symoff = pos;
  { uint8_t e[24] = {}; fwrite(e, 1, 24, f); pos += 24; }
  if (htif) { sym(1, tohost); sym(8, fromhost); }
  const uint64_t stroff = pos; fwrite(strtab.data(), 1, strtab.size(), f); pos += strtab.size();
  const uint64_t shstroff = pos; fwrite(shstr.data(), 1, shstr.size(), f); pos += shstr.size();
  while (pos % 8) { fputc(0, f); pos++; }
  const uint64_t shoff = pos;
  auto sh = [&](uint32_t name, uint32_t type, uint64_t off, uint64_t size, uint32_t link, uint32_t info, uint64_t entsize) {
    uint8_t e[64] = {}; memcpy(e, &name, 4); memcpy(e + 4, &type, 4); memcpy(e + 24, &off, 8); memcpy(e + 32, &size, 8);
    memcpy(e + 40, &link, 4); memcpy(e + 44, &info, 4); uint64_t al = 1; memcpy(e + 48, &al, 8); memcpy(e + 56, &entsize, 8);
    fwrite(e, 1, 64, f); pos += 64; };
  sh(0, 0, 0, 0, 0, 0, 0);
  sh(1, 2 /* SHT_SYMTAB */, symoff, (htif ? 3 : 1) * 24, 2, 1, 24);
  sh(9, 3 /* SHT_STRTAB */, stroff, strtab.size(), 0, 0, 0);
  sh(17, 3, shstroff, shstr.size(), 0, 0, 0);
  if (segs.size() >= 0xffff) fail("too many segments for an ELF header");
  uint8_t eh[64] = {0x7f, 'E', 'L', 'F', 2 /* 64-bit */, 1 /* LE */, 1 /* version */};
  auto w16 = [&](int o, uint16_t v) { memcpy(eh + o, &v, 2); }; auto w32 = [&](int o, uint32_t v) { memcpy(eh + o, &v, 4); };
  auto w64 = [&](int o, uint64_t v) { memcpy(eh + o, &v, 8); };
  w16(0x10, 2 /* ET_EXEC */); w16(0x12, 243 /* EM_RISCV */); w32(0x14, 1); w64(0x18, DRAM_BASE); w64(0x20, phoff); w64(0x28, shoff);
  w32(0x30, 0x5 /* RVC, double-float ABI */); w16(0x34, 64); w16(0x36, 56); w16(0x38, (uint16_t)segs.size()); w16(0x3a, 64); w16(0x3c, 4); w16(0x3e, 3);
  fseek(f, 0, SEEK_SET); fwrite(eh, 1, 64, f);
  if (fclose(f) != 0) fail("writing " + path + " failed");
  fprintf(stderr, "checkpoint: wrote %s: %zu segments, %.1f MiB%s\n", path.c_str(), segs.size(), pos / 1048576.0,
          htif ? "" : " (no tohost / fromhost: the checkpoint does not record them, so it has no HTIF)");
}

}  // namespace spike_ckpt
