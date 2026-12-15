#pragma once

namespace aetherwin {

class Emulator;

namespace hle {
void RegisterWinmm(Emulator& emu);
void StepMultimediaTimers(Emulator& emu);
}  // namespace hle

}  // namespace aetherwin
