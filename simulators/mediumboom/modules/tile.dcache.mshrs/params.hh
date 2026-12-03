#pragma once
// Configuration constants for BoomMSHRFile. A conversion to another BOOM
// configuration should only need to edit this block (plus the lane list).
// enablePrefetching as a macro: it also decides whether the io.prefetch ports exist.
#define MSHR_ENABLE_PREFETCHING 0

namespace mshrfile_params {

constexpr int log2c(unsigned long long n) { int r = 0; while ((1ull << r) < n) r++; return r; }

// --- Chisel parameters
constexpr int memWidth           = 1;     // issue.mem width -> io.req lanes
constexpr int nMSHRs             = 2;     // dcache.nMSHRs
constexpr int nIOMSHRs           = 1;
constexpr int nRPQ               = 16;    // DCacheParams default
constexpr int nSDQ               = 17;    // DCacheParams default
constexpr int nRespQ             = 4;     // BoomMSHRFile respq depth
constexpr bool enablePrefetching = MSHR_ENABLE_PREFETCHING;  // io.prefetch ports exist iff true
constexpr int rowBits            = 64;    // dcache.rowBits
constexpr int nSets              = 64;    // dcache.nSets
constexpr int nWays              = 4;     // dcache.nWays
constexpr int cacheBlockBytes    = 64;
constexpr int coreDataBits       = 64;
constexpr int coreMaxAddrBits    = 40;
constexpr int tagBits            = 25;    // L1Metadata tag width
constexpr int paddrBits          = 37;    // TL address width
constexpr int maxTransferBytes   = 4096;  // TL edge maxTransfer (beat counters)

// --- derived (as in HasL1HellaCacheParameters)
constexpr int blockOffBits   = log2c(cacheBlockBytes);
constexpr int idxBits        = log2c(nSets);
constexpr int untagBits      = blockOffBits + idxBits;
constexpr int rowBytes       = rowBits / 8;
constexpr int rowOffBits     = log2c(rowBytes);
constexpr int rowWords       = rowBits / coreDataBits;
constexpr int cacheDataBeats = cacheBlockBytes * 8 / rowBits;
constexpr int beatBytes      = rowBytes;                   // TL beat == row
constexpr unsigned beatCtrMask = (maxTransferBytes / beatBytes) - 1;
constexpr unsigned mmioSource = nMSHRs + 1;                // +1 for wb unit
constexpr int nLBEntries     = nMSHRs;

}  // namespace mshrfile_params

// One entry per io.req lane (0 .. memWidth-1).
#define MSHR_FOR_LANES(X) X(0)
#define MSHR_N_LANES 1
static_assert(MSHR_N_LANES == mshrfile_params::memWidth, "lane list must match memWidth");
