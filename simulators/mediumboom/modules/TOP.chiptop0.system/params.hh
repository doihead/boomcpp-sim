#pragma once
#include <cstdint>
// DigitalTop glue configuration (Chisel parameters); everything in the model derives from these.
// A conversion to another configuration should be an edit of this block.
namespace dtop_cfg {
constexpr int systemBusWidthBits = 64;                   // sbus (tile <-> L2 inner side)
constexpr int cbusWidthBits = 64, fbusWidthBits = 64, mbusWidthBits = 64;
constexpr int decodeWidth = 2;                           // retire trace lanes (coreWidth)
constexpr int nTileSourceIds = 8;                        // tile master endSourceId padded to 2^k (dcache MSHRs + mmio + icache; tile source width 3)
constexpr int nFbusSourceIds = 32;                       // fbus client source-id space
constexpr int nL2OuterSourceIds = 8;                     // InclusiveCache outer A source space (TLCacheCork doubles it)
constexpr int memAxiIdBits = 4;                          // mem_axi4 id width
constexpr int nL2PerfCounters = 18;

constexpr int lg2(int x) { return x <= 1 ? 0 : 1 + lg2(x / 2); }
constexpr int LG_SBUS = lg2(systemBusWidthBits / 8), LG_CBUS = lg2(cbusWidthBits / 8);
constexpr int LG_FBUS = lg2(fbusWidthBits / 8), LG_MBUS = lg2(mbusWidthBits / 8);
constexpr int SBUS_WORDS = (systemBusWidthBits + 63) / 64;
constexpr int coreWidth = decodeWidth;
constexpr int tileSources = nTileSourceIds;
constexpr int fbusSources = nFbusSourceIds;
constexpr int corkSources = 2 * nL2OuterSourceIds;      // TLToAXI4 TL id space
// TLXbar.mapInputIds: ranges assigned largest first (ties: port order, tile = port 0)
constexpr uint32_t TILE_SRC_BASE = tileSources >= fbusSources ? 0 : fbusSources;
constexpr uint32_t FBUS_SRC_BASE = tileSources >= fbusSources ? tileSources : 0;
}
