#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aetherwin {

enum class ImageFormat : uint32_t {
    Unknown = 0,
    Bmp = 1,
    Png = 2,
    Jpg = 3,
    Tga = 4,
};

struct DecodedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    ImageFormat format = ImageFormat::Unknown;
    std::vector<uint8_t> rgba;  // Tightly packed RGBA8888 (width * height * 4)
};

// Decodes BMP, PNG, baseline JPEG, or TGA image bytes into RGBA8888.
bool DecodeImageFromMemory(const uint8_t* data, size_t size, DecodedImage& out);

// Applies D3D ARGB color key (0 disables keying) and blits source RGBA8888 to
// destination RGBA8888 using nearest-neighbor scaling when src/dst sizes differ.
void ApplyColorKeyAndBlitRgba(const uint8_t* src_rgba, uint32_t src_w, uint32_t src_h,
                              int32_t src_x, int32_t src_y, uint32_t src_rect_w, uint32_t src_rect_h,
                              uint8_t* dst_rgba, uint32_t dst_w, uint32_t dst_h,
                              int32_t dst_x, int32_t dst_y, uint32_t dst_rect_w, uint32_t dst_rect_h,
                              uint32_t color_key_argb);

}  // namespace aetherwin
