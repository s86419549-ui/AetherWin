#pragma once

#include <mutex>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class AVAudioBackend : public IAudioBackend {
public:
    AVAudioBackend();
    ~AVAudioBackend() override;

    bool Init(uint32_t sample_rate, uint16_t channels) override;
    void SubmitMixedPCM(const int16_t* samples, size_t frame_count) override;
    void SetMixerCallback(AudioMixerCallback fn) override;
    void Shutdown() override;

    void PullSamples(float *left_out, float *right_out, size_t frame_count);

private:
    struct Impl;
    Impl *impl_ = nullptr;
    std::mutex mu_;
    AudioMixerCallback mixer_cb_;
    std::vector<int16_t> pull_scratch_;
    uint32_t sample_rate_ = 44100;
    uint16_t channels_ = 2;
    bool initialized_ = false;
};

}  // namespace aetherwin
