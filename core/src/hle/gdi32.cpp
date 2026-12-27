#include "aetherwin/hle/gdi32.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "aetherwin/cp932.hpp"
#include "aetherwin/emulator.hpp"
#include "aetherwin/software_text_rasterizer.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t kTransparent = 1;
constexpr uint32_t kOpaque = 2;

constexpr uint32_t kTaRight = 2;
constexpr uint32_t kTaCenter = 6;
constexpr uint32_t kTaBottom = 8;
constexpr uint32_t kTaBaseline = 24;

constexpr uint32_t kEtoOpaque = 0x0002U;
constexpr uint32_t kEtoClipped = 0x0004U;

constexpr uint32_t kDtCenter = 0x0001U;
constexpr uint32_t kDtRight = 0x0002U;
constexpr uint32_t kDtVcenter = 0x0004U;
constexpr uint32_t kDtBottom = 0x0008U;
constexpr uint32_t kDtSingleline = 0x0020U;
constexpr uint32_t kDtNoclip = 0x0100U;
constexpr uint32_t kDtCalcrect = 0x0400U;

constexpr uint32_t kGgoMetrics = 0;
constexpr uint32_t kGgoBitmap = 1;
constexpr uint32_t kGgoGray2Bitmap = 4;
constexpr uint32_t kGgoGray4Bitmap = 5;
constexpr uint32_t kGgoGray8Bitmap = 6;

constexpr uint32_t kBiRgb = 0;
constexpr uint32_t kBiBitfields = 3;

constexpr uint32_t kRopSrcCopy = 0x00CC0020U;
constexpr uint32_t kRopPatCopy = 0x00F00021U;
constexpr uint32_t kRopBlackness = 0x00000042U;
constexpr uint32_t kRopWhiteness = 0x00FF0062U;

inline uint8_t ColorRefR(uint32_t c) noexcept { return static_cast<uint8_t>(c & 0xFFU); }
inline uint8_t ColorRefG(uint32_t c) noexcept { return static_cast<uint8_t>((c >> 8) & 0xFFU); }
inline uint8_t ColorRefB(uint32_t c) noexcept { return static_cast<uint8_t>((c >> 16) & 0xFFU); }

inline uint32_t MakeColorRef(uint8_t r, uint8_t g, uint8_t b) noexcept {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16);
}

struct MaskInfo {
    uint32_t mask = 0;
    uint32_t shift = 0;
    uint32_t max_val = 0;
};

MaskInfo ComputeMaskInfo(uint32_t mask) noexcept {
    MaskInfo info;
    info.mask = mask;
    if (mask == 0) return info;
    uint32_t s = 0;
    uint32_t m = mask;
    while ((m & 1U) == 0 && s < 32) {
        m >>= 1;
        ++s;
    }
    info.shift = s;
    info.max_val = m;
    return info;
}

uint8_t ExtractChannel(uint32_t pixel, const MaskInfo& mi) noexcept {
    if (mi.max_val == 0) return 0;
    uint32_t v = (pixel & mi.mask) >> mi.shift;
    return static_cast<uint8_t>(std::min<uint32_t>(255, (v * 255U + mi.max_val / 2U) / mi.max_val));
}

uint32_t PackChannel(uint8_t c, const MaskInfo& mi) noexcept {
    if (mi.max_val == 0) return 0;
    uint32_t v = (static_cast<uint32_t>(c) * mi.max_val + 127U) / 255U;
    return (v << mi.shift) & mi.mask;
}

void Resolve16BppMasks(const GdiBitmap& bmp, MaskInfo& r, MaskInfo& g, MaskInfo& b, MaskInfo& a) noexcept {
    if (bmp.compression == kBiBitfields && (bmp.r_mask | bmp.g_mask | bmp.b_mask) != 0) {
        r = ComputeMaskInfo(bmp.r_mask);
        g = ComputeMaskInfo(bmp.g_mask);
        b = ComputeMaskInfo(bmp.b_mask);
        a = ComputeMaskInfo(bmp.a_mask);
    } else {
        // Default BI_RGB 16bpp is X1R5G5B5.
        r = ComputeMaskInfo(0x7C00U);
        g = ComputeMaskInfo(0x03E0U);
        b = ComputeMaskInfo(0x001FU);
        a = ComputeMaskInfo(0x0000U);
    }
}

uint32_t FindNearestPaletteIndex(const GdiBitmap& bmp, uint8_t r, uint8_t g, uint8_t b) noexcept {
    if (bmp.palette_bgr.empty()) {
        if (bmp.bpp == 1) {
            uint32_t lum = (static_cast<uint32_t>(r) * 77U + g * 150U + b * 29U) >> 8;
            return lum >= 128U ? 1U : 0U;
        }
        return (static_cast<uint32_t>(r) * 77U + g * 150U + b * 29U) >> 8;
    }
    uint32_t best_idx = 0;
    int32_t best_dist = INT32_MAX;
    for (uint32_t i = 0; i < static_cast<uint32_t>(bmp.palette_bgr.size()); ++i) {
        int32_t dr = static_cast<int32_t>(r) - static_cast<int32_t>(ColorRefR(bmp.palette_bgr[i]));
        int32_t dg = static_cast<int32_t>(g) - static_cast<int32_t>(ColorRefG(bmp.palette_bgr[i]));
        int32_t db = static_cast<int32_t>(b) - static_cast<int32_t>(ColorRefB(bmp.palette_bgr[i]));
        int32_t dist = dr * dr + dg * dg + db * db;
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = i;
            if (dist == 0) break;
        }
    }
    return best_idx;
}

void ReadDibPixelRgba(const GdiBitmap& bmp, const uint8_t* row, uint32_t x,
                      uint8_t& out_r, uint8_t& out_g, uint8_t& out_b, uint8_t& out_a) noexcept {
    out_r = 0;
    out_g = 0;
    out_b = 0;
    out_a = 255;
    switch (bmp.bpp) {
        case 32: {
            out_b = row[x * 4 + 0];
            out_g = row[x * 4 + 1];
            out_r = row[x * 4 + 2];
            out_a = row[x * 4 + 3];
            break;
        }
        case 24: {
            out_b = row[x * 3 + 0];
            out_g = row[x * 3 + 1];
            out_r = row[x * 3 + 2];
            out_a = 255;
            break;
        }
        case 16: {
            uint16_t p = static_cast<uint16_t>(row[x * 2]) |
                         (static_cast<uint16_t>(row[x * 2 + 1]) << 8);
            MaskInfo rm, gm, bm, am;
            Resolve16BppMasks(bmp, rm, gm, bm, am);
            out_r = ExtractChannel(p, rm);
            out_g = ExtractChannel(p, gm);
            out_b = ExtractChannel(p, bm);
            out_a = (am.max_val != 0) ? ExtractChannel(p, am) : 255;
            break;
        }
        case 8: {
            uint8_t idx = row[x];
            if (idx < bmp.palette_bgr.size()) {
                uint32_t c = bmp.palette_bgr[idx];
                out_r = ColorRefR(c);
                out_g = ColorRefG(c);
                out_b = ColorRefB(c);
            } else {
                out_r = out_g = out_b = idx;
            }
            out_a = 255;
            break;
        }
        case 1: {
            uint8_t bit = (row[x >> 3] >> (7 - (x & 7))) & 1U;
            if (bit < bmp.palette_bgr.size()) {
                uint32_t c = bmp.palette_bgr[bit];
                out_r = ColorRefR(c);
                out_g = ColorRefG(c);
                out_b = ColorRefB(c);
            } else {
                out_r = out_g = out_b = bit ? 255 : 0;
            }
            out_a = 255;
            break;
        }
        default:
            break;
    }
}

void WriteDibPixelRgba(const GdiBitmap& bmp, uint8_t* row, uint32_t x,
                       uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    switch (bmp.bpp) {
        case 32: {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = a;
            break;
        }
        case 24: {
            row[x * 3 + 0] = b;
            row[x * 3 + 1] = g;
            row[x * 3 + 2] = r;
            break;
        }
        case 16: {
            MaskInfo rm, gm, bm, am;
            Resolve16BppMasks(bmp, rm, gm, bm, am);
            uint16_t p = static_cast<uint16_t>(PackChannel(r, rm) | PackChannel(g, gm) |
                                               PackChannel(b, bm) | PackChannel(a, am));
            row[x * 2 + 0] = static_cast<uint8_t>(p & 0xFFU);
            row[x * 2 + 1] = static_cast<uint8_t>((p >> 8) & 0xFFU);
            break;
        }
        case 8: {
            row[x] = static_cast<uint8_t>(FindNearestPaletteIndex(bmp, r, g, b));
            break;
        }
        case 1: {
            uint8_t idx = static_cast<uint8_t>(FindNearestPaletteIndex(bmp, r, g, b) & 1U);
            uint8_t& byte = row[x >> 3];
            uint8_t mask = static_cast<uint8_t>(1U << (7 - (x & 7)));
            if (idx) byte |= mask;
            else byte &= static_cast<uint8_t>(~mask);
            break;
        }
        default:
            break;
    }
}

struct DibBufferAccess {
    uint8_t* ptr = nullptr;
    size_t total_bytes = 0;
    uint32_t abs_height = 0;
    bool bottom_up = false;
    bool needs_writeback = false;
    uint64_t guest_addr = 0;
    std::vector<uint8_t> staging;

    uint8_t* RowPtr(uint32_t y, uint32_t pitch) noexcept {
        uint32_t sy = bottom_up ? (abs_height - 1 - y) : y;
        return ptr + static_cast<size_t>(sy) * pitch;
    }
};

bool MapDibBuffer(Emulator& emu, const GdiBitmap& bmp, DibBufferAccess& out, bool writable) {
    if (bmp.width == 0 || bmp.height == 0 || bmp.pitch == 0) return false;
    out.abs_height = static_cast<uint32_t>(std::abs(bmp.height));
    out.bottom_up = (bmp.height > 0);
    out.total_bytes = static_cast<size_t>(bmp.pitch) * out.abs_height;
    out.guest_addr = bmp.guest_bits_addr;
    out.needs_writeback = false;

    if (bmp.guest_bits_addr != 0) {
        if (writable) {
            if (uint8_t* direct = emu.Memory().TranslateGuestPtrWritable(bmp.guest_bits_addr, out.total_bytes)) {
                out.ptr = direct;
                return true;
            }
        } else {
            if (const uint8_t* direct = emu.Memory().TranslateGuestPtr(bmp.guest_bits_addr, out.total_bytes)) {
                out.ptr = const_cast<uint8_t*>(direct);
                return true;
            }
        }
        out.staging.resize(out.total_bytes);
        if (!emu.Memory().ReadBytes(bmp.guest_bits_addr, out.staging.data(), out.total_bytes)) {
            return false;
        }
        out.ptr = out.staging.data();
        out.needs_writeback = writable;
        return true;
    }
    if (bmp.fallback_pixels.size() >= out.total_bytes) {
        out.ptr = const_cast<uint8_t*>(bmp.fallback_pixels.data());
        return true;
    }
    return false;
}

void FlushDibBuffer(Emulator& emu, const DibBufferAccess& buf) {
    if (buf.needs_writeback && buf.guest_addr != 0 && !buf.staging.empty()) {
        emu.Memory().WriteBytes(buf.guest_addr, buf.staging.data(), buf.total_bytes);
    }
}

void BlendTextCoverage(const GdiBitmap& bmp, uint8_t* row, uint32_t x,
                       uint8_t fg_r, uint8_t fg_g, uint8_t fg_b, uint8_t cov) noexcept {
    if (cov == 0) return;
    if (cov == 255) {
        WriteDibPixelRgba(bmp, row, x, fg_r, fg_g, fg_b, 0);
        return;
    }
    uint8_t dr = 0, dg = 0, db = 0, da = 255;
    ReadDibPixelRgba(bmp, row, x, dr, dg, db, da);
    uint32_t inv = 255U - cov;
    uint8_t out_r = static_cast<uint8_t>((static_cast<uint32_t>(fg_r) * cov + static_cast<uint32_t>(dr) * inv + 127U) / 255U);
    uint8_t out_g = static_cast<uint8_t>((static_cast<uint32_t>(fg_g) * cov + static_cast<uint32_t>(dg) * inv + 127U) / 255U);
    uint8_t out_b = static_cast<uint8_t>((static_cast<uint32_t>(fg_b) * cov + static_cast<uint32_t>(db) * inv + 127U) / 255U);
    uint8_t out_a = static_cast<uint8_t>((static_cast<uint32_t>(da) * inv + 127U) / 255U);
    WriteDibPixelRgba(bmp, row, x, out_r, out_g, out_b, out_a);
}

void FillRectOnMappedDib(const GdiBitmap& bmp, DibBufferAccess& buf,
                         int32_t left, int32_t top, int32_t right, int32_t bottom,
                         uint32_t color_bgr, uint8_t alpha = 0) noexcept {
    int32_t x0 = std::max<int32_t>(0, left);
    int32_t y0 = std::max<int32_t>(0, top);
    int32_t x1 = std::min<int32_t>(static_cast<int32_t>(bmp.width), right);
    int32_t y1 = std::min<int32_t>(static_cast<int32_t>(buf.abs_height), bottom);
    if (x0 >= x1 || y0 >= y1) return;
    uint8_t r = ColorRefR(color_bgr);
    uint8_t g = ColorRefG(color_bgr);
    uint8_t b = ColorRefB(color_bgr);
    for (int32_t y = y0; y < y1; ++y) {
        uint8_t* row = buf.RowPtr(static_cast<uint32_t>(y), bmp.pitch);
        for (int32_t x = x0; x < x1; ++x) {
            WriteDibPixelRgba(bmp, row, static_cast<uint32_t>(x), r, g, b, alpha);
        }
    }
}

FontDesc GetDcFontDesc(Emulator& emu, const GdiDC& dc) {
    if (dc.selected_font != 0) {
        if (auto font = emu.Handles().Get<GdiFont>(dc.selected_font, HandleKind::Font)) {
            return font->desc;
        }
    }
    return FontDesc{};
}

bool IsWhitespaceOnly(std::u16string_view text) noexcept {
    for (char16_t ch : text) {
        if (ch != u' ' && ch != u'\t' && ch != u'\u3000' && ch != u'\r' && ch != u'\n') {
            return false;
        }
    }
    return true;
}

void LogFirstTextDraw(Emulator& emu, ITextRasterizer& rast, const FontDesc& font,
                      const GdiBitmap& bmp, std::u16string_view text) {
    std::string preview = Utf16ToUtf8(text.substr(0, std::min<size_t>(text.size(), 24)));
    char masks[64];
    std::snprintf(masks, sizeof(masks), "0x%X/0x%X/0x%X/0x%X",
                  bmp.r_mask, bmp.g_mask, bmp.b_mask, bmp.a_mask);
    std::ostringstream oss;
    oss << "[GDI][TEXT] First text draw rasterizer=" << rast.Name()
        << " face=\"" << (font.face_name_utf8.empty() ? "default" : font.face_name_utf8) << "\""
        << " height=" << font.height
        << " dib=" << bmp.width << "x" << std::abs(bmp.height)
        << " " << bmp.bpp << "bpp " << (bmp.height > 0 ? "bottom-up" : "top-down")
        << " comp=" << bmp.compression
        << " masks=" << masks
        << " text=\"" << preview << "\"";
    emu.LogOnceOrCount(LogLevel::Info, "GDI:TextDraw", oss.str());
}

void LogNonWhitespaceTextDraw(Emulator& emu, const char* api_name, int32_t x, int32_t y,
                              const GdiDC& dc, ITextRasterizer& rast, const FontDesc& font,
                              const GdiBitmap& bmp, uint32_t non_zero_px, std::u16string_view text) {
    if (IsWhitespaceOnly(text)) return;
    auto st = GetOrCreateGdiState(emu);
    if (st->non_ws_text_log_count >= 10) return;
    ++st->non_ws_text_log_count;
    std::string preview = Utf16ToUtf8(text.substr(0, std::min<size_t>(text.size(), 24)));
    char hex_col[16];
    std::snprintf(hex_col, sizeof(hex_col), "0x%06X", dc.text_color & 0x00FFFFFFU);
    std::ostringstream oss;
    oss << "[GDI][TEXT] #" << st->non_ws_text_log_count
        << " api=" << (api_name ? api_name : "Unknown")
        << " pos=(" << x << "," << y << ")"
        << " color=" << hex_col
        << " bkMode=" << dc.bk_mode
        << " dib=" << bmp.width << "x" << std::abs(bmp.height)
        << "(" << bmp.bpp << "bpp," << (bmp.height > 0 ? "bottom-up" : "top-down") << ")";
    if (st->non_ws_text_log_count == 1) {
        char masks[64];
        std::snprintf(masks, sizeof(masks), "0x%X/0x%X/0x%X/0x%X",
                      bmp.r_mask, bmp.g_mask, bmp.b_mask, bmp.a_mask);
        oss << " comp=" << bmp.compression << " masks=" << masks;
    }
    oss << " nonZeroPx=" << non_zero_px
        << " rasterizer=" << rast.Name()
        << " face=\"" << (font.face_name_utf8.empty() ? "default" : font.face_name_utf8) << "\""
        << " h=" << font.height
        << " text=\"" << preview << "\"";
    emu.Log(LogLevel::Info, oss.str());
}

void RenderTextAtToDc(Emulator& emu, const GdiDC& dc, int32_t x, int32_t y,
                      std::u16string_view text, uint32_t eto_options,
                      bool has_clip_rect, int32_t clip_l, int32_t clip_t, int32_t clip_r, int32_t clip_b,
                      const std::vector<int32_t>* dx_array, const char* api_name,
                      int32_t* out_width = nullptr, int32_t* out_height = nullptr) {
    if (dc.selected_bitmap == 0) return;
    auto bmp = emu.Handles().Get<GdiBitmap>(dc.selected_bitmap, HandleKind::Bitmap);
    if (!bmp || bmp->width == 0 || bmp->height == 0) return;

    DibBufferAccess buf;
    if (!MapDibBuffer(emu, *bmp, buf, true)) return;

    FontDesc font = GetDcFontDesc(emu, dc);
    ITextRasterizer& rast = GetActiveTextRasterizer(emu);

    int32_t bounds_l = 0;
    int32_t bounds_t = 0;
    int32_t bounds_r = static_cast<int32_t>(bmp->width);
    int32_t bounds_b = static_cast<int32_t>(buf.abs_height);

    if (has_clip_rect && (eto_options & kEtoOpaque) != 0) {
        FillRectOnMappedDib(*bmp, buf, clip_l, clip_t, clip_r, clip_b, dc.bk_color, 0);
    }
    if (has_clip_rect && (eto_options & kEtoClipped) != 0) {
        bounds_l = std::max(bounds_l, clip_l);
        bounds_t = std::max(bounds_t, clip_t);
        bounds_r = std::min(bounds_r, clip_r);
        bounds_b = std::min(bounds_b, clip_b);
    }

    if (text.empty()) {
        FlushDibBuffer(emu, buf);
        return;
    }

    LogFirstTextDraw(emu, rast, font, *bmp, text);

    uint8_t fg_r = ColorRefR(dc.text_color);
    uint8_t fg_g = ColorRefG(dc.text_color);
    uint8_t fg_b = ColorRefB(dc.text_color);
    uint32_t non_zero_px = 0;

    if (dx_array && dx_array->size() >= text.size()) {
        FontMetricsInfo fm = rast.GetFontMetrics(font);
        int32_t total_adv = 0;
        for (size_t i = 0; i < text.size(); ++i) total_adv += (*dx_array)[i];
        if (out_width) *out_width = total_adv;
        if (out_height) *out_height = fm.height;
        int32_t origin_x = x;
        int32_t origin_y = y;
        uint32_t halign = dc.text_align & 0x06U;
        uint32_t valign = dc.text_align & 0x18U;
        if (halign == kTaCenter) origin_x -= total_adv / 2;
        else if (halign == kTaRight) origin_x -= total_adv;
        if (valign == kTaBaseline) origin_y -= fm.ascent;
        else if (valign == kTaBottom) origin_y -= fm.height;

        if (dc.bk_mode == kOpaque) {
            FillRectOnMappedDib(*bmp, buf,
                                std::max(bounds_l, origin_x), std::max(bounds_t, origin_y),
                                std::min(bounds_r, origin_x + total_adv), std::min(bounds_b, origin_y + fm.height),
                                dc.bk_color, 0);
        }

        int32_t pen_x = origin_x;
        for (size_t i = 0; i < text.size(); ++i) {
            RasterizedText rt = rast.RasterizeText(font, text.substr(i, 1));
            for (uint32_t ry = 0; ry < rt.height; ++ry) {
                int32_t dy = origin_y + static_cast<int32_t>(ry);
                if (dy < bounds_t || dy >= bounds_b) continue;
                uint8_t* row = buf.RowPtr(static_cast<uint32_t>(dy), bmp->pitch);
                for (uint32_t rx = 0; rx < rt.width; ++rx) {
                    int32_t dx = pen_x + static_cast<int32_t>(rx);
                    if (dx < bounds_l || dx >= bounds_r) continue;
                    uint8_t cov = rt.alpha[static_cast<size_t>(ry) * rt.width + rx];
                    if (cov > 0) ++non_zero_px;
                    BlendTextCoverage(*bmp, row, static_cast<uint32_t>(dx), fg_r, fg_g, fg_b, cov);
                }
            }
            pen_x += (*dx_array)[i];
        }
        FlushDibBuffer(emu, buf);
        LogNonWhitespaceTextDraw(emu, api_name, x, y, dc, rast, font, *bmp, non_zero_px, text);
        return;
    }

    RasterizedText rt = rast.RasterizeText(font, text);
    if (out_width) *out_width = rt.advance_x;
    if (out_height) *out_height = static_cast<int32_t>(rt.height);
    int32_t origin_x = x;
    int32_t origin_y = y;
    uint32_t halign = dc.text_align & 0x06U;
    uint32_t valign = dc.text_align & 0x18U;
    if (halign == kTaCenter) origin_x -= rt.advance_x / 2;
    else if (halign == kTaRight) origin_x -= rt.advance_x;
    if (valign == kTaBaseline) origin_y -= rt.ascent;
    else if (valign == kTaBottom) origin_y -= static_cast<int32_t>(rt.height);

    if (dc.bk_mode == kOpaque) {
        int32_t box_w = std::max<int32_t>(rt.advance_x, static_cast<int32_t>(rt.width));
        int32_t box_h = std::max<int32_t>(static_cast<int32_t>(rt.height), rt.ascent + rt.descent);
        FillRectOnMappedDib(*bmp, buf,
                            std::max(bounds_l, origin_x), std::max(bounds_t, origin_y),
                            std::min(bounds_r, origin_x + box_w), std::min(bounds_b, origin_y + box_h),
                            dc.bk_color, 0);
    }

    for (uint32_t ry = 0; ry < rt.height; ++ry) {
        int32_t dy = origin_y + static_cast<int32_t>(ry);
        if (dy < bounds_t || dy >= bounds_b) continue;
        uint8_t* row = buf.RowPtr(static_cast<uint32_t>(dy), bmp->pitch);
        for (uint32_t rx = 0; rx < rt.width; ++rx) {
            int32_t dx = origin_x + static_cast<int32_t>(rx);
            if (dx < bounds_l || dx >= bounds_r) continue;
            uint8_t cov = rt.alpha[static_cast<size_t>(ry) * rt.width + rx];
            if (cov > 0) ++non_zero_px;
            BlendTextCoverage(*bmp, row, static_cast<uint32_t>(dx), fg_r, fg_g, fg_b, cov);
        }
    }

    FlushDibBuffer(emu, buf);
    LogNonWhitespaceTextDraw(emu, api_name, x, y, dc, rast, font, *bmp, non_zero_px, text);
}

std::u16string ReadGuestText(HleContext& ctx, uint64_t ptr, int32_t count, bool wide) {
    if (!ptr) return {};
    if (count == 0) return {};
    if (wide) {
        if (count < 0) return ctx.Memory().ReadWString(ptr, 4096);
        size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
        std::vector<uint8_t> raw(n * 2);
        ctx.Memory().ReadBytes(ptr, raw.data(), raw.size());
        std::u16string out;
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            uint16_t ch = static_cast<uint16_t>(raw[i * 2]) |
                          (static_cast<uint16_t>(raw[i * 2 + 1]) << 8);
            if (ch == 0) break;
            out.push_back(static_cast<char16_t>(ch));
        }
        return out;
    }
    std::string bytes;
    if (count < 0) {
        bytes = ctx.Memory().ReadCString(ptr, 4096);
    } else {
        size_t n = std::min<size_t>(static_cast<size_t>(count), 4096);
        bytes.resize(n);
        ctx.Memory().ReadBytes(ptr, bytes.data(), n);
        size_t nul = bytes.find('\0');
        if (nul != std::string::npos) {
            bytes.resize(nul);
        }
    }
    return Cp932ToUtf16(bytes);
}

std::vector<std::u16string> SplitLines(std::u16string_view text) {
    std::vector<std::u16string> lines;
    std::u16string cur;
    for (size_t i = 0; i < text.size(); ++i) {
        char16_t ch = text[i];
        if (ch == u'\r') {
            lines.push_back(std::move(cur));
            cur.clear();
            if (i + 1 < text.size() && text[i + 1] == u'\n') ++i;
        } else if (ch == u'\n') {
            lines.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    lines.push_back(std::move(cur));
    return lines;
}

void ReadDibHeaderExtras(MemoryManager& mem, uint64_t pbmi, uint32_t bi_size, GdiBitmap& bmp) {
    bmp.compression = mem.ReadU32(pbmi + 16);
    uint32_t clr_used = mem.ReadU32(pbmi + 32);
    uint64_t extra_addr = pbmi + (bi_size >= 40 ? bi_size : 40);

    if (bmp.compression == kBiBitfields && (bmp.bpp == 16 || bmp.bpp == 32)) {
        // Channel masks sit at offset +40 in BITMAPINFOHEADER, V4, and V5 headers.
        const uint64_t mask_addr = pbmi + 40;
        bmp.r_mask = mem.ReadU32(mask_addr + 0);
        bmp.g_mask = mem.ReadU32(mask_addr + 4);
        bmp.b_mask = mem.ReadU32(mask_addr + 8);
        if (bi_size >= 56) {
            bmp.a_mask = mem.ReadU32(mask_addr + 12);
        }
        if (bmp.bpp == 16 && bmp.r_mask == 0 && bmp.g_mask == 0 && bmp.b_mask == 0) {
            bmp.r_mask = 0x7C00U;
            bmp.g_mask = 0x03E0U;
            bmp.b_mask = 0x001FU;
        }
    } else if (bmp.bpp <= 8) {
        uint32_t count = clr_used ? std::min<uint32_t>(clr_used, 256) : (1U << bmp.bpp);
        bmp.palette_bgr.resize(count);
        bool all_zero = true;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t quad = mem.ReadU32(extra_addr + static_cast<uint64_t>(i) * 4);
            uint8_t b = static_cast<uint8_t>(quad & 0xFFU);
            uint8_t g = static_cast<uint8_t>((quad >> 8) & 0xFFU);
            uint8_t r = static_cast<uint8_t>((quad >> 16) & 0xFFU);
            uint32_t colorref = MakeColorRef(r, g, b);
            bmp.palette_bgr[i] = colorref;
            if (colorref != 0) all_zero = false;
        }
        if (all_zero) {
            if (bmp.bpp == 1 && count >= 2) {
                bmp.palette_bgr[0] = 0x00000000U;
                bmp.palette_bgr[1] = 0x00FFFFFFU;
            } else if (bmp.bpp == 8) {
                for (uint32_t i = 0; i < count; ++i) {
                    uint8_t v = static_cast<uint8_t>(i);
                    bmp.palette_bgr[i] = MakeColorRef(v, v, v);
                }
            }
        }
    }
}

uint64_t CreateFontImpl(HleContext& ctx, bool wide) {
    auto font = std::make_shared<GdiFont>();
    font->desc.height = ctx.ArgI32(0);
    font->desc.width = ctx.ArgI32(1);
    font->desc.weight = ctx.ArgI32(4);
    font->desc.italic = ctx.Arg(5) != 0;
    font->desc.underline = ctx.Arg(6) != 0;
    font->desc.strikeout = ctx.Arg(7) != 0;
    font->desc.charset = static_cast<uint8_t>(ctx.Arg(8) & 0xFFU);
    uint64_t face_ptr = ctx.Arg(13);
    if (face_ptr) {
        if (wide) {
            font->desc.face_name_utf8 = Utf16ToUtf8(ctx.Memory().ReadWString(face_ptr, 64));
        } else {
            font->desc.face_name_utf8 = Cp932ToUtf8(ctx.Memory().ReadCString(face_ptr, 64));
        }
    }
    return ctx.GetEmulator().Handles().Allocate(HandleKind::Font, font);
}

uint64_t CreateFontIndirectImpl(HleContext& ctx, bool wide) {
    uint64_t plf = ctx.Arg(0);
    if (!plf) return 0;
    auto font = std::make_shared<GdiFont>();
    font->desc.height = static_cast<int32_t>(ctx.Memory().ReadU32(plf + 0));
    font->desc.width = static_cast<int32_t>(ctx.Memory().ReadU32(plf + 4));
    font->desc.weight = static_cast<int32_t>(ctx.Memory().ReadU32(plf + 16));
    font->desc.italic = ctx.Memory().ReadU8(plf + 20) != 0;
    font->desc.underline = ctx.Memory().ReadU8(plf + 21) != 0;
    font->desc.strikeout = ctx.Memory().ReadU8(plf + 22) != 0;
    font->desc.charset = ctx.Memory().ReadU8(plf + 23);
    if (wide) {
        font->desc.face_name_utf8 = Utf16ToUtf8(ctx.Memory().ReadWString(plf + 28, 32));
    } else {
        font->desc.face_name_utf8 = Cp932ToUtf8(ctx.Memory().ReadCString(plf + 28, 32));
    }
    return ctx.GetEmulator().Handles().Allocate(HandleKind::Font, font);
}

uint64_t TextOutImpl(HleContext& ctx, bool wide) {
    auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
    if (!dc) return 0;
    int32_t x = ctx.ArgI32(1);
    int32_t y = ctx.ArgI32(2);
    uint64_t str_ptr = ctx.Arg(3);
    int32_t count = ctx.ArgI32(4);
    if (count < 0) count = 0;
    std::u16string text = ReadGuestText(ctx, str_ptr, count, wide);
    RenderTextAtToDc(ctx.GetEmulator(), *dc, x, y, text, 0, false, 0, 0, 0, 0, nullptr,
                     wide ? "TextOutW" : "TextOutA");
    return 1;
}

uint64_t ExtTextOutImpl(HleContext& ctx, bool wide) {
    auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
    if (!dc) return 0;
    int32_t x = ctx.ArgI32(1);
    int32_t y = ctx.ArgI32(2);
    uint32_t options = static_cast<uint32_t>(ctx.Arg(3));
    uint64_t rect_ptr = ctx.Arg(4);
    uint64_t str_ptr = ctx.Arg(5);
    uint32_t count = static_cast<uint32_t>(ctx.Arg(6));
    uint64_t dx_ptr = ctx.Arg(7);

    bool has_rect = false;
    int32_t cl = 0, ct = 0, cr = 0, cb = 0;
    if (rect_ptr) {
        has_rect = true;
        cl = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 0));
        ct = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 4));
        cr = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 8));
        cb = static_cast<int32_t>(ctx.Memory().ReadU32(rect_ptr + 12));
    }

    std::u16string text = ReadGuestText(ctx, str_ptr, static_cast<int32_t>(std::min<uint32_t>(count, 4096)), wide);
    std::vector<int32_t> dx_arr;
    if (dx_ptr && !text.empty()) {
        dx_arr.resize(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            dx_arr[i] = static_cast<int32_t>(ctx.Memory().ReadU32(dx_ptr + i * 4));
        }
    }

    RenderTextAtToDc(ctx.GetEmulator(), *dc, x, y, text, options, has_rect, cl, ct, cr, cb,
                     dx_arr.empty() ? nullptr : &dx_arr,
                     wide ? "ExtTextOutW" : "ExtTextOutA");
    return 1;
}

uint64_t GetTextExtentPointImpl(HleContext& ctx, bool wide) {
    auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
    uint64_t str_ptr = ctx.Arg(1);
    int32_t count = ctx.ArgI32(2);
    uint64_t size_ptr = ctx.Arg(3);
    if (!size_ptr) return 0;
    FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
    std::u16string text = ReadGuestText(ctx, str_ptr, std::max<int32_t>(0, count), wide);
    int32_t w = 0, h = 0;
    GetActiveTextRasterizer(ctx.GetEmulator()).MeasureText(font, text, w, h);
    ctx.Memory().WriteU32(size_ptr + 0, static_cast<uint32_t>(w));
    ctx.Memory().WriteU32(size_ptr + 4, static_cast<uint32_t>(h));
    return 1;
}

uint64_t GetTextMetricsImpl(HleContext& ctx, bool wide) {
    auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
    uint64_t ptm = ctx.Arg(1);
    if (!ptm) return 0;
    FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
    FontMetricsInfo m = GetActiveTextRasterizer(ctx.GetEmulator()).GetFontMetrics(font);
    const size_t sz = wide ? 60 : 56;
    ctx.Memory().ZeroFill(ptm, sz);
    ctx.Memory().WriteU32(ptm + 0, static_cast<uint32_t>(m.height));
    ctx.Memory().WriteU32(ptm + 4, static_cast<uint32_t>(m.ascent));
    ctx.Memory().WriteU32(ptm + 8, static_cast<uint32_t>(m.descent));
    ctx.Memory().WriteU32(ptm + 12, static_cast<uint32_t>(m.internal_leading));
    ctx.Memory().WriteU32(ptm + 16, static_cast<uint32_t>(m.external_leading));
    ctx.Memory().WriteU32(ptm + 20, static_cast<uint32_t>(m.ave_char_width));
    ctx.Memory().WriteU32(ptm + 24, static_cast<uint32_t>(m.max_char_width));
    ctx.Memory().WriteU32(ptm + 28, static_cast<uint32_t>(font.weight > 0 ? font.weight : 400));
    ctx.Memory().WriteU32(ptm + 32, 0);
    ctx.Memory().WriteU32(ptm + 36, 96);
    ctx.Memory().WriteU32(ptm + 40, 96);
    if (wide) {
        ctx.Memory().WriteU16(ptm + 44, 0x0020);
        ctx.Memory().WriteU16(ptm + 46, 0xFFFF);
        ctx.Memory().WriteU16(ptm + 48, 0x003F);
        ctx.Memory().WriteU16(ptm + 50, 0x0020);
        ctx.Memory().WriteU8(ptm + 52, font.italic ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 53, font.underline ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 54, font.strikeout ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 55, 0x07);
        ctx.Memory().WriteU8(ptm + 56, font.charset);
    } else {
        ctx.Memory().WriteU8(ptm + 44, 0x20);
        ctx.Memory().WriteU8(ptm + 45, 0xFF);
        ctx.Memory().WriteU8(ptm + 46, 0x3F);
        ctx.Memory().WriteU8(ptm + 47, 0x20);
        ctx.Memory().WriteU8(ptm + 48, font.italic ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 49, font.underline ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 50, font.strikeout ? 1 : 0);
        ctx.Memory().WriteU8(ptm + 51, 0x07);
        ctx.Memory().WriteU8(ptm + 52, font.charset);
    }
    return 1;
}

uint64_t GetGlyphOutlineImpl(HleContext& ctx, bool wide) {
    auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
    uint32_t uChar = static_cast<uint32_t>(ctx.Arg(1));
    uint32_t uFormat = static_cast<uint32_t>(ctx.Arg(2));
    uint64_t lpgm = ctx.Arg(3);
    uint32_t cjBuffer = static_cast<uint32_t>(ctx.Arg(4));
    uint64_t pvBuffer = ctx.Arg(5);

    char16_t ch = u'?';
    if (wide) {
        ch = static_cast<char16_t>(uChar & 0xFFFFU);
    } else {
        char mb[2];
        std::string_view sv;
        if (uChar > 0xFFU) {
            mb[0] = static_cast<char>((uChar >> 8) & 0xFFU);
            mb[1] = static_cast<char>(uChar & 0xFFU);
            sv = std::string_view(mb, 2);
        } else {
            mb[0] = static_cast<char>(uChar & 0xFFU);
            sv = std::string_view(mb, 1);
        }
        std::u16string u16 = Cp932ToUtf16(sv);
        if (!u16.empty()) ch = u16[0];
    }

    FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
    RasterizedGlyph g = GetActiveTextRasterizer(ctx.GetEmulator()).RasterizeGlyph(font, ch);
    if (g.blackbox_x == 0) g.blackbox_x = 1;
    if (g.blackbox_y == 0) g.blackbox_y = 1;

    if (lpgm) {
        ctx.Memory().WriteU32(lpgm + 0, g.blackbox_x);
        ctx.Memory().WriteU32(lpgm + 4, g.blackbox_y);
        ctx.Memory().WriteU32(lpgm + 8, static_cast<uint32_t>(g.origin_x));
        ctx.Memory().WriteU32(lpgm + 12, static_cast<uint32_t>(g.origin_y));
        ctx.Memory().WriteU16(lpgm + 16, static_cast<uint16_t>(g.cell_inc_x));
        ctx.Memory().WriteU16(lpgm + 18, static_cast<uint16_t>(g.cell_inc_y));
    }

    uint32_t base_fmt = uFormat & 0x0FU;
    if (base_fmt == kGgoMetrics) {
        return 0;
    }

    uint32_t pitch = 0;
    if (base_fmt == kGgoBitmap) {
        pitch = ((g.blackbox_x + 31U) / 32U) * 4U;
    } else if (base_fmt == kGgoGray2Bitmap || base_fmt == kGgoGray4Bitmap || base_fmt == kGgoGray8Bitmap) {
        pitch = (g.blackbox_x + 3U) & ~3U;
    } else {
        return 0xFFFFFFFFULL;  // GDI_ERROR
    }

    uint32_t needed = pitch * g.blackbox_y;
    if (!pvBuffer || cjBuffer == 0) {
        return needed;
    }
    if (cjBuffer < needed) {
        return 0xFFFFFFFFULL;  // GDI_ERROR
    }

    std::vector<uint8_t> out(needed, 0);
    for (uint32_t y = 0; y < g.blackbox_y; ++y) {
        uint8_t* dst = out.data() + static_cast<size_t>(y) * pitch;
        for (uint32_t x = 0; x < g.blackbox_x; ++x) {
            uint8_t a = (static_cast<size_t>(y) * g.blackbox_x + x < g.alpha.size())
                            ? g.alpha[static_cast<size_t>(y) * g.blackbox_x + x]
                            : 0;
            if (base_fmt == kGgoBitmap) {
                if (a >= 128) {
                    dst[x >> 3] |= static_cast<uint8_t>(1U << (7 - (x & 7)));
                }
            } else if (base_fmt == kGgoGray2Bitmap) {
                dst[x] = static_cast<uint8_t>((static_cast<uint32_t>(a) * 4U + 127U) / 255U);
            } else if (base_fmt == kGgoGray4Bitmap) {
                dst[x] = static_cast<uint8_t>((static_cast<uint32_t>(a) * 16U + 127U) / 255U);
            } else if (base_fmt == kGgoGray8Bitmap) {
                dst[x] = static_cast<uint8_t>((static_cast<uint32_t>(a) * 64U + 127U) / 255U);
            }
        }
    }
    ctx.Memory().WriteBytes(pvBuffer, out.data(), out.size());
    return needed;
}

uint64_t GetObjectImpl(HleContext& ctx, bool wide) {
    uint64_t hobj = ctx.Arg(0);
    int32_t cb = ctx.ArgI32(1);
    uint64_t lpv = ctx.Arg(2);
    auto& emu = ctx.GetEmulator();

    if (auto bmp = emu.Handles().Get<GdiBitmap>(hobj, HandleKind::Bitmap)) {
        const size_t ptr_sz = ctx.Memory().PointerSize();
        const int32_t struct_sz = ctx.Is64Bit() ? 32 : 24;
        if (!lpv) return static_cast<uint64_t>(struct_sz);
        if (cb < struct_sz) return 0;
        ctx.Memory().ZeroFill(lpv, static_cast<size_t>(struct_sz));
        ctx.Memory().WriteU32(lpv + 0, 0);
        ctx.Memory().WriteU32(lpv + 4, bmp->width);
        ctx.Memory().WriteU32(lpv + 8, static_cast<uint32_t>(std::abs(bmp->height)));
        ctx.Memory().WriteU32(lpv + 12, bmp->pitch);
        ctx.Memory().WriteU16(lpv + 16, 1);
        ctx.Memory().WriteU16(lpv + 18, bmp->bpp);
        ctx.Memory().WritePointer(lpv + (ptr_sz == 8 ? 24 : 20), bmp->guest_bits_addr);
        return static_cast<uint64_t>(struct_sz);
    }

    if (auto font = emu.Handles().Get<GdiFont>(hobj, HandleKind::Font)) {
        const int32_t struct_sz = wide ? 92 : 60;
        if (!lpv) return static_cast<uint64_t>(struct_sz);
        if (cb < struct_sz) return 0;
        ctx.Memory().ZeroFill(lpv, static_cast<size_t>(struct_sz));
        ctx.Memory().WriteU32(lpv + 0, static_cast<uint32_t>(font->desc.height));
        ctx.Memory().WriteU32(lpv + 4, static_cast<uint32_t>(font->desc.width));
        ctx.Memory().WriteU32(lpv + 16, static_cast<uint32_t>(font->desc.weight));
        ctx.Memory().WriteU8(lpv + 20, font->desc.italic ? 1 : 0);
        ctx.Memory().WriteU8(lpv + 21, font->desc.underline ? 1 : 0);
        ctx.Memory().WriteU8(lpv + 22, font->desc.strikeout ? 1 : 0);
        ctx.Memory().WriteU8(lpv + 23, font->desc.charset);
        if (wide) {
            std::u16string u16 = Utf8ToUtf16(font->desc.face_name_utf8);
            size_t n = std::min<size_t>(u16.size(), 31);
            for (size_t i = 0; i < n; ++i) {
                ctx.Memory().WriteU16(lpv + 28 + i * 2, static_cast<uint16_t>(u16[i]));
            }
        } else {
            std::string sj = Utf8ToCp932(font->desc.face_name_utf8);
            size_t n = std::min<size_t>(sj.size(), 31);
            if (n > 0) ctx.Memory().WriteBytes(lpv + 28, sj.data(), n);
        }
        return static_cast<uint64_t>(struct_sz);
    }

    return 0;
}

}  // namespace

GdiBitmap::~GdiBitmap() {
    if (owner_emu && guest_bits_addr != 0) {
        if (auto tok = lifetime_token.lock(); tok && *tok) {
            owner_emu->Memory().FreeHeap(guest_bits_addr);
        }
    }
    guest_bits_addr = 0;
    owner_emu = nullptr;
}

GdiBitmap::GdiBitmap(GdiBitmap&& other) noexcept
    : width(other.width),
      height(other.height),
      bpp(other.bpp),
      pitch(other.pitch),
      compression(other.compression),
      r_mask(other.r_mask),
      g_mask(other.g_mask),
      b_mask(other.b_mask),
      a_mask(other.a_mask),
      palette_bgr(std::move(other.palette_bgr)),
      guest_bits_addr(other.guest_bits_addr),
      fallback_pixels(std::move(other.fallback_pixels)),
      owner_emu(other.owner_emu),
      lifetime_token(std::move(other.lifetime_token)) {
    other.guest_bits_addr = 0;
    other.owner_emu = nullptr;
}

GdiBitmap& GdiBitmap::operator=(GdiBitmap&& other) noexcept {
    if (this != &other) {
        if (owner_emu && guest_bits_addr != 0) {
            if (auto tok = lifetime_token.lock(); tok && *tok) {
                owner_emu->Memory().FreeHeap(guest_bits_addr);
            }
        }
        width = other.width;
        height = other.height;
        bpp = other.bpp;
        pitch = other.pitch;
        compression = other.compression;
        r_mask = other.r_mask;
        g_mask = other.g_mask;
        b_mask = other.b_mask;
        a_mask = other.a_mask;
        palette_bgr = std::move(other.palette_bgr);
        guest_bits_addr = other.guest_bits_addr;
        fallback_pixels = std::move(other.fallback_pixels);
        owner_emu = other.owner_emu;
        lifetime_token = std::move(other.lifetime_token);
        other.guest_bits_addr = 0;
        other.owner_emu = nullptr;
    }
    return *this;
}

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
        auto def_font = std::make_shared<GdiFont>();
        def_font->desc.height = 16;
        def_font->desc.weight = 400;
        def_font->desc.charset = 128;
        auto def_bmp = std::make_shared<GdiBitmap>();
        def_bmp->width = 1;
        def_bmp->height = -1;
        def_bmp->bpp = 1;
        def_bmp->pitch = 4;
        def_bmp->fallback_pixels.assign(4, 0);
        st->stock_white_brush = emu.Handles().Allocate(HandleKind::Brush, white);
        st->stock_black_brush = emu.Handles().Allocate(HandleKind::Brush, black);
        st->stock_null_brush = emu.Handles().Allocate(HandleKind::Brush, null_b);
        st->stock_default_font = emu.Handles().Allocate(HandleKind::Font, def_font);
        st->stock_default_bitmap = emu.Handles().Allocate(HandleKind::Bitmap, def_bmp);
        st->fallback_rasterizer = std::make_unique<SoftwareTextRasterizer>();
        emu.SetStateObject("gdi32", st);
    }
    return st;
}

ITextRasterizer& GetActiveTextRasterizer(Emulator& emu) {
    if (auto* custom = emu.TextRasterizer()) {
        return *custom;
    }
    auto st = GetOrCreateGdiState(emu);
    return *st->fallback_rasterizer;
}

void GdiFillRectOnBitmap(Emulator& emu, const GdiBitmap& bmp,
                         int32_t left, int32_t top, int32_t right, int32_t bottom,
                         uint32_t color_bgr) {
    DibBufferAccess buf;
    if (!MapDibBuffer(emu, bmp, buf, true)) return;
    FillRectOnMappedDib(bmp, buf, left, top, right, bottom, color_bgr, 0);
    FlushDibBuffer(emu, buf);
}

int32_t GdiDrawTextUtf16(Emulator& emu, uint64_t hdc_handle,
                         std::u16string_view text, uint64_t rect_ptr, uint32_t format) {
    auto dc = emu.Handles().Get<GdiDC>(hdc_handle, HandleKind::DC);
    FontDesc font = dc ? GetDcFontDesc(emu, *dc) : FontDesc{};
    ITextRasterizer& rast = GetActiveTextRasterizer(emu);
    FontMetricsInfo fm = rast.GetFontMetrics(font);

    std::vector<std::u16string> lines;
    if ((format & kDtSingleline) != 0) {
        lines.emplace_back(text);
    } else {
        lines = SplitLines(text);
    }
    if (lines.empty()) lines.emplace_back();

    int32_t max_w = 0;
    std::vector<int32_t> line_widths(lines.size(), 0);
    for (size_t i = 0; i < lines.size(); ++i) {
        int32_t lw = 0, lh = 0;
        rast.MeasureText(font, lines[i], lw, lh);
        line_widths[i] = lw;
        max_w = std::max(max_w, lw);
    }
    int32_t line_h = std::max<int32_t>(1, fm.height);
    int32_t total_h = static_cast<int32_t>(lines.size()) * line_h;

    int32_t rl = 0, rt = 0, rr = max_w, rb = total_h;
    if (rect_ptr) {
        rl = static_cast<int32_t>(emu.Memory().ReadU32(rect_ptr + 0));
        rt = static_cast<int32_t>(emu.Memory().ReadU32(rect_ptr + 4));
        rr = static_cast<int32_t>(emu.Memory().ReadU32(rect_ptr + 8));
        rb = static_cast<int32_t>(emu.Memory().ReadU32(rect_ptr + 12));
    }

    if ((format & kDtCalcrect) != 0) {
        if (rect_ptr) {
            emu.Memory().WriteU32(rect_ptr + 8, static_cast<uint32_t>(rl + max_w));
            emu.Memory().WriteU32(rect_ptr + 12, static_cast<uint32_t>(rt + total_h));
        }
        return total_h;
    }

    if (!dc || dc->selected_bitmap == 0) {
        return total_h;
    }

    int32_t start_y = rt;
    if ((format & kDtSingleline) != 0) {
        if ((format & kDtVcenter) != 0) {
            start_y = rt + ((rb - rt) - line_h) / 2;
        } else if ((format & kDtBottom) != 0) {
            start_y = rb - line_h;
        }
    }

    const bool noclip = (format & kDtNoclip) != 0 || !rect_ptr;
    GdiDC draw_dc = *dc;
    draw_dc.text_align = 0;  // DrawText computes its own box alignment
    uint32_t eto = noclip ? 0 : kEtoClipped;
    for (size_t i = 0; i < lines.size(); ++i) {
        int32_t lx = rl;
        if ((format & kDtCenter) != 0) {
            lx = rl + ((rr - rl) - line_widths[i]) / 2;
        } else if ((format & kDtRight) != 0) {
            lx = rr - line_widths[i];
        }
        int32_t ly = start_y + static_cast<int32_t>(i) * line_h;
        RenderTextAtToDc(emu, draw_dc, lx, ly, lines[i], eto, !noclip, rl, rt, rr, rb, nullptr, "DrawText");
    }
    return total_h;
}

int32_t GdiTextOutUtf16(Emulator& emu, uint64_t hdc_handle, int32_t x, int32_t y,
                        std::u16string_view text, const char* api_name,
                        int32_t* out_width, int32_t* out_height) {
    auto dc = emu.Handles().Get<GdiDC>(hdc_handle, HandleKind::DC);
    if (!dc) return 0;
    RenderTextAtToDc(emu, *dc, x, y, text, 0, false, 0, 0, 0, 0, nullptr, api_name, out_width, out_height);
    return 1;
}

void PresentBitmapToRenderBackend(Emulator& emu, const GdiBitmap& bmp, uint32_t dst_w, uint32_t dst_h) {
    auto* rb = emu.RenderBackend();
    if (!rb || bmp.width == 0 || bmp.height == 0) {
        return;
    }
    DibBufferAccess buf;
    if (!MapDibBuffer(emu, bmp, buf, false)) return;

    uint32_t w = (dst_w > 0) ? std::min(dst_w, bmp.width) : bmp.width;
    uint32_t h = (dst_h > 0) ? std::min(dst_h, buf.abs_height) : buf.abs_height;

    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 255);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* src_row = buf.RowPtr(y, bmp.pitch);
        uint8_t* dst_row = rgba.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            ReadDibPixelRgba(bmp, src_row, x, r, g, b, a);
            dst_row[x * 4 + 0] = r;
            dst_row[x * 4 + 1] = g;
            dst_row[x * 4 + 2] = b;
            dst_row[x * 4 + 3] = 255;
        }
    }
    rb->PresentFramebuffer(rgba.data(), w, h);
}

void RegisterGdi32(Emulator& emu) {
    auto& d = emu.Dispatcher();

    d.Register("gdi32.dll", "CreateCompatibleDC", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto st = GetOrCreateGdiState(ctx.GetEmulator());
        auto dc = std::make_shared<GdiDC>();
        dc->is_memory_dc = true;
        dc->selected_bitmap = st->stock_default_bitmap;
        dc->selected_brush = st->stock_white_brush;
        dc->selected_font = st->stock_default_font;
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
        auto st = GetOrCreateGdiState(ctx.GetEmulator());
        if (ctx.GetEmulator().Handles().Get<GdiBitmap>(obj, HandleKind::Bitmap)) {
            uint64_t prev = dc->selected_bitmap ? dc->selected_bitmap : st->stock_default_bitmap;
            dc->selected_bitmap = obj;
            return prev;
        }
        if (ctx.GetEmulator().Handles().Get<GdiBrush>(obj, HandleKind::Brush)) {
            uint64_t prev = dc->selected_brush ? dc->selected_brush : st->stock_white_brush;
            dc->selected_brush = obj;
            return prev;
        }
        if (ctx.GetEmulator().Handles().Get<GdiFont>(obj, HandleKind::Font)) {
            uint64_t prev = dc->selected_font ? dc->selected_font : st->stock_default_font;
            dc->selected_font = obj;
            return prev;
        }
        return 0;
    });

    d.Register("gdi32.dll", "DeleteObject", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t hobj = ctx.Arg(0);
        auto st = GetOrCreateGdiState(ctx.GetEmulator());
        if (hobj == st->stock_white_brush || hobj == st->stock_black_brush ||
            hobj == st->stock_null_brush || hobj == st->stock_default_font ||
            hobj == st->stock_default_bitmap) {
            return 1;
        }
        return ctx.GetEmulator().Handles().Close(hobj) ? 1 : 0;
    });

    d.Register("gdi32.dll", "GetStockObject", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        int id = ctx.ArgI32(0);
        auto st = GetOrCreateGdiState(ctx.GetEmulator());
        if (id == 4) return st->stock_black_brush;   // BLACK_BRUSH
        if (id == 5) return st->stock_null_brush;    // NULL_BRUSH
        if (id == 10 || id == 11 || id == 12 || id == 13 || id == 14 || id == 16 || id == 17) {
            return st->stock_default_font;
        }
        return st->stock_white_brush;
    });

    d.Register("gdi32.dll", "GetObjectA", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        return GetObjectImpl(ctx, false);
    });
    d.Register("gdi32.dll", "GetObjectW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        return GetObjectImpl(ctx, true);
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
        if (bmp->guest_bits_addr) {
            bmp->owner_emu = &ctx.GetEmulator();
            bmp->lifetime_token = ctx.GetEmulator().LifetimeToken();
        }
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Bitmap, bmp);
    });

    d.Register("gdi32.dll", "CreateDIBSection", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t pbmi = ctx.Arg(1);
        uint64_t ppvBits = ctx.Arg(3);
        if (!pbmi) return 0;
        uint32_t bi_size = ctx.Memory().ReadU32(pbmi + 0);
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
        bmp->owner_emu = &ctx.GetEmulator();
        bmp->lifetime_token = ctx.GetEmulator().LifetimeToken();
        ReadDibHeaderExtras(ctx.Memory(), pbmi, bi_size, *bmp);
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Bitmap, bmp);
    });

    d.Register("gdi32.dll", "BitBlt", CallingConv::Stdcall, 9, [](HleContext& ctx) -> uint64_t {
        uint64_t hdc_dst = ctx.Arg(0);
        int32_t x_dst = ctx.ArgI32(1);
        int32_t y_dst = ctx.ArgI32(2);
        int32_t cx = ctx.ArgI32(3);
        int32_t cy = ctx.ArgI32(4);
        uint64_t hdc_src = ctx.Arg(5);
        int32_t x_src = ctx.ArgI32(6);
        int32_t y_src = ctx.ArgI32(7);
        uint32_t rop = static_cast<uint32_t>(ctx.Arg(8));

        auto dst_dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc_dst, HandleKind::DC);
        if (!dst_dc) return 0;

        if (rop == kRopBlackness || rop == kRopWhiteness || rop == kRopPatCopy) {
            if (dst_dc->selected_bitmap != 0) {
                auto dst_bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dst_dc->selected_bitmap, HandleKind::Bitmap);
                if (dst_bmp) {
                    uint32_t color = (rop == kRopWhiteness) ? 0x00FFFFFFU : 0x00000000U;
                    if (rop == kRopPatCopy && dst_dc->selected_brush != 0) {
                        if (auto br = ctx.GetEmulator().Handles().Get<GdiBrush>(dst_dc->selected_brush, HandleKind::Brush)) {
                            color = br->color_bgr;
                        }
                    }
                    GdiFillRectOnBitmap(ctx.GetEmulator(), *dst_bmp, x_dst, y_dst, x_dst + cx, y_dst + cy, color);
                }
            }
            return 1;
        }

        auto src_dc = ctx.GetEmulator().Handles().Get<GdiDC>(hdc_src, HandleKind::DC);
        if (!src_dc || src_dc->selected_bitmap == 0) {
            return 0;
        }
        auto src_bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(src_dc->selected_bitmap, HandleKind::Bitmap);
        if (!src_bmp) return 0;

        if (!dst_dc->is_memory_dc) {
            PresentBitmapToRenderBackend(ctx.GetEmulator(), *src_bmp,
                                         cx > 0 ? static_cast<uint32_t>(cx) : dst_dc->width,
                                         cy > 0 ? static_cast<uint32_t>(cy) : dst_dc->height);
        } else if (dst_dc->selected_bitmap != 0) {
            auto dst_bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dst_dc->selected_bitmap, HandleKind::Bitmap);
            if (!dst_bmp) return 0;
            DibBufferAccess sbuf, dbuf;
            if (!MapDibBuffer(ctx.GetEmulator(), *src_bmp, sbuf, false) ||
                !MapDibBuffer(ctx.GetEmulator(), *dst_bmp, dbuf, true)) {
                return 0;
            }
            if (x_dst == 0 && y_dst == 0 && x_src == 0 && y_src == 0 &&
                dst_bmp->bpp == src_bmp->bpp && dst_bmp->height == src_bmp->height &&
                dst_bmp->width == src_bmp->width && dst_bmp->pitch == src_bmp->pitch &&
                dst_bmp->compression == src_bmp->compression &&
                dst_bmp->r_mask == src_bmp->r_mask && dst_bmp->g_mask == src_bmp->g_mask &&
                dst_bmp->b_mask == src_bmp->b_mask && dst_bmp->a_mask == src_bmp->a_mask &&
                cx == static_cast<int32_t>(src_bmp->width) && cy == static_cast<int32_t>(sbuf.abs_height) &&
                rop == kRopSrcCopy) {
                std::memcpy(dbuf.ptr, sbuf.ptr, std::min(dbuf.total_bytes, sbuf.total_bytes));
            } else {
                for (int32_t row = 0; row < cy; ++row) {
                    int32_t sy = y_src + row;
                    int32_t dy = y_dst + row;
                    if (sy < 0 || sy >= static_cast<int32_t>(sbuf.abs_height) ||
                        dy < 0 || dy >= static_cast<int32_t>(dbuf.abs_height)) {
                        continue;
                    }
                    const uint8_t* sp = sbuf.RowPtr(static_cast<uint32_t>(sy), src_bmp->pitch);
                    uint8_t* dp = dbuf.RowPtr(static_cast<uint32_t>(dy), dst_bmp->pitch);
                    for (int32_t col = 0; col < cx; ++col) {
                        int32_t sx = x_src + col;
                        int32_t dx = x_dst + col;
                        if (sx < 0 || sx >= static_cast<int32_t>(src_bmp->width) ||
                            dx < 0 || dx >= static_cast<int32_t>(dst_bmp->width)) {
                            continue;
                        }
                        uint8_t r = 0, g = 0, b = 0, a = 255;
                        ReadDibPixelRgba(*src_bmp, sp, static_cast<uint32_t>(sx), r, g, b, a);
                        WriteDibPixelRgba(*dst_bmp, dp, static_cast<uint32_t>(dx), r, g, b, a);
                    }
                }
            }
            FlushDibBuffer(ctx.GetEmulator(), dbuf);
        }
        return 1;
    });

    d.Register("gdi32.dll", "PatBlt", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        if (!dc || dc->selected_bitmap == 0) return 0;
        auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dc->selected_bitmap, HandleKind::Bitmap);
        if (!bmp) return 0;
        int32_t x = ctx.ArgI32(1);
        int32_t y = ctx.ArgI32(2);
        int32_t w = ctx.ArgI32(3);
        int32_t h = ctx.ArgI32(4);
        uint32_t rop = static_cast<uint32_t>(ctx.Arg(5));
        uint32_t color = 0x00000000U;
        if (rop == kRopWhiteness) {
            color = 0x00FFFFFFU;
        } else if (rop == kRopBlackness) {
            color = 0x00000000U;
        } else if (dc->selected_brush != 0) {
            if (auto br = ctx.GetEmulator().Handles().Get<GdiBrush>(dc->selected_brush, HandleKind::Brush)) {
                color = br->color_bgr;
            }
        }
        GdiFillRectOnBitmap(ctx.GetEmulator(), *bmp, x, y, x + w, y + h, color);
        return 1;
    });

    d.Register("gdi32.dll", "SetPixel", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        if (!dc || dc->selected_bitmap == 0) return 0xFFFFFFFFU;
        auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dc->selected_bitmap, HandleKind::Bitmap);
        if (!bmp) return 0xFFFFFFFFU;
        int32_t x = ctx.ArgI32(1);
        int32_t y = ctx.ArgI32(2);
        uint32_t color = static_cast<uint32_t>(ctx.Arg(3));
        DibBufferAccess buf;
        if (!MapDibBuffer(ctx.GetEmulator(), *bmp, buf, true)) return 0xFFFFFFFFU;
        if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= bmp->width || static_cast<uint32_t>(y) >= buf.abs_height) {
            return 0xFFFFFFFFU;
        }
        uint8_t* row = buf.RowPtr(static_cast<uint32_t>(y), bmp->pitch);
        WriteDibPixelRgba(*bmp, row, static_cast<uint32_t>(x), ColorRefR(color), ColorRefG(color), ColorRefB(color), 0);
        FlushDibBuffer(ctx.GetEmulator(), buf);
        return color & 0x00FFFFFFU;
    });

    d.Register("gdi32.dll", "GetPixel", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        if (!dc || dc->selected_bitmap == 0) return 0xFFFFFFFFU;
        auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(dc->selected_bitmap, HandleKind::Bitmap);
        if (!bmp) return 0xFFFFFFFFU;
        int32_t x = ctx.ArgI32(1);
        int32_t y = ctx.ArgI32(2);
        DibBufferAccess buf;
        if (!MapDibBuffer(ctx.GetEmulator(), *bmp, buf, false)) return 0xFFFFFFFFU;
        if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= bmp->width || static_cast<uint32_t>(y) >= buf.abs_height) {
            return 0xFFFFFFFFU;
        }
        const uint8_t* row = buf.RowPtr(static_cast<uint32_t>(y), bmp->pitch);
        uint8_t r = 0, g = 0, b = 0, a = 255;
        ReadDibPixelRgba(*bmp, row, static_cast<uint32_t>(x), r, g, b, a);
        return MakeColorRef(r, g, b);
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
        uint32_t bi_size = ctx.Memory().ReadU32(lpbmi + 0);
        tmp.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        tmp.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        tmp.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (tmp.bpp == 0) tmp.bpp = 32;
        tmp.pitch = ((tmp.width * tmp.bpp + 31U) / 32U) * 4U;
        tmp.guest_bits_addr = lpBits;
        ReadDibHeaderExtras(ctx.Memory(), lpbmi, bi_size, tmp);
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
        uint32_t bi_size = ctx.Memory().ReadU32(lpbmi + 0);
        tmp.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        tmp.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        tmp.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (tmp.bpp == 0) tmp.bpp = 32;
        tmp.pitch = ((tmp.width * tmp.bpp + 31U) / 32U) * 4U;
        tmp.guest_bits_addr = lpBits;
        ReadDibHeaderExtras(ctx.Memory(), lpbmi, bi_size, tmp);
        PresentBitmapToRenderBackend(ctx.GetEmulator(), tmp, w, h);
        return h;
    });

    d.Register("gdi32.dll", "GetDIBits", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(ctx.Arg(1), HandleKind::Bitmap);
        uint32_t start = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t lines = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t lpvBits = ctx.Arg(4);
        uint64_t lpbmi = ctx.Arg(5);
        if (!bmp || !lpbmi) return 0;
        uint32_t abs_h = static_cast<uint32_t>(std::abs(bmp->height));
        if (!lpvBits) {
            ctx.Memory().WriteU32(lpbmi + 4, bmp->width);
            ctx.Memory().WriteU32(lpbmi + 8, static_cast<uint32_t>(bmp->height));
            ctx.Memory().WriteU16(lpbmi + 12, 1);
            ctx.Memory().WriteU16(lpbmi + 14, bmp->bpp);
            ctx.Memory().WriteU32(lpbmi + 16, bmp->compression);
            ctx.Memory().WriteU32(lpbmi + 20, bmp->pitch * abs_h);
            return abs_h;
        }
        GdiBitmap dst;
        uint32_t bi_size = ctx.Memory().ReadU32(lpbmi + 0);
        dst.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        dst.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        dst.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (dst.width == 0) dst.width = bmp->width;
        if (dst.height == 0) dst.height = bmp->height;
        if (dst.bpp == 0) dst.bpp = bmp->bpp;
        dst.pitch = ((dst.width * dst.bpp + 31U) / 32U) * 4U;
        dst.guest_bits_addr = lpvBits;
        ReadDibHeaderExtras(ctx.Memory(), lpbmi, bi_size, dst);

        DibBufferAccess sbuf, dbuf;
        if (!MapDibBuffer(ctx.GetEmulator(), *bmp, sbuf, false) ||
            !MapDibBuffer(ctx.GetEmulator(), dst, dbuf, true)) {
            return 0;
        }
        uint32_t copied = 0;
        uint32_t copy_w = std::min(bmp->width, dst.width);
        uint32_t dst_abs_h = static_cast<uint32_t>(std::abs(dst.height));
        for (uint32_t i = 0; i < lines && (start + i) < abs_h && i < dst_abs_h; ++i) {
            uint32_t sy = start + i;
            const uint8_t* sp = sbuf.RowPtr(sy, bmp->pitch);
            uint8_t* dp = dbuf.RowPtr(sy, dst.pitch);
            const bool same_format =
                bmp->bpp == dst.bpp && bmp->width == dst.width && bmp->pitch == dst.pitch &&
                bmp->compression == dst.compression &&
                bmp->r_mask == dst.r_mask && bmp->g_mask == dst.g_mask &&
                bmp->b_mask == dst.b_mask && bmp->a_mask == dst.a_mask;
            if (same_format) {
                std::memcpy(dp, sp, bmp->pitch);
            } else {
                for (uint32_t x = 0; x < copy_w; ++x) {
                    uint8_t r = 0, g = 0, b = 0, a = 255;
                    ReadDibPixelRgba(*bmp, sp, x, r, g, b, a);
                    WriteDibPixelRgba(dst, dp, x, r, g, b, a);
                }
            }
            ++copied;
        }
        FlushDibBuffer(ctx.GetEmulator(), dbuf);
        return copied;
    });

    d.Register("gdi32.dll", "SetDIBits", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        auto bmp = ctx.GetEmulator().Handles().Get<GdiBitmap>(ctx.Arg(1), HandleKind::Bitmap);
        uint32_t start = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t lines = static_cast<uint32_t>(ctx.Arg(3));
        uint64_t lpvBits = ctx.Arg(4);
        uint64_t lpbmi = ctx.Arg(5);
        if (!bmp || !lpvBits || !lpbmi) return 0;

        GdiBitmap src;
        uint32_t bi_size = ctx.Memory().ReadU32(lpbmi + 0);
        src.width = static_cast<uint32_t>(ctx.Memory().ReadU32(lpbmi + 4));
        src.height = static_cast<int32_t>(ctx.Memory().ReadU32(lpbmi + 8));
        src.bpp = ctx.Memory().ReadU16(lpbmi + 14);
        if (src.bpp == 0) src.bpp = 32;
        src.pitch = ((src.width * src.bpp + 31U) / 32U) * 4U;
        src.guest_bits_addr = lpvBits;
        ReadDibHeaderExtras(ctx.Memory(), lpbmi, bi_size, src);

        DibBufferAccess sbuf, dbuf;
        if (!MapDibBuffer(ctx.GetEmulator(), src, sbuf, false) ||
            !MapDibBuffer(ctx.GetEmulator(), *bmp, dbuf, true)) {
            return 0;
        }
        uint32_t copied = 0;
        uint32_t copy_w = std::min(src.width, bmp->width);
        for (uint32_t i = 0; i < lines && i < sbuf.abs_height && (start + i) < dbuf.abs_height; ++i) {
            const uint8_t* sp = sbuf.RowPtr(i, src.pitch);
            uint8_t* dp = dbuf.RowPtr(start + i, bmp->pitch);
            for (uint32_t x = 0; x < copy_w; ++x) {
                uint8_t r = 0, g = 0, b = 0, a = 255;
                ReadDibPixelRgba(src, sp, x, r, g, b, a);
                WriteDibPixelRgba(*bmp, dp, x, r, g, b, a);
            }
            ++copied;
        }
        FlushDibBuffer(ctx.GetEmulator(), dbuf);
        return copied;
    });

    d.Register("gdi32.dll", "SetTextColor", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t color = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0xFFFFFFFFU;  // CLR_INVALID
        uint32_t prev = dc->text_color;
        dc->text_color = color;
        return prev;
    });
    d.Register("gdi32.dll", "GetTextColor", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        return dc ? dc->text_color : 0xFFFFFFFFU;
    });

    d.Register("gdi32.dll", "SetBkColor", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t color = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0xFFFFFFFFU;  // CLR_INVALID
        uint32_t prev = dc->bk_color;
        dc->bk_color = color;
        return prev;
    });
    d.Register("gdi32.dll", "GetBkColor", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        return dc ? dc->bk_color : 0xFFFFFFFFU;
    });

    d.Register("gdi32.dll", "SetBkMode", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t mode = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0;
        uint32_t prev = dc->bk_mode;
        dc->bk_mode = mode;
        return prev;
    });
    d.Register("gdi32.dll", "GetBkMode", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        return dc ? dc->bk_mode : 0;
    });

    d.Register("gdi32.dll", "SetTextAlign", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t align = static_cast<uint32_t>(ctx.Arg(1));
        if (!dc) return 0xFFFFFFFFU;  // GDI_ERROR
        uint32_t prev = dc->text_align;
        dc->text_align = align;
        return prev;
    });
    d.Register("gdi32.dll", "GetTextAlign", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        return dc ? dc->text_align : 0xFFFFFFFFU;
    });

    d.Register("gdi32.dll", "CreateFontA", CallingConv::Stdcall, 14, [](HleContext& ctx) -> uint64_t {
        return CreateFontImpl(ctx, false);
    });
    d.Register("gdi32.dll", "CreateFontW", CallingConv::Stdcall, 14, [](HleContext& ctx) -> uint64_t {
        return CreateFontImpl(ctx, true);
    });
    d.Register("gdi32.dll", "CreateFontIndirectA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return CreateFontIndirectImpl(ctx, false);
    });
    d.Register("gdi32.dll", "CreateFontIndirectW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return CreateFontIndirectImpl(ctx, true);
    });

    d.Register("gdi32.dll", "TextOutA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        return TextOutImpl(ctx, false);
    });
    d.Register("gdi32.dll", "TextOutW", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        return TextOutImpl(ctx, true);
    });
    d.Register("gdi32.dll", "ExtTextOutA", CallingConv::Stdcall, 8, [](HleContext& ctx) -> uint64_t {
        return ExtTextOutImpl(ctx, false);
    });
    d.Register("gdi32.dll", "ExtTextOutW", CallingConv::Stdcall, 8, [](HleContext& ctx) -> uint64_t {
        return ExtTextOutImpl(ctx, true);
    });

    d.Register("gdi32.dll", "GetTextExtentPoint32A", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        return GetTextExtentPointImpl(ctx, false);
    });
    d.Register("gdi32.dll", "GetTextExtentPoint32W", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        return GetTextExtentPointImpl(ctx, true);
    });
    d.Register("gdi32.dll", "GetTextExtentPointA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        return GetTextExtentPointImpl(ctx, false);
    });
    d.Register("gdi32.dll", "GetTextExtentPointW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        return GetTextExtentPointImpl(ctx, true);
    });

    d.Register("gdi32.dll", "GetTextMetricsA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        return GetTextMetricsImpl(ctx, false);
    });
    d.Register("gdi32.dll", "GetTextMetricsW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        return GetTextMetricsImpl(ctx, true);
    });

    d.Register("gdi32.dll", "GetGlyphOutlineA", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        return GetGlyphOutlineImpl(ctx, false);
    });
    d.Register("gdi32.dll", "GetGlyphOutlineW", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        return GetGlyphOutlineImpl(ctx, true);
    });

    d.Register("gdi32.dll", "GetDeviceCaps", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        int32_t index = ctx.ArgI32(1);
        switch (index) {
            case 8: return 640;   // HORZRES
            case 10: return 480;  // VERTRES
            case 12: return 32;   // BITSPIXEL
            case 14: return 1;    // PLANES
            case 88: return 96;   // LOGPIXELSX
            case 90: return 96;   // LOGPIXELSY
            default: return 1;
        }
    });

    auto get_text_face = [](HleContext& ctx, bool wide) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        int32_t c = ctx.ArgI32(1);
        uint64_t buf = ctx.Arg(2);
        FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
        std::string utf8 = font.face_name_utf8.empty() ? "MS Gothic" : font.face_name_utf8;
        if (wide) {
            std::u16string u16 = Utf8ToUtf16(utf8);
            if (!buf || c <= 0) return static_cast<uint64_t>(u16.size() + 1);
            size_t copy_n = std::min<size_t>(u16.size(), static_cast<size_t>(c - 1));
            for (size_t i = 0; i < copy_n; ++i) {
                ctx.Memory().WriteU16(buf + i * 2, static_cast<uint16_t>(u16[i]));
            }
            ctx.Memory().WriteU16(buf + copy_n * 2, 0);
            return static_cast<uint64_t>(copy_n + 1);
        }
        std::string sj = Utf8ToCp932(utf8);
        if (!buf || c <= 0) return static_cast<uint64_t>(sj.size() + 1);
        size_t copy_n = std::min<size_t>(sj.size(), static_cast<size_t>(c - 1));
        if (copy_n > 0) ctx.Memory().WriteBytes(buf, sj.data(), copy_n);
        ctx.Memory().WriteU8(buf + copy_n, 0);
        return static_cast<uint64_t>(copy_n + 1);
    };
    d.Register("gdi32.dll", "GetTextFaceA", CallingConv::Stdcall, 3, [get_text_face](HleContext& ctx) -> uint64_t {
        return get_text_face(ctx, false);
    });
    d.Register("gdi32.dll", "GetTextFaceW", CallingConv::Stdcall, 3, [get_text_face](HleContext& ctx) -> uint64_t {
        return get_text_face(ctx, true);
    });

    auto get_char_width = [](HleContext& ctx, bool wide) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t first = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t last = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t buf = ctx.Arg(3);
        if (!buf || last < first || (last - first) > 1024) return 0;
        FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
        ITextRasterizer& rast = GetActiveTextRasterizer(ctx.GetEmulator());
        for (uint32_t c = first; c <= last; ++c) {
            char16_t ch = static_cast<char16_t>(c & 0xFFFFU);
            if (!wide && c > 0xFFU) {
                char mb[2] = {static_cast<char>((c >> 8) & 0xFFU), static_cast<char>(c & 0xFFU)};
                std::u16string u16 = Cp932ToUtf16(std::string_view(mb, 2));
                if (!u16.empty()) ch = u16[0];
            }
            int32_t w = 0, h = 0;
            rast.MeasureText(font, std::u16string_view(&ch, 1), w, h);
            ctx.Memory().WriteU32(buf + static_cast<uint64_t>(c - first) * 4, static_cast<uint32_t>(w));
        }
        return 1;
    };
    d.Register("gdi32.dll", "GetCharWidth32A", CallingConv::Stdcall, 4, [get_char_width](HleContext& ctx) -> uint64_t {
        return get_char_width(ctx, false);
    });
    d.Register("gdi32.dll", "GetCharWidth32W", CallingConv::Stdcall, 4, [get_char_width](HleContext& ctx) -> uint64_t {
        return get_char_width(ctx, true);
    });
    d.Register("gdi32.dll", "GetCharWidthA", CallingConv::Stdcall, 4, [get_char_width](HleContext& ctx) -> uint64_t {
        return get_char_width(ctx, false);
    });
    d.Register("gdi32.dll", "GetCharWidthW", CallingConv::Stdcall, 4, [get_char_width](HleContext& ctx) -> uint64_t {
        return get_char_width(ctx, true);
    });

    auto get_char_abc = [](HleContext& ctx, bool wide) -> uint64_t {
        auto dc = ctx.GetEmulator().Handles().Get<GdiDC>(ctx.Arg(0), HandleKind::DC);
        uint32_t first = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t last = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t buf = ctx.Arg(3);
        if (!buf || last < first || (last - first) > 1024) return 0;
        FontDesc font = dc ? GetDcFontDesc(ctx.GetEmulator(), *dc) : FontDesc{};
        ITextRasterizer& rast = GetActiveTextRasterizer(ctx.GetEmulator());
        for (uint32_t c = first; c <= last; ++c) {
            char16_t ch = static_cast<char16_t>(c & 0xFFFFU);
            if (!wide && c > 0xFFU) {
                char mb[2] = {static_cast<char>((c >> 8) & 0xFFU), static_cast<char>(c & 0xFFU)};
                std::u16string u16 = Cp932ToUtf16(std::string_view(mb, 2));
                if (!u16.empty()) ch = u16[0];
            }
            int32_t w = 0, h = 0;
            rast.MeasureText(font, std::u16string_view(&ch, 1), w, h);
            uint64_t dst = buf + static_cast<uint64_t>(c - first) * 12;
            ctx.Memory().WriteU32(dst + 0, 0);
            ctx.Memory().WriteU32(dst + 4, static_cast<uint32_t>(w));
            ctx.Memory().WriteU32(dst + 8, 0);
        }
        return 1;
    };
    d.Register("gdi32.dll", "GetCharABCWidthsA", CallingConv::Stdcall, 4, [get_char_abc](HleContext& ctx) -> uint64_t {
        return get_char_abc(ctx, false);
    });
    d.Register("gdi32.dll", "GetCharABCWidthsW", CallingConv::Stdcall, 4, [get_char_abc](HleContext& ctx) -> uint64_t {
        return get_char_abc(ctx, true);
    });

    d.Register("gdi32.dll", "SetMapMode", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t {
        return 1;  // MM_TEXT
    });
    d.Register("gdi32.dll", "GetMapMode", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t {
        return 1;  // MM_TEXT
    });
}

}  // namespace aetherwin::hle
