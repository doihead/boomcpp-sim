#pragma once
#include "kernel/module.hh"
#include "counter_ports.hh"
struct CounterModel : boomcpp::Module<CounterPorts> {
    uint64_t count = 0; std::array<uint64_t,2> wide_reg{};
    bool bug = false;
    void init() override { count = 0; wide_reg = {}; }
    void evaluate() override {
        ports.out.io_count = count;
        ports.out.io_wrap = (count == (bug ? 254u : 255u) && ports.in.io_en) ? 1 : 0;
        for (int i = 0; i < 2; ++i) ports.out.io_wide_out[i] = ports.in.io_wide_in[i] ^ wide_reg[i];
        ports.out.io_wide_out[1] &= (1ull << 36) - 1;
    }
    void latch() override {
        if (ports.in.reset) { count = 0; wide_reg = {}; return; }
        if (ports.in.io_load) count = ports.in.io_din; else if (ports.in.io_en) count = (count + 1) & 0xff;
        wide_reg = ports.in.io_wide_in;
    }
};
