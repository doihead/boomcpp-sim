// Co-simulation stream reader (docs/trace_format.md "Stream").  The Verilator sampler
// (harness/rtl/bct_sampler.cc, +bct_stream=<fifo>) writes, instead of .bct files, a header followed by
// chunks of raw per-cycle records of every tapped module:
//   header: "BCS1", u32 n_modules, u32 chunk_cycles, u32 phase, per module { u32 len, id, u32 len, module, u32 record_bytes }
//   chunk:  u32 bytes, u32 cycles, then cycles x (all modules' records in header order)
//   end:    u32 0, u32 0, u64 total_cycles        (absent when the writer died)
// Sequential access only.  record(m) returns the current cycle's record of module m in the .bct record
// layout, so kernel/check.hh's check_node() and the port structs' unpack_inputs() work on it unchanged.
// An optional ring keeps the last N cycles of every module for a post-mortem dump (tools/cosim_main.cc).
// Closing the reader makes the writer's next chunk fail with EPIPE, which ends the RTL run.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <stdexcept>

namespace boomcpp {

struct StreamModule { std::string id, module; uint32_t record_bytes = 0; size_t offset = 0; };

class StreamReader {
public:
    explicit StreamReader(const std::string& path, uint64_t ring_cycles = 0) : ring_n_(ring_cycles) {
        fp_ = fopen(path.c_str(), "rb");                       // a FIFO blocks here until the writer opens it
        if (!fp_) throw std::runtime_error("stream: cannot open " + path);
        setvbuf(fp_, nullptr, _IOFBF, 1 << 22);
        char magic[4]; get(magic, 4);
        if (memcmp(magic, "BCS1", 4)) throw std::runtime_error("stream: bad magic (not a bct stream)");
        uint32_t n = u32(); chunk_ = u32(); phase_ = u32();
        for (uint32_t i = 0; i < n; ++i) {
            StreamModule m; uint32_t l = u32(); m.id.resize(l); get(&m.id[0], l);
            l = u32(); m.module.resize(l); get(&m.module[0], l);
            m.record_bytes = u32(); m.offset = cycle_bytes_; cycle_bytes_ += m.record_bytes;
            mods_.push_back(std::move(m));
        }
        if (ring_n_) ring_.resize((size_t)ring_n_ * cycle_bytes_);
    }
    ~StreamReader() { close(); }
    void close() { if (fp_) { fclose(fp_); fp_ = nullptr; } }

    const std::vector<StreamModule>& modules() const { return mods_; }
    int module_index(const std::string& id) const { for (size_t i = 0; i < mods_.size(); ++i) if (mods_[i].id == id) return (int)i; return -1; }
    uint32_t chunk_cycles() const { return chunk_; }
    uint32_t phase() const { return phase_; }                  // 1 = posedge (pre-edge values), 0 = negedge
    size_t cycle_bytes() const { return cycle_bytes_; }

    // Advance to the next cycle.  False at the end marker (then ended_cleanly()) or when the writer went
    // away without one (EOF / short chunk).
    bool next() {
        if (end_ || !fp_) return false;
        if (pos_ + 1 < in_buf_) ++pos_;
        else {
            uint32_t bytes, cycles;
            if (!try_u32(bytes) || !try_u32(cycles)) { end_ = true; return false; }
            if (bytes == 0 && cycles == 0) { uint64_t t; if (fread(&t, 8, 1, fp_) == 1) { writer_cycles_ = t; clean_ = true; } end_ = true; return false; }
            if ((size_t)bytes != (size_t)cycles * cycle_bytes_) throw std::runtime_error("stream: chunk size does not match the header");
            buf_.resize(bytes);
            if (fread(buf_.data(), 1, bytes, fp_) != bytes) { end_ = true; return false; }
            in_buf_ = cycles; pos_ = 0;
        }
        ++cycle_;
        if (ring_n_) memcpy(ring_.data() + (size_t)(cycle_ % ring_n_) * cycle_bytes_, cur(), cycle_bytes_);
        return true;
    }
    uint64_t cycle() const { return cycle_; }                  // index of the current cycle (the first is 0)
    const uint8_t* record(int m) const { return cur() + mods_[m].offset; }
    bool ended_cleanly() const { return clean_; }
    uint64_t writer_cycles() const { return writer_cycles_; }

    // ring: cycles ring_first() .. cycle() are available through ring_record()
    uint64_t ring_first() const { return (cycle_ == UINT64_MAX || !ring_n_) ? 0 : (cycle_ + 1 > ring_n_ ? cycle_ + 1 - ring_n_ : 0); }
    const uint8_t* ring_record(uint64_t c, int m) const { return ring_.data() + (size_t)(c % ring_n_) * cycle_bytes_ + mods_[m].offset; }

private:
    const uint8_t* cur() const { return buf_.data() + (size_t)pos_ * cycle_bytes_; }
    void get(void* p, size_t n) { if (n && fread(p, 1, n, fp_) != n) throw std::runtime_error("stream: short read in the header"); }
    uint32_t u32() { uint32_t v; get(&v, 4); return v; }
    bool try_u32(uint32_t& v) { return fread(&v, 4, 1, fp_) == 1; }

    FILE* fp_ = nullptr; std::vector<StreamModule> mods_; uint32_t chunk_ = 0, phase_ = 1; size_t cycle_bytes_ = 0;
    std::vector<uint8_t> buf_; uint32_t in_buf_ = 0, pos_ = 0; uint64_t cycle_ = UINT64_MAX;
    bool end_ = false, clean_ = false; uint64_t writer_cycles_ = 0;
    uint64_t ring_n_; std::vector<uint8_t> ring_;
};

} // namespace boomcpp
