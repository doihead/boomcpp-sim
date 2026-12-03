#pragma once
#include <cstring>
#include "kernel/module.hh"
#include "RegisterFileSynthesizable_ports.hh"

// ---- configuration: the only place parameters live ----
namespace fregfile_params {
constexpr unsigned numFpPhysRegisters = 64;
constexpr unsigned fpIssueWidth = 1;     // issue.fp.width
constexpr unsigned memIssueWidth = 1;    // issue.mem.width (memWidth)
constexpr unsigned fLen = 64;
// derived as in fp-pipeline.scala
constexpr unsigned numReadPorts  = fpIssueWidth * 3;             // 3 operands per FP unit
constexpr unsigned numWritePorts = fpIssueWidth + memIssueWidth; // numFrfWritePorts + memWidth
constexpr unsigned dataBits = fLen + 1;                          // recoded
constexpr uint64_t addrMask = numFpPhysRegisters - 1;            // RF index = log2Ceil(numFpPhysRegs) bits
constexpr uint64_t topMask = (1ull << (dataBits - 64)) - 1;
}

// Lane views: lane k exists iff the generated port struct has the field (checked at compile time).
#define FREG_MAX_LANES 8
#define FREG_LANES(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7)

struct RegisterFileSynthesizableModel : boomcpp::Module<RegisterFileSynthesizablePorts> {
  using Word = std::array<uint64_t,2>;
  static constexpr unsigned NR = fregfile_params::numReadPorts, NW = fregfile_params::numWritePorts;
  Word mem[fregfile_params::numFpPhysRegisters];
  uint8_t ra[NR] = {};
  const uint64_t* rd_addr[NR]; Word* rd_data[NR];
  const uint64_t* wr_valid[NW]; const uint64_t* wr_addr[NW]; const Word* wr_data[NW];

  RegisterFileSynthesizableModel() {
    unsigned nr = 0, nw = 0;
    auto bind = [&](auto& i, auto& o) {
#define FREG_RD(k) if constexpr (requires { i.io_read_ports_##k##_addr; }) { \
        rd_addr[nr] = &i.io_read_ports_##k##_addr; rd_data[nr] = &o.io_read_ports_##k##_data; nr++; }
#define FREG_WR(k) if constexpr (requires { i.io_write_ports_##k##_valid; }) { \
        wr_valid[nw] = &i.io_write_ports_##k##_valid; wr_addr[nw] = &i.io_write_ports_##k##_bits_addr; \
        wr_data[nw] = &i.io_write_ports_##k##_bits_data; nw++; }
      FREG_LANES(FREG_RD) FREG_LANES(FREG_WR)
#undef FREG_RD
#undef FREG_WR
    };
    bind(ports.in, ports.out);
    if (nr != NR || nw != NW) throw std::logic_error("fregfile lane count mismatch with params");
  }

  void init() override { std::memset(mem, 0, sizeof(mem)); std::memset(ra, 0, sizeof(ra)); }
  void evaluate() override {
    for (unsigned k = 0; k < NR; k++) *rd_data[k] = mem[ra[k] & fregfile_params::addrMask];
  }
  void latch() override {
    // Lower-numbered write port wins on collision: apply highest index first.
    for (int k = NW - 1; k >= 0; k--)
      if (*wr_valid[k])
        mem[*wr_addr[k] & fregfile_params::addrMask] = {(*wr_data[k])[0], (*wr_data[k])[1] & fregfile_params::topMask};
    for (unsigned k = 0; k < NR; k++) ra[k] = *rd_addr[k];
  }
};
