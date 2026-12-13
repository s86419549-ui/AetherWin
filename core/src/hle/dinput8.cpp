#include "aetherwin/hle/dinput8.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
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
    int32_t range_min = 0;
    int32_t range_max = 65535;
    uint32_t deadzone = 0;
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

uint32_t MapAxis(float v, int32_t rmin, int32_t rmax, uint32_t deadzone) {
    float dz = static_cast<float>(deadzone) / 10000.0f;
    if (std::fabs(v) < dz) v = 0.0f;
    float norm = (std::clamp(v, -1.0f, 1.0f) + 1.0f) * 0.5f;
    return static_cast<uint32_t>(std::lround(rmin + norm * static_cast<float>(rmax - rmin)));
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
    methods[4] = {"EnumObjects", 4, [](HleContext&) -> uint64_t { return 0; }};
    methods[5] = {"GetProperty", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t prop = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pdiph = ctx.Arg(2);
        if (!dev || !pdiph) return 0x80070057ULL;
        if (prop == 4) {  // DIPROP_RANGE
            ctx.Memory().WriteU32(pdiph + 16, static_cast<uint32_t>(dev->range_min));
            ctx.Memory().WriteU32(pdiph + 20, static_cast<uint32_t>(dev->range_max));
        } else if (prop == 5) {  // DIPROP_DEADZONE
            ctx.Memory().WriteU32(pdiph + 16, dev->deadzone);
        }
        return 0;
    }};
    methods[6] = {"SetProperty", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<DiDeviceImpl>(ctx.Arg(0));
        uint64_t prop = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pdiph = ctx.Arg(2);
        if (!dev || !pdiph) return 0x80070057ULL;
        if (prop == 4) {  // DIPROP_RANGE
            dev->range_min = static_cast<int32_t>(ctx.Memory().ReadU32(pdiph + 16));
            dev->range_max = static_cast<int32_t>(ctx.Memory().ReadU32(pdiph + 20));
        } else if (prop == 5) {  // DIPROP_DEADZONE
            dev->deadzone = ctx.Memory().ReadU32(pdiph + 16);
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
            uint8_t keys[256] = {};
            if (inp) inp->GetKeyboardState(keys);
            ctx.Memory().WriteBytes(lpvData, keys, std::min<size_t>(cbData, 256));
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
            if (inp) inp->GetGamepadState(0, gp);
            if (cbData >= 80) {
                ctx.Memory().WriteU32(lpvData + 0, MapAxis(gp.left_x, dev->range_min, dev->range_max, dev->deadzone));
                ctx.Memory().WriteU32(lpvData + 4, MapAxis(-gp.left_y, dev->range_min, dev->range_max, dev->deadzone));
                ctx.Memory().WriteU32(lpvData + 8, MapAxis(gp.right_x, dev->range_min, dev->range_max, dev->deadzone));
                ctx.Memory().WriteU32(lpvData + 12, MapAxis(-gp.right_y, dev->range_min, dev->range_max, dev->deadzone));
                ctx.Memory().WriteU32(lpvData + 32, MapPovFromGamepad(gp.buttons));
                uint32_t btn_mask = 0;
                if (gp.buttons & 0x1000U) btn_mask |= (1U << 0);
                if (gp.buttons & 0x2000U) btn_mask |= (1U << 1);
                if (gp.buttons & 0x4000U) btn_mask |= (1U << 2);
                if (gp.buttons & 0x8000U) btn_mask |= (1U << 3);
                if (gp.buttons & 0x0100U) btn_mask |= (1U << 4);
                if (gp.buttons & 0x0200U) btn_mask |= (1U << 5);
                if (gp.buttons & 0x0020U) btn_mask |= (1U << 6);
                if (gp.buttons & 0x0010U) btn_mask |= (1U << 7);
                for (int b = 0; b < 32; ++b) {
                    ctx.Memory().WriteU8(lpvData + 48 + b, (btn_mask & (1U << b)) ? 0x80 : 0);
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
        // DIDEVICEINSTANCEA is 580 bytes; write basic joystick GUID and invoke callback
        if (dev_type == 0 || dev_type == 4 || dev_type >= 20) {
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
