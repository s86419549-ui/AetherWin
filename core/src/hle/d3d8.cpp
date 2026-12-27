#include "aetherwin/hle/d3d8.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/d3d_common.hpp"

namespace aetherwin::hle {

namespace {

uint32_t FloatToU32Bits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

float U32BitsToFloat(uint32_t bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

void SyncGuestBufferFromRgbaCache(MemoryManager& mem, uint64_t buf, uint32_t fmt, uint32_t pitch,
                                  uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    if (!buf || rgba.size() < static_cast<size_t>(w) * h * 4) return;
    std::vector<uint8_t> encoded(static_cast<size_t>(pitch) * h, 0);
    D3DDeviceState::ConvertRgba8888ToTextureFormat(fmt, rgba.data(), w, h, encoded.data(), pitch);
    mem.WriteBytes(buf, encoded.data(), encoded.size());
}

void WriteD3DCaps8(MemoryManager& mem, uint64_t ptr) {
    if (!ptr) return;
    mem.ZeroFill(ptr, 212);
    mem.WriteU32(ptr + 0, 1);                  // DeviceType = D3DDEVTYPE_HAL
    mem.WriteU32(ptr + 4, 0);                  // AdapterOrdinal
    mem.WriteU32(ptr + 20, 0x80000001U);       // PresentationIntervals (IMMEDIATE | ONE)
    mem.WriteU32(ptr + 24, 1);                 // CursorCaps (D3DCURSORCAPS_COLOR)
    mem.WriteU32(ptr + 28, 0x001BBEF0U);       // DevCaps
    mem.WriteU32(ptr + 32, 0x000000F2U);       // PrimitiveMiscCaps
    mem.WriteU32(ptr + 36, 0x000733F1U);       // RasterCaps
    mem.WriteU32(ptr + 40, 0x000000FFU);       // ZCmpCaps
    mem.WriteU32(ptr + 44, 0x00001FFFU);       // SrcBlendCaps
    mem.WriteU32(ptr + 48, 0x00001FFFU);       // DestBlendCaps
    mem.WriteU32(ptr + 52, 0x000000FFU);       // AlphaCmpCaps
    mem.WriteU32(ptr + 56, 0x00084208U);       // ShadeCaps
    mem.WriteU32(ptr + 60, 0x00000845U);       // TextureCaps (PERSPECTIVE | ALPHA | NONPOW2CONDITIONAL | PROJECTED)
    mem.WriteU32(ptr + 64, 0x03030700U);       // TextureFilterCaps
    mem.WriteU32(ptr + 68, 0x03030700U);       // CubeTextureFilterCaps
    mem.WriteU32(ptr + 76, 0x0000003FU);       // TextureAddressCaps
    mem.WriteU32(ptr + 84, 0x0000001FU);       // LineCaps
    mem.WriteU32(ptr + 88, 2048);              // MaxTextureWidth
    mem.WriteU32(ptr + 92, 2048);              // MaxTextureHeight
    mem.WriteU32(ptr + 100, 8192);             // MaxTextureRepeat
    mem.WriteU32(ptr + 104, 2048);             // MaxTextureAspectRatio
    mem.WriteU32(ptr + 108, 16);               // MaxAnisotropy
    mem.WriteU32(ptr + 112, FloatToU32Bits(1e10f));  // MaxVertexW
    mem.WriteU32(ptr + 136, 0x000000FFU);      // StencilCaps
    mem.WriteU32(ptr + 140, 0x00080008U);      // FVFCaps
    mem.WriteU32(ptr + 144, 0x03FFFFFFU);      // TextureOpCaps
    mem.WriteU32(ptr + 148, 8);                // MaxTextureBlendStages
    mem.WriteU32(ptr + 152, 8);                // MaxSimultaneousTextures
    mem.WriteU32(ptr + 156, 0x0000007BU);      // VertexProcessingCaps
    mem.WriteU32(ptr + 160, 8);                // MaxActiveLights
    mem.WriteU32(ptr + 164, 6);                // MaxUserClipPlanes
    mem.WriteU32(ptr + 168, 4);                // MaxVertexBlendMatrices
    mem.WriteU32(ptr + 176, FloatToU32Bits(64.0f));  // MaxPointSize
    mem.WriteU32(ptr + 180, 0x000FFFFFU);      // MaxPrimitiveCount
    mem.WriteU32(ptr + 184, 0x000FFFFFU);      // MaxVertexIndex
    mem.WriteU32(ptr + 188, 16);               // MaxStreams
    mem.WriteU32(ptr + 192, 256);              // MaxStreamStride
    mem.WriteU32(ptr + 196, 0xFFFE0101U);      // VertexShaderVersion
    mem.WriteU32(ptr + 200, 96);               // MaxVertexShaderConst
    mem.WriteU32(ptr + 204, 0xFFFF0104U);      // PixelShaderVersion
    mem.WriteU32(ptr + 208, FloatToU32Bits(1.0f));   // MaxPixelShaderValue
}

void WriteSurface8Desc(MemoryManager& mem, uint64_t p, uint32_t fmt, uint32_t pitch, uint32_t w, uint32_t h) {
    if (!p) return;
    mem.ZeroFill(p, 32);
    mem.WriteU32(p + 0, fmt);
    mem.WriteU32(p + 4, 1);  // D3DRTYPE_SURFACE
    mem.WriteU32(p + 8, 0);  // Usage
    mem.WriteU32(p + 12, 2); // D3DPOOL_SYSTEMMEM / DEFAULT
    mem.WriteU32(p + 16, pitch * h);
    mem.WriteU32(p + 20, 0); // MultiSampleType
    mem.WriteU32(p + 24, w);
    mem.WriteU32(p + 28, h);
}

void UploadTextureFromBuffer(Emulator& emu, const std::shared_ptr<D3DTextureImpl>& tex) {
    if (!tex || !tex->guest_lock_buf || !tex->backend_handle) return;
    size_t raw_sz = static_cast<size_t>(tex->pitch) * tex->height;
    const uint8_t* ptr = emu.Memory().TranslateGuestPtr(tex->guest_lock_buf, raw_sz);
    std::vector<uint8_t> fallback;
    if (!ptr) {
        fallback.resize(raw_sz);
        emu.Memory().ReadBytes(tex->guest_lock_buf, fallback.data(), raw_sz);
        ptr = fallback.data();
    }
    D3DDeviceState::ConvertTextureToRgba8888(tex->format, ptr, tex->pitch, tex->width, tex->height, tex->rgba_cache);
    ++tex->unlock_rect_count;
    if (tex->format == kD3dFmtA4R4G4B4 && tex->width >= 256 && tex->unlock_rect_count <= 5) {
        uint32_t non_zero_alpha_px = 0;
        const size_t pixel_count = static_cast<size_t>(tex->width) * tex->height;
        for (size_t i = 0; i < pixel_count && (i * 4 + 3) < tex->rgba_cache.size(); ++i) {
            if (tex->rgba_cache[i * 4 + 3] != 0) {
                ++non_zero_alpha_px;
            }
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "[D3D][TEX] Upload id=%u %ux%u fmt=%u nonZeroAlphaPx=%u (unlock#%u)",
                      static_cast<uint32_t>(tex->backend_handle), tex->width, tex->height,
                      tex->format, non_zero_alpha_px, tex->unlock_rect_count);
        emu.Log(LogLevel::Info, buf);
    }
    if (auto* rb = emu.RenderBackend()) {
        rb->UpdateTexture(tex->backend_handle, tex->rgba_cache.data(), tex->width, tex->height);
    }
}

bool ReadSurfaceRgba(Emulator& emu, const std::shared_ptr<D3DSurfaceImpl>& s, std::vector<uint8_t>& out_rgba) {
    if (!s) return false;
    if (s->is_backbuffer) {
        if (auto dev = s->owner_device.lock()) {
            if (!dev->BackbufferRgba().empty()) {
                out_rgba = dev->BackbufferRgba();
                return true;
            }
        }
    }
    uint64_t src_buf = s->parent_tex ? s->parent_tex->guest_lock_buf : s->guest_lock_buf;
    uint32_t src_pitch = s->parent_tex ? s->parent_tex->pitch : s->pitch;
    uint32_t src_fmt = s->parent_tex ? s->parent_tex->format : s->format;
    if (src_buf == 0) {
        if (s->parent_tex && !s->parent_tex->rgba_cache.empty()) {
            out_rgba = s->parent_tex->rgba_cache;
            return true;
        }
        return false;
    }
    if (src_pitch == 0) src_pitch = s->width * D3DDeviceState::BytesPerPixel(src_fmt);
    size_t raw_sz = static_cast<size_t>(src_pitch) * s->height;
    std::vector<uint8_t> raw(raw_sz);
    emu.Memory().ReadBytes(src_buf, raw.data(), raw_sz);
    D3DDeviceState::ConvertTextureToRgba8888(src_fmt, raw.data(), src_pitch, s->width, s->height, out_rgba);
    return true;
}

uint64_t ComputeLockRectOffset(const MemoryManager& mem, uint64_t pRect, uint32_t pitch,
                               uint32_t fmt, uint32_t w, uint32_t h) {
    if (!pRect) return 0;
    int32_t left = static_cast<int32_t>(mem.ReadU32(pRect + 0));
    int32_t top = static_cast<int32_t>(mem.ReadU32(pRect + 4));
    uint32_t cx = (left > 0) ? std::min<uint32_t>(static_cast<uint32_t>(left), w > 0 ? w - 1 : 0) : 0;
    uint32_t cy = (top > 0) ? std::min<uint32_t>(static_cast<uint32_t>(top), h > 0 ? h - 1 : 0) : 0;
    return static_cast<uint64_t>(cy) * pitch + static_cast<uint64_t>(cx) * D3DDeviceState::BytesPerPixel(fmt);
}

uint64_t CreateSurface8Com(Emulator& emu, std::shared_ptr<D3DSurfaceImpl> surf) {
    static constexpr uint32_t kSurfArgs8[11] = {3, 1, 1, 2, 5, 4, 2, 3, 2, 4, 1};
    static constexpr const char* kSurfNames8[11] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "GetContainer", "GetDesc", "LockRect", "UnlockRect",
    };
    std::vector<ComMethodDesc> m(11);
    for (size_t i = 0; i < 11; ++i) {
        m[i].name = kSurfNames8[i];
        m[i].arg_count_with_this = kSurfArgs8[i];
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
    m[8] = {"GetDesc", 2, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
        if (!s || !p) return 0x80070057ULL;
        uint32_t pitch = s->parent_tex ? s->parent_tex->pitch : s->pitch;
        WriteSurface8Desc(ctx.Memory(), p, s->format, pitch, s->width, s->height);
        return 0;
    }};
    m[9] = {"LockRect", 4, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t pLocked = ctx.Arg(1);
        uint64_t pRect = ctx.Arg(2);
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(3));
        if (!s || !pLocked) return 0x80070057ULL;
        uint32_t pitch = 0;
        uint64_t buf = 0;
        uint32_t fmt = s->format;
        if (s->parent_tex) {
            auto t = s->parent_tex;
            t->last_lock_readonly = (flags & 0x10U) != 0;
            ++t->lock_rect_count;
            if (!t->guest_lock_buf) {
                t->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(t->pitch) * t->height, true);
                if (!t->rgba_cache.empty()) {
                    SyncGuestBufferFromRgbaCache(ctx.Memory(), t->guest_lock_buf, t->format, t->pitch,
                                                 t->width, t->height, t->rgba_cache);
                }
            }
            pitch = t->pitch;
            buf = t->guest_lock_buf;
            fmt = t->format;
        } else {
            if (s->pitch == 0) {
                s->pitch = s->width * D3DDeviceState::BytesPerPixel(s->format);
            }
            if (!s->guest_lock_buf) {
                s->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(s->pitch) * s->height, true);
            }
            pitch = s->pitch;
            buf = s->guest_lock_buf;
        }
        uint64_t byte_off = ComputeLockRectOffset(ctx.Memory(), pRect, pitch, fmt, s->width, s->height);
        ctx.Memory().WriteU32(pLocked + 0, pitch);
        ctx.Memory().WritePointer(pLocked + (ctx.Is64Bit() ? 8 : 4), buf + byte_off);
        return 0;
    }};
    m[10] = {"UnlockRect", 1, [](HleContext& ctx) -> uint64_t {
        auto s = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        if (!s) return 0;
        if (s->parent_tex) {
            if (!s->parent_tex->last_lock_readonly) {
                UploadTextureFromBuffer(ctx.GetEmulator(), s->parent_tex);
            }
            s->parent_tex->last_lock_readonly = false;
        } else if (s->is_backbuffer && s->guest_lock_buf) {
            if (auto dev = s->owner_device.lock()) {
                uint32_t pitch = s->pitch ? s->pitch : s->width * D3DDeviceState::BytesPerPixel(s->format);
                size_t raw_sz = static_cast<size_t>(pitch) * s->height;
                std::vector<uint8_t> raw(raw_sz);
                ctx.Memory().ReadBytes(s->guest_lock_buf, raw.data(), raw_sz);
                std::vector<uint8_t> rgba;
                D3DDeviceState::ConvertTextureToRgba8888(s->format, raw.data(), pitch, s->width, s->height, rgba);
                dev->BlitRgbaToBackbuffer(rgba.data(), s->width, s->height, 0, 0, s->width, s->height, 0, 0);
            }
        }
        return 0;
    }};
    return GetComStore(emu)->CreateObject(emu, "IDirect3DSurface8", m, std::move(surf));
}

uint64_t CreateTexture8Com(Emulator& emu, std::shared_ptr<D3DTextureImpl> tex) {
    // IDirect3DTexture8: IUnknown(3) + IDirect3DResource8(8) + IDirect3DBaseTexture8(3) + 5 methods = 19 slots
    static constexpr uint32_t kTexArgs8[19] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 2, 1, 1, 3, 3, 5, 2, 2};
    static constexpr const char* kTexNames8[19] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "SetPriority", "GetPriority", "PreLoad", "GetType",
        "SetLOD", "GetLOD", "GetLevelCount",
        "GetLevelDesc", "GetSurfaceLevel", "LockRect", "UnlockRect", "AddDirtyRect",
    };
    std::vector<ComMethodDesc> m(19);
    for (size_t i = 0; i < 19; ++i) {
        m[i].name = kTexNames8[i];
        m[i].arg_count_with_this = kTexArgs8[i];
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
    m[14] = {"GetLevelDesc", 3, [](HleContext& ctx) -> uint64_t {
        if (static_cast<uint32_t>(ctx.Arg(1)) > 0) return 0x8876086CULL;  // D3DERR_INVALIDCALL
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t p = ctx.Arg(2);
        if (t && p) {
            WriteSurface8Desc(ctx.Memory(), p, t->format, t->pitch, t->width, t->height);
        }
        return 0;
    }};
    m[15] = {"GetSurfaceLevel", 3, [](HleContext& ctx) -> uint64_t {
        if (static_cast<uint32_t>(ctx.Arg(1)) > 0) return 0x8876086CULL;
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t ppsurf = ctx.Arg(2);
        if (!t || !ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = t->width;
        s->height = t->height;
        s->format = t->format;
        s->pitch = t->pitch;
        s->owner_device_com = t->owner_device_com;
        s->parent_tex = t;
        ctx.Memory().WritePointer(ppsurf, CreateSurface8Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[16] = {"LockRect", 5, [](HleContext& ctx) -> uint64_t {
        if (static_cast<uint32_t>(ctx.Arg(1)) > 0) return 0x8876086CULL;
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        uint64_t pLocked = ctx.Arg(2);
        uint64_t pRect = ctx.Arg(3);
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(4));
        if (!t || !pLocked) return 0x80070057ULL;
        t->last_lock_readonly = (flags & 0x10U) != 0;
        ++t->lock_rect_count;
        if (!t->guest_lock_buf) {
            t->guest_lock_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(t->pitch) * t->height, true);
            if (!t->rgba_cache.empty()) {
                SyncGuestBufferFromRgbaCache(ctx.Memory(), t->guest_lock_buf, t->format, t->pitch,
                                             t->width, t->height, t->rgba_cache);
            }
        }
        uint64_t byte_off = ComputeLockRectOffset(ctx.Memory(), pRect, t->pitch, t->format, t->width, t->height);
        ctx.Memory().WriteU32(pLocked + 0, t->pitch);
        ctx.Memory().WritePointer(pLocked + (ctx.Is64Bit() ? 8 : 4), t->guest_lock_buf + byte_off);
        return 0;
    }};
    m[17] = {"UnlockRect", 2, [](HleContext& ctx) -> uint64_t {
        if (static_cast<uint32_t>(ctx.Arg(1)) > 0) return 0x8876086CULL;
        auto t = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(0));
        if (t && !t->last_lock_readonly) {
            UploadTextureFromBuffer(ctx.GetEmulator(), t);
        }
        if (t) {
            t->last_lock_readonly = false;
        }
        return 0;
    }};
    m[18] = {"AddDirtyRect", 2, [](HleContext&) -> uint64_t { return 0; }};
    uint64_t obj = GetComStore(emu)->CreateObject(emu, "IDirect3DTexture8", m, tex);
    if (tex) tex->com_handle = obj;
    return obj;
}

uint64_t CreateBuffer8Com(Emulator& emu, const char* iface_name, std::shared_ptr<D3DBufferImpl> buf) {
    // IUnknown(3) + IDirect3DResource8(8) + Lock(5), Unlock(1), GetDesc(2) = 14 slots
    static constexpr uint32_t kBufArgs8[14] = {3, 1, 1, 2, 5, 4, 2, 2, 1, 1, 1, 5, 1, 2};
    static constexpr const char* kBufNames8[14] = {
        "QueryInterface", "AddRef", "Release", "GetDevice",
        "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "SetPriority", "GetPriority", "PreLoad", "GetType",
        "Lock", "Unlock", "GetDesc",
    };
    std::vector<ComMethodDesc> m(14);
    for (size_t i = 0; i < 14; ++i) {
        m[i].name = kBufNames8[i];
        m[i].arg_count_with_this = kBufArgs8[i];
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
        uint32_t off = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t ppb = ctx.Arg(3);
        if (!b || !ppb) return 0x80070057ULL;
        ctx.Memory().WritePointer(ppb, b->guest_buf + off);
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

uint64_t CreateDevice8Com(Emulator& emu, uint64_t parent_d3d8, uint32_t adapter, uint32_t dev_type,
                          uint64_t focus_hwnd, uint32_t behavior, uint32_t width, uint32_t height) {
    auto state = std::make_shared<D3DDeviceState>(emu, width, height);
    state->SetParentD3D(parent_d3d8);
    state->SetCreationParameters(adapter, dev_type, focus_hwnd, behavior);
    auto dev_ref = std::make_shared<ActiveD3DDeviceRef>();
    dev_ref->dev = state;
    emu.SetStateObject("active_d3d_device", dev_ref);

    static constexpr uint32_t kArgCounts8[98] = {
        3,1,1,1,1,2,2,2,2,2,4,4,2,3,2,5,4,2,3,2,
        8,9,7,6,6,7,6,5,6,3,2,3,2,2,1,1,7,3,3,3,
        2,2,2,2,3,3,3,3,3,3,3,3,1,2,2,2,2,3,2,2,
        3,3,4,4,2,4,3,3,2,2,4,6,5,9,6,5,2,2,2,4,
        4,4,4,4,4,3,3,3,2,2,2,4,4,4,4,4,2,1
    };
    static constexpr const char* kMethodNames8[98] = {
        "QueryInterface", "AddRef", "Release", "TestCooperativeLevel", "GetAvailableTextureMem",
        "ResourceManagerDiscardBytes", "GetDirect3D", "GetDeviceCaps", "GetDisplayMode", "GetCreationParameters",
        "SetCursorProperties", "SetCursorPosition", "ShowCursor", "CreateAdditionalSwapChain", "Reset",
        "Present", "GetBackBuffer", "GetRasterStatus", "SetGammaRamp", "GetGammaRamp",
        "CreateTexture", "CreateVolumeTexture", "CreateCubeTexture", "CreateVertexBuffer", "CreateIndexBuffer",
        "CreateRenderTarget", "CreateDepthStencilSurface", "CreateImageSurface", "CopyRects", "UpdateTexture",
        "GetFrontBuffer", "SetRenderTarget", "GetRenderTarget", "GetDepthStencilSurface", "BeginScene",
        "EndScene", "Clear", "SetTransform", "GetTransform", "MultiplyTransform",
        "SetViewport", "GetViewport", "SetMaterial", "GetMaterial", "SetLight",
        "GetLight", "LightEnable", "GetLightEnable", "SetClipPlane", "GetClipPlane",
        "SetRenderState", "GetRenderState", "BeginStateBlock", "EndStateBlock", "ApplyStateBlock",
        "CaptureStateBlock", "DeleteStateBlock", "CreateStateBlock", "SetClipStatus", "GetClipStatus",
        "GetTexture", "SetTexture", "GetTextureStageState", "SetTextureStageState", "ValidateDevice",
        "GetInfo", "SetPaletteEntries", "GetPaletteEntries", "SetCurrentTexturePalette", "GetCurrentTexturePalette",
        "DrawPrimitive", "DrawIndexedPrimitive", "DrawPrimitiveUP", "DrawIndexedPrimitiveUP", "ProcessVertices",
        "CreateVertexShader", "SetVertexShader", "GetVertexShader", "DeleteVertexShader", "SetVertexShaderConstant",
        "GetVertexShaderConstant", "GetVertexShaderDeclaration", "GetVertexShaderFunction", "SetStreamSource", "GetStreamSource",
        "SetIndices", "GetIndices", "CreatePixelShader", "SetPixelShader", "GetPixelShader",
        "DeletePixelShader", "SetPixelShaderConstant", "GetPixelShaderConstant", "GetPixelShaderFunction", "DrawRectPatch",
        "DrawTriPatch", "DeletePatch", "Slot8_97",
    };

    std::vector<ComMethodDesc> m(98);
    for (size_t i = 0; i < 98; ++i) {
        m[i].name = kMethodNames8[i];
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
    m[4] = {"GetAvailableTextureMem", 1, [](HleContext&) -> uint64_t { return 256U * 1024U * 1024U; }};
    m[5] = {"ResourceManagerDiscardBytes", 2, [](HleContext&) -> uint64_t { return 0; }};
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
        if (!p) return 0x80070057ULL;
        WriteD3DCaps8(ctx.Memory(), p);
        return 0;
    }};
    m[8] = {"GetDisplayMode", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t p = ctx.Arg(1);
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
    m[11] = {"SetCursorPosition", 4, [](HleContext&) -> uint64_t { return 0; }};
    m[12] = {"ShowCursor", 2, [](HleContext&) -> uint64_t { return 0; }};
    m[14] = {"Reset", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pp = ctx.Arg(1);
        if (dev && pp) {
            uint32_t w = std::max<uint32_t>(1, ctx.Memory().ReadU32(pp));
            uint32_t h = std::max<uint32_t>(1, ctx.Memory().ReadU32(pp + 4));
            dev->ResizeBackbuffer(w, h);
        }
        return 0;
    }};
    m[15] = {"Present", 5, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) dev->Present();
        return 0;
    }};
    m[16] = {"GetBackBuffer", 4, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t ppsurf = ctx.Arg(3);
        if (!dev || !ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = dev->BackbufferWidth();
        s->height = dev->BackbufferHeight();
        s->format = kD3dFmtX8R8G8B8;
        s->pitch = s->width * 4;
        s->is_backbuffer = true;
        s->owner_device_com = ctx.Arg(0);
        s->owner_device = dev;
        ctx.Memory().WritePointer(ppsurf, CreateSurface8Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[20] = {"CreateTexture", 8, [](HleContext& ctx) -> uint64_t {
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
        tex->owner_device_com = ctx.Arg(0);
        tex->owner_emu = &ctx.GetEmulator();
        tex->emu_alive = ctx.GetEmulator().LifetimeToken();
        if (auto* rb = ctx.GetEmulator().RenderBackend()) {
            tex->backend_handle = rb->CreateTexture(w, h);
            if (tex->backend_handle != 0) {
                ctx.GetEmulator().IncrementActiveTextures();
            }
        }
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->NotifyTextureCreated(w, h, fmt);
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
        vb->owner_emu = &ctx.GetEmulator();
        vb->emu_alive = ctx.GetEmulator().LifetimeToken();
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
        ib->owner_emu = &ctx.GetEmulator();
        ib->emu_alive = ctx.GetEmulator().LifetimeToken();
        ib->guest_buf = ctx.Memory().AllocateHeap(std::max<uint32_t>(len, 16), true);
        ctx.Memory().WritePointer(ppib, CreateBuffer8Com(ctx.GetEmulator(), "IDirect3DIndexBuffer8", ib));
        return 0;
    }};
    m[25] = {"CreateRenderTarget", 7, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppsurf = ctx.Arg(6);
        if (!ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = w;
        s->height = h;
        s->format = fmt;
        s->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
        s->is_render_target = true;
        s->owner_device_com = ctx.Arg(0);
        s->owner_device = dev;
        ctx.Memory().WritePointer(ppsurf, CreateSurface8Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[27] = {"CreateImageSurface", 5, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(1)));
        uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ctx.Arg(2)));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t ppsurf = ctx.Arg(4);
        if (!ppsurf) return 0x80070057ULL;
        auto s = std::make_shared<D3DSurfaceImpl>();
        s->width = w;
        s->height = h;
        s->format = fmt;
        s->pitch = w * D3DDeviceState::BytesPerPixel(fmt);
        s->owner_device_com = ctx.Arg(0);
        s->owner_device = dev;
        ctx.Memory().WritePointer(ppsurf, CreateSurface8Com(ctx.GetEmulator(), s));
        return 0;
    }};
    m[28] = {"CopyRects", 6, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        auto src = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(1));
        uint64_t p_src_rects = ctx.Arg(2);
        uint32_t c_rects = static_cast<uint32_t>(ctx.Arg(3));
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(4));
        uint64_t p_dst_pts = ctx.Arg(5);
        if (!src || !dst) return 0x80070057ULL;

        std::vector<uint8_t> src_rgba;
        if (!ReadSurfaceRgba(ctx.GetEmulator(), src, src_rgba)) {
            if (dev) {
                dev->LogD3DStub("IDirect3DDevice8::CopyRects(SKIPPED)", "empty source surface buffer");
            }
            return 0;
        }

        struct CopyOp {
            int32_t sx = 0, sy = 0;
            uint32_t cw = 0, ch = 0;
            int32_t dx = 0, dy = 0;
        };
        std::vector<CopyOp> ops;
        if (c_rects == 0 || p_src_rects == 0) {
            CopyOp op;
            op.sx = 0;
            op.sy = 0;
            op.cw = std::min(src->width, dst->width);
            op.ch = std::min(src->height, dst->height);
            op.dx = 0;
            op.dy = 0;
            ops.push_back(op);
        } else {
            ops.reserve(c_rects);
            for (uint32_t i = 0; i < c_rects; ++i) {
                uint64_t raddr = p_src_rects + static_cast<uint64_t>(i) * 16;
                int32_t l = static_cast<int32_t>(ctx.Memory().ReadU32(raddr + 0));
                int32_t t = static_cast<int32_t>(ctx.Memory().ReadU32(raddr + 4));
                int32_t r = static_cast<int32_t>(ctx.Memory().ReadU32(raddr + 8));
                int32_t b = static_cast<int32_t>(ctx.Memory().ReadU32(raddr + 12));
                if (r <= l || b <= t) continue;
                CopyOp op;
                op.sx = l;
                op.sy = t;
                op.cw = static_cast<uint32_t>(r - l);
                op.ch = static_cast<uint32_t>(b - t);
                if (p_dst_pts != 0) {
                    uint64_t ptaddr = p_dst_pts + static_cast<uint64_t>(i) * 8;
                    op.dx = static_cast<int32_t>(ctx.Memory().ReadU32(ptaddr + 0));
                    op.dy = static_cast<int32_t>(ctx.Memory().ReadU32(ptaddr + 4));
                } else {
                    op.dx = l;
                    op.dy = t;
                }
                ops.push_back(op);
            }
        }

        if (dev) {
            std::string copy_msg =
                "CopyRects(" + std::to_string(src->width) + "x" + std::to_string(src->height) +
                " fmt=" + std::to_string(src->format) + " -> " +
                (dst->is_backbuffer ? "BackBuffer" : (dst->parent_tex ? "TextureSurface" : "ImageSurface")) +
                " " + std::to_string(dst->width) + "x" + std::to_string(dst->height) +
                " fmt=" + std::to_string(dst->format) + ", ops=" + std::to_string(ops.size()) + ")";
            dev->TraceFirstTexturedFrame(copy_msg);
            dev->TraceFirstUntexturedFrame(copy_msg);
            if (dev->IsDumpRecordingOrBuffering()) {
                std::ostringstream oss;
                const char* src_kind = src->is_backbuffer ? "BackBuffer"
                                                          : (src->parent_tex ? "TextureSurface"
                                                                             : (src->is_render_target ? "RenderTarget" : "ImageSurface"));
                const char* dst_kind = dst->is_backbuffer ? "BackBuffer"
                                                          : (dst->parent_tex ? "TextureSurface"
                                                                             : (dst->is_render_target ? "RenderTarget" : "ImageSurface"));
                oss << "CopyRects(src=" << src_kind << " " << src->width << "x" << src->height
                    << " fmt=" << src->format << "(" << D3DDeviceState::FormatName(src->format) << ")"
                    << " -> dst=" << dst_kind << " " << dst->width << "x" << dst->height
                    << " fmt=" << dst->format << "(" << D3DDeviceState::FormatName(dst->format) << ")"
                    << ", cRects=" << c_rects << ", ops=[";
                for (size_t i = 0; i < ops.size() && i < 8; ++i) {
                    if (i > 0) oss << ",";
                    oss << "(" << ops[i].sx << "," << ops[i].sy << "," << ops[i].cw << "x" << ops[i].ch
                        << "->" << ops[i].dx << "," << ops[i].dy << ")";
                }
                if (ops.size() > 8) oss << ",...";
                oss << "])";
                dev->RecordDumpEvent(oss.str());
            }
        }

        if (dst->is_backbuffer && dev) {
            for (const auto& op : ops) {
                dev->BlitRgbaToBackbuffer(src_rgba.data(), src->width, src->height,
                                          op.sx, op.sy, op.cw, op.ch, op.dx, op.dy);
            }
            return 0;
        }

        if (dst->parent_tex) {
            auto tex = dst->parent_tex;
            ++tex->copy_write_count;
            size_t tex_rgba_sz = static_cast<size_t>(tex->width) * tex->height * 4;
            if (tex->rgba_cache.size() != tex_rgba_sz) {
                tex->rgba_cache.assign(tex_rgba_sz, 0);
            }
            for (const auto& op : ops) {
                for (uint32_t row = 0; row < op.ch; ++row) {
                    int32_t sy = op.sy + static_cast<int32_t>(row);
                    int32_t dy = op.dy + static_cast<int32_t>(row);
                    if (sy < 0 || dy < 0 ||
                        static_cast<uint32_t>(sy) >= src->height ||
                        static_cast<uint32_t>(dy) >= tex->height) {
                        continue;
                    }
                    for (uint32_t col = 0; col < op.cw; ++col) {
                        int32_t sx = op.sx + static_cast<int32_t>(col);
                        int32_t dx = op.dx + static_cast<int32_t>(col);
                        if (sx < 0 || dx < 0 ||
                            static_cast<uint32_t>(sx) >= src->width ||
                            static_cast<uint32_t>(dx) >= tex->width) {
                            continue;
                        }
                        const size_t s_off = (static_cast<size_t>(sy) * src->width + static_cast<size_t>(sx)) * 4;
                        const size_t d_off = (static_cast<size_t>(dy) * tex->width + static_cast<size_t>(dx)) * 4;
                        tex->rgba_cache[d_off + 0] = src_rgba[s_off + 0];
                        tex->rgba_cache[d_off + 1] = src_rgba[s_off + 1];
                        tex->rgba_cache[d_off + 2] = src_rgba[s_off + 2];
                        tex->rgba_cache[d_off + 3] = src_rgba[s_off + 3];
                    }
                }
            }
            if (tex->backend_handle != 0) {
                if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                    rb->UpdateTexture(tex->backend_handle, tex->rgba_cache.data(), tex->width, tex->height);
                }
            }
            if (tex->guest_lock_buf != 0) {
                SyncGuestBufferFromRgbaCache(ctx.Memory(), tex->guest_lock_buf, tex->format, tex->pitch,
                                             tex->width, tex->height, tex->rgba_cache);
            }
            return 0;
        }

        // ImageSurface / RenderTarget destination
        uint64_t dst_buf = dst->guest_lock_buf;
        uint32_t dst_pitch = dst->pitch ? dst->pitch : dst->width * D3DDeviceState::BytesPerPixel(dst->format);
        dst->pitch = dst_pitch;
        if (!dst_buf) {
            dst_buf = ctx.Memory().AllocateHeap(static_cast<uint64_t>(dst_pitch) * dst->height, true);
            dst->guest_lock_buf = dst_buf;
        }
        uint64_t src_buf = src->parent_tex ? src->parent_tex->guest_lock_buf : src->guest_lock_buf;
        uint32_t src_pitch = src->parent_tex ? src->parent_tex->pitch : src->pitch;
        if (src_buf && src_pitch > 0 && src->format == dst->format) {
            uint32_t bpp = D3DDeviceState::BytesPerPixel(dst->format);
            for (const auto& op : ops) {
                for (uint32_t row = 0; row < op.ch; ++row) {
                    int32_t sy = op.sy + static_cast<int32_t>(row);
                    int32_t dy = op.dy + static_cast<int32_t>(row);
                    if (sy < 0 || dy < 0 ||
                        static_cast<uint32_t>(sy) >= src->height ||
                        static_cast<uint32_t>(dy) >= dst->height ||
                        op.sx < 0 || op.dx < 0) {
                        continue;
                    }
                    uint32_t safe_w = std::min({op.cw, src->width - static_cast<uint32_t>(op.sx),
                                                dst->width - static_cast<uint32_t>(op.dx)});
                    if (safe_w > 0) {
                        std::vector<uint8_t> row_tmp(static_cast<size_t>(safe_w) * bpp);
                        ctx.Memory().ReadBytes(src_buf + static_cast<uint64_t>(sy) * src_pitch + static_cast<uint64_t>(op.sx) * bpp,
                                               row_tmp.data(), row_tmp.size());
                        ctx.Memory().WriteBytes(dst_buf + static_cast<uint64_t>(dy) * dst_pitch + static_cast<uint64_t>(op.dx) * bpp,
                                                row_tmp.data(), row_tmp.size());
                    }
                }
            }
        } else {
            std::vector<uint8_t> dst_rgba;
            if (!ReadSurfaceRgba(ctx.GetEmulator(), dst, dst_rgba)) {
                dst_rgba.assign(static_cast<size_t>(dst->width) * dst->height * 4, 0);
            }
            for (const auto& op : ops) {
                for (uint32_t row = 0; row < op.ch; ++row) {
                    int32_t sy = op.sy + static_cast<int32_t>(row);
                    int32_t dy = op.dy + static_cast<int32_t>(row);
                    if (sy < 0 || dy < 0 ||
                        static_cast<uint32_t>(sy) >= src->height ||
                        static_cast<uint32_t>(dy) >= dst->height) {
                        continue;
                    }
                    for (uint32_t col = 0; col < op.cw; ++col) {
                        int32_t sx = op.sx + static_cast<int32_t>(col);
                        int32_t dx = op.dx + static_cast<int32_t>(col);
                        if (sx < 0 || dx < 0 ||
                            static_cast<uint32_t>(sx) >= src->width ||
                            static_cast<uint32_t>(dx) >= dst->width) {
                            continue;
                        }
                        const size_t s_off = (static_cast<size_t>(sy) * src->width + static_cast<size_t>(sx)) * 4;
                        const size_t d_off = (static_cast<size_t>(dy) * dst->width + static_cast<size_t>(dx)) * 4;
                        dst_rgba[d_off + 0] = src_rgba[s_off + 0];
                        dst_rgba[d_off + 1] = src_rgba[s_off + 1];
                        dst_rgba[d_off + 2] = src_rgba[s_off + 2];
                        dst_rgba[d_off + 3] = src_rgba[s_off + 3];
                    }
                }
            }
            SyncGuestBufferFromRgbaCache(ctx.Memory(), dst_buf, dst->format, dst_pitch,
                                         dst->width, dst->height, dst_rgba);
        }
        return 0;
    }};
    m[29] = {"UpdateTexture", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        auto src_tex = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(1));
        auto dst_tex = GetComStore(ctx.GetEmulator())->GetImpl<D3DTextureImpl>(ctx.Arg(2));
        if (!src_tex || !dst_tex) {
            if (dev) dev->LogD3DStub("IDirect3DDevice8::UpdateTexture(SKIPPED)", "null src or dst texture");
            return 0x80070057ULL;
        }
        std::vector<uint8_t> src_rgba;
        if (src_tex->guest_lock_buf) {
            size_t raw_sz = static_cast<size_t>(src_tex->pitch) * src_tex->height;
            std::vector<uint8_t> raw(raw_sz);
            ctx.Memory().ReadBytes(src_tex->guest_lock_buf, raw.data(), raw_sz);
            D3DDeviceState::ConvertTextureToRgba8888(src_tex->format, raw.data(), src_tex->pitch,
                                                     src_tex->width, src_tex->height, src_rgba);
        } else if (!src_tex->rgba_cache.empty()) {
            src_rgba = src_tex->rgba_cache;
        } else {
            if (dev) dev->LogD3DStub("IDirect3DDevice8::UpdateTexture(SKIPPED)", "empty source texture");
            return 0;
        }
        if (dev && dev->IsDumpRecordingOrBuffering()) {
            char ub[224];
            std::snprintf(ub, sizeof(ub),
                          "UpdateTexture(srcTex=%u %ux%u fmt=%u(%s) -> dstTex=%u %ux%u fmt=%u(%s))",
                          src_tex->backend_handle, src_tex->width, src_tex->height,
                          src_tex->format, D3DDeviceState::FormatName(src_tex->format),
                          dst_tex->backend_handle, dst_tex->width, dst_tex->height,
                          dst_tex->format, D3DDeviceState::FormatName(dst_tex->format));
            dev->RecordDumpEvent(ub);
        }
        ++dst_tex->copy_write_count;
        size_t dst_sz = static_cast<size_t>(dst_tex->width) * dst_tex->height * 4;
        if (dst_tex->rgba_cache.size() != dst_sz) {
            dst_tex->rgba_cache.assign(dst_sz, 0);
        }
        uint32_t copy_w = std::min(src_tex->width, dst_tex->width);
        uint32_t copy_h = std::min(src_tex->height, dst_tex->height);
        for (uint32_t y = 0; y < copy_h; ++y) {
            std::memcpy(dst_tex->rgba_cache.data() + static_cast<size_t>(y) * dst_tex->width * 4,
                        src_rgba.data() + static_cast<size_t>(y) * src_tex->width * 4,
                        static_cast<size_t>(copy_w) * 4);
        }
        if (dst_tex->guest_lock_buf) {
            SyncGuestBufferFromRgbaCache(ctx.Memory(), dst_tex->guest_lock_buf, dst_tex->format,
                                         dst_tex->pitch, dst_tex->width, dst_tex->height, dst_tex->rgba_cache);
        }
        if (dst_tex->backend_handle) {
            if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                rb->UpdateTexture(dst_tex->backend_handle, dst_tex->rgba_cache.data(),
                                  dst_tex->width, dst_tex->height);
            }
        }
        return 0;
    }};
    m[31] = {"SetRenderTarget", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        auto rt = ctx.Arg(1) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(1)) : nullptr;
        auto zs = ctx.Arg(2) ? GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(2)) : nullptr;
        if (dev) {
            std::ostringstream detail;
            if (rt) {
                detail << "rt=" << (rt->is_backbuffer ? "BackBuffer" : (rt->parent_tex ? "TexSurf" : "RenderTarget"))
                       << "(" << rt->width << "x" << rt->height << ",fmt=" << rt->format
                       << "(" << D3DDeviceState::FormatName(rt->format) << "))";
            } else {
                detail << "rt=NULL";
            }
            if (zs) {
                detail << ", zstencil=" << zs->width << "x" << zs->height << "(fmt=" << zs->format << ")";
            } else {
                detail << ", zstencil=NULL";
            }
            if (!rt || !rt->is_backbuffer) {
                dev->LogD3DStub("IDirect3DDevice8::SetRenderTarget", detail.str());
            } else if (dev->IsDumpRecordingOrBuffering()) {
                dev->RecordDumpEvent("SetRenderTarget(" + detail.str() + ")");
            }
        }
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
    m[37] = {"SetTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) {
            std::array<float, 16> mat{};
            ctx.Memory().ReadBytes(ctx.Arg(2), mat.data(), sizeof(mat));
            dev->SetTransform(static_cast<uint32_t>(ctx.Arg(1)), mat);
        }
        return 0;
    }};
    m[38] = {"GetTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) {
            auto mat = dev->GetTransform(static_cast<uint32_t>(ctx.Arg(1)));
            ctx.Memory().WriteBytes(ctx.Arg(2), mat.data(), sizeof(mat));
        }
        return 0;
    }};
    m[39] = {"MultiplyTransform", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) {
            std::array<float, 16> mat{};
            ctx.Memory().ReadBytes(ctx.Arg(2), mat.data(), sizeof(mat));
            dev->MultiplyTransform(static_cast<uint32_t>(ctx.Arg(1)), mat);
        }
        return 0;
    }};
    m[40] = {"SetViewport", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pvp = ctx.Arg(1);
        if (dev && pvp) {
            dev->SetViewport(ctx.Memory().ReadU32(pvp + 0), ctx.Memory().ReadU32(pvp + 4),
                             ctx.Memory().ReadU32(pvp + 8), ctx.Memory().ReadU32(pvp + 12),
                             U32BitsToFloat(ctx.Memory().ReadU32(pvp + 16)),
                             U32BitsToFloat(ctx.Memory().ReadU32(pvp + 20)));
        }
        return 0;
    }};
    m[41] = {"GetViewport", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pvp = ctx.Arg(1);
        if (!dev || !pvp) return 0x80070057ULL;
        ctx.Memory().WriteU32(pvp + 0, dev->ViewportX());
        ctx.Memory().WriteU32(pvp + 4, dev->ViewportY());
        ctx.Memory().WriteU32(pvp + 8, dev->ViewportW());
        ctx.Memory().WriteU32(pvp + 12, dev->ViewportH());
        ctx.Memory().WriteU32(pvp + 16, FloatToU32Bits(dev->ViewportMinZ()));
        ctx.Memory().WriteU32(pvp + 20, FloatToU32Bits(dev->ViewportMaxZ()));
        return 0;
    }};
    m[50] = {"SetRenderState", 3, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetRenderState(static_cast<uint32_t>(ctx.Arg(1)), static_cast<uint32_t>(ctx.Arg(2)));
        }
        return 0;
    }};
    m[51] = {"GetRenderState", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(2)) {
            ctx.Memory().WriteU32(ctx.Arg(2), dev->GetRenderState(static_cast<uint32_t>(ctx.Arg(1))));
        }
        return 0;
    }};
    m[60] = {"GetTexture", 3, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        uint64_t pptex = ctx.Arg(2);
        if (!dev || !pptex) return 0x80070057ULL;
        auto tex = dev->GetTexture(static_cast<uint32_t>(ctx.Arg(1)));
        if (tex && tex->com_handle) {
            GetComStore(ctx.GetEmulator())->AddRef(tex->com_handle);
            ctx.Memory().WritePointer(pptex, tex->com_handle);
        } else {
            ctx.Memory().WritePointer(pptex, 0);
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
    m[62] = {"GetTextureStageState", 4, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(3)) {
            ctx.Memory().WriteU32(ctx.Arg(3),
                                  dev->GetTextureStageState(static_cast<uint32_t>(ctx.Arg(1)),
                                                            static_cast<uint32_t>(ctx.Arg(2))));
        }
        return 0;
    }};
    m[63] = {"SetTextureStageState", 4, [](HleContext& ctx) -> uint64_t {
        if (auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0))) {
            dev->SetTextureStageState(static_cast<uint32_t>(ctx.Arg(1)),
                                      static_cast<uint32_t>(ctx.Arg(2)),
                                      static_cast<uint32_t>(ctx.Arg(3)));
        }
        return 0;
    }};
    m[64] = {"ValidateDevice", 2, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), 1);
        return 0;
    }};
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
            dev->DrawIndexedPrimitive(static_cast<uint32_t>(ctx.Arg(1)),
                                      dev->BaseVertexIndex(),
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
            uint32_t handle = static_cast<uint32_t>(ctx.Arg(1));
            if ((handle & 1U) != 0) {
                char hb[32];
                std::snprintf(hb, sizeof(hb), "handle=0x%X", handle);
                dev->LogD3DStub("IDirect3DDevice8::SetVertexShader(ShaderHandle)", hb);
            }
            dev->SetFVF(handle);
        }
        return 0;
    }};
    m[77] = {"GetVertexShader", 2, [](HleContext& ctx) -> uint64_t {
        auto dev = GetComStore(ctx.GetEmulator())->GetImpl<D3DDeviceState>(ctx.Arg(0));
        if (dev && ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), dev->GetFVF());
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
            uint64_t p = ctx.Arg(3);
            if (p) {
                ctx.Memory().ZeroFill(p, 1024);
                ctx.Memory().WriteCString(p + 0, "AetherWin Metal Adapter");
                ctx.Memory().WriteCString(p + 512, "Apple GPU (AetherWin D3D8->Metal)");
            }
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
        {"CheckDeviceFormat", 7, [](HleContext& ctx) -> uint64_t {
            uint32_t check_fmt = static_cast<uint32_t>(ctx.Arg(6));
            return D3DDeviceState::IsSupportedFormat(check_fmt) ? 0ULL : 0x8876086AULL;  // D3DERR_NOTAVAILABLE
        }},
        {"CheckDeviceMultiSampleType", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"CheckDepthStencilMatch", 6, [](HleContext&) -> uint64_t { return 0; }},
        {"GetDeviceCaps", 4, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(3);
            if (p) WriteD3DCaps8(ctx.Memory(), p);
            return 0;
        }},
        {"GetAdapterMonitor", 2, [](HleContext&) -> uint64_t { return 1; }},
        {"CreateDevice", 7, [](HleContext& ctx) -> uint64_t {
            uint64_t d3d8_obj = ctx.Arg(0);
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
            uint64_t dev = CreateDevice8Com(ctx.GetEmulator(), d3d8_obj, adapter, dev_type, focus_hwnd, behavior, w, h);
            ctx.Memory().WritePointer(ppdev, dev);
            ctx.GetEmulator().Log(LogLevel::Info, "[D3D8] CreateDevice (" + std::to_string(w) + "x" + std::to_string(h) + ")");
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
