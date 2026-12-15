#pragma once

#import <MetalKit/MetalKit.h>

#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"
#include "aetherwin/render_opt.hpp"

namespace aetherwin {

class MetalRenderBackend : public IRenderBackend {
public:
    static constexpr uint32_t kMaxInflightFrames = RingBumpAllocator::kDefaultSlots;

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
    void SubmitDrawCommand(D3DDrawCommand&& cmd) override;
    void EndFrameAndPresent() override;
    RenderFrameStats GetLastFrameStats() const override;

private:
    struct MetalRenderOp {
        bool is_clear = false;
        D3DDrawCommand draw{};
        D3DClearCommand clear{};
    };

    struct FrameOps {
        std::vector<MetalRenderOp> ops;
        uint32_t clear_flags = 0;
        uint32_t clear_argb = 0xFF000000U;
        float clear_z = 1.0f;
        uint32_t pre_batch_draws = 0;
        uint32_t total_verts = 0;
    };

    void EnsurePendingFrameLocked();
    void SubmitDrawCommandImpl(D3DDrawCommand&& cmd);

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

    dispatch_semaphore_t inflight_sem_ = nil;
    id<MTLBuffer> ring_buffers_[kMaxInflightFrames] = {nil, nil, nil};
    RingBumpAllocator ring_alloc_{4 * 1024 * 1024};
    uint32_t current_ring_slot_ = 0;

    mutable std::mutex mu_;
    uint32_t virtual_width_ = 640;
    uint32_t virtual_height_ = 480;

    TextureHandle next_tex_handle_ = 1;
    std::unordered_map<TextureHandle, id<MTLTexture>> textures_;
    uint64_t textures_version_ = 0;
    uint64_t render_textures_version_ = 0;
    std::unordered_map<TextureHandle, id<MTLTexture>> render_tex_snapshot_;
    id<MTLTexture> gdi_fb_texture_ = nil;
    bool has_gdi_fb_ = false;

    std::shared_ptr<FrameOps> pending_frame_;
    std::shared_ptr<FrameOps> ready_frame_;
    std::shared_ptr<FrameOps> recycle_frame_;

    RenderFrameStats last_frame_stats_{};
    uint32_t last_render_pass_count_ = 1;
    uint32_t last_encoder_count_ = 1;
    uint32_t last_drawable_width_ = 0;
    uint32_t last_drawable_height_ = 0;
    bool last_depth_attached_ = false;
    uint32_t last_pso_switches_ = 0;
    uint32_t last_buf_allocs_ = 0;
    uint64_t last_metal_encode_us_ = 0;
    uint64_t last_present_wait_us_ = 0;

    std::unordered_map<uint64_t, id<MTLRenderPipelineState>> pso_cache_;
};

}  // namespace aetherwin
