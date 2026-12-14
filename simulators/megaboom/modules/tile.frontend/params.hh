// Configuration constants of the BoomFrontend instance (one place; everything else is derived).
#pragma once

namespace fe {
namespace cfg {
// ---- BOOM core / frontend parameters (Chisel names)
constexpr int fetchWidth            = 8;    // 16-bit slots per fetch packet
constexpr int coreWidth             = 4;    // decodeWidth: fetch-buffer dequeue lanes
constexpr int numFetchBufferEntries = 32;
constexpr int ftqEntries            = 40;   // ftqSz
constexpr int nRasEntries           = 32;
#if defined(BOOMCPP_GLOBAL_HISTORY_LENGTH)
constexpr int globalHistoryLength   = BOOMCPP_GLOBAL_HISTORY_LENGTH;   // set by the build (run_soc_rtlbpd: the bank RTL's io_f1_ghist width)
#elif defined(BOOMCPP_SWBPD)
constexpr int globalHistoryLength   = 32;   // SwBPDMegaBoomV3Config (WithSWBPD); predictor: modules/tile.frontend.swbpd
#else
constexpr int globalHistoryLength   = 64;
#endif
constexpr int vaddrBitsExtended     = 40;
constexpr int paddrBits             = 37;
// ---- ICache
constexpr int icache_nSets          = 64;
constexpr int icache_nWays          = 8;
constexpr int icache_rowBits        = 128;
constexpr int icache_blockBytes     = 64;
constexpr int icache_fetchBytes     = 16;
// ---- PMP entries / ITLB request
constexpr int nPMPs                 = 8;
}  // namespace cfg

constexpr int clog2(long long n) { int r = 0; while ((1ll << r) < n) r++; return r; }

// derived (HasBoomFrontendParameters)
constexpr int FW          = cfg::fetchWidth;
constexpr int CW          = cfg::coreWidth;
constexpr int fetchBytes  = FW * 2;
constexpr int NBANKS      = fetchBytes <= 8 ? 1 : 2;
constexpr int bankBytes   = fetchBytes / NBANKS;
constexpr int BW          = FW / NBANKS;                 // bankWidth (predictor bank ways)
constexpr int blockBytes  = cfg::icache_blockBytes;
constexpr int numChunks   = blockBytes / bankBytes;
constexpr int LG_BANK     = clog2(bankBytes);
constexpr int LG_FETCH    = clog2(fetchBytes);           // fetchIdx shift, TLB/PMP lgMaxSize
constexpr int LG_BLOCK    = clog2(blockBytes);
constexpr int FW_LG       = clog2(FW);                   // cfi_idx width
constexpr int BW_LG       = clog2(BW);
constexpr int IDXW        = cfg::vaddrBitsExtended - LG_FETCH;   // predictor bank index width
constexpr int FTQ_N       = cfg::ftqEntries;
constexpr int FTQ_W       = clog2(FTQ_N);
constexpr int RAS_N       = cfg::nRasEntries;
constexpr int FB_N        = cfg::numFetchBufferEntries;
constexpr int FB_ROWS     = FB_N / CW;
// icache
constexpr int IC_SETS     = cfg::icache_nSets;
constexpr int IC_WAYS     = cfg::icache_nWays;
constexpr int IC_WAYS_LG  = clog2(IC_WAYS);
constexpr int IC_ROWBYTES = cfg::icache_rowBits / 8;
constexpr int IC_REFILL   = blockBytes / IC_ROWBYTES;    // refill beats per block
constexpr int IC_UNTAG    = clog2(IC_SETS) + LG_BLOCK;   // untagged bits
constexpr int IC_TAGW     = cfg::paddrBits - IC_UNTAG;
constexpr int IC_BANKS    = NBANKS;                      // data banks (64-bit each when banked)
constexpr int IC_ROWS     = IC_SETS * IC_REFILL;         // rows per data array
static_assert(FW <= 8 && FB_N <= 64 && IC_SETS <= 64, "mask widths");
}  // namespace fe
