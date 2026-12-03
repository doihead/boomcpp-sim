#pragma once
// RenameStage configuration (integer rename). Every size in model.hh derives from these.
namespace rs_params {
constexpr int coreWidth           = 2;    // plWidth (decodeWidth)
constexpr int numIntPhysRegisters = 80;   // numPhysRegs
constexpr int maxBrCount          = 12;
constexpr int numLregs            = 32;   // RenameMapTable numLregs
constexpr int numWbPorts          = 5;    // int wakeup ports (io_wakeups_*)
}
