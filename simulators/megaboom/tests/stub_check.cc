// End-to-end format check: a ReplayStub of module PORTS_HDR run through the
// comparator against its own trace must match every cycle.  Validates the
// sampler's record layout against the generated port struct.
#include "kernel/compare.hh"
#include PORTS_HDR
int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: stub_check <trace.bct>\n"); return 2; }
    boomcpp::TraceReader tr(argv[1]);
    struct Stub : boomcpp::ReplayStub<PORTS_T> {
        boomcpp::TraceReader* tr = nullptr; uint64_t c = 0;
        void evaluate() override { rec = tr->record(c); boomcpp::ReplayStub<PORTS_T>::evaluate(); }
        void latch() override { ++c; }
    } m; m.tr = &tr;
    auto r = boomcpp::compare_module(m, tr);
    printf("%s record_bytes=%u cycles=%llu\n", r.matched ? "STUB OK" : "STUB MISMATCH", PORTS_T::RECORD_BYTES, (unsigned long long)r.cycles_total);
    return r.matched ? 0 : 1;
}
