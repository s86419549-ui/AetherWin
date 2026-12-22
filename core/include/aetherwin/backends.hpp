#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aetherwin {

using TextureHandle = uint32_t;

enum class BlendMode : uint8_t {
    Opaque = 0,
    AlphaBlend = 1,
    Additive = 2,
    Multiply = 3,
};

enum class D3DPrimitiveKind : uint8_t {
    PointList = 1,
    LineList = 2,
    LineStrip = 3,
    TriangleList = 4,
    TriangleStrip = 5,
    TriangleFan = 6,
};

struct MetalVertex {
    float pos[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float uv[2] = {0.0f, 0.0f};
};

struct D3DClearCommand {
    uint32_t flags = 0;  // bit 0: D3DCLEAR_TARGET(1), bit 1: D3DCLEAR_ZBUFFER(2), bit 2: STENCIL(4)
    uint32_t argb = 0xFF000000U;
    float z = 1.0f;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t backbuffer_width = 640;
    uint32_t backbuffer_height = 480;
};

struct D3DDrawCommand {
    std::vector<MetalVertex> vertices;
    std::vector<uint16_t> indices;
    D3DPrimitiveKind primitive_type = D3DPrimitiveKind::TriangleList;
    bool is_2d_rhw = true;
    bool has_texcoord = true;
    BlendMode blend_mode = BlendMode::Opaque;
    bool alpha_blend_enable = false;
    uint32_t src_blend = 5;   // D3DBLEND_SRCALPHA
    uint32_t dst_blend = 6;   // D3DBLEND_INVSRCALPHA
    uint32_t blend_op = 1;    // D3DBLENDOP_ADD
    TextureHandle texture = 0;
    bool texture_has_alpha = true;
    bool alpha_test_enable = false;
    float alpha_ref = 0.0f;
    uint32_t alpha_func = 8;  // D3DCMP_ALWAYS
    uint32_t texture_factor = 0xFFFFFFFFU;
    uint32_t color_op = 4;    // D3DTOP_MODULATE
    uint32_t color_arg1 = 2;  // D3DTA_TEXTURE
    uint32_t color_arg2 = 1;  // D3DTA_CURRENT
    uint32_t alpha_op = 4;    // D3DTOP_MODULATE
    uint32_t alpha_arg1 = 2;  // D3DTA_TEXTURE
    uint32_t alpha_arg2 = 1;  // D3DTA_CURRENT
    uint32_t address_u = 1;   // D3DTADDRESS_WRAP
    uint32_t address_v = 1;   // D3DTADDRESS_WRAP
    bool z_enable = false;
    bool z_write_enable = false;
    uint32_t z_func = 4;      // D3DCMP_LESSEQUAL
    uint32_t cull_mode = 3;   // D3DCULL_CCW
    bool fog_enable = false;
    uint32_t fog_color = 0;
    float fog_start = 0.0f;
    float fog_end = 1.0f;
    uint32_t fog_table_mode = 0;   // D3DFOG_NONE
    uint32_t fog_vertex_mode = 0;  // D3DFOG_NONE
    float fog_density = 1.0f;
    uint32_t viewport_x = 0;
    uint32_t viewport_y = 0;
    uint32_t viewport_width = 640;
    uint32_t viewport_height = 480;
    float viewport_min_z = 0.0f;
    float viewport_max_z = 1.0f;
    uint32_t backbuffer_width = 640;
    uint32_t backbuffer_height = 480;
    std::array<float, 16> mvp = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    std::array<float, 16> mv = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    std::array<float, 16> tex0_matrix = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    uint32_t tex0_transform_flags = 0;  // D3DTTFF_DISABLE
    bool is_perspective = false;
    bool range_fog_enable = false;
};

struct D3DSetRenderTargetCommand {
    TextureHandle target = 0;  // 0 = primary backbuffer
    uint32_t width = 640;
    uint32_t height = 480;
};

struct D3DStretchRectCommand {
    TextureHandle src = 0;  // 0 = primary backbuffer
    uint32_t src_width = 640;
    uint32_t src_height = 480;
    int32_t src_x1 = 0;
    int32_t src_y1 = 0;
    int32_t src_x2 = 640;
    int32_t src_y2 = 480;

    TextureHandle dst = 0;  // 0 = primary backbuffer
    uint32_t dst_width = 640;
    uint32_t dst_height = 480;
    int32_t dst_x1 = 0;
    int32_t dst_y1 = 0;
    int32_t dst_x2 = 640;
    int32_t dst_y2 = 480;

    bool force_opaque_alpha = false;
};

struct RenderFrameStats {
    uint32_t render_pass_count = 1;
    uint32_t encoder_count = 1;
    uint32_t clear_op_count = 0;
    uint32_t draw_op_count = 0;
    uint32_t pre_batch_draw_count = 0;
    uint32_t vertex_count = 0;
    uint32_t pso_switch_count = 0;
    uint32_t buf_alloc_count = 0;
    uint64_t metal_encode_us = 0;
    uint64_t present_wait_us = 0;
    uint32_t drawable_width = 0;
    uint32_t drawable_height = 0;
    bool depth_attached = false;
    uint32_t active_texture_count = 0;
    uint32_t active_metal_buffer_count = 0;
};

class IRenderBackend {
public:
    virtual ~IRenderBackend() = default;

    virtual bool Init(uint32_t width, uint32_t height) = 0;
    virtual void PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height) = 0;

    virtual TextureHandle CreateTexture(uint32_t width, uint32_t height) = 0;
    virtual void UpdateTexture(TextureHandle handle, const uint8_t* rgba, uint32_t width, uint32_t height) = 0;
    virtual void DestroyTexture(TextureHandle handle) = 0;

    virtual void BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) = 0;
    virtual void SubmitClear(const D3DClearCommand& cmd) = 0;
    virtual void SubmitSetRenderTarget(const D3DSetRenderTargetCommand& cmd) { (void)cmd; }
    virtual void SubmitStretchRect(const D3DStretchRectCommand& cmd) { (void)cmd; }
    virtual void SubmitDrawCommand(const D3DDrawCommand& cmd) = 0;
    virtual void SubmitDrawCommand(D3DDrawCommand&& cmd) {
        SubmitDrawCommand(static_cast<const D3DDrawCommand&>(cmd));
    }
    virtual void EndFrameAndPresent() = 0;
    virtual RenderFrameStats GetLastFrameStats() const { return {}; }
};

using AudioMixerCallback = std::function<void(int16_t* out_interleaved, size_t frame_count)>;
using AudioFloatMixerCallback = std::function<void(float* out_interleaved, size_t frame_count, uint32_t output_sample_rate)>;

class IAudioBackend {
public:
    virtual ~IAudioBackend() = default;

    virtual bool Init(uint32_t sample_rate, uint16_t channels) = 0;
    virtual void SubmitMixedPCM(const int16_t* samples, size_t frame_count) = 0;
    virtual void SetMixerCallback(AudioMixerCallback fn) = 0;
    virtual void SetFloatMixerCallback(AudioFloatMixerCallback fn) { (void)fn; }
    virtual bool IsRealtimePull() const { return false; }
    virtual uint32_t OutputSampleRate() const { return 44100; }
    virtual uint64_t UnderrunCount() const { return 0; }
    virtual void Shutdown() = 0;
};

struct MouseState {
    int32_t dx = 0;
    int32_t dy = 0;
    int32_t wheel = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t buttons = 0;  // bit 0: left, bit 1: right, bit 2: middle
};

struct GamepadState {
    float left_x = 0.0f;
    float left_y = 0.0f;
    float right_x = 0.0f;
    float right_y = 0.0f;
    float left_trigger = 0.0f;
    float right_trigger = 0.0f;
    uint32_t buttons = 0;  // XINPUT_GAMEPAD_* bitmask
};

class IInputBackend {
public:
    virtual ~IInputBackend() = default;

    virtual void Poll() = 0;
    virtual void GetKeyboardState(uint8_t dik_keys[256]) = 0;
    virtual void GetMouseState(MouseState& out) = 0;
    virtual uint32_t GetGamepadCount() = 0;
    virtual bool GetGamepadState(uint32_t index, GamepadState& out) = 0;
    virtual void SetVibration(uint32_t index, float left_motor, float right_motor) = 0;
};

struct FontDesc {
    int32_t height = 16;   // >0 cell height, <0 em height, 0 default
    int32_t width = 0;     // 0 = default aspect
    int32_t weight = 400;  // 400 = FW_NORMAL, 700 = FW_BOLD
    bool italic = false;
    bool underline = false;
    bool strikeout = false;
    uint8_t charset = 128;  // SHIFTJIS_CHARSET
    std::string face_name_utf8;
};

struct FontMetricsInfo {
    int32_t height = 16;
    int32_t ascent = 13;
    int32_t descent = 3;
    int32_t internal_leading = 0;
    int32_t external_leading = 0;
    int32_t ave_char_width = 8;
    int32_t max_char_width = 16;
};

struct RasterizedText {
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t ascent = 0;
    int32_t descent = 0;
    int32_t advance_x = 0;
    std::vector<uint8_t> alpha;  // top-down 8-bit coverage [0..255], stride = width
};

struct RasterizedGlyph {
    uint32_t blackbox_x = 0;
    uint32_t blackbox_y = 0;
    int32_t origin_x = 0;   // gmptGlyphOrigin.x (relative to pen X)
    int32_t origin_y = 0;   // gmptGlyphOrigin.y (top of blackbox above baseline)
    int32_t cell_inc_x = 0;
    int32_t cell_inc_y = 0;
    std::vector<uint8_t> alpha;  // top-down 8-bit coverage [0..255], stride = blackbox_x
};

class ITextRasterizer {
public:
    virtual ~ITextRasterizer() = default;

    virtual const char* Name() const noexcept { return "Custom"; }
    virtual FontMetricsInfo GetFontMetrics(const FontDesc& font) = 0;
    virtual void MeasureText(const FontDesc& font, std::u16string_view text,
                             int32_t& out_width, int32_t& out_height) = 0;
    virtual RasterizedText RasterizeText(const FontDesc& font, std::u16string_view text) = 0;
    virtual RasterizedGlyph RasterizeGlyph(const FontDesc& font, char16_t ch) = 0;
};

}  // namespace aetherwin
