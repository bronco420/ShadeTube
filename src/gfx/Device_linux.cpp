#include "gfx/Device.h"

#include "core/Log.h"

#ifndef _WIN32
#include <malloc.h>
#endif

namespace st::gfx {

// Linux draws with cairo's image backend on the CPU: there is no device to create, lose or recreate. What stays is the
// release hooks: when the window has been hidden for a while (App's idle release) the holders of baked pictures
// (artwork, icon masks, blurred backdrops) drop them as on Windows, and the heap goes back to the system.

Device& Device::get() {
    static Device instance;
    return instance;
}

void Device::init() {}

void Device::release() {
    for (size_t i = 0; i < releaseHooks_.size(); ++i) releaseHooks_[i].second();
    trim();
    ST_LOG_INFO("gfx", "baked pictures released (idle)");
}

void Device::trim() {
#ifdef _WIN32
    _heapmin();   // hands freed pages back to the system (Windows XP)
#else
    malloc_trim(0);
#endif
}

int Device::addReleaseHook(std::function<void()> hook) {
    releaseHooks_.emplace_back(++nextHook_, std::move(hook));
    return nextHook_;
}

void Device::removeReleaseHook(int token) {
    std::erase_if(releaseHooks_, [token](const auto& h) { return h.first == token; });
}

void Device::shutdown() { releaseHooks_.clear(); }

} // namespace st::gfx
