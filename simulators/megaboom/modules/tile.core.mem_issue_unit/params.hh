#pragma once
// Configuration constants of the mem issue unit (BOOM IssueParams for the mem queue
// and the core parameters it is elaborated with).  Edit only this block when
// converting to another configuration.
namespace iuc1 {
constexpr int numEntries      = 24;  // issueParams(mem).numEntries
constexpr int dispatchWidth   = 4;   // issueParams(mem).dispatchWidth
constexpr int issueWidth      = 2;   // issueParams(mem).issueWidth
constexpr int numWakeupPorts  = 10;  // io.wakeup_ports
constexpr int memWidth        = 2;   // io.spec_ld_wakeup lanes
constexpr int maxBrCount      = 20;  // br_mask width
}
