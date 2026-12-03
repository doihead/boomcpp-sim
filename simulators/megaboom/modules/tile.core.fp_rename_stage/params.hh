#pragma once
// Configuration constants for RenameStage_1 (fp rename). Edit this block for another BOOM configuration.
namespace fp_rename_params {
constexpr int decodeWidth        = 4;    // coreWidth == plWidth
constexpr int numFpPhysRegisters = 128;  // numPregs
constexpr int numLregs           = 32;   // fp logical registers
constexpr int maxBrCount         = 20;   // branch snapshots

constexpr int log2up(int x) { int b = 0; while ((1 << b) < x) b++; return b; }
constexpr int plWidth  = decodeWidth;
constexpr int numPregs = numFpPhysRegisters;
constexpr int pregSz   = log2up(numPregs);
constexpr int brTagSz  = log2up(maxBrCount);
constexpr int nBrTags  = 1 << brTagSz;  // addressable tag space (snapshot arrays sized to it; extras stay 0)
static_assert(numPregs <= 128, "free list / busy table masks are 128-bit");
}
