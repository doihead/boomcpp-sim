#pragma once
// NBDTLB configuration constants (one place). Named after the Chisel parameters.
namespace nbdtlb {
constexpr int memWidth = 2;            // issue.mem width (lanes)
constexpr int nTLBSets = 1;            // dcache.nTLBSets
constexpr int nTLBWays = 32;           // dcache.nTLBWays
constexpr int nSectors = 4;            // TLBConfig.nSectors
constexpr int nSuperpageEntries = 4;   // TLBConfig.nSuperpageEntries
constexpr int nPMPs = 8;
constexpr int pgLevels = 3, pgLevelBits = 9, pgIdxBits = 12;
constexpr int vpnBits = 27, ppnBits = 25, paddrBits = 37;
// derived
constexpr int nSectoredEntries = (nTLBSets * nTLBWays) / nSectors;
constexpr int nSpecial = 1;  // !pageGranularityPMPs
constexpr int nOrdinary = nSectoredEntries + nSuperpageEntries;
constexpr int nEntries = nOrdinary + nSpecial;  // real_hits width
constexpr int log2c(int n) { int l = 0; while ((1 << l) < n) l++; return l; }
constexpr int sectorBits = log2c(nSectors);
}  // namespace nbdtlb
