#pragma once

#include "aetherwin/backends.hpp"

namespace aetherwin {

// Pure C++20 platform-agnostic text rasterizer used as a fallback when no
// native OS rasterizer (such as CoreTextRasterizer on iOS) is attached.
class SoftwareTextRasterizer final : public ITextRasterizer {
public:
    const char* Name() const noexcept override { return "Software"; }
    FontMetricsInfo GetFontMetrics(const FontDesc& font) override;
    void MeasureText(const FontDesc& font, std::u16string_view text,
                     int32_t& out_width, int32_t& out_height) override;
    RasterizedText RasterizeText(const FontDesc& font, std::u16string_view text) override;
    RasterizedGlyph RasterizeGlyph(const FontDesc& font, char16_t ch) override;
};

}  // namespace aetherwin
