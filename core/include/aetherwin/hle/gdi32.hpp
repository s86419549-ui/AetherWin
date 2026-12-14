#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace aetherwin {

class Emulator;

namespace hle {

struct GdiBitmap {
    uint32_t width = 0;
    int32_t height = 0;  // positive = bottom-up, negative = top-down
    uint16_t bpp = 32;
    uint32_t pitch = 0;
    uint64_t guest_bits_addr = 0;
    std::vector<uint8_t> fallback_pixels;
};

struct GdiBrush {
    uint32_t color_bgr = 0;  // COLORREF 0x00BBGGRR
};

struct GdiFont {
    int32_t height = 16;
};

struct GdiDC {
    uint64_t hwnd = 0;
    uint32_t width = 640;
    uint32_t height = 480;
    uint64_t selected_bitmap = 0;
    uint64_t selected_brush = 0;
    uint64_t selected_font = 0;
    uint32_t text_color = 0x00000000U;
    uint32_t bk_mode = 2;  // OPAQUE
    bool is_memory_dc = false;
};

struct GdiState {
    uint64_t stock_white_brush = 0;
    uint64_t stock_black_brush = 0;
    uint64_t stock_null_brush = 0;
};

std::shared_ptr<GdiState> GetOrCreateGdiState(Emulator& emu);
void PresentBitmapToRenderBackend(Emulator& emu, const GdiBitmap& bmp, uint32_t dst_w, uint32_t dst_h);
void RegisterGdi32(Emulator& emu);

}  // namespace hle

}  // namespace aetherwin
