#pragma once
// RenameStage configuration (MegaBoomV3, integer rename). Every size in model.hh derives from these.
namespace rs_params {
constexpr int coreWidth           = 4;    // plWidth (decodeWidth)
constexpr int numIntPhysRegisters = 128;  // numPhysRegs
constexpr int maxBrCount          = 20;
constexpr int numLregs            = 32;   // RenameMapTable numLregs
constexpr int numWbPorts          = 10;   // int wakeup ports (io_wakeups_*)
}
