#pragma once
// Configuration of this LSU instance (BOOM / rocket parameters).  Every size, lane count and index width
// the model uses is taken or derived from this block; converting to another configuration should be an
// edit of the constants below.
#include <cstddef>
#include <cstdint>

namespace lsu {

// ---- BOOM core parameters ----
constexpr int coreWidth      = 4;    // decodeWidth: dispatch / commit lanes
constexpr int memWidth       = 2;    // issueParams(IQT_MEM).issueWidth: LSU pipes
constexpr int numLdqEntries  = 32;
constexpr int numStqEntries  = 32;
constexpr int numRobEntries  = 128;
constexpr int maxBrCount     = 20;
constexpr bool enableFastLoadUse = true;

// ---- dcache TLB (rocket TLBConfig(nTLBSets, nTLBWays), nSectors / nSuperpageEntries defaults) ----
constexpr int nTLBSets             = 1;
constexpr int nTLBWays             = 32;
constexpr int nTLBSectors          = 4;
constexpr int nTLBSuperpageEntries = 4;
constexpr int nPMPs                = 8;

// ---- derived ----
constexpr int log2Ceil(int n) { int r = 0; while ((1 << r) < n) ++r; return r; }
constexpr int ldqAddrSz = log2Ceil(numLdqEntries);
constexpr int stqAddrSz = log2Ceil(numStqEntries);
constexpr int robAddrSz = log2Ceil(numRobEntries);
constexpr int nTLBSectoredEntries = nTLBSets * nTLBWays / nTLBSectors;
static_assert(numLdqEntries <= 64 && numStqEntries <= 64, "queue masks are 64-bit");
static_assert(maxBrCount <= 64, "branch masks are 64-bit");
static_assert(memWidth >= 1 && memWidth <= 2, "the Chisel LSU requires memWidth <= 2");

}  // namespace lsu
