#include "core/ProcessPriority.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif

namespace tbr {

void lowerProcessPriority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    // Every thread of the process: FFmpeg's and the encoder's workers start later and inherit it.
    (void)setpriority(PRIO_PROCESS, 0, 10);
#endif
}

}  // namespace tbr
