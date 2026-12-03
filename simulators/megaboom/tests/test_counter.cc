#include "kernel/compare.hh"
#include "counter_model.hh"
#include <cstdlib>
int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: test_counter <trace.bct> [--bug]\n"); return 2; }
    boomcpp::TraceReader tr(argv[1]);
    CounterModel m; m.bug = argc > 2 && std::string(argv[2]) == "--bug";
    auto r = boomcpp::compare_module(m, tr);
    if (m.bug) return r.matched ? 1 : 0;     // with the bug a mismatch is the expected outcome
    return r.matched ? 0 : 1;
}
