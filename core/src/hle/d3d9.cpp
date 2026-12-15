#include "aetherwin/hle/d3d9.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/d3d_common.hpp"

namespace aetherwin::hle {

namespace {

void SyncGuestBufferFromRgbaCache9(MemoryManager& mem, uint64_t buf, uint32_t fmt, uint32_t pitch,
                                   uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    if (!buf || rgba.size() < static_cast<size_t>(w) * h * 4) return;
    std::vector<uint8_t> encoded(static_cast<size_t>(pitch) * h, 0);
    D3DDeviceState::ConvertRgba8888ToTextureFormat(fmt, rgba.data(), w, h, encoded.data(), pitch);
    mem.WriteBytes(buf, encoded.data(), encoded.size());
}

uint64_t CreateSurface9Com(Emulator& emu, std::shared_ptr<D3DSurfaceImpl> surf) {
    static constexpr uint32_t kSurfArgs9[17] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 3, 2, 4, 1, 2, 2};
    std::vector<ComMethodDesc> m(17);
    for (size_t i = 0; i < 17; ++i) {
        m[i].name = "Surface9_Slot_" + std::to_string(i);
        m[i].arg_count_with_this = kSurfArgs9[i];
    }
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[12] = {"GetDesc", 2, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (s && p) {
            ctx.Memory().ZeroFill(p, 32);
            ctx.Memory().WriteU32(p + 0, s->format);
            ctx.Memory().WriteU32(p + 24, s->width);
            ctx.Memory().WriteU32(p + 28, s->height);
        }
        return 0;
    }};
    m[13] = {"LockRect", 4, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t locked = ctx.Arg(1);
        if (!s || !s->parent_tex || !locked) return 0x80070057ULL;
        auto tex = s->parent_tex;
        ++tex->lock_rect_count;
        if (!tex->guest_lock_buf) {
            tex->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(tex->pitch) * tex->height, true);
            if (!tex->rgba_cache.empty()) {
                SyncGuestBufferFromRgbaCache9(ctx.Memory(), tex->guest_lock_buf, tex->format, tex->pitch,
                                              tex->width, tex->height, tex->rgba_cache);
            }
        }
        ctx.Memory().WriteU32(locked + 0, tex->pitch);
        ctx.Memory().WritePointer(locked + (ctx.Is64Bit() ? 8 : 4), tex->guest_lock_buf);
        return 0;
    }};
    m[14] = {"UnlockRect", 1, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        if (s && s->parent_tex && s->parent_tex->guest_lock_buf && s->parent_tex->backend_handle) {
            auto tex = s->parent_tex;
            ++tex->unlock_rect_count;
            size_t raw_sz = static_cast<size_t>(tex->pitch) * tex->height;
            std::vector<uint8_t> raw(raw_sz);
            ctx.Memory().ReadBytes(tex->guest_lock_buf, raw.data(), raw_sz);
            std::vector<uint8_t> rgba;
            D3DDeviceState::ConvertTextureToRgba8888(tex->format, raw.data(), tex->pitch, tex->width, tex->height, rgba);
            if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                rb->UpdateTexture(tex->backend_handle, rgba.data(), tex->width, tex->height);
            }
        }
        return 0;
    }};
    return GetComStore(emu)->CreateObject(emu, "IDirect3DSurface9", m, std::move(surf));
}

uint64_t CreateTexture9Com(Emulator& emu, std::shared_ptr<D3DTextureImpl> tex) {
    static constexpr uint32_t kTexArgs9[22] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 2, 1, 1, 2, 1, 1, 3, 3, 5, 2, 2};
    std::vector<ComMethodDesc> m(22);
    for (size_t i = 0; i < 22; ++i) {
        m[i].name = "Texture9_Slot_" + std::to_string(i);
        m[i].arg_count_with_this = kTexArgs9[i];
    }
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[7] = {"SetPriority", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[8] = {"GetPriority", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[9] = {"PreLoad", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[10] = {"GetType", 1, [](HleContext&) -> uint64_t { return 3; }};
    m[13] = {"GetLevelCount", 1, [](HleContext&) -> uint64_t { return 1; }};
    m[17] = {"GetLevelDesc", 3, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(2);
        if (t && p) {
            ctx.Memory().ZeroFill(p, 32);
            ctx.Memory().WriteU32(p + 0, t->format);
            ctx.Memory().WriteU32(p + 24, t->width);
            ctx.Memory().WriteU32(p + 28, t->height);
        }
        return 0;
    }};
    m[18] = {"GetSurfaceLevel", 3, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t ppsurf = ctx.Arg(2);
        if (!t || !ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = t->width;
        s->height = t->height;
        s->format = t->format;
        s->parent_tex = t;
        ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[19] = {"LockRect", 5, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t pLocked = ctx.Arg(2);
        uint64_t pRect = ctx.Arg(3);
        if (!t || !pLocked) return 0x80070057ULL;
        ++t->lock_rect_count;
        if (!t->guest_lock_buf) {
            t->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(t->pitch) * t->height, true);
            if (!t->rgba_cache.empty()) {
                SyncGuestBufferFromRgbaCache9(ctx.Memory(), t->guest_lock_buf, t->format, t->pitch,
                                              t->width, t->height, t->rgba_cache);
            }
        }
        uint64_t byte_off = 0;
        if (pRect) {
            int32_t left = static_cast<int32_t>(ctx.Memory().ReadU32(pRect + 0));
            int32_t top = static_cast<int32_t>(ctx.Memory().ReadU32(pRect + 4));
            uint32_t cx = (left > 0) ? std::min<uint32_t>(static_cast<uint32_t>(left), t->width > 0 ? t->width - 1 : 0) : 0;
            uint32_t cy = (top > 0) ? std::min<uint32_t>(static_cast<uint32_t>(top), t->height > 0 ? t->height - 1 : 0) : 0;
            byte_off = static_cast<uint64_t>(cy) * t->pitch + static_cast<uint64_t>(cx) * D3DDeviceState::BytesPerPixel(t->format);
        }
        t->locked = true;
        ctx.Memory().WriteU32(pLocked + 0, t->pitch);
        ctx.Memory().WritePointer(pLocked + (ctx.Is64Bit() ? 8 : 4), t->guest_lock_buf + byte_off);
        return 0;
    }};
    m[20] = {"UnlockRect", 2, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        if (!t) return 0;
        t->locked = false;
        ++t->unlock_rect_count;
        if (t->guest_lock_buf && t->backend_handle) {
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
    m[21] = {"AddDirtyRect", 2, [](HleContext&) -> uint64_t { return 0; }};
    return GetComStore(emu)->CreateObject(emu, "IDirect3DTexture9", m, std::move(tex));
}

uint64_t CreateBuffer9Com(Emulator& emu, const char* iface_name, std::shared_ptr<D3DBufferImpl> buf) {
    static constexpr uint32_t kBufArgs9[14] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 5, 1, 2};
    std::vector<ComMethodDesc> m(14);
    for (size_t i = 0; i < 14; ++i) {
        m[i].name = std::string(iface_name) + "_Slot_" + std::to_string(i);
        m[i].arg_count_with_this = kBufArgs9[i];
    }
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[11] = {"Lock", 5, [](HleContext& ctx) -> uint64_t {
        auto b = GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(0));
        uint32_t offset = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t ppbData = ctx.Arg(3);
        if (!b || !ppbData) return 0x80070057ULL;
        ctx.Memory().WritePointer(ppbData, b->guest_buf + offset);
        return 0;
    }};
    m[12] = {"Unlock", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[13] = {"GetDesc", 2, [](HleContext& ctx) -> uint64_t {
        auto b = GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (b && p) {
            ctx.Memory().ZeroFill(p, 24);
            ctx.Memory().WriteU32(p + 0, b->format);
            ctx.Memory().WriteU32(p + 12, b->length);
            ctx.Memory().WriteU32(p + 16, b->fvf);
        }
        return 0;
    }};
    return GetComStore(emu)->CreateObject(emu, iface_name, m, std::move(buf));
}

uint64_t CreateDevice9Com(Emulator& emu, uint64_t parent_d3d9, uint32_t adapter, uint32_t dev_type,
                          uint64_t focus_hwnd, uint32_t behavior, uint32_t width, uint32_t height) {
    auto state = std::make_shared<D3DDeviceState>(emu, width, height);
    state->SetParentD3D(parent_d3d9);
    state->SetCreationParameters(adapter, dev_type, focus_hwnd, behavior);
    auto dev_ref = std::make_shared<ActiveD3DDeviceRef>();
    dev_ref->dev = state;
    emu.SetStateObject("active_d3d_device", dev_ref);

    static constexpr uint32_t kArgCounts[119] = {
        3,1,1,1,1,1,2,2,3,2,4,4,2,3,3,1,2,5,5,3,
        2,4,3,9,10,8,7,7,9,9,5,3,3,3,6,4,7,3,3,2,
        2,1,1,7,3,3,3,2,2,2,2,3,3,3,3,3,3,3,3,3,
        1,2,2,2,3,3,4,4,4,4,2,3,3,2,2,2,2,2,1,2,
        1,4,7,5,9,7,3,2,2,2,2,3,2,2,4,4,4,4,4,4,
        5,5,3,3,2,2,3,2,2,4,4,4,4,4,4,4,4,2,3
    };

    std::vector<ComMethodDesc> m(119);
    for (size_t i = 0; i < 119; ++i) {
        m[i].name = "Slot_" + std::to_string(i);
        m[i].arg_count_with_this = kArgCounts[i];
    }

    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[3] = {"TestCooperativeLevel", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[4] = {"GetAvailableTextureMem", 1, [](HleContext&) -> uint64_t { return 256U * 1024U * 1024U; }};
    m[6] = {"GetDirect3D", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t ppd3d = ctx.Arg(1);
        if (!dev || !ppd3d) return 0x80070057ULL;
        uint64_t parent = dev->ParentD3D();
        if (parent) GetComStore(ctx.GetEmulator())->AddRef(parent);
        ctx.Memory().WritePointer(ppd3d, parent);
        return 0;
    }};
    m[7] = {"GetDeviceCaps", 2, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(1);
        if (p) {
            ctx.Memory().ZeroFill(p, 304);
            ctx.Memory().WriteU32(p + 0, 1);       // D3DDEVTYPE_HAL
            ctx.Memory().WriteU32(p + 164, 4096);  // MaxTextureWidth
            ctx.Memory().WriteU32(p + 168, 4096);  // MaxTextureHeight
            ctx.Memory().WriteU32(p + 200, 8);     // MaxSimultaneousTextures
        }
        return 0;
    }};
    m[8] = {"GetDisplayMode", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t p = ctx.Arg(2);
        if (!p) return 0x80070057ULL;
        ctx.Memory().WriteU32(p + 0, dev ? dev->ViewportW() : 640);
        ctx.Memory().WriteU32(p + 4, dev ? dev->ViewportH() : 480);
        ctx.Memory().WriteU32(p + 8, 60);
        ctx.Memory().WriteU32(p + 12, kD3dFmtX8R8G8B8);
        return 0;
    }};
    m[9] = {"GetCreationParameters", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (!dev || !p) return 0x80070057ULL;
        ctx.Memory().WriteU32(p + 0, dev->AdapterOrdinal());
        ctx.Memory().WriteU32(p + 4, dev->DeviceType());
        if (ctx.Is64Bit()) {
            ctx.Memory().WriteU64(p + 8, dev->FocusWindow());
            ctx.Memory().WriteU32(p + 16, dev->BehaviorFlags());
        } else {
            ctx.Memory().WriteU32(p + 8, static_cast<uint32_t>(dev->FocusWindow()));
            ctx.Memory().WriteU32(p + 12, dev->BehaviorFlags());
        }
        return 0;
    }};
    m[10] = {"SetCursorProperties", 4, [](HleContext&) -> uint64_t { return 0; }};
    m[16] = {"Reset", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pp = ctx.Arg(1);
        if (dev && pp) {
            uint32_t w = std::max<uint32_t>(1, ctx.Memory().ReadU32(pp + 0));
            uint32_t h = std::max<uint32_t>(1, ctx.Memory().ReadU32(pp + 4));
            dev->SetViewport(0, 0, w, h);
        }
        return 0;
    }};
    m[17] = {"Present", 5, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev) dev->Present();
        return 0;
    }};
    m[18] = {"GetBackBuffer", 5, [](HleContext& ctx) -> uint64_t {
        uint64_t ppsurf = ctx.Arg(4);
        if (ppsurf) {
            auto s = std::make_shared<D3DSurfaceImpl>();
            ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        }
        return 0;
    }};
    m[23] = {"CreateTexture", 9, [](HleContext& ctx) -> uint64_t {
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(5));
        if (fmt == kD3dFmtUnknown) fmt = kD3dFmtA8R8G8B8;
        uint64_t pptex = ctx.Arg(7);
        if (!pptex) return 0x80070057ULL;
        auto tex = std::make_shared<D3DTextureImpl>();
        tex->width = w;
        tex->height = h;
        tex->format = fmt;
        tex->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
        if (auto* rb = ctx.GetEmulator().RenderBackend()) {
            tex->backend_handle = rb->CreateTexture(w, h);
        }
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->NotifyTextureCreated(w, h, fmt);
        }
        ctx.Memory().WritePointer(pptex, CreateTexture9Com(ctx.GetEmulator(), tex));
        return 0;
    }};
    m[26] = {"CreateVertexBuffer", 7, [](HleContext& ctx) -> uint64_t {
        uint32_t len = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t fvf = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppvb = ctx.Arg(5);
        if (!ppvb) return 0x80070057ULL;
        auto vb = std::make_shared<D3DBufferImpl>();
        vb->length = len;
        vb->fvf = fvf;
        vb->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppvb, CreateBuffer9Com(ctx.GetEmulator(), "IDirect3DVertexBuffer9", vb));
        return 0;
    }};
    m[27] = {"CreateIndexBuffer", 7, [](HleContext& ctx) -> uint64_t {
        uint32_t len = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppib = ctx.Arg(5);
        if (!ppib) return 0x80070057ULL;
        auto ib = std::make_shared<D3DBufferImpl>();
        ib->length = len;
        ib->format = fmt;
        ib->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppib, CreateBuffer9Com(ctx.GetEmulator(), "IDirect3DIndexBuffer9", ib));
        return 0;
    }};
    m[41] = {"BeginScene", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->BeginScene();
        return 0;
    }};
    m[42] = {"EndScene", 1, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->EndScene();
        return 0;
    }};
    m[43] = {"Clear", 7, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev) {
            uint32_t count = static_cast<uint32_t>(ctx.Arg(1));
            uint64_t p_rects = ctx.Arg(2);
            std::vector<D3DRect> rects;
            if (count > 0 && p_rects != 0) {
                uint32_t safe_cnt = std::min<uint32_t>(count, 64);
                rects.reserve(safe_cnt);
                for (uint32_t i = 0; i < safe_cnt; ++i) {
                    uint64_t r = p_rects + static_cast<uint64_t>(i) * 16;
                    D3DRect dr{};
                    dr.x1 = static_cast<int32_t>(ctx.Memory().ReadU32(r + 0));
                    dr.y1 = static_cast<int32_t>(ctx.Memory().ReadU32(r + 4));
                    dr.x2 = static_cast<int32_t>(ctx.Memory().ReadU32(r + 8));
                    dr.y2 = static_cast<int32_t>(ctx.Memory().ReadU32(r + 12));
                    rects.push_back(dr);
                }
            }
            dev->Clear(static_cast<uint32_t>(ctx.Arg(3)), static_cast<uint32_t>(ctx.Arg(4)),
                       ctx.ArgF32(5), rects);
        }
        return 0;
    }};
    m[44] = {"SetTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t st = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pmat = ctx.Arg(2);
        if (dev && pmat) {
            std::array<float, 16> mat{};
            ctx.Memory().ReadBytes(pmat, mat.data(), sizeof(mat));
            dev->SetTransform(st, mat);
        }
        return 0;
    }};
    m[45] = {"GetTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pmat = ctx.Arg(2);
        if (dev && pmat) {
            auto mat = dev->GetTransform(static_cast<uint32_t>(ctx.Arg(1)));
            ctx.Memory().WriteBytes(pmat, mat.data(), sizeof(mat));
        }
        return 0;
    }};
    m[46] = {"MultiplyTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pmat = ctx.Arg(2);
        if (dev && pmat) {
            std::array<float, 16> mat{};
            ctx.Memory().ReadBytes(pmat, mat.data(), sizeof(mat));
            dev->MultiplyTransform(static_cast<uint32_t>(ctx.Arg(1)), mat);
        }
        return 0;
    }};
    m[47] = {"SetViewport", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pvp = ctx.Arg(1);
        if (dev && pvp) {
            uint32_t minz_bits = ctx.Memory().ReadU32(pvp + 16);
            uint32_t maxz_bits = ctx.Memory().ReadU32(pvp + 20);
            float min_z = 0.0f, max_z = 1.0f;
            std::memcpy(&min_z, &minz_bits, sizeof(min_z));
            std::memcpy(&max_z, &maxz_bits, sizeof(max_z));
            dev->SetViewport(ctx.Memory().ReadU32(pvp + 0), ctx.Memory().ReadU32(pvp + 4),
                             ctx.Memory().ReadU32(pvp + 8), ctx.Memory().ReadU32(pvp + 12),
                             min_z, max_z);
        }
        return 0;
    }};
    m[48] = {"GetViewport", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pvp = ctx.Arg(1);
        if (!dev || !pvp) return 0x80070057ULL;
        uint32_t minz_bits = 0, maxz_bits = 0;
        float min_z = dev->ViewportMinZ();
        float max_z = dev->ViewportMaxZ();
        std::memcpy(&minz_bits, &min_z, sizeof(minz_bits));
        std::memcpy(&maxz_bits, &max_z, sizeof(maxz_bits));
        ctx.Memory().WriteU32(pvp + 0, dev->ViewportX());
        ctx.Memory().WriteU32(pvp + 4, dev->ViewportY());
        ctx.Memory().WriteU32(pvp + 8, dev->ViewportW());
        ctx.Memory().WriteU32(pvp + 12, dev->ViewportH());
        ctx.Memory().WriteU32(pvp + 16, minz_bits);
        ctx.Memory().WriteU32(pvp + 20, maxz_bits);
        return 0;
    }};
    m[49] = {"SetMaterial", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[51] = {"SetLight", 3, [](HleContext&) -> uint64_t { return 0; }};
    m[53] = {"LightEnable", 3, [](HleContext&) -> uint64_t { return 0; }};
    m[57] = {"SetRenderState", 3, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetRenderState(static_cast<uint32_t>(ctx.Arg(1)), static_cast<uint32_t>(ctx.Arg(2)));
        }
        return 0;
    }};
    m[58] = {"GetRenderState", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) ctx.Memory().WriteU32(ctx.Arg(2), dev->GetRenderState(static_cast<uint32_t>(ctx.Arg(1))));
        return 0;
    }};
    m[65] = {"SetTexture", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t stage = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t ptex = ctx.Arg(2);
        if (dev) {
            auto tex = ptex ? GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ptex) : nullptr;
            dev->SetTexture(stage, tex);
        }
        return 0;
    }};
    m[67] = {"SetTextureStageState", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetTextureStageState(static_cast<uint32_t>(ctx.Arg(1)),
                                      static_cast<uint32_t>(ctx.Arg(2)),
                                      static_cast<uint32_t>(ctx.Arg(3)));
        }
        return 0;
    }};
    m[69] = {"SetSamplerState", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            uint32_t stage = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t type = static_cast<uint32_t>(ctx.Arg(2));
            uint32_t val = static_cast<uint32_t>(ctx.Arg(3));
            if (type == 1) dev->SetSamplerAddressMode(stage, false, val);
            else if (type == 2) dev->SetSamplerAddressMode(stage, true, val);
        }
        return 0;
    }};
    m[81] = {"DrawPrimitive", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawPrimitive(static_cast<uint32_t>(ctx.Arg(1)),
                               static_cast<uint32_t>(ctx.Arg(2)),
                               static_cast<uint32_t>(ctx.Arg(3)));
        }
        return 0;
    }};
    m[82] = {"DrawIndexedPrimitive", 7, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawIndexedPrimitive(static_cast<uint32_t>(ctx.Arg(1)),
                                      ctx.ArgI32(2),
                                      static_cast<uint32_t>(ctx.Arg(3)),
                                      static_cast<uint32_t>(ctx.Arg(4)),
                                      static_cast<uint32_t>(ctx.Arg(5)),
                                      static_cast<uint32_t>(ctx.Arg(6)));
        }
        return 0;
    }};
    m[83] = {"DrawPrimitiveUP", 5, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->DrawPrimitiveUP(static_cast<uint32_t>(ctx.Arg(1)),
                                 static_cast<uint32_t>(ctx.Arg(2)),
                                 ctx.Arg(3),
                                 static_cast<uint32_t>(ctx.Arg(4)));
        }
        return 0;
    }};
    m[84] = {"DrawIndexedPrimitiveUP", 9, [](HleContext& ctx) -> uint64_t {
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
    m[87] = {"SetVertexDeclaration", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[89] = {"SetFVF", 2, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetFVF(static_cast<uint32_t>(ctx.Arg(1)));
        }
        return 0;
    }};
    m[90] = {"GetFVF", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), dev->GetFVF());
        return 0;
    }};
    m[92] = {"SetVertexShader", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[100] = {"SetStreamSource", 5, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev) {
            auto vb = ctx.Arg(2) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(2)) : nullptr;
            dev->SetStreamSource(static_cast<uint32_t>(ctx.Arg(1)), vb,
                                 static_cast<uint32_t>(ctx.Arg(3)),
                                 static_cast<uint32_t>(ctx.Arg(4)));
        }
        return 0;
    }};
    m[104] = {"SetIndices", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev) {
            auto ib = ctx.Arg(1) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DBufferImpl>(ctx.Arg(1)) : nullptr;
            dev->SetIndices(ib, 0);
        }
        return 0;
    }};
    m[107] = {"SetPixelShader", 2, [](HleContext&) -> uint64_t { return 0; }};

    return GetComStore(emu)->CreateObject(emu, "IDirect3DDevice9", m, std::move(state));
}

uint64_t CreateDirect3D9Com(Emulator& emu) {
    auto d3d_impl = std::make_shared<int>(1);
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
            uint64_t p = ctx.Arg(3);
            if (p) {
                ctx.Memory().ZeroFill(p, 1100);
                ctx.Memory().WriteCString(p + 0, "AetherWin Metal Adapter");
                ctx.Memory().WriteCString(p + 512, "Apple GPU (AetherWin D3D9->Metal)");
            }
            return 0;
        }},
        {"GetAdapterModeCount", 3, [](HleContext&) -> uint64_t { return 1; }},
        {"EnumAdapterModes", 5, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(4);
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
        {"CheckDeviceFormat", 7, [](HleContext& ctx) -> uint64_t {
            uint32_t check_fmt = static_cast<uint32_t>(ctx.Arg(6));
            return D3DDeviceState::IsSupportedFormat(check_fmt) ? 0ULL : 0x8876086AULL;  // D3DERR_NOTAVAILABLE
        }},
        {"CheckDeviceMultiSampleType", 7, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDepthStencilMatch", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDeviceFormatConversion", 5, [](HleContext&) -> uint64_t { return 0; }},
        {"GetDeviceCaps", 4, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(3);
            if (p) {
                ctx.Memory().ZeroFill(p, 304);
                ctx.Memory().WriteU32(p + 0, 1);
                ctx.Memory().WriteU32(p + 164, 4096);
                ctx.Memory().WriteU32(p + 168, 4096);
            }
            return 0;
        }},
        {"GetAdapterMonitor", 2, [](HleContext&) -> uint64_t { return 1; }},
        {"CreateDevice", 7, [](HleContext& ctx) -> uint64_t {
            uint64_t d3d9_obj = ctx.Arg(0);
            uint32_t adapter = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t dev_type = static_cast<uint32_t>(ctx.Arg(2));
            uint64_t focus_hwnd = ctx.Arg(3);
            uint32_t behavior = static_cast<uint32_t>(ctx.Arg(4));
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
            if ((behavior & 0x00000002U) == 0) {  // !D3DCREATE_FPU_PRESERVE
                ctx.Cpu().SetFpuControlWord(0x027F);
                ctx.Cpu().SetMxcsr(0x1F80);
                ctx.Cpu().SetFpuStatusWord(static_cast<uint16_t>(ctx.Cpu().GetFpuStatusWord() & ~0x00FFU));
            }
            uint64_t dev = CreateDevice9Com(ctx.GetEmulator(), d3d9_obj, adapter, dev_type, focus_hwnd, behavior, w, h);
            ctx.Memory().WritePointer(ppdev, dev);
            ctx.GetEmulator().Log(LogLevel::Info, "[D3D9] CreateDevice (" + std::to_string(w) + "x" + std::to_string(h) + ")");
            return 0;
        }},
    };
    return GetComStore(emu)->CreateObject(emu, "IDirect3D9", m, d3d_impl);
}

}  // namespace

void RegisterDirect3D9(Emulator& emu) {
    auto& d = emu.Dispatcher();
    d.Register("d3d9.dll", "Direct3DCreate9", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return CreateDirect3D9Com(ctx.GetEmulator());
    });
}

}  // namespace aetherwin::hle
