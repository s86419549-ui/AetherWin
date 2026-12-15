#import "MetalRenderBackend.h"

#include <algorithm>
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

}  // namespace

MetalRenderBackend::MetalRenderBackend() {
    device_ = MTLCreateSystemDefaultDevice();
    if (device_) {
        command_queue_ = [device_ newCommandQueue];
        shader_lib_ = [device_ newDefaultLibrary];
    }
}

MetalRenderBackend::~MetalRenderBackend() {
    std::lock_guard<std::mutex> lock(mu_);
    textures_.clear();
    pso_cache_.clear();
    sampler_cache_.clear();
    depth_stencil_cache_.clear();
    gdi_fb_texture_ = nil;
    delegate_ = nil;
}

void MetalRenderBackend::AttachMTKView(MTKView *view) {
    mtk_view_ = view;
    if (!view) return;
    if (!device_) device_ = MTLCreateSystemDefaultDevice();
    view.device = device_;
    view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    view.depthStencilPixelFormat = MTLPixelFormatDepth32Float;
    view.clearDepth = 1.0;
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
    desc.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> tex = [device_ newTextureWithDescriptor:desc];
    if (tex) {
        std::vector<uint8_t> zeros(static_cast<size_t>(w) * h * 4, 0);
        MTLRegion region = MTLRegionMake2D(0, 0, w, h);
        [tex replaceRegion:region mipmapLevel:0 withBytes:zeros.data() bytesPerRow:w * 4];
    }
    TextureHandle hnd = next_tex_handle_++;
    textures_[hnd] = tex;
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
}

void MetalRenderBackend::BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z) {
    std::lock_guard<std::mutex> lock(mu_);
    if (staging_ops_.empty()) {
        pending_clear_flags_ |= clear_flags;
        if ((clear_flags & 1U) != 0) {
            pending_clear_argb_ = clear_argb;
        }
        if ((clear_flags & 2U) != 0) {
            pending_clear_z_ = std::clamp(clear_z, 0.0f, 1.0f);
        }
    }
}

void MetalRenderBackend::SubmitClear(const D3DClearCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    MetalRenderOp op;
    op.is_clear = true;
    op.clear = cmd;
    staging_ops_.push_back(std::move(op));
}

void MetalRenderBackend::SubmitDrawCommand(const D3DDrawCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    MetalRenderOp op;
    op.is_clear = false;
    op.draw = cmd;
    staging_ops_.push_back(std::move(op));
}

void MetalRenderBackend::EndFrameAndPresent() {
    std::lock_guard<std::mutex> lock(mu_);
    ready_ops_ = std::move(staging_ops_);
    staging_ops_.clear();
    uint32_t clear_ops = 0;
    uint32_t draw_ops = 0;
    for (const auto& op : ready_ops_) {
        if (op.is_clear) ++clear_ops;
        else ++draw_ops;
    }
    ready_clear_flags_ = pending_clear_flags_;
    ready_clear_argb_ = pending_clear_argb_;
    ready_clear_z_ = pending_clear_z_;
    pending_clear_flags_ = 0;
    pending_clear_argb_ = 0xFF000000U;
    pending_clear_z_ = 1.0f;
    has_gdi_fb_ = false;
    last_frame_stats_.render_pass_count = last_render_pass_count_;
    last_frame_stats_.encoder_count = last_encoder_count_;
    last_frame_stats_.clear_op_count = clear_ops;
    last_frame_stats_.draw_op_count = draw_ops;
    last_frame_stats_.drawable_width = last_drawable_width_;
    last_frame_stats_.drawable_height = last_drawable_height_;
    last_frame_stats_.depth_attached = last_depth_attached_;
}

RenderFrameStats MetalRenderBackend::GetLastFrameStats() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_frame_stats_;
}

id<MTLSamplerState> MetalRenderBackend::GetOrCreateSampler(uint32_t addr_u, uint32_t addr_v) {
    uint32_t key = (addr_u & 0xFFU) | ((addr_v & 0xFFU) << 8);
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

id<MTLDepthStencilState> MetalRenderBackend::GetOrCreateDepthStencilState(
    bool z_enable, bool z_write_enable, uint32_t z_func) {
    uint32_t key = (z_enable ? 1U : 0U) | ((z_write_enable ? 1U : 0U) << 1) | ((z_func & 0xFU) << 2);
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
    MTLRenderPassDescriptor *rpd = view.currentRenderPassDescriptor;
    id<CAMetalDrawable> drawable = view.currentDrawable;
    if (!rpd || !drawable) return;

    std::vector<MetalRenderOp> ops;
    uint32_t clear_argb = 0xFF000000U;
    float clear_z = 1.0f;
    id<MTLTexture> gdi_tex = nil;
    bool use_gdi = false;
    uint32_t vw = 640, vh = 480;
    std::unordered_map<TextureHandle, id<MTLTexture>> tex_snapshot;

    {
        std::lock_guard<std::mutex> lock(mu_);
        ops = ready_ops_;
        clear_argb = ready_clear_argb_;
        clear_z = ready_clear_z_;
        gdi_tex = gdi_fb_texture_;
        use_gdi = has_gdi_fb_ && gdi_tex != nil;
        vw = virtual_width_;
        vh = virtual_height_;
        tex_snapshot = textures_;
    }

    float cr = ((clear_argb >> 16) & 0xFFU) / 255.0f;
    float cg = ((clear_argb >> 8) & 0xFFU) / 255.0f;
    float cb = (clear_argb & 0xFFU) / 255.0f;
    float ca = ((clear_argb >> 24) & 0xFFU) / 255.0f;
    rpd.colorAttachments[0].clearColor = MTLClearColorMake(cr, cg, cb, ca);
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;

    MTLPixelFormat depth_fmt = MTLPixelFormatInvalid;
    if (rpd.depthAttachment.texture != nil) {
        depth_fmt = rpd.depthAttachment.texture.pixelFormat;
        rpd.depthAttachment.clearDepth = std::clamp<double>(clear_z, 0.0, 1.0);
        rpd.depthAttachment.loadAction = MTLLoadActionClear;
        rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
    }

    id<MTLCommandBuffer> cb_mtl = [command_queue_ commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb_mtl renderCommandEncoderWithDescriptor:rpd];
    [enc setFrontFacingWinding:MTLWindingClockwise];

    const NSUInteger draw_w_px = std::max<NSUInteger>(1, drawable.texture.width);
    const NSUInteger draw_h_px = std::max<NSUInteger>(1, drawable.texture.height);
    {
        std::lock_guard<std::mutex> lock(mu_);
        last_render_pass_count_ = 1;
        last_encoder_count_ = (enc != nil) ? 1 : 0;
        last_drawable_width_ = static_cast<uint32_t>(draw_w_px);
        last_drawable_height_ = static_cast<uint32_t>(draw_h_px);
        last_depth_attached_ = (depth_fmt != MTLPixelFormatInvalid);
    }
    const double drawableW = static_cast<double>(draw_w_px);
    const double drawableH = static_cast<double>(draw_h_px);
    const MTLScissorRect full_scissor = {0, 0, draw_w_px, draw_h_px};

    if (use_gdi) {
        id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
            true, true, false, 2, 1, 1, true, view.colorPixelFormat, depth_fmt);
        if (pso) {
            [enc setViewport:(MTLViewport){0.0, 0.0, drawableW, drawableH, 0.0, 1.0}];
            [enc setScissorRect:full_scissor];
            [enc setCullMode:MTLCullModeNone];
            [enc setDepthStencilState:GetOrCreateDepthStencilState(false, false, 8)];
            [enc setRenderPipelineState:pso];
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
            [enc setVertexBytes:quad length:sizeof(quad) atIndex:0];
            [enc setVertexBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentTexture:gdi_tex atIndex:0];
            [enc setFragmentSamplerState:GetOrCreateSampler(3, 3) atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
    } else {
        for (const auto& op : ops) {
            if (op.is_clear) {
                const auto& clr = op.clear;
                const bool clear_target = (clr.flags & 1U) != 0;
                const bool clear_depth = (clr.flags & 2U) != 0;
                if (!clear_target && !clear_depth) continue;
                id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                    true, false, false, 2, 1, 1, clear_target, view.colorPixelFormat, depth_fmt);
                if (!pso) continue;

                const uint32_t bbw = std::max<uint32_t>(1, clr.backbuffer_width ? clr.backbuffer_width : vw);
                const uint32_t bbh = std::max<uint32_t>(1, clr.backbuffer_height ? clr.backbuffer_height : vh);

                [enc setViewport:(MTLViewport){0.0, 0.0, drawableW, drawableH, 0.0, 1.0}];
                [enc setScissorRect:MakeScaledScissorRect(clr.x, clr.y, clr.width, clr.height,
                                                          bbw, bbh, draw_w_px, draw_h_px)];
                [enc setCullMode:MTLCullModeNone];
                [enc setDepthStencilState:GetOrCreateDepthStencilState(clear_depth, clear_depth, 8)];
                [enc setRenderPipelineState:pso];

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
                [enc setVertexBytes:quad length:sizeof(quad) atIndex:0];
                [enc setVertexBytes:&u length:sizeof(u) atIndex:1];
                [enc setFragmentBytes:&u length:sizeof(u) atIndex:1];
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                continue;
            }

            const auto& cmd = op.draw;
            if (cmd.vertices.empty()) continue;
            id<MTLTexture> bound_tex = nil;
            if (cmd.texture != 0) {
                auto it = tex_snapshot.find(cmd.texture);
                if (it != tex_snapshot.end()) bound_tex = it->second;
            }
            bool textured = (bound_tex != nil);
            id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                cmd.is_2d_rhw, textured, cmd.alpha_blend_enable,
                cmd.src_blend, cmd.dst_blend, cmd.blend_op, true, view.colorPixelFormat, depth_fmt);
            if (!pso) continue;

            [enc setRenderPipelineState:pso];
            [enc setDepthStencilState:GetOrCreateDepthStencilState(cmd.z_enable, cmd.z_write_enable, cmd.z_func)];
            [enc setCullMode:(cmd.is_2d_rhw ? MTLCullModeNone : ToMtlCullMode(cmd.cull_mode))];

            const uint32_t bbw = std::max<uint32_t>(1, cmd.backbuffer_width ? cmd.backbuffer_width : vw);
            const uint32_t bbh = std::max<uint32_t>(1, cmd.backbuffer_height ? cmd.backbuffer_height : vh);

            FrameUniforms u{};
            std::memcpy(u.mvp, cmd.mvp.data(), sizeof(u.mvp));
            std::memcpy(u.mv, cmd.mv.data(), sizeof(u.mv));
            std::memcpy(u.texMat0, cmd.tex0_matrix.data(), sizeof(u.texMat0));
            if (cmd.is_2d_rhw) {
                [enc setViewport:(MTLViewport){0.0, 0.0, drawableW, drawableH, 0.0, 1.0}];
                [enc setScissorRect:MakeScaledScissorRect(cmd.viewport_x, cmd.viewport_y,
                                                          cmd.viewport_width, cmd.viewport_height,
                                                          bbw, bbh, draw_w_px, draw_h_px)];
                u.viewport[0] = 0.0f;
                u.viewport[1] = 0.0f;
                u.viewport[2] = static_cast<float>(bbw);
                u.viewport[3] = static_cast<float>(bbh);
            } else {
                double vx = (static_cast<double>(cmd.viewport_x) / bbw) * drawableW;
                double vy = (static_cast<double>(cmd.viewport_y) / bbh) * drawableH;
                double vwd = std::max(1.0, (static_cast<double>(std::max<uint32_t>(1, cmd.viewport_width)) / bbw) * drawableW);
                double vhd = std::max(1.0, (static_cast<double>(std::max<uint32_t>(1, cmd.viewport_height)) / bbh) * drawableH);
                double znear = std::clamp<double>(cmd.viewport_min_z, 0.0, 1.0);
                double zfar = std::max(znear, std::clamp<double>(cmd.viewport_max_z, 0.0, 1.0));
                [enc setViewport:(MTLViewport){vx, vy, vwd, vhd, znear, zfar}];
                [enc setScissorRect:MakeScaledScissorRect(cmd.viewport_x, cmd.viewport_y,
                                                          cmd.viewport_width, cmd.viewport_height,
                                                          bbw, bbh, draw_w_px, draw_h_px)];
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
            u.tssAlpha[3] = 0;

            const size_t vtx_bytes = cmd.vertices.size() * sizeof(MetalVertex);
            if (vtx_bytes <= 4096) {
                [enc setVertexBytes:cmd.vertices.data() length:vtx_bytes atIndex:0];
            } else {
                id<MTLBuffer> vb = [device_ newBufferWithBytes:cmd.vertices.data()
                                                        length:vtx_bytes
                                                       options:MTLResourceStorageModeShared];
                [enc setVertexBuffer:vb offset:0 atIndex:0];
            }
            [enc setVertexBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:1];
            if (textured) {
                [enc setFragmentTexture:bound_tex atIndex:0];
                [enc setFragmentSamplerState:GetOrCreateSampler(cmd.address_u, cmd.address_v) atIndex:0];
            }

            if (!cmd.indices.empty()) {
                id<MTLBuffer> ib = [device_ newBufferWithBytes:cmd.indices.data()
                                                        length:cmd.indices.size() * sizeof(uint16_t)
                                                       options:MTLResourceStorageModeShared];
                [enc drawIndexedPrimitives:ToMtlPrimitive(cmd.primitive_type)
                                indexCount:cmd.indices.size()
                                 indexType:MTLIndexTypeUInt16
                               indexBuffer:ib
                         indexBufferOffset:0];
            } else {
                [enc drawPrimitives:ToMtlPrimitive(cmd.primitive_type)
                        vertexStart:0
                        vertexCount:cmd.vertices.size()];
            }
        }
    }

    [enc endEncoding];
    [cb_mtl presentDrawable:drawable];
    [cb_mtl commit];
}

}  // namespace aetherwin
