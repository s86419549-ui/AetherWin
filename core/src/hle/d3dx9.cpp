#include "aetherwin/hle/d3dx9.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/d3d9.hpp"
#include "aetherwin/hle/d3d_common.hpp"
#include "aetherwin/image_decoder.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t kD3dxDefault = 0xFFFFFFFFU;
constexpr uint32_t kHrInvalidArg = 0x80070057U;
constexpr uint32_t kD3dxErrInvalidData = 0x88760B59U;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

using Mat4 = std::array<float, 16>;

Mat4 MakeIdentity() {
    return {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
}

Mat4 MultiplyMat4(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[row * 4 + k] * b[k * 4 + col];
            }
            r[row * 4 + col] = sum;
        }
    }
    return r;
}

Vec3 ReadVec3(const MemoryManager& mem, uint64_t addr) {
    Vec3 v;
    if (addr) {
        mem.ReadBytes(addr, &v, sizeof(v));
    }
    return v;
}

Vec2 ReadVec2(const MemoryManager& mem, uint64_t addr) {
    Vec2 v;
    if (addr) {
        mem.ReadBytes(addr, &v, sizeof(v));
    }
    return v;
}

Mat4 ReadMat4(const MemoryManager& mem, uint64_t addr) {
    Mat4 m = MakeIdentity();
    if (addr) {
        mem.ReadBytes(addr, m.data(), sizeof(m));
    }
    return m;
}

void WriteMat4(MemoryManager& mem, uint64_t addr, const Mat4& m) {
    if (addr) {
        mem.WriteBytes(addr, m.data(), sizeof(m));
    }
}

Vec3 Vec3Sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 Vec3Cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float Vec3Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Vec3Norm(const Vec3& v) {
    float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-12f) return {0.0f, 0.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

Vec4 TransformVec3ByMat4(const Vec3& v, const Mat4& m) {
    // D3D row-vector convention: [x y z 1] * M
    return {
        v.x * m[0] + v.y * m[4] + v.z * m[8] + m[12],
        v.x * m[1] + v.y * m[5] + v.z * m[9] + m[13],
        v.x * m[2] + v.y * m[6] + v.z * m[10] + m[14],
        v.x * m[3] + v.y * m[7] + v.z * m[11] + m[15],
    };
}

struct D3dViewportHost {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 640;
    uint32_t h = 480;
    float min_z = 0.0f;
    float max_z = 1.0f;
};

D3dViewportHost ReadViewport(const MemoryManager& mem, uint64_t addr) {
    D3dViewportHost vp;
    if (addr) {
        vp.x = mem.ReadU32(addr + 0);
        vp.y = mem.ReadU32(addr + 4);
        vp.w = mem.ReadU32(addr + 8);
        vp.h = mem.ReadU32(addr + 12);
        uint32_t minz_b = mem.ReadU32(addr + 16);
        uint32_t maxz_b = mem.ReadU32(addr + 20);
        std::memcpy(&vp.min_z, &minz_b, sizeof(vp.min_z));
        std::memcpy(&vp.max_z, &maxz_b, sizeof(vp.max_z));
    }
    return vp;
}

Vec3 ProjectPoint(const Vec3& v, const D3dViewportHost& vp, const Mat4& wvp) {
    Vec4 clip = TransformVec3ByMat4(v, wvp);
    float inv_w = (std::fabs(clip.w) > 1e-12f) ? (1.0f / clip.w) : 1.0f;
    float ndc_x = clip.x * inv_w;
    float ndc_y = clip.y * inv_w;
    float ndc_z = clip.z * inv_w;
    return {
        static_cast<float>(vp.x) + (ndc_x + 1.0f) * 0.5f * static_cast<float>(vp.w),
        static_cast<float>(vp.y) + (1.0f - ndc_y) * 0.5f * static_cast<float>(vp.h),
        vp.min_z + ndc_z * (vp.max_z - vp.min_z),
    };
}

void WriteImageInfo(MemoryManager& mem, uint64_t pSrcInfo, uint32_t w, uint32_t h,
                    uint32_t fmt, ImageFormat img_fmt) {
    if (!pSrcInfo) return;
    // D3DXIMAGE_INFO is 28 bytes:
    //   Width(0), Height(4), Depth(8), MipLevels(12), Format(16), ResourceType(20), ImageFileFormat(24)
    uint32_t iff = 0;  // D3DXIFF_BMP
    switch (img_fmt) {
        case ImageFormat::Bmp: iff = 0; break;
        case ImageFormat::Jpg: iff = 1; break;
        case ImageFormat::Tga: iff = 2; break;
        case ImageFormat::Png: iff = 3; break;
        default: iff = 3; break;
    }
    mem.WriteU32(pSrcInfo + 0, w);
    mem.WriteU32(pSrcInfo + 4, h);
    mem.WriteU32(pSrcInfo + 8, 1);
    mem.WriteU32(pSrcInfo + 12, 1);
    mem.WriteU32(pSrcInfo + 16, fmt);
    mem.WriteU32(pSrcInfo + 20, 3);  // D3DRTYPE_TEXTURE
    mem.WriteU32(pSrcInfo + 24, iff);
}

bool ReadRectOpt(const MemoryManager& mem, uint64_t pRect, D3DRect& out) {
    if (!pRect) return false;
    out.x1 = static_cast<int32_t>(mem.ReadU32(pRect + 0));
    out.y1 = static_cast<int32_t>(mem.ReadU32(pRect + 4));
    out.x2 = static_cast<int32_t>(mem.ReadU32(pRect + 8));
    out.y2 = static_cast<int32_t>(mem.ReadU32(pRect + 12));
    return true;
}

std::vector<uint8_t> ReadGuestBytes(const MemoryManager& mem, uint64_t addr, size_t size) {
    std::vector<uint8_t> out(size);
    if (size > 0) {
        const uint8_t* p = mem.TranslateGuestPtr(addr, size);
        if (p) {
            std::memcpy(out.data(), p, size);
        } else {
            mem.ReadBytes(addr, out.data(), size);
        }
    }
    return out;
}

void BlitRgbaToSurface(Emulator& emu, D3DSurfaceImpl& dst,
                       const uint8_t* src_rgba, uint32_t src_w, uint32_t src_h,
                       const D3DRect* pSrcRect, const D3DRect* pDstRect, uint32_t color_key) {
    int32_t sx = pSrcRect ? pSrcRect->x1 : 0;
    int32_t sy = pSrcRect ? pSrcRect->y1 : 0;
    uint32_t srw = pSrcRect ? static_cast<uint32_t>(std::max<int32_t>(1, pSrcRect->x2 - pSrcRect->x1)) : src_w;
    uint32_t srh = pSrcRect ? static_cast<uint32_t>(std::max<int32_t>(1, pSrcRect->y2 - pSrcRect->y1)) : src_h;

    int32_t dx = pDstRect ? pDstRect->x1 : 0;
    int32_t dy = pDstRect ? pDstRect->y1 : 0;
    uint32_t drw = pDstRect ? static_cast<uint32_t>(std::max<int32_t>(1, pDstRect->x2 - pDstRect->x1)) : dst.width;
    uint32_t drh = pDstRect ? static_cast<uint32_t>(std::max<int32_t>(1, pDstRect->y2 - pDstRect->y1)) : dst.height;

    if (dst.is_backbuffer) {
        if (auto dev = dst.owner_device.lock()) {
            std::vector<uint8_t> keyed(static_cast<size_t>(srw) * srh * 4, 0);
            ApplyColorKeyAndBlitRgba(src_rgba, src_w, src_h, sx, sy, srw, srh,
                                     keyed.data(), srw, srh, 0, 0, srw, srh, color_key);
            dev->BlitRgbaToBackbuffer(keyed.data(), srw, srh, 0, 0, srw, srh, dx, dy);
        }
        return;
    }

    auto& dst_rgba = dst.parent_tex ? dst.parent_tex->rgba_cache : dst.rgba_cache;
    size_t needed = static_cast<size_t>(dst.width) * dst.height * 4;
    if (dst_rgba.size() != needed) {
        dst_rgba.assign(needed, 0);
    }
    ApplyColorKeyAndBlitRgba(src_rgba, src_w, src_h, sx, sy, srw, srh,
                             dst_rgba.data(), dst.width, dst.height, dx, dy, drw, drh, color_key);
    SyncSurfaceRgbaToBackend(emu, dst);
}

}  // namespace

void RegisterDirect3DX9(Emulator& emu) {
    auto& d = emu.Dispatcher();

    // 1. D3DXMatrixLookAtLH(pOut, pEye, pAt, pUp) — 4 args / 16B
    d.Register("d3dx9.dll", "D3DXMatrixLookAtLH", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Vec3 eye = ReadVec3(ctx.Memory(), ctx.Arg(1));
        Vec3 at = ReadVec3(ctx.Memory(), ctx.Arg(2));
        Vec3 up = ReadVec3(ctx.Memory(), ctx.Arg(3));
        Vec3 zaxis = Vec3Norm(Vec3Sub(at, eye));
        Vec3 xaxis = Vec3Norm(Vec3Cross(up, zaxis));
        Vec3 yaxis = Vec3Cross(zaxis, xaxis);
        Mat4 m = {
            xaxis.x, yaxis.x, zaxis.x, 0.0f,
            xaxis.y, yaxis.y, zaxis.y, 0.0f,
            xaxis.z, yaxis.z, zaxis.z, 0.0f,
            -Vec3Dot(xaxis, eye), -Vec3Dot(yaxis, eye), -Vec3Dot(zaxis, eye), 1.0f,
        };
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 2. D3DXMatrixPerspectiveFovLH(pOut, fovy, Aspect, zn, zf) — 5 args / 20B
    d.Register("d3dx9.dll", "D3DXMatrixPerspectiveFovLH", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        float fovy = ctx.ArgF32(1);
        float aspect = ctx.ArgF32(2);
        float zn = ctx.ArgF32(3);
        float zf = ctx.ArgF32(4);
        float t = std::tan(fovy * 0.5f);
        float y_scale = (std::fabs(t) > 1e-8f) ? (1.0f / t) : 1.0f;
        float x_scale = (std::fabs(aspect) > 1e-8f) ? (y_scale / aspect) : y_scale;
        float denom = zf - zn;
        float q = (std::fabs(denom) > 1e-8f) ? (zf / denom) : 1.0f;
        Mat4 m = {
            x_scale, 0.0f,    0.0f,    0.0f,
            0.0f,    y_scale, 0.0f,    0.0f,
            0.0f,    0.0f,    q,       1.0f,
            0.0f,    0.0f,    -zn * q, 0.0f,
        };
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 3. D3DXMatrixMultiply(pOut, pM1, pM2) — 3 args / 12B
    d.Register("d3dx9.dll", "D3DXMatrixMultiply", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Mat4 m1 = ReadMat4(ctx.Memory(), ctx.Arg(1));
        Mat4 m2 = ReadMat4(ctx.Memory(), ctx.Arg(2));
        WriteMat4(ctx.Memory(), pOut, MultiplyMat4(m1, m2));
        return pOut;
    });

    // 4. D3DXMatrixTranslation(pOut, x, y, z) — 4 args / 16B
    d.Register("d3dx9.dll", "D3DXMatrixTranslation", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Mat4 m = MakeIdentity();
        m[12] = ctx.ArgF32(1);
        m[13] = ctx.ArgF32(2);
        m[14] = ctx.ArgF32(3);
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 5. D3DXMatrixRotationX(pOut, Angle) — 2 args / 8B
    d.Register("d3dx9.dll", "D3DXMatrixRotationX", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        float a = ctx.ArgF32(1);
        float c = std::cos(a);
        float s = std::sin(a);
        Mat4 m = {
            1, 0,  0, 0,
            0, c,  s, 0,
            0, -s, c, 0,
            0, 0,  0, 1,
        };
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 6. D3DXMatrixRotationY(pOut, Angle) — 2 args / 8B
    d.Register("d3dx9.dll", "D3DXMatrixRotationY", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        float a = ctx.ArgF32(1);
        float c = std::cos(a);
        float s = std::sin(a);
        Mat4 m = {
            c, 0, -s, 0,
            0, 1,  0, 0,
            s, 0,  c, 0,
            0, 0,  0, 1,
        };
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 7. D3DXMatrixRotationZ(pOut, Angle) — 2 args / 8B
    d.Register("d3dx9.dll", "D3DXMatrixRotationZ", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        float a = ctx.ArgF32(1);
        float c = std::cos(a);
        float s = std::sin(a);
        Mat4 m = {
            c,  s, 0, 0,
            -s, c, 0, 0,
            0,  0, 1, 0,
            0,  0, 0, 1,
        };
        WriteMat4(ctx.Memory(), pOut, m);
        return pOut;
    });

    // 8. D3DXVec3Normalize(pOut, pV) — 2 args / 8B
    d.Register("d3dx9.dll", "D3DXVec3Normalize", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Vec3 n = Vec3Norm(ReadVec3(ctx.Memory(), ctx.Arg(1)));
        if (pOut) ctx.Memory().WriteBytes(pOut, &n, sizeof(n));
        return pOut;
    });

    // 9. D3DXVec2Normalize(pOut, pV) — 2 args / 8B
    d.Register("d3dx9.dll", "D3DXVec2Normalize", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Vec2 v = ReadVec2(ctx.Memory(), ctx.Arg(1));
        float len = std::sqrt(v.x * v.x + v.y * v.y);
        Vec2 n = (len >= 1e-12f) ? Vec2{v.x / len, v.y / len} : Vec2{0.0f, 0.0f};
        if (pOut) ctx.Memory().WriteBytes(pOut, &n, sizeof(n));
        return pOut;
    });

    // 10. D3DXVec3Transform(pOut, pV, pM) — 3 args / 12B
    d.Register("d3dx9.dll", "D3DXVec3Transform", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Vec3 v = ReadVec3(ctx.Memory(), ctx.Arg(1));
        Mat4 m = ReadMat4(ctx.Memory(), ctx.Arg(2));
        Vec4 out = TransformVec3ByMat4(v, m);
        if (pOut) ctx.Memory().WriteBytes(pOut, &out, sizeof(out));
        return pOut;
    });

    // 11. D3DXVec3Project(pOut, pV, pViewport, pProjection, pView, pWorld) — 6 args / 24B
    d.Register("d3dx9.dll", "D3DXVec3Project", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        Vec3 v = ReadVec3(ctx.Memory(), ctx.Arg(1));
        D3dViewportHost vp = ReadViewport(ctx.Memory(), ctx.Arg(2));
        Mat4 proj = ReadMat4(ctx.Memory(), ctx.Arg(3));
        Mat4 view = ReadMat4(ctx.Memory(), ctx.Arg(4));
        Mat4 world = ctx.Arg(5) ? ReadMat4(ctx.Memory(), ctx.Arg(5)) : MakeIdentity();
        Mat4 wvp = MultiplyMat4(MultiplyMat4(world, view), proj);
        Vec3 projected = ProjectPoint(v, vp, wvp);
        if (pOut) ctx.Memory().WriteBytes(pOut, &projected, sizeof(projected));
        return pOut;
    });

    // 12. D3DXVec3ProjectArray(pOut, OutStride, pV, VStride, pViewport, pProjection, pView, pWorld, n) — 9 args / 36B
    d.Register("d3dx9.dll", "D3DXVec3ProjectArray", CallingConv::Stdcall, 9, [](HleContext& ctx) -> uint64_t {
        uint64_t pOut = ctx.Arg(0);
        uint32_t out_stride = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t pV = ctx.Arg(2);
        uint32_t v_stride = static_cast<uint32_t>(ctx.Arg(3));
        D3dViewportHost vp = ReadViewport(ctx.Memory(), ctx.Arg(4));
        Mat4 proj = ReadMat4(ctx.Memory(), ctx.Arg(5));
        Mat4 view = ReadMat4(ctx.Memory(), ctx.Arg(6));
        Mat4 world = ctx.Arg(7) ? ReadMat4(ctx.Memory(), ctx.Arg(7)) : MakeIdentity();
        uint32_t n = static_cast<uint32_t>(ctx.Arg(8));
        if (pOut && pV && n > 0) {
            Mat4 wvp = MultiplyMat4(MultiplyMat4(world, view), proj);
            for (uint32_t i = 0; i < n; ++i) {
                Vec3 v = ReadVec3(ctx.Memory(), pV + static_cast<uint64_t>(i) * v_stride);
                Vec3 projected = ProjectPoint(v, vp, wvp);
                ctx.Memory().WriteBytes(pOut + static_cast<uint64_t>(i) * out_stride, &projected, sizeof(projected));
            }
        }
        return pOut;
    });

    // 13. D3DXCreateTexture(pDevice, Width, Height, MipLevels, Usage, Format, Pool, ppTexture) — 8 args / 32B
    d.Register("d3dx9.dll", "D3DXCreateTexture", CallingConv::Stdcall, 8, [](HleContext& ctx) -> uint64_t {
        uint64_t dev_com = ctx.Arg(0);
        uint32_t w = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t h = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(5));
        uint64_t pptex = ctx.Arg(7);
        if (!pptex) return kHrInvalidArg;
        if (w == 0 || w == kD3dxDefault) w = 1;
        if (h == 0 || h == kD3dxDefault) h = 1;
        if (fmt == kD3dFmtUnknown || fmt == kD3dxDefault) fmt = kD3dFmtA8R8G8B8;
        uint64_t tex_obj = CreateD3D9TextureObject(ctx.GetEmulator(), dev_com, w, h, fmt);
        ctx.Memory().WritePointer(pptex, tex_obj);
        return 0;
    });

    // 14. D3DXCreateTextureFromFileInMemoryEx(
    //       pDevice, pSrcData, SrcDataSize, Width, Height, MipLevels, Usage, Format,
    //       Pool, Filter, MipFilter, ColorKey, pSrcInfo, pPalette, ppTexture) — 15 args / 60B
    d.Register("d3dx9.dll", "D3DXCreateTextureFromFileInMemoryEx", CallingConv::Stdcall, 15,
               [](HleContext& ctx) -> uint64_t {
        uint64_t dev_com = ctx.Arg(0);
        uint64_t pSrcData = ctx.Arg(1);
        uint32_t src_size = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t req_w = static_cast<uint32_t>(ctx.Arg(3));
        uint32_t req_h = static_cast<uint32_t>(ctx.Arg(4));
        uint32_t fmt = static_cast<uint32_t>(ctx.Arg(7));
        uint32_t color_key = static_cast<uint32_t>(ctx.Arg(11));
        uint64_t pSrcInfo = ctx.Arg(12);
        uint64_t ppTexture = ctx.Arg(14);
        if (!pSrcData || src_size == 0 || !ppTexture) return kHrInvalidArg;

        auto bytes = ReadGuestBytes(ctx.Memory(), pSrcData, src_size);
        DecodedImage img;
        if (!DecodeImageFromMemory(bytes.data(), bytes.size(), img)) {
            ctx.GetEmulator().LogOnceOrCount(LogLevel::Warn, "D3DX9:DecodeFail",
                                             "[D3DX9] Failed to decode in-memory texture (" +
                                                 std::to_string(src_size) + " bytes)");
            return kD3dxErrInvalidData;
        }

        uint32_t dst_w = (req_w == 0 || req_w == kD3dxDefault || req_w == 0xFFFFFFFEU) ? img.width : req_w;
        uint32_t dst_h = (req_h == 0 || req_h == kD3dxDefault || req_h == 0xFFFFFFFEU) ? img.height : req_h;
        if (fmt == kD3dFmtUnknown || fmt == kD3dxDefault || fmt == 0xFFFFFFFEU) {
            fmt = kD3dFmtA8R8G8B8;
        }
        WriteImageInfo(ctx.Memory(), pSrcInfo, img.width, img.height, fmt, img.format);

        std::shared_ptr<D3DTextureImpl> tex;
        uint64_t tex_obj = CreateD3D9TextureObject(ctx.GetEmulator(), dev_com, dst_w, dst_h, fmt, &tex);
        if (!tex) return kHrInvalidArg;

        tex->rgba_cache.assign(static_cast<size_t>(dst_w) * dst_h * 4, 0);
        ApplyColorKeyAndBlitRgba(img.rgba.data(), img.width, img.height,
                                 0, 0, img.width, img.height,
                                 tex->rgba_cache.data(), dst_w, dst_h,
                                 0, 0, dst_w, dst_h, color_key);
        if (tex->backend_handle) {
            if (auto* rb = ctx.GetEmulator().RenderBackend()) {
                rb->UpdateTexture(tex->backend_handle, tex->rgba_cache.data(), dst_w, dst_h);
            }
        }
        ctx.Memory().WritePointer(ppTexture, tex_obj);
        return 0;
    });

    // 15. D3DXLoadSurfaceFromFileInMemory(
    //       pDestSurface, pDestPalette, pDestRect, pSrcData, SrcDataSize,
    //       pSrcRect, Filter, ColorKey, pSrcInfo) — 9 args / 36B
    d.Register("d3dx9.dll", "D3DXLoadSurfaceFromFileInMemory", CallingConv::Stdcall, 9,
               [](HleContext& ctx) -> uint64_t {
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t pDestRect = ctx.Arg(2);
        uint64_t pSrcData = ctx.Arg(3);
        uint32_t src_size = static_cast<uint32_t>(ctx.Arg(4));
        uint64_t pSrcRect = ctx.Arg(5);
        uint32_t color_key = static_cast<uint32_t>(ctx.Arg(7));
        uint64_t pSrcInfo = ctx.Arg(8);
        if (!dst || !pSrcData || src_size == 0) return kHrInvalidArg;

        auto bytes = ReadGuestBytes(ctx.Memory(), pSrcData, src_size);
        DecodedImage img;
        if (!DecodeImageFromMemory(bytes.data(), bytes.size(), img)) {
            return kD3dxErrInvalidData;
        }
        WriteImageInfo(ctx.Memory(), pSrcInfo, img.width, img.height, kD3dFmtA8R8G8B8, img.format);

        D3DRect sr{}, dr{};
        D3DRect* psr = ReadRectOpt(ctx.Memory(), pSrcRect, sr) ? &sr : nullptr;
        D3DRect* pdr = ReadRectOpt(ctx.Memory(), pDestRect, dr) ? &dr : nullptr;
        BlitRgbaToSurface(ctx.GetEmulator(), *dst, img.rgba.data(), img.width, img.height, psr, pdr, color_key);
        return 0;
    });

    // 16. D3DXLoadSurfaceFromMemory(
    //       pDestSurface, pDestPalette, pDestRect, pSrcMemory, SrcFormat,
    //       SrcPitch, pSrcPalette, pSrcRect, Filter, ColorKey) — 10 args / 40B
    d.Register("d3dx9.dll", "D3DXLoadSurfaceFromMemory", CallingConv::Stdcall, 10,
               [](HleContext& ctx) -> uint64_t {
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t pDestRect = ctx.Arg(2);
        uint64_t pSrcMemory = ctx.Arg(3);
        uint32_t src_fmt = static_cast<uint32_t>(ctx.Arg(4));
        uint32_t src_pitch = static_cast<uint32_t>(ctx.Arg(5));
        uint64_t pSrcRect = ctx.Arg(7);
        uint32_t color_key = static_cast<uint32_t>(ctx.Arg(9));
        if (!dst || !pSrcMemory || !pSrcRect) return kHrInvalidArg;

        D3DRect sr{}, dr{};
        ReadRectOpt(ctx.Memory(), pSrcRect, sr);
        D3DRect* pdr = ReadRectOpt(ctx.Memory(), pDestRect, dr) ? &dr : nullptr;
        uint32_t src_w = static_cast<uint32_t>(std::max<int32_t>(1, sr.x2 - sr.x1));
        uint32_t src_h = static_cast<uint32_t>(std::max<int32_t>(1, sr.y2 - sr.y1));
        uint32_t bpp = D3DDeviceState::BytesPerPixel(src_fmt);
        if (src_pitch == 0) src_pitch = src_w * bpp;
        uint64_t src_off = static_cast<uint64_t>(std::max(0, sr.y1)) * src_pitch +
                           static_cast<uint64_t>(std::max(0, sr.x1)) * bpp;
        size_t total_bytes = static_cast<size_t>(src_pitch) * src_h;
        auto raw = ReadGuestBytes(ctx.Memory(), pSrcMemory + src_off, total_bytes);
        std::vector<uint8_t> src_rgba;
        D3DDeviceState::ConvertTextureToRgba8888(src_fmt, raw.data(), src_pitch, src_w, src_h, src_rgba);
        BlitRgbaToSurface(ctx.GetEmulator(), *dst, src_rgba.data(), src_w, src_h, nullptr, pdr, color_key);
        return 0;
    });

    // 17. D3DXLoadSurfaceFromSurface(
    //       pDestSurface, pDestPalette, pDestRect, pSrcSurface,
    //       pSrcPalette, pSrcRect, Filter, ColorKey) — 8 args / 32B
    d.Register("d3dx9.dll", "D3DXLoadSurfaceFromSurface", CallingConv::Stdcall, 8,
               [](HleContext& ctx) -> uint64_t {
        auto dst = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(0));
        uint64_t pDestRect = ctx.Arg(2);
        auto src = GetComStore(ctx.GetEmulator())->GetImpl<D3DSurfaceImpl>(ctx.Arg(3));
        uint64_t pSrcRect = ctx.Arg(5);
        uint32_t color_key = static_cast<uint32_t>(ctx.Arg(7));
        if (!dst || !src) return kHrInvalidArg;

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
        if (!src_ptr) return 0;

        D3DRect sr{}, dr{};
        D3DRect* psr = ReadRectOpt(ctx.Memory(), pSrcRect, sr) ? &sr : nullptr;
        D3DRect* pdr = ReadRectOpt(ctx.Memory(), pDestRect, dr) ? &dr : nullptr;
        BlitRgbaToSurface(ctx.GetEmulator(), *dst, src_ptr, sw, sh, psr, pdr, color_key);
        return 0;
    });
}

}  // namespace aetherwin::hle
