#pragma once
// Harness side of the serial-TL link: SimTSI (fesvr host, loadmem mode) -> TSIToTileLink -> TLBuffer ->
// TLSerdesser_SerialRAM -> DecoupledSerialPhy (AsyncQueues, PhitArbiter/PhitDemux).  Everything here is on
// the slow (100 MHz) harness clock; tick() is one slow posedge.
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <vector>
#include <cstring>
#include <algorithm>
#include <ucontext.h>

namespace hser {

// rocket-chip AsyncQueue (depth 8, sync 3, safe), both sides on the same clock and reset.
// Gray-coded pointers are kept in binary (the mapping is a bijection on both sides).
struct AsyncQ {
  uint64_t mem[8] = {};
  // source
  uint32_t widx_bin = 0, widx_reg = 0;   // widx_reg: registered (gray in RTL) write pointer
  uint32_t ridx_sync[3] = {};            // sink ridx_reg synchronised into source
  bool ready_reg = false;
  // sink
  uint32_t ridx_bin = 0, ridx_reg = 0;
  uint32_t widx_sync[3] = {};
  bool valid_reg = false;
  uint64_t deq_bits = 0;
  uint32_t nticks = 0;                   // non-reset ticks (drives the safe valid chains)
  bool sink_ready() const { return nticks >= 12; }
  bool source_ready() const { return nticks >= 12; }
  bool enq_ready() const { return ready_reg && sink_ready(); }
  bool deq_valid() const { return valid_reg && source_ready(); }
  uint64_t deq_data() const { return deq_bits; }
  // all pointers equal and fully synchronised, safe chains up: a tick with no enq/deq changes nothing
  bool settled() const {
    return nticks >= 12 && widx_bin == widx_reg && ridx_bin == ridx_reg && widx_reg == ridx_reg &&
           ridx_sync[0] == ridx_reg && ridx_sync[1] == ridx_reg && ridx_sync[2] == ridx_reg &&
           widx_sync[0] == widx_reg && widx_sync[1] == widx_reg && widx_sync[2] == widx_reg && !valid_reg && ready_reg;
  }
  void reset() {
    widx_bin = widx_reg = 0; ridx_sync[0] = ridx_sync[1] = ridx_sync[2] = 0; ready_reg = false;
    ridx_bin = ridx_reg = 0; widx_sync[0] = widx_sync[1] = widx_sync[2] = 0; valid_reg = false;
    nticks = 0;
  }
  void tick(bool rst, bool enq_valid, uint64_t enq_bits, bool deq_ready) {
    if (rst) { reset(); return; }
    bool sinkr = sink_ready(), srcr = source_ready();
    bool enq_fire = enq_valid && enq_ready();
    bool deq_fire = deq_valid() && deq_ready;
    // source
    uint32_t w_next = sinkr ? ((widx_bin + enq_fire) & 15) : 0;
    bool ready = sinkr && (((w_next - ridx_sync[2]) & 15) != 8);
    if (enq_fire) mem[widx_reg & 7] = enq_bits;
    // sink
    uint32_t r_next = srcr ? ((ridx_bin + deq_fire) & 15) : 0;
    bool valid = srcr && (r_next != widx_sync[2]);
    if (valid) deq_bits = mem[r_next & 7];   // note: mem read before this tick's write lands? see below
    // registers
    uint32_t old_widx_reg = widx_reg, old_ridx_reg = ridx_reg;
    widx_bin = w_next; widx_reg = w_next; ready_reg = ready;
    ridx_sync[2] = ridx_sync[1]; ridx_sync[1] = ridx_sync[0]; ridx_sync[0] = old_ridx_reg;
    ridx_bin = r_next; ridx_reg = r_next; valid_reg = valid;
    widx_sync[2] = widx_sync[1]; widx_sync[1] = widx_sync[0]; widx_sync[0] = old_widx_reg;
    nticks++;
  }
};

// chisel3.util.Queue (pipe=false, flow=false)
struct Q {
  std::deque<uint64_t> d; size_t n;
  explicit Q(size_t n_) : n(n_) {}
  bool enq_ready() const { return d.size() < n; }
  bool deq_valid() const { return !d.empty(); }
  uint64_t deq_bits() const { return d.empty() ? 0 : d.front(); }
};

struct ABits { uint32_t opcode, size; uint64_t addr, data; uint32_t mask; };

struct Serial {
  // ---------------- host (fesvr tsi_t + htif run loop, on its own context like fesvr) ----------------
  std::deque<uint32_t> in_data, out_data;
  uint64_t tohost_addr = 0, fromhost_addr = 0;
  bool done = false; uint64_t exitcode = 0; bool has_exitcode = false;
  ucontext_t host_ctx{}, target_ctx{};
  std::unique_ptr<char[]> host_stack;
  bool host_started = false, host_finished = false, host_blocked = false;
  std::deque<uint64_t> fromhost_queue;
  // SimTSI regs
  bool tsi_in_valid = 0, tsi_out_ready = 0; uint32_t tsi_in_bits = 0, tsi_exit = 0;

  // ---------------- TSIToTileLink ----------------
  enum { s_cmd, s_addr, s_len, s_read_req, s_read_data, s_read_body, s_write_body, s_write_data, s_write_ack };
  uint32_t state = s_cmd, cmd = 0, idx = 0, bodyValid = 0;
  uint64_t addr = 0, len = 0; uint32_t body[2] = {0, 0};

  // ---------------- TLBuffer (A and D, 2 entries) ----------------
  std::deque<ABits> abuf;
  std::deque<uint64_t> dbuf;  // D data (only field TSIToTileLink uses)

  // ---------------- serdesser TX (A) ----------------
  bool aq_full = false; ABits aq_bits{};      // TLAToBeat Queue(1, pipe, flow)
  bool a_is_body = false;
  uint32_t ser_beat = 0; uint32_t ser_data[3] = {};
  // phy out ch4
  Q pq_out{8};
  AsyncQ aq_out;
  // arbiter
  uint32_t arb_beat = 0, arb_chosen = 0;

  // ---------------- RX (D) ----------------
  uint32_t dmx_beat = 0, dmx_chan = 0;
  AsyncQ aq_in;
  Q pq_in{8};
  uint32_t des_beat = 0; uint32_t des_data[2] = {};
  bool d_is_const = true; uint64_t d_const_reg = 0;

  void reset_all() {
    state = s_cmd; abuf.clear(); dbuf.clear(); aq_full = false; a_is_body = false; ser_beat = 0;
    pq_out.d.clear(); arb_beat = 0; dmx_beat = 0; pq_in.d.clear(); des_beat = 0; d_is_const = true;
    tsi_in_valid = 0; tsi_out_ready = 0; tsi_exit = 0; tsi_in_bits = 0;
  }

  // --- helpers ---
  static uint32_t mask_gen(uint64_t a, uint32_t size) {
    uint32_t bytes = 1u << size; if (bytes >= 8) return 0xff;
    uint32_t m = ((1u << bytes) - 1) << (a & 7 & ~(bytes - 1)); return m & 0xff;
  }
  ABits a_bits() const {
    uint64_t beatAddr = (addr & ((1ull << 37) - 1)) >> 3;
    ABits b{};
    if (state == s_write_data) {
      b.opcode = 1; b.size = 3; b.addr = beatAddr << 3;
      b.data = ((uint64_t)body[1] << 32) | body[0];
      b.mask = (bodyValid & 1 ? 0x0f : 0) | (bodyValid & 2 ? 0xf0 : 0);
    } else {
      uint64_t nextAddr = (beatAddr + 1) << 3;
      uint64_t addr_size = nextAddr - addr, len_size = (len + 1) << 2;
      uint64_t raw = len_size < addr_size ? len_size : addr_size;
      uint32_t rsize = raw == 1 ? 0 : raw == 2 ? 1 : raw == 4 ? 2 : 3;
      bool pow2 = raw && !(raw & (raw - 1));
      uint64_t byteAddr = pow2 ? (addr & 7) : 0;
      b.opcode = 4; b.size = rsize; b.addr = (beatAddr << 3) | byteAddr; b.data = 0;
      b.mask = mask_gen(b.addr, rsize);
    }
    return b;
  }
  static bool a_has_body(const ABits& b) { return b.opcode != 4 || b.mask != 0xff; }
  // 88-bit beat as 3 flits
  static void a_beat(const ABits& b, bool is_body, bool head, bool tail, uint32_t f[3]) {
    // payload (86 bits) << 2 | head << 1 | tail
    unsigned __int128 p;
    if (!is_body) {
      p = ((unsigned __int128)b.opcode << 83) | ((unsigned __int128)0 << 80) | ((unsigned __int128)b.size << 72) |
          ((unsigned __int128)0 << 64) | b.addr;
    } else {
      p = ((unsigned __int128)b.mask << 65) | ((unsigned __int128)b.data << 1);
    }
    unsigned __int128 beat = (p << 2) | ((unsigned __int128)head << 1) | tail;
    f[0] = (uint32_t)beat; f[1] = (uint32_t)(beat >> 32); f[2] = (uint32_t)(beat >> 64);
  }

  // ---------------- outputs (state only) ----------------
  // arbiter combinational view
  bool out_valid(bool hrst) const {
    if (hrst) return false;
    if (arb_beat == 0) return aq_out.deq_valid();
    return arb_chosen == 4 ? aq_out.deq_valid() : false;
  }
  uint32_t out_bits() const {
    if (arb_beat == 0) return 4;  // PriorityEncoder: only ch4 can be valid; all-zero -> 4
    return arb_chosen == 4 ? (uint32_t)aq_out.deq_data() : 0;
  }
  bool in_ready(bool hrst) const {
    if (hrst) return false;
    if (dmx_beat == 0) return true;
    return dmx_chan == 1 ? aq_in.enq_ready() : false;
  }

  // ---------------- host ----------------
  void switch_to_target() { swapcontext(&host_ctx, &target_ctx); }
  void read_chunk(uint64_t a, uint64_t nbytes, uint8_t* dst) {
    uint64_t len = nbytes / 4;
    in_data.push_back(0); in_data.push_back((uint32_t)a); in_data.push_back((uint32_t)(a >> 32));
    in_data.push_back((uint32_t)(len - 1)); in_data.push_back((uint32_t)((len - 1) >> 32));
    for (uint64_t i = 0; i < len; i++) {
      while (out_data.empty()) { host_blocked = true; switch_to_target(); host_blocked = false; }
      uint32_t w = out_data.front(); out_data.pop_front();
      memcpy(dst + 4 * i, &w, 4);
    }
  }
  void write_chunk(uint64_t a, uint64_t nbytes, const uint8_t* src) {
    uint64_t len = nbytes / 4;
    in_data.push_back(1); in_data.push_back((uint32_t)a); in_data.push_back((uint32_t)(a >> 32));
    in_data.push_back((uint32_t)(len - 1)); in_data.push_back((uint32_t)((len - 1) >> 32));
    for (uint64_t i = 0; i < len; i++) { uint32_t w; memcpy(&w, src + 4 * i, 4); in_data.push_back(w); }
  }
  static constexpr uint64_t ALIGN = 4, MAXCHUNK = 1024;
  void clear_chunk(uint64_t a, uint64_t len) {
    std::vector<uint8_t> z(MAXCHUNK, 0);
    for (uint64_t pos = 0; pos < len; pos += MAXCHUNK) write_chunk(a + pos, std::min(len - pos, MAXCHUNK), z.data());
  }
  void mem_read(uint64_t addr, uint64_t len, uint8_t* bytes) {   // memif_t::read
    if (len && (addr & (ALIGN - 1))) {
      uint64_t this_len = std::min(len, ALIGN - (addr & (ALIGN - 1)));
      uint8_t chunk[ALIGN]; read_chunk(addr & ~(ALIGN - 1), ALIGN, chunk);
      memcpy(bytes, chunk + (addr & (ALIGN - 1)), this_len);
      bytes += this_len; addr += this_len; len -= this_len;
    }
    if (len & (ALIGN - 1)) {
      uint64_t this_len = len & (ALIGN - 1), st = len - this_len;
      uint8_t chunk[ALIGN]; read_chunk(addr + st, ALIGN, chunk);
      memcpy(bytes + st, chunk, this_len);
      len -= this_len;
    }
    for (uint64_t pos = 0; pos < len; pos += MAXCHUNK) read_chunk(addr + pos, std::min(MAXCHUNK, len - pos), bytes + pos);
  }
  void mem_write(uint64_t addr, uint64_t len, const uint8_t* bytes) {   // memif_t::write
    if (len && (addr & (ALIGN - 1))) {
      uint64_t this_len = std::min(len, ALIGN - (addr & (ALIGN - 1)));
      uint8_t chunk[ALIGN]; read_chunk(addr & ~(ALIGN - 1), ALIGN, chunk);
      memcpy(chunk + (addr & (ALIGN - 1)), bytes, this_len);
      write_chunk(addr & ~(ALIGN - 1), ALIGN, chunk);
      bytes += this_len; addr += this_len; len -= this_len;
    }
    if (len & (ALIGN - 1)) {
      uint64_t this_len = len & (ALIGN - 1), st = len - this_len;
      uint8_t chunk[ALIGN]; read_chunk(addr + st, ALIGN, chunk);
      memcpy(chunk, bytes + st, this_len);
      write_chunk(addr + st, ALIGN, chunk);
      len -= this_len;
    }
    bool all_zero = len != 0;
    for (uint64_t i = 0; i < len; i++) all_zero &= bytes[i] == 0;
    if (all_zero) clear_chunk(addr, len);
    else for (uint64_t pos = 0; pos < len; pos += MAXCHUNK) write_chunk(addr + pos, std::min(MAXCHUNK, len - pos), bytes + pos);
  }
  uint64_t read_u64(uint64_t a) { uint64_t v; mem_read(a, 8, (uint8_t*)&v); return v; }
  void write_u64(uint64_t a, uint64_t v) { mem_write(a, 8, (const uint8_t*)&v); }
  bool should_exit() const { return has_exitcode; }

  uint64_t do_syscall(uint64_t n, const uint64_t* a) {
    switch (n) {
      case 64: {  // write
        std::vector<uint8_t> buf(a[2] ? a[2] : 1);
        mem_read(a[1], a[2], buf.data());
        if (a[2] && (a[0] == 1 || a[0] == 2)) { FILE* f = a[0] == 1 ? stdout : stderr; fwrite(buf.data(), 1, a[2], f); fflush(f); }   // console output like fesvr (2026-10-11)
        return a[2];
      }
      case 93: exitcode = a[0] << 1 | 1; has_exitcode = true; return 0;  // exit
      default:
        fprintf(stderr, "harness: unsupported syscall %llu\n", (unsigned long long)n);
        return (uint64_t)-38;
    }
  }
  void handle_command(uint64_t tohost) {
    uint8_t dev = tohost >> 56, c = (tohost >> 48) & 0xff; uint64_t payload = tohost << 16 >> 16;
    auto respond = [&](uint64_t r) { fromhost_queue.push_back((tohost >> 48 << 48) | (r << 16 >> 16)); };
    if (dev == 0 && c == 0) {
      if (payload & 1) { exitcode = payload; has_exitcode = true; return; }
      uint64_t mm[8]; mem_read(payload, 64, (uint8_t*)mm);
      mm[0] = do_syscall(mm[0], mm + 1);
      mem_write(payload, 64, (const uint8_t*)mm);
      respond(1);
    } else if (dev == 1 && c == 1) {
      // bcd putchar: no response
    } else if (dev == 1 && c == 0) {
      // bcd getchar: fesvr queues the read until stdin has a byte (never, in a trace run): no response
    } else {
      fprintf(stderr, "harness: unsupported tohost command %#llx\n", (unsigned long long)tohost);
    }
  }
  void host_main() {
    switch_to_target();                       // testchip_tsi_t::load_program()
    uint32_t one = 1; write_chunk(0x2000000, 4, (const uint8_t*)&one);  // reset(): MSIP
    if (!tohost_addr) for (;;) switch_to_target();   // no tohost (a checkpoint restored without its ELF): nothing to serve
    while (!should_exit()) {
      uint64_t tohost = read_u64(tohost_addr);
      if (tohost != 0) write_u64(tohost_addr, 0);
      if (tohost != 0) handle_command(tohost); else switch_to_target();   // idle()
      if (!fromhost_queue.empty() && !read_u64(fromhost_addr)) {
        write_u64(fromhost_addr, fromhost_queue.front()); fromhost_queue.pop_front();
      }
    }
    done = true;  // stop()
    host_finished = true;
    for (;;) switch_to_target();
  }
  static void host_entry(unsigned lo, unsigned hi) {
    Serial* s = (Serial*)(((uintptr_t)hi << 32) | lo); s->host_main();
  }
  void switch_to_host() {
    if (!host_started) {
      host_started = true;
      const size_t SZ = 1 << 18; host_stack.reset(new char[SZ]);
      getcontext(&host_ctx);
      host_ctx.uc_stack.ss_sp = host_stack.get(); host_ctx.uc_stack.ss_size = SZ; host_ctx.uc_link = nullptr;
      uintptr_t p = (uintptr_t)this;
      makecontext(&host_ctx, (void (*)())host_entry, 2, (unsigned)(p & 0xffffffffu), (unsigned)(p >> 32));
    }
    swapcontext(&target_ctx, &host_ctx);
  }
  uint32_t exit_code() const { return (uint32_t)(exitcode >> 1); }

  // ---------------- one slow posedge ----------------
  // chip-side inputs: in_ready (serial_tl_0_in_ready), ovalid/obits (serial_tl_0_out_*)
  bool quiescent() const {
    return in_data.empty() && out_data.empty() && (host_finished || host_blocked) && state == s_cmd && !tsi_in_valid &&
           tsi_out_ready && abuf.empty() && dbuf.empty() && !aq_full && !a_is_body && ser_beat == 0 && pq_out.d.empty() &&
           arb_beat == 0 && dmx_beat == 0 && pq_in.d.empty() && des_beat == 0 && d_is_const && aq_out.settled() && aq_in.settled();
  }
  void tick(bool hrst, bool chip_in_ready, bool chip_out_valid, uint32_t chip_out_bits) {
    if (!hrst && !chip_out_valid && quiescent()) return;   // nothing can change this edge
    if (hrst) {
      reset_all(); aq_out.reset(); aq_in.reset();
      return;
    }
    // ===== combinational =====
    // TSIToTileLink io
    bool t_in_ready = state == s_cmd || state == s_addr || state == s_len || state == s_write_body;
    bool t_in_valid = tsi_in_valid; uint32_t t_in_bits = tsi_in_bits;
    bool t_out_valid = state == s_read_body; uint32_t t_out_bits = body[idx & 1];
    bool t_a_valid = state == s_write_data || state == s_read_req;
    bool t_d_ready = state == s_write_ack || state == s_read_data;
    ABits t_a = a_bits();
    // TX: arbiter
    bool arb_in4_valid = aq_out.deq_valid();
    uint32_t prio = 4;  // PriorityEncoder(valids): only ch4 (A) is ever valid, and all-zero also encodes 4
    uint32_t chosen = arb_beat == 0 ? prio : arb_chosen;
    bool arb_out_valid = chosen == 4 ? arb_in4_valid : false;
    bool arb_out_fire = arb_out_valid && chip_in_ready;
    bool arb_in4_ready = chip_in_ready && arb_beat >= 1 && arb_chosen == 4;
    // async out
    bool aqo_enq_ready = aq_out.enq_ready();
    bool pqo_deq_valid = pq_out.deq_valid(); uint64_t pqo_deq_bits = pq_out.deq_bits();
    bool pqo_deq_fire = pqo_deq_valid && aqo_enq_ready;
    bool pqo_enq_ready = pq_out.enq_ready();
    // TLAToBeat queue (pipe, flow)
    bool abuf_deq_valid = !abuf.empty();
    ABits abuf_bits = abuf_deq_valid ? abuf.front() : ABits{};
    bool q_deq_valid = aq_full || abuf_deq_valid;
    ABits q_bits = aq_full ? aq_bits : abuf_bits;
    bool hb = a_has_body(q_bits);
    bool head = !a_is_body;
    bool tail = a_is_body || !hb;
    // serializer
    bool ser_in_ready = pqo_enq_ready && ser_beat == 0;
    uint32_t fl[3]; a_beat(q_bits, a_is_body, head, tail, fl);
    bool ser_out_valid = q_deq_valid || ser_beat != 0;
    uint32_t ser_out_bits = ser_beat == 0 ? fl[0] : ser_data[ser_beat];
    bool ser_out_fire = ser_out_valid && pqo_enq_ready;
    bool beat_fire = q_deq_valid && ser_in_ready;
    bool q_deq_ready = ser_in_ready && (a_is_body || !hb);
    bool q_deq_fire = q_deq_valid && q_deq_ready;
    bool q_enq_ready = !aq_full || q_deq_ready;
    bool abuf_deq_fire = abuf_deq_valid && q_enq_ready;
    bool abuf_enq_ready = abuf.size() < 2;
    bool t_a_fire = t_a_valid && abuf_enq_ready;
    // RX: demux
    bool dmx_in_ready = dmx_beat == 0 || (dmx_chan == 1 ? aq_in.enq_ready() : false);
    bool dmx_fire = chip_out_valid && dmx_in_ready;
    bool aqi_enq_valid = chip_out_valid && dmx_beat >= 1 && dmx_chan == 1;
    bool pqi_enq_ready = pq_in.enq_ready();
    bool aqi_deq_valid = aq_in.deq_valid();
    bool aqi_deq_fire = aqi_deq_valid && pqi_enq_ready;
    // deserializer + TLDFromBeat
    bool des_in_valid = pq_in.deq_valid(); uint32_t des_in_flit = (uint32_t)pq_in.deq_bits();
    unsigned __int128 dbeat = ((unsigned __int128)des_in_flit << 64) | ((uint64_t)des_data[1] << 32) | des_data[0];
    bool d_tail = dbeat & 1, d_head = (dbeat >> 1) & 1;
    unsigned __int128 d_payload = dbeat >> 2;
    bool dbuf_enq_ready = dbuf.size() < 2;
    bool des_out_valid = des_in_valid && des_beat == 2;
    bool d_beat_ready = (d_is_const && !d_tail) || dbuf_enq_ready;
    bool des_in_ready = d_beat_ready || des_beat != 2;
    bool des_in_fire = des_in_valid && des_in_ready;
    bool d_beat_fire = des_out_valid && d_beat_ready;
    bool d_prot_valid = (!d_is_const || d_tail) && des_out_valid;
    bool d_prot_fire = d_prot_valid && dbuf_enq_ready;
    uint64_t d_data = (uint64_t)(d_payload >> 1);
    bool dbuf_deq_valid = !dbuf.empty(); uint64_t dbuf_data = dbuf_deq_valid ? dbuf.front() : 0;
    bool t_d_valid = dbuf_deq_valid;
    bool t_d_fire = t_d_valid && t_d_ready;

    // ===== SimTSI DPI (uses pre-edge values) =====
    bool sim_in_ready = t_in_ready;
    bool sim_out_valid = t_out_valid;
    // tick(): out_ready() is always true in tsi_t
    if (sim_out_valid) out_data.push_back(t_out_bits);
    if (!in_data.empty() && sim_in_ready) in_data.pop_front();
    // the host would immediately switch back if it is blocked on an empty out_data or finished
    if (!host_finished && !(host_blocked && out_data.empty())) switch_to_host();
    bool n_in_valid = !in_data.empty(); uint32_t n_in_bits = n_in_valid ? in_data.front() : 0;
    // NOTE: tsi_t::in_bits() on empty deque is UB; RTL keeps whatever; use 0 for now

    // ===== state updates =====
    // TSIToTileLink
    bool t_in_fire_valid = t_in_valid;  // RTL acts on in.valid within ready states
    uint32_t nstate = state;
    if (state == s_cmd && t_in_fire_valid) { cmd = t_in_bits; idx = 0; addr = 0; len = 0; nstate = s_addr; }
    if (state == s_addr && t_in_fire_valid) {
      addr |= (uint64_t)t_in_bits << (32 * (idx & 1));
      if ((idx & 1) == 1) { idx = 0; nstate = s_len; } else idx = (idx + 1) & 1;
    }
    if (state == s_len && t_in_fire_valid) {
      len |= (uint64_t)t_in_bits << (32 * (idx & 1));
      if ((idx & 1) == 1) {
        idx = (addr >> 2) & 1;
        if (cmd == 1) { bodyValid = 0; nstate = s_write_body; }
        else if (cmd == 0) nstate = s_read_req;
      } else idx = (idx + 1) & 1;
    }
    if (state == s_read_req && abuf_enq_ready) nstate = s_read_data;
    if (state == s_read_data && t_d_valid) {
      body[0] = (uint32_t)dbuf_data; body[1] = (uint32_t)(dbuf_data >> 32);
      idx = (addr >> 2) & 1;
      addr = ((((addr & ((1ull << 37) - 1)) >> 3) + 1) << 3);
      nstate = s_read_body;
    }
    if (state == s_read_body && tsi_out_ready) {
      uint32_t oidx = idx; idx = (idx + 1) & 1; uint64_t olen = len; len = len - 1;
      if (olen == 0) nstate = s_cmd; else if (oidx == 1) nstate = s_read_req;
    }
    if (state == s_write_body && t_in_fire_valid) {
      body[idx & 1] = t_in_bits; bodyValid |= 1u << (idx & 1);
      if ((idx & 1) == 1 || len == 0) nstate = s_write_data;
      else { idx = (idx + 1) & 1; len = len - 1; }
    }
    if (state == s_write_data && abuf_enq_ready) nstate = s_write_ack;
    if (state == s_write_ack && t_d_valid) {
      if (len == 0) nstate = s_cmd;
      else { addr = ((((addr & ((1ull << 37) - 1)) >> 3) + 1) << 3); len = len - 1; idx = 0; bodyValid = 0; nstate = s_write_body; }
    }
    state = nstate;
    // TLBuffer A / D
    if (abuf_deq_fire) abuf.pop_front();
    if (t_a_fire) abuf.push_back(t_a);
    if (t_d_fire) dbuf.pop_front();
    if (d_prot_fire) dbuf.push_back(d_data);
    // TLAToBeat queue
    {
      bool was_full = aq_full;
      bool do_deq = q_deq_fire && was_full;
      bool do_enq = abuf_deq_fire && !( !was_full && q_deq_fire);  // flow bypass when empty
      if (do_deq) aq_full = false;
      if (do_enq) { aq_full = true; aq_bits = abuf_bits; }
    }
    if (beat_fire && head) a_is_body = true;
    if (beat_fire && tail) a_is_body = false;
    // serializer
    if (ser_out_fire) {
      if (ser_beat == 0) { ser_data[0] = fl[0]; ser_data[1] = fl[1]; ser_data[2] = fl[2]; }
      ser_beat = ser_beat == 2 ? 0 : ser_beat + 1;
    }
    // phy out queue
    if (pqo_deq_fire) pq_out.d.pop_front();
    if (ser_out_fire) pq_out.d.push_back(ser_out_bits);
    aq_out.tick(false, pqo_deq_valid, pqo_deq_bits, arb_in4_ready);
    // arbiter
    if (arb_out_fire) { if (arb_beat == 0) arb_chosen = prio; arb_beat ^= 1; }
    // demux
    if (dmx_fire) { if (dmx_beat == 0) dmx_chan = chip_out_bits & 7; dmx_beat ^= 1; }
    uint64_t aqi_bits = aq_in.deq_data();
    aq_in.tick(false, aqi_enq_valid, chip_out_bits, pqi_enq_ready);
    // (pq_in pop below)
    bool pqi_pop = des_in_fire;
    if (aqi_deq_fire) pq_in.d.push_back(aqi_bits);
    if (pqi_pop) {
      pq_in.d.pop_front();
      if (des_beat != 2) des_data[des_beat] = des_in_flit;
      des_beat = des_beat == 2 ? 0 : des_beat + 1;
    }
    if (d_beat_fire && d_head) { d_is_const = false; d_const_reg = (uint64_t)d_payload; }
    if (d_beat_fire && d_tail) d_is_const = true;
    // SimTSI regs
    tsi_out_ready = 1; tsi_in_valid = n_in_valid; tsi_in_bits = n_in_bits;
    tsi_exit = done ? (exit_code() << 1 | 1) : 0;
    (void)d_head; (void)aqi_deq_fire;
  }
};

}  // namespace hser
