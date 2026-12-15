#include "aetherwin/hle/d3d_common.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/dsound.hpp"

namespace aetherwin::hle {

namespace {

std::array<float, 16> IdentityMatrix() {
    return {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
}

std::array<float, 16> MulMatrix(const std::array<float, 16>& a, const std::array<float, 16>& b) {
    std::array<float, 16> r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[row * 4 + k] * b[k * 4 + col];
            }
            r[row * 4 + col] = sum;
        }
    }
    return r;
}

float ReadF32(const MemoryManager& mem, uint64_t addr) {
    uint32_t bits = mem.ReadU32(addr);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

uint32_t F32ToBits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

float BitsToF32(uint32_t bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

}  // namespace

D3DDeviceState::D3DDeviceState(Emulator& emu, uint32_t width, uint32_t height)
    : emu_(emu),
      bb_w_(std::max<uint32_t>(1, width)),
      bb_h_(std::max<uint32_t>(1, height)),
      vp_w_(std::max<uint32_t>(1, width)),
      vp_h_(std::max<uint32_t>(1, height)) {
    emu_.SetD3DDeviceActive(true);
    world_mat_ = IdentityMatrix();
    view_mat_ = IdentityMatrix();
    proj_mat_ = IdentityMatrix();
    render_states_[kD3dRsAlphaBlendEnable] = 0;
    render_states_[kD3dRsSrcBlend] = 5;   // D3DBLEND_SRCALPHA
    render_states_[kD3dRsDestBlend] = 6;  // D3DBLEND_INVSRCALPHA
    render_states_[kD3dRsBlendOp] = 1;    // D3DBLENDOP_ADD
    render_states_[kD3dRsAlphaFunc] = 7;  // D3DCMP_GREATEREQUAL
    render_states_[kD3dRsTextureFactor] = 0xFFFFFFFFU;
    render_states_[kD3dRsFogStart] = 0U;
    render_states_[kD3dRsFogEnd] = F32ToBits(1.0f);
    render_states_[kD3dRsZEnable] = 1;
    render_states_[kD3dRsZWriteEnable] = 1;
    tss_states_[0][kD3dTssColorOp] = 4;    // D3DTOP_MODULATE
    tss_states_[0][kD3dTssColorArg1] = 2;  // D3DTA_TEXTURE
    tss_states_[0][kD3dTssColorArg2] = 1;  // D3DTA_CURRENT
    tss_states_[0][kD3dTssAlphaOp] = 4;    // D3DTOP_MODULATE
    tss_states_[0][kD3dTssAlphaArg1] = 2;  // D3DTA_TEXTURE
    tss_states_[0][kD3dTssAlphaArg2] = 1;  // D3DTA_CURRENT
    tss_states_[0][kD3dTssAddressU] = 1;   // D3DTADDRESS_WRAP
    tss_states_[0][kD3dTssAddressV] = 1;   // D3DTADDRESS_WRAP
    sampler_addr_u_.fill(1);
    sampler_addr_v_.fill(1);
    bb_rgba_.assign(static_cast<size_t>(bb_w_) * bb_h_ * 4, 0);
    if (auto* rb = emu_.RenderBackend()) {
        rb->Init(bb_w_, bb_h_);
    }
}

void D3DDeviceState::ResizeBackbuffer(uint32_t w, uint32_t h) {
    bb_w_ = std::max<uint32_t>(1, w);
    bb_h_ = std::max<uint32_t>(1, h);
    bb_rgba_.assign(static_cast<size_t>(bb_w_) * bb_h_ * 4, 0);
    if (auto* rb = emu_.RenderBackend()) {
        if (bb_tex_handle_ != 0) {
            rb->DestroyTexture(bb_tex_handle_);
            bb_tex_handle_ = 0;
        }
        rb->Init(bb_w_, bb_h_);
    }
    has_backbuffer_content_ = false;
    SetViewport(0, 0, bb_w_, bb_h_, vp_min_z_, vp_max_z_);
}

void D3DDeviceState::BlitRgbaToBackbuffer(const uint8_t* src_rgba, uint32_t src_w, uint32_t src_h,
                                          int32_t sx, int32_t sy, uint32_t copy_w, uint32_t copy_h,
                                          int32_t dx, int32_t dy) {
    if (!src_rgba || src_w == 0 || src_h == 0 || copy_w == 0 || copy_h == 0) return;
    if (bb_rgba_.size() != static_cast<size_t>(bb_w_) * bb_h_ * 4) {
        bb_rgba_.assign(static_cast<size_t>(bb_w_) * bb_h_ * 4, 0);
    }

    for (uint32_t row = 0; row < copy_h; ++row) {
        int32_t src_y = sy + static_cast<int32_t>(row);
        int32_t dst_y = dy + static_cast<int32_t>(row);
        if (src_y < 0 || dst_y < 0 ||
            static_cast<uint32_t>(src_y) >= src_h ||
            static_cast<uint32_t>(dst_y) >= bb_h_) {
            continue;
        }
        for (uint32_t col = 0; col < copy_w; ++col) {
            int32_t src_x = sx + static_cast<int32_t>(col);
            int32_t dst_x = dx + static_cast<int32_t>(col);
            if (src_x < 0 || dst_x < 0 ||
                static_cast<uint32_t>(src_x) >= src_w ||
                static_cast<uint32_t>(dst_x) >= bb_w_) {
                continue;
            }
            const size_t s_off = (static_cast<size_t>(src_y) * src_w + static_cast<size_t>(src_x)) * 4;
            const size_t d_off = (static_cast<size_t>(dst_y) * bb_w_ + static_cast<size_t>(dst_x)) * 4;
            bb_rgba_[d_off + 0] = src_rgba[s_off + 0];
            bb_rgba_[d_off + 1] = src_rgba[s_off + 1];
            bb_rgba_[d_off + 2] = src_rgba[s_off + 2];
            bb_rgba_[d_off + 3] = 255;
        }
    }

    has_backbuffer_content_ = true;
    if (auto* rb = emu_.RenderBackend()) {
        if (bb_tex_handle_ == 0) {
            bb_tex_handle_ = rb->CreateTexture(bb_w_, bb_h_);
        }
        if (bb_tex_handle_ != 0) {
            rb->UpdateTexture(bb_tex_handle_, bb_rgba_.data(), bb_w_, bb_h_);
        }
    }
}

void D3DDeviceState::TraceFirstTexturedFrame(const std::string& detail) {
    if (created_textures_ == 0 || frame_trace_done_) return;
    frame_trace_active_ = true;
    if (frame_trace_lines_ < 64) {
        ++frame_trace_lines_;
        emu_.Log(LogLevel::Info, "[D3D][TRACE] " + detail);
    }
}

void D3DDeviceState::TraceFirstUntexturedFrame(const std::string& detail) {
    if (created_textures_ > 0 || untex_trace_done_) return;
    if (untex_trace_lines_ < 16) {
        ++untex_trace_lines_;
        emu_.Log(LogLevel::Info, "[D3D][UNTEX] " + detail);
    }
}

void D3DDeviceState::EmitBackbufferQuadIfNeeded() {
    if (!has_backbuffer_content_ || backbuffer_emitted_this_frame_ || bb_tex_handle_ == 0) return;
    auto* rb = emu_.RenderBackend();
    if (!rb) return;
    if (!frame_begun_) {
        rb->BeginFrame(1, 0xFF000000U, 1.0f);
        frame_begun_ = true;
    }

    D3DDrawCommand cmd;
    cmd.primitive_type = D3DPrimitiveKind::TriangleList;
    cmd.is_2d_rhw = true;
    cmd.blend_mode = BlendMode::Opaque;
    cmd.alpha_blend_enable = false;
    cmd.texture = bb_tex_handle_;
    cmd.color_op = 4;    // D3DTOP_MODULATE
    cmd.color_arg1 = 2;  // D3DTA_TEXTURE
    cmd.color_arg2 = 0;  // D3DTA_DIFFUSE
    cmd.alpha_op = 2;    // D3DTOP_SELECTARG1
    cmd.alpha_arg1 = 2;  // D3DTA_TEXTURE
    cmd.alpha_arg2 = 0;
    cmd.address_u = 3;   // CLAMP
    cmd.address_v = 3;   // CLAMP
    cmd.viewport_x = 0;
    cmd.viewport_y = 0;
    cmd.viewport_width = bb_w_;
    cmd.viewport_height = bb_h_;
    cmd.backbuffer_width = bb_w_;
    cmd.backbuffer_height = bb_h_;
    cmd.mvp = IdentityMatrix();

    const float fw = static_cast<float>(bb_w_);
    const float fh = static_cast<float>(bb_h_);
    MetalVertex v0{{0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f}};
    MetalVertex v1{{fw,   0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 0.0f}};
    MetalVertex v2{{0.0f, fh,   0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 1.0f}};
    MetalVertex v3{{fw,   fh,   0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 1.0f}};
    cmd.vertices = {v0, v1, v2, v3};
    cmd.indices = {0, 1, 2, 1, 3, 2};
    rb->SubmitDrawCommand(cmd);
    backbuffer_emitted_this_frame_ = true;
    ++frame_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
}

void D3DDeviceState::SetRenderState(uint32_t state, uint32_t value) {
    render_states_[state] = value;
}

uint32_t D3DDeviceState::GetRenderState(uint32_t state) const {
    auto it = render_states_.find(state);
    return (it != render_states_.end()) ? it->second : 0;
}

void D3DDeviceState::SetTextureStageState(uint32_t stage, uint32_t type, uint32_t value) {
    if (stage >= tss_states_.size()) return;
    tss_states_[stage][type] = value;
    if (type == kD3dTssAddressU) {
        sampler_addr_u_[stage] = value;
    } else if (type == kD3dTssAddressV) {
        sampler_addr_v_[stage] = value;
    }
}

uint32_t D3DDeviceState::GetTextureStageState(uint32_t stage, uint32_t type) const {
    if (stage >= tss_states_.size()) return 0;
    auto it = tss_states_[stage].find(type);
    return (it != tss_states_[stage].end()) ? it->second : 0;
}

void D3DDeviceState::SetSamplerAddressMode(uint32_t stage, bool is_v, uint32_t value) {
    if (stage >= sampler_addr_u_.size()) return;
    if (is_v) {
        sampler_addr_v_[stage] = value;
    } else {
        sampler_addr_u_[stage] = value;
    }
}

void D3DDeviceState::SetTexture(uint32_t stage, std::shared_ptr<D3DTextureImpl> tex) {
    if (stage < bound_textures_.size()) {
        bound_textures_[stage] = std::move(tex);
    }
}

std::shared_ptr<D3DTextureImpl> D3DDeviceState::GetTexture(uint32_t stage) const {
    if (stage < bound_textures_.size()) {
        return bound_textures_[stage];
    }
    return nullptr;
}

void D3DDeviceState::SetTransform(uint32_t state, const std::array<float, 16>& mat) {
    if (state == 2) view_mat_ = mat;                       // D3DTS_VIEW
    else if (state == 3) proj_mat_ = mat;                  // D3DTS_PROJECTION
    else if (state == 256 || state == 0) world_mat_ = mat; // D3DTS_WORLD
}

void D3DDeviceState::MultiplyTransform(uint32_t state, const std::array<float, 16>& mat) {
    if (state == 2) view_mat_ = MulMatrix(mat, view_mat_);
    else if (state == 3) proj_mat_ = MulMatrix(mat, proj_mat_);
    else if (state == 256 || state == 0) world_mat_ = MulMatrix(mat, world_mat_);
}

std::array<float, 16> D3DDeviceState::GetTransform(uint32_t state) const {
    if (state == 2) return view_mat_;
    if (state == 3) return proj_mat_;
    return world_mat_;
}

void D3DDeviceState::SetViewport(uint32_t x, uint32_t y, uint32_t w, uint32_t h, float min_z, float max_z) {
    vp_x_ = x;
    vp_y_ = y;
    vp_w_ = std::max<uint32_t>(1, w);
    vp_h_ = std::max<uint32_t>(1, h);
    vp_min_z_ = min_z;
    vp_max_z_ = max_z;
}

void D3DDeviceState::SetStreamSource(uint32_t stream, std::shared_ptr<D3DBufferImpl> vb,
                                     uint32_t offset, uint32_t stride) {
    if (stream < streams_.size()) {
        streams_[stream] = StreamSourceBinding{std::move(vb), offset, stride};
    }
}

void D3DDeviceState::SetIndices(std::shared_ptr<D3DBufferImpl> ib, uint32_t base_vertex_index) {
    bound_ib_ = std::move(ib);
    ib_base_vertex_ = static_cast<int32_t>(base_vertex_index);
}

void D3DDeviceState::Clear(uint32_t flags, uint32_t argb, float z, uint32_t rect_count) {
    TraceFirstTexturedFrame("Clear(flags=0x" + std::to_string(flags) +
                            ", rects=" + std::to_string(rect_count) + ")");
    // D3DCLEAR_TARGET = 1. Z-only or sub-rect clears must never discard prior draw commands!
    if ((flags & 1U) == 0 || rect_count > 0) {
        if (!frame_begun_) {
            if (auto* rb = emu_.RenderBackend()) {
                rb->BeginFrame(flags, argb, z);
                frame_begun_ = true;
            }
        }
        return;
    }

    has_backbuffer_content_ = false;
    backbuffer_emitted_this_frame_ = false;
    frame_draw_calls_ = 0;
    if (auto* rb = emu_.RenderBackend()) {
        rb->BeginFrame(flags, argb, z);
        frame_begun_ = true;
    }
}

void D3DDeviceState::BeginScene() {
    if (!logged_first_begin_scene_) {
        logged_first_begin_scene_ = true;
        emu_.Log(LogLevel::Info, "[D3D] First BeginScene");
    }
    if (!frame_begun_) {
        if (auto* rb = emu_.RenderBackend()) {
            rb->BeginFrame(1, 0xFF000000U, 1.0f);
        }
        frame_begun_ = true;
    }
    EmitBackbufferQuadIfNeeded();
}

void D3DDeviceState::EndScene() {
}

void D3DDeviceState::NotifyTextureCreated(uint32_t width, uint32_t height, uint32_t format) {
    ++created_textures_;
    if (created_textures_ == 1) {
        emu_.Log(LogLevel::Info,
                 "[D3D] First CreateTexture (" + std::to_string(width) + "x" +
                     std::to_string(height) + ", fmt=" + std::to_string(format) + ")");
    }
}

void D3DDeviceState::Present() {
    if (has_backbuffer_content_ && !backbuffer_emitted_this_frame_) {
        EmitBackbufferQuadIfNeeded();
    }
    ++present_count_;
    if (present_count_ == 1) {
        emu_.Log(LogLevel::Info,
                 "[D3D] First Present (" + std::to_string(vp_w_) + "x" + std::to_string(vp_h_) +
                     ", DrawCalls=" + std::to_string(draw_calls_in_window_) +
                     ", ActiveTextures=" + std::to_string(created_textures_) + ")");
    } else if (present_count_ % 60 == 0) {
        emu_.Log(LogLevel::Info,
                 "[D3D][STATS] Present=" + std::to_string(present_count_) +
                     " DrawCalls=" + std::to_string(draw_calls_in_window_) +
                     " (total=" + std::to_string(total_draw_calls_) + ")" +
                     " ActiveTextures=" + std::to_string(created_textures_));
        draw_calls_in_window_ = 0;
    }
    if (frame_trace_active_ && !frame_trace_done_) {
        frame_trace_done_ = true;
        frame_trace_active_ = false;
        emu_.Log(LogLevel::Info,
                 "[D3D][TRACE] End first textured frame (Present=" + std::to_string(present_count_) +
                     ", frameDrawCalls=" + std::to_string(frame_draw_calls_) + ")");
    }
    if (created_textures_ == 0 && untex_trace_lines_ > 0 && !untex_trace_done_) {
        untex_trace_done_ = true;
        emu_.Log(LogLevel::Info,
                 "[D3D][UNTEX] End first untextured frame (Present=" + std::to_string(present_count_) +
                     ", frameDrawCalls=" + std::to_string(frame_draw_calls_) + ")");
    }
    if (auto* rb = emu_.RenderBackend()) {
        rb->EndFrameAndPresent();
    }
    frame_begun_ = false;
    backbuffer_emitted_this_frame_ = false;
    frame_draw_calls_ = 0;
    PumpDirectSoundFrame(emu_, 735);  // ~44100Hz / 60fps
    emu_.AdvanceVirtualClockMs(16);
    emu_.NotifyFrameBoundary();
}

BlendMode D3DDeviceState::ResolveBlendMode() const {
    if (GetRenderState(kD3dRsAlphaBlendEnable) == 0) {
        return BlendMode::Opaque;
    }
    uint32_t src = GetRenderState(kD3dRsSrcBlend);
    uint32_t dst = GetRenderState(kD3dRsDestBlend);
    // D3DBLEND_ZERO=1, ONE=2, SRCCOLOR=3, SRCALPHA=5, INVSRCALPHA=6, DESTCOLOR=9
    if (src == 2 && dst == 1) {
        return BlendMode::Opaque;
    }
    if ((src == 5 && dst == 2) || (src == 2 && dst == 2)) {
        return BlendMode::Additive;
    }
    if ((src == 9 && dst == 1) || (src == 1 && dst == 3)) {
        return BlendMode::Multiply;
    }
    return BlendMode::AlphaBlend;
}

std::array<float, 16> D3DDeviceState::ComputeMvp() const {
    return MulMatrix(MulMatrix(world_mat_, view_mat_), proj_mat_);
}

uint32_t D3DDeviceState::ComputeVertexCount(uint32_t prim_type, uint32_t prim_count) {
    switch (prim_type) {
        case 1: return prim_count;          // POINTLIST
        case 2: return prim_count * 2;      // LINELIST
        case 3: return prim_count + 1;      // LINESTRIP
        case 4: return prim_count * 3;      // TRIANGLELIST
        case 5: return prim_count + 2;      // TRIANGLESTRIP
        case 6: return prim_count + 2;      // TRIANGLEFAN
        default: return prim_count * 3;
    }
}

uint32_t D3DDeviceState::ComputeFvfStride(uint32_t fvf) {
    uint32_t stride = 0;
    uint32_t pos = fvf & 0x00EU;
    if (pos == kD3dFvfXyzRhw) stride += 16;
    else if (pos == kD3dFvfXyz) stride += 12;
    else if (pos != 0) stride += 12 + ((pos - kD3dFvfXyzRhw) / 2) * 4;
    if (fvf & kD3dFvfNormal) stride += 12;
    if (fvf & kD3dFvfPsize) stride += 4;
    if (fvf & kD3dFvfDiffuse) stride += 4;
    if (fvf & kD3dFvfSpecular) stride += 4;
    uint32_t tex_count = (fvf & kD3dFvfTexCountMask) >> kD3dFvfTexCountShift;
    stride += tex_count * 8;
    return stride;
}

void D3DDeviceState::ParseVertices(uint32_t fvf, uint64_t addr, uint32_t count, uint32_t stride,
                                   std::vector<MetalVertex>& out_verts, bool& out_is_rhw) const {
    out_verts.clear();
    out_verts.reserve(count);
    uint32_t eff_fvf = fvf;
    uint32_t actual_stride = (stride != 0) ? stride : ComputeFvfStride(eff_fvf);
    if (eff_fvf == 0) {
        if (actual_stride == 28) {
            eff_fvf = kD3dFvfXyzRhw | kD3dFvfDiffuse | (1U << kD3dFvfTexCountShift);
        } else if (actual_stride == 24) {
            eff_fvf = kD3dFvfXyzRhw | (1U << kD3dFvfTexCountShift);
        } else {
            eff_fvf = kD3dFvfXyz | kD3dFvfDiffuse | (1U << kD3dFvfTexCountShift);
        }
    }
    uint32_t pos = eff_fvf & 0x00EU;
    out_is_rhw = (pos == kD3dFvfXyzRhw);
    if (actual_stride == 0) actual_stride = 24;

    const auto& mem = emu_.Memory();
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t base = addr + static_cast<uint64_t>(i) * actual_stride;
        uint64_t off = 0;
        MetalVertex v{};
        if (out_is_rhw) {
            v.pos[0] = ReadF32(mem, base + 0);
            v.pos[1] = ReadF32(mem, base + 4);
            v.pos[2] = ReadF32(mem, base + 8);
            v.pos[3] = ReadF32(mem, base + 12);
            off += 16;
        } else if (pos == kD3dFvfXyz) {
            v.pos[0] = ReadF32(mem, base + 0);
            v.pos[1] = ReadF32(mem, base + 4);
            v.pos[2] = ReadF32(mem, base + 8);
            v.pos[3] = 1.0f;
            off += 12;
        } else if (pos != 0) {
            v.pos[0] = ReadF32(mem, base + 0);
            v.pos[1] = ReadF32(mem, base + 4);
            v.pos[2] = ReadF32(mem, base + 8);
            v.pos[3] = 1.0f;
            off += 12 + ((pos - kD3dFvfXyzRhw) / 2) * 4;
        }
        if (eff_fvf & kD3dFvfNormal) off += 12;
        if (eff_fvf & kD3dFvfPsize) off += 4;
        if (eff_fvf & kD3dFvfDiffuse) {
            uint32_t argb = mem.ReadU32(base + off);
            // D3DCOLOR is 0xAARRGGBB -> little-endian [B, G, R, A]
            v.color[0] = static_cast<float>((argb >> 16) & 0xFFU) / 255.0f;  // R
            v.color[1] = static_cast<float>((argb >> 8) & 0xFFU) / 255.0f;   // G
            v.color[2] = static_cast<float>(argb & 0xFFU) / 255.0f;          // B
            v.color[3] = static_cast<float>((argb >> 24) & 0xFFU) / 255.0f;  // A
            off += 4;
        } else {
            v.color[0] = v.color[1] = v.color[2] = v.color[3] = 1.0f;
        }
        if (eff_fvf & kD3dFvfSpecular) off += 4;
        uint32_t tex_count = (eff_fvf & kD3dFvfTexCountMask) >> kD3dFvfTexCountShift;
        if (tex_count > 0) {
            v.uv[0] = ReadF32(mem, base + off);
            v.uv[1] = ReadF32(mem, base + off + 4);
        }
        out_verts.push_back(v);
    }
}

void D3DDeviceState::ExpandTrianglesIfNeeded(uint32_t prim_type, const std::vector<MetalVertex>& verts,
                                             const std::vector<uint16_t>& raw_indices,
                                             D3DDrawCommand& out_cmd) const {
    out_cmd.vertices = verts;
    const size_t n = raw_indices.empty() ? verts.size() : raw_indices.size();
    if (prim_type == 4) {
        out_cmd.primitive_type = D3DPrimitiveKind::TriangleList;
        out_cmd.indices = raw_indices;
        return;
    }
    if (prim_type == 5 && n >= 3) {
        // TRIANGLESTRIP -> TRIANGLELIST
        out_cmd.primitive_type = D3DPrimitiveKind::TriangleList;
        out_cmd.indices.reserve((n - 2) * 3);
        for (size_t i = 0; i + 2 < n; ++i) {
            uint16_t i0 = raw_indices.empty() ? static_cast<uint16_t>(i) : raw_indices[i];
            uint16_t i1 = raw_indices.empty() ? static_cast<uint16_t>(i + 1) : raw_indices[i + 1];
            uint16_t i2 = raw_indices.empty() ? static_cast<uint16_t>(i + 2) : raw_indices[i + 2];
            if ((i & 1) == 0) {
                out_cmd.indices.push_back(i0);
                out_cmd.indices.push_back(i1);
                out_cmd.indices.push_back(i2);
            } else {
                out_cmd.indices.push_back(i1);
                out_cmd.indices.push_back(i0);
                out_cmd.indices.push_back(i2);
            }
        }
        return;
    }
    if (prim_type == 6 && n >= 3) {
        // TRIANGLEFAN -> TRIANGLELIST
        out_cmd.primitive_type = D3DPrimitiveKind::TriangleList;
        out_cmd.indices.reserve((n - 2) * 3);
        uint16_t root = raw_indices.empty() ? 0 : raw_indices[0];
        for (size_t i = 1; i + 1 < n; ++i) {
            uint16_t i1 = raw_indices.empty() ? static_cast<uint16_t>(i) : raw_indices[i];
            uint16_t i2 = raw_indices.empty() ? static_cast<uint16_t>(i + 1) : raw_indices[i + 1];
            out_cmd.indices.push_back(root);
            out_cmd.indices.push_back(i1);
            out_cmd.indices.push_back(i2);
        }
        return;
    }
    out_cmd.primitive_type = static_cast<D3DPrimitiveKind>(prim_type);
    out_cmd.indices = raw_indices;
}

void D3DDeviceState::PopulateCommonDrawState(D3DDrawCommand& cmd) const {
    cmd.blend_mode = ResolveBlendMode();
    cmd.alpha_blend_enable = GetRenderState(kD3dRsAlphaBlendEnable) != 0;
    cmd.src_blend = GetRenderState(kD3dRsSrcBlend);
    if (cmd.src_blend == 0) cmd.src_blend = 5;
    cmd.dst_blend = GetRenderState(kD3dRsDestBlend);
    if (cmd.dst_blend == 0) cmd.dst_blend = 6;
    cmd.blend_op = GetRenderState(kD3dRsBlendOp);
    if (cmd.blend_op == 0) cmd.blend_op = 1;

    cmd.color_op = GetTextureStageState(0, kD3dTssColorOp);
    if (cmd.color_op == 0) cmd.color_op = 4;
    cmd.color_arg1 = GetTextureStageState(0, kD3dTssColorArg1);
    cmd.color_arg2 = GetTextureStageState(0, kD3dTssColorArg2);
    cmd.alpha_op = GetTextureStageState(0, kD3dTssAlphaOp);
    if (cmd.alpha_op == 0) cmd.alpha_op = 4;
    cmd.alpha_arg1 = GetTextureStageState(0, kD3dTssAlphaArg1);
    cmd.alpha_arg2 = GetTextureStageState(0, kD3dTssAlphaArg2);
    cmd.address_u = sampler_addr_u_[0] ? sampler_addr_u_[0] : 1;
    cmd.address_v = sampler_addr_v_[0] ? sampler_addr_v_[0] : 1;

    cmd.texture = (cmd.color_op == 1) ? 0 : (bound_textures_[0] ? bound_textures_[0]->backend_handle : 0);
    cmd.alpha_test_enable = GetRenderState(kD3dRsAlphaTestEnable) != 0;
    cmd.alpha_ref = static_cast<float>(GetRenderState(kD3dRsAlphaRef) & 0xFFU) / 255.0f;
    cmd.alpha_func = GetRenderState(kD3dRsAlphaFunc);
    if (cmd.alpha_func == 0) cmd.alpha_func = 7;
    cmd.texture_factor = GetRenderState(kD3dRsTextureFactor);
    cmd.z_enable = GetRenderState(kD3dRsZEnable) != 0;
    cmd.z_write_enable = GetRenderState(kD3dRsZWriteEnable) != 0;
    cmd.fog_enable = GetRenderState(kD3dRsFogEnable) != 0;
    cmd.fog_color = GetRenderState(kD3dRsFogColor);
    cmd.fog_start = BitsToF32(GetRenderState(kD3dRsFogStart));
    cmd.fog_end = BitsToF32(GetRenderState(kD3dRsFogEnd));
    cmd.viewport_x = vp_x_;
    cmd.viewport_y = vp_y_;
    cmd.viewport_width = vp_w_;
    cmd.viewport_height = vp_h_;
    cmd.backbuffer_width = bb_w_;
    cmd.backbuffer_height = bb_h_;
    cmd.mvp = ComputeMvp();
}

void D3DDeviceState::DrawPrimitive(uint32_t prim_type, uint32_t start_vertex, uint32_t prim_count) {
    auto* rb = emu_.RenderBackend();
    const auto& s0 = streams_[0];
    if (!rb || !s0.vb || s0.vb->guest_buf == 0) return;

    EmitBackbufferQuadIfNeeded();
    uint32_t fvf = (current_fvf_ != 0) ? current_fvf_ : s0.vb->fvf;
    uint32_t stride = (s0.stride != 0) ? s0.stride : ComputeFvfStride(fvf);
    uint32_t vcount = ComputeVertexCount(prim_type, prim_count);
    uint64_t addr = s0.vb->guest_buf + s0.offset_bytes + static_cast<uint64_t>(start_vertex) * stride;

    D3DDrawCommand cmd;
    std::vector<MetalVertex> verts;
    ParseVertices(fvf, addr, vcount, stride, verts, cmd.is_2d_rhw);
    ExpandTrianglesIfNeeded(prim_type, verts, {}, cmd);
    PopulateCommonDrawState(cmd);
    rb->SubmitDrawCommand(cmd);
    ++frame_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
    std::string trace_msg = "DrawPrimitive(pt=" + std::to_string(prim_type) +
                            ", count=" + std::to_string(prim_count) +
                            ", fvf=0x" + ([&]() { char b[16]; std::snprintf(b, sizeof(b), "%X", fvf); return std::string(b); }()) +
                            ", tex=" + std::to_string(cmd.texture) +
                            ", blend=" + std::to_string(static_cast<int>(cmd.blend_mode)) + ")";
    TraceFirstTexturedFrame(trace_msg);
    TraceFirstUntexturedFrame(trace_msg);
}

void D3DDeviceState::DrawIndexedPrimitive(uint32_t prim_type, int32_t base_vertex_idx, uint32_t /*min_idx*/,
                                          uint32_t num_verts, uint32_t start_idx, uint32_t prim_count) {
    auto* rb = emu_.RenderBackend();
    const auto& s0 = streams_[0];
    if (!rb || !s0.vb || !bound_ib_ || s0.vb->guest_buf == 0 || bound_ib_->guest_buf == 0) return;

    EmitBackbufferQuadIfNeeded();
    uint32_t fvf = (current_fvf_ != 0) ? current_fvf_ : s0.vb->fvf;
    uint32_t stride = (s0.stride != 0) ? s0.stride : ComputeFvfStride(fvf);
    uint32_t icount = ComputeVertexCount(prim_type, prim_count);
    size_t idx_sz = (bound_ib_->format == 102) ? 4 : 2;  // D3DFMT_INDEX32=102, INDEX16=101

    std::vector<uint16_t> indices(icount);
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < icount; ++i) {
        uint64_t p = bound_ib_->guest_buf + static_cast<uint64_t>(start_idx + i) * idx_sz;
        uint32_t v = (idx_sz == 4) ? emu_.Memory().ReadU32(p) : emu_.Memory().ReadU16(p);
        indices[i] = static_cast<uint16_t>(v);
        max_index = std::max(max_index, v & 0xFFFFU);
    }

    uint32_t verts_to_read = std::max<uint32_t>(num_verts, max_index + 1);
    int64_t v_base = static_cast<int64_t>(s0.vb->guest_buf) + s0.offset_bytes +
                     static_cast<int64_t>(base_vertex_idx) * stride;
    D3DDrawCommand cmd;
    std::vector<MetalVertex> verts;
    ParseVertices(fvf, static_cast<uint64_t>(std::max<int64_t>(0, v_base)), verts_to_read, stride, verts, cmd.is_2d_rhw);
    ExpandTrianglesIfNeeded(prim_type, verts, indices, cmd);
    PopulateCommonDrawState(cmd);
    rb->SubmitDrawCommand(cmd);
    ++frame_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
    std::string trace_msg = "DrawIndexedPrimitive(pt=" + std::to_string(prim_type) +
                            ", count=" + std::to_string(prim_count) +
                            ", fvf=0x" + ([&]() { char b[16]; std::snprintf(b, sizeof(b), "%X", fvf); return std::string(b); }()) +
                            ", tex=" + std::to_string(cmd.texture) +
                            ", blend=" + std::to_string(static_cast<int>(cmd.blend_mode)) + ")";
    TraceFirstTexturedFrame(trace_msg);
    TraceFirstUntexturedFrame(trace_msg);
}

void D3DDeviceState::DrawPrimitiveUP(uint32_t prim_type, uint32_t prim_count,
                                     uint64_t vertex_data_ptr, uint32_t stride) {
    auto* rb = emu_.RenderBackend();
    if (!rb || vertex_data_ptr == 0) return;

    EmitBackbufferQuadIfNeeded();
    uint32_t vcount = ComputeVertexCount(prim_type, prim_count);
    D3DDrawCommand cmd;
    std::vector<MetalVertex> verts;
    ParseVertices(current_fvf_, vertex_data_ptr, vcount, stride, verts, cmd.is_2d_rhw);
    ExpandTrianglesIfNeeded(prim_type, verts, {}, cmd);
    PopulateCommonDrawState(cmd);
    rb->SubmitDrawCommand(cmd);
    ++frame_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
    std::string v0_desc;
    if (!cmd.vertices.empty()) {
        char vb[96];
        std::snprintf(vb, sizeof(vb), " v0=(%.1f,%.1f,uv=%.2f,%.2f,a=%.2f)",
                      cmd.vertices[0].pos[0], cmd.vertices[0].pos[1],
                      cmd.vertices[0].uv[0], cmd.vertices[0].uv[1],
                      cmd.vertices[0].color[3]);
        v0_desc = vb;
    }
    std::string trace_msg = "DrawPrimitiveUP(pt=" + std::to_string(prim_type) +
                            ", count=" + std::to_string(prim_count) +
                            ", fvf=0x" + ([&]() { char b[16]; std::snprintf(b, sizeof(b), "%X", current_fvf_); return std::string(b); }()) +
                            ", tex=" + std::to_string(cmd.texture) +
                            ", blend=" + std::to_string(static_cast<int>(cmd.blend_mode)) + ")" + v0_desc;
    TraceFirstTexturedFrame(trace_msg);
    TraceFirstUntexturedFrame(trace_msg);
}

void D3DDeviceState::DrawIndexedPrimitiveUP(uint32_t prim_type, uint32_t /*min_idx*/, uint32_t num_verts,
                                            uint32_t prim_count, uint64_t index_data_ptr, uint32_t index_fmt,
                                            uint64_t vertex_data_ptr, uint32_t stride) {
    auto* rb = emu_.RenderBackend();
    if (!rb || !vertex_data_ptr || !index_data_ptr) return;

    EmitBackbufferQuadIfNeeded();
    uint32_t icount = ComputeVertexCount(prim_type, prim_count);
    size_t idx_sz = (index_fmt == 102) ? 4 : 2;
    std::vector<uint16_t> indices(icount);
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < icount; ++i) {
        uint64_t p = index_data_ptr + static_cast<uint64_t>(i) * idx_sz;
        uint32_t v = (idx_sz == 4) ? emu_.Memory().ReadU32(p) : emu_.Memory().ReadU16(p);
        indices[i] = static_cast<uint16_t>(v);
        max_index = std::max(max_index, v & 0xFFFFU);
    }

    uint32_t verts_to_read = std::max<uint32_t>(num_verts, max_index + 1);
    D3DDrawCommand cmd;
    std::vector<MetalVertex> verts;
    ParseVertices(current_fvf_, vertex_data_ptr, verts_to_read, stride, verts, cmd.is_2d_rhw);
    ExpandTrianglesIfNeeded(prim_type, verts, indices, cmd);
    PopulateCommonDrawState(cmd);
    rb->SubmitDrawCommand(cmd);
    ++frame_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
    std::string trace_msg = "DrawIndexedPrimitiveUP(pt=" + std::to_string(prim_type) +
                            ", count=" + std::to_string(prim_count) +
                            ", fvf=0x" + ([&]() { char b[16]; std::snprintf(b, sizeof(b), "%X", current_fvf_); return std::string(b); }()) +
                            ", tex=" + std::to_string(cmd.texture) +
                            ", blend=" + std::to_string(static_cast<int>(cmd.blend_mode)) + ")";
    TraceFirstTexturedFrame(trace_msg);
    TraceFirstUntexturedFrame(trace_msg);
}

uint32_t D3DDeviceState::BytesPerPixel(uint32_t d3dfmt) {
    switch (d3dfmt) {
        case kD3dFmtA8:
        case kD3dFmtL8:
            return 1;
        case kD3dFmtA4R4G4B4:
        case kD3dFmtX4R4G4B4:
        case kD3dFmtA1R5G5B5:
        case kD3dFmtX1R5G5B5:
        case kD3dFmtR5G6B5:
        case kD3dFmtA8L8:
            return 2;
        case kD3dFmtR8G8B8:
            return 3;
        default:
            return 4;
    }
}

bool D3DDeviceState::IsSupportedFormat(uint32_t d3dfmt) {
    switch (d3dfmt) {
        case kD3dFmtR8G8B8:
        case kD3dFmtA8R8G8B8:
        case kD3dFmtX8R8G8B8:
        case kD3dFmtR5G6B5:
        case kD3dFmtX1R5G5B5:
        case kD3dFmtA1R5G5B5:
        case kD3dFmtA4R4G4B4:
        case kD3dFmtA8:
        case kD3dFmtX4R4G4B4:
        case kD3dFmtA8B8G8R8:
        case kD3dFmtX8B8G8R8:
        case kD3dFmtL8:
        case kD3dFmtA8L8:
        case 70:  // D3DFMT_D16_LOCKABLE
        case 71:  // D3DFMT_D32
        case 73:  // D3DFMT_D15S1
        case 75:  // D3DFMT_D24S8
        case 77:  // D3DFMT_D24X8
        case 80:  // D3DFMT_D16
            return true;
        default:
            return false;
    }
}

void D3DDeviceState::ConvertTextureToRgba8888(uint32_t d3dfmt, const uint8_t* src, uint32_t pitch,
                                              uint32_t w, uint32_t h, std::vector<uint8_t>& out_rgba) {
    out_rgba.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = src + static_cast<size_t>(y) * pitch;
        uint8_t* dst = out_rgba.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x) {
            if (d3dfmt == kD3dFmtA8R8G8B8 || d3dfmt == kD3dFmtX8R8G8B8) {
                uint8_t b = row[x * 4 + 0];
                uint8_t g = row[x * 4 + 1];
                uint8_t r = row[x * 4 + 2];
                uint8_t a = (d3dfmt == kD3dFmtX8R8G8B8) ? 255 : row[x * 4 + 3];
                dst[x * 4 + 0] = r;
                dst[x * 4 + 1] = g;
                dst[x * 4 + 2] = b;
                dst[x * 4 + 3] = a;
            } else if (d3dfmt == kD3dFmtA8B8G8R8 || d3dfmt == kD3dFmtX8B8G8R8) {
                dst[x * 4 + 0] = row[x * 4 + 0];
                dst[x * 4 + 1] = row[x * 4 + 1];
                dst[x * 4 + 2] = row[x * 4 + 2];
                dst[x * 4 + 3] = (d3dfmt == kD3dFmtX8B8G8R8) ? 255 : row[x * 4 + 3];
            } else if (d3dfmt == kD3dFmtA4R4G4B4 || d3dfmt == kD3dFmtX4R4G4B4) {
                uint16_t p = static_cast<uint16_t>(row[x * 2] | (row[x * 2 + 1] << 8));
                dst[x * 4 + 0] = static_cast<uint8_t>(((p >> 8) & 0xF) * 17);
                dst[x * 4 + 1] = static_cast<uint8_t>(((p >> 4) & 0xF) * 17);
                dst[x * 4 + 2] = static_cast<uint8_t>((p & 0xF) * 17);
                dst[x * 4 + 3] = (d3dfmt == kD3dFmtX4R4G4B4) ? 255 : static_cast<uint8_t>(((p >> 12) & 0xF) * 17);
            } else if (d3dfmt == kD3dFmtA1R5G5B5 || d3dfmt == kD3dFmtX1R5G5B5) {
                uint16_t p = static_cast<uint16_t>(row[x * 2] | (row[x * 2 + 1] << 8));
                dst[x * 4 + 0] = static_cast<uint8_t>((((p >> 10) & 0x1F) * 255) / 31);
                dst[x * 4 + 1] = static_cast<uint8_t>((((p >> 5) & 0x1F) * 255) / 31);
                dst[x * 4 + 2] = static_cast<uint8_t>(((p & 0x1F) * 255) / 31);
                dst[x * 4 + 3] = (d3dfmt == kD3dFmtX1R5G5B5) ? 255 : ((p & 0x8000U) ? 255 : 0);
            } else if (d3dfmt == kD3dFmtR5G6B5) {
                uint16_t p = static_cast<uint16_t>(row[x * 2] | (row[x * 2 + 1] << 8));
                dst[x * 4 + 0] = static_cast<uint8_t>((((p >> 11) & 0x1F) * 255) / 31);
                dst[x * 4 + 1] = static_cast<uint8_t>((((p >> 5) & 0x3F) * 255) / 63);
                dst[x * 4 + 2] = static_cast<uint8_t>(((p & 0x1F) * 255) / 31);
                dst[x * 4 + 3] = 255;
            } else if (d3dfmt == kD3dFmtR8G8B8) {
                dst[x * 4 + 0] = row[x * 3 + 2];
                dst[x * 4 + 1] = row[x * 3 + 1];
                dst[x * 4 + 2] = row[x * 3 + 0];
                dst[x * 4 + 3] = 255;
            } else if (d3dfmt == kD3dFmtA8) {
                dst[x * 4 + 0] = 255;
                dst[x * 4 + 1] = 255;
                dst[x * 4 + 2] = 255;
                dst[x * 4 + 3] = row[x];
            } else if (d3dfmt == kD3dFmtL8) {
                uint8_t l = row[x];
                dst[x * 4 + 0] = l;
                dst[x * 4 + 1] = l;
                dst[x * 4 + 2] = l;
                dst[x * 4 + 3] = 255;
            } else if (d3dfmt == kD3dFmtA8L8) {
                uint8_t l = row[x * 2 + 0];
                uint8_t a = row[x * 2 + 1];
                dst[x * 4 + 0] = l;
                dst[x * 4 + 1] = l;
                dst[x * 4 + 2] = l;
                dst[x * 4 + 3] = a;
            } else {
                dst[x * 4 + 0] = row[x * 4 + 2];
                dst[x * 4 + 1] = row[x * 4 + 1];
                dst[x * 4 + 2] = row[x * 4 + 0];
                dst[x * 4 + 3] = row[x * 4 + 3];
            }
        }
    }
}

void D3DDeviceState::ConvertRgba8888ToTextureFormat(uint32_t d3dfmt, const uint8_t* rgba,
                                                  uint32_t w, uint32_t h,
                                                  uint8_t* dst, uint32_t dst_pitch) {
    if (!rgba || !dst || w == 0 || h == 0) return;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srow = rgba + static_cast<size_t>(y) * w * 4;
        uint8_t* drow = dst + static_cast<size_t>(y) * dst_pitch;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r = srow[x * 4 + 0];
            uint8_t g = srow[x * 4 + 1];
            uint8_t b = srow[x * 4 + 2];
            uint8_t a = srow[x * 4 + 3];
            if (d3dfmt == kD3dFmtA8R8G8B8 || d3dfmt == kD3dFmtX8R8G8B8) {
                drow[x * 4 + 0] = b;
                drow[x * 4 + 1] = g;
                drow[x * 4 + 2] = r;
                drow[x * 4 + 3] = (d3dfmt == kD3dFmtX8R8G8B8) ? 255 : a;
            } else if (d3dfmt == kD3dFmtA8B8G8R8 || d3dfmt == kD3dFmtX8B8G8R8) {
                drow[x * 4 + 0] = r;
                drow[x * 4 + 1] = g;
                drow[x * 4 + 2] = b;
                drow[x * 4 + 3] = (d3dfmt == kD3dFmtX8B8G8R8) ? 255 : a;
            } else if (d3dfmt == kD3dFmtA4R4G4B4 || d3dfmt == kD3dFmtX4R4G4B4) {
                uint8_t a4 = (d3dfmt == kD3dFmtX4R4G4B4) ? 0xF : static_cast<uint8_t>(a >> 4);
                uint16_t p = static_cast<uint16_t>(
                    ((static_cast<uint16_t>(a4) & 0xFU) << 12) |
                    ((static_cast<uint16_t>(r >> 4) & 0xFU) << 8) |
                    ((static_cast<uint16_t>(g >> 4) & 0xFU) << 4) |
                    (static_cast<uint16_t>(b >> 4) & 0xFU));
                drow[x * 2 + 0] = static_cast<uint8_t>(p & 0xFFU);
                drow[x * 2 + 1] = static_cast<uint8_t>((p >> 8) & 0xFFU);
            } else if (d3dfmt == kD3dFmtA1R5G5B5 || d3dfmt == kD3dFmtX1R5G5B5) {
                uint16_t a1 = (d3dfmt == kD3dFmtX1R5G5B5 || a >= 128) ? 1U : 0U;
                uint16_t p = static_cast<uint16_t>(
                    (a1 << 15) |
                    ((static_cast<uint16_t>(r >> 3) & 0x1FU) << 10) |
                    ((static_cast<uint16_t>(g >> 3) & 0x1FU) << 5) |
                    (static_cast<uint16_t>(b >> 3) & 0x1FU));
                drow[x * 2 + 0] = static_cast<uint8_t>(p & 0xFFU);
                drow[x * 2 + 1] = static_cast<uint8_t>((p >> 8) & 0xFFU);
            } else if (d3dfmt == kD3dFmtR5G6B5) {
                uint16_t p = static_cast<uint16_t>(
                    ((static_cast<uint16_t>(r >> 3) & 0x1FU) << 11) |
                    ((static_cast<uint16_t>(g >> 2) & 0x3FU) << 5) |
                    (static_cast<uint16_t>(b >> 3) & 0x1FU));
                drow[x * 2 + 0] = static_cast<uint8_t>(p & 0xFFU);
                drow[x * 2 + 1] = static_cast<uint8_t>((p >> 8) & 0xFFU);
            } else if (d3dfmt == kD3dFmtR8G8B8) {
                drow[x * 3 + 0] = b;
                drow[x * 3 + 1] = g;
                drow[x * 3 + 2] = r;
            } else if (d3dfmt == kD3dFmtA8) {
                drow[x] = a;
            } else if (d3dfmt == kD3dFmtL8) {
                drow[x] = r;
            } else if (d3dfmt == kD3dFmtA8L8) {
                drow[x * 2 + 0] = r;
                drow[x * 2 + 1] = a;
            } else {
                drow[x * 4 + 0] = b;
                drow[x * 4 + 1] = g;
                drow[x * 4 + 2] = r;
                drow[x * 4 + 3] = a;
            }
        }
    }
}

void D3DDeviceState::ScreenToMetalNdc(float x, float y, uint32_t width, uint32_t height,
                                      float& out_ndc_x, float& out_ndc_y) {
    float fw = static_cast<float>(std::max<uint32_t>(1, width));
    float fh = static_cast<float>(std::max<uint32_t>(1, height));
    out_ndc_x = (x / fw) * 2.0f - 1.0f;
    out_ndc_y = 1.0f - (y / fh) * 2.0f;
}

}  // namespace aetherwin::hle
