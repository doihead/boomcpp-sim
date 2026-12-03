#pragma once
#include <cstring>
#include "kernel/module.hh"
#include "ICache_ports.hh"

// ---- configuration (ICacheParams / BoomTile) --------------------------------
namespace icache_params {
constexpr unsigned nSets = 64;            // icache.nSets
constexpr unsigned nWays = 4;             // icache.nWays
constexpr unsigned rowBits = 64;          // icache.rowBits (== systemBusWidthBits)
constexpr unsigned fetchBytes = 8;        // icache.fetchBytes
constexpr unsigned nBanks = (fetchBytes > 8) ? 2 : 1;  // icache.scala: nBanks
constexpr unsigned blockBytes = 64;       // cacheBlockBytes
constexpr unsigned paddrBits = 37;
constexpr unsigned log2(unsigned x) { return x <= 1 ? 0 : 1 + log2(x >> 1); }
constexpr unsigned blockOffBits = log2(blockBytes);       // 6
constexpr unsigned idxBits = log2(nSets);                 // 6
constexpr unsigned untagBits = blockOffBits + idxBits;    // 12
constexpr unsigned tagBits = paddrBits - untagBits;       // 25
constexpr unsigned rowBytes = rowBits / 8;                // bytes per refill beat
constexpr unsigned refillCycles = blockBytes / rowBytes;  // beats per line
constexpr unsigned bankBits = rowBits / nBanks;           // bits per bank row
constexpr unsigned bankWords = bankBits / 64;             // uint64 words per bank row
constexpr unsigned rowWords = rowBits / 64;
constexpr unsigned bankRowsPerSet = refillCycles;         // rows per set per bank
constexpr unsigned bankRowOff = log2(blockBytes / bankRowsPerSet);  // addr bits below bank row
constexpr unsigned bankDepth = nSets * bankRowsPerSet;
constexpr unsigned beatBits = log2(rowBytes);             // r_beats1 = ~(0xFFF<<size)[11:beatBits]
constexpr unsigned cntBits = 12 - beatBits;
static_assert(rowWords == nBanks * bankWords);
// wide ports are std::array-like for >64 bits and plain uint64_t otherwise
template <class T> inline auto& word(T& p, unsigned k) {
  if constexpr (requires { p[k]; }) return p[k]; else { (void)k; return p; }
}
}

struct ICacheModel : boomcpp::Module<ICachePorts> {
  static constexpr unsigned W = icache_params::nWays, NS = icache_params::nSets,
                            NB = icache_params::nBanks, BW = icache_params::bankWords,
                            RW = icache_params::rowWords, DEPTH = icache_params::bankDepth;
  static constexpr uint32_t CNT_MASK = (1u << icache_params::cntBits) - 1;
  static constexpr uint32_t ROW_MASK = DEPTH - 1;
  static constexpr uint32_t TAG_MASK = (1u << icache_params::tagBits) - 1;

  // registers
  bool s1_valid, s2_valid, s2_hit, invalidated, refill_valid, s2_miss_REG;
  bool s1_bankid;
  uint64_t refill_paddr;
  uint32_t r_counter;
  uint64_t vb_array[W];   // bit = set, per way
  uint64_t s2_data[RW];   // OR of s2_dout over hit ways, already bank-rotated by s2_bankid
  uint16_t lfsr;          // MaxPeriodFibonacciLFSR(16), taps 16,14,13,11
  // SRAMs (sync read: registered address, combinational read of array)
  uint32_t tag_mem[NS][W];
  uint32_t tag_raddr;
  uint64_t data_mem[NB][W][DEPTH][BW];
  uint32_t data_raddr[NB][W];

  // evaluate temporaries
  bool s2_miss, a_valid, refill_fire;

  void init() override {
    s1_valid = s2_valid = s2_hit = invalidated = refill_valid = s2_miss_REG = false;
    s1_bankid = false;
    refill_paddr = 0; r_counter = 0;
    std::memset(vb_array, 0, sizeof vb_array);
    std::memset(s2_data, 0, sizeof s2_data);
    lfsr = 0;
    std::memset(tag_mem, 0, sizeof tag_mem);
    std::memset(data_mem, 0, sizeof data_mem);
    tag_raddr = 0;
    std::memset(data_raddr, 0, sizeof data_raddr);
  }

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    s2_miss = s2_valid && !s2_hit && !s2_miss_REG;
    a_valid = s2_miss && !refill_valid && !i.io_s2_kill;
    refill_fire = i.auto_master_out_a_ready && a_valid;
    bool resp_valid = s2_valid && s2_hit;
    o.auto_master_out_a_valid = a_valid;
    o.auto_master_out_a_bits_address = refill_paddr & ~uint64_t(icache_params::blockBytes - 1);
    o.io_resp_valid = resp_valid;
    for (unsigned k = 0; k < RW; k++) icache_params::word(o.io_resp_bits_data, k) = s2_data[k];
    o.io_perf_acquire = refill_fire;
    o.io_perf_lookups = resp_valid || s2_miss;
  }

  void latch() override {
    using namespace icache_params;
    auto& i = ports.in;
    bool reset = i.reset;
    unsigned repl_way = lfsr & (W - 1);
    bool one_beat = i.auto_master_out_d_valid && (i.auto_master_out_d_bits_opcode & 1);
    bool s0_valid = !one_beat && i.io_req_valid;
    uint32_t beats1 = (i.auto_master_out_d_bits_opcode & 1)
        ? (~(((uint32_t(0xFFF) << i.auto_master_out_d_bits_size) & 0x7FFFFFF) >> beatBits)) & CNT_MASK : 0;
    uint32_t cnt1 = (r_counter - 1) & CNT_MASK;
    uint32_t refill_cnt = beats1 & ~cnt1;
    bool refill_done = one_beat && (r_counter == 1 || beats1 == 0);

    // s1 tag hit (uses current tag rdata)
    unsigned s1_set = (i.io_s1_paddr >> blockOffBits) & (NS - 1);
    uint32_t s1_tag = (i.io_s1_paddr >> untagBits) & TAG_MASK;
    unsigned hitmask = 0;
    const uint32_t* tags = tag_mem[tag_raddr];
    for (unsigned w = 0; w < W; w++)
      hitmask |= unsigned(((vb_array[w] >> s1_set) & 1) & (tags[w] == s1_tag)) << w;
    bool any_hit = hitmask != 0;

    // data SRAM reads of hit ways (rdata = mem[raddr], before this cycle's write), OR-ed and
    // rotated by the next s2_bankid (= s1_bankid) so the addressed bank comes first
    {
      uint64_t d[RW] = {};
      for (unsigned m = hitmask; m; m &= m - 1) {
        unsigned w = __builtin_ctz(m);
        for (unsigned b = 0; b < NB; b++)
          for (unsigned k = 0; k < BW; k++) d[b * BW + k] |= data_mem[b][w][data_raddr[b][w]][k];
      }
      for (unsigned k = 0; k < RW; k++)
        s2_data[k] = (NB > 1 && s1_bankid) ? d[(k + BW) % RW] : d[k];
    }

    unsigned refill_set = (refill_paddr >> blockOffBits) & (NS - 1);
    // tag SRAM
    if (refill_done) {
      tag_mem[refill_set][repl_way] = (refill_paddr >> untagBits) & TAG_MASK;
    } else if (s0_valid) {
      tag_raddr = (i.io_req_bits_addr >> blockOffBits) & (NS - 1);
    }
    // data SRAMs: bank 0 reads the next row when addr selects bank 1
    uint32_t row = (i.io_req_bits_addr >> bankRowOff) & ROW_MASK;
    uint32_t bank_sel = NB > 1 ? (i.io_req_bits_addr >> (bankRowOff - 1)) & 1 : 0;
    uint32_t waddr = ((refill_set * bankRowsPerSet) | refill_cnt) & ROW_MASK;
    for (unsigned w = 0; w < W; w++) {
      bool wen = one_beat && !invalidated && repl_way == w;
      for (unsigned b = 0; b < NB; b++) {
        if (wen) {
          for (unsigned k = 0; k < BW; k++) data_mem[b][w][waddr][k] = word(i.auto_master_out_d_bits_data, b * BW + k);
        } else if (s0_valid) {
          data_raddr[b][w] = (b == 0) ? ((row + bank_sel) & ROW_MASK) : row;
        }
      }
    }

    bool new_invalidated = refill_valid && (i.io_invalidate || invalidated);
    if (s1_valid && !(refill_valid || s2_miss)) refill_paddr = i.io_s1_paddr;
    s2_miss_REG = refill_valid;
    s2_hit = any_hit;
    s2_valid = s1_valid && !i.io_s1_kill;
    s1_valid = s0_valid;
    s1_bankid = bank_sel;

    if (reset) {
      refill_valid = false; r_counter = 0;
      std::memset(vb_array, 0, sizeof vb_array);
      lfsr = 1;
    } else {
      refill_valid = !refill_done && (refill_fire || refill_valid);
      if (i.auto_master_out_d_valid) r_counter = r_counter == 0 ? beats1 : cnt1;
      if (i.io_invalidate) {
        std::memset(vb_array, 0, sizeof vb_array);
      } else if (one_beat) {
        uint64_t bit = uint64_t(1) << refill_set;
        if (refill_done && !invalidated) vb_array[repl_way] |= bit;
        else vb_array[repl_way] &= ~bit;
      }
      if (refill_fire) {
        uint16_t fb = ((lfsr >> 15) ^ (lfsr >> 13) ^ (lfsr >> 12) ^ (lfsr >> 10)) & 1;
        lfsr = uint16_t((lfsr << 1) | fb);
      }
    }
    invalidated = new_invalidated;
  }
};
