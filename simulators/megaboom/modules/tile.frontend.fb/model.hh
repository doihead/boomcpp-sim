// FetchBuffer (boom.v3.ifu.FetchBuffer) model.
// Source: chipyard/generators/boom/src/main/scala/v3/ifu/fetch-buffer.scala
// enableSFBOpt=false (sfbs absent), so is_sfb = shadowed_mask(i).
#pragma once
#include "kernel/module.hh"
#include "FetchBuffer_ports.hh"
#include <cstdint>
#include <cstddef>
#include <array>
#include <cstring>

// ---- configuration (the only place configuration values live) ----
namespace fbparams {
    constexpr int fetchWidth            = 8;
    constexpr int decodeWidth           = 4;   // coreWidth
    constexpr int numFetchBufferEntries = 32;
    constexpr int nBanks                = 2;   // frontendBanks
    constexpr int fetchBytes            = fetchWidth * 2;   // coreInstBytes = 2 (RVC)
    constexpr int bankBytes             = fetchBytes / nBanks;
    constexpr int bankWidth             = fetchWidth / nBanks;
    constexpr int vaddrBits             = 40;
    constexpr int pcLobBits             = 6;   // log2(icBlockBytes)
}

struct FetchBufferModel : boomcpp::Module<FetchBufferPorts> {
    static constexpr int FW = fbparams::fetchWidth, CW = fbparams::decodeWidth, NE = fbparams::numFetchBufferEntries, NR = NE / CW;
    static_assert(NE <= 32 && NR <= 32, "pointer registers held in uint32_t");
    static constexpr uint64_t PC_MASK = (1ull << fbparams::vaddrBits) - 1, LOB_MASK = (1ull << fbparams::pcLobBits) - 1;
    // One ram entry is stored in the exact layout of an output lane's bits fields (io_deq_bits_uops_j_bits_inst ..
    // io_deq_bits_uops_j_bits_debug_fsrc), so dequeue is a straight copy.
    enum { F_INST, F_DEBUG_INST, F_IS_RVC, F_DEBUG_PC, F_IS_SFB, F_FTQ_IDX, F_EDGE_INST, F_PC_LOB, F_TAKEN, F_XCPT_PF_IF,
           F_XCPT_AE_IF, F_BP_DEBUG_IF, F_BP_XCPT_IF, F_DEBUG_FSRC, NF };
    using Out = decltype(FetchBufferPorts{}.out);
    static constexpr ptrdiff_t STRIDE = offsetof(Out, io_deq_bits_uops_1_valid) - offsetof(Out, io_deq_bits_uops_0_valid);
    static_assert(offsetof(Out, io_deq_bits_uops_0_bits_debug_fsrc) - offsetof(Out, io_deq_bits_uops_0_bits_inst) == (NF - 1) * 8, "lane layout");
    static_assert(STRIDE == (NF + 1) * 8, "lane stride");
    std::array<std::array<uint64_t, NF>, NE> ram{};   // Reg(Vec) without reset: power-on zero
    uint32_t head = 0, tail = 0; bool maybe_full = false;
    // state-derived values, recomputed whenever state changes (init/latch)
    bool enq_ready = true, will_hit_tail = false; uint32_t deq_valids = 0;
    mutable bool lanes_stale = true;   // ram row at head (or head) changed since the lane data was last written to ports.out

    static constexpr uint32_t mask(int n) { return n >= 32 ? 0xffffffffu : ((1u << n) - 1); }
    static uint32_t rotl(uint32_t v, int k, int n) { k %= n; return k == 0 ? v : (((v << k) | (v >> (n - k))) & mask(n)); }
    static uint32_t inc(uint32_t v, int n) { return rotl(v, 1, n); }
    static int ctz(uint32_t v) { return v ? __builtin_ctz(v) : 0; }

    // head is one-hot over rows or zero (power-on); tail is one-hot over entries or zero
    void derive() {
        bool might_hit_head = false, at_head = false; will_hit_tail = false;
        if (head && tail) {
            int t = __builtin_ctz(tail);
            // rows_of(): a row is hit only when the tail bit sits at the row's first slot
            for (int k = 1; k < FW; ++k) { int p = (t + k) % NE; if (p % CW == 0) might_hit_head |= (head >> (p / CW)) & 1; }
            at_head = (t % CW == 0) && ((head >> (t / CW)) & 1);
            will_hit_tail = ((head >> (t / CW)) & 1) && (!maybe_full || (t % CW) != 0);
            deq_valids = will_hit_tail ? mask(t % CW) : mask(CW);
        } else deq_valids = mask(CW);
        enq_ready = !((at_head && maybe_full) || might_hit_head);
    }

    void init() override { ram = {}; head = 0; tail = 0; maybe_full = false; derive(); lanes_stale = true; }

    void evaluate() override {
        auto& in = ports.in; auto& out = ports.out;
        out.io_enq_ready = enq_ready;
        out.io_deq_valid = deq_valids != 0;
        char* base = reinterpret_cast<char*>(&out.io_deq_bits_uops_0_valid);
        if (lanes_stale) {
            // Mux1H(head, deq_vec): head is one-hot in practice; zero head selects nothing
            bool row_ok = head != 0 && (head & (head - 1)) == 0;
            for (int j = 0; j < CW; ++j) {
                if (row_ok) std::memcpy(base + j * STRIDE + 8, ram[ctz(head) * CW + j].data(), NF * 8);
                else std::memset(base + j * STRIDE + 8, 0, NF * 8);
            }
            lanes_stale = false;
        }
        uint32_t v = in.reset ? 0 : deq_valids;
        for (int j = 0; j < CW; ++j) *reinterpret_cast<uint64_t*>(base + j * STRIDE) = v >> j & 1;
    }

    void latch() override {
        auto& in = ports.in;
        uint32_t old_head = head;
        uint32_t mbits = in.io_enq_valid ? (uint32_t)(in.io_enq_bits_mask & mask(FW)) : 0;
        bool do_enq = enq_ready, do_deq = in.io_deq_ready && !will_hit_tail;
        int n = __builtin_popcount(mbits);
        // ram writes (Reg without reset); enq slots are consecutive from tail, one per masked lane
        if (do_enq && mbits && tail) {
            int pos = __builtin_ctz(tail);
            uint64_t align = in.io_enq_bits_pc & ~(uint64_t)(fbparams::bankBytes - 1);
            const uint64_t* insts = &in.io_enq_bits_insts_0;
            const uint64_t* exp = &in.io_enq_bits_exp_insts_0;
            const uint64_t* shadow = &in.io_enq_bits_shadowed_mask_0;
            const uint64_t* bpd = &in.io_enq_bits_bp_debug_if_oh_0;
            const uint64_t* bpx = &in.io_enq_bits_bp_xcpt_if_oh_0;
            const uint64_t* edge = &in.io_enq_bits_edge_inst_0;
            uint32_t hrow = old_head;
            for (uint32_t m = mbits; m; m &= m - 1) {
                int i = __builtin_ctz(m);
                auto& u = ram[pos];
                if (hrow >> (pos / CW) & 1) lanes_stale = true;
                uint64_t pc = (align + 2 * i) & PC_MASK;
                u[F_EDGE_INST] = 0; u[F_DEBUG_PC] = pc; u[F_PC_LOB] = pc & LOB_MASK;
                int b = i / fbparams::bankWidth;
                if (i % fbparams::bankWidth == 0 && (edge[b] & 1)) {
                    uint64_t bb = align + (uint64_t)b * fbparams::bankBytes;
                    u[F_DEBUG_PC] = (bb - 2) & PC_MASK; u[F_PC_LOB] = bb & LOB_MASK; u[F_EDGE_INST] = 1;
                }
                u[F_IS_SFB] = shadow[i] & 1;
                u[F_FTQ_IDX] = (uint8_t)in.io_enq_bits_ftq_idx; u[F_INST] = exp[i]; u[F_DEBUG_INST] = insts[i]; u[F_IS_RVC] = (insts[i] & 3) != 3;
                u[F_TAKEN] = in.io_enq_bits_cfi_idx_valid && in.io_enq_bits_cfi_idx_bits == (uint64_t)i;
                u[F_XCPT_PF_IF] = (uint8_t)in.io_enq_bits_xcpt_pf_if; u[F_XCPT_AE_IF] = (uint8_t)in.io_enq_bits_xcpt_ae_if;
                u[F_BP_DEBUG_IF] = bpd[i] & 1; u[F_BP_XCPT_IF] = bpx[i] & 1; u[F_DEBUG_FSRC] = (uint8_t)in.io_enq_bits_fsrc;
                pos = (pos + 1) % NE;
            }
        }
        if (in.reset) { head = 1; tail = 1; maybe_full = false; }
        else {
            if (do_enq) { tail = rotl(tail, n, NE); if (mbits) maybe_full = true; }
            if (do_deq) { head = inc(head, NR); maybe_full = false; }
            if (in.io_clear) { head = 1; tail = 1; maybe_full = false; }
        }
        if (head != old_head) lanes_stale = true;
        derive();
    }
};
