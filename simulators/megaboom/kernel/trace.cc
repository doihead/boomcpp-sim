#include "trace.hh"
#include <zstd.h>
#include <cstring>

namespace boomcpp {

static void put_u32(FILE* f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put_u64(FILE* f, uint64_t v) { fwrite(&v, 8, 1, f); }
static uint32_t get_u32(FILE* f) { uint32_t v; if (fread(&v, 4, 1, f) != 1) throw std::runtime_error("bct: short read"); return v; }
static uint64_t get_u64(FILE* f) { uint64_t v; if (fread(&v, 8, 1, f) != 1) throw std::runtime_error("bct: short read"); return v; }

TraceReader::TraceReader(const std::string& path) {
    fp_ = fopen(path.c_str(), "rb");
    if (!fp_) throw std::runtime_error("bct: cannot open " + path);
    char magic[4]; if (fread(magic, 1, 4, fp_) != 4 || memcmp(magic, "BCT1", 4)) throw std::runtime_error("bct: bad magic " + path);
    record_bytes_ = get_u32(fp_); n_cycles_ = get_u64(fp_); frame_cycles_ = get_u32(fp_); n_frames_ = get_u32(fp_);
    uint64_t index_off = get_u64(fp_); (void)get_u64(fp_);
    if (fseeko(fp_, (off_t)index_off, SEEK_SET)) throw std::runtime_error("bct: seek index");
    index_.resize(n_frames_);
    for (auto& e : index_) { e.first = get_u64(fp_); e.second = get_u64(fp_); }
    frame_.resize((size_t)frame_cycles_ * record_bytes_);
}
TraceReader::~TraceReader() { if (fp_) fclose(fp_); }

void TraceReader::load_frame(uint32_t f) {
    if (f >= n_frames_) throw std::runtime_error("bct: frame out of range");
    auto [off, csz] = index_[f];
    comp_.resize(csz);
    if (fseeko(fp_, (off_t)off, SEEK_SET) || fread(comp_.data(), 1, csz, fp_) != csz) throw std::runtime_error("bct: read frame");
    uint64_t cycles = (f + 1 == n_frames_) ? n_cycles_ - (uint64_t)f * frame_cycles_ : frame_cycles_;
    size_t raw = (size_t)cycles * record_bytes_;
    size_t got = ZSTD_decompress(frame_.data(), frame_.size(), comp_.data(), csz);
    if (ZSTD_isError(got) || got != raw) throw std::runtime_error("bct: zstd decompress failed");
    // undo XOR delta
    for (size_t c = 1; c < cycles; ++c) {
        uint8_t* cur = frame_.data() + c * record_bytes_; const uint8_t* prev = cur - record_bytes_;
        for (uint32_t i = 0; i < record_bytes_; ++i) cur[i] ^= prev[i];
    }
    cur_frame_ = f;
}

const uint8_t* TraceReader::record(uint64_t cycle) {
    if (cycle >= n_cycles_) throw std::runtime_error("bct: cycle out of range");
    uint32_t f = (uint32_t)(cycle / frame_cycles_);
    if (f != cur_frame_) load_frame(f);
    return frame_.data() + (size_t)(cycle % frame_cycles_) * record_bytes_;
}

TraceWriter::TraceWriter(const std::string& path, uint32_t record_bytes, uint32_t frame_cycles, int level)
    : record_bytes_(record_bytes), frame_cycles_(frame_cycles), level_(level) {
    fp_ = fopen(path.c_str(), "wb");
    if (!fp_) throw std::runtime_error("bct: cannot create " + path);
    uint8_t hdr[40] = {0}; fwrite(hdr, 1, 40, fp_);   // placeholder header
    frame_.reserve((size_t)frame_cycles_ * record_bytes_);
    prev_.assign(record_bytes_, 0);
}
TraceWriter::~TraceWriter() { close(); }

void TraceWriter::append(const uint8_t* rec) {
    size_t base = frame_.size(); frame_.resize(base + record_bytes_);
    uint8_t* dst = frame_.data() + base;
    if (in_frame_ == 0) { memcpy(dst, rec, record_bytes_); }
    else for (uint32_t i = 0; i < record_bytes_; ++i) dst[i] = rec[i] ^ prev_[i];
    memcpy(prev_.data(), rec, record_bytes_);
    ++in_frame_; ++n_cycles_;
    if (in_frame_ == frame_cycles_) flush_frame();
}

void TraceWriter::flush_frame() {
    if (in_frame_ == 0) return;
    size_t bound = ZSTD_compressBound(frame_.size()); comp_.resize(bound);
    size_t csz = ZSTD_compress(comp_.data(), bound, frame_.data(), frame_.size(), level_);
    if (ZSTD_isError(csz)) throw std::runtime_error("bct: zstd compress failed");
    uint64_t off = (uint64_t)ftello(fp_);
    fwrite(comp_.data(), 1, csz, fp_);
    index_.emplace_back(off, (uint64_t)csz);
    frame_.clear(); in_frame_ = 0;
}

void TraceWriter::close() {
    if (closed_) return;
    closed_ = true;
    flush_frame();
    uint64_t index_off = (uint64_t)ftello(fp_);
    for (auto& e : index_) { put_u64(fp_, e.first); put_u64(fp_, e.second); }
    fseeko(fp_, 0, SEEK_SET);
    fwrite("BCT1", 1, 4, fp_); put_u32(fp_, record_bytes_); put_u64(fp_, n_cycles_); put_u32(fp_, frame_cycles_);
    put_u32(fp_, (uint32_t)index_.size()); put_u64(fp_, index_off); put_u64(fp_, 0);
    fclose(fp_); fp_ = nullptr;
}

} // namespace boomcpp
