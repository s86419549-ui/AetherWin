#include "aetherwin/hle/user32.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>

#include "aetherwin/cp932.hpp"
#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/gdi32.hpp"
#include "aetherwin/input_keys.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t WM_CREATE = 0x0001;
constexpr uint32_t WM_DESTROY = 0x0002;
constexpr uint32_t WM_SIZE = 0x0005;
constexpr uint32_t WM_PAINT = 0x000F;
constexpr uint32_t WM_CLOSE = 0x0010;
constexpr uint32_t WM_QUIT = 0x0012;
constexpr uint32_t WM_KEYDOWN = 0x0100;
constexpr uint32_t WM_KEYUP = 0x0101;
constexpr uint32_t WM_MOUSEMOVE = 0x0200;
constexpr uint32_t WM_LBUTTONDOWN = 0x0201;
constexpr uint32_t WM_LBUTTONUP = 0x0202;
constexpr uint32_t WM_RBUTTONDOWN = 0x0204;
constexpr uint32_t WM_RBUTTONUP = 0x0205;
constexpr uint32_t PM_REMOVE = 0x0001;

struct WindowClassInfo {
    std::string class_name;
    uint64_t wndproc = 0;
    uint32_t style = 0;
    uint16_t atom = 0;
};

struct WindowObj {
    uint64_t hwnd = 0;
    uint64_t wndproc = 0;
    uint32_t style = 0;
    uint32_t ex_style = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 640;
    uint32_t height = 480;
    std::string title;
    uint64_t user_data = 0;
    uint64_t default_dc = 0;
    bool visible = true;
};

struct QueuedMsg {
    uint64_t hwnd = 0;
    uint32_t message = 0;
    uint64_t wparam = 0;
    uint64_t lparam = 0;
    uint32_t time = 0;
    int32_t pt_x = 0;
    int32_t pt_y = 0;
};

struct User32State {
    uint16_t next_atom = 0xC001;
    std::unordered_map<std::string, WindowClassInfo> classes_by_name;
    std::unordered_map<uint16_t, WindowClassInfo> classes_by_atom;
    uint64_t primary_hwnd = 0;
    std::deque<QueuedMsg> msg_queue;
    bool quit_posted = false;
    int32_t quit_code = 0;
    bool polled_this_frame = false;
    std::array<uint8_t, 256> prev_dik{};
    MouseState prev_mouse{};
    int32_t cursor_count = 1;
    uint32_t input_trace_count = 0;
};

constexpr size_t kMaxMsgQueueSize = 256;
constexpr uint32_t kMaxInputTraceLogs = 32;

inline void PushMsgBounded(std::deque<QueuedMsg>& q, const QueuedMsg& msg) {
    if (q.size() >= kMaxMsgQueueSize) {
        q.pop_front();
    }
    q.push_back(msg);
}

std::string ToLowerStr(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::shared_ptr<User32State> GetU32State(Emulator& emu) {
    auto st = emu.GetStateObject<User32State>("user32");
    if (!st) {
        st = std::make_shared<User32State>();
        emu.SetStateObject("user32", st);
    }
    return st;
}

void PollInputIntoQueue(Emulator& emu, User32State& st) {
    auto* inp = emu.InputBackend();
    if (!inp) return;

    inp->Poll();

    std::array<uint8_t, 256> cur_dik{};
    inp->GetKeyboardState(cur_dik.data());
    uint32_t now_ms = static_cast<uint32_t>(emu.GetTickCount64());

    MouseState cur_mouse{};
    inp->GetMouseState(cur_mouse);

    uint64_t target_hwnd = st.primary_hwnd;
    if (target_hwnd != 0) {
        for (uint32_t d = 1; d < 256; ++d) {
            bool prev_down = (st.prev_dik[d] & 0x80) != 0;
            bool cur_down = (cur_dik[d] & 0x80) != 0;
            if (prev_down != cur_down) {
                uint8_t vk = DikToVk(static_cast<uint8_t>(d));
                if (emu.IsVerboseInputTrace() && st.input_trace_count < kMaxInputTraceLogs) {
                    ++st.input_trace_count;
                    char kb[96];
                    std::snprintf(kb, sizeof(kb), "[INPUT][TRACE] Keyboard key=0x%02X(VK=0x%02X) %s",
                                  d, vk, cur_down ? "down" : "up");
                    emu.Log(LogLevel::Info, kb);
                }
                if (vk != 0) {
                    QueuedMsg m{};
                    m.hwnd = target_hwnd;
                    m.message = cur_down ? WM_KEYDOWN : WM_KEYUP;
                    m.wparam = vk;
                    m.lparam = (static_cast<uint64_t>(d) << 16) | 1ULL;
                    if (!cur_down) m.lparam |= (3ULL << 30);
                    m.time = now_ms;
                    m.pt_x = cur_mouse.x;
                    m.pt_y = cur_mouse.y;
                    PushMsgBounded(st.msg_queue, m);
                }
            }
        }

        uint64_t lparam_pos = (static_cast<uint64_t>(static_cast<uint16_t>(cur_mouse.y)) << 16) |
                              static_cast<uint16_t>(cur_mouse.x);
        if (cur_mouse.x != st.prev_mouse.x || cur_mouse.y != st.prev_mouse.y) {
            PushMsgBounded(st.msg_queue, QueuedMsg{target_hwnd, WM_MOUSEMOVE, cur_mouse.buttons, lparam_pos,
                                                   now_ms, cur_mouse.x, cur_mouse.y});
        }
        bool prev_l = (st.prev_mouse.buttons & 1U) != 0;
        bool cur_l = (cur_mouse.buttons & 1U) != 0;
        if (prev_l != cur_l) {
            PushMsgBounded(st.msg_queue, QueuedMsg{target_hwnd, cur_l ? WM_LBUTTONDOWN : WM_LBUTTONUP,
                                                   cur_mouse.buttons, lparam_pos, now_ms, cur_mouse.x, cur_mouse.y});
        }
        bool prev_r = (st.prev_mouse.buttons & 2U) != 0;
        bool cur_r = (cur_mouse.buttons & 2U) != 0;
        if (prev_r != cur_r) {
            PushMsgBounded(st.msg_queue, QueuedMsg{target_hwnd, cur_r ? WM_RBUTTONDOWN : WM_RBUTTONUP,
                                                   cur_mouse.buttons, lparam_pos, now_ms, cur_mouse.x, cur_mouse.y});
        }
    }

    st.prev_dik = cur_dik;
    st.prev_mouse = cur_mouse;
}

void WriteMsgToGuest(HleContext& ctx, uint64_t addr, const QueuedMsg& m) {
    auto& mem = ctx.Memory();
    if (ctx.Is64Bit()) {
        mem.ZeroFill(addr, 48);
        mem.WriteU64(addr + 0, m.hwnd);
        mem.WriteU32(addr + 8, m.message);
        mem.WriteU64(addr + 16, m.wparam);
        mem.WriteU64(addr + 24, m.lparam);
        mem.WriteU32(addr + 32, m.time);
        mem.WriteU32(addr + 36, static_cast<uint32_t>(m.pt_x));
        mem.WriteU32(addr + 40, static_cast<uint32_t>(m.pt_y));
    } else {
        mem.ZeroFill(addr, 28);
        mem.WriteU32(addr + 0, static_cast<uint32_t>(m.hwnd));
        mem.WriteU32(addr + 4, m.message);
        mem.WriteU32(addr + 8, static_cast<uint32_t>(m.wparam));
        mem.WriteU32(addr + 12, static_cast<uint32_t>(m.lparam));
        mem.WriteU32(addr + 16, m.time);
        mem.WriteU32(addr + 20, static_cast<uint32_t>(m.pt_x));
        mem.WriteU32(addr + 24, static_cast<uint32_t>(m.pt_y));
    }
}

QueuedMsg ReadMsgFromGuest(HleContext& ctx, uint64_t addr) {
    auto& mem = ctx.Memory();
    QueuedMsg m{};
    if (ctx.Is64Bit()) {
        m.hwnd = mem.ReadU64(addr + 0);
        m.message = mem.ReadU32(addr + 8);
        m.wparam = mem.ReadU64(addr + 16);
        m.lparam = mem.ReadU64(addr + 24);
        m.time = mem.ReadU32(addr + 32);
        m.pt_x = static_cast<int32_t>(mem.ReadU32(addr + 36));
        m.pt_y = static_cast<int32_t>(mem.ReadU32(addr + 40));
    } else {
        m.hwnd = mem.ReadU32(addr + 0);
        m.message = mem.ReadU32(addr + 4);
        m.wparam = mem.ReadU32(addr + 8);
        m.lparam = mem.ReadU32(addr + 12);
        m.time = mem.ReadU32(addr + 16);
        m.pt_x = static_cast<int32_t>(mem.ReadU32(addr + 20));
        m.pt_y = static_cast<int32_t>(mem.ReadU32(addr + 24));
    }
    return m;
}

uint64_t RegisterClassImpl(HleContext& ctx, bool is_ex, bool is_wide) {
    uint64_t ptr = ctx.Arg(0);
    if (!ptr) return 0;
    auto& mem = ctx.Memory();

    WindowClassInfo info{};
    uint64_t class_name_ptr = 0;
    if (ctx.Is64Bit()) {
        if (is_ex) {
            info.style = mem.ReadU32(ptr + 4);
            info.wndproc = mem.ReadU64(ptr + 8);
            class_name_ptr = mem.ReadU64(ptr + 64);
        } else {
            info.style = mem.ReadU32(ptr + 0);
            info.wndproc = mem.ReadU64(ptr + 8);
            class_name_ptr = mem.ReadU64(ptr + 64);
        }
    } else {
        if (is_ex) {
            info.style = mem.ReadU32(ptr + 4);
            info.wndproc = mem.ReadU32(ptr + 8);
            class_name_ptr = mem.ReadU32(ptr + 40);
        } else {
            info.style = mem.ReadU32(ptr + 0);
            info.wndproc = mem.ReadU32(ptr + 4);
            class_name_ptr = mem.ReadU32(ptr + 36);
        }
    }

    if (class_name_ptr != 0) {
        info.class_name = is_wide ? Utf16ToUtf8(mem.ReadWString(class_name_ptr))
                                  : Cp932ToUtf8(mem.ReadCString(class_name_ptr));
    }

    auto st = GetU32State(ctx.GetEmulator());
    info.atom = st->next_atom++;
    st->classes_by_name[ToLowerStr(info.class_name)] = info;
    st->classes_by_atom[info.atom] = info;
    return info.atom;
}

uint64_t CreateWindowExImpl(HleContext& ctx, bool is_wide) {
    uint32_t ex_style = static_cast<uint32_t>(ctx.Arg(0));
    uint64_t cls_arg = ctx.Arg(1);
    uint64_t title_arg = ctx.Arg(2);
    uint32_t style = static_cast<uint32_t>(ctx.Arg(3));
    int32_t x = ctx.ArgI32(4);
    int32_t y = ctx.ArgI32(5);
    int32_t w = ctx.ArgI32(6);
    int32_t h = ctx.ArgI32(7);
    uint64_t lpParam = ctx.Arg(11);

    if (static_cast<uint32_t>(w) == 0x80000000U || w <= 0) w = 640;
    if (static_cast<uint32_t>(h) == 0x80000000U || h <= 0) h = 480;
    if (static_cast<uint32_t>(x) == 0x80000000U) x = 0;
    if (static_cast<uint32_t>(y) == 0x80000000U) y = 0;

    auto st = GetU32State(ctx.GetEmulator());
    WindowClassInfo cls_info{};
    if ((cls_arg >> 16) == 0) {
        auto it = st->classes_by_atom.find(static_cast<uint16_t>(cls_arg));
        if (it != st->classes_by_atom.end()) cls_info = it->second;
    } else {
        std::string cls_name = is_wide ? Utf16ToUtf8(ctx.Memory().ReadWString(cls_arg))
                                       : Cp932ToUtf8(ctx.Memory().ReadCString(cls_arg));
        auto it = st->classes_by_name.find(ToLowerStr(cls_name));
        if (it != st->classes_by_name.end()) cls_info = it->second;
    }

    auto win = std::make_shared<WindowObj>();
    win->wndproc = cls_info.wndproc;
    win->style = style;
    win->ex_style = ex_style;
    win->x = x;
    win->y = y;
    win->width = static_cast<uint32_t>(w);
    win->height = static_cast<uint32_t>(h);
    if (title_arg) {
        win->title = is_wide ? Utf16ToUtf8(ctx.Memory().ReadWString(title_arg))
                             : Cp932ToUtf8(ctx.Memory().ReadCString(title_arg));
    }

    uint64_t hwnd = ctx.GetEmulator().Handles().Allocate(HandleKind::Window, win);
    win->hwnd = hwnd;

    auto gdi_st = GetOrCreateGdiState(ctx.GetEmulator());
    auto dc = std::make_shared<GdiDC>();
    dc->hwnd = hwnd;
    dc->width = win->width;
    dc->height = win->height;
    dc->selected_brush = gdi_st->stock_white_brush;
    dc->selected_font = gdi_st->stock_default_font;
    dc->is_memory_dc = false;
    win->default_dc = ctx.GetEmulator().Handles().Allocate(HandleKind::DC, dc);

    if (st->primary_hwnd == 0) {
        st->primary_hwnd = hwnd;
    }
    if (auto* rb = ctx.GetEmulator().RenderBackend()) {
        rb->Init(win->width, win->height);
    }

    if (win->wndproc != 0) {
        uint64_t cs_sz = ctx.Is64Bit() ? 80 : 48;
        uint64_t cs_addr = ctx.Memory().AllocateHeap(cs_sz, true);
        if (ctx.Is64Bit()) {
            ctx.Memory().WriteU64(cs_addr + 0, lpParam);
            ctx.Memory().WriteU32(cs_addr + 32, static_cast<uint32_t>(h));
            ctx.Memory().WriteU32(cs_addr + 36, static_cast<uint32_t>(w));
            ctx.Memory().WriteU32(cs_addr + 40, static_cast<uint32_t>(y));
            ctx.Memory().WriteU32(cs_addr + 44, static_cast<uint32_t>(x));
            ctx.Memory().WriteU32(cs_addr + 48, style);
        } else {
            ctx.Memory().WriteU32(cs_addr + 0, static_cast<uint32_t>(lpParam));
            ctx.Memory().WriteU32(cs_addr + 16, static_cast<uint32_t>(h));
            ctx.Memory().WriteU32(cs_addr + 20, static_cast<uint32_t>(w));
            ctx.Memory().WriteU32(cs_addr + 24, static_cast<uint32_t>(y));
            ctx.Memory().WriteU32(cs_addr + 28, static_cast<uint32_t>(x));
            ctx.Memory().WriteU32(cs_addr + 32, style);
        }
        ctx.CallGuestFunction(win->wndproc, {hwnd, WM_CREATE, 0, cs_addr});
        ctx.Memory().FreeHeap(cs_addr);
    }

    return hwnd;
}

uint64_t PeekMessageImpl(HleContext& ctx) {
    uint64_t lpMsg = ctx.Arg(0);
    uint32_t wRemoveMsg = static_cast<uint32_t>(ctx.Arg(4));
    auto& emu = ctx.GetEmulator();

    if (emu.IsOnWorkerThread()) {
        auto worker = emu.ActiveWorkerThread();
        if (!worker || worker->msg_queue.empty()) {
            return 0;
        }
        GuestMsg gm = worker->msg_queue.front();
        if (wRemoveMsg & PM_REMOVE) {
            worker->msg_queue.pop_front();
        }
        if (lpMsg) {
            QueuedMsg qm{gm.hwnd, gm.message, gm.wparam, gm.lparam};
            WriteMsgToGuest(ctx, lpMsg, qm);
        }
        return 1;
    }

    auto st = GetU32State(emu);

    if (st->msg_queue.empty() && !st->polled_this_frame) {
        PollInputIntoQueue(emu, *st);
        st->polled_this_frame = true;
    }

    if (st->msg_queue.empty()) {
        st->polled_this_frame = false;
        emu.AdvanceVirtualClockMs(16);
        if (!emu.IsD3DDeviceActive()) {
            emu.NotifyFrameBoundary();
        }
        return 0;
    }

    QueuedMsg m = st->msg_queue.front();
    if (wRemoveMsg & PM_REMOVE) {
        st->msg_queue.pop_front();
    }
    if (lpMsg) {
        WriteMsgToGuest(ctx, lpMsg, m);
    }
    return 1;
}

uint64_t GetMessageImpl(HleContext& ctx) {
    uint64_t lpMsg = ctx.Arg(0);
    auto& emu = ctx.GetEmulator();

    if (emu.IsOnWorkerThread()) {
        auto worker = emu.ActiveWorkerThread();
        if (!worker || worker->msg_queue.empty()) {
            if (worker) {
                emu.SuspendCurrentWorker(ThreadWaitKind::MsgWaitObjects, {}, false, 0xFFU, 0xFFFFFFFFULL);
            }
            return 1;
        }
        GuestMsg gm = worker->msg_queue.front();
        worker->msg_queue.pop_front();
        if (lpMsg) {
            QueuedMsg qm{gm.hwnd, gm.message, gm.wparam, gm.lparam};
            WriteMsgToGuest(ctx, lpMsg, qm);
        }
        return (gm.message == WM_QUIT) ? 0 : 1;
    }

    auto st = GetU32State(emu);

    if (st->msg_queue.empty()) {
        PollInputIntoQueue(ctx.GetEmulator(), *st);
        ctx.GetEmulator().AdvanceVirtualClockMs(16);
        ctx.GetEmulator().NotifyFrameBoundary();
    }

    if (st->msg_queue.empty()) {
        QueuedMsg idle{};
        idle.hwnd = st->primary_hwnd;
        idle.message = st->quit_posted ? WM_QUIT : WM_PAINT;
        idle.wparam = st->quit_posted ? static_cast<uint64_t>(st->quit_code) : 0;
        if (lpMsg) WriteMsgToGuest(ctx, lpMsg, idle);
        return st->quit_posted ? 0 : 1;
    }

    QueuedMsg m = st->msg_queue.front();
    st->msg_queue.pop_front();
    if (lpMsg) WriteMsgToGuest(ctx, lpMsg, m);
    return (m.message == WM_QUIT) ? 0 : 1;
}

uint64_t DispatchMessageImpl(HleContext& ctx) {
    uint64_t lpMsg = ctx.Arg(0);
    if (!lpMsg) return 0;
    QueuedMsg m = ReadMsgFromGuest(ctx, lpMsg);
    auto win = ctx.GetEmulator().Handles().Get<WindowObj>(m.hwnd, HandleKind::Window);
    if (win && win->wndproc != 0) {
        return ctx.CallGuestFunction(win->wndproc, {m.hwnd, m.message, m.wparam, m.lparam});
    }
    return 0;
}

}  // namespace

void RegisterUser32(Emulator& emu) {
    auto& d = emu.Dispatcher();

    d.Register("user32.dll", "RegisterClassA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return RegisterClassImpl(ctx, false, false);
    });
    d.Register("user32.dll", "RegisterClassW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return RegisterClassImpl(ctx, false, true);
    });
    d.Register("user32.dll", "RegisterClassExA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return RegisterClassImpl(ctx, true, false);
    });
    d.Register("user32.dll", "RegisterClassExW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return RegisterClassImpl(ctx, true, true);
    });

    d.Register("user32.dll", "CreateWindowExA", CallingConv::Stdcall, 12, [](HleContext& ctx) -> uint64_t {
        return CreateWindowExImpl(ctx, false);
    });
    d.Register("user32.dll", "CreateWindowExW", CallingConv::Stdcall, 12, [](HleContext& ctx) -> uint64_t {
        return CreateWindowExImpl(ctx, true);
    });

    d.Register("user32.dll", "ShowWindow", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window)) {
            win->visible = (ctx.Arg(1) != 0);
            return 1;
        }
        return 0;
    });
    d.Register("user32.dll", "UpdateWindow", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "DestroyWindow", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(hwnd, HandleKind::Window)) {
            if (win->wndproc != 0) {
                ctx.CallGuestFunction(win->wndproc, {hwnd, WM_DESTROY, 0, 0});
            }
            ctx.GetEmulator().Handles().Close(hwnd);
            return 1;
        }
        return 0;
    });

    d.Register("user32.dll", "MoveWindow", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window)) {
            win->x = ctx.ArgI32(1);
            win->y = ctx.ArgI32(2);
            win->width = static_cast<uint32_t>(std::max(1, ctx.ArgI32(3)));
            win->height = static_cast<uint32_t>(std::max(1, ctx.ArgI32(4)));
            return 1;
        }
        return 0;
    });
    d.Register("user32.dll", "SetWindowPos", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window)) {
            uint32_t flags = static_cast<uint32_t>(ctx.Arg(6));
            if ((flags & 0x02U) == 0) {  // !SWP_NOMOVE
                win->x = ctx.ArgI32(2);
                win->y = ctx.ArgI32(3);
            }
            if ((flags & 0x01U) == 0) {  // !SWP_NOSIZE
                win->width = static_cast<uint32_t>(std::max(1, ctx.ArgI32(4)));
                win->height = static_cast<uint32_t>(std::max(1, ctx.ArgI32(5)));
            }
            return 1;
        }
        return 0;
    });

    d.Register("user32.dll", "GetClientRect", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window);
        uint64_t rect = ctx.Arg(1);
        if (!rect) return 0;
        uint32_t w = win ? win->width : 640;
        uint32_t h = win ? win->height : 480;
        ctx.Memory().WriteU32(rect + 0, 0);
        ctx.Memory().WriteU32(rect + 4, 0);
        ctx.Memory().WriteU32(rect + 8, w);
        ctx.Memory().WriteU32(rect + 12, h);
        return 1;
    });
    d.Register("user32.dll", "GetWindowRect", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window);
        uint64_t rect = ctx.Arg(1);
        if (!rect) return 0;
        int32_t x = win ? win->x : 0;
        int32_t y = win ? win->y : 0;
        uint32_t w = win ? win->width : 640;
        uint32_t h = win ? win->height : 480;
        ctx.Memory().WriteU32(rect + 0, static_cast<uint32_t>(x));
        ctx.Memory().WriteU32(rect + 4, static_cast<uint32_t>(y));
        ctx.Memory().WriteU32(rect + 8, static_cast<uint32_t>(x + static_cast<int32_t>(w)));
        ctx.Memory().WriteU32(rect + 12, static_cast<uint32_t>(y + static_cast<int32_t>(h)));
        return 1;
    });

    d.Register("user32.dll", "AdjustWindowRect", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "AdjustWindowRectEx", CallingConv::Stdcall, 4, [](HleContext&) -> uint64_t { return 1; });

    d.Register("user32.dll", "SetWindowTextA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window)) {
            win->title = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(1)));
            return 1;
        }
        return 0;
    });
    d.Register("user32.dll", "SetWindowTextW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window)) {
            win->title = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(1)));
            return 1;
        }
        return 0;
    });

    auto get_win_long = [](HleContext& ctx) -> uint64_t {
        auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window);
        int idx = ctx.ArgI32(1);
        if (!win) return 0;
        if (idx == -16) return win->style;
        if (idx == -20) return win->ex_style;
        if (idx == -21) return win->user_data;
        if (idx == -4) return win->wndproc;
        return 0;
    };
    auto set_win_long = [](HleContext& ctx) -> uint64_t {
        auto win = ctx.GetEmulator().Handles().Get<WindowObj>(ctx.Arg(0), HandleKind::Window);
        int idx = ctx.ArgI32(1);
        uint64_t val = ctx.Arg(2);
        if (!win) return 0;
        uint64_t prev = 0;
        if (idx == -16) { prev = win->style; win->style = static_cast<uint32_t>(val); }
        else if (idx == -20) { prev = win->ex_style; win->ex_style = static_cast<uint32_t>(val); }
        else if (idx == -21) { prev = win->user_data; win->user_data = val; }
        else if (idx == -4) { prev = win->wndproc; win->wndproc = val; }
        return prev;
    };
    d.Register("user32.dll", "GetWindowLongA", CallingConv::Stdcall, 2, get_win_long);
    d.Register("user32.dll", "GetWindowLongW", CallingConv::Stdcall, 2, get_win_long);
    d.Register("user32.dll", "GetWindowLongPtrA", CallingConv::Stdcall, 2, get_win_long);
    d.Register("user32.dll", "GetWindowLongPtrW", CallingConv::Stdcall, 2, get_win_long);
    d.Register("user32.dll", "SetWindowLongA", CallingConv::Stdcall, 3, set_win_long);
    d.Register("user32.dll", "SetWindowLongW", CallingConv::Stdcall, 3, set_win_long);
    d.Register("user32.dll", "SetWindowLongPtrA", CallingConv::Stdcall, 3, set_win_long);
    d.Register("user32.dll", "SetWindowLongPtrW", CallingConv::Stdcall, 3, set_win_long);

    // --- Message Loop ---
    d.Register("user32.dll", "PeekMessageA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t { return PeekMessageImpl(ctx); });
    d.Register("user32.dll", "PeekMessageW", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t { return PeekMessageImpl(ctx); });
    d.Register("user32.dll", "GetMessageA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t { return GetMessageImpl(ctx); });
    d.Register("user32.dll", "GetMessageW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t { return GetMessageImpl(ctx); });
    d.Register("user32.dll", "TranslateMessage", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "DispatchMessageA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t { return DispatchMessageImpl(ctx); });
    d.Register("user32.dll", "DispatchMessageW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t { return DispatchMessageImpl(ctx); });

    auto def_wnd_proc = [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        uint32_t msg = static_cast<uint32_t>(ctx.Arg(1));
        if (msg == WM_CLOSE) {
            if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(hwnd, HandleKind::Window)) {
                if (win->wndproc != 0) {
                    ctx.CallGuestFunction(win->wndproc, {hwnd, WM_DESTROY, 0, 0});
                }
            }
        }
        return 0;
    };
    d.Register("user32.dll", "DefWindowProcA", CallingConv::Stdcall, 4, def_wnd_proc);
    d.Register("user32.dll", "DefWindowProcW", CallingConv::Stdcall, 4, def_wnd_proc);

    d.Register("user32.dll", "PostQuitMessage", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto st = GetU32State(ctx.GetEmulator());
        st->quit_posted = true;
        st->quit_code = ctx.ArgI32(0);
        QueuedMsg q{};
        q.hwnd = st->primary_hwnd;
        q.message = WM_QUIT;
        q.wparam = static_cast<uint64_t>(st->quit_code);
        PushMsgBounded(st->msg_queue, q);
        return 0;
    });

    auto post_msg = [](HleContext& ctx) -> uint64_t {
        auto st = GetU32State(ctx.GetEmulator());
        QueuedMsg m{};
        m.hwnd = ctx.Arg(0);
        m.message = static_cast<uint32_t>(ctx.Arg(1));
        m.wparam = ctx.Arg(2);
        m.lparam = ctx.Arg(3);
        PushMsgBounded(st->msg_queue, m);
        return 1;
    };
    d.Register("user32.dll", "PostMessageA", CallingConv::Stdcall, 4, post_msg);
    d.Register("user32.dll", "PostMessageW", CallingConv::Stdcall, 4, post_msg);

    auto send_msg = [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(hwnd, HandleKind::Window)) {
            if (win->wndproc != 0) {
                return ctx.CallGuestFunction(win->wndproc, {hwnd, ctx.Arg(1), ctx.Arg(2), ctx.Arg(3)});
            }
        }
        return 0;
    };
    d.Register("user32.dll", "SendMessageA", CallingConv::Stdcall, 4, send_msg);
    d.Register("user32.dll", "SendMessageW", CallingConv::Stdcall, 4, send_msg);

    // --- Input ---
    auto is_vk_down = [](Emulator& emu, int vk) -> bool {
        auto* inp = emu.InputBackend();
        if (!inp) return false;
        if (vk == 0x01 || vk == 0x02 || vk == 0x04) {
            auto st = GetU32State(emu);
            uint32_t btns = st->prev_mouse.buttons;
            if (vk == 0x01) return (btns & 1U) != 0;
            if (vk == 0x02) return (btns & 2U) != 0;
            if (vk == 0x04) return (btns & 4U) != 0;
        }
        uint8_t dik_code = VkToDik(static_cast<uint32_t>(vk));
        if (dik_code == 0) return false;
        uint8_t keys[256] = {};
        inp->GetKeyboardState(keys);
        return (keys[dik_code] & 0x80) != 0;
    };

    d.Register("user32.dll", "GetAsyncKeyState", CallingConv::Stdcall, 1, [is_vk_down](HleContext& ctx) -> uint64_t {
        if (auto* inp = ctx.GetEmulator().InputBackend()) inp->Poll();
        return is_vk_down(ctx.GetEmulator(), ctx.ArgI32(0)) ? 0x8001ULL : 0ULL;
    });
    d.Register("user32.dll", "GetKeyState", CallingConv::Stdcall, 1, [is_vk_down](HleContext& ctx) -> uint64_t {
        return is_vk_down(ctx.GetEmulator(), ctx.ArgI32(0)) ? 0x8000ULL : 0ULL;
    });
    d.Register("user32.dll", "GetKeyboardState", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t out_ptr = ctx.Arg(0);
        if (!out_ptr) return 0;
        std::array<uint8_t, 256> buf{};
        if (auto* inp = ctx.GetEmulator().InputBackend()) {
            uint8_t dik_keys[256] = {};
            inp->GetKeyboardState(dik_keys);
            auto st = GetU32State(ctx.GetEmulator());
            uint32_t btns = st->prev_mouse.buttons;
            if (btns & 1U) buf[0x01] = 0x80;
            if (btns & 2U) buf[0x02] = 0x80;
            if (btns & 4U) buf[0x04] = 0x80;
            for (int vk = 1; vk < 256; ++vk) {
                uint8_t d = VkToDik(static_cast<uint32_t>(vk));
                if (d != 0 && (dik_keys[d] & 0x80U) != 0) {
                    buf[static_cast<size_t>(vk)] = 0x80;
                }
            }
        }
        ctx.Memory().WriteBytes(out_ptr, buf.data(), buf.size());
        return 1;
    });
    d.Register("user32.dll", "GetCursorPos", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t pt = ctx.Arg(0);
        if (!pt) return 0;
        MouseState ms{};
        if (auto* inp = ctx.GetEmulator().InputBackend()) inp->GetMouseState(ms);
        ctx.Memory().WriteU32(pt + 0, static_cast<uint32_t>(ms.x));
        ctx.Memory().WriteU32(pt + 4, static_cast<uint32_t>(ms.y));
        return 1;
    });
    d.Register("user32.dll", "ScreenToClient", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "ClientToScreen", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "ShowCursor", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto st = GetU32State(ctx.GetEmulator());
        if (ctx.Arg(0)) ++st->cursor_count;
        else --st->cursor_count;
        return static_cast<uint64_t>(static_cast<int64_t>(st->cursor_count));
    });
    d.Register("user32.dll", "GetSystemMetrics", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        int idx = ctx.ArgI32(0);
        if (idx == 0) return 640;  // SM_CXSCREEN
        if (idx == 1) return 480;  // SM_CYSCREEN
        return 0;
    });
    d.Register("user32.dll", "MessageBoxA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        std::string text = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(1)));
        std::string cap = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(2)));
        ctx.GetEmulator().Log(LogLevel::Info, "[MessageBoxA] " + cap + ": " + text);
        return 1;  // IDOK
    });
    d.Register("user32.dll", "MessageBoxW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        std::string text = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(1)));
        std::string cap = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(2)));
        ctx.GetEmulator().Log(LogLevel::Info, "[MessageBoxW] " + cap + ": " + text);
        return 1;  // IDOK
    });
    d.Register("user32.dll", "LoadIconA", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "LoadIconW", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "LoadCursorA", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "LoadCursorW", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });

    // --- GDI Window DC / Paint / FillRect (hosted in user32.dll) ---
    d.Register("user32.dll", "GetDC", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(hwnd, HandleKind::Window)) {
            return win->default_dc;
        }
        auto gdi_st = GetOrCreateGdiState(ctx.GetEmulator());
        auto dc = std::make_shared<GdiDC>();
        dc->hwnd = hwnd;
        dc->selected_brush = gdi_st->stock_white_brush;
        dc->selected_font = gdi_st->stock_default_font;
        dc->is_memory_dc = false;
        return ctx.GetEmulator().Handles().Allocate(HandleKind::DC, dc);
    });
    d.Register("user32.dll", "ReleaseDC", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });

    d.Register("user32.dll", "BeginPaint", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        uint64_t lpPaint = ctx.Arg(1);
        uint64_t hdc = 0;
        uint32_t w = 640, h = 480;
        if (auto win = ctx.GetEmulator().Handles().Get<WindowObj>(hwnd, HandleKind::Window)) {
            hdc = win->default_dc;
            w = win->width;
            h = win->height;
        } else {
            auto gdi_st = GetOrCreateGdiState(ctx.GetEmulator());
            auto dc = std::make_shared<GdiDC>();
            dc->hwnd = hwnd;
            dc->selected_brush = gdi_st->stock_white_brush;
            dc->selected_font = gdi_st->stock_default_font;
            hdc = ctx.GetEmulator().Handles().Allocate(HandleKind::DC, dc);
        }
        if (lpPaint) {
            ctx.Memory().ZeroFill(lpPaint, ctx.Is64Bit() ? 72 : 64);
            ctx.Memory().WritePointer(lpPaint + 0, hdc);
            size_t rect_off = ctx.Is64Bit() ? 12 : 8;
            ctx.Memory().WriteU32(lpPaint + rect_off + 8, w);
            ctx.Memory().WriteU32(lpPaint + rect_off + 12, h);
        }
        return hdc;
    });
    d.Register("user32.dll", "EndPaint", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });

    d.Register("user32.dll", "FillRect", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint64_t rect_ptr = ctx.Arg(1);
        uint64_t hbr = ctx.Arg(2);
        if (!dc || !rect_ptr || hbr == 0) return 0;

        uint32_t color_bgr = 0;
        if (hbr >= 1 && hbr <= 31) {
            const uint32_t sys_color = static_cast<uint32_t>(hbr - 1);
            switch (sys_color) {
                case 5:   // COLOR_WINDOW
                case 9:   // COLOR_CAPTIONTEXT
                case 14:  // COLOR_HIGHLIGHTTEXT
                case 20:  // COLOR_BTNHIGHLIGHT
                    color_bgr = 0x00FFFFFFU;
                    break;
                case 4:   // COLOR_MENU
                case 15:  // COLOR_BTNFACE / COLOR_3DFACE
                case 30:  // COLOR_MENUBAR
                    color_bgr = 0x00C8D0D4U;
                    break;
                case 12:  // COLOR_APPWORKSPACE
                case 16:  // COLOR_BTNSHADOW
                case 17:  // COLOR_GRAYTEXT
                    color_bgr = 0x00808080U;
                    break;
                case 13:  // COLOR_HIGHLIGHT
                    color_bgr = 0x006A240AU;
                    break;
                case 24:  // COLOR_INFOBK
                    color_bgr = 0x00E1FFFFU;
                    break;
                default:
                    color_bgr = 0x00000000U;
                    break;
            }
        } else {
            auto brush = ctx.GetEmulator().Handles().Get<GdiBrush>(hbr, HandleKind::Brush);
            if (!brush) return 0;
            color_bgr = brush->color_bgr;
        }

        int32_t left = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 0));
        int32_t top = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 4));
        int32_t right = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 8));
        int32_t bottom = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 12));

        if (dc->selected_bitmap != 0) {
            auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dc->selected_bitmap, HandleKind::Bitmap);
            if (bmp) {
                GdiFillRectOnBitmap(ctx.GetEmulator(), *bmp, left, top, right, bottom, color_bgr);
            }
        }
        return 1;
    });

    d.Register("user32.dll", "SystemParametersInfoA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t action = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t pv = ctx.Arg(2);
        if (pv) {
            if (action == 0x0030U) {  // SPI_GETWORKAREA
                ctx.Memory().WriteU32(pv + 0, 0);
                ctx.Memory().WriteU32(pv + 4, 0);
                ctx.Memory().WriteU32(pv + 8, 640);
                ctx.Memory().WriteU32(pv + 12, 480);
            } else if (action == 0x0010U || action == 0x000EU) {  // SPI_GETSCREENSAVEACTIVE / TIMEOUT
                ctx.Memory().WriteU32(pv, 0);
            }
        }
        return 1;
    });
    d.Register("user32.dll", "GetForegroundWindow", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return GetU32State(ctx.GetEmulator())->primary_hwnd;
    });
    d.Register("user32.dll", "GetWindowThreadProcessId", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), 1000U);
        return 1001U;
    });
    d.Register("user32.dll", "AttachThreadInput", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "SetActiveWindow", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t hwnd = ctx.Arg(0);
        return hwnd ? hwnd : GetU32State(ctx.GetEmulator())->primary_hwnd;
    });
    d.Register("user32.dll", "SetTimer", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint64_t id = ctx.Arg(1);
        return id ? id : 1ULL;
    });
    d.Register("user32.dll", "KillTimer", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "SetKeyboardState", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "WINNLSEnableIME", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    auto post_thread_msg = [](HleContext& ctx) -> uint64_t {
        uint32_t tid = static_cast<uint32_t>(ctx.Arg(0));
        uint32_t msg = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t wp = ctx.Arg(2);
        uint64_t lp = ctx.Arg(3);
        if (ctx.GetEmulator().PostGuestThreadMessage(tid, msg, wp, lp)) {
            return 1;
        }
        auto st = GetU32State(ctx.GetEmulator());
        QueuedMsg m{};
        m.hwnd = st->primary_hwnd;
        m.message = msg;
        m.wparam = wp;
        m.lparam = lp;
        PushMsgBounded(st->msg_queue, m);
        return 1;
    };
    d.Register("user32.dll", "PostThreadMessageA", CallingConv::Stdcall, 4, post_thread_msg);
    d.Register("user32.dll", "PostThreadMessageW", CallingConv::Stdcall, 4, post_thread_msg);
    d.Register("user32.dll", "MsgWaitForMultipleObjects", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint32_t count = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t p_handles = ctx.Arg(1);
        bool wait_all = ctx.Arg(2) != 0;
        uint32_t timeout_ms = static_cast<uint32_t>(ctx.Arg(3));
        uint32_t wake_mask = static_cast<uint32_t>(ctx.Arg(4));

        std::vector<uint64_t> handles;
        if (count > 0 && p_handles) {
            uint32_t safe_cnt = std::min<uint32_t>(count, 64);
            handles.reserve(safe_cnt);
            size_t ptr_sz = ctx.Memory().PointerSize();
            for (uint32_t i = 0; i < safe_cnt; ++i) {
                handles.push_back(ctx.Memory().ReadPointer(p_handles + i * ptr_sz));
            }
        }

        auto& emu = ctx.GetEmulator();
        uint64_t ret = 0;
        if (emu.IsOnWorkerThread()) {
            auto worker = emu.ActiveWorkerThread();
            size_t qsz = worker ? worker->msg_queue.size() : 0;
            if (emu.TrySatisfyWait(handles, wait_all, wake_mask != 0, qsz, ret)) {
                return ret;
            }
            if (timeout_ms == 0) {
                return 0x102ULL;  // WAIT_TIMEOUT
            }
            emu.SuspendCurrentWorker(ThreadWaitKind::MsgWaitObjects, std::move(handles), wait_all, wake_mask, timeout_ms);
            return 0x102ULL;
        }

        auto st = GetU32State(emu);
        if (emu.TrySatisfyWait(handles, wait_all, wake_mask != 0, st->msg_queue.size(), ret)) {
            return ret;
        }
        if (timeout_ms == 0) {
            return emu.HasActiveGuestThreads() ? 0x102ULL : static_cast<uint64_t>(handles.size());
        }
        emu.StepCooperativeTasks();
        if (emu.TrySatisfyWait(handles, wait_all, wake_mask != 0, st->msg_queue.size(), ret)) {
            return ret;
        }
        return static_cast<uint64_t>(handles.size());
    });
    d.Register("user32.dll", "SetCursor", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });

    // --- Dialog / Window / Text APIs (th12.exe compatibility) ---
    d.Register("user32.dll", "DialogBoxParamA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().LogOnceOrCount(
            LogLevel::Info, "USER32:DialogBoxParamA",
            "[USER32] DialogBoxParamA auto-accepted (IDOK=1) to skip startup dialog");
        return 1;  // IDOK
    });
    d.Register("user32.dll", "DialogBoxParamW", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().LogOnceOrCount(
            LogLevel::Info, "USER32:DialogBoxParamW",
            "[USER32] DialogBoxParamW auto-accepted (IDOK=1) to skip startup dialog");
        return 1;  // IDOK
    });
    d.Register("user32.dll", "EndDialog", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("user32.dll", "GetDlgItem", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("user32.dll", "IsDlgButtonChecked", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("user32.dll", "FindWindowA", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("user32.dll", "FindWindowW", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("user32.dll", "SetForegroundWindow", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });

    auto draw_text_common = [](HleContext& ctx, bool wide) -> uint64_t {
        uint64_t hdc = ctx.Arg(0);
        uint64_t text_ptr = ctx.Arg(1);
        int32_t count = ctx.ArgI32(2);
        uint64_t rect_ptr = ctx.Arg(3);
        uint32_t format = static_cast<uint32_t>(ctx.Arg(4));
        std::u16string u16;
        if (text_ptr && count != 0) {
            if (wide) {
                if (count < 0) {
                    u16 = ctx.Memory().ReadWString(text_ptr, 4096);
                } else {
                    size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
                    std::vector<uint8_t> raw(n * 2);
                    ctx.Memory().ReadBytes(text_ptr, raw.data(), raw.size());
                    u16.reserve(n);
                    for (size_t i = 0; i < n; ++i) {
                        uint16_t ch = static_cast<uint16_t>(raw[i * 2]) |
                                      (static_cast<uint16_t>(raw[i * 2 + 1]) << 8);
                        if (ch == 0) break;
                        u16.push_back(static_cast<char16_t>(ch));
                    }
                }
            } else {
                std::string bytes;
                if (count < 0) {
                    bytes = ctx.Memory().ReadCString(text_ptr, 4096);
                } else {
                    size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
                    bytes.resize(n);
                    ctx.Memory().ReadBytes(text_ptr, bytes.data(), n);
                    size_t nul = bytes.find('\0');
                    if (nul != std::string::npos) bytes.resize(nul);
                }
                u16 = Cp932ToUtf16(bytes);
            }
        }
        return static_cast<uint64_t>(GdiDrawTextUtf16(ctx.GetEmulator(), hdc, u16, rect_ptr, format));
    };
    d.Register("user32.dll", "DrawTextA", CallingConv::Stdcall, 5, [draw_text_common](HleContext& ctx) -> uint64_t {
        return draw_text_common(ctx, false);
    });
    d.Register("user32.dll", "DrawTextW", CallingConv::Stdcall, 5, [draw_text_common](HleContext& ctx) -> uint64_t {
        return draw_text_common(ctx, true);
    });

    auto tabbed_text_out = [](HleContext& ctx, bool wide) -> uint64_t {
        uint64_t hdc = ctx.Arg(0);
        int32_t x = ctx.ArgI32(1);
        int32_t y = ctx.ArgI32(2);
        uint64_t text_ptr = ctx.Arg(3);
        int32_t count = ctx.ArgI32(4);
        std::u16string u16;
        if (text_ptr && count != 0) {
            if (wide) {
                if (count < 0) {
                    u16 = ctx.Memory().ReadWString(text_ptr, 4096);
                } else {
                    size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
                    std::vector<uint8_t> raw(n * 2);
                    ctx.Memory().ReadBytes(text_ptr, raw.data(), raw.size());
                    for (size_t i = 0; i < n; ++i) {
                        uint16_t ch = static_cast<uint16_t>(raw[i * 2]) |
                                      (static_cast<uint16_t>(raw[i * 2 + 1]) << 8);
                        if (ch == 0) break;
                        u16.push_back(static_cast<char16_t>(ch));
                    }
                }
            } else {
                std::string bytes;
                if (count < 0) {
                    bytes = ctx.Memory().ReadCString(text_ptr, 4096);
                } else {
                    size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
                    bytes.resize(n);
                    ctx.Memory().ReadBytes(text_ptr, bytes.data(), n);
                    size_t nul = bytes.find('\0');
                    if (nul != std::string::npos) bytes.resize(nul);
                }
                u16 = Cp932ToUtf16(bytes);
            }
        }
        int32_t w = 0, h = 0;
        GdiTextOutUtf16(ctx.GetEmulator(), hdc, x, y, u16,
                        wide ? "TabbedTextOutW" : "TabbedTextOutA", &w, &h);
        return (static_cast<uint64_t>(h & 0xFFFF) << 16) | static_cast<uint64_t>(w & 0xFFFF);
    };
    d.Register("user32.dll", "TabbedTextOutA", CallingConv::Stdcall, 8, [tabbed_text_out](HleContext& ctx) -> uint64_t {
        return tabbed_text_out(ctx, false);
    });
    d.Register("user32.dll", "TabbedTextOutW", CallingConv::Stdcall, 8, [tabbed_text_out](HleContext& ctx) -> uint64_t {
        return tabbed_text_out(ctx, true);
    });
}

}  // namespace aetherwin::hle
