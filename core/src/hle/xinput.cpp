#include "aetherwin/hle/xinput.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>

#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

namespace {

constexpr float kXInputDeadzone = 0.15f;

struct XInputTraceState {
    std::array<bool, 4> logged{};
    std::array<uint16_t, 4> last_btns{};
    std::array<int16_t, 4> last_lx{};
    std::array<int16_t, 4> last_ly{};
};

std::shared_ptr<XInputTraceState> GetXInputTraceState(Emulator& emu) {
    auto st = emu.GetStateObject<XInputTraceState>("xinput_trace");
    if (!st) {
        st = std::make_shared<XInputTraceState>();
        emu.SetStateObject("xinput_trace", st);
    }
    return st;
}

int16_t FloatToThumb(float v) {
    if (std::fabs(v) < kXInputDeadzone) {
        return 0;
    }
    float clamped = std::clamp(v, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lround(clamped * 32767.0f));
}

uint8_t FloatToTrigger(float v) {
    if (v < 0.05f) {
        return 0;
    }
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
        ctx.Memory().ZeroFill(pState, 16);
        auto* inp = ctx.GetEmulator().InputBackend();
        GamepadState gp{};
        if (!inp || !inp->GetGamepadState(user_index, gp)) {
            return 1167;  // ERROR_DEVICE_NOT_CONNECTED
        }
        static uint32_t packet = 1;
        uint16_t btns = static_cast<uint16_t>(gp.buttons);
        int16_t lx = FloatToThumb(gp.left_x);
        int16_t ly = FloatToThumb(gp.left_y);
        int16_t rx = FloatToThumb(gp.right_x);
        int16_t ry = FloatToThumb(gp.right_y);
        ctx.Memory().WriteU32(pState + 0, packet++);
        ctx.Memory().WriteU16(pState + 4, btns);
        ctx.Memory().WriteU8(pState + 6, FloatToTrigger(gp.left_trigger));
        ctx.Memory().WriteU8(pState + 7, FloatToTrigger(gp.right_trigger));
        ctx.Memory().WriteU16(pState + 8, static_cast<uint16_t>(lx));
        ctx.Memory().WriteU16(pState + 10, static_cast<uint16_t>(ly));
        ctx.Memory().WriteU16(pState + 12, static_cast<uint16_t>(rx));
        ctx.Memory().WriteU16(pState + 14, static_cast<uint16_t>(ry));
        if (user_index < 4) {
            auto st = GetXInputTraceState(ctx.GetEmulator());
            if (!st->logged[user_index] || st->last_btns[user_index] != btns ||
                st->last_lx[user_index] != lx || st->last_ly[user_index] != ly) {
                st->logged[user_index] = true;
                st->last_btns[user_index] = btns;
                st->last_lx[user_index] = lx;
                st->last_ly[user_index] = ly;
                if (ctx.GetEmulator().IsVerboseInputTrace()) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf),
                                  "[INPUT][TRACE] XInput[%u] btns=0x%04X lx=%d ly=%d",
                                  user_index, btns, static_cast<int>(lx), static_cast<int>(ly));
                    ctx.GetEmulator().Log(LogLevel::Info, buf);
                }
            }
        }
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
