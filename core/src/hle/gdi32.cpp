#include "aetherwin/hle/gdi32.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

std::shared_ptr<GdiState> GetOrCreateGdiState(Emulator& emu) {
    auto st = emu.GetStateObject<GdiState>("gdi32");
    if (!st) {
        st = std::make_shared<GdiState>();
        auto white = std::make_shared<GdiBrush>();
        white->color_bgr = 0x00FFFFFFU;
        auto black = std::make_shared<GdiBrush>();
        black->color_bgr = 0x00000000U;
        auto null_b = std::make_shared<GdiBrush>();
        null_b->color_bgr = 0x00000000U;
        st->stock_white_brush = emu.Handles().Allocate(HandleKind::Brush, white);
        st->stock_black_brush = emu.Handles().Allocate(HandleKind::Brush, black);
        st->stock_null_brush = emu.Handles().Allocate(HandleKind::Brush, null_b);
        emu.SetStateObject("gdi32", st);
    }
    return st;
}

void PresentBitmapToRenderBackend(Emulator& emu, const GdiBitmap& bmp, uint32_t dst_w, uint32_t dst_h) {
    auto* rb = emu.RenderBackend();
    if (!rb || bmp.width == 0 || bmp.height == 0) {
        return;
    }
    uint32_t w = (dst_w > 0) ? std::min(dst_w, bmp.width) : bmp.width;
    uint32_t abs_h = static_cast<uint32_t>(std::abs(bmp.height));
    uint32_t h = (dst_h > 0) ? std::min(dst_h, abs_h) : abs_h;
    bool bottom_up = (bmp.height > 0);

    size_t src_bytes = static_cast<size_t>(bmp.pitch) * abs_h;
    std::vector<uint8_t> raw(src_bytes);
    if (bmp.guest_bits_addr != 0) {
        emu.Memory().ReadBytes(bmp.guest_bits_addr, raw.data(), src_bytes);
    } else if (bmp.fallback_pixels.size() >= src_bytes) {
        std::memcpy(raw.data(), bmp.fallback_pixels.data(), src_bytes);
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 255);
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t sy = bottom_up ? (abs_h - 1 - y) : y;
        const uint8_t* src_row = raw.data() + static_cast<size_t>(sy) * bmp.pitch;
        uint8_t* dst_row = rgba.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x) {
            if (bmp.bpp == 32) {
                uint8_t b = src_row[x * 4 + 0];
                uint8_t g = src_row[x * 4 + 1];
                uint8_t r = src_row[x * 4 + 2];
                dst_row[x * 4 + 0] = r;
                dst_row[x * 4 + 1] = g;
                dst_row[x * 4 + 2] = b;
                dst_row[x * 4 + 3] = 255;
            } else if (bmp.bpp == 24) {
                uint8_t b = src_row[x * 3 + 0];
                uint8_t g = src_row[x * 3 + 1];
                uint8_t r = src_row[x * 3 + 2];
                dst_row[x * 4 + 0] = r;
                dst_row[x * 4 + 1] = g;
                dst_row[x * 4 + 2] = b;
                dst_row[x * 4 + 3] = 255;
            }
        }
    }
    rb->PresentFramebuffer(rgba.data(), w, h);
}

void RegisterGdi32(Emulator& emu) {
    auto& d = emu.Dispatcher();

    d.Register("gdi32.dll", "CreateCompatibleDC", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto dc = std::make_shared<GdiDC>();
        dc->is_memory_dc = true;
        if (auto src_dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC)) {
            dc->width = src_dc->width;
            dc->height = src_dc->height;
        }
        return ctx.GetEmulator().Handles().Allocate(HandleKind::DC, dc);
    });

    d.Register("gdi32.dll", "DeleteDC", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Close(ctx.Arg(0)) ? 1 : 0;
    });

    d.Register("gdi32.dll", "SelectObject", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint64_t obj = ctx.Arg(1);
        if (!dc) return 0;
        if (ctx.GetEmulator().Handles().Get<GdiBitmap>(obj, HandleKind::Bitmap)) {
            uint64_t prev = dc->selected_bitmap;
            dc->selected_bitmap = obj;
            return prev;
        }
        if (ctx.GetEmulator().Handles().Get<GdiBrush>(obj, HandleKind::Brush)) {
            uint64_t prev = dc->selected_brush;
            dc->selected_brush = obj;
            return prev;
        }
        if (ctx.GetEmulator().Handles().Get<GdiFont>(obj, HandleKind::Font)) {
            uint64_t prev = dc->selected_font;
            dc->selected_font = obj;
            return prev;
        }
        return 0;
    });

    d.Register("gdi32.dll", "DeleteObject", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Close(ctx.Arg(0)) ? 1 : 0;
    });

    d.Register("gdi32.dll", "GetStockObject", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        int id = ctx.ArgI32(0);
        auto st = GetOrCreateGdiState(ctx.GetEmulator());
        if (id == 4) return st->stock_black_brush;   // BLACK_BRUSH
        if (id == 5) return st->stock_null_brush;    // NULL_BRUSH
        return st->stock_white_brush;
    });

    d.Register("gdi32.dll", "CreateSolidBrush", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto b = std::make_shared<GdiBrush>();
        b->color_bgr = static_cast<uint32_t>(ctx.Arg(0));
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Brush, b);
    });

    d.Register("gdi32.dll", "CreateCompatibleBitmap", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint32_t w = static_cast<uint32_t>(std::max<int32_t>(1, ctx.ArgI32(1)));
        uint32_t h = static_cast<uint32_t>(std::max<int32_t>(1, ctx.ArgI32(2)));
        auto bmp = std::make_shared<GdiBitmap>();
        bmp->width = w;
        bmp->height = -static_cast<int32_t>(h);
        bmp->bpp = 32;
        bmp->pitch = w * 4;
        bmp->guest_bits_addr = ctx.Memory().AllocateHeap(static_cast<uint64_t>(bmp->pitch) * h, true);
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Bitmap, bmp);
    });

    d.Register("gdi32.dll", "CreateDIBSection", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t pbmi = ctx.Arg(1);
        uint64_t ppvBits = ctx.Arg(3);
        if (!pbmi) return 0;
        int32_t width = static_cast<int32_t>(ctx.Memory().ReadU32(pbmi + 4));
        int32_t height = static_cast<int32_t>(ctx.Memory().ReadU32(pbmi + 8));
        uint16_t bpp = ctx.Memory().ReadU16(pbmi + 14);
        if (bpp == 0) bpp = 32;
        if (width <= 0 || height == 0) return 0;

        uint32_t abs_h = static_cast<uint32_t>(std::abs(height));
        uint32_t pitch = ((static_cast<uint32_t>(width) * bpp + 31U) / 32U) * 4U;
        uint64_t total_bytes = static_cast<uint64_t>(pitch) * abs_h;
        uint64_t bits_addr = ctx.Memory().AllocateHeap(total_bytes, true);
        if (!bits_addr) return 0;

        if (ppvBits) {
            ctx.Memory().WritePointer(ppvBits, bits_addr);
        }

        auto bmp = std::make_shared<GdiBitmap>();
        bmp->width = static_cast<uint32_t>(width);
        bmp->height = height;
        bmp->bpp = bpp;
        bmp->pitch = pitch;
        bmp->guest_bits_addr = bits_addr;
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Bitmap, bmp);
    });

    d.Register("gdi32.dll", "BitBlt", CallingConv::Stdcall, 9, [](HleContext& ctx) -> uint64_t {
        uint64_t hdc_dst = ctx.Arg(0);
        uint32_t cx = static_cast<uint32_t>(std::max<int32_t>(0, ctx.ArgI32(3)));
        uint32_t cy = static_cast<uint32_t>(std::max<int32_t>(0, ctx.ArgI32(4)));
        uint64_t hdc_src = ctx.Arg(5);

        auto dst_dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc_dst, HandleKind::DC);
        auto src_dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc_src, HandleKind::DC);
        if (!dst_dc || !src_dc || src_dc->selected_bitmap == 0) {
            return 0;
        }
        auto src_bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(src_dc->selected_bitmap, HandleKind::Bitmap);
        if (!src_bmp) return 0;

        if (!dst_dc->is_memory_dc) {
            PresentBitmapToRenderBackend(ctx.GetEmulator(), *src_bmp, cx ? cx : dst_dc->width, cy ? cy : dst_dc->height);
        } else if (dst_dc->selected_bitmap != 0) {
            auto dst_bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dst_dc->selected_bitmap, HandleKind::Bitmap);
            if (dst_bmp && dst_bmp->guest_bits_addr && src_bmp->guest_bits_addr) {
                size_t n = std::min(static_cast<size_t>(dst_bmp->pitch) * std::abs(dst_bmp->height),
                                    static_cast<size_t>(src_bmp->pitch) * std::abs(src_bmp->height));
                std::vector<uint8_t> tmp(n);
                ctx.Memory().ReadBytes(src_bmp->guest_bits_addr, tmp.data(), n);
                ctx.Memory().WriteBytes(dst_bmp->guest_bits_addr, tmp.data(), n);
            }
        }
        return 1;
    });

    d.Register("gdi32.dll", "StretchDIBits", CallingConv::Stdcall, 13, [](HleContext& ctx) -> uint64_t {
        uint64_t hdc = ctx.Arg(0);
        int32_t dst_w = ctx.ArgI32(3);
        int32_t dst_h = ctx.ArgI32(4);
        uint64_t lpBits = ctx.Arg(9);
        uint64_t lpbmi = ctx.Arg(10);
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc, HandleKind::DC);
        if (!dc || !lpBits || !lpbmi) return 0;

        GdiBitmap tmp;
        tmp.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        tmp.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        tmp.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (tmp.bpp == 0) tmp.bpp = 32;
        tmp.pitch = ((tmp.width * tmp.bpp + 31U) / 32U) * 4U;
        tmp.guest_bits_addr = lpBits;
        PresentBitmapToRenderBackend(ctx.GetEmulator(), tmp,
                                     static_cast<uint32_t>(std::max(0, dst_w)),
                                     static_cast<uint32_t>(std::max(0, dst_h)));
        return static_cast<uint64_t>(std::abs(tmp.height));
    });

    d.Register("gdi32.dll", "SetDIBitsToDevice", CallingConv::Stdcall, 12, [](HleContext& ctx) -> uint64_t {
        uint64_t hdc = ctx.Arg(0);
        uint32_t w = static_cast<uint32_t>(ctx.Arg(3));
        uint32_t h = static_cast<uint32_t>(ctx.Arg(4));
        uint64_t lpBits = ctx.Arg(9);
        uint64_t lpbmi = ctx.Arg(10);
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc, HandleKind::DC);
        if (!dc || !lpBits || !lpbmi) return 0;

        GdiBitmap tmp;
        tmp.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        tmp.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        tmp.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (tmp.bpp == 0) tmp.bpp = 32;
        tmp.pitch = ((tmp.width * tmp.bpp + 31U) / 32U) * 4U;
        tmp.guest_bits_addr = lpBits;
        PresentBitmapToRenderBackend(ctx.GetEmulator(), tmp, w, h);
        return h;
    });

    d.Register("gdi32.dll", "SetTextColor", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t color = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0xFFFFFFFFU;  // CLR_INVALID
        uint32_t prev = dc->text_color;
        dc->text_color = color;
        return prev;
    });

    d.Register("gdi32.dll", "SetBkMode", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t mode = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0;
        uint32_t prev = dc->bk_mode;
        dc->bk_mode = mode;
        return prev;
    });

    d.Register("gdi32.dll", "CreateFontA", CallingConv::Stdcall, 14, [](HleContext& ctx) -> uint64_t {
        auto font = std::make_shared<GdiFont>();
        font->height = ctx.ArgI32(0);
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Font, font);
    });

    d.Register("gdi32.dll", "TextOutA", CallingConv::Stdcall, 5, [](HleContext&) -> uint64_t {
        return 1;
    });
}

}  // namespace aetherwin::hle
