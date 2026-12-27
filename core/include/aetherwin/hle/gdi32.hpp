#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class Emulator;
class SoftwareTextRasterizer;

namespace hle {

struct GdiBitmap {
    uint32_t width = 0;
    int32_t height = 0;  // positive = bottom-up, negative = top-down
    uint16_t bpp = 32;
    uint32_t pitch = 0;
    uint32_t compression = 0;  // BI_RGB = 0, BI_BITFIELDS = 3
    uint32_t r_mask = 0;
    uint32_t g_mask = 0;
    uint32_t b_mask = 0;
    uint32_t a_mask = 0;
    std::vector<uint32_t> palette_bgr;  // COLORREF 0x00BBGGRR entries for <= 8bpp
    uint64_t guest_bits_addr = 0;
    std::vector<uint8_t> fallback_pixels;
    Emulator* owner_emu = nullptr;
    std::weak_ptr<bool> lifetime_token;

    GdiBitmap() = default;
    ~GdiBitmap();
    GdiBitmap(const GdiBitmap&) = delete;
    GdiBitmap& operator=(const GdiBitmap&) = delete;
    GdiBitmap(GdiBitmap&& other) noexcept;
    GdiBitmap& operator=(GdiBitmap&& other) noexcept;
};

struct GdiBrush {
    uint32_t color_bgr = 0;  // COLORREF 0x00BBGGRR
};

struct GdiFont {
    FontDesc desc;
};

struct GdiDC {
    uint64_t hwnd = 0;
    uint32_t width = 640;
    uint32_t height = 480;
    uint64_t selected_bitmap = 0;
    uint64_t selected_brush = 0;
    uint64_t selected_font = 0;
    uint32_t text_color = 0x00000000U;
    uint32_t bk_color = 0x00FFFFFFU;
    uint32_t bk_mode = 2;     // OPAQUE
    uint32_t text_align = 0;  // TA_LEFT | TA_TOP
    bool is_memory_dc = false;
};

struct GdiState {
    uint64_t stock_white_brush = 0;
    uint64_t stock_black_brush = 0;
    uint64_t stock_null_brush = 0;
    uint64_t stock_default_font = 0;
    uint64_t stock_default_bitmap = 0;
    uint32_t non_ws_text_log_count = 0;
    std::unique_ptr<SoftwareTextRasterizer> fallback_rasterizer;
};

std::shared_ptr<GdiState> GetOrCreateGdiState(Emulator& emu);
ITextRasterizer& GetActiveTextRasterizer(Emulator& emu);
void PresentBitmapToRenderBackend(Emulator& emu, const GdiBitmap& bmp, uint32_t dst_w, uint32_t dst_h);
void GdiFillRectOnBitmap(Emulator& emu, const GdiBitmap& bmp,
                         int32_t left, int32_t top, int32_t right, int32_t bottom,
                         uint32_t color_bgr);
int32_t GdiDrawTextUtf16(Emulator& emu, uint64_t hdc_handle,
                         std::u16string_view text, uint64_t rect_ptr, uint32_t format);
int32_t GdiTextOutUtf16(Emulator& emu, uint64_t hdc_handle, int32_t x, int32_t y,
                        std::u16string_view text, const char* api_name,
                        int32_t* out_width = nullptr, int32_t* out_height = nullptr);
void RegisterGdi32(Emulator& emu);

}  // namespace hle

}  // namespace aetherwin
