#pragma once
// Configuration of the BoomNonBlockingDCache instance (the only place with configuration constants).
// Named after the Chisel / rocket HellaCache parameters they come from; everything else is derived.
// issue.mem width (LSU <-> D$ lanes); a macro too, because the lane port tables in model.hh are built by the preprocessor
#define DCP_MEM_WIDTH 1
namespace dcp {
constexpr int memWidth          = DCP_MEM_WIDTH;
constexpr int nSets             = 64;    // dcache.nSets
constexpr int nWays             = 4;     // dcache.nWays
constexpr int nMSHRs            = 2;     // dcache.nMSHRs
constexpr int nIOMSHRs          = 1;     // dcache.nMMIOs
constexpr int nSDQ              = 17;    // dcache.nSDQ
constexpr int nRPQ              = 16;    // dcache.nRPQ
constexpr int nRespQ            = 4;     // MSHR file respq entries
constexpr int rowBits           = 64;   // dcache.rowBits
constexpr int beatBits          = 64;   // systemBusWidthBits (TileLink beat)
constexpr int cacheBlockBytes   = 64;
constexpr int coreDataBits      = 64;    // xLen
constexpr int coreMaxAddrBits   = 40;
constexpr int paddrBits         = 37;    // TileLink address width
constexpr int lrscCycles        = 80;
constexpr int lrscBackoff       = 3;
constexpr bool enablePrefetching = false;
constexpr int maxBrCount        = 12;    // br_mask width

constexpr int log2c(long v) { return v <= 1 ? 0 : 1 + log2c((v + 1) / 2); }
constexpr int blockOffBits   = log2c(cacheBlockBytes);
constexpr int idxBits        = log2c(nSets);
constexpr int untagBits      = blockOffBits + idxBits;
constexpr int tagBits        = paddrBits - untagBits;
constexpr int rowBytes       = rowBits / 8;
constexpr int rowOffBits     = log2c(rowBytes);
constexpr int rowWords       = rowBits / coreDataBits;
constexpr int wordBytes      = coreDataBits / 8;
constexpr int wordOffBits    = log2c(wordBytes);
constexpr int refillCycles   = cacheBlockBytes / rowBytes;
constexpr int beatBytes      = beatBits / 8;
constexpr int cacheDataBeats = cacheBlockBytes / beatBytes;
constexpr int nLBEntries     = nMSHRs;
constexpr int wbSource       = nMSHRs;        // writeback unit TL source id
constexpr int mmioSource     = nMSHRs + 1;    // first IOMSHR TL source id
static_assert(rowBits == beatBits, "refill path assumes one row per TL beat");
static_assert(nIOMSHRs == 1, "single IOMSHR modelled");
}
