// Golden trace (.bct) reader/writer.  See docs/trace_format.md.
//   header (40 B): "BCT1", u32 record_bytes, u64 n_cycles, u32 frame_cycles,
//                  u32 n_frames, u64 index_offset, u64 reserved
//   frames: zstd(frame) where frame = XOR-delta records (first vs zero)
//   index:  n_frames x { u64 offset, u64 comp_size }
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <stdexcept>

namespace boomcpp {

class TraceReader {
public:
    explicit TraceReader(const std::string& path);
    ~TraceReader();
    uint64_t n_cycles() const { return n_cycles_; }
    uint32_t record_bytes() const { return record_bytes_; }
    // Pointer to the record for `cycle`; valid until the next call.
    const uint8_t* record(uint64_t cycle);
private:
    void load_frame(uint32_t f);
    FILE* fp_ = nullptr;
    uint32_t record_bytes_ = 0, frame_cycles_ = 0, n_frames_ = 0;
    uint64_t n_cycles_ = 0;
    std::vector<std::pair<uint64_t, uint64_t>> index_;
    std::vector<uint8_t> frame_, comp_;
    uint32_t cur_frame_ = UINT32_MAX;
};

class TraceWriter {
public:
    TraceWriter(const std::string& path, uint32_t record_bytes, uint32_t frame_cycles = 65536, int level = 9);
    ~TraceWriter();
    void append(const uint8_t* rec);
    void close();
private:
    void flush_frame();
    FILE* fp_ = nullptr;
    uint32_t record_bytes_, frame_cycles_; int level_;
    uint64_t n_cycles_ = 0;
    std::vector<uint8_t> frame_, prev_, comp_;
    uint32_t in_frame_ = 0;
    std::vector<std::pair<uint64_t, uint64_t>> index_;
    bool closed_ = false;
};

} // namespace boomcpp
