#pragma once

// On macOS, system frameworks (Metal above all) hand out "autoreleased"
// objects that are only freed when the enclosing autorelease pool is drained.
// A Cocoa application gets one per event-loop turn for free; a program with
// its own loop does not, and then every frame's drawable and command buffer
// stays in memory for good: gigabytes within minutes, which macOS then pushes
// to disk as swap. Put an AutoreleasePool at the top of every loop iteration
// that touches the GPU or the window system. It does nothing elsewhere.

#ifdef __APPLE__
#include <cstdlib>

extern "C" {
void* objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void* pool);
}
#endif

namespace tbr {

class AutoreleasePool {
public:
#ifdef __APPLE__
    AutoreleasePool() : pool_(enabled() ? objc_autoreleasePoolPush() : nullptr) {}
    ~AutoreleasePool() {
        if (pool_) objc_autoreleasePoolPop(pool_);
    }
#else
    AutoreleasePool() {}
    ~AutoreleasePool() {}
#endif
    AutoreleasePool(const AutoreleasePool&) = delete;
    AutoreleasePool& operator=(const AutoreleasePool&) = delete;

private:
#ifdef __APPLE__
    // The memory check in CI turns the pools off once, to prove that it would
    // notice the leak they prevent. Never set this otherwise.
    static bool enabled() {
        static const bool on = std::getenv("TBR_TEST_WITHOUT_AUTORELEASE_POOLS") == nullptr;
        return on;
    }
    void* pool_;
#endif
};

}  // namespace tbr
