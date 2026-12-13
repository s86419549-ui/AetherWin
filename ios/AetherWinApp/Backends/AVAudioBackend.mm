#import "AVAudioBackend.h"

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <cstring>

namespace aetherwin {

struct AVAudioBackend::Impl {
    AVAudioEngine *engine = nil;
    AVAudioSourceNode *sourceNode = nil;
};

AVAudioBackend::AVAudioBackend() : impl_(new Impl()) {}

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
    [session setPreferredIOBufferDuration:0.012 error:&err];
    [session setActive:YES error:&err];

    impl_->engine = [[AVAudioEngine alloc] init];
    AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sample_rate_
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
    return initialized_;
}

void AVAudioBackend::SubmitMixedPCM(const int16_t* /*samples*/, size_t /*frame_count*/) {
    // Pull-based via AVAudioSourceNode render callback when mixer callback is registered.
}

void AVAudioBackend::SetMixerCallback(AudioMixerCallback fn) {
    std::lock_guard<std::mutex> lock(mu_);
    mixer_cb_ = std::move(fn);
}

void AVAudioBackend::PullSamples(float *left_out, float *right_out, size_t frame_count) {
    AudioMixerCallback cb;
    {
        std::lock_guard<std::mutex> lock(mu_);
        cb = mixer_cb_;
    }
    if (!cb || frame_count == 0) {
        std::memset(left_out, 0, frame_count * sizeof(float));
        if (right_out != left_out) std::memset(right_out, 0, frame_count * sizeof(float));
        return;
    }

    if (pull_scratch_.size() < frame_count * 2) {
        pull_scratch_.resize(frame_count * 2);
    }
    cb(pull_scratch_.data(), frame_count);

    for (size_t i = 0; i < frame_count; ++i) {
        left_out[i] = static_cast<float>(pull_scratch_[i * 2 + 0]) / 32768.0f;
        if (right_out != left_out) {
            right_out[i] = static_cast<float>(pull_scratch_[i * 2 + 1]) / 32768.0f;
        }
    }
}

void AVAudioBackend::Shutdown() {
    if (impl_ && impl_->engine) {
        [impl_->engine stop];
        impl_->sourceNode = nil;
        impl_->engine = nil;
    }
    initialized_ = false;
}

}  // namespace aetherwin
