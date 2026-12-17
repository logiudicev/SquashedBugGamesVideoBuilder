// Lets a long background job (an export) give way to the program the person
// is using, so the editor's preview stays smooth while it runs.
#pragma once

namespace tbr {

/// Lowers this process's CPU priority (below normal on Windows, nice 10
/// elsewhere). Harmless if the system refuses.
void lowerProcessPriority();

}  // namespace tbr
