#import "CoreTextRasterizer.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace aetherwin {

namespace {

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool ContainsSubstring(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

bool IsMinchoRequest(const std::string& face_utf8) {
    std::string lower = ToLowerAscii(face_utf8);
    return ContainsSubstring(face_utf8, "明朝") ||
           ContainsSubstring(lower, "mincho") ||
           ContainsSubstring(lower, "serif") ||
           ContainsSubstring(lower, "times");
}

CTFontRef CreateBaseJapaneseFont(bool mincho, bool bold, CGFloat pt_size, const CGAffineTransform* matrix) {
    CFStringRef primary = nil;
    CFStringRef fallback = nil;
    if (mincho) {
        primary = bold ? CFSTR("HiraMinProN-W6") : CFSTR("HiraMinProN-W3");
        fallback = CFSTR("HiraMinProN-W3");
    } else {
        primary = bold ? CFSTR("HiraginoSans-W6") : CFSTR("HiraginoSans-W3");
        fallback = CFSTR("HiraKakuProN-W3");
    }

    CTFontRef font = CTFontCreateWithName(primary, pt_size, matrix);
    if (!font) {
        font = CTFontCreateWithName(fallback, pt_size, matrix);
    }
    if (!font) {
        CTFontRef sys = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, pt_size, CFSTR("ja"));
        if (sys && matrix) {
            CTFontDescriptorRef desc = CTFontCopyFontDescriptor(sys);
            font = CTFontCreateCopyWithAttributes(sys, pt_size, matrix, desc);
            if (desc) CFRelease(desc);
            CFRelease(sys);
        } else {
            font = sys;
        }
    }
    return font;
}

std::string MakeFontCacheKey(const FontDesc& font) {
    return std::to_string(font.height) + "|" +
           std::to_string(font.width) + "|" +
           std::to_string(font.weight >= 600 ? 1 : 0) + "|" +
           std::to_string(font.italic ? 1 : 0) + "|" +
           (IsMinchoRequest(font.face_name_utf8) ? "M" : "G");
}

CGColorSpaceRef CreateRgbColorSpace() {
    return CGColorSpaceCreateDeviceRGB();
}

CGColorRef CreateWhiteColor(CGColorSpaceRef rgb_cs) {
    const CGFloat comps[4] = {1.0, 1.0, 1.0, 1.0};
    return CGColorCreate(rgb_cs, comps);
}

CTLineRef CreateLineForUtf16(std::u16string_view text, CTFontRef font, CGColorRef white_color) {
    if (text.empty() || !font || !white_color) return nullptr;
    CFStringRef cf_str = CFStringCreateWithCharacters(
        kCFAllocatorDefault,
        reinterpret_cast<const UniChar*>(text.data()),
        static_cast<CFIndex>(text.size()));
    if (!cf_str) return nullptr;

    const CFStringRef keys[2] = {
        kCTFontAttributeName,
        kCTForegroundColorAttributeName,
    };
    const void* values[2] = {
        font,
        white_color,
    };
    CFDictionaryRef attrs = CFDictionaryCreate(
        kCFAllocatorDefault,
        reinterpret_cast<const void**>(const_cast<CFStringRef*>(keys)),
        values,
        2,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CTLineRef line = nullptr;
    if (attrs) {
        CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, cf_str, attrs);
        if (astr) {
            line = CTLineCreateWithAttributedString(astr);
            CFRelease(astr);
        }
        CFRelease(attrs);
    }
    CFRelease(cf_str);
    return line;
}

CGRect MeasureLineImageBounds(CTLineRef line, CGColorSpaceRef rgb_cs) {
    if (!line || !rgb_cs) return CGRectNull;
    uint8_t scratch[4] = {0, 0, 0, 0};
    CGContextRef measure_cg = CGBitmapContextCreate(
        scratch, 1, 1, 8, 4, rgb_cs,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    if (!measure_cg) return CGRectNull;
    CGContextSetTextMatrix(measure_cg, CGAffineTransformIdentity);
    CGRect bounds = CTLineGetImageBounds(line, measure_cg);
    CGContextRelease(measure_cg);
    return bounds;
}

void ExtractRgbaCoverageToAlpha(const uint8_t* rgba, size_t pixel_count, std::vector<uint8_t>& out_alpha) {
    out_alpha.resize(pixel_count);
    for (size_t i = 0; i < pixel_count; ++i) {
        const uint8_t r = rgba[i * 4 + 0];
        const uint8_t g = rgba[i * 4 + 1];
        const uint8_t b = rgba[i * 4 + 2];
        const uint8_t a = rgba[i * 4 + 3];
        out_alpha[i] = std::max(std::max(a, r), std::max(g, b));
    }
}

bool IsWhitespaceChar(char16_t ch) noexcept {
    return ch == u' ' || ch == u'\t' || ch == u'\u3000';
}

}  // namespace

CoreTextRasterizer::~CoreTextRasterizer() {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& kv : font_cache_) {
        if (kv.second) CFRelease(kv.second);
    }
    font_cache_.clear();
}

CTFontRef CoreTextRasterizer::AcquireFont(const FontDesc& font) {
    std::string key = MakeFontCacheKey(font);
    std::lock_guard<std::mutex> lock(mu_);
    auto it = font_cache_.find(key);
    if (it != font_cache_.end() && it->second) {
        CFRetain(it->second);
        return it->second;
    }

    const int32_t raw_h = font.height;
    const CGFloat abs_h = std::clamp<CGFloat>(raw_h == 0 ? 16.0 : std::abs(raw_h), 4.0, 256.0);
    const bool mincho = IsMinchoRequest(font.face_name_utf8);
    const bool bold = (font.weight >= 600);

    CGFloat scale_x = 1.0;
    if (font.width > 0) {
        scale_x = std::clamp<CGFloat>(static_cast<CGFloat>(font.width) / std::max<CGFloat>(1.0, abs_h * 0.5), 0.4, 2.0);
    }
    const CGFloat shear = font.italic ? 0.22 : 0.0;
    const bool needs_matrix = (scale_x != 1.0 || shear != 0.0);
    CGAffineTransform matrix = CGAffineTransformMake(scale_x, 0.0, shear, 1.0, 0.0, 0.0);
    const CGAffineTransform* matrix_ptr = needs_matrix ? &matrix : nullptr;

    CGFloat pt_size = (raw_h < 0) ? abs_h : (abs_h * 0.86);
    CTFontRef ct_font = CreateBaseJapaneseFont(mincho, bold, pt_size, matrix_ptr);
    if (ct_font && raw_h > 0) {
        CGFloat line_span = CTFontGetAscent(ct_font) + CTFontGetDescent(ct_font);
        if (line_span > abs_h && line_span > 0.0) {
            CGFloat adjusted = std::max<CGFloat>(4.0, pt_size * (abs_h / line_span));
            CFRelease(ct_font);
            ct_font = CreateBaseJapaneseFont(mincho, bold, adjusted, matrix_ptr);
        }
    }

    if (ct_font) {
        if (font_cache_.size() >= 64) {
            for (auto& kv : font_cache_) {
                if (kv.second) CFRelease(kv.second);
            }
            font_cache_.clear();
        }
        CFRetain(ct_font);
        font_cache_[key] = ct_font;
    }
    return ct_font;
}

FontMetricsInfo CoreTextRasterizer::GetFontMetrics(const FontDesc& font) {
    FontMetricsInfo info;
    @autoreleasepool {
        CTFontRef ct_font = AcquireFont(font);
        if (!ct_font) return info;

        int32_t ascent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(CTFontGetAscent(ct_font))));
        int32_t descent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(CTFontGetDescent(ct_font))));
        int32_t leading = std::max<int32_t>(0, static_cast<int32_t>(std::ceil(CTFontGetLeading(ct_font))));
        int32_t height = ascent + descent;
        if (font.height > 0 && font.height > height) {
            height = font.height;
        }
        CGFloat em = CTFontGetSize(ct_font);
        info.height = height;
        info.ascent = ascent;
        info.descent = std::max<int32_t>(1, height - ascent);
        info.internal_leading = 0;
        info.external_leading = leading;
        info.ave_char_width = std::max<int32_t>(1, static_cast<int32_t>(std::lround(em * 0.5)));
        info.max_char_width = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(em)));
        CFRelease(ct_font);
    }
    return info;
}

void CoreTextRasterizer::MeasureText(const FontDesc& font, std::u16string_view text,
                                     int32_t& out_width, int32_t& out_height) {
    out_width = 0;
    out_height = 0;
    @autoreleasepool {
        CTFontRef ct_font = AcquireFont(font);
        if (!ct_font) return;
        int32_t ascent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(CTFontGetAscent(ct_font))));
        int32_t descent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(CTFontGetDescent(ct_font))));
        out_height = (font.height > 0) ? std::max<int32_t>(font.height, ascent + descent) : (ascent + descent);

        if (!text.empty()) {
            CGColorSpaceRef rgb_cs = CreateRgbColorSpace();
            CGColorRef white = rgb_cs ? CreateWhiteColor(rgb_cs) : nullptr;
            CTLineRef line = CreateLineForUtf16(text, ct_font, white);
            if (line) {
                double typ_w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
                out_width = std::max<int32_t>(0, static_cast<int32_t>(std::ceil(typ_w)));
                CFRelease(line);
            }
            if (white) CGColorRelease(white);
            if (rgb_cs) CGColorSpaceRelease(rgb_cs);
        }
        CFRelease(ct_font);
    }
}

RasterizedText CoreTextRasterizer::RasterizeText(const FontDesc& font, std::u16string_view text) {
    RasterizedText out;
    if (text.empty()) return out;

    @autoreleasepool {
        CTFontRef ct_font = AcquireFont(font);
        if (!ct_font) return out;

        CGColorSpaceRef rgb_cs = CreateRgbColorSpace();
        CGColorRef white = rgb_cs ? CreateWhiteColor(rgb_cs) : nullptr;
        CTLineRef line = CreateLineForUtf16(text, ct_font, white);
        if (!line) {
            if (white) CGColorRelease(white);
            if (rgb_cs) CGColorSpaceRelease(rgb_cs);
            CFRelease(ct_font);
            return out;
        }

        CGFloat f_asc = 0.0, f_desc = 0.0, f_lead = 0.0;
        double typ_w = CTLineGetTypographicBounds(line, &f_asc, &f_desc, &f_lead);
        CGRect img_bounds = MeasureLineImageBounds(line, rgb_cs);

        int32_t ascent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(std::max(f_asc, CTFontGetAscent(ct_font)))));
        int32_t descent = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(std::max(f_desc, CTFontGetDescent(ct_font)))));
        int32_t min_x = 0;
        int32_t max_x = static_cast<int32_t>(std::ceil(typ_w));
        if (!CGRectIsEmpty(img_bounds) && !CGRectIsNull(img_bounds)) {
            min_x = std::min<int32_t>(0, static_cast<int32_t>(std::floor(CGRectGetMinX(img_bounds))));
            max_x = std::max<int32_t>(max_x, static_cast<int32_t>(std::ceil(CGRectGetMaxX(img_bounds))));
        }

        int32_t w = std::clamp<int32_t>(max_x - min_x + 2, 1, 4096);
        int32_t h = std::clamp<int32_t>(ascent + descent, 1, 512);
        if (font.height > 0 && font.height > h && font.height <= 512) {
            h = font.height;
        }

        out.width = static_cast<uint32_t>(w);
        out.height = static_cast<uint32_t>(h);
        out.ascent = ascent;
        out.descent = std::max<int32_t>(1, h - ascent);
        out.advance_x = std::max<int32_t>(0, static_cast<int32_t>(std::lround(typ_w)));

        const size_t pixel_count = static_cast<size_t>(w) * static_cast<size_t>(h);
        std::vector<uint8_t> rgba(pixel_count * 4, 0);
        CGContextRef cg = CGBitmapContextCreate(
            rgba.data(),
            static_cast<size_t>(w),
            static_cast<size_t>(h),
            8,
            static_cast<size_t>(w) * 4,
            rgb_cs,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        if (cg) {
            CGContextSetTextMatrix(cg, CGAffineTransformIdentity);
            CGContextSetTextDrawingMode(cg, kCGTextFill);
            CGContextSetRGBFillColor(cg, 1.0, 1.0, 1.0, 1.0);
            CGContextSetAllowsAntialiasing(cg, true);
            CGContextSetShouldAntialias(cg, true);
            CGContextSetShouldSmoothFonts(cg, false);
            CGContextSetAllowsFontSubpixelPositioning(cg, true);
            CGFloat baseline_y = static_cast<CGFloat>(h - ascent);
            CGContextSetTextPosition(cg, static_cast<CGFloat>(-min_x), baseline_y);
            CTLineDraw(line, cg);

            if (font.underline) {
                CGFloat uy = std::max<CGFloat>(0.0, baseline_y - 1.5);
                CGContextFillRect(cg, CGRectMake(static_cast<CGFloat>(-min_x), uy, typ_w, 1.0));
            }
            if (font.strikeout) {
                CGFloat sy = baseline_y + static_cast<CGFloat>(ascent) * 0.35;
                CGContextFillRect(cg, CGRectMake(static_cast<CGFloat>(-min_x), sy, typ_w, 1.0));
            }
            CGContextRelease(cg);
            ExtractRgbaCoverageToAlpha(rgba.data(), pixel_count, out.alpha);
        } else {
            out.alpha.assign(pixel_count, 0);
        }

        CFRelease(line);
        if (white) CGColorRelease(white);
        if (rgb_cs) CGColorSpaceRelease(rgb_cs);
        CFRelease(ct_font);
    }
    return out;
}

RasterizedGlyph CoreTextRasterizer::RasterizeGlyph(const FontDesc& font, char16_t ch) {
    RasterizedGlyph out;
    @autoreleasepool {
        CTFontRef base_font = AcquireFont(font);
        if (!base_font) {
            out.blackbox_x = 1;
            out.blackbox_y = 1;
            out.alpha.assign(1, 0);
            return out;
        }

        CGColorSpaceRef rgb_cs = CreateRgbColorSpace();
        CGColorRef white = rgb_cs ? CreateWhiteColor(rgb_cs) : nullptr;
        unichar uch = static_cast<unichar>(ch);
        CFStringRef cf_ch = CFStringCreateWithCharacters(kCFAllocatorDefault, &uch, 1);
        CTFontRef glyph_font = cf_ch ? CTFontCreateForString(base_font, cf_ch, CFRangeMake(0, 1)) : nullptr;
        if (cf_ch) CFRelease(cf_ch);
        if (!glyph_font) {
            CFRetain(base_font);
            glyph_font = base_font;
        }

        CTLineRef line = CreateLineForUtf16(std::u16string_view(&ch, 1), glyph_font, white);
        if (!line) {
            CFRelease(glyph_font);
            if (white) CGColorRelease(white);
            if (rgb_cs) CGColorSpaceRelease(rgb_cs);
            CFRelease(base_font);
            out.blackbox_x = 1;
            out.blackbox_y = 1;
            out.alpha.assign(1, 0);
            return out;
        }

        double typ_w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
        out.cell_inc_x = static_cast<int32_t>(std::lround(typ_w));
        out.cell_inc_y = 0;

        CGRect img_bounds = MeasureLineImageBounds(line, rgb_cs);
        if (IsWhitespaceChar(ch) || CGRectIsEmpty(img_bounds) || CGRectIsNull(img_bounds)) {
            out.blackbox_x = 1;
            out.blackbox_y = 1;
            out.origin_x = 0;
            out.origin_y = 0;
            out.alpha.assign(1, 0);
            CFRelease(line);
            CFRelease(glyph_font);
            if (white) CGColorRelease(white);
            if (rgb_cs) CGColorSpaceRelease(rgb_cs);
            CFRelease(base_font);
            return out;
        }

        int32_t min_x = static_cast<int32_t>(std::floor(CGRectGetMinX(img_bounds)));
        int32_t max_x = static_cast<int32_t>(std::ceil(CGRectGetMaxX(img_bounds)));
        int32_t min_y = static_cast<int32_t>(std::floor(CGRectGetMinY(img_bounds)));
        int32_t max_y = static_cast<int32_t>(std::ceil(CGRectGetMaxY(img_bounds)));

        int32_t bbx = std::clamp<int32_t>(max_x - min_x + 1, 1, 512);
        int32_t bby = std::clamp<int32_t>(max_y - min_y + 1, 1, 512);
        out.blackbox_x = static_cast<uint32_t>(bbx);
        out.blackbox_y = static_cast<uint32_t>(bby);
        out.origin_x = min_x;
        out.origin_y = max_y;

        const size_t pixel_count = static_cast<size_t>(bbx) * static_cast<size_t>(bby);
        std::vector<uint8_t> rgba(pixel_count * 4, 0);
        CGContextRef cg = CGBitmapContextCreate(
            rgba.data(),
            static_cast<size_t>(bbx),
            static_cast<size_t>(bby),
            8,
            static_cast<size_t>(bbx) * 4,
            rgb_cs,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        if (cg) {
            CGContextSetTextMatrix(cg, CGAffineTransformIdentity);
            CGContextSetTextDrawingMode(cg, kCGTextFill);
            CGContextSetRGBFillColor(cg, 1.0, 1.0, 1.0, 1.0);
            CGContextSetAllowsAntialiasing(cg, true);
            CGContextSetShouldAntialias(cg, true);
            CGContextSetShouldSmoothFonts(cg, false);
            CGContextSetTextPosition(cg, static_cast<CGFloat>(-min_x), static_cast<CGFloat>(-min_y));
            CTLineDraw(line, cg);
            CGContextRelease(cg);
            ExtractRgbaCoverageToAlpha(rgba.data(), pixel_count, out.alpha);
        } else {
            out.alpha.assign(pixel_count, 0);
        }

        CFRelease(line);
        CFRelease(glyph_font);
        if (white) CGColorRelease(white);
        if (rgb_cs) CGColorSpaceRelease(rgb_cs);
        CFRelease(base_font);
    }
    return out;
}

}  // namespace aetherwin
