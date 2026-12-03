#pragma once
#include "kernel/module.hh"
#include "RegisterFileSynthesizable_1_ports.hh"
#include <cstring>
#include <cstddef>
#include <type_traits>

// ---- configuration (one place) ----
namespace iregfile_params {
constexpr int numIntPhysRegisters = 80;
constexpr int issueIntWidth = 2;   // issue.int.width
constexpr int issueMemWidth = 1;   // issue.mem.width
// core.scala: each int-reading exe unit (int + mem issue lanes) has 2 read ports;
// write ports = int ALU writebacks + mem (load) writebacks.
constexpr int numReadPorts = 2 * (issueIntWidth + issueMemWidth);
constexpr int numWritePorts = issueIntWidth + issueMemWidth;
constexpr int log2Ceil(int x) { int r = 0; while ((1 << r) < x) ++r; return r; }
constexpr int pregSz = log2Ceil(numIntPhysRegisters);
constexpr uint8_t pregMask = (1u << pregSz) - 1;
}  // namespace iregfile_params

// regfile.scala: read addresses are registered (read_addrs), the memory is read
// combinationally from them, and same-cycle writes bypass onto the outputs (OR of
// matching writers). Memory write priority: write_ports_0 wins (it is the last
// memory port W[n-1]).
struct RegisterFileSynthesizable_1Model : boomcpp::Module<RegisterFileSynthesizable_1Ports> {
  static constexpr int NR = iregfile_params::numReadPorts;
  static constexpr int NW = iregfile_params::numWritePorts;
  uint64_t mem[1 << iregfile_params::pregSz];
  uint8_t read_addrs[NR];

  // Lane tables into the flat port struct.
  const uint64_t* rd_addr_in[NR];
  uint64_t* rd_data_out[NR];
  const uint64_t* wr_valid[NW];
  const uint64_t* wr_addr[NW];
  const uint64_t* wr_data[NW];

  void init() override {
    std::memset(mem, 0, sizeof(mem));
    std::memset(read_addrs, 0, sizeof(read_addrs));
    auto& i = ports.in;
    auto& o = ports.out;
    // Lanes are laid out contiguously in the generated port struct: read addrs, then
    // write (valid, addr, data) triples; read data outputs contiguous.
    using InT = std::remove_reference_t<decltype(ports.in)>;
    static_assert(offsetof(InT, io_write_ports_0_valid) ==
                  offsetof(InT, io_read_ports_0_addr) + NR * sizeof(uint64_t),
                  "unexpected read-port layout");
    for (int n = 0; n < NR; ++n) {
      rd_addr_in[n] = &i.io_read_ports_0_addr + n;
      rd_data_out[n] = &o.io_read_ports_0_data + n;
    }
    for (int n = 0; n < NW; ++n) {
      wr_valid[n] = &i.io_write_ports_0_valid + 3 * n;
      wr_addr[n] = &i.io_write_ports_0_bits_addr + 3 * n;
      wr_data[n] = &i.io_write_ports_0_bits_data + 3 * n;
    }
  }

  void evaluate() override {
    static_assert(iregfile_params::pregMask < 128, "write-address bitmap is 128 bits");
    uint8_t wa[NW];
    bool wv[NW];
    uint64_t wm[2] = {0, 0};   // bitmap of the addresses the valid write ports target this cycle
    for (int w = 0; w < NW; ++w) { wv[w] = *wr_valid[w] & 1; wa[w] = *wr_addr[w] & iregfile_params::pregMask; if (wv[w]) wm[wa[w] >> 6] |= 1ull << (wa[w] & 63); }
    for (int r = 0; r < NR; ++r) {
      uint8_t a = read_addrs[r];
      uint64_t v = mem[a];
      if ((wm[a >> 6] >> (a & 63)) & 1) {   // some valid write port targets a (the bit test replaces the 6-way compare scan): bypass = OR of every matching writer's data, as before
        uint64_t b = 0;
        for (int w = 0; w < NW; ++w)
          if (wv[w] && wa[w] == a) b |= *wr_data[w];
        v = b;
      }
      *rd_data_out[r] = v;
    }
  }

  void latch() override {
    for (int w = NW - 1; w >= 0; --w)
      if (*wr_valid[w] & 1) mem[*wr_addr[w] & iregfile_params::pregMask] = *wr_data[w];
    for (int r = 0; r < NR; ++r) read_addrs[r] = *rd_addr_in[r] & iregfile_params::pregMask;
  }
};
