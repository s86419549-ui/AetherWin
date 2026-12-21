#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class Emulator;

namespace hle {

// D3D FVF flags
constexpr uint32_t kD3dFvfXyz = 0x0002U;
constexpr uint32_t kD3dFvfXyzRhw = 0x0004U;
constexpr uint32_t kD3dFvfNormal = 0x0010U;
constexpr uint32_t kD3dFvfPsize = 0x0020U;
constexpr uint32_t kD3dFvfDiffuse = 0x0040U;
constexpr uint32_t kD3dFvfSpecular = 0x0080U;
constexpr uint32_t kD3dFvfTexCountMask = 0x0F00U;
constexpr uint32_t kD3dFvfTexCountShift = 8U;

// D3DFORMAT constants
constexpr uint32_t kD3dFmtUnknown = 0;
constexpr uint32_t kD3dFmtR8G8B8 = 20;
constexpr uint32_t kD3dFmtA8R8G8B8 = 21;
constexpr uint32_t kD3dFmtX8R8G8B8 = 22;
constexpr uint32_t kD3dFmtR5G6B5 = 23;
constexpr uint32_t kD3dFmtX1R5G5B5 = 24;
constexpr uint32_t kD3dFmtA1R5G5B5 = 25;
constexpr uint32_t kD3dFmtA4R4G4B4 = 26;
constexpr uint32_t kD3dFmtA8 = 28;
constexpr uint32_t kD3dFmtX4R4G4B4 = 30;
constexpr uint32_t kD3dFmtA8B8G8R8 = 32;
constexpr uint32_t kD3dFmtX8B8G8R8 = 33;
constexpr uint32_t kD3dFmtL8 = 50;
constexpr uint32_t kD3dFmtA8L8 = 51;

// D3DRENDERSTATETYPE constants
constexpr uint32_t kD3dRsZEnable = 7;
constexpr uint32_t kD3dRsZWriteEnable = 14;
constexpr uint32_t kD3dRsAlphaTestEnable = 15;
constexpr uint32_t kD3dRsSrcBlend = 19;
constexpr uint32_t kD3dRsDestBlend = 20;
constexpr uint32_t kD3dRsCullMode = 22;
constexpr uint32_t kD3dRsZFunc = 23;
constexpr uint32_t kD3dRsAlphaRef = 24;
constexpr uint32_t kD3dRsAlphaFunc = 25;
constexpr uint32_t kD3dRsAlphaBlendEnable = 27;
constexpr uint32_t kD3dRsFogEnable = 28;
constexpr uint32_t kD3dRsFogColor = 34;
constexpr uint32_t kD3dRsFogTableMode = 35;
constexpr uint32_t kD3dRsFogStart = 36;
constexpr uint32_t kD3dRsFogEnd = 37;
constexpr uint32_t kD3dRsFogDensity = 38;
constexpr uint32_t kD3dRsRangeFogEnable = 48;
constexpr uint32_t kD3dRsTextureFactor = 60;
constexpr uint32_t kD3dRsLighting = 137;
constexpr uint32_t kD3dRsFogVertexMode = 140;
constexpr uint32_t kD3dRsBlendOp = 171;

struct D3DRect {
    int32_t x1 = 0;
    int32_t y1 = 0;
    int32_t x2 = 0;
    int32_t y2 = 0;
};

// D3DTEXTURESTAGESTATETYPE constants
constexpr uint32_t kD3dTssColorOp = 1;
constexpr uint32_t kD3dTssColorArg1 = 2;
constexpr uint32_t kD3dTssColorArg2 = 3;
constexpr uint32_t kD3dTssAlphaOp = 4;
constexpr uint32_t kD3dTssAlphaArg1 = 5;
constexpr uint32_t kD3dTssAlphaArg2 = 6;
constexpr uint32_t kD3dTssAddressU = 13;
constexpr uint32_t kD3dTssAddressV = 14;
constexpr uint32_t kD3dTssTextureTransformFlags = 24;

// D3DTEXTURETRANSFORMFLAGS constants
constexpr uint32_t kD3dTtffDisable = 0;
constexpr uint32_t kD3dTtffCount1 = 1;
constexpr uint32_t kD3dTtffCount2 = 2;
constexpr uint32_t kD3dTtffCount3 = 3;
constexpr uint32_t kD3dTtffCount4 = 4;
constexpr uint32_t kD3dTtffProjected = 256;

struct D3DTextureImpl {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = kD3dFmtA8R8G8B8;
    uint32_t pitch = 0;
    uint64_t guest_lock_buf = 0;
    uint64_t owner_device_com = 0;
    uint64_t com_handle = 0;
    TextureHandle backend_handle = 0;
    Emulator* owner_emu = nullptr;
    std::weak_ptr<bool> emu_alive;
    bool locked = false;
    bool last_lock_readonly = false;
    bool is_render_target = false;
    uint32_t lock_rect_count = 0;
    uint32_t unlock_rect_count = 0;
    uint32_t copy_write_count = 0;
    std::vector<uint8_t> rgba_cache;

    ~D3DTextureImpl();
};

struct D3DBufferImpl {
    uint32_t length = 0;
    uint32_t fvf = 0;
    uint32_t format = 101;  // D3DFMT_INDEX16
    uint64_t guest_buf = 0;
    Emulator* owner_emu = nullptr;
    std::weak_ptr<bool> emu_alive;

    ~D3DBufferImpl();
};

class D3DDeviceState;

struct ActiveD3DDeviceRef {
    std::weak_ptr<D3DDeviceState> dev;
};

struct D3DSurfaceImpl {
    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t format = kD3dFmtA8R8G8B8;
    uint32_t pitch = 0;
    uint64_t guest_lock_buf = 0;
    bool is_backbuffer = false;
    bool is_render_target = false;
    bool last_lock_readonly = false;
    uint64_t owner_device_com = 0;
    uint64_t com_handle = 0;
    TextureHandle backend_handle = 0;
    Emulator* owner_emu = nullptr;
    std::weak_ptr<bool> emu_alive;
    std::vector<uint8_t> rgba_cache;
    std::shared_ptr<D3DTextureImpl> parent_tex;
    std::weak_ptr<D3DDeviceState> owner_device;

    ~D3DSurfaceImpl();
};

struct StreamSourceBinding {
    std::shared_ptr<D3DBufferImpl> vb;
    uint32_t offset_bytes = 0;
    uint32_t stride = 0;
};

class D3DDeviceState {
public:
    explicit D3DDeviceState(Emulator& emu, uint32_t width, uint32_t height);

    void SetRenderState(uint32_t state, uint32_t value);
    uint32_t GetRenderState(uint32_t state) const;

    void SetTextureStageState(uint32_t stage, uint32_t type, uint32_t value);
    uint32_t GetTextureStageState(uint32_t stage, uint32_t type) const;
    void SetSamplerAddressMode(uint32_t stage, bool is_v, uint32_t value);
    void SetTexture(uint32_t stage, std::shared_ptr<D3DTextureImpl> tex);
    std::shared_ptr<D3DTextureImpl> GetTexture(uint32_t stage) const;

    void SetFVF(uint32_t fvf) { current_fvf_ = fvf; }
    uint32_t GetFVF() const { return current_fvf_; }

    void SetTransform(uint32_t state, const std::array<float, 16>& mat);
    void MultiplyTransform(uint32_t state, const std::array<float, 16>& mat);
    std::array<float, 16> GetTransform(uint32_t state) const;

    void SetViewport(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                     float min_z = 0.0f, float max_z = 1.0f);
    uint32_t ViewportX() const noexcept { return vp_x_; }
    uint32_t ViewportY() const noexcept { return vp_y_; }
    uint32_t ViewportW() const noexcept { return vp_w_; }
    uint32_t ViewportH() const noexcept { return vp_h_; }
    float ViewportMinZ() const noexcept { return vp_min_z_; }
    float ViewportMaxZ() const noexcept { return vp_max_z_; }

    void SetParentD3D(uint64_t obj) noexcept { parent_d3d_ = obj; }
    uint64_t ParentD3D() const noexcept { return parent_d3d_; }

    void SetCreationParameters(uint32_t adapter, uint32_t dev_type, uint64_t focus_hwnd, uint32_t behavior) noexcept {
        adapter_ordinal_ = adapter;
        device_type_ = dev_type;
        focus_window_ = focus_hwnd;
        behavior_flags_ = behavior;
    }
    uint32_t AdapterOrdinal() const noexcept { return adapter_ordinal_; }
    uint32_t DeviceType() const noexcept { return device_type_; }
    uint64_t FocusWindow() const noexcept { return focus_window_; }
    uint32_t BehaviorFlags() const noexcept { return behavior_flags_; }
    void SetStreamSource(uint32_t stream, std::shared_ptr<D3DBufferImpl> vb, uint32_t offset, uint32_t stride);
    void SetIndices(std::shared_ptr<D3DBufferImpl> ib, uint32_t base_vertex_index = 0);
    int32_t BaseVertexIndex() const noexcept { return ib_base_vertex_; }

    uint32_t BackbufferWidth() const noexcept { return bb_w_; }
    uint32_t BackbufferHeight() const noexcept { return bb_h_; }
    const std::vector<uint8_t>& BackbufferRgba() const noexcept { return bb_rgba_; }
    void ResizeBackbuffer(uint32_t w, uint32_t h);
    void BlitRgbaToBackbuffer(const uint8_t* src_rgba, uint32_t src_w, uint32_t src_h,
                              int32_t sx, int32_t sy, uint32_t copy_w, uint32_t copy_h,
                              int32_t dx, int32_t dy);
    void TraceFirstTexturedFrame(const std::string& detail);
    void TraceFirstUntexturedFrame(const std::string& detail);
    bool IsDumpRecordingOrBuffering() const noexcept;
    bool IsDumpActive() const noexcept { return dump_active_this_frame_; }
    void RecordDumpEvent(const std::string& detail);
    void RecordDumpStubEvent(const std::string& iface_method, const std::string& detail);
    void LogD3DStub(const std::string& iface_method, const std::string& detail = {});
    static const char* FormatName(uint32_t d3dfmt);
    static const char* PrimitiveTypeName(uint32_t pt);

    void Clear(uint32_t flags, uint32_t argb, float z, const std::vector<D3DRect>& rects = {});
    void BeginScene();
    void EndScene();
    void Present();
    void NotifyTextureCreated(uint32_t width, uint32_t height, uint32_t format);

    void SetRenderTarget(std::shared_ptr<D3DSurfaceImpl> surf);
    std::shared_ptr<D3DSurfaceImpl> GetRenderTarget() const { return active_rt_surface_; }
    TextureHandle ActiveRenderTargetHandle() const noexcept { return active_rt_handle_; }
    bool StretchRect(const std::shared_ptr<D3DSurfaceImpl>& src, const D3DRect* pSrcRect,
                     const std::shared_ptr<D3DSurfaceImpl>& dst, const D3DRect* pDstRect);

    void DrawPrimitive(uint32_t prim_type, uint32_t start_vertex, uint32_t prim_count);
    void DrawIndexedPrimitive(uint32_t prim_type, int32_t base_vertex_idx, uint32_t min_idx,
                              uint32_t num_verts, uint32_t start_idx, uint32_t prim_count);
    void DrawPrimitiveUP(uint32_t prim_type, uint32_t prim_count, uint64_t vertex_data_ptr, uint32_t stride);
    void DrawIndexedPrimitiveUP(uint32_t prim_type, uint32_t min_idx, uint32_t num_verts, uint32_t prim_count,
                                uint64_t index_data_ptr, uint32_t index_fmt,
                                uint64_t vertex_data_ptr, uint32_t stride);

    static uint32_t ComputeVertexCount(uint32_t prim_type, uint32_t prim_count);
    static uint32_t ComputeFvfStride(uint32_t fvf);
    static uint32_t BytesPerPixel(uint32_t d3dfmt);
    static bool IsSupportedFormat(uint32_t d3dfmt);
    static bool FormatHasAlpha(uint32_t d3dfmt);
    static void ConvertTextureToRgba8888(uint32_t d3dfmt, const uint8_t* src, uint32_t pitch,
                                         uint32_t w, uint32_t h, std::vector<uint8_t>& out_rgba);
    static void ConvertRgba8888ToTextureFormat(uint32_t d3dfmt, const uint8_t* rgba, uint32_t w, uint32_t h,
                                               uint8_t* dst, uint32_t dst_pitch);
    static void ScreenToMetalNdc(float x, float y, uint32_t width, uint32_t height,
                                 float& out_ndc_x, float& out_ndc_y);
    static void TransformPoint3D(const std::array<float, 16>& mvp, float x, float y, float z, float out[4]);
    static void TransformTexCoord2D(const std::array<float, 16>& tex_mat, uint32_t ttff_flags,
                                    float u, float v, float& out_u, float& out_v);
    static float ComputeLinearFogFactor(float depth, float fog_start, float fog_end);

private:
    BlendMode ResolveBlendMode() const;
    std::array<float, 16> ComputeModelView() const;
    std::array<float, 16> ComputeMvp() const;
    bool IsPerspectiveProjection() const;
    void PopulateCommonDrawState(D3DDrawCommand& cmd) const;
    void EnsureFrameBegun();
    void EmitBackbufferQuadIfNeeded();
    void Trace3DDrawStateIfNeeded(const D3DDrawCommand& cmd, const char* api_name, uint32_t fvf, uint32_t prim_count);
    void ActivateFrameDump(const std::string& reason);
    void EmitFrameDumpLine(const std::string& line);
    void CheckPendingDumpTriggersAtFrameStart();
    void DumpDrawCall(const char* api_name, uint32_t prim_type, uint32_t prim_count,
                      uint32_t raw_fvf, uint32_t eff_fvf, uint32_t stride,
                      const std::string& vb_desc, const std::string& ib_desc,
                      const std::vector<MetalVertex>& parsed_verts,
                      const std::vector<uint16_t>& raw_indices,
                      const D3DDrawCommand& cmd);
    void ParseVertices(uint32_t fvf, uint64_t addr, uint32_t count, uint32_t stride,
                       std::vector<MetalVertex>& out_verts, bool& out_is_rhw, bool& out_has_texcoord) const;
    void ExpandTrianglesIfNeeded(uint32_t prim_type, const std::vector<MetalVertex>& verts,
                                 const std::vector<uint16_t>& raw_indices,
                                 D3DDrawCommand& out_cmd) const;

    Emulator& emu_;
    uint32_t bb_w_ = 640;
    uint32_t bb_h_ = 480;
    std::vector<uint8_t> bb_rgba_;
    TextureHandle bb_tex_handle_ = 0;
    bool bb_dirty_ = false;
    std::shared_ptr<D3DSurfaceImpl> active_rt_surface_;
    TextureHandle active_rt_handle_ = 0;
    uint32_t active_rt_w_ = 640;
    uint32_t active_rt_h_ = 480;
    bool rt_ops_this_frame_ = false;

    uint32_t vp_x_ = 0;
    uint32_t vp_y_ = 0;
    uint32_t vp_w_ = 640;
    uint32_t vp_h_ = 480;
    float vp_min_z_ = 0.0f;
    float vp_max_z_ = 1.0f;
    uint64_t parent_d3d_ = 0;
    uint32_t adapter_ordinal_ = 0;
    uint32_t device_type_ = 1;
    uint64_t focus_window_ = 0;
    uint32_t behavior_flags_ = 0;
    uint32_t current_fvf_ = 0;
    bool frame_begun_ = false;
    bool logged_first_begin_scene_ = false;
    uint64_t present_count_ = 0;
    uint64_t frame_draw_calls_ = 0;
    uint64_t draw_calls_in_window_ = 0;
    uint64_t total_draw_calls_ = 0;
    uint32_t created_textures_ = 0;
    bool frame_trace_active_ = false;
    bool frame_trace_done_ = false;
    uint32_t frame_trace_lines_ = 0;
    bool untex_trace_done_ = false;
    uint32_t untex_trace_lines_ = 0;
    uint32_t trace_3d_frames_remaining_ = 3;
    bool trace_3d_active_this_frame_ = false;
    bool trace_3d_matrices_logged_this_frame_ = false;
    uint32_t trace_3d_lines_ = 0;

    bool auto_dump_3d_done_ = false;
    bool auto_dump_tex20_done_ = false;
    bool auto_dump_tex20_armed_ = false;
    bool dump_active_this_frame_ = false;
    std::string dump_trigger_reason_;
    uint32_t dump_seq_ = 0;
    std::vector<std::string> speculative_frame_lines_;
    uint32_t frame_clear_count_ = 0;
    uint32_t frame_rhw_draw_calls_ = 0;
    uint32_t frame_3d_draw_calls_ = 0;
    uint32_t frame_internal_bb_draws_ = 0;

    std::vector<MetalVertex> scratch_verts_;
    std::vector<uint16_t> scratch_indices_;
    mutable std::vector<uint8_t> scratch_vb_bytes_;
    mutable std::vector<uint8_t> scratch_ib_bytes_;

    std::array<uint32_t, 256> render_states_{};
    std::unordered_map<uint32_t, uint32_t> extra_render_states_;
    std::array<std::array<uint32_t, 36>, 8> tss_states_{};
    std::array<std::unordered_map<uint32_t, uint32_t>, 8> extra_tss_states_{};
    std::array<uint32_t, 8> sampler_addr_u_{};
    std::array<uint32_t, 8> sampler_addr_v_{};
    std::array<std::shared_ptr<D3DTextureImpl>, 8> bound_textures_{};
    std::array<StreamSourceBinding, 4> streams_{};
    std::shared_ptr<D3DBufferImpl> bound_ib_;
    int32_t ib_base_vertex_ = 0;

    std::array<float, 16> world_mat_{};
    std::array<float, 16> view_mat_{};
    std::array<float, 16> proj_mat_{};
    std::array<std::array<float, 16>, 8> tex_mats_{};
};

}  // namespace hle
}  // namespace aetherwin
