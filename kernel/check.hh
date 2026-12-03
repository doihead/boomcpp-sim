// PINNED (speed loop): the per-module checking contract.  The speed loop may rewrite how modules
// are wired, scheduled and evaluated, but every module node must still implement CheckNode so the
// pinned check driver (tools/eval_merged_main.cc) can compare it with its own golden trace each cycle.
//
//   snapshot(buf): write this module's CURRENT inputs and outputs into `buf` (record_bytes() bytes)
//                  in the trace record layout of its port spec (PortDesc offsets/widths from the
//                  generated <Module>_ports.hh).  In timed builds nothing calls it.
//   port_descs():  the spec descriptors, for naming the differing ports.
//   unpack_inputs(rec): drive this module's inputs from a trace record (the driver uses it on the root).
//
// This file, kernel/bits.hh, kernel/trace.{hh,cc}, tools/eval_merged_main.cc, harness/gen_ports.py,
// traces/specs and modules.yaml are pinned: the official evaluation overlays the head's copies.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "bits.hh"
#include "trace.hh"

namespace boomcpp {

struct CheckNode {
    TraceReader* trace = nullptr;      // this module's own golden trace (attached by the check driver)
    virtual ~CheckNode() = default;
    virtual const char* id() const = 0;                          // manifest id ("" for an unnamed node)
    virtual uint32_t record_bytes() const = 0;
    virtual void snapshot(uint8_t* buf) const = 0;               // current in+out, trace layout
    virtual void port_descs(const PortDesc*& in, size_t& n_in, const PortDesc*& out, size_t& n_out) const = 0;
    virtual void unpack_inputs(const uint8_t* rec) = 0;
};

// Compare a node's snapshot with a golden record.  Returns the number of differing ports and
// appends up to 12 "in|out <name> exp=.. got=.." lines to *bad.  Pure function of the node's
// current values; the module's own code is never involved beyond snapshot().
inline int check_node(const CheckNode& n, const uint8_t* rec, std::vector<std::string>* bad) {
    const uint32_t nb = n.record_bytes();
    static thread_local std::vector<uint8_t> buf; buf.assign(nb, 0);
    n.snapshot(buf.data());
    if (std::memcmp(buf.data(), rec, nb) == 0) return 0;
    const PortDesc *in, *out; size_t nin, nout; n.port_descs(in, nin, out, nout);
    int cnt = 0;
    auto scan = [&](const PortDesc* d, size_t c, const char* k) {
        for (size_t i = 0; i < c; ++i) for (uint32_t b = 0; b < d[i].width; b += 64) {
            unsigned w = d[i].width - b > 64 ? 64 : d[i].width - b;
            uint64_t e = get_bits(rec, d[i].offset + b, w), g = get_bits(buf.data(), d[i].offset + b, w);
            if (e != g) { ++cnt; if (bad && bad->size() < 12) { char s[256]; snprintf(s, sizeof s, "%s %s exp=0x%llx got=0x%llx", k, d[i].name, (unsigned long long)e, (unsigned long long)g); bad->push_back(s); } }
        }
    };
    scan(in, nin, "in "); scan(out, nout, "out");
    return cnt;
}

} // namespace boomcpp
