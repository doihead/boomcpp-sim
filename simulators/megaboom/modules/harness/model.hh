#pragma once
// NOTE: tools Makefile only tracks model.hh; touch it after editing serial.hh.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "kernel/module.hh"
#include "TestHarness_ports.hh"
#include "serial.hh"
// Test-harness model: ports.in = what the SoC (DigitalTop) drives, ports.out = what the harness drives into it.
// boomcpp::trace_context().dir + "/bench.elf" is the program (+loadmem image) for the current trace.

// Sparse byte-addressed backing memory (SimDRAM magic mode).  The program image stays mmap'd and a 64 KiB page is
// materialized from its PT_LOAD segments on first touch, so a multi-GB Linux checkpoint costs RSS only for the pages a
// window actually touches (and the file pages are shared through the page cache by every process on the node).
struct HarnessMem {
  static constexpr uint64_t PG = 1ull << 16;
  std::unordered_map<uint64_t, std::unique_ptr<uint8_t[]>> pages;
  uint64_t last_pn = ~0ull; uint8_t* last_pg = nullptr;
  const uint8_t* img = nullptr; size_t img_size = 0;
  struct Seg { uint64_t paddr, filesz, memsz; const uint8_t* src; };
  std::vector<Seg> segs;                      // in program-header order (later segments override earlier ones, as a copy would)
  void fill_from_image(uint64_t base, uint8_t* dst) {
    for (auto& s : segs) {
      uint64_t lo = std::max(base, s.paddr), hi = std::min(base + PG, s.paddr + s.filesz);
      if (lo < hi) memcpy(dst + (lo - base), s.src + (lo - s.paddr), hi - lo);
      uint64_t zlo = std::max(base, s.paddr + s.filesz), zhi = std::min(base + PG, s.paddr + s.memsz);
      if (zlo < zhi) memset(dst + (zlo - base), 0, zhi - zlo);
    }
  }
  uint8_t* page(uint64_t a) {
    uint64_t pn = a / PG;
    if (pn == last_pn) return last_pg;
    auto& p = pages[pn];
    if (!p) { p.reset(new uint8_t[PG]); memset(p.get(), 0, PG); if (!segs.empty()) fill_from_image(pn * PG, p.get()); }
    last_pn = pn; last_pg = p.get();
    return last_pg;
  }
  void clear() {
    pages.clear(); last_pn = ~0ull; last_pg = nullptr; segs.clear();
    if (img) munmap((void*)img, img_size);
    img = nullptr; img_size = 0;
  }
  ~HarnessMem() { clear(); }
  uint8_t& at(uint64_t a) { return page(a)[a % PG]; }
  uint64_t rd64(uint64_t a) {  // a 8-aligned
    uint64_t v; memcpy(&v, page(a) + (a % PG), 8); return v;
  }
  void write(uint64_t a, const uint8_t* src, size_t n) {   // page-wise copy (checkpoint images are GBs)
    while (n) { uint8_t* pg = page(a); size_t off = a % PG, k = std::min<size_t>(n, PG - off); memcpy(pg + off, src, k); a += k; src += k; n -= k; }
  }
  void zero(uint64_t a, size_t n) {
    while (n) { uint8_t* pg = page(a); size_t off = a % PG, k = std::min<size_t>(n, PG - off); memset(pg + off, 0, k); a += k; n -= k; }
  }
  uint64_t sym_tohost = 0, sym_fromhost = 0;
  void load_elf(const std::string& path) {
    // mmap'd: a Linux checkpoint image (fesvr.elf) is ~1.6 GB with ~18 PT_LOAD segments across a 64 GiB DRAM range
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) { fprintf(stderr, "harness: cannot open %s\n", path.c_str()); return; }
    struct stat st; fstat(fd, &st); size_t fsz = (size_t)st.st_size;
    const uint8_t* b = (const uint8_t*)mmap(nullptr, fsz, PROT_READ, MAP_PRIVATE, fd, 0); close(fd);
    if (b == MAP_FAILED) { fprintf(stderr, "harness: mmap %s failed\n", path.c_str()); return; }
    img = b; img_size = fsz;                 // kept mapped: pages are filled from it on first touch
    auto u16 = [&](size_t o) { uint16_t v; memcpy(&v, &b[o], 2); return (uint64_t)v; };
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, &b[o], 4); return (uint64_t)v; };
    auto u64 = [&](size_t o) { uint64_t v; memcpy(&v, &b[o], 8); return v; };
    if (fsz < 64 || b[4] != 2) { fprintf(stderr, "harness: not ELF64\n"); return; }
    uint64_t phoff = u64(0x20); uint64_t phentsize = u16(0x36), phnum = u16(0x38);
    // fesvr (elfloader.cc / htif.h load_offset): an ET_DYN image (e.g. FireMarshal's PIC OpenSBI fw_payload, linked at 0)
    // is loaded at DRAM_BASE and its symbols offset with it; ET_EXEC images load at their physical addresses
    const uint64_t load_offset = u16(0x10) == 3 ? 0x80000000ull : 0;   // DRAM_BASE
    for (uint64_t i = 0; i < phnum; i++) {
      size_t ph = phoff + i * phentsize;
      if (u32(ph) != 1) continue;  // PT_LOAD
      uint64_t off = u64(ph + 8), paddr = u64(ph + 24), filesz = u64(ph + 32), memsz = u64(ph + 40);
      if (!memsz) continue;
      segs.push_back({paddr + load_offset, filesz, memsz, b + off});
    }
    // symbols (tohost / fromhost)
    uint64_t shoff = u64(0x28), shentsize = u16(0x3a), shnum = u16(0x3c);
    for (uint64_t i = 0; i < shnum; i++) {
      size_t sh = shoff + i * shentsize;
      if (u32(sh + 4) != 2) continue;  // SHT_SYMTAB
      uint64_t off = u64(sh + 24), size = u64(sh + 32), link = u32(sh + 40), ent = u64(sh + 56);
      size_t strsh = shoff + link * shentsize; uint64_t stroff = u64(strsh + 24);
      for (uint64_t k = 0; ent && k < size / ent; k++) {
        size_t sy = off + k * ent;
        const char* nm = (const char*)&b[stroff + u32(sy)];
        uint64_t val = u64(sy + 8);
        if (!strcmp(nm, "tohost")) sym_tohost = val + load_offset;
        if (!strcmp(nm, "fromhost")) sym_fromhost = val + load_offset;
      }
    }
  }
};

struct TestHarnessModel : boomcpp::Module<TestHarnessPorts> {
  // --- timing constants (trace cycle numbers) ---
  static constexpr uint64_t RESET_IO_END = 389;   // TestDriver reset falls (777.7ns / 2ns)
  static constexpr uint64_t HART_RESET_END = 392;
  static constexpr uint64_t DRAM_RESET_END = 403; // first cycle whose latch ticks SimDRAM
  static constexpr uint64_t SER_RESET_EDGE = 402;  // slow edge at which the harness reset deasserts
  static constexpr uint64_t TCK_END = 408;

  uint64_t cyc = 0;
  HarnessMem mem;
  // Port aliasing (tools/run_soc_main.cc): the runner points out_ at the SoC's input struct and in_ at its output struct
  // (same field order, pinned by the runner's static_asserts), so evaluate() writes the SoC's inputs directly and latch()
  // reads its outputs directly instead of the runner copying both port structs every cycle.  Unbound (the default) both
  // are the model's own ports.  pre_snapshot() refreshes ports from the aliases before a record is packed.
  using In = decltype(TestHarnessPorts::in); using Out = decltype(TestHarnessPorts::out);
  Out* out_ = &ports.out; const In* in_ = &ports.in;
  void bind_out(void* p) { out_ = static_cast<Out*>(p); }
  void bind_in(const void* p) { in_ = static_cast<const In*>(p); }
  void pre_snapshot() {
    if (out_ != &ports.out) std::memcpy(&ports.out, out_, sizeof(ports.out));
    if (in_ != &ports.in) std::memcpy(&ports.in, in_, sizeof(ports.in));
  }
  // standalone-run contract: set when SimTSI's exit register goes nonzero (fesvr saw the tohost exit);
  // TestHarness io_success / the SimTSI assert then end the simulation. Never affects ports.
  bool done = false;
  int exit_code = 0;
  // Checkpoint windows (WithRetireCountStop harness binder): <dir>/roi.txt = "start_pc(hex) skip insts".  The binder arms
  // when a lane retires start_pc (that cycle's retirements are not counted), then counts valid && !exception retirements
  // per cycle; when the registered count reaches skip+insts it fires and TestHarness success ends the simulation.
  struct { bool enabled = false; uint64_t start_pc = 0, skip = 0, insts = 0; bool armed = false, fired = false; uint64_t count = 0; } roi;
  int roi_lanes = 0; int roi_valid[8] = {}, roi_exc[8] = {}, roi_iaddr[8] = {};
  static int in_index(const char* name) {    // field index in ports.in == index in TestHarnessPorts::INPUTS (all fields are uint64_t)
    for (size_t i = 0; i < TestHarnessPorts::N_IN; i++) if (!strcmp(TestHarnessPorts::INPUTS[i].name, name)) return (int)i;
    return -1;
  }
  // The ROI comes from <dir>/roi.txt, or else from the RTL run's simulator arguments recorded in <dir>/run.json
  // ("+roi_start_pc=<hex>", "+roi_skip=<n>", "+roi_insts=<n>": the WithRetireCountStop binder's plusargs).
  void roi_init(const std::string& dir) {
    roi = {}; roi_lanes = 0;
    unsigned long long pc = 0, skip = 0, insts = 0;
    if (FILE* f = fopen((dir + "/roi.txt").c_str(), "r")) {
      if (fscanf(f, "%llx %llu %llu", &pc, &skip, &insts) == 3 && pc) { roi.enabled = true; roi.start_pc = pc; roi.skip = skip; roi.insts = insts; }
      fclose(f);
    } else if (FILE* f = fopen((dir + "/run.json").c_str(), "r")) {
      std::string txt; char buf[65536]; size_t n;
      while ((n = fread(buf, 1, sizeof buf, f)) > 0) txt.append(buf, n);
      fclose(f);
      auto plusarg = [&](const char* key, int base, unsigned long long& out) {
        size_t p = txt.find(std::string("\"+") + key + "=");
        if (p == std::string::npos) return false;
        out = strtoull(txt.c_str() + p + strlen(key) + 3, nullptr, base); return true;
      };
      if (plusarg("roi_start_pc", 16, pc) && plusarg("roi_insts", 10, insts) && pc) {
        if (!plusarg("roi_skip", 10, skip)) skip = 0;
        roi.enabled = true; roi.start_pc = pc; roi.skip = skip; roi.insts = insts;
      }
    }
    if (!roi.enabled) return;
    static_assert(sizeof(ports.in) == TestHarnessPorts::N_IN * sizeof(uint64_t), "ports.in must be a flat array of uint64_t fields");
    for (int k = 0; k < 8; k++) {
      char nv[64], ne[64], na[64];
      snprintf(nv, sizeof nv, "tio_traces_0_trace_insns_%d_valid", k); snprintf(ne, sizeof ne, "tio_traces_0_trace_insns_%d_exception", k); snprintf(na, sizeof na, "tio_traces_0_trace_insns_%d_iaddr", k);
      int iv = in_index(nv), ie = in_index(ne), ia = in_index(na);
      if (iv < 0 || ie < 0 || ia < 0) break;
      roi_valid[roi_lanes] = iv; roi_exc[roi_lanes] = ie; roi_iaddr[roi_lanes] = ia; roi_lanes++;
    }
    if (!roi_lanes) { fprintf(stderr, "harness: roi.txt given but DigitalTop has no trace port lanes\n"); roi.enabled = false; }
  }
  void roi_tick() {   // the binder's registers, updated at the (trace == SoC) clock edge from this cycle's trace-port values
    const uint64_t* f = (const uint64_t*)in_;
    bool hit = false; uint64_t pop = 0;
    for (int k = 0; k < roi_lanes; k++) {
      if (f[roi_valid[k]] && !f[roi_exc[k]]) { pop++; if (f[roi_iaddr[k]] == roi.start_pc) hit = true; }
    }
    bool armed0 = roi.armed; uint64_t count0 = roi.count;
    if (!armed0 && hit) roi.armed = true;
    if (armed0) roi.count += pop;
    if (armed0 && !roi.fired && count0 >= roi.skip + roi.insts) { roi.fired = true; if (!done) { done = true; exit_code = 0; } }
  }
  std::unique_ptr<hser::Serial> sp;
  bool hrst = true;   // harness reset (ResetCatchAndSync on the slow clock), as seen by slow-domain flops

  // SimDRAM output registers
  bool ar_ready_r = 0, aw_ready_r = 0, w_ready_r = 0, r_valid_r = 0, r_last_r = 0, b_valid_r = 0;
  uint64_t r_id_r = 0, r_data_r = 0, b_id_r = 0;
  // mm_magic_t state
  struct RResp { uint64_t id, data; bool last; };
  bool store_inflight = false;
  uint64_t store_addr = 0, store_id = 0, store_size = 0, store_count = 0;
  std::deque<uint64_t> bresp;
  std::deque<RResp> rresp;
  static constexpr uint64_t MEM_BASE = 0x80000000ull;
  bool no_elf = false;   // start with empty memory (the runner loads a checkpoint into `mem` after init())

  void init() override {
    cyc = 0;
    mem.clear();
    if (!no_elf) mem.load_elf(boomcpp::trace_context().dir + "/bench.elf");
    ar_ready_r = aw_ready_r = w_ready_r = r_valid_r = r_last_r = b_valid_r = 0;
    r_id_r = r_data_r = b_id_r = 0;
    store_inflight = false; store_addr = store_id = store_size = store_count = 0;
    bresp.clear(); rresp.clear();
    sp.reset(new hser::Serial());
    sp->tohost_addr = mem.sym_tohost; sp->fromhost_addr = mem.sym_fromhost;
    hrst = true;
    dram_primed = false;
    done = false; exit_code = 0;
    roi_init(boomcpp::trace_context().dir);
  }

  void evaluate() override {
    auto& o = *out_;
    o.auto_chipyard_prcictrl_domain_reset_setter_clock_in_member_allClocks_uncore_clock = 1;
    o.auto_chipyard_prcictrl_domain_reset_setter_clock_in_member_allClocks_uncore_reset = cyc < RESET_IO_END;
    o.resetctrl_hartIsInReset_0 = cyc < HART_RESET_END;
    o.debug_clock = 1;
    o.debug_reset = 1;
    o.debug_systemjtag_jtag_TCK = (cyc >= 3 && cyc < TCK_END) ? (((cyc - 3) / 5) % 2 == 0) : 0;
    o.debug_systemjtag_jtag_TMS = 0;
    o.debug_systemjtag_jtag_TDI = 0;
    o.debug_systemjtag_reset = 1;
    o.debug_dmactiveAck = 0;
    o.mem_axi4_0_aw_ready = aw_ready_r;
    o.mem_axi4_0_w_ready = w_ready_r;
    o.mem_axi4_0_b_valid = b_valid_r;
    o.mem_axi4_0_b_bits_id = b_id_r;
    o.mem_axi4_0_b_bits_resp = 0;
    o.mem_axi4_0_ar_ready = ar_ready_r;
    o.mem_axi4_0_r_valid = r_valid_r;
    o.mem_axi4_0_r_bits_id = r_id_r;
    o.mem_axi4_0_r_bits_data = r_data_r;
    o.mem_axi4_0_r_bits_resp = 0;
    o.mem_axi4_0_r_bits_last = r_last_r;
    o.custom_boot = 0;
    o.serial_tl_0_in_valid = sp->out_valid(hrst);
    o.serial_tl_0_in_bits_phit = sp->out_bits();
    o.serial_tl_0_out_ready = sp->in_ready(hrst);
    o.serial_tl_0_clock_in = (cyc % 5) >= 2;
    o.uart_0_rxd = cyc >= 3;
  }

  bool dram_primed = false;
  void dram_tick() {
    auto& i = *in_;
    // idle fast path: nothing can fire and no responses are queued -> output registers are unchanged
    if (dram_primed && !i.mem_axi4_0_ar_valid && !i.mem_axi4_0_aw_valid && !store_inflight && rresp.empty() && bresp.empty())
      return;
    dram_primed = true;
    bool ar_fire = i.mem_axi4_0_ar_valid;            // ar_ready() == true
    bool aw_fire = i.mem_axi4_0_aw_valid && !store_inflight;
    bool w_fire = i.mem_axi4_0_w_valid && store_inflight;
    bool r_fire = !rresp.empty() && i.mem_axi4_0_r_ready;
    bool b_fire = !bresp.empty() && i.mem_axi4_0_b_ready;
    if (ar_fire) {
      uint64_t start = (i.mem_axi4_0_ar_bits_addr / 8) * 8, len = i.mem_axi4_0_ar_bits_len;
      for (uint64_t k = 0; k <= len; k++) rresp.push_back({i.mem_axi4_0_ar_bits_id, mem.rd64(start + k * 8), k == len});
    }
    if (aw_fire) {
      store_addr = i.mem_axi4_0_aw_bits_addr; store_id = i.mem_axi4_0_aw_bits_id;
      store_count = i.mem_axi4_0_aw_bits_len + 1; store_size = 1ull << i.mem_axi4_0_aw_bits_size;
      store_inflight = true;
    }
    if (w_fire) {
      uint64_t addr = store_addr - MEM_BASE;
      uint64_t strb = i.mem_axi4_0_w_bits_strb;
      strb &= ((1ull << store_size) - 1) << (addr % 8);
      uint64_t base = MEM_BASE + (addr / 8) * 8, d = i.mem_axi4_0_w_bits_data;
      for (int k = 0; k < 8; k++) { if (strb & 1) mem.at(base + k) = (uint8_t)(d >> (8 * k)); strb >>= 1; }
      store_addr += store_size;
      if (--store_count == 0) { store_inflight = false; bresp.push_back(store_id); }
    }
    if (b_fire) bresp.pop_front();
    if (r_fire) rresp.pop_front();
    ar_ready_r = 1;
    aw_ready_r = !store_inflight;
    w_ready_r = store_inflight;
    r_valid_r = !rresp.empty();
    r_id_r = r_valid_r ? rresp.front().id : 0;
    r_last_r = r_valid_r ? rresp.front().last : 0;
    r_data_r = r_valid_r ? rresp.front().data : mem.rd64(MEM_BASE);
    b_valid_r = !bresp.empty();
    b_id_r = b_valid_r ? bresp.front() : 0;
  }

  void latch() override {
    if (roi.enabled && !roi.fired && cyc >= HART_RESET_END) roi_tick();
    if (cyc >= DRAM_RESET_END) dram_tick();
    if (cyc % 5 == 2) {
      auto& i = *in_;
      sp->tick(hrst, i.serial_tl_0_in_ready, i.serial_tl_0_out_valid, (uint32_t)i.serial_tl_0_out_bits_phit);
      if (cyc >= SER_RESET_EDGE) hrst = false;
      if (!done && sp->tsi_exit) { done = true; exit_code = (int)(sp->tsi_exit >> 1); }
    }
    cyc++;
  }
};
