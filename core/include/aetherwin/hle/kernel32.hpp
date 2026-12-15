#pragma once

#include <atomic>
#include <cstdint>

namespace aetherwin {

class Emulator;

namespace hle {

struct SyncEvent {
    std::atomic<bool> signaled{false};
    bool manual_reset = false;
};

struct SyncMutex {
    bool owned = false;
};

void RegisterKernel32(Emulator& emu);

}  // namespace hle
}  // namespace aetherwin
