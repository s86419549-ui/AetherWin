#pragma once

#include <cstddef>
#include <cstdint>

namespace aetherwin {

class Emulator;

namespace hle {
void RegisterDirectSound(Emulator& emu);
void PumpDirectSoundFrame(Emulator& emu, size_t frame_count);
}  // namespace hle

}  // namespace aetherwin
