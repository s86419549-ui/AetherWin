#include "aetherwin/hle/d3d9.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/d3d_common.hpp"
#include "aetherwin/image_decoder.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t kD3dLockReadOnly = 0x00000010U;

void SyncGuestBufferFromRgbaCache9(MemoryManager& mem, uint64_t buf, uint32_t fmt, uint32_t pitch,
                                   uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    if (!buf || w == 0 || h == 0 || rgba.size() < static_cast<size_t>(w) * h * 4) return;
    std::vector<uint8_t> encoded(static_cast<size_t>(pitch) * h, 0);
    D3DDeviceState::ConvertRgba8888ToTextureFormat(fmt, rgba.data(), w, h, encoded.data(), pitch);
    mem.WriteBytes(buf, encoded.data(), encoded.size());
}

uint64_t ComputeLockRectOffset9(const MemoryManager& mem, uint64_t pRect,
                                uint32_t pitch, uint32_t fmt, uint32_t w, uint32_t h) {
    if (!pRect || w == 0 || h == 0) return 0;
    int32_t left = static_cast<int32_t>(mem.ReadU32(pRect + 0));
    int32_t top = static_cast<int32_t>(mem.ReadU32(pRect + 4));
    uint32_t cx = (left > 0) ? std::min<uint32_t>(static_cast<uint32_t>(left), w - 1) : 0;
    uint32_t cy = (top > 0) ? std::min<uint32_t>(static_cast<uint32_t>(top), h - 1) : 0;
    return static_cast<uint64_t>(cy) * pitch + static_cast<uint64_t>(cx) * D3DDeviceState::BytesPerPixel(fmt);
}

void UploadTextureFromBuffer9(Emulator& emu, const std::shared_ptr<D3DTextureImpl>& tex) {
    if (!tex || !tex->guest_lock_buf || tex->width == 0 || tex->height == 0) return;
    size_t raw_sz = static_cast<size_t>(tex->pitch) * tex->height;
    const uint8_t* raw_ptr = emu.Memory().TranslateGuestPtr(tex->guest_lock_buf, raw_sz);
    std::vector<uint8_t> raw_copy;
    if (!raw_ptr) {
        raw_copy.resize(raw_sz);
        emu.Memory().ReadBytes(tex->guest_lock_buf, raw_copy.data(), raw_sz);
        raw_ptr = raw_copy.data();
    }
    D3DDeviceState::ConvertTextureToRgba8888(tex->format, raw_ptr, tex->pitch, tex->width, tex->height,
                                              tex->rgba_cache);
    if (tex->backend_handle) {
        if (auto* rb = emu.RenderBackend()) {
            rb->UpdateTexture(tex->backend_handle, tex->rgba_cache.data(), tex->width, tex->height);
        }
    }
}

void WriteSurface9Desc(MemoryManager& mem, uint64_t p, uint32_t fmt, uint32_t width, uint32_t height,
                       uint32_t usage = 0) {
    mem.ZeroFill(p, 32);
    mem.WriteU32(p + 0, fmt);    // Format
    mem.WriteU32(p + 4, 1);      // Type = D3DRTYPE_SURFACE
    mem.WriteU32(p + 8, usage);  // Usage
    mem.WriteU32(p + 12, 0);     // Pool = D3DPOOL_DEFAULT
    mem.WriteU32(p + 16, 0);     // MultiSampleType
    mem.WriteU32(p + 20, 0);     // MultiSampleQuality
    mem.WriteU32(p + 24, width);
    mem.WriteU32(p + 28, height);
}

uint64_t CreateSurface9Com(Emulator& emu, std::shared_ptr<D3DSurfaceImpl> surf) {
    static constexpr uint32_t kSurfArgs9[17] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 3, 2, 4, 1, 2, 2};
    static constexpr const char* kSurfNames9[17] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "SetPriority", "GetPriority", "PreLoad", "GetType",
        "GetContainer", "GetDesc", "LockRect", "UnlockRect", "GetDC", "ReleaseDC",
    };
    std::vector<ComMethodDesc> m(17);
    for (size_t i = 0; i < 17; ++i) {
        m[i].name = kSurfNames9[i];
        m[i].arg_count_with_this = kSurfArgs9[i];
    }
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[3] = {"GetDevice", 2, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t ppdev = ctx.Arg(1);
        if (!s || !ppdev) return 0x80070057ULL;
        if (s->owner_device_com) GetComStore(ctx.GetEmulator())->AddRef(s->owner_device_com);
        ctx.Memory().WritePointer(ppdev, s->owner_device_com);
        return 0;
    }};
    m[10] = {"GetType", 1, [](HleContext&) -> uint64_t { return 1; }};  // D3DRTYPE_SURFACE
    m[12] = {"GetDesc", 2, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (s && p) {
            WriteSurface9Desc(ctx.Memory(), p, s->format, s->width, s->height, s->is_render_target ? 1U : 0U);
        }
        return 0;
    }};
    m[13] = {"LockRect", 4, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t locked = ctx.Arg(1);
        uint64_t pRect = ctx.Arg(2);
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(3));
        if (!s || !locked) return 0x80070057ULL;
        s->last_lock_readonly = (flags & kD3dLockReadOnly) != 0;

        if (s->parent_tex) {
            auto tex = s->parent_tex;
            tex->last_lock_readonly = s->last_lock_readonly;
            ++tex->lock_rect_count;
            if (!tex->guest_lock_buf) {
                tex->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(tex->pitch) * tex->height, true);
                if (!tex->rgba_cache.empty()) {
                    SyncGuestBufferFromRgbaCache9(ctx.Memory(), tex->guest_lock_buf, tex->format, tex->pitch,
                                                  tex->width, tex->height, tex->rgba_cache);
                }
            }
            uint64_t byte_off = ComputeLockRectOffset9(ctx.Memory(), pRect, tex->pitch, tex->format,
                                                       tex->width, tex->height);
            ctx.Memory().WriteU32(locked + 0, tex->pitch);
            ctx.Memory().WritePointer(locked + (ctx.Is64Bit() ? 8 : 4), tex->guest_lock_buf + byte_off);
            return 0;
        }

        if (s->pitch == 0) {
            s->pitch = s->width * D3DDeviceState::BytesPerPixel(s->format);
        }
        if (!s->guest_lock_buf) {
            s->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(s->pitch) * s->height, true);
        }
        if (s->is_backbuffer) {
            if (auto dev = s->owner_device.lock()) {
                SyncGuestBufferFromRgbaCache9(ctx.Memory(), s->guest_lock_buf, s->format, s->pitch,
                                              s->width, s->height, dev->BackbufferRgba());
            }
        } else if (!s->rgba_cache.empty()) {
            SyncGuestBufferFromRgbaCache9(ctx.Memory(), s->guest_lock_buf, s->format, s->pitch,
                                          s->width, s->height, s->rgba_cache);
        }
        uint64_t byte_off = ComputeLockRectOffset9(ctx.Memory(), pRect, s->pitch, s->format, s->width, s->height);
        ctx.Memory().WriteU32(locked + 0, s->pitch);
        ctx.Memory().WritePointer(locked + (ctx.Is64Bit() ? 8 : 4), s->guest_lock_buf + byte_off);
        return 0;
    }};
    m[14] = {"UnlockRect", 1, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        if (!s) return 0;
        if (s->parent_tex) {
            auto tex = s->parent_tex;
            if (!s->last_lock_readonly) {
                ++tex->unlock_rect_count;
                UploadTextureFromBuffer9(ctx.GetEmulator(), tex);
            }
            s->last_lock_readonly = false;
            tex->last_lock_readonly = false;
            return 0;
        }
        if (!s->last_lock_readonly && s->guest_lock_buf && s->width > 0 && s->height > 0) {
            size_t raw_sz = static_cast<size_t>(s->pitch) * s->height;
            const uint8_t* raw_ptr = ctx.Memory().TranslateGuestPtr(s->guest_lock_buf, raw_sz);
            std::vector<uint8_t> raw_copy;
            if (!raw_ptr) {
                raw_copy.resize(raw_sz);
                ctx.Memory().ReadBytes(s->guest_lock_buf, raw_copy.data(), raw_sz);
                raw_ptr = raw_copy.data();
            }
            D3DDeviceState::ConvertTextureToRgba8888(s->format, raw_ptr, s->pitch, s->width, s->height,
                                                      s->rgba_cache);
            if (s->is_backbuffer) {
                if (auto dev = s->owner_device.lock()) {
                    dev->BlitRgbaToBackbuffer(s->rgba_cache.data(), s->width, s->height,
                                              0, 0, s->width, s->height, 0, 0);
                }
            }
        }
        s->last_lock_readonly = false;
        return 0;
    }};
    uint64_t obj = GetComStore(emu)->CreateObject(emu, "IDirect3DSurface9", m, surf);
    if (surf) surf->com_handle = obj;
    return obj;
}

uint64_t CreateTexture9Com(Emulator& emu, std::shared_ptr<D3DTextureImpl> tex) {
    static constexpr uint32_t kTexArgs9[22] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 2, 1, 1, 2, 1, 1, 3, 3, 5, 2, 2};
    static constexpr const char* kTexNames9[22] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "SetPriority", "GetPriority", "PreLoad", "GetType",
        "SetLOD", "GetLOD", "GetLevelCount", "SetAutoGenFilterType",
        "GetAutoGenFilterType", "GenerateMipSubLevels",
        "GetLevelDesc", "GetSurfaceLevel", "LockRect", "UnlockRect", "AddDirtyRect",
    };
    std::vector<ComMethodDesc> m(22);
    for (size_t i = 0; i < 22; ++i) {
        m[i].name = kTexNames9[i];
        m[i].arg_count_with_this = kTexArgs9[i];
    }
    m[0] = {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
        GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
        return 0;
    }};
    m[1] = {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }};
    m[2] = {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }};
    m[3] = {"GetDevice", 2, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t ppdev = ctx.Arg(1);
        if (!t || !ppdev) return 0x80070057ULL;
        if (t->owner_device_com) GetComStore(ctx.GetEmulator())->AddRef(t->owner_device_com);
        ctx.Memory().WritePointer(ppdev, t->owner_device_com);
        return 0;
    }};
    m[7] = {"SetPriority", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[8] = {"GetPriority", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[9] = {"PreLoad", 1, [](HleContext&) -> uint64_t { return 0; }};
    m[10] = {"GetType", 1, [](HleContext&) -> uint64_t { return 3; }};  // D3DRTYPE_TEXTURE
    m[13] = {"GetLevelCount", 1, [](HleContext&) -> uint64_t { return 1; }};
    m[17] = {"GetLevelDesc", 3, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(2);
        if (t && p) {
            WriteSurface9Desc(ctx.Memory(), p, t->format, t->width, t->height, 0);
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
        s->pitch = t->pitch;
        s->owner_device_com = t->owner_device_com;
        s->owner_emu = &ctx.GetEmulator();
        s->emu_alive = ctx.GetEmulator().LifetimeToken();
        s->is_render_target = t->is_render_target;
        s->parent_tex = t;
        ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[19] = {"LockRect", 5, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t pLocked = ctx.Arg(2);
        uint64_t pRect = ctx.Arg(3);
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(4));
        if (!t || !pLocked) return 0x80070057ULL;
        t->last_lock_readonly = (flags & kD3dLockReadOnly) != 0;
        ++t->lock_rect_count;
        if (!t->guest_lock_buf) {
            t->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(t->pitch) * t->height, true);
            if (!t->rgba_cache.empty()) {
                SyncGuestBufferFromRgbaCache9(ctx.Memory(), t->guest_lock_buf, t->format, t->pitch,
                                              t->width, t->height, t->rgba_cache);
            }
        }
        uint64_t byte_off = ComputeLockRectOffset9(ctx.Memory(), pRect, t->pitch, t->format, t->width, t->height);
        t->locked = true;
        ctx.Memory().WriteU32(pLocked + 0, t->pitch);
        ctx.Memory().WritePointer(pLocked + (ctx.Is64Bit() ? 8 : 4), t->guest_lock_buf + byte_off);
        return 0;
    }};
    m[20] = {"UnlockRect", 2, [](HleContext& ctx) -> uint64_t {
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        if (!t) return 0;
        t->locked = false;
        if (!t->last_lock_readonly) {
            ++t->unlock_rect_count;
            UploadTextureFromBuffer9(ctx.GetEmulator(), t);
        }
        t->last_lock_readonly = false;
        return 0;
    }};
    m[21] = {"AddDirtyRect", 2, [](HleContext&) -> uint64_t { return 0; }};
    uint64_t obj = GetComStore(emu)->CreateObject(emu, "IDirect3DTexture9", m, tex);
    if (tex) tex->com_handle = obj;
    return obj;
}

uint64_t CreateBuffer9Com(Emulator& emu, const char* iface_name, std::shared_ptr<D3DBufferImpl> buf) {
    static constexpr uint32_t kBufArgs9[14] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 5, 1, 2};
    static constexpr const char* kBufNames9[14] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "SetPriority", "GetPriority", "PreLoad", "GetType",
        "Lock", "Unlock", "GetDesc",
    };
    std::vector<ComMethodDesc> m(14);
    for (size_t i = 0; i < 14; ++i) {
        m[i].name = kBufNames9[i];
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

void CopySurfaceRgba(Emulator& emu, const std::shared_ptr<D3DSurfaceImpl>& src,
                     const std::shared_ptr<D3DSurfaceImpl>& dst,
                     const D3DRect* pSrcRect, const D3DRect* pDstRect) {
    if (!src || !dst) return;
    std::vector<uint8_t> src_buf;
    const uint8_t* src_ptr = nullptr;
    uint32_t sw = src->width, sh = src->height;
    if (src->parent_tex && !src->parent_tex->rgba_cache.empty()) {
        src_ptr = src->parent_tex->rgba_cache.data();
    } else if (src->is_backbuffer) {
        if (auto dev = src->owner_device.lock()) {
            src_ptr = dev->BackbufferRgba().data();
            sw = dev->BackbufferWidth();
            sh = dev->BackbufferHeight();
        }
    } else if (!src->rgba_cache.empty()) {
        src_ptr = src->rgba_cache.data();
    }
    if (!src_ptr || sw == 0 || sh == 0) return;

    int32_t sx = pSrcRect ? pSrcRect->x1 : 0;
    int32_t sy = pSrcRect ? pSrcRect->y1 : 0;
    uint32_t srw = pSrcRect ? static_cast<uint32_t>(std::max<int32_t>(1, pSrcRect->x2 - pSrcRect->x1)) : sw;
    uint32_t srh = pSrcRect ? static_cast<uint32_t>(std::max<int32_t>(1, pSrcRect->y2 - pSrcRect->y1)) : sh;

    int32_t dx = pDstRect ? pDstRect->x1 : 0;
    int32_t dy = pDstRect ? pDstRect->y1 : 0;
    uint32_t drw = pDstRect ? static_cast<uint32_t>(std::max<int32_t>(1, pDstRect->x2 - pDstRect->x1)) : dst->width;
    uint32_t drh = pDstRect ? static_cast<uint32_t>(std::max<int32_t>(1, pDstRect->y2 - pDstRect->y1)) : dst->height;

    if (dst->is_backbuffer) {
        if (auto dev = dst->owner_device.lock()) {
            dev->BlitRgbaToBackbuffer(src_ptr, sw, sh, sx, sy, srw, srh, dx, dy);
        }
        return;
    }

    auto& dst_rgba = dst->parent_tex ? dst->parent_tex->rgba_cache : dst->rgba_cache;
    size_t needed = static_cast<size_t>(dst->width) * dst->height * 4;
    if (dst_rgba.size() != needed) {
        dst_rgba.assign(needed, 0);
    }
    ApplyColorKeyAndBlitRgba(src_ptr, sw, sh, sx, sy, srw, srh,
                             dst_rgba.data(), dst->width, dst->height, dx, dy, drw, drh, 0);
    SyncSurfaceRgbaToBackend(emu, *dst);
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
    m[5] = {"EvictManagedResources", 1, [](HleContext&) -> uint64_t { return 0; }};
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
            dev->ResizeBackbuffer(w, h);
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
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t ppsurf = ctx.Arg(4);
        if (ppsurf) {
            auto s = std::make_shared<D3DSurfaceImpl>();
            s->width = dev ? dev->BackbufferWidth() : 640;
            s->height = dev ? dev->BackbufferHeight() : 480;
            s->format = kD3dFmtA8R8G8B8;
            s->pitch = s->width * 4;
            s->is_backbuffer = true;
            s->is_render_target = true;
            s->owner_device_com = ctx.Arg(0);
            s->owner_emu = &ctx.GetEmulator();
            s->emu_alive = ctx.GetEmulator().LifetimeToken();
            s->owner_device = dev;
            ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        }
        return 0;
    }};
    m[19] = {"GetRasterStatus", 3, [](HleContext& ctx) -> uint64_t {
        uint64_t prs = ctx.Arg(2);
        if (prs) {
            ctx.Memory().ZeroFill(prs, 8);  // InVBlank=0, ScanLine=0
        }
        return 0;
    }};
    m[23] = {"CreateTexture", 9, [](HleContext& ctx) -> uint64_t {
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t usage = static_cast<uint32_t>(ctx.Arg(4));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(5));
        if (fmt == kD3dFmtUnknown) fmt = kD3dFmtA8R8G8B8;
        uint64_t pptex = ctx.Arg(7);
        if (!pptex) return 0x80070057ULL;
        const bool is_rt = (usage & 0x00000001U) != 0;  // D3DUSAGE_RENDERTARGET
        uint64_t obj = CreateD3D9TextureObject(ctx.GetEmulator(), ctx.Arg(0), w, h, fmt, nullptr, is_rt);
        ctx.Memory().WritePointer(pptex, obj);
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
        vb->owner_emu = &ctx.GetEmulator();
        vb->emu_alive = ctx.GetEmulator().LifetimeToken();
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
        ib->owner_emu = &ctx.GetEmulator();
        ib->emu_alive = ctx.GetEmulator().LifetimeToken();
        ib->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppib, CreateBuffer9Com(ctx.GetEmulator(), "IDirect3DIndexBuffer9", ib));
        return 0;
    }};
    m[28] = {"CreateRenderTarget", 9, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        if (fmt == kD3dFmtUnknown) fmt = kD3dFmtA8R8G8B8;
        uint64_t ppsurf = ctx.Arg(7);
        if (!ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = w;
        s->height = h;
        s->format = fmt;
        s->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
        s->is_render_target = true;
        s->owner_device_com = ctx.Arg(0);
        s->owner_emu = &ctx.GetEmulator();
        s->emu_alive = ctx.GetEmulator().LifetimeToken();
        s->owner_device = dev;
        s->rgba_cache.assign(static_cast<size_t>(w) * h * 4, 0);
        if (auto* rb = ctx.GetEmulator().RenderBackend()) {
            s->backend_handle = rb->CreateTexture(w, h);
            if (s->backend_handle != 0) {
                ctx.GetEmulator().IncrementActiveTextures();
            }
        }
        ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[30] = {"UpdateSurface", 5, [](HleContext& ctx) -> uint64_t {
        auto src = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(1));
        uint64_t pSrcRect = ctx.Arg(2);
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(3));
        uint64_t pDestPoint = ctx.Arg(4);
        D3DRect sr{}, dr{};
        D3DRect* psr = nullptr;
        D3DRect* pdr = nullptr;
        uint32_t cw = src ? src->width : 1;
        uint32_t ch = src ? src->height : 1;
        if (pSrcRect) {
            sr.x1 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 0));
            sr.y1 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 4));
            sr.x2 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 8));
            sr.y2 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 12));
            cw = static_cast<uint32_t>(std::max<int32_t>(1, sr.x2 - sr.x1));
            ch = static_cast<uint32_t>(std::max<int32_t>(1, sr.y2 - sr.y1));
            psr = &sr;
        }
        if (pDestPoint) {
            int32_t dx = static_cast<int32_t>(ctx.Memory().ReadU32(pDestPoint + 0));
            int32_t dy = static_cast<int32_t>(ctx.Memory().ReadU32(pDestPoint + 4));
            dr = D3DRect{dx, dy, dx + static_cast<int32_t>(cw), dy + static_cast<int32_t>(ch)};
            pdr = &dr;
        }
        CopySurfaceRgba(ctx.GetEmulator(), src, dst, psr, pdr);
        return 0;
    }};
    m[31] = {"UpdateTexture", 3, [](HleContext& ctx) -> uint64_t {
        auto src_tex = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(1));
        auto dst_tex = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(2));
        if (!src_tex || !dst_tex) return 0x80070057ULL;
        if (!src_tex->rgba_cache.empty()) {
            dst_tex->rgba_cache.assign(static_cast<size_t>(dst_tex->width) * dst_tex->height * 4, 0);
            ApplyColorKeyAndBlitRgba(src_tex->rgba_cache.data(), src_tex->width, src_tex->height,
                                     0, 0, src_tex->width, src_tex->height,
                                     dst_tex->rgba_cache.data(), dst_tex->width, dst_tex->height,
                                     0, 0, dst_tex->width, dst_tex->height, 0);
            if (dst_tex->backend_handle) {
                if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                    rb->UpdateTexture(dst_tex->backend_handle, dst_tex->rgba_cache.data(),
                                      dst_tex->width, dst_tex->height);
                }
            }
        }
        return 0;
    }};
    m[32] = {"GetRenderTargetData", 3, [](HleContext&) -> uint64_t { return 0; }};
    m[34] = {"StretchRect", 6, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        auto src = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(1));
        uint64_t pSrcRect = ctx.Arg(2);
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(3));
        uint64_t pDstRect = ctx.Arg(4);
        D3DRect sr{}, dr{};
        D3DRect* psr = nullptr;
        D3DRect* pdr = nullptr;
        if (pSrcRect) {
            sr.x1 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 0));
            sr.y1 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 4));
            sr.x2 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 8));
            sr.y2 = static_cast<int32_t>(ctx.Memory().ReadU32(pSrcRect + 12));
            psr = &sr;
        }
        if (pDstRect) {
            dr.x1 = static_cast<int32_t>(ctx.Memory().ReadU32(pDstRect + 0));
            dr.y1 = static_cast<int32_t>(ctx.Memory().ReadU32(pDstRect + 4));
            dr.x2 = static_cast<int32_t>(ctx.Memory().ReadU32(pDstRect + 8));
            dr.y2 = static_cast<int32_t>(ctx.Memory().ReadU32(pDstRect + 12));
            pdr = &dr;
        }
        if (!dev || !dev->StretchRect(src, psr, dst, pdr)) {
            CopySurfaceRgba(ctx.GetEmulator(), src, dst, psr, pdr);
        }
        return 0;
    }};
    m[36] = {"CreateOffscreenPlainSurface", 7, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        if (fmt == kD3dFmtUnknown) fmt = kD3dFmtA8R8G8B8;
        uint64_t ppsurf = ctx.Arg(5);
        if (!ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = w;
        s->height = h;
        s->format = fmt;
        s->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
        s->owner_device_com = ctx.Arg(0);
        s->owner_emu = &ctx.GetEmulator();
        s->emu_alive = ctx.GetEmulator().LifetimeToken();
        s->owner_device = dev;
        s->rgba_cache.assign(static_cast<size_t>(w) * h * 4, 0);
        ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[37] = {"SetRenderTarget", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t rt_index = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t psurf = ctx.Arg(2);
        if (!dev) return 0x80070057ULL;
        if (rt_index == 0) {
            auto surf = psurf ? GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(psurf) : nullptr;
            dev->SetRenderTarget(std::move(surf));
        }
        return 0;
    }};
    m[38] = {"GetRenderTarget", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t rt_index = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t ppsurf = ctx.Arg(2);
        if (!ppsurf) return 0x80070057ULL;
        if (dev && rt_index == 0) {
            if (auto cur = dev->GetRenderTarget(); cur && cur->com_handle != 0) {
                GetComStore(ctx.GetEmulator())->AddRef(cur->com_handle);
                ctx.Memory().WritePointer(ppsurf, cur->com_handle);
                return 0;
            }
        }
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = dev ? dev->BackbufferWidth() : 640;
        s->height = dev ? dev->BackbufferHeight() : 480;
        s->format = kD3dFmtA8R8G8B8;
        s->pitch = s->width * 4;
        s->is_backbuffer = true;
        s->is_render_target = true;
        s->owner_device_com = ctx.Arg(0);
        s->owner_emu = &ctx.GetEmulator();
        s->emu_alive = ctx.GetEmulator().LifetimeToken();
        s->owner_device = dev;
        ctx.Memory().WritePointer(ppsurf, CreateSurface9Com(ctx.GetEmulator(), s));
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
    m[64] = {"GetTexture", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pptex = ctx.Arg(2);
        if (!dev || !pptex) return 0x80070057ULL;
        auto tex = dev->GetTexture(static_cast<uint32_t>(ctx.Arg(1)));
        uint64_t h = (tex && tex->com_handle) ? tex->com_handle : 0;
        if (h) GetComStore(ctx.GetEmulator())->AddRef(h);
        ctx.Memory().WritePointer(pptex, h);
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
    m[68] = {"GetTextureStageState", 4, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pval = ctx.Arg(3);
        if (dev && pval) {
            ctx.Memory().WriteU32(pval, dev->GetTextureStageState(static_cast<uint32_t>(ctx.Arg(1)),
                                                                  static_cast<uint32_t>(ctx.Arg(2))));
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
    m[70] = {"GetSamplerState", 4, [](HleContext& ctx) -> uint64_t {
        uint64_t pval = ctx.Arg(3);
        if (pval) {
            uint32_t type = static_cast<uint32_t>(ctx.Arg(2));
            // Default WRAP (1) for address modes, LINEAR (2) for filters
            uint32_t val = (type == 1 || type == 2 || type == 3) ? 1U : 2U;
            ctx.Memory().WriteU32(pval, val);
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

uint64_t CreateD3D9TextureObject(Emulator& emu, uint64_t device_com,
                                 uint32_t width, uint32_t height,
                                 uint32_t format,
                                 std::shared_ptr<D3DTextureImpl>* out_tex,
                                 bool is_render_target) {
    uint32_t w = std::max<uint32_t>(1, width);
    uint32_t h = std::max<uint32_t>(1, height);
    uint32_t fmt = (format == kD3dFmtUnknown) ? kD3dFmtA8R8G8B8 : format;

    auto tex = std::make_shared<D3DTextureImpl>();
    tex->width = w;
    tex->height = h;
    tex->format = fmt;
    tex->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
    tex->owner_device_com = device_com;
    tex->owner_emu = &emu;
    tex->emu_alive = emu.LifetimeToken();
    tex->is_render_target = is_render_target;
    tex->rgba_cache.assign(static_cast<size_t>(w) * h * 4, 0);
    if (auto* rb = emu.RenderBackend()) {
        tex->backend_handle = rb->CreateTexture(w, h);
        if (tex->backend_handle != 0) {
            emu.IncrementActiveTextures();
        }
    }
    if (device_com) {
        if (auto dev = GetComStore(emu)->GetImpl<D3DDeviceState>(device_com)) {
            dev->NotifyTextureCreated(w, h, fmt);
        }
    }
    uint64_t obj = CreateTexture9Com(emu, tex);
    if (out_tex) *out_tex = tex;
    return obj;
}

void SyncSurfaceRgbaToBackend(Emulator& emu, D3DSurfaceImpl& surf) {
    if (surf.parent_tex) {
        auto& tex = *surf.parent_tex;
        if (tex.rgba_cache.empty()) return;
        if (tex.backend_handle) {
            if (auto* rb = emu.RenderBackend()) {
                rb->UpdateTexture(tex.backend_handle, tex.rgba_cache.data(), tex.width, tex.height);
            }
        }
        if (tex.guest_lock_buf) {
            SyncGuestBufferFromRgbaCache9(emu.Memory(), tex.guest_lock_buf, tex.format, tex.pitch,
                                          tex.width, tex.height, tex.rgba_cache);
        }
    } else if (surf.guest_lock_buf && !surf.rgba_cache.empty()) {
        uint32_t pitch = surf.pitch ? surf.pitch : (surf.width * D3DDeviceState::BytesPerPixel(surf.format));
        SyncGuestBufferFromRgbaCache9(emu.Memory(), surf.guest_lock_buf, surf.format, pitch,
                                      surf.width, surf.height, surf.rgba_cache);
    }
}

void RegisterDirect3D9(Emulator& emu) {
    auto& d = emu.Dispatcher();
    d.Register("d3d9.dll", "Direct3DCreate9", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return CreateDirect3D9Com(ctx.GetEmulator());
    });
}

}  // namespace aetherwin::hle
