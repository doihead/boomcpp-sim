#pragma once
// Configuration constants of the mem issue unit (BOOM IssueParams for the mem queue
// and the core parameters it is elaborated with).  Edit only this block when
// converting to another configuration.
namespace iuc1 {
constexpr int numEntries      = 12;  // issueParams(mem).numEntries
constexpr int dispatchWidth   = 2;   // issueParams(mem).dispatchWidth
constexpr int issueWidth      = 1;   // issueParams(mem).issueWidth
constexpr int numWakeupPorts  = 5;  // io.wakeup_ports
constexpr int memWidth        = 1;   // io.spec_ld_wakeup lanes
constexpr int maxBrCount      = 12;  // br_mask width
}
