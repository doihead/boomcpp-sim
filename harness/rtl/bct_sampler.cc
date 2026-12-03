// boomcpp golden-trace sampler for Verilator.
//
// Built into the Chipyard Verilator sim (see bct.mk) with --public-flat-rw so
// every signal is in Verilator's symbol table.  bct_hook.sv binds an
// `always @(negedge clock)` into TestDriver that calls bct_sample(); at that
// point every value in the design is stable: the registers hold the state
// after the last posedge and the combinational logic has settled, so the
// sample is exactly what the registers will capture at the next posedge
// (docs/trace_format.md "sampling point").  Cycle c of every module's trace is
// therefore the same wall-clock cycle.
//
// Plusargs:  +bct_dir=<out dir>        where <id>.bct and run.json go (file mode)
//            +bct_stream=<path>        co-simulation (docs/trace_format.md "Stream"): write every cycle's records of
//                                      all tapped modules to this FIFO/file instead of (or besides) .bct files.  When
//                                      the reader closes the stream (it saw a mismatch) the simulation finishes.
//            +bct_stream_chunk=<n>     cycles per stream chunk (default 1024)
//            +bct_specs=<dir>          holds bct_modules.txt and <id>.ports.txt
//            +bct_max_cycles=<n>       optional cap
//            +bct_only=<id,id,...>     optional subset of modules
//
// Resolution: for each module the scope is found by exact name, else by
// suffix match over the scope table (Verilator's root prefix differs between
// builds: "TOP.TestDriver.testHarness..." vs "TOP.testHarness...").
#include "verilated.h"
#include "verilated_sym_props.h"
#include "vpi_user.h"
#include "verilated_syms.h"   // VerilatedScopeNameMap / VerilatedVarNameMap definitions
#include "svdpi.h"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <cstdlib>
#include "kernel/trace.hh"
#include "kernel/bits.hh"

namespace {

struct Port { std::string name; unsigned width; const VerilatedVar* var = nullptr; uint32_t off; };
struct ModuleTap {
    std::string id, path, module; std::vector<Port> ports; uint32_t rec_bytes = 0;
    std::unique_ptr<boomcpp::TraceWriter> wr, wr_pos; std::vector<uint8_t> rec;
};
int g_phases = 2;   // bit0: negedge, bit1: posedge (default: posedge = values just before the edge,
                    // so trace cycle k = state before posedge k and cycle 0 = power-on); +bct_phases=neg|pos|both

std::vector<ModuleTap> g_taps; bool g_init = false, g_disabled = false;
uint64_t g_cycle = 0, g_cycle_pos = 0, g_max = UINT64_MAX; std::string g_dir;

// ---- co-simulation stream (+bct_stream): header, then chunks of raw records, then an end marker ----
//   header: "BCS1", u32 n_modules, u32 chunk_cycles, u32 phase(1=posedge), per module { u32 len, id, u32 len, module, u32 record_bytes }
//   chunk:  u32 bytes, u32 cycles, then cycles x (all modules' records in header order)
//   end:    u32 0, u32 0, u64 total_cycles
FILE* g_stream = nullptr; uint32_t g_chunk = 1024, g_in_chunk = 0; size_t g_cycle_bytes = 0;
std::vector<uint8_t> g_chunk_buf; uint64_t g_streamed = 0; bool g_stream_failed = false;

void stream_fail(const char* what) {
    if (!g_stream) return;
    int e = errno;
    fprintf(stderr, "[bct] stream %s after %llu cycles (%s); finishing the simulation\n", what, (unsigned long long)g_streamed, strerror(e));
    fclose(g_stream); g_stream = nullptr; g_stream_failed = true;
    Verilated::threadContextp()->gotFinish(true);   // the reader saw a mismatch (or died): end the RTL run like $finish
}
bool stream_put(const void* p, size_t n) {
    if (!g_stream) return false;
    if (n && fwrite(p, 1, n, g_stream) != n) { stream_fail("write failed"); return false; }
    return true;
}
void stream_flush_chunk() {
    if (!g_stream || g_in_chunk == 0) return;
    uint32_t bytes = (uint32_t)((size_t)g_in_chunk * g_cycle_bytes), cycles = g_in_chunk;
    if (stream_put(&bytes, 4) && stream_put(&cycles, 4) && stream_put(g_chunk_buf.data(), bytes)) { if (fflush(g_stream)) stream_fail("flush failed"); }
    g_in_chunk = 0;
}

std::string plusarg(const char* key) {
    const char* v = Verilated::threadContextp()->commandArgsPlusMatch(key);  // returns "+key=val" or ""
    if (!v || !*v) return "";
    std::string s(v); auto p = s.find('='); return p == std::string::npos ? "" : s.substr(p + 1);
}

const VerilatedScope* find_scope(const std::string& path) {
    auto* ctx = Verilated::threadContextp();
    if (auto* s = ctx->scopeFind(path.c_str())) return s;
    // Manifest paths are "TOP.chiptop0.system...." with TestHarness as TOP.
    // Verilator names the TestHarness instance "<top>.testHarness" where <top>
    // is the top-level scope (discovered through VPI, since --vpi is on).
    std::string suffix = path.substr(path.find('.'));   // ".chiptop0.system...."
    std::vector<std::string> tops;
    vpiHandle it = vpi_iterate(vpiModule, nullptr);
    if (it) { while (vpiHandle h = vpi_scan(it)) { if (const char* n = vpi_get_str(vpiFullName, h)) tops.push_back(n); } }
    tops.push_back("TOP"); tops.push_back("TOP.TestDriver");
    for (auto& top : tops) {
        for (std::string cand : {top + ".testHarness" + suffix, top + suffix}) {
            if (auto* s = ctx->scopeFind(cand.c_str())) return s;
        }
    }
    fprintf(stderr, "[bct] scope lookup failed for %s (tried tops:", path.c_str());
    for (auto& t : tops) fprintf(stderr, " %s", t.c_str());
    fprintf(stderr, ")\n");
    // diagnostics: list scopes whose name contains the last path component
    std::string last = path.substr(path.rfind('.') + 1); int shown = 0;
    for (auto& kv : *ctx->scopeNameMap()) {
        if (std::string(kv.first).find(last) != std::string::npos && shown < 12) { fprintf(stderr, "[bct]    candidate scope: %s\n", kv.first); ++shown; }
    }
    return nullptr;
}

void init() {
    g_init = true;
    g_dir = plusarg("bct_dir"); std::string specs = plusarg("bct_specs"), stream = plusarg("bct_stream");
    if ((g_dir.empty() && stream.empty()) || specs.empty()) { fprintf(stderr, "[bct] +bct_dir/+bct_stream or +bct_specs not given; sampler disabled\n"); g_disabled = true; return; }
    std::string mx = plusarg("bct_max_cycles"); if (!mx.empty()) g_max = strtoull(mx.c_str(), nullptr, 10);
    std::string ph = plusarg("bct_phases"); if (ph == "neg") g_phases = 1; else if (ph == "pos") g_phases = 2; else if (ph == "both") g_phases = 3;
    if (!stream.empty() && g_phases == 3) { fprintf(stderr, "[bct] the stream carries one phase; using posedge\n"); g_phases = 2; }
    std::string only = plusarg("bct_only"); std::map<std::string, bool> onlyset; { std::stringstream ss(only); std::string t; while (std::getline(ss, t, ',')) if (!t.empty()) onlyset[t] = true; }
    std::ifstream mf(specs + "/bct_modules.txt"); if (!mf) { fprintf(stderr, "[bct] cannot read %s/bct_modules.txt\n", specs.c_str()); g_disabled = true; return; }
    std::string line; int missing_scopes = 0, missing_vars = 0, width_err = 0;
    while (std::getline(mf, line)) {
        std::stringstream ss(line); ModuleTap t; if (!(ss >> t.id >> t.path >> t.module)) continue;
        if (!onlyset.empty() && !onlyset.count(t.id)) continue;
        std::ifstream pf(specs + "/" + t.id + ".ports.txt"); if (!pf) { fprintf(stderr, "[bct] no ports file for %s\n", t.id.c_str()); continue; }
        const VerilatedScope* sc = find_scope(t.path);
        if (!sc) { fprintf(stderr, "[bct] scope not found: %s (%s)\n", t.path.c_str(), t.id.c_str()); ++missing_scopes; continue; }
        uint32_t off = 0; std::string dir, name; unsigned w; bool ok = true;
        while (pf >> dir >> name >> w) {
            Port p; p.name = name; p.width = w; p.off = off; off += w;
            p.var = sc->varFind(name.c_str());
            if (!p.var) {
                if (missing_vars < 40) fprintf(stderr, "[bct] %s: var %s not found in %s\n", t.id.c_str(), name.c_str(), sc->name());
                if (missing_vars == 0) { int n = 0; if (auto* vm = sc->varsp()) for (auto& kv : *vm) { if (n++ < 25) fprintf(stderr, "[bct]    scope has var: %s\n", kv.first); } }
                ++missing_vars; ok = false; }
            else {
                unsigned vw = (unsigned)p.var->packed().elements(); if (p.var->dims() == 0) vw = 1;
                if (p.var->udims() > 0) { fprintf(stderr, "[bct] %s: var %s is unpacked (udims=%d)\n", t.id.c_str(), name.c_str(), p.var->udims()); ok = false; }
                if (vw != w) { fprintf(stderr, "[bct] %s: var %s width %u != spec %u\n", t.id.c_str(), name.c_str(), vw, w); ++width_err; ok = false; }
            }
            t.ports.push_back(p);
        }
        if (!ok) continue;
        t.rec_bytes = (off + 7) / 8; t.rec.assign(t.rec_bytes, 0);
        if (!g_dir.empty()) {
            bool both = (g_phases == 3);
            if (g_phases & 1) t.wr = std::make_unique<boomcpp::TraceWriter>(g_dir + "/" + t.id + (both ? ".neg.bct" : ".bct"), t.rec_bytes);
            if (g_phases & 2) t.wr_pos = std::make_unique<boomcpp::TraceWriter>(g_dir + "/" + t.id + (both ? ".pos.bct" : ".bct"), t.rec_bytes);
        }
        g_taps.push_back(std::move(t));
    }
    fprintf(stderr, "[bct] tapping %zu modules (%d scopes missing, %d vars missing, %d width errors) -> %s\n", g_taps.size(), missing_scopes, missing_vars, width_err,
            g_dir.empty() ? ("stream " + stream).c_str() : g_dir.c_str());
    if (g_taps.empty()) { g_disabled = true; return; }
    if (!stream.empty()) {
        signal(SIGPIPE, SIG_IGN);                       // a closed reader must surface as EPIPE, not kill the sim
        std::string ch = plusarg("bct_stream_chunk"); if (!ch.empty()) g_chunk = (uint32_t)strtoul(ch.c_str(), nullptr, 10); if (!g_chunk) g_chunk = 1;
        g_stream = fopen(stream.c_str(), "wb");         // a FIFO blocks here until the reader opens it
        if (!g_stream) { fprintf(stderr, "[bct] cannot open stream %s: %s\n", stream.c_str(), strerror(errno)); g_disabled = true; return; }
        setvbuf(g_stream, nullptr, _IOFBF, 1 << 22);
        uint32_t n = (uint32_t)g_taps.size(), phase = (g_phases & 2) ? 1 : 0;
        stream_put("BCS1", 4); stream_put(&n, 4); stream_put(&g_chunk, 4); stream_put(&phase, 4);
        g_cycle_bytes = 0;
        for (auto& t : g_taps) {
            uint32_t l = (uint32_t)t.id.size(); stream_put(&l, 4); stream_put(t.id.data(), l);
            l = (uint32_t)t.module.size(); stream_put(&l, 4); stream_put(t.module.data(), l);
            stream_put(&t.rec_bytes, 4); g_cycle_bytes += t.rec_bytes;
        }
        if (g_stream) fflush(g_stream);
        g_chunk_buf.resize((size_t)g_chunk * g_cycle_bytes);
        fprintf(stderr, "[bct] streaming %zu modules, %zu bytes/cycle, chunks of %u cycles -> %s\n", g_taps.size(), g_cycle_bytes, g_chunk, stream.c_str());
    }
}

inline void sample_var(const VerilatedVar* v, unsigned width, uint8_t* rec, uint32_t off) {
    const void* d = v->datap();
    switch (v->vltype()) {
    case VLVT_UINT8:  boomcpp::set_bits(rec, off, width, *(const uint8_t*)d); break;
    case VLVT_UINT16: boomcpp::set_bits(rec, off, width, *(const uint16_t*)d); break;
    case VLVT_UINT32: boomcpp::set_bits(rec, off, width, *(const uint32_t*)d); break;
    case VLVT_UINT64: boomcpp::set_bits(rec, off, width, *(const uint64_t*)d); break;
    case VLVT_WDATA: { const uint32_t* w = (const uint32_t*)d; for (unsigned b = 0; b < width; b += 32) { unsigned take = width - b > 32 ? 32 : width - b; boomcpp::set_bits(rec, off + b, take, w[b / 32]); } break; }
    default: break;
    }
}

void finish() {
    if (g_disabled) return;
    for (auto& t : g_taps) { if (t.wr) t.wr->close(); if (t.wr_pos) t.wr_pos->close(); }
    if (g_stream) {
        stream_flush_chunk();
        uint32_t z = 0; uint64_t n = g_streamed;
        stream_put(&z, 4); stream_put(&z, 4); stream_put(&n, 8);
        if (g_stream) { fflush(g_stream); fclose(g_stream); g_stream = nullptr; }
        fprintf(stderr, "[bct] streamed %llu cycles for %zu modules\n", (unsigned long long)n, g_taps.size());
    }
    if (g_dir.empty()) return;
    std::ofstream rj(g_dir + "/run.json");
    rj << "{\n \"cycles\": " << (g_phases & 2 ? g_cycle_pos : g_cycle) << ",\n \"cycles_neg\": " << g_cycle << ",\n \"cycles_pos\": " << g_cycle_pos << ",\n \"phases\": " << g_phases << ",\n \"modules\": [";
    for (size_t i = 0; i < g_taps.size(); ++i) rj << (i ? ", " : "") << "{\"id\": \"" << g_taps[i].id << "\", \"module\": \"" << g_taps[i].module << "\", \"record_bytes\": " << g_taps[i].rec_bytes << "}";
    rj << "],\n \"sample_point\": \"" << (g_phases == 2 ? "posedge (pre-edge values)" : g_phases == 1 ? "negedge" : "both") << "\"";
    if (g_streamed || g_stream_failed) rj << ",\n \"streamed_cycles\": " << g_streamed << ",\n \"stream_closed_by_reader\": " << (g_stream_failed ? "true" : "false");
    rj << "\n}\n";
    fprintf(stderr, "[bct] wrote %llu cycles for %zu modules\n", (unsigned long long)(g_phases & 2 ? g_cycle_pos : g_cycle), g_taps.size());
}

} // namespace

extern "C" void bct_sample(int phase) {
    if (!g_init) init();
    if (g_disabled) return;
    if (!(g_phases & (1 << phase))) return;
    uint64_t& cyc = phase ? g_cycle_pos : g_cycle;
    if (cyc >= g_max) return;
    size_t off = 0;
    uint8_t* chunk = g_stream ? g_chunk_buf.data() + (size_t)g_in_chunk * g_cycle_bytes : nullptr;
    for (auto& t : g_taps) {
        for (auto& p : t.ports) sample_var(p.var, p.width, t.rec.data(), p.off);
        if (auto* w = phase ? t.wr_pos.get() : t.wr.get()) w->append(t.rec.data());
        if (chunk) { memcpy(chunk + off, t.rec.data(), t.rec_bytes); off += t.rec_bytes; }
    }
    if (g_stream) { ++g_in_chunk; ++g_streamed; if (g_in_chunk == g_chunk) stream_flush_chunk(); }
    ++cyc;
}

extern "C" void bct_finish() { finish(); }
