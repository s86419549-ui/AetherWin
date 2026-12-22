#pragma once

#include <mutex>
#include <string>
#include <unordered_map>

#include "aetherwin/backends.hpp"

typedef const struct __CTFont *CTFontRef;

namespace aetherwin {

class CoreTextRasterizer final : public ITextRasterizer {
public:
    CoreTextRasterizer() = default;
    ~CoreTextRasterizer() override;

    CoreTextRasterizer(const CoreTextRasterizer&) = delete;
    CoreTextRasterizer& operator=(const CoreTextRasterizer&) = delete;

    const char* Name() const noexcept override { return "CoreText"; }
    FontMetricsInfo GetFontMetrics(const FontDesc& font) override;
    void MeasureText(const FontDesc& font, std::u16string_view text,
                     int32_t& out_width, int32_t& out_height) override;
    RasterizedText RasterizeText(const FontDesc& font, std::u16string_view text) override;
    RasterizedGlyph RasterizeGlyph(const FontDesc& font, char16_t ch) override;

private:
    CTFontRef AcquireFont(const FontDesc& font);

    std::mutex mu_;
    std::unordered_map<std::string, CTFontRef> font_cache_;
};

}  // namespace aetherwin
