#pragma once

#include <cstddef>
#include <cstdint>

namespace aetherwin {

class Emulator;

namespace hle {
void RegisterDirectSound(Emulator& emu);
void PumpDirectSoundFrame(Emulator& emu, size_t frame_count);
uint32_t GetActiveAudioBufferCount(Emulator& emu);

float VolumeMillibelsToGain(int32_t volume_mb);
void ComputePanGains(int32_t pan_mb, float& out_left, float& out_right);
void ApplyStereoPeakLimiter(float& l, float& r, float& limiter_gain, uint32_t sample_rate);
float ApplySoftClip(float x, bool& clipped);
}  // namespace hle

}  // namespace aetherwin
