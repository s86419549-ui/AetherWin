#pragma once

#include <atomic>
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
    void SetFloatMixerCallback(AudioFloatMixerCallback fn) override;
    bool IsRealtimePull() const override { return true; }
    uint32_t OutputSampleRate() const override { return hw_sample_rate_.load(std::memory_order_acquire); }
    uint64_t UnderrunCount() const override { return underrun_count_.load(std::memory_order_relaxed); }
    void Shutdown() override;

    void PullSamples(float *left_out, float *right_out, size_t frame_count);
    void HandleAudioSessionEvent(bool restart_engine);

private:
    struct Impl;
    Impl *impl_ = nullptr;
    std::mutex mu_;
    std::mutex cb_mu_;
    AudioMixerCallback mixer_cb_;
    AudioFloatMixerCallback float_mixer_cb_;
    std::vector<float> float_scratch_;
    std::vector<int16_t> pull_scratch_;
    uint32_t sample_rate_ = 44100;
    uint16_t channels_ = 2;
    std::atomic<uint32_t> hw_sample_rate_{44100};
    std::atomic<uint64_t> underrun_count_{0};
    bool initialized_ = false;
};

}  // namespace aetherwin
