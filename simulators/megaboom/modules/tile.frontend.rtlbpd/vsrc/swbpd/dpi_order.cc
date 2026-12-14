// DPI call order of the SwBPDMegaBoomV3Config BTB harnesses, for run_soc_rtlbpd (RTLBPD_IMPL=swbpd).  Not generated
// RTL collateral: this file belongs to the rtlbpd shim (modules/tile.frontend.rtlbpd/rtlbpd.hh), which evaluates the
// two banks as separate Verilator models.
//
// The eight BTBHarness instances (4 lanes x 2 banks) share btb_sw.cc's process-global BTB.  On one clock edge each
// harness of a requested bank makes a lookup (predict_target), and each bank's lane-0 harness may make an update
// (update_btb, on a commit update with a cfi in that bank).  The order of these calls within the edge is observable:
// an update can insert or evict an entry that another lookup of the same edge reads.  The reference order is that
// of the full-SoC Verilator build of the config, which modules/tile.frontend.swbpd/swbpd.hh also reproduces (CALL
// ORDER): every lane 1-3 lookup of both banks, then bank 1's lane-0 lookup and update, then bank 0's lane-0 lookup and
// update.  RtlBPD runs bank 1's whole edge and then bank 0's, each in its model's own internal order, which differs
// (without this file 6 of the 136 corpus programs take a few cycles more or less than on run_soc_swbpd).
//
// This file sits between the verilated harnesses and btb_sw.cc (included below, its two entry points renamed) and
// produces the reference order's result whatever the order of the calls:
//  * update_btb is deferred: queued per bank and applied when both banks' edges are done (rtlbpd_dpi_edge_end, called
//    by RtlBPD::latch), bank 1's first, then bank 0's.  Every lookup therefore sees the BTB as it was before the edge,
//  * except bank 0's lane-0 lookup, which in the reference follows bank 1's update: it is answered from the BTB with
//    bank 1's queued update applied (the BTB is saved, updated, read and restored; bank 1's edge, and so its update
//    call, precedes bank 0's).
// The bank and lane of a call come from its pc: a lookup is for bank_pc + 2 * lane, an update for
// bank_pc + 2 * cfi_idx, where bank_pc lies in the bank's 8-byte half of the 16-byte fetch packet (bit 3 = bank).
// predict_branch / update_branch (predictor_sw.cc) need no ordering: the table index ip % 256 keeps pc bits [3:1],
// so each harness owns its own entries.
#define predict_target swbpd_btb_predict_target
#define update_btb swbpd_btb_update_btb
#include "btb_sw.cc"
#undef predict_target
#undef update_btb
#include <cstdlib>
#include <cstring>

namespace {
typedef unsigned long long ull;
struct Upd { bool valid; ull ip, hist, target; unsigned char is_br, is_jal; };
Upd pending[2];   // per bank: this edge's update
inline int bank_of(ull ip) { return (int)((ip >> 3) & 1); }
inline int lane_of(ull ip) { return (int)((ip >> 1) & 3); }
inline void apply(Upd& u) {
    if (u.valid) { swbpd_btb_update_btb(u.ip, u.hist, u.target, u.is_br, u.is_jal); u.valid = false; }
}
struct Saved { uint64_t addrs[BTB_SIZE], targs[BTB_SIZE]; uint8_t is_br[BTB_SIZE], is_jal[BTB_SIZE]; uint32_t entry; };
void save(Saved& s) {
    memcpy(s.addrs, btb_addrs, sizeof btb_addrs); memcpy(s.targs, btb_targs, sizeof btb_targs);
    memcpy(s.is_br, btb_is_br, sizeof btb_is_br); memcpy(s.is_jal, btb_is_jal, sizeof btb_is_jal); s.entry = entry_point;
}
void restore(const Saved& s) {
    memcpy(btb_addrs, s.addrs, sizeof btb_addrs); memcpy(btb_targs, s.targs, sizeof btb_targs);
    memcpy(btb_is_br, s.is_br, sizeof btb_is_br); memcpy(btb_is_jal, s.is_jal, sizeof btb_is_jal); entry_point = s.entry;
}
} // namespace

extern "C" void update_btb(ull ip, ull hist, ull target, unsigned char is_br, unsigned char is_jal) {
    Upd& u = pending[bank_of(ip)];
    if (u.valid) { fprintf(stderr, "rtlbpd swbpd dpi_order: two BTB updates from bank %d in one clock edge\n", bank_of(ip)); abort(); }
    u = Upd{ true, ip, hist, target, is_br, is_jal };
}

extern "C" void predict_target(ull ip, ull hist, unsigned char* valid, ull* target, unsigned char* is_br, unsigned char* is_jal) {
    if (bank_of(ip) == 0 && lane_of(ip) == 0 && pending[1].valid) {
        Saved s; save(s);
        Upd u = pending[1]; apply(u);
        swbpd_btb_predict_target(ip, hist, valid, target, is_br, is_jal);
        restore(s);
        return;
    }
    swbpd_btb_predict_target(ip, hist, valid, target, is_br, is_jal);
}

extern "C" void rtlbpd_dpi_edge_end() { apply(pending[1]); apply(pending[0]); }
