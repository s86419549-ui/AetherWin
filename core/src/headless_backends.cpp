#include "aetherwin/headless_backends.hpp"

#include <algorithm>
#include <cstring>

namespace aetherwin {

bool HeadlessRenderBackend::Init(uint32_t width, uint32_t height) {
    width_ = width;
    height_ = height;
    last_framebuffer_.assign(static_cast<size_t>(width) * height * 4, 0);
    persistent_color_fb_.assign(static_cast<size_t>(width) * height * 4, 0);
    begin_clear_flags_history_.clear();
    return true;
}

void HeadlessRenderBackend::PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height) {
    width_ = width;
    height_ = height;
    size_t byte_count = static_cast<size_t>(width) * height * 4;
    last_framebuffer_.resize(byte_count);
    if (rgba && byte_count > 0) {
        std::memcpy(last_framebuffer_.data(), rgba, byte_count);
    }
    fb_history_.push_back(last_framebuffer_);
    ++fb_present_count_;
    ++present_count_;
}

TextureHandle HeadlessRenderBackend::CreateTexture(uint32_t width, uint32_t height) {
    TextureHandle h = next_tex_handle_++;
    textures_[h] = HeadlessTexture{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4, 0)};
    return h;
}

void HeadlessRenderBackend::UpdateTexture(TextureHandle handle, const uint8_t* rgba, uint32_t width, uint32_t height) {
    auto it = textures_.find(handle);
    if (it == textures_.end()) {
        return;
    }
    it->second.width = width;
    it->second.height = height;
    size_t byte_count = static_cast<size_t>(width) * height * 4;
    it->second.rgba.resize(byte_count);
    if (rgba && byte_count > 0) {
        std::memcpy(it->second.rgba.data(), rgba, byte_count);
    }
    ++texture_update_counts_[handle];
}

void HeadlessRenderBackend::DestroyTexture(TextureHandle handle) {
    textures_.erase(handle);
    texture_update_counts_.erase(handle);
}

void HeadlessRenderBackend::BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) {
    last_begin_clear_flags_ = clear_flags;
    last_begin_clear_argb_ = clear_argb;
    last_begin_clear_z_ = clear_z;
    begin_clear_flags_history_.push_back(clear_flags);
    if ((clear_flags & 1U) != 0 && persistent_color_fb_.size() == static_cast<size_t>(width_) * height_ * 4) {
        const uint8_t cr = static_cast<uint8_t>((clear_argb >> 16) & 0xFFU);
        const uint8_t cg = static_cast<uint8_t>((clear_argb >> 8) & 0xFFU);
        const uint8_t cb = static_cast<uint8_t>(clear_argb & 0xFFU);
        const uint8_t ca = static_cast<uint8_t>((clear_argb >> 24) & 0xFFU);
        for (size_t i = 0; i < persistent_color_fb_.size(); i += 4) {
            persistent_color_fb_[i + 0] = cr;
            persistent_color_fb_[i + 1] = cg;
            persistent_color_fb_[i + 2] = cb;
            persistent_color_fb_[i + 3] = ca;
        }
    }
}

void HeadlessRenderBackend::SubmitClear(const D3DClearCommand& cmd) {
    clear_commands_.push_back(cmd);
    ++frame_clear_ops_;
    if (active_rt_ == 0 && (cmd.flags & 1U) != 0 &&
        persistent_color_fb_.size() == static_cast<size_t>(width_) * height_ * 4) {
        const uint8_t cr = static_cast<uint8_t>((cmd.argb >> 16) & 0xFFU);
        const uint8_t cg = static_cast<uint8_t>((cmd.argb >> 8) & 0xFFU);
        const uint8_t cb = static_cast<uint8_t>(cmd.argb & 0xFFU);
        const uint8_t ca = static_cast<uint8_t>((cmd.argb >> 24) & 0xFFU);
        const uint32_t x0 = std::min(cmd.x, width_);
        const uint32_t y0 = std::min(cmd.y, height_);
        const uint32_t x1 = std::min(cmd.x + cmd.width, width_);
        const uint32_t y1 = std::min(cmd.y + cmd.height, height_);
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = x0; x < x1; ++x) {
                const size_t off = (static_cast<size_t>(y) * width_ + x) * 4;
                persistent_color_fb_[off + 0] = cr;
                persistent_color_fb_[off + 1] = cg;
                persistent_color_fb_[off + 2] = cb;
                persistent_color_fb_[off + 3] = ca;
            }
        }
    }
}

void HeadlessRenderBackend::SubmitSetRenderTarget(const D3DSetRenderTargetCommand& cmd) {
    set_rt_commands_.push_back(cmd);
    if (cmd.target != active_rt_) {
        active_rt_ = cmd.target;
        ++frame_render_pass_count_;
    }
}

void HeadlessRenderBackend::SubmitStretchRect(const D3DStretchRectCommand& cmd) {
    stretch_rect_commands_.push_back(cmd);
    ++frame_render_pass_count_;
}

void HeadlessRenderBackend::SubmitDrawCommand(const D3DDrawCommand& cmd) {
    if (active_rt_ == 0 && cmd.is_2d_rhw && cmd.vertices.size() >= 3 &&
        persistent_color_fb_.size() == static_cast<size_t>(width_) * height_ * 4) {
        float min_x = cmd.vertices[0].pos[0];
        float max_x = cmd.vertices[0].pos[0];
        float min_y = cmd.vertices[0].pos[1];
        float max_y = cmd.vertices[0].pos[1];
        for (size_t i = 1; i < cmd.vertices.size(); ++i) {
            min_x = std::min(min_x, cmd.vertices[i].pos[0]);
            max_x = std::max(max_x, cmd.vertices[i].pos[0]);
            min_y = std::min(min_y, cmd.vertices[i].pos[1]);
            max_y = std::max(max_y, cmd.vertices[i].pos[1]);
        }
        const int32_t vp_x0 = static_cast<int32_t>(std::min(cmd.viewport_x, width_));
        const int32_t vp_y0 = static_cast<int32_t>(std::min(cmd.viewport_y, height_));
        const int32_t vp_x1 = static_cast<int32_t>(std::min(cmd.viewport_x + cmd.viewport_width, width_));
        const int32_t vp_y1 = static_cast<int32_t>(std::min(cmd.viewport_y + cmd.viewport_height, height_));
        const int32_t x0 = std::max(vp_x0, static_cast<int32_t>(min_x));
        const int32_t y0 = std::max(vp_y0, static_cast<int32_t>(min_y));
        const int32_t x1 = std::min(vp_x1, static_cast<int32_t>(max_x));
        const int32_t y1 = std::min(vp_y1, static_cast<int32_t>(max_y));
        const auto& c = cmd.vertices[0].color;
        const uint8_t cr = static_cast<uint8_t>(std::clamp(c[0], 0.0f, 1.0f) * 255.0f + 0.5f);
        const uint8_t cg = static_cast<uint8_t>(std::clamp(c[1], 0.0f, 1.0f) * 255.0f + 0.5f);
        const uint8_t cb = static_cast<uint8_t>(std::clamp(c[2], 0.0f, 1.0f) * 255.0f + 0.5f);
        const uint8_t ca = static_cast<uint8_t>(std::clamp(c[3], 0.0f, 1.0f) * 255.0f + 0.5f);
        for (int32_t y = y0; y < y1; ++y) {
            for (int32_t x = x0; x < x1; ++x) {
                const size_t off = (static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4;
                persistent_color_fb_[off + 0] = cr;
                persistent_color_fb_[off + 1] = cg;
                persistent_color_fb_[off + 2] = cb;
                persistent_color_fb_[off + 3] = ca;
            }
        }
    }
    draw_commands_.push_back(cmd);
    ++frame_draw_ops_;
    frame_vertex_count_ += static_cast<uint32_t>(cmd.vertices.size());
}

void HeadlessRenderBackend::EndFrameAndPresent() {
    ++present_count_;
    RenderFrameStats s;
    s.render_pass_count = frame_render_pass_count_;
    s.encoder_count = frame_render_pass_count_;
    s.clear_op_count = frame_clear_ops_;
    s.draw_op_count = frame_draw_ops_;
    s.pre_batch_draw_count = frame_draw_ops_;
    s.vertex_count = frame_vertex_count_;
    s.drawable_width = width_;
    s.drawable_height = height_;
    s.depth_attached = true;
    last_frame_stats_ = s;
    frame_clear_ops_ = 0;
    frame_draw_ops_ = 0;
    frame_vertex_count_ = 0;
    frame_render_pass_count_ = 1;
}

RenderFrameStats HeadlessRenderBackend::GetLastFrameStats() const {
    return last_frame_stats_;
}

bool HeadlessRenderBackend::GetFramebufferPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    if (x >= width_ || y >= height_) {
        return false;
    }
    size_t idx = (static_cast<size_t>(y) * width_ + x) * 4;
    if (idx + 4 > last_framebuffer_.size()) {
        return false;
    }
    std::memcpy(out_rgba, last_framebuffer_.data() + idx, 4);
    return true;
}

bool HeadlessRenderBackend::GetHistoryFramebufferPixel(size_t frame_index, uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    if (frame_index >= fb_history_.size() || x >= width_ || y >= height_) {
        return false;
    }
    const auto& fb = fb_history_[frame_index];
    size_t idx = (static_cast<size_t>(y) * width_ + x) * 4;
    if (idx + 4 > fb.size()) {
        return false;
    }
    std::memcpy(out_rgba, fb.data() + idx, 4);
    return true;
}

bool HeadlessRenderBackend::GetPersistentPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    if (x >= width_ || y >= height_) {
        return false;
    }
    size_t idx = (static_cast<size_t>(y) * width_ + x) * 4;
    if (idx + 4 > persistent_color_fb_.size()) {
        return false;
    }
    std::memcpy(out_rgba, persistent_color_fb_.data() + idx, 4);
    return true;
}

uint32_t HeadlessRenderBackend::TextureUpdateCount(TextureHandle handle) const {
    auto it = texture_update_counts_.find(handle);
    return (it != texture_update_counts_.end()) ? it->second : 0;
}

void HeadlessRenderBackend::ResetStats() {
    fb_present_count_ = 0;
    present_count_ = 0;
    last_begin_clear_flags_ = 0;
    last_begin_clear_argb_ = 0xFF000000U;
    last_begin_clear_z_ = 1.0f;
    frame_clear_ops_ = 0;
    frame_draw_ops_ = 0;
    frame_vertex_count_ = 0;
    frame_render_pass_count_ = 1;
    active_rt_ = 0;
    last_frame_stats_ = RenderFrameStats{};
    persistent_color_fb_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
    begin_clear_flags_history_.clear();
    fb_history_.clear();
    clear_commands_.clear();
    set_rt_commands_.clear();
    stretch_rect_commands_.clear();
    draw_commands_.clear();
    texture_update_counts_.clear();
}

bool HeadlessAudioBackend::Init(uint32_t sample_rate, uint16_t channels) {
    sample_rate_ = sample_rate;
    channels_ = channels;
    total_frames_ = 0;
    has_non_zero_ = false;
    captured_pcm_.clear();
    return true;
}

void HeadlessAudioBackend::SubmitMixedPCM(const int16_t* samples, size_t frame_count) {
    if (!samples || frame_count == 0) {
        return;
    }
    size_t sample_count = frame_count * channels_;
    captured_pcm_.insert(captured_pcm_.end(), samples, samples + sample_count);
    total_frames_ += frame_count;
    if (!has_non_zero_) {
        for (size_t i = 0; i < sample_count; ++i) {
            if (samples[i] != 0) {
                has_non_zero_ = true;
                break;
            }
        }
    }
}

void HeadlessAudioBackend::SetMixerCallback(AudioMixerCallback fn) {
    mixer_callback_ = std::move(fn);
}

void HeadlessAudioBackend::PumpFrames(size_t frame_count) {
    if (!mixer_callback_ || frame_count == 0) {
        return;
    }
    std::vector<int16_t> buf(frame_count * channels_, 0);
    mixer_callback_(buf.data(), frame_count);
    SubmitMixedPCM(buf.data(), frame_count);
}

void HeadlessAudioBackend::Shutdown() {
    mixer_callback_ = nullptr;
}

HeadlessInputBackend::HeadlessInputBackend() {
    dik_keys_.fill(0);
}

void HeadlessInputBackend::Poll() {
    ++poll_count_;
    if (poll_cb_) {
        poll_cb_(poll_count_, *this);
    }
}

void HeadlessInputBackend::GetKeyboardState(uint8_t dik_keys[256]) {
    std::memcpy(dik_keys, dik_keys_.data(), 256);
}

void HeadlessInputBackend::GetMouseState(MouseState& out) {
    out = mouse_;
}

uint32_t HeadlessInputBackend::GetGamepadCount() {
    return gamepad_count_;
}

bool HeadlessInputBackend::GetGamepadState(uint32_t index, GamepadState& out) {
    if (index >= gamepad_count_ || index >= gamepads_.size()) {
        return false;
    }
    out = gamepads_[index];
    return true;
}

void HeadlessInputBackend::SetVibration(uint32_t index, float left_motor, float right_motor) {
    vibration_history_.push_back(VibrationEvent{index, left_motor, right_motor});
}

void HeadlessInputBackend::SetKey(uint8_t dik_code, bool pressed) {
    dik_keys_[dik_code] = pressed ? 0x80 : 0x00;
}

void HeadlessInputBackend::ClearKeys() {
    dik_keys_.fill(0);
}

void HeadlessInputBackend::SetMouseState(const MouseState& state) {
    mouse_ = state;
}

void HeadlessInputBackend::SetGamepadCount(uint32_t count) {
    gamepad_count_ = std::min<uint32_t>(count, 4);
}

void HeadlessInputBackend::SetGamepadState(uint32_t index, const GamepadState& state) {
    if (index < gamepads_.size()) {
        gamepads_[index] = state;
    }
}

void HeadlessInputBackend::SetPollCallback(std::function<void(uint32_t, HeadlessInputBackend&)> cb) {
    poll_cb_ = std::move(cb);
}

}  // namespace aetherwin
