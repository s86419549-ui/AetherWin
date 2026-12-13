#include "aetherwin/hle/xinput.hpp"

#include <algorithm>
#include <cmath>

#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

namespace {

int16_t FloatToThumb(float v) {
    float clamped = std::clamp(v, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lround(clamped * 32767.0f));
}

uint8_t FloatToTrigger(float v) {
    float clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<uint8_t>(std::lround(clamped * 255.0f));
}

}  // namespace

void RegisterXInput(Emulator& emu) {
    auto& d = emu.Dispatcher();

    auto xinput_get_state = [](HleContext& ctx) -> uint64_t {
        uint32_t user_index = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pState = ctx.Arg(1);
        if (!pState) return 87;  // ERROR_INVALID_PARAMETER
        auto* inp = ctx.GetEmulator().InputBackend();
        GamepadState gp{};
        if (!inp || !inp->GetGamepadState(user_index, gp)) {
            return 1167;  // ERROR_DEVICE_NOT_CONNECTED
        }
        static uint32_t packet = 1;
        ctx.Memory().WriteU32(pState + 0, packet++);
        ctx.Memory().WriteU16(pState + 4, static_cast<uint16_t>(gp.buttons));
        ctx.Memory().WriteU8(pState + 6, FloatToTrigger(gp.left_trigger));
        ctx.Memory().WriteU8(pState + 7, FloatToTrigger(gp.right_trigger));
        ctx.Memory().WriteU16(pState + 8, static_cast<uint16_t>(FloatToThumb(gp.left_x)));
        ctx.Memory().WriteU16(pState + 10, static_cast<uint16_t>(FloatToThumb(gp.left_y)));
        ctx.Memory().WriteU16(pState + 12, static_cast<uint16_t>(FloatToThumb(gp.right_x)));
        ctx.Memory().WriteU16(pState + 14, static_cast<uint16_t>(FloatToThumb(gp.right_y)));
        return 0;
    };
    d.Register("xinput1_4.dll", "XInputGetState", CallingConv::Stdcall, 2, xinput_get_state);
    d.Register("xinput1_4.dll", "Ordinal_2", CallingConv::Stdcall, 2, xinput_get_state);
    d.Register("xinput1_4.dll", "Ordinal_100", CallingConv::Stdcall, 2, xinput_get_state);

    auto xinput_set_state = [](HleContext& ctx) -> uint64_t {
        uint32_t user_index = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pVib = ctx.Arg(1);
        if (!pVib) return 87;
        uint16_t left_speed = ctx.Memory().ReadU16(pVib + 0);
        uint16_t right_speed = ctx.Memory().ReadU16(pVib + 2);
        if (auto* inp = ctx.GetEmulator().InputBackend()) {
            inp->SetVibration(user_index,
                              static_cast<float>(left_speed) / 65535.0f,
                              static_cast<float>(right_speed) / 65535.0f);
        }
        return 0;
    };
    d.Register("xinput1_4.dll", "XInputSetState", CallingConv::Stdcall, 2, xinput_set_state);
    d.Register("xinput1_4.dll", "Ordinal_3", CallingConv::Stdcall, 2, xinput_set_state);

    auto xinput_get_caps = [](HleContext& ctx) -> uint64_t {
        uint32_t user_index = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pCaps = ctx.Arg(2);
        if (!pCaps) return 87;
        auto* inp = ctx.GetEmulator().InputBackend();
        if (!inp || user_index >= inp->GetGamepadCount()) return 1167;
        ctx.Memory().ZeroFill(pCaps, 20);
        ctx.Memory().WriteU8(pCaps + 0, 1);     // XINPUT_DEVTYPE_GAMEPAD
        ctx.Memory().WriteU8(pCaps + 1, 1);     // XINPUT_DEVSUBTYPE_GAMEPAD
        ctx.Memory().WriteU16(pCaps + 4, 0xFFFFU);
        return 0;
    };
    d.Register("xinput1_4.dll", "XInputGetCapabilities", CallingConv::Stdcall, 3, xinput_get_caps);
    d.Register("xinput1_4.dll", "Ordinal_4", CallingConv::Stdcall, 3, xinput_get_caps);

    auto xinput_enable = [](HleContext&) -> uint64_t { return 0; };
    d.Register("xinput1_4.dll", "XInputEnable", CallingConv::Stdcall, 1, xinput_enable);
    d.Register("xinput1_4.dll", "Ordinal_5", CallingConv::Stdcall, 1, xinput_enable);
}

}  // namespace aetherwin::hle
