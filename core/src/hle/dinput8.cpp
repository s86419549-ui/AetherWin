#include "aetherwin/hle/dinput8.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"

namespace aetherwin::hle {

namespace {

enum class DiDeviceKind {
    Keyboard,
    Mouse,
    Joystick,
};

struct DiDeviceImpl {
    DiDeviceKind kind = DiDeviceKind::Keyboard;
    bool acquired = false;
    std::array<int32_t, 6> range_min = {0, 0, 0, 0, 0, 0};
    std::array<int32_t, 6> range_max = {65535, 65535, 65535, 65535, 65535, 65535};
    std::array<uint32_t, 6> deadzone = {0, 0, 0, 0, 0, 0};

    bool has_logged_kbd = false;
    std::array<uint8_t, 256> last_kbd{};
    bool has_logged_joy = false;
    std::array<int32_t, 6> last_axes{};
    uint32_t last_pov = 0xFFFFFFFFU;
    uint32_t last_btns = 0;
};

struct DiEnumTraceState {
    bool logged_enum_devices = false;
};

// GUID_SysKeyboard = {6F1D2B61-D5A0-11CF-BFC7-444553540000}
// GUID_SysMouse    = {6F1D2B60-D5A0-11CF-BFC7-444553540000}
DiDeviceKind ClassifyGuid(const MemoryManager& mem, uint64_t guid_ptr) {
    if (!guid_ptr) return DiDeviceKind::Joystick;
    uint32_t data1 = mem.ReadU32(guid_ptr);
    if (data1 == 0x6F1D2B61U) return DiDeviceKind::Keyboard;
    if (data1 == 0x6F1D2B60U) return DiDeviceKind::Mouse;
    return DiDeviceKind::Joystick;
}

int32_t AxisNeutral(int32_t rmin, int32_t rmax) {
    return static_cast<int32_t>((static_cast<int64_t>(rmin) + static_cast<int64_t>(rmax)) / 2);
}

int32_t MapAxis(float v, int32_t rmin, int32_t rmax, uint32_t deadzone) {
    const float dz = static_cast<float>(deadzone) / 10000.0f;
    if (std::fabs(v) <= dz + 1e-5f) {
        return AxisNeutral(rmin, rmax);
    }
    const double norm = (static_cast<double>(std::clamp(v, -1.0f, 1.0f)) + 1.0) * 0.5;
    return static_cast<int32_t>(std::lround(
        static_cast<double>(rmin) + norm * static_cast<double>(rmax - rmin)));
}

int32_t ResolveAxisIndex(uint32_t dw_obj, uint32_t dw_how) {
    if (dw_how == 0) {  // DIPH_DEVICE
        return -1;
    }
    if (dw_how == 1) {  // DIPH_BYOFFSET
        if (dw_obj < 24 && (dw_obj % 4) == 0) {
            return static_cast<int32_t>(dw_obj / 4);
        }
        return -2;
    }
    if (dw_how == 2) {  // DIPH_BYID
        uint32_t idx = (dw_obj >> 8) & 0xFFU;
        if ((dw_obj & 0x03U) != 0 && idx < 6) {
            return static_cast<int32_t>(idx);
        }
        return -2;
    }
    return -1;
}

uint32_t MapPovFromGamepad(uint32_t buttons) {
    bool up = (buttons & 0x0001U) != 0;
    bool down = (buttons & 0x0002U) != 0;
    bool left = (buttons & 0x0004U) != 0;
    bool right = (buttons & 0x0008U) != 0;
    if (up && right) return 4500;
    if (right && down) return 13500;
    if (down && left) return 22500;
    if (left && up) return 31500;
    if (up) return 0;
    if (right) return 9000;
    if (down) return 18000;
    if (left) return 27000;
    return 0xFFFFFFFFU;
}

void WriteDiGuid(MemoryManager& mem, uint64_t addr, uint32_t data1) {
    mem.WriteU32(addr + 0, data1);
    mem.WriteU16(addr + 4, 0xC9F3U);
    mem.WriteU16(addr + 6, 0x11CFU);
    const uint8_t d4[8] = {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
    mem.WriteBytes(addr + 8, d4, 8);
}

uint64_t CreateDiDeviceCom(Emulator& emu, DiDeviceKind kind) {
    auto impl = std::make_shared<DiDeviceImpl>();
    impl->kind = kind;

    std::vector<ComMethodDesc> methods(32);
    for (auto& m : methods) {
        m.arg_count_with_this = 1;
    }

    methods[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    methods[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t {
        return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
    }};
    methods[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t {
        return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0));
    }};
    methods[3] = {"GetCapabilities", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (!dev || !p) return 0x80070057ULL;
        ctx.Memory().WriteU32(p + 4, 0x01U);  // DIDC_ATTACHED
        ctx.Memory().WriteU32(p + 8, dev->kind == DiDeviceKind::Keyboard ? 3U : (dev->kind == DiDeviceKind::Mouse ? 2U : 4U));
        ctx.Memory().WriteU32(p + 12, 4);
        ctx.Memory().WriteU32(p + 16, 32);
        ctx.Memory().WriteU32(p + 20, 1);
        return 0;
    }};
    methods[4] = {"EnumObjects", 4, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t cb_addr = ctx.Arg(1);
        uint64_t pv_ref = ctx.Arg(2);
        uint32_t dw_flags = static_cast<uint32_t>(ctx.Arg(3));
        if (!dev || !cb_addr) return 0x80070057ULL;
        if (dev->kind != DiDeviceKind::Joystick) return 0;

        struct AxisDesc {
            uint32_t guid_d1;
            uint32_t ofs;
            const char* name;
        };
        static constexpr AxisDesc kAxes[6] = {
            {0xA36D02E0U, 0, "X Axis"},
            {0xA36D02E1U, 4, "Y Axis"},
            {0xA36D02E2U, 8, "Z Axis"},
            {0xA36D02F4U, 12, "Rx Axis"},
            {0xA36D02F5U, 16, "Ry Axis"},
            {0xA36D02E3U, 20, "Rz Axis"},
        };
        // DIDEVICEOBJECTINSTANCEA = 316 bytes
        uint64_t inst = ctx.Memory().AllocateHeap(320, true);
        bool keep_going = true;
        if (dw_flags == 0 || (dw_flags & 0x00000003U) != 0) {
            for (uint32_t i = 0; i < 6 && keep_going; ++i) {
                ctx.Memory().ZeroFill(inst, 316);
                ctx.Memory().WriteU32(inst + 0, 316);
                WriteDiGuid(ctx.Memory(), inst + 4, kAxes[i].guid_d1);
                ctx.Memory().WriteU32(inst + 20, kAxes[i].ofs);
                ctx.Memory().WriteU32(inst + 24, 0x00000002U | (i << 8));  // DIDFT_ABSAXIS | instance
                ctx.Memory().WriteCString(inst + 32, kAxes[i].name);
                uint64_t ret = ctx.CallGuestFunction(cb_addr, {inst, pv_ref});
                if (ret == 0) keep_going = false;
            }
        }
        if (keep_going && (dw_flags == 0 || (dw_flags & 0x00000010U) != 0)) {
            ctx.Memory().ZeroFill(inst, 316);
            ctx.Memory().WriteU32(inst + 0, 316);
            WriteDiGuid(ctx.Memory(), inst + 4, 0xA36D02F2U);  // GUID_POV
            ctx.Memory().WriteU32(inst + 20, 32);
            ctx.Memory().WriteU32(inst + 24, 0x00000010U);     // DIDFT_POV
            ctx.Memory().WriteCString(inst + 32, "Hat Switch");
            ctx.CallGuestFunction(cb_addr, {inst, pv_ref});
        }
        ctx.Memory().FreeHeap(inst);
        return 0;
    }};
    methods[5] = {"GetProperty", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t prop = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pdiph = ctx.Arg(2);
        if (!dev || !pdiph) return 0x80070057ULL;
        uint32_t dw_obj = ctx.Memory().ReadU32(pdiph + 8);
        uint32_t dw_how = ctx.Memory().ReadU32(pdiph + 12);
        int32_t idx = ResolveAxisIndex(dw_obj, dw_how);
        size_t axis = (idx >= 0 && idx < 6) ? static_cast<size_t>(idx) : 0;
        if (prop == 4) {  // DIPROP_RANGE
            ctx.Memory().WriteU32(pdiph + 16, static_cast<uint32_t>(dev->range_min[axis]));
            ctx.Memory().WriteU32(pdiph + 20, static_cast<uint32_t>(dev->range_max[axis]));
        } else if (prop == 5) {  // DIPROP_DEADZONE
            ctx.Memory().WriteU32(pdiph + 16, dev->deadzone[axis]);
        }
        return 0;
    }};
    methods[6] = {"SetProperty", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t prop = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pdiph = ctx.Arg(2);
        if (!dev || !pdiph) return 0x80070057ULL;
        uint32_t dw_obj = ctx.Memory().ReadU32(pdiph + 8);
        uint32_t dw_how = ctx.Memory().ReadU32(pdiph + 12);
        int32_t idx = ResolveAxisIndex(dw_obj, dw_how);
        if (prop == 4) {  // DIPROP_RANGE
            int32_t rmin = static_cast<int32_t>(ctx.Memory().ReadU32(pdiph + 16));
            int32_t rmax = static_cast<int32_t>(ctx.Memory().ReadU32(pdiph + 20));
            if (idx == -1) {
                dev->range_min.fill(rmin);
                dev->range_max.fill(rmax);
            } else if (idx >= 0 && idx < 6) {
                dev->range_min[static_cast<size_t>(idx)] = rmin;
                dev->range_max[static_cast<size_t>(idx)] = rmax;
            }
            if (ctx.GetEmulator().IsVerboseInputTrace()) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                              "[INPUT][TRACE] DirectInput8::SetProperty(DIPROP_RANGE, how=%u, obj=0x%X, min=%d, max=%d)",
                              dw_how, dw_obj, rmin, rmax);
                ctx.GetEmulator().Log(LogLevel::Info, buf);
            }
        } else if (prop == 5) {  // DIPROP_DEADZONE
            uint32_t dz = ctx.Memory().ReadU32(pdiph + 16);
            if (idx == -1) {
                dev->deadzone.fill(dz);
            } else if (idx >= 0 && idx < 6) {
                dev->deadzone[static_cast<size_t>(idx)] = dz;
            }
            if (ctx.GetEmulator().IsVerboseInputTrace()) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                              "[INPUT][TRACE] DirectInput8::SetProperty(DIPROP_DEADZONE, how=%u, obj=0x%X, dz=%u)",
                              dw_how, dw_obj, dz);
                ctx.GetEmulator().Log(LogLevel::Info, buf);
            }
        }
        return 0;
    }};
    methods[7] = {"Acquire", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0))) dev->acquired = true;
        return 0;
    }};
    methods[8] = {"Unacquire", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0))) dev->acquired = false;
        return 0;
    }};
    methods[9] = {"GetDeviceState", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint32_t cbData = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t lpvData = ctx.Arg(2);
        if (!dev || !lpvData) return 0x80070057ULL;
        auto* inp = ctx.GetEmulator().InputBackend();
        ctx.Memory().ZeroFill(lpvData, cbData);

        if (dev->kind == DiDeviceKind::Keyboard) {
            std::array<uint8_t, 256> keys{};
            if (inp) inp->GetKeyboardState(keys.data());
            for (size_t i = 0; i < 256; ++i) {
                keys[i] = (keys[i] & 0x80U) ? 0x80U : 0x00U;
            }
            ctx.Memory().WriteBytes(lpvData, keys.data(), std::min<size_t>(cbData, 256));
            if (!dev->has_logged_kbd || keys != dev->last_kbd) {
                dev->has_logged_kbd = true;
                dev->last_kbd = keys;
                if (ctx.GetEmulator().IsVerboseInputTrace()) {
                    std::string down_list;
                    for (size_t i = 0; i < 256; ++i) {
                        if (keys[i] & 0x80U) {
                            char kb[12];
                            std::snprintf(kb, sizeof(kb), "%s0x%02zX", down_list.empty() ? "" : ",", i);
                            down_list += kb;
                        }
                    }
                    ctx.GetEmulator().Log(LogLevel::Info,
                                          "[INPUT][TRACE] DirectInput8/Keyboard keys=[" + down_list + "]");
                }
            }
        } else if (dev->kind == DiDeviceKind::Mouse) {
            MouseState ms{};
            if (inp) inp->GetMouseState(ms);
            if (cbData >= 16) {
                ctx.Memory().WriteU32(lpvData + 0, static_cast<uint32_t>(ms.dx));
                ctx.Memory().WriteU32(lpvData + 4, static_cast<uint32_t>(ms.dy));
                ctx.Memory().WriteU32(lpvData + 8, static_cast<uint32_t>(ms.wheel));
                for (int b = 0; b < 4 && (12 + b) < static_cast<int>(cbData); ++b) {
                    ctx.Memory().WriteU8(lpvData + 12 + b, (ms.buttons & (1U << b)) ? 0x80 : 0);
                }
            }
        } else {
            // DIJOYSTATE (80B) / DIJOYSTATE2 (272B)
            GamepadState gp{};
            bool connected = (inp != nullptr) && inp->GetGamepadState(0, gp);
            if (!connected) {
                gp = GamepadState{};
            }
            std::array<int32_t, 6> axes = {
                MapAxis(gp.left_x, dev->range_min[0], dev->range_max[0], dev->deadzone[0]),
                MapAxis(-gp.left_y, dev->range_min[1], dev->range_max[1], dev->deadzone[1]),
                MapAxis(gp.right_x, dev->range_min[2], dev->range_max[2], dev->deadzone[2]),
                MapAxis(-gp.right_y, dev->range_min[3], dev->range_max[3], dev->deadzone[3]),
                AxisNeutral(dev->range_min[4], dev->range_max[4]),
                AxisNeutral(dev->range_min[5], dev->range_max[5]),
            };
            const uint32_t pov0 = connected ? MapPovFromGamepad(gp.buttons) : 0xFFFFFFFFU;
            uint32_t btn_mask = 0;
            if (connected) {
                if (gp.buttons & 0x1000U) btn_mask |= (1U << 0);
                if (gp.buttons & 0x2000U) btn_mask |= (1U << 1);
                if (gp.buttons & 0x4000U) btn_mask |= (1U << 2);
                if (gp.buttons & 0x8000U) btn_mask |= (1U << 3);
                if (gp.buttons & 0x0100U) btn_mask |= (1U << 4);
                if (gp.buttons & 0x0200U) btn_mask |= (1U << 5);
                if (gp.buttons & 0x0020U) btn_mask |= (1U << 6);
                if (gp.buttons & 0x0010U) btn_mask |= (1U << 7);
            }
            if (cbData >= 80) {
                uint8_t joy_buf[80] = {};
                auto store_u32 = [&](size_t off, uint32_t val) {
                    std::memcpy(joy_buf + off, &val, sizeof(uint32_t));
                };
                for (size_t a = 0; a < 6; ++a) {
                    store_u32(a * 4, static_cast<uint32_t>(axes[a]));
                }
                const int32_t slider_neutral = AxisNeutral(dev->range_min[0], dev->range_max[0]);
                store_u32(24, static_cast<uint32_t>(slider_neutral));
                store_u32(28, static_cast<uint32_t>(slider_neutral));
                store_u32(32, pov0);
                store_u32(36, 0xFFFFFFFFU);
                store_u32(40, 0xFFFFFFFFU);
                store_u32(44, 0xFFFFFFFFU);
                for (int b = 0; b < 32; ++b) {
                    joy_buf[48 + b] = (btn_mask & (1U << b)) ? 0x80 : 0;
                }
                ctx.Memory().WriteBytes(lpvData, joy_buf, sizeof(joy_buf));
            }
            if (!dev->has_logged_joy || axes != dev->last_axes ||
                pov0 != dev->last_pov || btn_mask != dev->last_btns) {
                dev->has_logged_joy = true;
                dev->last_axes = axes;
                dev->last_pov = pov0;
                dev->last_btns = btn_mask;
                if (ctx.GetEmulator().IsVerboseInputTrace()) {
                    char buf[160];
                    std::snprintf(buf, sizeof(buf),
                                  "[INPUT][TRACE] DirectInput8/Joystick conn=%d lX=%d lY=%d lZ=%d lRx=%d pov=0x%X btns=0x%X",
                                  connected ? 1 : 0, axes[0], axes[1], axes[2], axes[3], pov0, btn_mask);
                    ctx.GetEmulator().Log(LogLevel::Info, buf);
                }
            }
        }
        return 0;
    }};
    methods[10] = {"GetDeviceData", 5, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(3)) ctx.Memory().WriteU32(ctx.Arg(3), 0);
        return 0;
    }};
    methods[11] = {"SetDataFormat", 2, [](HleContext&) -> uint64_t { return 0; }};
    methods[12] = {"SetEventNotification", 2, [](HleContext&) -> uint64_t { return 0; }};
    methods[13] = {"SetCooperativeLevel", 3, [](HleContext&) -> uint64_t { return 0; }};
    methods[15] = {"GetDeviceInfo", 2, [](HleContext&) -> uint64_t { return 0; }};
    methods[25] = {"Poll", 1, [](HleContext& ctx) -> uint64_t {
        if (auto* inp = ctx.GetEmulator().InputBackend()) inp->Poll();
        return 0;
    }};

    return GetComStore(emu)->CreateObject(emu, "IDirectInputDevice8", methods, impl);
}

uint64_t CreateDirectInput8Object(Emulator& emu, bool is_wide) {
    auto impl = std::make_shared<bool>(is_wide);
    std::vector<ComMethodDesc> methods(11);
    methods[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    methods[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t {
        return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
    }};
    methods[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t {
        return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0));
    }};
    methods[3] = {"CreateDevice", 4, [](HleContext& ctx) -> uint64_t {
        uint64_t rguid = ctx.Arg(1);
        uint64_t ppdev = ctx.Arg(2);
        if (!ppdev) return 0x80070057ULL;
        DiDeviceKind kind = ClassifyGuid(ctx.Memory(), rguid);
        uint64_t dev = CreateDiDeviceCom(ctx.GetEmulator(), kind);
        ctx.Memory().WritePointer(ppdev, dev);
        return 0;
    }};
    methods[4] = {"EnumDevices", 5, [](HleContext& ctx) -> uint64_t {
        uint32_t dev_type = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t cb_addr = ctx.Arg(2);
        uint64_t pv_ref = ctx.Arg(3);
        if (!cb_addr) return 0;
        auto* inp = ctx.GetEmulator().InputBackend();
        const uint32_t gp_count = inp ? inp->GetGamepadCount() : 0;
        uint32_t emitted = 0;
        // DIDEVICEINSTANCEA is 580 bytes; enumerate virtual joystick only when a gamepad exists.
        if (gp_count > 0 && (dev_type == 0 || dev_type == 4 || dev_type >= 20)) {
            uint64_t inst = ctx.Memory().AllocateHeap(1200, true);
            ctx.Memory().WriteU32(inst + 0, 580);
            // guidInstance: {6F1D2B70-D5A0-11CF-BFC7-444553540000}
            ctx.Memory().WriteU32(inst + 4, 0x6F1D2B70U);
            ctx.Memory().WriteU32(inst + 20, 0x6F1D2B70U);
            ctx.Memory().WriteU32(inst + 36, 0x00010215U);  // dwDevType: DI8DEVTYPE_JOYSTICK
            ctx.Memory().WriteCString(inst + 40, "AetherWin Virtual Joystick");
            ctx.Memory().WriteCString(inst + 300, "AetherWin Virtual Joystick");
            ctx.CallGuestFunction(cb_addr, {inst, pv_ref});
            ctx.Memory().FreeHeap(inst);
            emitted = 1;
        }
        auto trace_st = ctx.GetEmulator().GetStateObject<DiEnumTraceState>("dinput8_trace");
        if (!trace_st) {
            trace_st = std::make_shared<DiEnumTraceState>();
            ctx.GetEmulator().SetStateObject("dinput8_trace", trace_st);
        }
        if (!trace_st->logged_enum_devices) {
            trace_st->logged_enum_devices = true;
            if (ctx.GetEmulator().IsVerboseInputTrace()) {
                ctx.GetEmulator().Log(LogLevel::Info,
                                      "[INPUT][TRACE] DirectInput8::EnumDevices(type=" + std::to_string(dev_type) +
                                          ", gpCount=" + std::to_string(gp_count) +
                                          ", enumerated=" + std::to_string(emitted) + ")");
            }
        }
        return 0;
    }};
    methods[5] = {"GetDeviceStatus", 2, [](HleContext&) -> uint64_t { return 0; }};
    methods[6] = {"RunControlPanel", 3, [](HleContext&) -> uint64_t { return 0; }};
    methods[7] = {"Initialize", 3, [](HleContext&) -> uint64_t { return 0; }};
    methods[8] = {"FindDevice", 4, [](HleContext&) -> uint64_t { return 0; }};
    methods[9] = {"EnumDevicesBySemantics", 6, [](HleContext&) -> uint64_t { return 0; }};
    methods[10] = {"ConfigureDevices", 5, [](HleContext&) -> uint64_t { return 0; }};

    return GetComStore(emu)->CreateObject(emu, is_wide ? "IDirectInput8W" : "IDirectInput8A", methods, impl);
}

}  // namespace

void RegisterDirectInput8(Emulator& emu) {
    auto& d = emu.Dispatcher();

    d.Register("dinput8.dll", "DirectInput8Create", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t ppvOut = ctx.Arg(3);
        if (!ppvOut) return 0x80070057ULL;
        uint64_t obj = CreateDirectInput8Object(ctx.GetEmulator(), false);
        ctx.Memory().WritePointer(ppvOut, obj);
        return 0;
    });
}

}  // namespace aetherwin::hle
