#pragma once
#include <cstring>
#include "kernel/module.hh"
#include "RegisterFileSynthesizable_ports.hh"

// ---- configuration (mega) ----
namespace fregfile_params {
constexpr unsigned numFpPhysRegisters = 128;
constexpr unsigned numReadPorts  = 6;   // FP issue width * 3 operands
constexpr unsigned numWritePorts = 4;
constexpr unsigned fLen = 64;           // data width = fLen + 1 (recoded)
constexpr unsigned dataBits = fLen + 1;
constexpr uint64_t addrMask = numFpPhysRegisters - 1;
constexpr uint64_t topMask = (1ull << (dataBits - 64)) - 1;
}

struct RegisterFileSynthesizableModel : boomcpp::Module<RegisterFileSynthesizablePorts> {
  using Word = std::array<uint64_t,2>;
  static constexpr unsigned NR = fregfile_params::numReadPorts, NW = fregfile_params::numWritePorts;
  Word mem[fregfile_params::numFpPhysRegisters];
  uint8_t ra[NR] = {};
  // per-lane port views
  const uint64_t* rd_addr[NR]; Word* rd_data[NR];
  const uint64_t* wr_valid[NW]; const uint64_t* wr_addr[NW]; const Word* wr_data[NW];

  RegisterFileSynthesizableModel() {
    auto& i = ports.in; auto& o = ports.out;
    const uint64_t* ra_[] = {&i.io_read_ports_0_addr, &i.io_read_ports_1_addr, &i.io_read_ports_2_addr,
                             &i.io_read_ports_3_addr, &i.io_read_ports_4_addr, &i.io_read_ports_5_addr};
    Word* rd_[] = {&o.io_read_ports_0_data, &o.io_read_ports_1_data, &o.io_read_ports_2_data,
                   &o.io_read_ports_3_data, &o.io_read_ports_4_data, &o.io_read_ports_5_data};
    const uint64_t* wv_[] = {&i.io_write_ports_0_valid, &i.io_write_ports_1_valid,
                             &i.io_write_ports_2_valid, &i.io_write_ports_3_valid};
    const uint64_t* wa_[] = {&i.io_write_ports_0_bits_addr, &i.io_write_ports_1_bits_addr,
                             &i.io_write_ports_2_bits_addr, &i.io_write_ports_3_bits_addr};
    const Word* wd_[] = {&i.io_write_ports_0_bits_data, &i.io_write_ports_1_bits_data,
                         &i.io_write_ports_2_bits_data, &i.io_write_ports_3_bits_data};
    static_assert(sizeof(ra_)/sizeof(ra_[0]) == NR && sizeof(wv_)/sizeof(wv_[0]) == NW, "lane count");
    for (unsigned k = 0; k < NR; k++) { rd_addr[k] = ra_[k]; rd_data[k] = rd_[k]; }
    for (unsigned k = 0; k < NW; k++) { wr_valid[k] = wv_[k]; wr_addr[k] = wa_[k]; wr_data[k] = wd_[k]; }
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
