#import "AVAudioBackend.h"

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aetherwin {

namespace {
constexpr size_t kMaxScratchFrames = 4096;
}  // namespace

struct AVAudioBackend::Impl {
    AVAudioEngine *engine = nil;
    AVAudioSourceNode *sourceNode = nil;
    id interruptionObserver = nil;
    id configChangeObserver = nil;
};

AVAudioBackend::AVAudioBackend() : impl_(new Impl()) {
    float_scratch_.assign(kMaxScratchFrames * 2, 0.0f);
    pull_scratch_.assign(kMaxScratchFrames * 2, 0);
}

AVAudioBackend::~AVAudioBackend() {
    Shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool AVAudioBackend::Init(uint32_t sample_rate, uint16_t channels) {
    std::lock_guard<std::mutex> lock(mu_);
    if (initialized_) return true;

    sample_rate_ = sample_rate ? sample_rate : 44100;
    channels_ = channels ? channels : 2;

    AVAudioSession *session = [AVAudioSession sharedInstance];
    NSError *err = nil;
    [session setCategory:AVAudioSessionCategoryPlayback
             withOptions:AVAudioSessionCategoryOptionMixWithOthers
                   error:&err];
    [session setPreferredIOBufferDuration:0.008 error:&err];
    [session setActive:YES error:&err];

    impl_->engine = [[AVAudioEngine alloc] init];
    AVAudioFormat *outFmt = [impl_->engine.outputNode outputFormatForBus:0];
    double hwRate = (outFmt && outFmt.sampleRate >= 8000.0) ? outFmt.sampleRate : session.sampleRate;
    if (hwRate < 8000.0) {
        hwRate = static_cast<double>(sample_rate_);
    }
    uint32_t resolvedRate = static_cast<uint32_t>(std::lround(hwRate));
    hw_sample_rate_.store(resolvedRate, std::memory_order_release);

    AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:hwRate
                                                                        channels:channels_];

    AVAudioBackend *self_ptr = this;
    impl_->sourceNode = [[AVAudioSourceNode alloc] initWithFormat:fmt
                                                      renderBlock:^OSStatus(BOOL *isSilence,
                                                                            const AudioTimeStamp *timestamp,
                                                                            AVAudioFrameCount frameCount,
                                                                            AudioBufferList *outputData) {
        (void)timestamp;
        if (!outputData || outputData->mNumberBuffers == 0) return noErr;
        float *left = static_cast<float *>(outputData->mBuffers[0].mData);
        float *right = (outputData->mNumberBuffers > 1)
                           ? static_cast<float *>(outputData->mBuffers[1].mData)
                           : left;
        self_ptr->PullSamples(left, right, static_cast<size_t>(frameCount));
        *isSilence = NO;
        return noErr;
    }];

    [impl_->engine attachNode:impl_->sourceNode];
    [impl_->engine connect:impl_->sourceNode to:impl_->engine.mainMixerNode format:fmt];
    [impl_->engine startAndReturnError:&err];
    initialized_ = (err == nil);

    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    impl_->interruptionObserver = [nc addObserverForName:AVAudioSessionInterruptionNotification
                                                  object:session
                                                   queue:nil
                                              usingBlock:^(NSNotification *note) {
        NSNumber *typeNum = note.userInfo[AVAudioSessionInterruptionTypeKey];
        if (typeNum && typeNum.unsignedIntegerValue == AVAudioSessionInterruptionTypeEnded) {
            self_ptr->HandleAudioSessionEvent(true);
        }
    }];
    impl_->configChangeObserver = [nc addObserverForName:AVAudioEngineConfigurationChangeNotification
                                                  object:impl_->engine
                                                   queue:nil
                                              usingBlock:^(NSNotification *) {
        self_ptr->HandleAudioSessionEvent(true);
    }];

    return initialized_;
}

void AVAudioBackend::HandleAudioSessionEvent(bool restart_engine) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!initialized_ || !impl_ || !impl_->engine) return;
    if (restart_engine && !impl_->engine.isRunning) {
        NSError *err = nil;
        [[AVAudioSession sharedInstance] setActive:YES error:&err];
        [impl_->engine startAndReturnError:&err];
    }
}

void AVAudioBackend::SubmitMixedPCM(const int16_t* /*samples*/, size_t /*frame_count*/) {
    // Pull-based via AVAudioSourceNode render callback.
}

void AVAudioBackend::SetMixerCallback(AudioMixerCallback fn) {
    std::lock_guard<std::mutex> lock(cb_mu_);
    mixer_cb_ = std::move(fn);
}

void AVAudioBackend::SetFloatMixerCallback(AudioFloatMixerCallback fn) {
    std::lock_guard<std::mutex> lock(cb_mu_);
    float_mixer_cb_ = std::move(fn);
}

void AVAudioBackend::PullSamples(float *left_out, float *right_out, size_t frame_count) {
    if (!left_out || frame_count == 0) return;

    std::unique_lock<std::mutex> lock(cb_mu_, std::try_to_lock);
    if (!lock.owns_lock() || (!float_mixer_cb_ && !mixer_cb_)) {
        if (!lock.owns_lock()) {
            underrun_count_.fetch_add(1, std::memory_order_relaxed);
        }
        std::memset(left_out, 0, frame_count * sizeof(float));
        if (right_out && right_out != left_out) {
            std::memset(right_out, 0, frame_count * sizeof(float));
        }
        return;
    }

    const uint32_t out_rate = hw_sample_rate_.load(std::memory_order_acquire);
    size_t offset = 0;
    while (offset < frame_count) {
        const size_t chunk = std::min(kMaxScratchFrames, frame_count - offset);
        if (float_mixer_cb_) {
            float_mixer_cb_(float_scratch_.data(), chunk, out_rate);
            for (size_t i = 0; i < chunk; ++i) {
                float l = float_scratch_[i * 2 + 0];
                float r = float_scratch_[i * 2 + 1];
                left_out[offset + i] = l;
                if (right_out && right_out != left_out) {
                    right_out[offset + i] = r;
                }
            }
        } else {
            mixer_cb_(pull_scratch_.data(), chunk);
            for (size_t i = 0; i < chunk; ++i) {
                float l = static_cast<float>(pull_scratch_[i * 2 + 0]) / 32768.0f;
                float r = static_cast<float>(pull_scratch_[i * 2 + 1]) / 32768.0f;
                left_out[offset + i] = l;
                if (right_out && right_out != left_out) {
                    right_out[offset + i] = r;
                }
            }
        }
        offset += chunk;
    }
}

void AVAudioBackend::Shutdown() {
    std::lock_guard<std::mutex> lock(mu_);
    if (impl_) {
        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        if (impl_->interruptionObserver) {
            [nc removeObserver:impl_->interruptionObserver];
            impl_->interruptionObserver = nil;
        }
        if (impl_->configChangeObserver) {
            [nc removeObserver:impl_->configChangeObserver];
            impl_->configChangeObserver = nil;
        }
        if (impl_->engine) {
            [impl_->engine stop];
            impl_->sourceNode = nil;
            impl_->engine = nil;
        }
    }
    initialized_ = false;
}

}  // namespace aetherwin
