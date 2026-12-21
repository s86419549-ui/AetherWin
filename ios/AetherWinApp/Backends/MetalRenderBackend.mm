#import "MetalRenderBackend.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

@interface AetherWinMTKDelegate : NSObject <MTKViewDelegate>
@property (nonatomic, assign) aetherwin::MetalRenderBackend *backend;
@end

@implementation AetherWinMTKDelegate
- (void)mtkView:(MTKView *)view drawableSizeWillChange:(CGSize)size {
    (void)view;
    (void)size;
}

- (void)drawInMTKView:(MTKView *)view {
    if (_backend) {
        _backend->RenderToMTKView(view);
    }
}
@end

namespace aetherwin {

namespace {

struct alignas(16) FrameUniforms {
    float mvp[16];
    float mv[16];
    float texMat0[16];
    float viewport[4];
    float fogColor[4];
    float fogParams[4];
    float extraParams[4];
    float textureFactor[4];
    float fogExtra[4];
    uint32_t tssColor[4];
    uint32_t tssAlpha[4];
};
static_assert(sizeof(FrameUniforms) == 320, "FrameUniforms layout mismatch with Shaders.metal");

void SetIdentityMatrix(float m[16]) {
    std::memset(m, 0, sizeof(float) * 16);
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

MTLSamplerAddressMode ToMtlAddressMode(uint32_t d3d_addr) {
    switch (d3d_addr) {
        case 2: return MTLSamplerAddressModeMirrorRepeat;
        case 3: return MTLSamplerAddressModeClampToEdge;
        default: return MTLSamplerAddressModeRepeat;  // D3DTADDRESS_WRAP = 1
    }
}

MTLBlendFactor ToMtlBlendFactor(uint32_t d3d_blend, MTLBlendFactor fallback) {
    switch (d3d_blend) {
        case 1: return MTLBlendFactorZero;
        case 2: return MTLBlendFactorOne;
        case 3: return MTLBlendFactorSourceColor;
        case 4: return MTLBlendFactorOneMinusSourceColor;
        case 5: return MTLBlendFactorSourceAlpha;
        case 6: return MTLBlendFactorOneMinusSourceAlpha;
        case 7: return MTLBlendFactorDestinationAlpha;
        case 8: return MTLBlendFactorOneMinusDestinationAlpha;
        case 9: return MTLBlendFactorDestinationColor;
        case 10: return MTLBlendFactorOneMinusDestinationColor;
        case 11: return MTLBlendFactorSourceAlphaSaturated;
        default: return fallback;
    }
}

MTLBlendOperation ToMtlBlendOp(uint32_t d3d_op) {
    switch (d3d_op) {
        case 2: return MTLBlendOperationSubtract;
        case 3: return MTLBlendOperationReverseSubtract;
        case 4: return MTLBlendOperationMin;
        case 5: return MTLBlendOperationMax;
        default: return MTLBlendOperationAdd;
    }
}

MTLCompareFunction ToMtlCompareFunction(uint32_t d3d_cmp) {
    switch (d3d_cmp) {
        case 1: return MTLCompareFunctionNever;
        case 2: return MTLCompareFunctionLess;
        case 3: return MTLCompareFunctionEqual;
        case 4: return MTLCompareFunctionLessEqual;
        case 5: return MTLCompareFunctionGreater;
        case 6: return MTLCompareFunctionNotEqual;
        case 7: return MTLCompareFunctionGreaterEqual;
        case 8: return MTLCompareFunctionAlways;
        default: return MTLCompareFunctionLessEqual;
    }
}

MTLCullMode ToMtlCullMode(uint32_t d3d_cull) {
    switch (d3d_cull) {
        case 1: return MTLCullModeNone;   // D3DCULL_NONE
        case 2: return MTLCullModeFront;  // D3DCULL_CW
        case 3: return MTLCullModeBack;   // D3DCULL_CCW
        default: return MTLCullModeBack;
    }
}

MTLPrimitiveType ToMtlPrimitive(D3DPrimitiveKind kind) {
    switch (kind) {
        case D3DPrimitiveKind::PointList: return MTLPrimitiveTypePoint;
        case D3DPrimitiveKind::LineList: return MTLPrimitiveTypeLine;
        case D3DPrimitiveKind::LineStrip: return MTLPrimitiveTypeLineStrip;
        case D3DPrimitiveKind::TriangleStrip: return MTLPrimitiveTypeTriangleStrip;
        default: return MTLPrimitiveTypeTriangle;
    }
}

MTLScissorRect MakeScaledScissorRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                     uint32_t bbw, uint32_t bbh,
                                     NSUInteger draw_w_px, NSUInteger draw_h_px) {
    const double drawableW = static_cast<double>(draw_w_px);
    const double drawableH = static_cast<double>(draw_h_px);
    double sx_d = (static_cast<double>(x) / bbw) * drawableW;
    double sy_d = (static_cast<double>(y) / bbh) * drawableH;
    double sw_d = (static_cast<double>(std::max<uint32_t>(1, w)) / bbw) * drawableW;
    double sh_d = (static_cast<double>(std::max<uint32_t>(1, h)) / bbh) * drawableH;
    NSUInteger sx = static_cast<NSUInteger>(std::clamp(sx_d, 0.0, static_cast<double>(draw_w_px - 1)));
    NSUInteger sy = static_cast<NSUInteger>(std::clamp(sy_d, 0.0, static_cast<double>(draw_h_px - 1)));
    NSUInteger sw = static_cast<NSUInteger>(std::max(1.0, std::min(sw_d, drawableW - sx)));
    NSUInteger sh = static_cast<NSUInteger>(std::max(1.0, std::min(sh_d, drawableH - sy)));
    return MTLScissorRect{sx, sy, sw, sh};
}

inline bool ViewportEqual(const MTLViewport& a, const MTLViewport& b) noexcept {
    return a.originX == b.originX && a.originY == b.originY &&
           a.width == b.width && a.height == b.height &&
           a.znear == b.znear && a.zfar == b.zfar;
}

inline bool ScissorEqual(const MTLScissorRect& a, const MTLScissorRect& b) noexcept {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

}  // namespace

MetalRenderBackend::MetalRenderBackend() {
    inflight_sem_ = dispatch_semaphore_create(kMaxInflightFrames);
    device_ = MTLCreateSystemDefaultDevice();
    if (device_) {
        command_queue_ = [device_ newCommandQueue];
        shader_lib_ = [device_ newDefaultLibrary];
        for (uint32_t i = 0; i < kMaxInflightFrames; ++i) {
            ring_buffers_[i] = [device_ newBufferWithLength:ring_alloc_.SlotCapacity(i)
                                                    options:MTLResourceStorageModeShared];
        }
    }
}

MetalRenderBackend::~MetalRenderBackend() {
    if (mtk_view_) {
        mtk_view_.paused = YES;
        mtk_view_.delegate = nil;
    }
    if (inflight_sem_) {
        // Wait for all in-flight command buffers to signal before releasing semaphore
        uint32_t acquired = 0;
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC);
        for (uint32_t i = 0; i < kMaxInflightFrames; ++i) {
            if (dispatch_semaphore_wait(inflight_sem_, deadline) == 0) {
                ++acquired;
            }
        }
        for (uint32_t i = 0; i < acquired; ++i) {
            dispatch_semaphore_signal(inflight_sem_);
        }
        inflight_sem_ = nil;
    }
    std::lock_guard<std::mutex> lock(mu_);
    for (uint32_t i = 0; i < kMaxInflightFrames; ++i) {
        ring_buffers_[i] = nil;
    }
    textures_.clear();
    render_tex_snapshot_.clear();
    pso_cache_.clear();
    sampler_cache_.clear();
    depth_stencil_cache_.clear();
    depth_tex_cache_.clear();
    offscreen_backbuffer_tex_ = nil;
    stretch_scratch_tex_ = nil;
    gdi_fb_texture_ = nil;
    last_rendered_frame_seq_ = 0;
    delegate_ = nil;
}

void MetalRenderBackend::AttachMTKView(MTKView *view) {
    mtk_view_ = view;
    if (!view) return;
    if (!device_) {
        device_ = MTLCreateSystemDefaultDevice();
        if (device_) {
            if (!command_queue_) command_queue_ = [device_ newCommandQueue];
            if (!shader_lib_) shader_lib_ = [device_ newDefaultLibrary];
            for (uint32_t i = 0; i < kMaxInflightFrames; ++i) {
                if (!ring_buffers_[i]) {
                    ring_buffers_[i] = [device_ newBufferWithLength:ring_alloc_.SlotCapacity(i)
                                                            options:MTLResourceStorageModeShared];
                }
            }
        }
    }
    view.device = device_;
    view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    view.depthStencilPixelFormat = MTLPixelFormatDepth32Float;
    view.clearDepth = 1.0;
    view.framebufferOnly = YES;
    CGFloat native_scale = [UIScreen mainScreen].scale;
    view.contentScaleFactor = std::min<CGFloat>(native_scale > 0.0 ? native_scale : 2.0, 2.0);
    view.preferredFramesPerSecond = 60;
    view.enableSetNeedsDisplay = NO;
    view.paused = NO;

    AetherWinMTKDelegate *del = [[AetherWinMTKDelegate alloc] init];
    del.backend = this;
    delegate_ = del;
    view.delegate = del;
}

bool MetalRenderBackend::Init(uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(mu_);
    virtual_width_ = std::max<uint32_t>(1, width);
    virtual_height_ = std::max<uint32_t>(1, height);
    offscreen_backbuffer_tex_ = nil;
    last_rendered_frame_seq_ = 0;
    return device_ != nil;
}

void MetalRenderBackend::PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!device_ || !rgba || width == 0 || height == 0) return;
    std::lock_guard<std::mutex> lock(mu_);
    virtual_width_ = width;
    virtual_height_ = height;

    if (!gdi_fb_texture_ || gdi_fb_texture_.width != width || gdi_fb_texture_.height != height) {
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                        width:width
                                                                                       height:height
                                                                                    mipmapped:NO];
        desc.usage = MTLTextureUsageShaderRead;
        gdi_fb_texture_ = [device_ newTextureWithDescriptor:desc];
    }
    MTLRegion region = MTLRegionMake2D(0, 0, width, height);
    [gdi_fb_texture_ replaceRegion:region mipmapLevel:0 withBytes:rgba bytesPerRow:width * 4];
    has_gdi_fb_ = true;
}

TextureHandle MetalRenderBackend::CreateTexture(uint32_t width, uint32_t height) {
    if (!device_) return 0;
    std::lock_guard<std::mutex> lock(mu_);
    const uint32_t w = std::max<uint32_t>(1, width);
    const uint32_t h = std::max<uint32_t>(1, height);
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                    width:w
                                                                                   height:h
                                                                                mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    id<MTLTexture> tex = [device_ newTextureWithDescriptor:desc];
    if (tex) {
        std::vector<uint8_t> zeros(static_cast<size_t>(w) * h * 4, 0);
        MTLRegion region = MTLRegionMake2D(0, 0, w, h);
        [tex replaceRegion:region mipmapLevel:0 withBytes:zeros.data() bytesPerRow:w * 4];
    }
    TextureHandle hnd = next_tex_handle_++;
    textures_[hnd] = tex;
    ++textures_version_;
    return hnd;
}

void MetalRenderBackend::UpdateTexture(TextureHandle handle, const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!rgba || width == 0 || height == 0) return;
    std::lock_guard<std::mutex> lock(mu_);
    auto it = textures_.find(handle);
    if (it == textures_.end() || !it->second) return;
    MTLRegion region = MTLRegionMake2D(0, 0, width, height);
    [it->second replaceRegion:region mipmapLevel:0 withBytes:rgba bytesPerRow:width * 4];
}

void MetalRenderBackend::DestroyTexture(TextureHandle handle) {
    std::lock_guard<std::mutex> lock(mu_);
    textures_.erase(handle);
    ++textures_version_;
}

void MetalRenderBackend::EnsurePendingFrameLocked() {
    if (pending_frame_) return;
    if (recycle_frame_ && recycle_frame_.use_count() == 1) {
        pending_frame_ = std::move(recycle_frame_);
        pending_frame_->ops.clear();
        pending_frame_->clear_flags = 0;
        pending_frame_->clear_argb = 0xFF000000U;
        pending_frame_->clear_z = 1.0f;
        pending_frame_->pre_batch_draws = 0;
        pending_frame_->total_verts = 0;
    } else {
        pending_frame_ = std::make_shared<FrameOps>();
        pending_frame_->ops.reserve(128);
    }
}

void MetalRenderBackend::BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();
    if (pending_frame_->ops.empty()) {
        pending_frame_->clear_flags |= clear_flags;
        if ((clear_flags & 1U) != 0) {
            pending_frame_->clear_argb = clear_argb;
        }
        if ((clear_flags & 2U) != 0) {
            pending_frame_->clear_z = std::clamp(clear_z, 0.0f, 1.0f);
        }
    }
}

void MetalRenderBackend::SubmitClear(const D3DClearCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();
    MetalRenderOp op;
    op.kind = OpKind::Clear;
    op.clear = cmd;
    pending_frame_->ops.push_back(std::move(op));
}

void MetalRenderBackend::SubmitSetRenderTarget(const D3DSetRenderTargetCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();
    MetalRenderOp op;
    op.kind = OpKind::SetRenderTarget;
    op.set_rt = cmd;
    pending_frame_->ops.push_back(std::move(op));
}

void MetalRenderBackend::SubmitStretchRect(const D3DStretchRectCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();
    MetalRenderOp op;
    op.kind = OpKind::StretchRect;
    op.stretch_rect = cmd;
    pending_frame_->ops.push_back(std::move(op));
}

void MetalRenderBackend::SubmitDrawCommandImpl(D3DDrawCommand&& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();
    ++pending_frame_->pre_batch_draws;
    pending_frame_->total_verts += static_cast<uint32_t>(cmd.vertices.size());

    auto& ops = pending_frame_->ops;
    if (!ops.empty() && ops.back().kind == OpKind::Draw) {
        if (TryAppendBatchedDraw(ops.back().draw, cmd)) {
            return;
        }
    }

    MetalRenderOp op;
    op.kind = OpKind::Draw;
    op.draw = std::move(cmd);
    ops.push_back(std::move(op));
}

void MetalRenderBackend::SubmitDrawCommand(const D3DDrawCommand& cmd) {
    D3DDrawCommand copy = cmd;
    SubmitDrawCommandImpl(std::move(copy));
}

void MetalRenderBackend::SubmitDrawCommand(D3DDrawCommand&& cmd) {
    SubmitDrawCommandImpl(std::move(cmd));
}

void MetalRenderBackend::EndFrameAndPresent() {
    std::lock_guard<std::mutex> lock(mu_);
    EnsurePendingFrameLocked();

    uint32_t clear_ops = 0;
    uint32_t draw_ops = 0;
    for (const auto& op : pending_frame_->ops) {
        if (op.kind == OpKind::Clear) ++clear_ops;
        else if (op.kind == OpKind::Draw) ++draw_ops;
    }

    if (ready_frame_ && ready_frame_.use_count() == 1 && !recycle_frame_) {
        recycle_frame_ = std::move(ready_frame_);
    } else if (!recycle_frame_ && ready_frame_ && ready_frame_.use_count() == 1) {
        recycle_frame_ = ready_frame_;
    }

    const uint32_t pre_batch_draws = pending_frame_->pre_batch_draws;
    const uint32_t total_verts = pending_frame_->total_verts;
    pending_frame_->frame_seq = next_frame_seq_++;
    ready_frame_ = std::move(pending_frame_);
    has_gdi_fb_ = false;

    last_frame_stats_.render_pass_count = last_render_pass_count_;
    last_frame_stats_.encoder_count = last_encoder_count_;
    last_frame_stats_.clear_op_count = clear_ops;
    last_frame_stats_.draw_op_count = draw_ops;
    last_frame_stats_.pre_batch_draw_count = pre_batch_draws;
    last_frame_stats_.vertex_count = total_verts;
    last_frame_stats_.pso_switch_count = last_pso_switches_;
    last_frame_stats_.buf_alloc_count = last_buf_allocs_;
    last_frame_stats_.metal_encode_us = last_metal_encode_us_;
    last_frame_stats_.present_wait_us = last_present_wait_us_;
    last_frame_stats_.drawable_width = last_drawable_width_;
    last_frame_stats_.drawable_height = last_drawable_height_;
    last_frame_stats_.depth_attached = last_depth_attached_;
    last_frame_stats_.active_texture_count = static_cast<uint32_t>(textures_.size());
    uint32_t active_bufs = 0;
    for (uint32_t i = 0; i < kMaxInflightFrames; ++i) {
        if (ring_buffers_[i] != nil) ++active_bufs;
    }
    last_frame_stats_.active_metal_buffer_count = active_bufs;
}

RenderFrameStats MetalRenderBackend::GetLastFrameStats() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_frame_stats_;
}

id<MTLSamplerState> MetalRenderBackend::GetOrCreateSampler(uint32_t addr_u, uint32_t addr_v) {
    const uint32_t key = MakeSamplerCacheKey(addr_u, addr_v);
    auto it = sampler_cache_.find(key);
    if (it != sampler_cache_.end()) return it->second;
    if (!device_) return nil;
    MTLSamplerDescriptor *sd = [[MTLSamplerDescriptor alloc] init];
    sd.minFilter = MTLSamplerMinMagFilterLinear;
    sd.magFilter = MTLSamplerMinMagFilterLinear;
    sd.sAddressMode = ToMtlAddressMode(addr_u);
    sd.tAddressMode = ToMtlAddressMode(addr_v);
    id<MTLSamplerState> s = [device_ newSamplerStateWithDescriptor:sd];
    if (s) sampler_cache_[key] = s;
    return s;
}

id<MTLTexture> MetalRenderBackend::GetOrCreateDepthTexture(uint32_t width, uint32_t height, bool& out_created) {
    out_created = false;
    const uint32_t w = std::max<uint32_t>(1, width);
    const uint32_t h = std::max<uint32_t>(1, height);
    const uint64_t key = (static_cast<uint64_t>(w) << 32) | static_cast<uint64_t>(h);
    auto it = depth_tex_cache_.find(key);
    if (it != depth_tex_cache_.end() && it->second) return it->second;
    if (!device_) return nil;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                    width:w
                                                                                   height:h
                                                                                mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget;
    desc.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tex = [device_ newTextureWithDescriptor:desc];
    if (tex) {
        depth_tex_cache_[key] = tex;
        out_created = true;
    }
    return tex;
}

id<MTLTexture> MetalRenderBackend::EnsureOffscreenBackbuffer(
    uint32_t width, uint32_t height, MTLPixelFormat fmt, bool& out_created) {
    out_created = false;
    const uint32_t w = std::max<uint32_t>(1, width);
    const uint32_t h = std::max<uint32_t>(1, height);
    if (offscreen_backbuffer_tex_ &&
        offscreen_backbuffer_tex_.width == w &&
        offscreen_backbuffer_tex_.height == h &&
        offscreen_backbuffer_tex_.pixelFormat == fmt) {
        return offscreen_backbuffer_tex_;
    }
    if (!device_) return nil;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                                                    width:w
                                                                                   height:h
                                                                                mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    desc.storageMode = MTLStorageModePrivate;
    offscreen_backbuffer_tex_ = [device_ newTextureWithDescriptor:desc];
    out_created = (offscreen_backbuffer_tex_ != nil);
    return offscreen_backbuffer_tex_;
}

id<MTLTexture> MetalRenderBackend::EnsureStretchScratch(uint32_t width, uint32_t height, MTLPixelFormat fmt) {
    const uint32_t w = std::max<uint32_t>(1, width);
    const uint32_t h = std::max<uint32_t>(1, height);
    if (stretch_scratch_tex_ &&
        stretch_scratch_tex_.width == w &&
        stretch_scratch_tex_.height == h &&
        stretch_scratch_tex_.pixelFormat == fmt) {
        return stretch_scratch_tex_;
    }
    if (!device_) return nil;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                                                    width:w
                                                                                   height:h
                                                                                mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    stretch_scratch_tex_ = [device_ newTextureWithDescriptor:desc];
    return stretch_scratch_tex_;
}

id<MTLDepthStencilState> MetalRenderBackend::GetOrCreateDepthStencilState(
    bool z_enable, bool z_write_enable, uint32_t z_func) {
    const uint32_t key = MakeDepthStencilCacheKey(z_enable, z_write_enable, z_func);
    auto it = depth_stencil_cache_.find(key);
    if (it != depth_stencil_cache_.end()) return it->second;
    if (!device_) return nil;

    MTLDepthStencilDescriptor *dsd = [[MTLDepthStencilDescriptor alloc] init];
    if (!z_enable) {
        dsd.depthCompareFunction = MTLCompareFunctionAlways;
        dsd.depthWriteEnabled = NO;
    } else {
        dsd.depthCompareFunction = ToMtlCompareFunction(z_func);
        dsd.depthWriteEnabled = z_write_enable ? YES : NO;
    }
    id<MTLDepthStencilState> ds = [device_ newDepthStencilStateWithDescriptor:dsd];
    if (ds) depth_stencil_cache_[key] = ds;
    return ds;
}

id<MTLRenderPipelineState> MetalRenderBackend::GetOrCreatePipeline(
    bool is_2d_rhw, bool textured, bool alpha_blend, uint32_t src_blend, uint32_t dst_blend,
    uint32_t blend_op, bool color_write_enable, MTLPixelFormat color_fmt, MTLPixelFormat depth_fmt) {
    uint64_t key = (is_2d_rhw ? 1ULL : 0ULL) | ((textured ? 1ULL : 0ULL) << 1) |
                   ((alpha_blend ? 1ULL : 0ULL) << 2) |
                   ((color_write_enable ? 1ULL : 0ULL) << 3) |
                   ((static_cast<uint64_t>(src_blend) & 0xFU) << 4) |
                   ((static_cast<uint64_t>(dst_blend) & 0xFU) << 8) |
                   ((static_cast<uint64_t>(blend_op) & 0x7U) << 12) |
                   ((static_cast<uint64_t>(color_fmt) & 0xFFFFULL) << 16) |
                   ((static_cast<uint64_t>(depth_fmt) & 0xFFFFULL) << 32);
    auto it = pso_cache_.find(key);
    if (it != pso_cache_.end()) return it->second;
    if (!device_ || !shader_lib_) return nil;

    id<MTLFunction> vs = [shader_lib_ newFunctionWithName:(is_2d_rhw ? @"vs_2d_rhw" : @"vs_3d_mvp")];
    id<MTLFunction> fs = [shader_lib_ newFunctionWithName:(textured ? @"fs_textured" : @"fs_untextured")];
    if (!vs || !fs) return nil;

    MTLVertexDescriptor *vd = [[MTLVertexDescriptor alloc] init];
    vd.attributes[0].format = MTLVertexFormatFloat4;
    vd.attributes[0].offset = offsetof(MetalVertex, pos);
    vd.attributes[0].bufferIndex = 0;

    vd.attributes[1].format = MTLVertexFormatFloat4;
    vd.attributes[1].offset = offsetof(MetalVertex, color);
    vd.attributes[1].bufferIndex = 0;

    vd.attributes[2].format = MTLVertexFormatFloat2;
    vd.attributes[2].offset = offsetof(MetalVertex, uv);
    vd.attributes[2].bufferIndex = 0;

    vd.layouts[0].stride = sizeof(MetalVertex);

    MTLRenderPipelineDescriptor *pd = [[MTLRenderPipelineDescriptor alloc] init];
    pd.vertexFunction = vs;
    pd.fragmentFunction = fs;
    pd.vertexDescriptor = vd;
    pd.colorAttachments[0].pixelFormat = color_fmt;
    pd.depthAttachmentPixelFormat = depth_fmt;

    MTLRenderPipelineColorAttachmentDescriptor *att = pd.colorAttachments[0];
    att.writeMask = color_write_enable ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
    if (!alpha_blend) {
        att.blendingEnabled = NO;
    } else {
        att.blendingEnabled = YES;
        MTLBlendOperation op = ToMtlBlendOp(blend_op);
        att.rgbBlendOperation = op;
        att.alphaBlendOperation = op;
        att.sourceRGBBlendFactor = ToMtlBlendFactor(src_blend, MTLBlendFactorSourceAlpha);
        att.destinationRGBBlendFactor = ToMtlBlendFactor(dst_blend, MTLBlendFactorOneMinusSourceAlpha);
        att.sourceAlphaBlendFactor = ToMtlBlendFactor(src_blend, MTLBlendFactorOne);
        att.destinationAlphaBlendFactor = ToMtlBlendFactor(dst_blend, MTLBlendFactorOneMinusSourceAlpha);
    }

    NSError *err = nil;
    id<MTLRenderPipelineState> pso = [device_ newRenderPipelineStateWithDescriptor:pd error:&err];
    if (pso) pso_cache_[key] = pso;
    return pso;
}

void MetalRenderBackend::RenderToMTKView(MTKView *view) {
    if (!device_ || !command_queue_ || !view) return;
    @autoreleasepool {

    const auto t_wait0 = std::chrono::steady_clock::now();
    if (inflight_sem_) {
        dispatch_semaphore_wait(inflight_sem_, DISPATCH_TIME_FOREVER);
    }
    bool handoff_to_gpu = false;
    struct SemGuard {
        dispatch_semaphore_t sem;
        bool& handoff;
        ~SemGuard() {
            if (sem && !handoff) {
                dispatch_semaphore_signal(sem);
            }
        }
    } sem_guard{inflight_sem_, handoff_to_gpu};

    MTLRenderPassDescriptor *rpd = view.currentRenderPassDescriptor;
    id<CAMetalDrawable> drawable = view.currentDrawable;
    if (!rpd || !drawable) return;

    const auto t_enc0 = std::chrono::steady_clock::now();
    const uint64_t wait_us = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(t_enc0 - t_wait0).count());

    std::shared_ptr<FrameOps> frame;
    id<MTLTexture> gdi_tex = nil;
    bool use_gdi = false;
    uint32_t vw = 640, vh = 480;
    uint64_t prev_rendered_seq = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        frame = ready_frame_;
        gdi_tex = gdi_fb_texture_;
        use_gdi = has_gdi_fb_ && gdi_tex != nil;
        vw = virtual_width_;
        vh = virtual_height_;
        prev_rendered_seq = last_rendered_frame_seq_;
        if (render_textures_version_ != textures_version_) {
            render_tex_snapshot_ = textures_;
            render_textures_version_ = textures_version_;
        }
    }

    const uint32_t clear_argb = frame ? frame->clear_argb : 0xFF000000U;
    const float clear_z = frame ? frame->clear_z : 1.0f;

    float cr = ((clear_argb >> 16) & 0xFFU) / 255.0f;
    float cg = ((clear_argb >> 8) & 0xFFU) / 255.0f;
    float cb = (clear_argb & 0xFFU) / 255.0f;
    float ca = ((clear_argb >> 24) & 0xFFU) / 255.0f;
    rpd.colorAttachments[0].clearColor = MTLClearColorMake(cr, cg, cb, ca);
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;

    MTLPixelFormat drawable_depth_fmt = MTLPixelFormatInvalid;
    if (rpd.depthAttachment.texture != nil) {
        drawable_depth_fmt = rpd.depthAttachment.texture.pixelFormat;
        rpd.depthAttachment.clearDepth = std::clamp<double>(clear_z, 0.0, 1.0);
        rpd.depthAttachment.loadAction = MTLLoadActionClear;
        rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
    }

    bool uses_offscreen_ops = false;
    if (!use_gdi && frame) {
        for (const auto& op : frame->ops) {
            if (op.kind == OpKind::SetRenderTarget || op.kind == OpKind::StretchRect) {
                uses_offscreen_ops = true;
                break;
            }
        }
    }

    id<MTLCommandBuffer> cb_mtl = [command_queue_ commandBuffer];
    if (!cb_mtl) return;

    const NSUInteger draw_w_px = std::max<NSUInteger>(1, drawable.texture.width);
    const NSUInteger draw_h_px = std::max<NSUInteger>(1, drawable.texture.height);

    bool bb_created = false;
    id<MTLTexture> offscreen_bb_tex = nil;
    if (!use_gdi) {
        offscreen_bb_tex = EnsureOffscreenBackbuffer(
            static_cast<uint32_t>(draw_w_px),
            static_cast<uint32_t>(draw_h_px),
            view.colorPixelFormat,
            bb_created);
    }
    const bool use_persistent_bb = (!use_gdi && offscreen_bb_tex != nil);
    const bool frame_is_new = (frame != nullptr && frame->frame_seq != prev_rendered_seq);
    const bool need_render_ops = (frame != nullptr && (bb_created || frame_is_new));
    uint64_t new_rendered_seq = prev_rendered_seq;

    id<MTLRenderCommandEncoder> enc = nil;
    uint32_t pass_count = 0;
    uint32_t encoder_count = 0;
    TextureHandle cur_rt = 0;
    TextureHandle desired_rt = 0;
    bool bb_pass_started = false;
    NSUInteger cur_rt_w = draw_w_px;
    NSUInteger cur_rt_h = draw_h_px;
    MTLPixelFormat cur_color_fmt = view.colorPixelFormat;
    MTLPixelFormat cur_depth_fmt = drawable_depth_fmt;

    id<MTLBuffer> bound_ring_buf = nil;
    id<MTLRenderPipelineState> bound_pso = nil;
    id<MTLDepthStencilState> bound_ds = nil;
    MTLCullMode bound_cull = static_cast<MTLCullMode>(99);
    id<MTLTexture> bound_tex = nil;
    id<MTLSamplerState> bound_sampler = nil;
    bool vp_set = false;
    MTLViewport bound_vp{};
    bool sc_set = false;
    MTLScissorRect bound_sc{};
    uint32_t pso_switches = 0;

    auto reset_encoder_state = [&]() {
        bound_ring_buf = nil;
        bound_pso = nil;
        bound_ds = nil;
        bound_cull = static_cast<MTLCullMode>(99);
        bound_tex = nil;
        bound_sampler = nil;
        vp_set = false;
        sc_set = false;
        if (enc) {
            [enc setFrontFacingWinding:MTLWindingClockwise];
        }
    };

    auto end_active_encoder = [&]() {
        if (enc) {
            [enc endEncoding];
            enc = nil;
        }
    };

    auto begin_pass = [&](TextureHandle target) -> bool {
        if (enc && cur_rt == target) {
            return true;
        }
        end_active_encoder();

        MTLRenderPassDescriptor *pd = nil;
        if (target == 0) {
            if (use_persistent_bb) {
                pd = [MTLRenderPassDescriptor renderPassDescriptor];
                pd.colorAttachments[0].texture = offscreen_bb_tex;
                pd.colorAttachments[0].clearColor = MTLClearColorMake(cr, cg, cb, ca);
                const bool do_clear_color = bb_created || (!bb_pass_started && frame && ((frame->clear_flags & 1U) != 0));
                pd.colorAttachments[0].loadAction = do_clear_color ? MTLLoadActionClear : MTLLoadActionLoad;
                pd.colorAttachments[0].storeAction = MTLStoreActionStore;
                bool d_created = false;
                id<MTLTexture> dtex = GetOrCreateDepthTexture(
                    static_cast<uint32_t>(offscreen_bb_tex.width),
                    static_cast<uint32_t>(offscreen_bb_tex.height), d_created);
                if (dtex) {
                    pd.depthAttachment.texture = dtex;
                    pd.depthAttachment.clearDepth = std::clamp<double>(clear_z, 0.0, 1.0);
                    const bool do_clear_depth = d_created || bb_created || (!bb_pass_started && frame && ((frame->clear_flags & 2U) != 0));
                    pd.depthAttachment.loadAction = do_clear_depth ? MTLLoadActionClear : MTLLoadActionLoad;
                    pd.depthAttachment.storeAction = MTLStoreActionStore;
                }
                cur_rt_w = offscreen_bb_tex.width;
                cur_rt_h = offscreen_bb_tex.height;
                cur_color_fmt = offscreen_bb_tex.pixelFormat;
                cur_depth_fmt = dtex ? dtex.pixelFormat : MTLPixelFormatInvalid;
            } else {
                pd = rpd;
                pd.colorAttachments[0].loadAction = bb_pass_started ? MTLLoadActionLoad : MTLLoadActionClear;
                pd.colorAttachments[0].storeAction = MTLStoreActionStore;
                if (pd.depthAttachment.texture != nil) {
                    pd.depthAttachment.loadAction = bb_pass_started ? MTLLoadActionLoad : MTLLoadActionClear;
                    pd.depthAttachment.storeAction = uses_offscreen_ops ? MTLStoreActionStore : MTLStoreActionDontCare;
                }
                cur_rt_w = draw_w_px;
                cur_rt_h = draw_h_px;
                cur_color_fmt = view.colorPixelFormat;
                cur_depth_fmt = drawable_depth_fmt;
            }
            bb_pass_started = true;
        } else {
            auto it = render_tex_snapshot_.find(target);
            if (it == render_tex_snapshot_.end() || !it->second) {
                return false;
            }
            id<MTLTexture> rt_tex = it->second;
            pd = [MTLRenderPassDescriptor renderPassDescriptor];
            pd.colorAttachments[0].texture = rt_tex;
            pd.colorAttachments[0].loadAction = MTLLoadActionLoad;
            pd.colorAttachments[0].storeAction = MTLStoreActionStore;
            bool d_created = false;
            id<MTLTexture> dtex = GetOrCreateDepthTexture(
                static_cast<uint32_t>(rt_tex.width),
                static_cast<uint32_t>(rt_tex.height), d_created);
            if (dtex) {
                pd.depthAttachment.texture = dtex;
                pd.depthAttachment.clearDepth = 1.0;
                pd.depthAttachment.loadAction = d_created ? MTLLoadActionClear : MTLLoadActionLoad;
                pd.depthAttachment.storeAction = MTLStoreActionStore;
            }
            cur_rt_w = rt_tex.width;
            cur_rt_h = rt_tex.height;
            cur_color_fmt = rt_tex.pixelFormat;
            cur_depth_fmt = dtex ? dtex.pixelFormat : MTLPixelFormatInvalid;
        }

        enc = [cb_mtl renderCommandEncoderWithDescriptor:pd];
        if (!enc) return false;
        cur_rt = target;
        ++pass_count;
        ++encoder_count;
        reset_encoder_state();
        return true;
    };

    const uint32_t slot = current_ring_slot_;
    current_ring_slot_ = (current_ring_slot_ + 1) % kMaxInflightFrames;
    ring_alloc_.BeginFrame(slot);
    uint32_t frame_buf_allocs = 0;
    if (!ring_buffers_[slot]) {
        ring_buffers_[slot] = [device_ newBufferWithLength:ring_alloc_.SlotCapacity(slot)
                                                   options:MTLResourceStorageModeShared];
        ++frame_buf_allocs;
    }
    id<MTLBuffer> cur_ring = ring_buffers_[slot];
    NSMutableArray<id<MTLBuffer>> *retired_buffers = nil;

    auto ensure_ring_space = [&](size_t needed_bytes) {
        size_t new_cap = 0;
        if (ring_alloc_.Reserve(slot, needed_bytes, new_cap) || !cur_ring) {
            if (cur_ring) {
                if (!retired_buffers) retired_buffers = [NSMutableArray array];
                [retired_buffers addObject:cur_ring];
            }
            const size_t alloc_cap = new_cap ? new_cap : ring_alloc_.SlotCapacity(slot);
            cur_ring = [device_ newBufferWithLength:alloc_cap options:MTLResourceStorageModeShared];
            ring_buffers_[slot] = cur_ring;
            ++frame_buf_allocs;
            bound_ring_buf = nil;
        }
    };

    auto alloc_ring = [&](size_t bytes, size_t align, size_t& out_off) -> uint8_t* {
        auto res = ring_alloc_.Allocate(slot, bytes, align);
        if (res.grew || !cur_ring) {
            if (cur_ring) {
                if (!retired_buffers) retired_buffers = [NSMutableArray array];
                [retired_buffers addObject:cur_ring];
            }
            cur_ring = [device_ newBufferWithLength:res.new_capacity options:MTLResourceStorageModeShared];
            ring_buffers_[slot] = cur_ring;
            ++frame_buf_allocs;
            bound_ring_buf = nil;
        }
        out_off = res.offset;
        return cur_ring ? (static_cast<uint8_t*>(cur_ring.contents) + res.offset) : nullptr;
    };

    auto bind_vtx_uniform_offsets = [&](size_t vtx_off, size_t uni_off) {
        if (cur_ring != bound_ring_buf) {
            [enc setVertexBuffer:cur_ring offset:vtx_off atIndex:0];
            [enc setVertexBuffer:cur_ring offset:uni_off atIndex:1];
            [enc setFragmentBuffer:cur_ring offset:uni_off atIndex:1];
            bound_ring_buf = cur_ring;
        } else {
            [enc setVertexBufferOffset:vtx_off atIndex:0];
            [enc setVertexBufferOffset:uni_off atIndex:1];
            [enc setFragmentBufferOffset:uni_off atIndex:1];
        }
    };

    auto set_pso = [&](id<MTLRenderPipelineState> pso) {
        if (pso && pso != bound_pso) {
            [enc setRenderPipelineState:pso];
            bound_pso = pso;
            ++pso_switches;
        }
    };
    auto set_ds = [&](id<MTLDepthStencilState> ds) {
        if (ds && ds != bound_ds) {
            [enc setDepthStencilState:ds];
            bound_ds = ds;
        }
    };
    auto set_cull = [&](MTLCullMode cull) {
        if (cull != bound_cull) {
            [enc setCullMode:cull];
            bound_cull = cull;
        }
    };
    auto set_vp = [&](const MTLViewport& vp) {
        if (!vp_set || !ViewportEqual(vp, bound_vp)) {
            [enc setViewport:vp];
            bound_vp = vp;
            vp_set = true;
        }
    };
    auto set_sc = [&](const MTLScissorRect& sc) {
        if (!sc_set || !ScissorEqual(sc, bound_sc)) {
            [enc setScissorRect:sc];
            bound_sc = sc;
            sc_set = true;
        }
    };

    auto resolve_source_texture = [&](TextureHandle h) -> id<MTLTexture> {
        if (h == 0) return offscreen_bb_tex;
        auto it = render_tex_snapshot_.find(h);
        return (it != render_tex_snapshot_.end()) ? it->second : nil;
    };

    if (use_gdi) {
        if (begin_pass(0)) {
            const MTLScissorRect full_scissor = {0, 0, cur_rt_w, cur_rt_h};
            id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                true, true, false, 2, 1, 1, true, cur_color_fmt, cur_depth_fmt);
            if (pso) {
                set_vp((MTLViewport){0.0, 0.0, static_cast<double>(cur_rt_w), static_cast<double>(cur_rt_h), 0.0, 1.0});
                set_sc(full_scissor);
                set_cull(MTLCullModeNone);
                set_ds(GetOrCreateDepthStencilState(false, false, 8));
                set_pso(pso);
                MetalVertex quad[4] = {
                    {{0, 0, 0, 1}, {1, 1, 1, 1}, {0, 0}},
                    {{(float)vw, 0, 0, 1}, {1, 1, 1, 1}, {1, 0}},
                    {{0, (float)vh, 0, 1}, {1, 1, 1, 1}, {0, 1}},
                    {{(float)vw, (float)vh, 0, 1}, {1, 1, 1, 1}, {1, 1}},
                };
                FrameUniforms u{};
                SetIdentityMatrix(u.mvp);
                SetIdentityMatrix(u.mv);
                SetIdentityMatrix(u.texMat0);
                u.viewport[2] = (float)vw;
                u.viewport[3] = (float)vh;
                u.extraParams[2] = 1.0f;
                u.textureFactor[0] = u.textureFactor[1] = u.textureFactor[2] = u.textureFactor[3] = 1.0f;
                u.tssColor[0] = 4; u.tssColor[1] = 2; u.tssColor[2] = 0;
                u.tssAlpha[0] = 2; u.tssAlpha[1] = 2; u.tssAlpha[2] = 0;

                ensure_ring_space(sizeof(quad) + sizeof(u) + 512);
                size_t vtx_off = 0, uni_off = 0;
                if (uint8_t* vp = alloc_ring(sizeof(quad), 16, vtx_off)) {
                    std::memcpy(vp, quad, sizeof(quad));
                }
                if (uint8_t* up = alloc_ring(sizeof(u), 256, uni_off)) {
                    std::memcpy(up, &u, sizeof(u));
                }
                if (cur_ring) {
                    bind_vtx_uniform_offsets(vtx_off, uni_off);
                    [enc setFragmentTexture:gdi_tex atIndex:0];
                    [enc setFragmentSamplerState:GetOrCreateSampler(3, 3) atIndex:0];
                    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                }
            }
        }
    } else if (frame && need_render_ops) {
        if (bb_created && uses_offscreen_ops) {
            if (begin_pass(0)) {
                end_active_encoder();
            }
        } else if (!uses_offscreen_ops && (bb_created || !frame->ops.empty() || ((frame->clear_flags & 3U) != 0))) {
            begin_pass(0);
        }
        new_rendered_seq = frame->frame_seq;
        for (const auto& op : frame->ops) {
            if (op.kind == OpKind::SetRenderTarget) {
                desired_rt = op.set_rt.target;
                continue;
            }

            if (op.kind == OpKind::StretchRect) {
                const auto& sr = op.stretch_rect;
                id<MTLTexture> src_tex = resolve_source_texture(sr.src);
                if (!src_tex) continue;
                if (sr.src == sr.dst) {
                    id<MTLTexture> scratch = EnsureStretchScratch(
                        static_cast<uint32_t>(src_tex.width),
                        static_cast<uint32_t>(src_tex.height),
                        src_tex.pixelFormat);
                    if (!scratch) continue;
                    end_active_encoder();
                    id<MTLBlitCommandEncoder> blit = [cb_mtl blitCommandEncoder];
                    if (blit) {
                        [blit copyFromTexture:src_tex
                                  sourceSlice:0
                                  sourceLevel:0
                                 sourceOrigin:MTLOriginMake(0, 0, 0)
                                   sourceSize:MTLSizeMake(src_tex.width, src_tex.height, 1)
                                    toTexture:scratch
                             destinationSlice:0
                             destinationLevel:0
                            destinationOrigin:MTLOriginMake(0, 0, 0)];
                        [blit endEncoding];
                        ++encoder_count;
                    }
                    src_tex = scratch;
                } else if (enc && cur_rt == sr.src) {
                    end_active_encoder();
                }

                if (!begin_pass(sr.dst)) continue;
                const uint32_t sw = std::max<uint32_t>(1, sr.src_width);
                const uint32_t sh = std::max<uint32_t>(1, sr.src_height);
                const uint32_t dw = std::max<uint32_t>(1, sr.dst_width);
                const uint32_t dh = std::max<uint32_t>(1, sr.dst_height);
                const float u0 = static_cast<float>(sr.src_x1) / static_cast<float>(sw);
                const float v0 = static_cast<float>(sr.src_y1) / static_cast<float>(sh);
                const float u1 = static_cast<float>(sr.src_x2) / static_cast<float>(sw);
                const float v1 = static_cast<float>(sr.src_y2) / static_cast<float>(sh);
                const float x0 = static_cast<float>(sr.dst_x1);
                const float y0 = static_cast<float>(sr.dst_y1);
                const float x1 = static_cast<float>(sr.dst_x2);
                const float y1 = static_cast<float>(sr.dst_y2);

                id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                    true, true, false, 2, 1, 1, true, cur_color_fmt, cur_depth_fmt);
                if (!pso) continue;
                set_vp((MTLViewport){0.0, 0.0, static_cast<double>(cur_rt_w), static_cast<double>(cur_rt_h), 0.0, 1.0});
                set_sc((MTLScissorRect){0, 0, cur_rt_w, cur_rt_h});
                set_cull(MTLCullModeNone);
                set_ds(GetOrCreateDepthStencilState(false, false, 8));
                set_pso(pso);

                MetalVertex quad[4] = {
                    {{x0, y0, 0.0f, 1.0f}, {1, 1, 1, 1}, {u0, v0}},
                    {{x1, y0, 0.0f, 1.0f}, {1, 1, 1, 1}, {u1, v0}},
                    {{x0, y1, 0.0f, 1.0f}, {1, 1, 1, 1}, {u0, v1}},
                    {{x1, y1, 0.0f, 1.0f}, {1, 1, 1, 1}, {u1, v1}},
                };
                FrameUniforms u{};
                SetIdentityMatrix(u.mvp);
                SetIdentityMatrix(u.mv);
                SetIdentityMatrix(u.texMat0);
                u.viewport[2] = static_cast<float>(dw);
                u.viewport[3] = static_cast<float>(dh);
                u.extraParams[2] = 1.0f;
                u.textureFactor[0] = u.textureFactor[1] = u.textureFactor[2] = u.textureFactor[3] = 1.0f;
                u.tssColor[0] = 2; u.tssColor[1] = 2; u.tssColor[2] = 0;
                u.tssAlpha[0] = 2; u.tssAlpha[1] = 2; u.tssAlpha[2] = 0;
                u.tssAlpha[3] = sr.force_opaque_alpha ? 1U : 0U;

                ensure_ring_space(sizeof(quad) + sizeof(u) + 512);
                size_t vtx_off = 0, uni_off = 0;
                if (uint8_t* vp = alloc_ring(sizeof(quad), 16, vtx_off)) {
                    std::memcpy(vp, quad, sizeof(quad));
                }
                if (uint8_t* up = alloc_ring(sizeof(u), 256, uni_off)) {
                    std::memcpy(up, &u, sizeof(u));
                }
                if (cur_ring) {
                    bind_vtx_uniform_offsets(vtx_off, uni_off);
                    if (src_tex != bound_tex) {
                        [enc setFragmentTexture:src_tex atIndex:0];
                        bound_tex = src_tex;
                    }
                    id<MTLSamplerState> smp = GetOrCreateSampler(3, 3);
                    if (smp && smp != bound_sampler) {
                        [enc setFragmentSamplerState:smp atIndex:0];
                        bound_sampler = smp;
                    }
                    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                }
                continue;
            }

            if (op.kind == OpKind::Clear) {
                const auto& clr = op.clear;
                const bool clear_target = (clr.flags & 1U) != 0;
                const bool clear_depth = (clr.flags & 2U) != 0;
                if (!clear_target && !clear_depth) continue;
                if (!begin_pass(desired_rt)) continue;
                id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                    true, false, false, 2, 1, 1, clear_target, cur_color_fmt, cur_depth_fmt);
                if (!pso) continue;

                const uint32_t bbw = std::max<uint32_t>(1, clr.backbuffer_width ? clr.backbuffer_width : vw);
                const uint32_t bbh = std::max<uint32_t>(1, clr.backbuffer_height ? clr.backbuffer_height : vh);
                const double rtW = static_cast<double>(cur_rt_w);
                const double rtH = static_cast<double>(cur_rt_h);

                set_vp((MTLViewport){0.0, 0.0, rtW, rtH, 0.0, 1.0});
                set_sc(MakeScaledScissorRect(clr.x, clr.y, clr.width, clr.height,
                                             bbw, bbh, cur_rt_w, cur_rt_h));
                set_cull(MTLCullModeNone);
                set_ds(GetOrCreateDepthStencilState(clear_depth, clear_depth, 8));
                set_pso(pso);

                const float r = ((clr.argb >> 16) & 0xFFU) / 255.0f;
                const float g = ((clr.argb >> 8) & 0xFFU) / 255.0f;
                const float b = (clr.argb & 0xFFU) / 255.0f;
                const float a = ((clr.argb >> 24) & 0xFFU) / 255.0f;
                const float cz = std::clamp(clr.z, 0.0f, 1.0f);
                const float x0 = static_cast<float>(clr.x);
                const float y0 = static_cast<float>(clr.y);
                const float x1 = static_cast<float>(clr.x + clr.width);
                const float y1 = static_cast<float>(clr.y + clr.height);
                MetalVertex quad[4] = {
                    {{x0, y0, cz, 1.0f}, {r, g, b, a}, {0.0f, 0.0f}},
                    {{x1, y0, cz, 1.0f}, {r, g, b, a}, {0.0f, 0.0f}},
                    {{x0, y1, cz, 1.0f}, {r, g, b, a}, {0.0f, 0.0f}},
                    {{x1, y1, cz, 1.0f}, {r, g, b, a}, {0.0f, 0.0f}},
                };
                FrameUniforms u{};
                SetIdentityMatrix(u.mvp);
                SetIdentityMatrix(u.mv);
                SetIdentityMatrix(u.texMat0);
                u.viewport[2] = static_cast<float>(bbw);
                u.viewport[3] = static_cast<float>(bbh);
                u.textureFactor[0] = u.textureFactor[1] = u.textureFactor[2] = u.textureFactor[3] = 1.0f;
                u.tssColor[0] = 2; u.tssColor[1] = 0; u.tssColor[2] = 0;
                u.tssAlpha[0] = 2; u.tssAlpha[1] = 0; u.tssAlpha[2] = 0;

                ensure_ring_space(sizeof(quad) + sizeof(u) + 512);
                size_t vtx_off = 0, uni_off = 0;
                if (uint8_t* vp = alloc_ring(sizeof(quad), 16, vtx_off)) {
                    std::memcpy(vp, quad, sizeof(quad));
                }
                if (uint8_t* up = alloc_ring(sizeof(u), 256, uni_off)) {
                    std::memcpy(up, &u, sizeof(u));
                }
                if (cur_ring) {
                    bind_vtx_uniform_offsets(vtx_off, uni_off);
                    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                }
                continue;
            }

            const auto& cmd = op.draw;
            if (cmd.vertices.empty()) continue;
            if (!begin_pass(desired_rt)) continue;
            id<MTLTexture> tex_obj = nil;
            if (cmd.texture != 0) {
                auto it = render_tex_snapshot_.find(cmd.texture);
                if (it != render_tex_snapshot_.end()) tex_obj = it->second;
            }
            const bool textured = (tex_obj != nil);
            id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                cmd.is_2d_rhw, textured, cmd.alpha_blend_enable,
                cmd.src_blend, cmd.dst_blend, cmd.blend_op, true, cur_color_fmt, cur_depth_fmt);
            if (!pso) continue;

            set_pso(pso);
            set_ds(GetOrCreateDepthStencilState(cmd.z_enable, cmd.z_write_enable, cmd.z_func));
            set_cull(cmd.is_2d_rhw ? MTLCullModeNone : ToMtlCullMode(cmd.cull_mode));

            const uint32_t bbw = std::max<uint32_t>(1, cmd.backbuffer_width ? cmd.backbuffer_width : vw);
            const uint32_t bbh = std::max<uint32_t>(1, cmd.backbuffer_height ? cmd.backbuffer_height : vh);
            const double rtW = static_cast<double>(cur_rt_w);
            const double rtH = static_cast<double>(cur_rt_h);

            FrameUniforms u{};
            std::memcpy(u.mvp, cmd.mvp.data(), sizeof(u.mvp));
            std::memcpy(u.mv, cmd.mv.data(), sizeof(u.mv));
            std::memcpy(u.texMat0, cmd.tex0_matrix.data(), sizeof(u.texMat0));
            if (cmd.is_2d_rhw) {
                set_vp((MTLViewport){0.0, 0.0, rtW, rtH, 0.0, 1.0});
                set_sc(MakeScaledScissorRect(cmd.viewport_x, cmd.viewport_y,
                                             cmd.viewport_width, cmd.viewport_height,
                                             bbw, bbh, cur_rt_w, cur_rt_h));
                u.viewport[0] = 0.0f;
                u.viewport[1] = 0.0f;
                u.viewport[2] = static_cast<float>(bbw);
                u.viewport[3] = static_cast<float>(bbh);
            } else {
                double vx = (static_cast<double>(cmd.viewport_x) / bbw) * rtW;
                double vy = (static_cast<double>(cmd.viewport_y) / bbh) * rtH;
                double vwd = std::max(1.0, (static_cast<double>(std::max<uint32_t>(1, cmd.viewport_width)) / bbw) * rtW);
                double vhd = std::max(1.0, (static_cast<double>(std::max<uint32_t>(1, cmd.viewport_height)) / bbh) * rtH);
                double znear = std::clamp<double>(cmd.viewport_min_z, 0.0, 1.0);
                double zfar = std::max(znear, std::clamp<double>(cmd.viewport_max_z, 0.0, 1.0));
                set_vp((MTLViewport){vx, vy, vwd, vhd, znear, zfar});
                set_sc(MakeScaledScissorRect(cmd.viewport_x, cmd.viewport_y,
                                             cmd.viewport_width, cmd.viewport_height,
                                             bbw, bbh, cur_rt_w, cur_rt_h));
                u.viewport[0] = static_cast<float>(cmd.viewport_x);
                u.viewport[1] = static_cast<float>(cmd.viewport_y);
                u.viewport[2] = static_cast<float>(std::max<uint32_t>(1, cmd.viewport_width));
                u.viewport[3] = static_cast<float>(std::max<uint32_t>(1, cmd.viewport_height));
            }

            u.fogColor[0] = ((cmd.fog_color >> 16) & 0xFFU) / 255.0f;
            u.fogColor[1] = ((cmd.fog_color >> 8) & 0xFFU) / 255.0f;
            u.fogColor[2] = (cmd.fog_color & 0xFFU) / 255.0f;
            u.fogColor[3] = 1.0f;
            u.fogParams[0] = cmd.fog_enable ? 1.0f : 0.0f;
            u.fogParams[1] = cmd.fog_start;
            u.fogParams[2] = cmd.fog_end;
            u.fogParams[3] = cmd.alpha_test_enable ? 1.0f : 0.0f;
            u.extraParams[0] = cmd.alpha_ref;
            u.extraParams[1] = static_cast<float>(cmd.alpha_func);
            u.extraParams[2] = textured ? 1.0f : 0.0f;
            u.extraParams[3] = cmd.range_fog_enable ? 1.0f : 0.0f;

            u.textureFactor[0] = ((cmd.texture_factor >> 16) & 0xFFU) / 255.0f;
            u.textureFactor[1] = ((cmd.texture_factor >> 8) & 0xFFU) / 255.0f;
            u.textureFactor[2] = (cmd.texture_factor & 0xFFU) / 255.0f;
            u.textureFactor[3] = ((cmd.texture_factor >> 24) & 0xFFU) / 255.0f;

            const bool is_persp = cmd.is_perspective ||
                                  (std::fabs(cmd.mvp[11]) > 1e-6f || std::fabs(cmd.mvp[15] - 1.0f) > 1e-5f);
            u.fogExtra[0] = static_cast<float>(cmd.fog_table_mode);
            u.fogExtra[1] = static_cast<float>(cmd.fog_vertex_mode);
            u.fogExtra[2] = cmd.fog_density;
            u.fogExtra[3] = is_persp ? 1.0f : 0.0f;

            u.tssColor[0] = cmd.color_op;
            u.tssColor[1] = cmd.color_arg1;
            u.tssColor[2] = cmd.color_arg2;
            u.tssColor[3] = cmd.is_2d_rhw ? 0U : cmd.tex0_transform_flags;
            u.tssAlpha[0] = cmd.alpha_op;
            u.tssAlpha[1] = cmd.alpha_arg1;
            u.tssAlpha[2] = cmd.alpha_arg2;
            u.tssAlpha[3] = cmd.texture_has_alpha ? 0U : 1U;

            const size_t vtx_bytes = cmd.vertices.size() * sizeof(MetalVertex);
            const size_t idx_bytes = cmd.indices.size() * sizeof(uint16_t);
            ensure_ring_space(vtx_bytes + sizeof(FrameUniforms) + idx_bytes + 512);

            size_t vtx_off = 0, uni_off = 0, idx_off = 0;
            uint8_t* vp = alloc_ring(vtx_bytes, 16, vtx_off);
            if (!vp) continue;
            std::memcpy(vp, cmd.vertices.data(), vtx_bytes);

            uint8_t* up = alloc_ring(sizeof(u), 256, uni_off);
            if (!up) continue;
            std::memcpy(up, &u, sizeof(u));

            uint8_t* ip = nullptr;
            if (!cmd.indices.empty()) {
                ip = alloc_ring(idx_bytes, 16, idx_off);
                if (!ip) continue;
                std::memcpy(ip, cmd.indices.data(), idx_bytes);
            }

            bind_vtx_uniform_offsets(vtx_off, uni_off);

            if (textured) {
                if (tex_obj != bound_tex) {
                    [enc setFragmentTexture:tex_obj atIndex:0];
                    bound_tex = tex_obj;
                }
                id<MTLSamplerState> smp = GetOrCreateSampler(cmd.address_u, cmd.address_v);
                if (smp && smp != bound_sampler) {
                    [enc setFragmentSamplerState:smp atIndex:0];
                    bound_sampler = smp;
                }
            }

            if (ip) {
                [enc drawIndexedPrimitives:ToMtlPrimitive(cmd.primitive_type)
                                indexCount:cmd.indices.size()
                                 indexType:MTLIndexTypeUInt16
                               indexBuffer:cur_ring
                         indexBufferOffset:idx_off];
            } else {
                [enc drawPrimitives:ToMtlPrimitive(cmd.primitive_type)
                        vertexStart:0
                        vertexCount:cmd.vertices.size()];
            }
        }
    }

    end_active_encoder();

    if (!use_gdi && bb_created && !bb_pass_started) {
        if (begin_pass(0)) {
            end_active_encoder();
        }
    } else if (!use_gdi && frame && need_render_ops && ((frame->clear_flags & 3U) != 0) && !bb_pass_started) {
        if (begin_pass(0)) {
            end_active_encoder();
        }
    }

    if (use_persistent_bb) {
        id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
            true, true, false, 2, 1, 1, true, view.colorPixelFormat, drawable_depth_fmt);
        rpd.colorAttachments[0].loadAction = pso ? MTLLoadActionDontCare : MTLLoadActionClear;
        rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
        if (rpd.depthAttachment.texture != nil) {
            rpd.depthAttachment.loadAction = MTLLoadActionDontCare;
            rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
        }
        enc = [cb_mtl renderCommandEncoderWithDescriptor:rpd];
        if (enc) {
            ++pass_count;
            ++encoder_count;
            reset_encoder_state();
            if (pso) {
                set_vp((MTLViewport){0.0, 0.0, static_cast<double>(draw_w_px), static_cast<double>(draw_h_px), 0.0, 1.0});
                set_sc((MTLScissorRect){0, 0, draw_w_px, draw_h_px});
                set_cull(MTLCullModeNone);
                set_ds(GetOrCreateDepthStencilState(false, false, 8));
                set_pso(pso);
                MetalVertex quad[4] = {
                    {{0, 0, 0, 1}, {1, 1, 1, 1}, {0, 0}},
                    {{(float)vw, 0, 0, 1}, {1, 1, 1, 1}, {1, 0}},
                    {{0, (float)vh, 0, 1}, {1, 1, 1, 1}, {0, 1}},
                    {{(float)vw, (float)vh, 0, 1}, {1, 1, 1, 1}, {1, 1}},
                };
                FrameUniforms u{};
                SetIdentityMatrix(u.mvp);
                SetIdentityMatrix(u.mv);
                SetIdentityMatrix(u.texMat0);
                u.viewport[2] = (float)vw;
                u.viewport[3] = (float)vh;
                u.extraParams[2] = 1.0f;
                u.textureFactor[0] = u.textureFactor[1] = u.textureFactor[2] = u.textureFactor[3] = 1.0f;
                u.tssColor[0] = 2; u.tssColor[1] = 2; u.tssColor[2] = 0;
                u.tssAlpha[0] = 2; u.tssAlpha[1] = 2; u.tssAlpha[2] = 0;
                u.tssAlpha[3] = 1U;

                ensure_ring_space(sizeof(quad) + sizeof(u) + 512);
                size_t vtx_off = 0, uni_off = 0;
                if (uint8_t* vp = alloc_ring(sizeof(quad), 16, vtx_off)) {
                    std::memcpy(vp, quad, sizeof(quad));
                }
                if (uint8_t* up = alloc_ring(sizeof(u), 256, uni_off)) {
                    std::memcpy(up, &u, sizeof(u));
                }
                if (cur_ring) {
                    bind_vtx_uniform_offsets(vtx_off, uni_off);
                    [enc setFragmentTexture:offscreen_bb_tex atIndex:0];
                    [enc setFragmentSamplerState:GetOrCreateSampler(3, 3) atIndex:0];
                    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                }
            }
            end_active_encoder();
        }
    } else if (!bb_pass_started) {
        rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
        rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
        enc = [cb_mtl renderCommandEncoderWithDescriptor:rpd];
        if (enc) {
            ++pass_count;
            ++encoder_count;
            end_active_encoder();
        }
    }

    const auto t_enc1 = std::chrono::steady_clock::now();
    const uint64_t encode_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t_enc1 - t_enc0).count());
    const uint64_t encode_us = (encode_ns + 500ULL) / 1000ULL;

    {
        std::lock_guard<std::mutex> lock(mu_);
        last_rendered_frame_seq_ = new_rendered_seq;
        last_render_pass_count_ = pass_count;
        last_encoder_count_ = encoder_count;
        last_drawable_width_ = static_cast<uint32_t>(draw_w_px);
        last_drawable_height_ = static_cast<uint32_t>(draw_h_px);
        last_depth_attached_ = (drawable_depth_fmt != MTLPixelFormatInvalid);
        last_pso_switches_ = pso_switches;
        last_buf_allocs_ = frame_buf_allocs;
        last_metal_encode_us_ = encode_us;
        last_present_wait_us_ = wait_us;
    }

    if (inflight_sem_) {
        dispatch_semaphore_t sem = inflight_sem_;
        [cb_mtl addCompletedHandler:^(id<MTLCommandBuffer> _Nonnull cb) {
            (void)cb;
            (void)retired_buffers;
            dispatch_semaphore_signal(sem);
        }];
        handoff_to_gpu = true;
    }
    [cb_mtl presentDrawable:drawable];
    [cb_mtl commit];
    }  // @autoreleasepool
}

}  // namespace aetherwin
