#import "MetalRenderBackend.h"

#include <algorithm>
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
    float viewport[4];
    float fogColor[4];
    float fogParams[4];
    float extraParams[4];
};

MTLPrimitiveType ToMtlPrimitive(D3DPrimitiveKind kind) {
    switch (kind) {
        case D3DPrimitiveKind::PointList: return MTLPrimitiveTypePoint;
        case D3DPrimitiveKind::LineList: return MTLPrimitiveTypeLine;
        case D3DPrimitiveKind::LineStrip: return MTLPrimitiveTypeLineStrip;
        case D3DPrimitiveKind::TriangleStrip: return MTLPrimitiveTypeTriangleStrip;
        default: return MTLPrimitiveTypeTriangle;
    }
}

}  // namespace

MetalRenderBackend::MetalRenderBackend() {
    device_ = MTLCreateSystemDefaultDevice();
    if (device_) {
        command_queue_ = [device_ newCommandQueue];
        shader_lib_ = [device_ newDefaultLibrary];
        MTLSamplerDescriptor *sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = MTLSamplerMinMagFilterLinear;
        sd.magFilter = MTLSamplerMinMagFilterLinear;
        sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
        sampler_ = [device_ newSamplerStateWithDescriptor:sd];
    }
}

MetalRenderBackend::~MetalRenderBackend() {
    std::lock_guard<std::mutex> lock(mu_);
    textures_.clear();
    pso_cache_.clear();
    gdi_fb_texture_ = nil;
    delegate_ = nil;
}

void MetalRenderBackend::AttachMTKView(MTKView *view) {
    mtk_view_ = view;
    if (!view) return;
    if (!device_) device_ = MTLCreateSystemDefaultDevice();
    view.device = device_;
    view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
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
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                    width:std::max<uint32_t>(1, width)
                                                                                   height:std::max<uint32_t>(1, height)
                                                                                mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> tex = [device_ newTextureWithDescriptor:desc];
    TextureHandle h = next_tex_handle_++;
    textures_[h] = tex;
    return h;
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

void MetalRenderBackend::BeginFrame(uint32_t /*clear_flags*/, uint32_t clear_argb, float /*clear_z*/) {
    std::lock_guard<std::mutex> lock(mu_);
    pending_clear_argb_ = clear_argb;
    staging_cmds_.clear();
}

void MetalRenderBackend::SubmitDrawCommand(const D3DDrawCommand& cmd) {
    std::lock_guard<std::mutex> lock(mu_);
    staging_cmds_.push_back(cmd);
}

void MetalRenderBackend::EndFrameAndPresent() {
    std::lock_guard<std::mutex> lock(mu_);
    ready_cmds_ = std::move(staging_cmds_);
    staging_cmds_.clear();
    ready_clear_argb_ = pending_clear_argb_;
    has_gdi_fb_ = false;
}

id<MTLRenderPipelineState> MetalRenderBackend::GetOrCreatePipeline(
    bool is_2d_rhw, bool textured, BlendMode blend, MTLPixelFormat color_fmt) {
    uint32_t key = (is_2d_rhw ? 1U : 0U) | ((textured ? 1U : 0U) << 1) |
                   ((static_cast<uint32_t>(blend) & 3U) << 2) |
                   ((static_cast<uint32_t>(color_fmt) & 0xFFFFU) << 8);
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

    MTLRenderPipelineColorAttachmentDescriptor *att = pd.colorAttachments[0];
    if (blend == BlendMode::Opaque) {
        att.blendingEnabled = NO;
    } else {
        att.blendingEnabled = YES;
        att.rgbBlendOperation = MTLBlendOperationAdd;
        att.alphaBlendOperation = MTLBlendOperationAdd;
        if (blend == BlendMode::AlphaBlend) {
            att.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
            att.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            att.sourceAlphaBlendFactor = MTLBlendFactorOne;
            att.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        } else if (blend == BlendMode::Additive) {
            att.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
            att.destinationRGBBlendFactor = MTLBlendFactorOne;
            att.sourceAlphaBlendFactor = MTLBlendFactorSourceAlpha;
            att.destinationAlphaBlendFactor = MTLBlendFactorOne;
        } else {
            att.sourceRGBBlendFactor = MTLBlendFactorDestinationColor;
            att.destinationRGBBlendFactor = MTLBlendFactorZero;
            att.sourceAlphaBlendFactor = MTLBlendFactorDestinationAlpha;
            att.destinationAlphaBlendFactor = MTLBlendFactorZero;
        }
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

    std::vector<D3DDrawCommand> cmds;
    uint32_t clear_argb = 0xFF000000U;
    id<MTLTexture> gdi_tex = nil;
    bool use_gdi = false;
    uint32_t vw = 640, vh = 480;
    std::unordered_map<TextureHandle, id<MTLTexture>> tex_snapshot;

    {
        std::lock_guard<std::mutex> lock(mu_);
        cmds = ready_cmds_;
        clear_argb = ready_clear_argb_;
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

    id<MTLCommandBuffer> cb_mtl = [command_queue_ commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb_mtl renderCommandEncoderWithDescriptor:rpd];

    if (use_gdi) {
        id<MTLRenderPipelineState> pso = GetOrCreatePipeline(true, true, BlendMode::Opaque, view.colorPixelFormat);
        if (pso) {
            [enc setRenderPipelineState:pso];
            MetalVertex quad[4] = {
                {{0, 0, 0, 1}, {1, 1, 1, 1}, {0, 0}},
                {{(float)vw, 0, 0, 1}, {1, 1, 1, 1}, {1, 0}},
                {{0, (float)vh, 0, 1}, {1, 1, 1, 1}, {0, 1}},
                {{(float)vw, (float)vh, 0, 1}, {1, 1, 1, 1}, {1, 1}},
            };
            FrameUniforms u{};
            u.viewport[2] = (float)vw;
            u.viewport[3] = (float)vh;
            [enc setVertexBytes:quad length:sizeof(quad) atIndex:0];
            [enc setVertexBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [enc setFragmentTexture:gdi_tex atIndex:0];
            [enc setFragmentSamplerState:sampler_ atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
    } else {
        for (const auto& cmd : cmds) {
            if (cmd.vertices.empty()) continue;
            id<MTLTexture> bound_tex = nil;
            if (cmd.texture != 0) {
                auto it = tex_snapshot.find(cmd.texture);
                if (it != tex_snapshot.end()) bound_tex = it->second;
            }
            bool textured = (bound_tex != nil);
            id<MTLRenderPipelineState> pso = GetOrCreatePipeline(
                cmd.is_2d_rhw, textured, cmd.blend_mode, view.colorPixelFormat);
            if (!pso) continue;

            [enc setRenderPipelineState:pso];

            FrameUniforms u{};
            std::memcpy(u.mvp, cmd.mvp.data(), sizeof(u.mvp));
            u.viewport[0] = static_cast<float>(cmd.viewport_x);
            u.viewport[1] = static_cast<float>(cmd.viewport_y);
            if (cmd.is_2d_rhw) {
                u.viewport[2] = static_cast<float>(std::max<uint32_t>(1, vw));
                u.viewport[3] = static_cast<float>(std::max<uint32_t>(1, vh));
            } else {
                u.viewport[2] = static_cast<float>(cmd.viewport_width);
                u.viewport[3] = static_cast<float>(cmd.viewport_height);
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
                [enc setFragmentSamplerState:sampler_ atIndex:0];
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
