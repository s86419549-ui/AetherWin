#pragma once

#import <MetalKit/MetalKit.h>

#include <mutex>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class MetalRenderBackend : public IRenderBackend {
public:
    MetalRenderBackend();
    ~MetalRenderBackend() override;

    void AttachMTKView(MTKView *view);
    void RenderToMTKView(MTKView *view);

    bool Init(uint32_t width, uint32_t height) override;
    void PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height) override;

    TextureHandle CreateTexture(uint32_t width, uint32_t height) override;
    void UpdateTexture(TextureHandle handle, const uint8_t* rgba, uint32_t width, uint32_t height) override;
    void DestroyTexture(TextureHandle handle) override;

    void BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) override;
    void SubmitClear(const D3DClearCommand& cmd) override;
    void SubmitDrawCommand(const D3DDrawCommand& cmd) override;
    void EndFrameAndPresent() override;
    RenderFrameStats GetLastFrameStats() const override;

private:
    struct MetalRenderOp {
        bool is_clear = false;
        D3DDrawCommand draw{};
        D3DClearCommand clear{};
    };

    id<MTLRenderPipelineState> GetOrCreatePipeline(bool is_2d_rhw, bool textured,
                                                   bool alpha_blend, uint32_t src_blend,
                                                   uint32_t dst_blend, uint32_t blend_op,
                                                   bool color_write_enable,
                                                   MTLPixelFormat color_fmt,
                                                   MTLPixelFormat depth_fmt);
    id<MTLDepthStencilState> GetOrCreateDepthStencilState(bool z_enable, bool z_write_enable, uint32_t z_func);
    id<MTLSamplerState> GetOrCreateSampler(uint32_t addr_u, uint32_t addr_v);

    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> command_queue_ = nil;
    id<MTLLibrary> shader_lib_ = nil;
    std::unordered_map<uint32_t, id<MTLSamplerState>> sampler_cache_;
    std::unordered_map<uint32_t, id<MTLDepthStencilState>> depth_stencil_cache_;
    __weak MTKView *mtk_view_ = nil;
    id<MTKViewDelegate> delegate_ = nil;

    mutable std::mutex mu_;
    uint32_t virtual_width_ = 640;
    uint32_t virtual_height_ = 480;

    TextureHandle next_tex_handle_ = 1;
    std::unordered_map<TextureHandle, id<MTLTexture>> textures_;
    id<MTLTexture> gdi_fb_texture_ = nil;
    bool has_gdi_fb_ = false;

    uint32_t pending_clear_flags_ = 0;
    uint32_t pending_clear_argb_ = 0xFF000000U;
    float pending_clear_z_ = 1.0f;
    std::vector<MetalRenderOp> staging_ops_;
    std::vector<MetalRenderOp> ready_ops_;
    uint32_t ready_clear_flags_ = 0;
    uint32_t ready_clear_argb_ = 0xFF000000U;
    float ready_clear_z_ = 1.0f;

    RenderFrameStats last_frame_stats_{};
    uint32_t last_render_pass_count_ = 1;
    uint32_t last_encoder_count_ = 1;
    uint32_t last_drawable_width_ = 0;
    uint32_t last_drawable_height_ = 0;
    bool last_depth_attached_ = false;

    std::unordered_map<uint64_t, id<MTLRenderPipelineState>> pso_cache_;
};

}  // namespace aetherwin
