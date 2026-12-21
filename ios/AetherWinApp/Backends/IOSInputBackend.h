#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class IOSInputBackend : public IInputBackend {
public:
    IOSInputBackend();
    ~IOSInputBackend() override;

    void Poll() override;
    void GetKeyboardState(uint8_t dik_keys[256]) override;
    void GetMouseState(MouseState& out) override;
    uint32_t GetGamepadCount() override;
    bool GetGamepadState(uint32_t index, GamepadState& out) override;
    void SetVibration(uint32_t index, float left_motor, float right_motor) override;

    void SetLogCallback(std::function<void(const std::string&)> cb);
    void SetVerboseTrace(bool enabled) noexcept { verbose_trace_ = enabled; }
    void ReleaseAll();

    void ApplyProfileJSON(const std::string& json_str);
    void SetVirtualKey(uint8_t dik_code, bool pressed);
    void AddTouchDelta(float dx, float dy);
    void SetVirtualMouseButton(uint32_t button_idx, bool pressed);
    void SetVirtualGamepadButton(uint32_t xinput_mask, bool pressed);
    void SetVirtualGamepadLeftStick(float x, float y);

    static std::vector<std::string> ConnectedControllerNames();
    static bool IsPhysicalKeyboardConnected();
    static bool IsPhysicalMouseConnected();

private:
    void EmitTrace(const std::function<void(const std::string&)>& cb, const std::string& msg) const;

    struct Impl;
    Impl *impl_ = nullptr;
    std::mutex mu_;

    std::array<uint8_t, 256> physical_dik_{};
    std::array<uint8_t, 256> virtual_dik_{};
    MouseState mouse_{};
    uint32_t virtual_gamepad_buttons_ = 0;
    float virtual_lx_ = 0.0f;
    float virtual_ly_ = 0.0f;
    float last_traced_lx_ = 0.0f;
    float last_traced_ly_ = 0.0f;

    float deadzone_ = 0.15f;
    bool haptics_enabled_ = true;
    bool keyboard_map_mode_ = true;
    bool virtual_gamepad_active_ = false;
    std::unordered_map<std::string, uint8_t> button_bindings_;
    std::vector<uint8_t> turbo_diks_;
    uint32_t poll_tick_ = 0;
    bool verbose_trace_ = false;
    mutable std::atomic<uint32_t> trace_log_count_{0};
    std::function<void(const std::string&)> log_cb_;
};

}  // namespace aetherwin
