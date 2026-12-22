#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

struct HeadlessTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct VibrationEvent {
    uint32_t index = 0;
    float left_motor = 0.0f;
    float right_motor = 0.0f;
};

class HeadlessRenderBackend : public IRenderBackend {
public:
    bool Init(uint32_t width, uint32_t height) override;
    void PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height) override;

    TextureHandle CreateTexture(uint32_t width, uint32_t height) override;
    void UpdateTexture(TextureHandle handle, const uint8_t* rgba, uint32_t width, uint32_t height) override;
    void DestroyTexture(TextureHandle handle) override;

    void BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) override;
    void SubmitClear(const D3DClearCommand& cmd) override;
    void SubmitSetRenderTarget(const D3DSetRenderTargetCommand& cmd) override;
    void SubmitStretchRect(const D3DStretchRectCommand& cmd) override;
    void SubmitDrawCommand(const D3DDrawCommand& cmd) override;
    void EndFrameAndPresent() override;
    RenderFrameStats GetLastFrameStats() const override;

    uint32_t Width() const noexcept { return width_; }
    uint32_t Height() const noexcept { return height_; }
    uint32_t FramebufferPresentCount() const noexcept { return fb_present_count_; }
    uint32_t PresentCount() const noexcept { return present_count_; }
    uint32_t TotalDrawCount() const noexcept { return static_cast<uint32_t>(draw_commands_.size()); }
    uint32_t LastBeginClearFlags() const noexcept { return last_begin_clear_flags_; }
    uint32_t LastBeginClearArgb() const noexcept { return last_begin_clear_argb_; }
    float LastBeginClearZ() const noexcept { return last_begin_clear_z_; }
    const std::vector<uint8_t>& LastFramebuffer() const noexcept { return last_framebuffer_; }
    const std::vector<std::vector<uint8_t>>& FramebufferHistory() const noexcept { return fb_history_; }
    const std::vector<D3DClearCommand>& ClearCommands() const noexcept { return clear_commands_; }
    const std::vector<D3DSetRenderTargetCommand>& SetRenderTargetCommands() const noexcept { return set_rt_commands_; }
    const std::vector<D3DStretchRectCommand>& StretchRectCommands() const noexcept { return stretch_rect_commands_; }
    const std::vector<D3DDrawCommand>& DrawCommands() const noexcept { return draw_commands_; }
    const std::unordered_map<TextureHandle, HeadlessTexture>& Textures() const noexcept { return textures_; }
    const std::vector<uint32_t>& BeginClearFlagsHistory() const noexcept { return begin_clear_flags_history_; }

    bool GetFramebufferPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;
    bool GetHistoryFramebufferPixel(size_t frame_index, uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;
    bool GetPersistentPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;
    uint32_t TextureUpdateCount(TextureHandle handle) const;
    void ResetStats();

private:
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t fb_present_count_ = 0;
    uint32_t present_count_ = 0;
    uint32_t next_tex_handle_ = 1;
    uint32_t last_begin_clear_flags_ = 0;
    uint32_t last_begin_clear_argb_ = 0xFF000000U;
    float last_begin_clear_z_ = 1.0f;
    uint32_t frame_clear_ops_ = 0;
    uint32_t frame_draw_ops_ = 0;
    uint32_t frame_vertex_count_ = 0;
    uint32_t frame_render_pass_count_ = 1;
    TextureHandle active_rt_ = 0;
    RenderFrameStats last_frame_stats_{};
    std::vector<uint8_t> last_framebuffer_;
    std::vector<uint8_t> persistent_color_fb_;
    std::vector<uint32_t> begin_clear_flags_history_;
    std::vector<std::vector<uint8_t>> fb_history_;
    std::vector<D3DClearCommand> clear_commands_;
    std::vector<D3DSetRenderTargetCommand> set_rt_commands_;
    std::vector<D3DStretchRectCommand> stretch_rect_commands_;
    std::vector<D3DDrawCommand> draw_commands_;
    std::unordered_map<TextureHandle, HeadlessTexture> textures_;
    std::unordered_map<TextureHandle, uint32_t> texture_update_counts_;
};

class HeadlessAudioBackend : public IAudioBackend {
public:
    bool Init(uint32_t sample_rate, uint16_t channels) override;
    void SubmitMixedPCM(const int16_t* samples, size_t frame_count) override;
    void SetMixerCallback(AudioMixerCallback fn) override;
    void Shutdown() override;

    void PumpFrames(size_t frame_count);

    uint32_t SampleRate() const noexcept { return sample_rate_; }
    uint16_t Channels() const noexcept { return channels_; }
    size_t TotalSubmittedFrames() const noexcept { return total_frames_; }
    bool HasNonZeroSamples() const noexcept { return has_non_zero_; }
    const std::vector<int16_t>& CapturedPCM() const noexcept { return captured_pcm_; }

private:
    uint32_t sample_rate_ = 44100;
    uint16_t channels_ = 2;
    size_t total_frames_ = 0;
    bool has_non_zero_ = false;
    std::vector<int16_t> captured_pcm_;
    AudioMixerCallback mixer_callback_;
};

class HeadlessInputBackend : public IInputBackend {
public:
    HeadlessInputBackend();

    void Poll() override;
    void GetKeyboardState(uint8_t dik_keys[256]) override;
    void GetMouseState(MouseState& out) override;
    uint32_t GetGamepadCount() override;
    bool GetGamepadState(uint32_t index, GamepadState& out) override;
    void SetVibration(uint32_t index, float left_motor, float right_motor) override;

    void SetKey(uint8_t dik_code, bool pressed);
    void ClearKeys();
    void SetMouseState(const MouseState& state);
    void SetGamepadCount(uint32_t count);
    void SetGamepadState(uint32_t index, const GamepadState& state);
    void SetPollCallback(std::function<void(uint32_t poll_index, HeadlessInputBackend&)> cb);

    uint32_t PollCount() const noexcept { return poll_count_; }
    const std::vector<VibrationEvent>& VibrationHistory() const noexcept { return vibration_history_; }

private:
    std::array<uint8_t, 256> dik_keys_{};
    MouseState mouse_{};
    uint32_t gamepad_count_ = 1;
    std::array<GamepadState, 4> gamepads_{};
    uint32_t poll_count_ = 0;
    std::vector<VibrationEvent> vibration_history_;
    std::function<void(uint32_t, HeadlessInputBackend&)> poll_cb_;
};

}  // namespace aetherwin
