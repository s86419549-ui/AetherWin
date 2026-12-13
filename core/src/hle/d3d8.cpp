#include "aetherwin/hle/d3d8.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/d3d_common.hpp"

namespace aetherwin::hle {

namespace {

uint64_t CreateTexture8Com(Emulator& emu, std::shared_ptr<D3DTextureImpl> tex) {
    // IDirect3DTexture8 has 18 methods (GetLevelCount=13, GetLevelDesc=14, GetSurfaceLevel=15, LockRect=16, UnlockRect=17)
    std::vector<ComMethodDesc> m(18);
    for (auto& e : m) e.arg_count_with_this = 1;
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[13] = {"GetLevelCount", 1, [](HleContext&) -> uint64_t { return 1; }};
    m[14] = {"GetLevelDesc", 3, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(2);
        if (t && p) {
            ctx.Memory().ZeroFill(p, 32);
            ctx.Memory().WriteU32(p + 0, t->format);
            ctx.Memory().WriteU32(p + 20, t->width);
            ctx.Memory().WriteU32(p + 24, t->height);
        }
        return 0;
    }};
    m[16] = {"LockRect", 5, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t pLocked = ctx.Arg(2);
        if (!t || !pLocked) return 0x80070057ULL;
        if (!t->guest_lock_buf) {
            t->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(t->pitch) * t->height, true);
        }
        ctx.Memory().WriteU32(pLocked + 0, t->pitch);
        ctx.Memory().WritePointer(pLocked + (ctx.Is64Bit() ? 8 : 4), t->guest_lock_buf);
        return 0;
    }};
    m[17] = {"UnlockRect", 2, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        if (t && t->guest_lock_buf && t->backend_handle) {
            size_t raw_sz = static_cast<size_t>(t->pitch) * t->height;
            std::vector<uint8_t> raw(raw_sz);
            ctx.Memory().ReadBytes(t->guest_lock_buf, raw.data(), raw_sz);
            std::vector<uint8_t> rgba;
            D3DDeviceState::ConvertTextureToRgba8888(t->format, raw.data(), t->pitch, t->width, t->height, rgba);
            if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                rb->UpdateTexture(t->backend_handle, rgba.data(), t->width, t->height);
            }
        }
        return 0;
    }};
    return GetComStore(emu)->CreateObject(emu, "IDirect3DTexture8", m, std::move(tex));
}

uint64_t CreateBuffer8Com(Emulator& emu, const char* iface_name, std::shared_ptr<D3DBufferImpl> buf) {
    std::vector<ComMethodDesc> m(13);
    for (auto& e : m) e.arg_count_with_this = 1;
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[10] = {"Lock", 5, [](HleContext& ctx) -> uint64_t {
        auto b = GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(0));
        uint32_t off = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t ppb = ctx.Arg(3);
        if (!b || !ppb) return 0x80070057ULL;
        ctx.Memory().WritePointer(ppb, b->guest_buf + off);
        return 0;
    }};
    m[11] = {"Unlock", 1, [](HleContext&) -> uint64_t { return 0; }};
    return GetComStore(emu)->CreateObject(emu, iface_name, m, std::move(buf));
}

uint64_t CreateDevice8Com(Emulator& emu, uint32_t width, uint32_t height) {
    auto state = std::make_shared<D3DDeviceState>(emu, width, height);

    static constexpr uint32_t kArgCounts8[97] = {
        3,1,1,1,1,2,2,2,2,2,4,4,2,3,2,5,4,2,3,2,
        8,9,7,6,6,7,7,5,5,3,2,3,2,2,1,1,7,3,3,3,
        2,2,2,2,3,3,3,3,3,3,3,3,1,2,2,2,2,3,2,2,
        3,3,4,4,2,4,3,3,2,2,4,6,5,9,6,5,2,2,2,4,
        4,4,4,4,4,3,3,3,2,2,2,4,4,4,4,4,2
    };

    std::vector<ComMethodDesc> m(97);
    for (size_t i = 0; i < 97; ++i) {
        m[i].name = "Slot8_" + std::to_string(i);
        m[i].arg_count_with_this = kArgCounts8[i];
    }

    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[3] = {"TestCooperativeLevel", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[14] = {"Reset", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pp = ctx.Arg(1);
        if (dev && pp) {
            dev->SetViewport(0, 0, std::max<uint32_t>(1, ctx.Memory().ReadU32(pp)),
                             std::max<uint32_t>(1, ctx.Memory().ReadU32(pp + 4)));
        }
        return 0;
    }};
    m[15] = {"Present", 5, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->Present();
        return 0;
    }};
    m[20] = {"CreateTexture", 8, [](HleContext& ctx) -> uint64_t {
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(5));
        uint64_t pptex = ctx.Arg(7);
        if (!pptex) return 0x80070057ULL;
        auto tex = std::make_shared<D3DTextureImpl>();
        tex->width = w;
        tex->height = h;
        tex->format = fmt;
        uint32_t bpp = (fmt == kD3dFmtA4R4G4B4 || fmt == kD3dFmtA1R5G5B5 || fmt == kD3dFmtR5G6B5) ? 2 : 4;
        tex->pitch = w * bpp;
        if (auto* rb = ctx.GetEmulator().RenderBackend()) {
            tex->backend_handle = rb->CreateTexture(w, h);
        }
        ctx.Memory().WritePointer(pptex, CreateTexture8Com(ctx.GetEmulator(), tex));
        return 0;
    }};
    m[23] = {"CreateVertexBuffer", 6, [](HleContext& ctx) -> uint64_t {
        uint32_t len = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t fvf = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppvb = ctx.Arg(5);
        if (!ppvb) return 0x80070057ULL;
        auto vb = std::make_shared<D3DBufferImpl>();
        vb->length = len;
        vb->fvf = fvf;
        vb->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppvb, CreateBuffer8Com(ctx.GetEmulator(), "IDirect3DVertexBuffer8", vb));
        return 0;
    }};
    m[24] = {"CreateIndexBuffer", 6, [](HleContext& ctx) -> uint64_t {
        uint32_t len = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppib = ctx.Arg(5);
        if (!ppib) return 0x80070057ULL;
        auto ib = std::make_shared<D3DBufferImpl>();
        ib->length = len;
        ib->format = fmt;
        ib->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppib, CreateBuffer8Com(ctx.GetEmulator(), "IDirect3DIndexBuffer8", ib));
        return 0;
    }};
    m[34] = {"BeginScene", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->BeginScene();
        return 0;
    }};
    m[35] = {"EndScene", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->EndScene();
        return 0;
    }};
    m[36] = {"Clear", 7, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->Clear(static_cast<uint32_t>(ctx.Arg(3)), static_cast<uint32_t>(ctx.Arg(4)), ctx.ArgF32(5));
        }
        return 0;
    }};
    m[37] = {"SetTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) {
            std::array<float, 16> mat{};
            ctx.Memory().ReadBytes(ctx.Arg(2), mat.data(), sizeof(mat));
            dev->SetTransform(static_cast<uint32_t>(ctx.Arg(1)), mat);
        }
        return 0;
    }};
    m[40] = {"SetViewport", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pvp = ctx.Arg(1);
        if (dev && pvp) {
            dev->SetViewport(ctx.Memory().ReadU32(pvp + 0), ctx.Memory().ReadU32(pvp + 4),
                             ctx.Memory().ReadU32(pvp + 8), ctx.Memory().ReadU32(pvp + 12));
        }
        return 0;
    }};
    m[50] = {"SetRenderState", 3, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetRenderState(static_cast<uint32_t>(ctx.Arg(1)), static_cast<uint32_t>(ctx.Arg(2)));
        }
        return 0;
    }};
    m[61] = {"SetTexture", 3, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            auto tex = ctx.Arg(2) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(2)) : nullptr;
            dev->SetTexture(static_cast<uint32_t>(ctx.Arg(1)), tex);
        }
        return 0;
    }};
    m[63] = {"SetTextureStageState", 4, [](HleContext&) -> uint64_t { return 0; }};
    m[70] = {"DrawPrimitive", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawPrimitive(static_cast<uint32_t>(ctx.Arg(1)),
                               static_cast<uint32_t>(ctx.Arg(2)),
                               static_cast<uint32_t>(ctx.Arg(3)));
        }
        return 0;
    }};
    m[71] = {"DrawIndexedPrimitive", 6, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawIndexedPrimitive(static_cast<uint32_t>(ctx.Arg(1)), 0,
                                      static_cast<uint32_t>(ctx.Arg(2)),
                                      static_cast<uint32_t>(ctx.Arg(3)),
                                      static_cast<uint32_t>(ctx.Arg(4)),
                                      static_cast<uint32_t>(ctx.Arg(5)));
        }
        return 0;
    }};
    m[72] = {"DrawPrimitiveUP", 5, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawPrimitiveUP(static_cast<uint32_t>(ctx.Arg(1)),
                                 static_cast<uint32_t>(ctx.Arg(2)),
                                 ctx.Arg(3),
                                 static_cast<uint32_t>(ctx.Arg(4)));
        }
        return 0;
    }};
    m[73] = {"DrawIndexedPrimitiveUP", 9, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawIndexedPrimitiveUP(static_cast<uint32_t>(ctx.Arg(1)),
                                        static_cast<uint32_t>(ctx.Arg(2)),
                                        static_cast<uint32_t>(ctx.Arg(3)),
                                        static_cast<uint32_t>(ctx.Arg(4)),
                                        ctx.Arg(5),
                                        static_cast<uint32_t>(ctx.Arg(6)),
                                        ctx.Arg(7),
                                        static_cast<uint32_t>(ctx.Arg(8)));
        }
        return 0;
    }};
    m[76] = {"SetVertexShader", 2, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetFVF(static_cast<uint32_t>(ctx.Arg(1)));  // D3D8 passes FVF handle directly
        }
        return 0;
    }};
    m[83] = {"SetStreamSource", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            auto vb = ctx.Arg(2) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(2)) : nullptr;
            dev->SetStreamSource(static_cast<uint32_t>(ctx.Arg(1)), vb, 0, static_cast<uint32_t>(ctx.Arg(3)));
        }
        return 0;
    }};
    m[85] = {"SetIndices", 3, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            auto ib = ctx.Arg(1) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(1)) : nullptr;
            dev->SetIndices(ib, static_cast<uint32_t>(ctx.Arg(2)));
        }
        return 0;
    }};

    return GetComStore(emu)->CreateObject(emu, "IDirect3DDevice8", m, std::move(state));
}

uint64_t CreateDirect3D8Com(Emulator& emu) {
    auto impl = std::make_shared<int>(1);
    std::vector<ComMethodDesc> m = {
        {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
            GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
            return 0;
        }},
        {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }},
        {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }},
        {"RegisterSoftwareDevice", 2, [](HleContext&) -> uint64_t { return 0; }},
        {"GetAdapterCount", 1, [](HleContext&) -> uint64_t { return 1; }},
        {"GetAdapterIdentifier", 4, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(3)) ctx.Memory().ZeroFill(ctx.Arg(3), 1024);
            return 0;
        }},
        {"GetAdapterModeCount", 2, [](HleContext&) -> uint64_t { return 1; }},
        {"EnumAdapterModes", 4, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(3);
            if (p) {
                ctx.Memory().WriteU32(p + 0, 640);
                ctx.Memory().WriteU32(p + 4, 480);
                ctx.Memory().WriteU32(p + 8, 60);
                ctx.Memory().WriteU32(p + 12, kD3dFmtX8R8G8B8);
            }
            return 0;
        }},
        {"GetAdapterDisplayMode", 3, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(2);
            if (p) {
                ctx.Memory().WriteU32(p + 0, 640);
                ctx.Memory().WriteU32(p + 4, 480);
                ctx.Memory().WriteU32(p + 8, 60);
                ctx.Memory().WriteU32(p + 12, kD3dFmtX8R8G8B8);
            }
            return 0;
        }},
        {"CheckDeviceType", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDeviceFormat", 7, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDeviceMultiSampleType", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDepthStencilMatch", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"GetDeviceCaps", 4, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(3)) ctx.Memory().ZeroFill(ctx.Arg(3), 260);
            return 0;
        }},
        {"GetAdapterMonitor", 2, [](HleContext&) -> uint64_t { return 1; }},
        {"CreateDevice", 7, [](HleContext& ctx) -> uint64_t {
            uint64_t ppp = ctx.Arg(5);
            uint64_t ppdev = ctx.Arg(6);
            if (!ppdev) return 0x80070057ULL;
            uint32_t w = 640, h = 480;
            if (ppp) {
                uint32_t pw = ctx.Memory().ReadU32(ppp + 0);
                uint32_t ph = ctx.Memory().ReadU32(ppp + 4);
                if (pw > 0 && pw <= 8192) w = pw;
                if (ph > 0 && ph <= 8192) h = ph;
            }
            ctx.Memory().WritePointer(ppdev, CreateDevice8Com(ctx.GetEmulator(), w, h));
            return 0;
        }},
    };
    return GetComStore(emu)->CreateObject(emu, "IDirect3D8", m, impl);
}

}  // namespace

void RegisterDirect3D8(Emulator& emu) {
    auto& d = emu.Dispatcher();
    d.Register("d3d8.dll", "Direct3DCreate8", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return CreateDirect3D8Com(ctx.GetEmulator());
    });
}

}  // namespace aetherwin::hle
