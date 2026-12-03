#pragma once
// Small TileLink building blocks for the DigitalTop glue model (Chisel Queue, TLArbiter).
#include <cstdint>
#include <cstring>
#include <array>
#include <type_traits>
#include "params.hh"

namespace dtop {

// data is carried at the widest (system bus) width; narrower buses use the low word
using DW = std::array<uint64_t, dtop_cfg::SBUS_WORDS>;
struct TLA { uint8_t opcode = 0, param = 0, size = 0; uint32_t source = 0; uint64_t address = 0; uint16_t mask = 0; DW data{}; uint8_t corrupt = 0; };
struct TLB { uint8_t opcode = 0, param = 0, size = 0; uint32_t source = 0; uint64_t address = 0; uint16_t mask = 0; uint8_t corrupt = 0; };
struct TLC { uint8_t opcode = 0, param = 0, size = 0; uint32_t source = 0; uint64_t address = 0; DW data{}; uint8_t corrupt = 0; };
struct TLD { uint8_t opcode = 0, param = 0, size = 0; uint32_t source = 0; uint8_t sink = 0, denied = 0; DW data{}; uint8_t corrupt = 0; };
struct TLE { uint8_t sink = 0; };

// beats-1 of a message on a bus with 2^lgBeat-byte beats
inline uint32_t beats1(bool hasData, uint8_t size, int lgBeat) { return (hasData && size > lgBeat) ? ((1u << (size - lgBeat)) - 1) : 0; }
inline DW dw(uint64_t lo) { DW d{}; d[0] = lo; return d; }
// sbus-width port fields: uint64_t at 64 bits, a word array above
template <class P> inline void putDW(P& p, const DW& d) { if constexpr (std::is_same_v<P, uint64_t>) p = d[0]; else for (size_t i = 0; i < d.size(); i++) p[i] = d[i]; }
template <class P> inline DW getDW(const P& p) { if constexpr (std::is_same_v<P, uint64_t>) return dw(p); else { DW d{}; for (size_t i = 0; i < d.size(); i++) d[i] = p[i]; return d; } }
inline bool aHasData(uint8_t op) { return op < 4; }
inline bool cdHasData(uint8_t op) { return op & 1; }

// chisel3.util.Queue
template <class T, int N, bool PIPE = false, bool FLOW = false>
struct Queue {
  T ram[N];
  uint8_t enq_ptr = 0, deq_ptr = 0; bool maybe_full = false;
  void init() { for (auto& r : ram) r = T(); enq_ptr = deq_ptr = 0; maybe_full = false; }
  bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
  bool full() const { return enq_ptr == deq_ptr && maybe_full; }
  bool enq_ready(bool deq_ready = false) const { return !full() || (PIPE && deq_ready); }
  bool deq_valid(bool enq_valid = false) const { return !empty() || (FLOW && enq_valid); }
  const T& deq_bits(const T& enq_bits) const { return (FLOW && empty()) ? enq_bits : ram[deq_ptr]; }
  const T& head() const { return ram[deq_ptr]; }
  // enq_fire / deq_fire are the port-level fires (valid && ready)
  // returns true when it may have written any state (an enqueue, a dequeue or a reset): the DigitalTop glue's idle memo
  bool step(bool enq_fire, const T& bits, bool deq_fire, bool deq_ready, bool reset) {
    bool do_enq = enq_fire, do_deq = deq_fire;
    if (FLOW && empty()) { do_deq = false; if (deq_ready) do_enq = false; }
    if (do_enq) { ram[enq_ptr] = bits; }
    if (reset) { enq_ptr = deq_ptr = 0; maybe_full = false; return true; }
    if (do_enq) enq_ptr = (enq_ptr + 1) % N;
    if (do_deq) deq_ptr = (deq_ptr + 1) % N;
    if (do_enq != do_deq) maybe_full = do_enq;
    return do_enq || do_deq;
  }
};

inline uint32_t rightOR(uint32_t x, int width, int cap) {
  int stop = width < cap ? width : cap;
  for (int s = 1; s < stop; s += s) x |= x >> s;
  return x & ((1u << width) - 1);
}
inline uint32_t leftOR(uint32_t x, int width) {
  for (int s = 1; s < width; s += s) x |= x << s;
  return x & ((1u << width) - 1);
}

// tilelink.TLArbiter (policy: roundRobin or lowestIndexFirst), n >= 2
struct Arb {
  int n = 2; bool rr = true;
  uint32_t mask = 0, beatsLeft = 0, state = 0;
  // evaluation results
  uint32_t readys = 0, winner = 0, muxState = 0, allowed = 0; bool latch = false, valid = false;
  void init(int n_, bool rr_) { n = n_; rr = rr_; mask = (1u << n) - 1; beatsLeft = 0; state = 0; }
  uint32_t policy(uint32_t valids) const {
    uint32_t W = (1u << n) - 1;
    if (!rr) return ~(leftOR(valids, n) << 1) & W;
    uint32_t filter = ((valids & ~mask & W) << n) | valids;
    uint32_t unready = (rightOR(filter, 2 * n, n) >> 1) | (mask << n);
    return ~((unready >> n) & (unready & W)) & W;
  }
  void eval(uint32_t valids, bool sink_ready) {
    bool idle = beatsLeft == 0;
    latch = idle && sink_ready;
    readys = policy(valids);
    winner = readys & valids;
    muxState = idle ? winner : state;
    allowed = idle ? readys : state;
    valid = idle ? valids != 0 : (state & valids) != 0;
  }
  bool in_ready(int i, bool sink_ready) const { return sink_ready && ((allowed >> i) & 1); }
  int sel() const { for (int i = 0; i < n; i++) if ((muxState >> i) & 1) return i; return -1; }
  // initBeats = beats1 of the winner (0 if none)
  // returns true when it changed any of its state (mask / beatsLeft / state): the DigitalTop glue's idle memo
  bool step(uint32_t valids, bool sink_fire, uint32_t initBeats, bool reset) {
    if (reset) { mask = (1u << n) - 1; beatsLeft = 0; state = 0; return true; }
    uint32_t nb = latch ? initBeats : beatsLeft - (sink_fire ? 1 : 0);
    bool ch = nb != beatsLeft || muxState != state;
    beatsLeft = nb;
    state = muxState;
    if (rr && latch && valids) { uint32_t nm = leftOR(readys & valids, n); ch |= nm != mask; mask = nm; }
    return ch;
  }
};

} // namespace dtop
