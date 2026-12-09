#pragma once
#include "kernel/module.hh"
#include "TLUART_ports.hh"

struct TLUARTModel : boomcpp::Module<TLUARTPorts> {
  static constexpr bool TX_PLUSARG = true;
  struct Q8 {
    uint8_t ram[8];
    uint8_t enq_ptr, deq_ptr;
    bool maybe_full;
    bool full() const { return enq_ptr == deq_ptr && maybe_full; }
    bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
    uint32_t count() const { return ((enq_ptr == deq_ptr && maybe_full) ? 8u : 0u) | ((enq_ptr - deq_ptr) & 7u); }
    void step(bool reset, bool enq_v, uint8_t bits, bool deq_r) {
      bool do_enq = enq_v && !full();
      bool do_deq = deq_r && !empty();
      if (do_enq) ram[enq_ptr] = bits;
      if (reset) { enq_ptr = deq_ptr = 0; maybe_full = false; return; }
      if (do_enq) enq_ptr = (enq_ptr + 1) & 7;
      if (do_deq) deq_ptr = (deq_ptr + 1) & 7;
      if (do_enq != do_deq) maybe_full = do_enq;
    }
  };

  // top regs
  uint16_t div; bool txen, rxen, nstop, ie_rxwm, ie_txwm; uint8_t txwm, rxwm;
  bool int_reg;
  Q8 txq, rxq;
  // UARTTx
  uint16_t tx_prescaler; uint8_t tx_counter; uint16_t tx_shifter; bool tx_out;
  // UARTRx
  uint8_t rx_debounce; uint16_t rx_prescaler; uint8_t rx_data_count, rx_sample_count;
  uint8_t rx_sample, rx_shifter; bool rx_valid, rx_state;

  void init() override {
    div = 0; txen = rxen = nstop = ie_rxwm = ie_txwm = false; txwm = rxwm = 0; int_reg = false;
    txq = Q8{}; rxq = Q8{};
    tx_prescaler = 0; tx_counter = 0; tx_shifter = 0; tx_out = false;
    rx_debounce = 0; rx_prescaler = 0; rx_data_count = 0; rx_sample_count = 0;
    rx_sample = 0; rx_shifter = 0; rx_valid = false; rx_state = false;
  }

  bool ip_txwm() const { return txq.count() < txwm; }
  bool ip_rxwm() const { return rxq.count() > rxwm; }

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    bool read = i.auto_control_xing_in_a_bits_opcode == 4;
    o.auto_int_xing_out_sync_0 = int_reg;
    o.auto_control_xing_in_a_ready = i.auto_control_xing_in_d_ready;
    o.auto_control_xing_in_d_valid = i.auto_control_xing_in_a_valid;
    o.auto_control_xing_in_d_bits_opcode = read;
    o.auto_control_xing_in_d_bits_size = i.auto_control_xing_in_a_bits_size;
    o.auto_control_xing_in_d_bits_source = i.auto_control_xing_in_a_bits_source;
    uint64_t d = 0;
    if (((i.auto_control_xing_in_a_bits_address >> 5) & 0x7f) == 0) {
      switch ((i.auto_control_xing_in_a_bits_address >> 3) & 3) {
        case 0: d = ((uint64_t)rxq.empty() << 63) | ((uint64_t)rxq.ram[rxq.deq_ptr] << 32) | ((uint64_t)txq.full() << 31); break;
        case 1: d = ((uint64_t)(rxwm & 15) << 48) | ((uint64_t)rxen << 32) | ((uint64_t)(txwm & 15) << 16) | ((uint64_t)nstop << 1) | txen; break;
        case 2: d = ((uint64_t)ip_rxwm() << 33) | ((uint64_t)ip_txwm() << 32) | ((uint64_t)ie_rxwm << 1) | ie_txwm; break;
        case 3: d = div; break;
      }
    }
    o.auto_control_xing_in_d_bits_data = d;
    o.auto_io_out_txd = tx_out;
  }

  void latch() override {
    auto& i = ports.in;
    bool reset = i.reset;
    uint64_t addr = i.auto_control_xing_in_a_bits_address, mask = i.auto_control_xing_in_a_bits_mask, data = i.auto_control_xing_in_a_bits_data;
    bool read = i.auto_control_xing_in_a_bits_opcode == 4;
    bool t7 = ((addr >> 5) & 0x7f) == 0;
    unsigned sel = (addr >> 3) & 3;
    bool fire = i.auto_control_xing_in_a_valid && i.auto_control_xing_in_d_ready;
    bool wfire = fire && !read && t7;
    bool wo2 = wfire && sel == 0, wo9 = wfire && sel == 1, wo12 = wfire && sel == 2, wo3 = wfire && sel == 3;
    bool quash = wo2 && ((mask >> 3) & 1) && ((data >> 31) & 1);
    bool txq_enq = wo2 && (mask & 1) && !quash;
    bool rxq_deq = fire && read && sel == 0 && t7 && ((mask >> 4) & 1);

    // interrupt
    bool intr = (ip_txwm() && ie_txwm) || (ip_rxwm() && ie_rxwm);

    // UARTTx
    bool tx_busy = tx_counter != 0;
    bool tx_ready = txen && !tx_busy;
    bool tx_valid = !txq.empty();
    uint8_t tx_bits = txq.ram[txq.deq_ptr];
    bool tx_pulse = tx_prescaler == 0;
    // UARTRx (computed from current state)
    bool rxin = i.auto_io_out_rxd & 1;
    bool rx_out_valid = rx_valid; uint8_t rx_out_bits = rx_shifter;

    // UARTTx next state
    {
      bool in_fire = tx_ready && tx_valid;
      if (in_fire && !reset) putchar(tx_bits);   // UARTTx.sv: $fwrite on io.in.fire & ~reset
      uint16_t np = tx_prescaler; uint8_t nc = tx_counter; uint16_t ns = tx_shifter; bool no = tx_out;
      if (in_fire && TX_PLUSARG) { ns = ((uint16_t)tx_bits << 1) & 0x1ff; nc = nstop ? 11 : 10; }
      if (tx_busy) np = tx_pulse ? (uint16_t)div : (uint16_t)(tx_prescaler - 1);   // UARTTx.sv: prescaler <= pulse ? io_div : prescaler - 1 (bit period div+1; fixed 2026-10-15)
      if (tx_pulse && tx_busy) { nc = (tx_counter - 1) & 15; ns = (0x100 | (tx_shifter >> 1)) & 0x1ff; no = tx_shifter & 1; }
      if (reset) { np = 0; nc = 0; no = true; }
      tx_prescaler = np; tx_counter = nc; tx_shifter = ns; tx_out = no;
    }
    // UARTRx next state
    {
      bool debounce_max = rx_debounce == 3, debounce_min = rx_debounce == 0;   // UARTRx.sv: start on &debounce (== 3; fixed 2026-10-15)
      bool pulse = rx_prescaler == 0;
      bool data_last = rx_data_count == 0;
      bool sample_mid = rx_sample_count == 7;
      uint32_t countdown = ((((uint32_t)rx_data_count << 4) | rx_sample_count) - 1) & 0xff;
      uint32_t remainder = div & 15;
      bool extend = rx_sample_count < remainder;
      bool start = !rx_state && !rxin && debounce_max;
      bool restore = start || pulse;
      uint32_t pin = restore ? (uint32_t)(div >> 4) : rx_prescaler;
      uint16_t pnext = (pin - ((restore && extend) ? 0 : 1)) & 0x1fff;
      uint8_t s = rx_sample;
      bool voter = ((s & 1) && (s & 2)) || ((s & 1) && (s & 4)) || ((s & 2) && (s & 4));
      uint8_t ndb = rx_debounce, ndc = rx_data_count, nsc = rx_sample_count, nsamp = rx_sample, nsh = rx_shifter;
      uint16_t npre = rx_prescaler; bool nv = false, nst = rx_state;
      if (!rx_state) {
        if (rxin && !debounce_min) ndb = (rx_debounce - 1) & 3;
        if (!rxin) {
          ndb = (rx_debounce + 1) & 3;
          if (debounce_max) { nst = true; npre = pnext; ndc = 9; nsc = 15; }
        }
      } else {
        npre = pnext;
        if (pulse) {
          nsamp = ((rx_sample << 1) | rxin) & 7;
          ndc = (countdown >> 4) & 15;
          nsc = countdown & 15;
          if (sample_mid) {
            if (data_last) { nst = false; nv = true; }
            else nsh = ((voter ? 0x80 : 0) | (rx_shifter >> 1)) & 0xff;
          }
        }
      }
      if (!rxen) ndb = 0;
      if (reset) { ndb = 0; npre = 0; ndc = 0; nsc = 0; nv = false; nst = false; }
      rx_debounce = ndb; rx_prescaler = npre; rx_data_count = ndc; rx_sample_count = nsc;
      rx_sample = nsamp; rx_shifter = nsh; rx_valid = nv; rx_state = nst;
    }
    txq.step(reset, txq_enq, data & 0xff, tx_ready);
    rxq.step(reset, rx_out_valid, rx_out_bits, rxq_deq);
    int_reg = reset ? false : intr;
    if (reset) {
      div = 0xA0; txen = rxen = nstop = ie_rxwm = ie_txwm = false; txwm = rxwm = 0;
    } else {
      if (wo3 && (mask & 3) == 3) div = data & 0xffff;
      if (wo9 && (mask & 1)) { txen = data & 1; nstop = (data >> 1) & 1; }
      if (wo9 && (mask & 0x10)) rxen = (data >> 32) & 1;
      if (wo9 && (mask & 4)) txwm = (data >> 16) & 15;
      if (wo9 && (mask & 0x40)) rxwm = (data >> 48) & 15;
      if (wo12 && (mask & 1)) { ie_rxwm = (data >> 1) & 1; ie_txwm = data & 1; }
    }
  }
};
