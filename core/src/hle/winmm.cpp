#include "aetherwin/hle/winmm.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/kernel32.hpp"

namespace aetherwin::hle {

namespace {

constexpr float kStickDeadzone = 0.15f;

struct WinmmJoyTraceState {
    std::array<bool, 4> logged{};
    std::array<uint32_t, 4> last_x{};
    std::array<uint32_t, 4> last_y{};
    std::array<uint32_t, 4> last_z{};
    std::array<uint32_t, 4> last_pov{};
    std::array<uint32_t, 4> last_btns{};
};

struct MultimediaTimer {
    uint32_t id = 0;
    uint32_t delay_ms = 16;
    uint32_t fu_event = 0;
    uint64_t callback_or_event = 0;
    uint64_t dw_user = 0;
    uint64_t next_fire_ms = 0;
    bool active = true;
};

struct WinmmTimerState {
    uint32_t next_id = 1;
    std::vector<MultimediaTimer> timers;
};

std::shared_ptr<WinmmTimerState> GetTimerState(Emulator& emu) {
    auto st = emu.GetStateObject<WinmmTimerState>("winmm_timers");
    if (!st) {
        st = std::make_shared<WinmmTimerState>();
        emu.SetStateObject("winmm_timers", st);
    }
    return st;
}

std::shared_ptr<WinmmJoyTraceState> GetJoyTraceState(Emulator& emu) {
    auto st = emu.GetStateObject<WinmmJoyTraceState>("winmm_joy_trace");
    if (!st) {
        st = std::make_shared<WinmmJoyTraceState>();
        emu.SetStateObject("winmm_joy_trace", st);
    }
    return st;
}

uint32_t MapXInputToJoyButtons(uint32_t xb) {
    uint32_t jb = 0;
    if (xb & 0x1000U) jb |= (1U << 0);  // A -> Btn1
    if (xb & 0x2000U) jb |= (1U << 1);  // B -> Btn2
    if (xb & 0x4000U) jb |= (1U << 2);  // X -> Btn3
    if (xb & 0x8000U) jb |= (1U << 3);  // Y -> Btn4
    if (xb & 0x0100U) jb |= (1U << 4);  // LB -> Btn5
    if (xb & 0x0200U) jb |= (1U << 5);  // RB -> Btn6
    if (xb & 0x0020U) jb |= (1U << 6);  // Back -> Btn7
    if (xb & 0x0010U) jb |= (1U << 7);  // Start -> Btn8
    return jb;
}

uint32_t MapDpadToPov(uint32_t xb) {
    bool up = (xb & 0x0001U) != 0;
    bool down = (xb & 0x0002U) != 0;
    bool left = (xb & 0x0004U) != 0;
    bool right = (xb & 0x0008U) != 0;
    if (up && right) return 4500;
    if (right && down) return 13500;
    if (down && left) return 22500;
    if (left && up) return 31500;
    if (up) return 0;
    if (right) return 9000;
    if (down) return 18000;
    if (left) return 27000;
    return 0xFFFFU;  // JOY_POVCENTERED (65535)
}

uint32_t FloatAxisToU16(float v) {
    if (std::fabs(v) < kStickDeadzone) {
        return 32767U;
    }
    float clamped = std::clamp(v, -1.0f, 1.0f);
    return static_cast<uint32_t>(std::lround((clamped + 1.0f) * 0.5 * 65535.0));
}

uint32_t TriggerToU16Neutral(float t) {
    if (t < 0.05f) {
        return 32767U;
    }
    float clamped = std::clamp(t, 0.0f, 1.0f);
    return static_cast<uint32_t>(std::lround(32767.0 + clamped * 32768.0));
}

}  // namespace

void RegisterWinmm(Emulator& emu) {
    auto& d = emu.Dispatcher();

    d.Register("winmm.dll", "timeGetTime", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return static_cast<uint32_t>(ctx.GetEmulator().GetTickCount64() & 0xFFFFFFFFULL);
    });
    d.Register("winmm.dll", "timeBeginPeriod", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "timeEndPeriod", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "timeGetDevCaps", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t ptc = ctx.Arg(0);
        uint32_t cbtc = static_cast<uint32_t>(ctx.Arg(1));
        if (!ptc || cbtc < 8) return 96;  // TIMERR_NOCANDO
        ctx.Memory().WriteU32(ptc + 0, 1);        // wPeriodMin
        ctx.Memory().WriteU32(ptc + 4, 1000000);  // wPeriodMax
        return 0;
    });
    d.Register("winmm.dll", "timeSetEvent", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint32_t delay = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(0)));
        uint64_t cb_or_evt = ctx.Arg(2);
        uint64_t dw_user = ctx.Arg(3);
        uint32_t fu_event = static_cast<uint32_t>(ctx.Arg(4));
        auto st = GetTimerState(ctx.GetEmulator());
        MultimediaTimer t{};
        t.id = st->next_id++;
        t.delay_ms = delay;
        t.fu_event = fu_event;
        t.callback_or_event = cb_or_evt;
        t.dw_user = dw_user;
        t.next_fire_ms = ctx.GetEmulator().GetTickCount64() + delay;
        t.active = true;
        st->timers.push_back(t);
        return t.id;
    });
    d.Register("winmm.dll", "timeKillEvent", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t id = static_cast<uint32_t>(ctx.Arg(0));
        auto st = GetTimerState(ctx.GetEmulator());
        for (auto& t : st->timers) {
            if (t.id == id) {
                t.active = false;
                return 0;  // TIMERR_NOERROR
            }
        }
        return 0;
    });

    d.Register("winmm.dll", "midiOutOpen", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t lphmo = ctx.Arg(0);
        if (lphmo) ctx.Memory().WritePointer(lphmo, 0x00020001ULL);
        return 0;  // MMSYSERR_NOERROR
    });
    d.Register("winmm.dll", "midiOutClose", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "midiOutReset", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "midiOutShortMsg", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "midiOutLongMsg", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "midiOutPrepareHeader", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 0; });
    d.Register("winmm.dll", "midiOutUnprepareHeader", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 0; });

    d.Register("winmm.dll", "joyGetNumDevs", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        auto* inp = ctx.GetEmulator().InputBackend();
        return inp ? inp->GetGamepadCount() : 0U;
    });

    d.Register("winmm.dll", "joyGetDevCapsA", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint32_t joy_id = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pjc = ctx.Arg(1);
        uint32_t cbjc = static_cast<uint32_t>(ctx.Arg(2));
        if (!pjc || cbjc < 404) return 165;  // MMSYSERR_INVALPARAM
        auto* inp = ctx.GetEmulator().InputBackend();
        if (!inp || joy_id >= inp->GetGamepadCount()) return 167;  // JOYERR_UNPLUGGED
        ctx.Memory().ZeroFill(pjc, cbjc);
        ctx.Memory().WriteU16(pjc + 0, 0x045EU);  // wMid
        ctx.Memory().WriteU16(pjc + 2, 0x028EU);  // wPid
        ctx.Memory().WriteCString(pjc + 4, "AetherWin Virtual Gamepad");
        ctx.Memory().WriteU32(pjc + 36, 0);       // wXmin
        ctx.Memory().WriteU32(pjc + 40, 65535);   // wXmax
        ctx.Memory().WriteU32(pjc + 44, 0);       // wYmin
        ctx.Memory().WriteU32(pjc + 48, 65535);   // wYmax
        ctx.Memory().WriteU32(pjc + 52, 0);       // wZmin
        ctx.Memory().WriteU32(pjc + 56, 65535);   // wZmax
        ctx.Memory().WriteU32(pjc + 60, 16);      // wNumButtons
        ctx.Memory().WriteU32(pjc + 64, 1);       // wPeriodMin
        ctx.Memory().WriteU32(pjc + 68, 1000);    // wPeriodMax
        ctx.Memory().WriteU32(pjc + 388, 0x0013); // wCaps (HASZ | HASPOV | POV4DIR)
        ctx.Memory().WriteU32(pjc + 392, 6);      // wMaxAxes
        ctx.Memory().WriteU32(pjc + 396, 4);      // wNumAxes
        ctx.Memory().WriteU32(pjc + 400, 32);     // wMaxButtons
        return 0;
    });

    d.Register("winmm.dll", "joyGetDevCapsW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint32_t joy_id = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pjc = ctx.Arg(1);
        uint32_t cbjc = static_cast<uint32_t>(ctx.Arg(2));
        if (!pjc || cbjc < 404) return 165;
        auto* inp = ctx.GetEmulator().InputBackend();
        if (!inp || joy_id >= inp->GetGamepadCount()) return 167;  // JOYERR_UNPLUGGED
        ctx.Memory().ZeroFill(pjc, cbjc);
        ctx.Memory().WriteU16(pjc + 0, 0x045EU);
        ctx.Memory().WriteU16(pjc + 2, 0x028EU);
        ctx.Memory().WriteWString(pjc + 4, u"AetherWin Virtual Gamepad");
        ctx.Memory().WriteU32(pjc + 68, 0);
        ctx.Memory().WriteU32(pjc + 72, 65535);
        ctx.Memory().WriteU32(pjc + 76, 0);
        ctx.Memory().WriteU32(pjc + 80, 65535);
        ctx.Memory().WriteU32(pjc + 92, 16);
        return 0;
    });

    d.Register("winmm.dll", "joyGetPos", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t joy_id = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pji = ctx.Arg(1);
        if (!pji) return 165;
        auto* inp = ctx.GetEmulator().InputBackend();
        GamepadState gp{};
        if (!inp || !inp->GetGamepadState(joy_id, gp)) {
            return 167;  // JOYERR_UNPLUGGED
        }
        ctx.Memory().WriteU32(pji + 0, FloatAxisToU16(gp.left_x));
        ctx.Memory().WriteU32(pji + 4, FloatAxisToU16(-gp.left_y));
        ctx.Memory().WriteU32(pji + 8, 32767U);
        ctx.Memory().WriteU32(pji + 12, MapXInputToJoyButtons(gp.buttons));
        return 0;
    });

    d.Register("winmm.dll", "joyGetPosEx", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t joy_id = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pji = ctx.Arg(1);
        if (!pji) return 165;
        auto* inp = ctx.GetEmulator().InputBackend();
        GamepadState gp{};
        if (!inp || !inp->GetGamepadState(joy_id, gp)) {
            return 167;  // JOYERR_UNPLUGGED
        }
        // JOYINFOEX: dwSize(0), dwFlags(4), dwXpos(8), dwYpos(12), dwZpos(16),
        // dwRpos(20), dwUpos(24), dwVpos(28), dwButtons(32), dwButtonNumber(36), dwPOV(40)
        uint32_t x = FloatAxisToU16(gp.left_x);
        uint32_t y = FloatAxisToU16(-gp.left_y);
        uint32_t z = TriggerToU16Neutral(gp.left_trigger);
        uint32_t r = FloatAxisToU16(gp.right_x);
        uint32_t u = FloatAxisToU16(-gp.right_y);
        uint32_t v = TriggerToU16Neutral(gp.right_trigger);
        uint32_t btns = MapXInputToJoyButtons(gp.buttons);
        uint32_t pov = MapDpadToPov(gp.buttons);
        ctx.Memory().WriteU32(pji + 8, x);
        ctx.Memory().WriteU32(pji + 12, y);
        ctx.Memory().WriteU32(pji + 16, z);
        ctx.Memory().WriteU32(pji + 20, r);
        ctx.Memory().WriteU32(pji + 24, u);
        ctx.Memory().WriteU32(pji + 28, v);
        ctx.Memory().WriteU32(pji + 32, btns);
        ctx.Memory().WriteU32(pji + 36, 0);
        ctx.Memory().WriteU32(pji + 40, pov);

        if (joy_id < 4) {
            auto st = GetJoyTraceState(ctx.GetEmulator());
            if (!st->logged[joy_id] || st->last_x[joy_id] != x || st->last_y[joy_id] != y ||
                st->last_z[joy_id] != z || st->last_pov[joy_id] != pov || st->last_btns[joy_id] != btns) {
                st->logged[joy_id] = true;
                st->last_x[joy_id] = x;
                st->last_y[joy_id] = y;
                st->last_z[joy_id] = z;
                st->last_pov[joy_id] = pov;
                st->last_btns[joy_id] = btns;
                if (ctx.GetEmulator().IsVerboseInputTrace()) {
                    char buf[160];
                    std::snprintf(buf, sizeof(buf),
                                  "[INPUT][TRACE] joyGetPosEx[%u] x=%u y=%u z=%u pov=%u btns=0x%X",
                                  joy_id, x, y, z, pov, btns);
                    ctx.GetEmulator().Log(LogLevel::Info, buf);
                }
            }
        }
        return 0;
    });
}

void StepMultimediaTimers(Emulator& emu) {
    auto st = emu.GetStateObject<WinmmTimerState>("winmm_timers");
    if (!st || st->timers.empty()) return;
    uint64_t now_ms = emu.GetTickCount64();
    std::vector<MultimediaTimer> due;
    for (auto& t : st->timers) {
        if (!t.active || now_ms < t.next_fire_ms) continue;
        due.push_back(t);
        if ((t.fu_event & 0x0001U) != 0) {  // TIME_PERIODIC
            t.next_fire_ms = now_ms + t.delay_ms;
        } else {
            t.active = false;
        }
    }
    for (const auto& t : due) {
        uint32_t cb_type = t.fu_event & 0x0030U;
        if (cb_type == 0x0010U || cb_type == 0x0020U) {  // TIME_CALLBACK_EVENT_SET / PULSE
            if (auto ev = emu.Handles().Get<SyncEvent>(t.callback_or_event, HandleKind::Event)) {
                ev->signaled.store(true, std::memory_order_release);
            }
        } else if (t.callback_or_event != 0) {
            emu.CallGuestFunction(t.callback_or_event, {t.id, 0, t.dw_user, 0, 0});
        }
    }
    st->timers.erase(
        std::remove_if(st->timers.begin(), st->timers.end(),
                       [](const MultimediaTimer& t) { return !t.active; }),
        st->timers.end());
}

}  // namespace aetherwin::hle
