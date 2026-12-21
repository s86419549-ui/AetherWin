#include "aetherwin/hle/d3d_common.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/dsound.hpp"

namespace aetherwin::hle {

D3DTextureImpl::~D3DTextureImpl() {
    auto alive = emu_alive.lock();
    if (!alive || !*alive || !owner_emu) {
        return;
    }
    if (backend_handle != 0) {
        if (auto* rb = owner_emu->RenderBackend()) {
            rb->DestroyTexture(backend_handle);
        }
        backend_handle = 0;
        owner_emu->DecrementActiveTextures();
    }
    if (guest_lock_buf != 0) {
        owner_emu->Memory().FreeHeap(guest_lock_buf);
        guest_lock_buf = 0;
    }
}

D3DBufferImpl::~D3DBufferImpl() {
    auto alive = emu_alive.lock();
    if (!alive || !*alive || !owner_emu) {
        return;
    }
    if (guest_buf != 0) {
        owner_emu->Memory().FreeHeap(guest_buf);
        guest_buf = 0;
    }
}

D3DSurfaceImpl::~D3DSurfaceImpl() {
    auto alive = emu_alive.lock();
    if (!alive || !*alive || !owner_emu) {
        return;
    }
    if (backend_handle != 0 && !parent_tex) {
        if (auto* rb = owner_emu->RenderBackend()) {
            rb->DestroyTexture(backend_handle);
        }
        backend_handle = 0;
        owner_emu->DecrementActiveTextures();
    }
    if (guest_lock_buf != 0) {
        owner_emu->Memory().FreeHeap(guest_lock_buf);
        guest_lock_buf = 0;
    }
}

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

uint32_t ResolveEffectiveFvf(uint32_t fvf, uint32_t stride) {
    if (fvf != 0) return fvf;
    if (stride == 28) {
        return kD3dFvfXyzRhw | kD3dFvfDiffuse | (1U << kD3dFvfTexCountShift);
    }
    if (stride == 24) {
        return kD3dFvfXyzRhw | (1U << kD3dFvfTexCountShift);
    }
    return kD3dFvfXyz | kD3dFvfDiffuse | (1U << kD3dFvfTexCountShift);
}

uint32_t ColorFloatToArgb(const float c[4]) {
    auto clamp_u8 = [](float v) -> uint32_t {
        float s = std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f;
        return static_cast<uint32_t>(std::clamp(static_cast<int>(s), 0, 255));
    };
    uint32_t a = clamp_u8(c[3]);
    uint32_t r = clamp_u8(c[0]);
    uint32_t g = clamp_u8(c[1]);
    uint32_t b = clamp_u8(c[2]);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

std::string TransformTypeName(uint32_t state) {
    if (state == 2) return "VIEW(2)";
    if (state == 3) return "PROJECTION(3)";
    if (state == 256 || state == 0) return "WORLD(" + std::to_string(state) + ")";
    if (state >= 257 && state <= 259) return "WORLD" + std::to_string(state - 256) + "(" + std::to_string(state) + ")";
    if (state >= 16 && state <= 23) return "TEXTURE" + std::to_string(state - 16) + "(" + std::to_string(state) + ")";
    return "UNKNOWN(" + std::to_string(state) + ")";
}

std::string ClearFlagsString(uint32_t flags) {
    std::string parts;
    auto add = [&](const char* name) {
        if (!parts.empty()) parts += "|";
        parts += name;
    };
    if (flags & 1U) add("TARGET");
    if (flags & 2U) add("ZBUFFER");
    if (flags & 4U) add("STENCIL");
    if (parts.empty()) parts = "NONE";
    char buf[48];
    std::snprintf(buf, sizeof(buf), "0x%X(%s)", flags, parts.c_str());
    return buf;
}

std::string FormatMatrix4x4(const std::array<float, 16>& m) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "[%.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f]",
                  m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                  m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
    return buf;
}

const char* CmpFuncName(uint32_t f) {
    switch (f) {
        case 1: return "NEVER";
        case 2: return "LESS";
        case 3: return "EQUAL";
        case 4: return "LESSEQUAL";
        case 5: return "GREATER";
        case 6: return "NOTEQUAL";
        case 7: return "GREATEREQUAL";
        case 8: return "ALWAYS";
        default: return "OTHER";
    }
}

const char* CullModeName(uint32_t c) {
    switch (c) {
        case 1: return "NONE";
        case 2: return "CW";
        case 3: return "CCW";
        default: return "OTHER";
    }
}

const char* BlendFactorName(uint32_t b) {
    switch (b) {
        case 1: return "ZERO";
        case 2: return "ONE";
        case 3: return "SRCCOLOR";
        case 4: return "INVSRCCOLOR";
        case 5: return "SRCALPHA";
        case 6: return "INVSRCALPHA";
        case 7: return "DESTALPHA";
        case 8: return "INVDESTALPHA";
        case 9: return "DESTCOLOR";
        case 10: return "INVDESTCOLOR";
        case 11: return "SRCALPHASAT";
        default: return "OTHER";
    }
}

const char* BlendOpName(uint32_t op) {
    switch (op) {
        case 1: return "ADD";
        case 2: return "SUBTRACT";
        case 3: return "REVSUBTRACT";
        case 4: return "MIN";
        case 5: return "MAX";
        default: return "OTHER";
    }
}

const char* TssOpName(uint32_t op) {
    switch (op) {
        case 1: return "DISABLE";
        case 2: return "SELECTARG1";
        case 3: return "SELECTARG2";
        case 4: return "MODULATE";
        case 5: return "MODULATE2X";
        case 6: return "MODULATE4X";
        case 7: return "ADD";
        case 8: return "ADDSIGNED";
        case 10: return "SUBTRACT";
        case 12: return "BLENDDIFFUSEALPHA";
        case 13: return "BLENDTEXTUREALPHA";
        case 14: return "BLENDFACTORALPHA";
        default: return "OTHER";
    }
}

std::string TssArgName(uint32_t arg) {
    const uint32_t base = arg & 0x0FU;
    std::string name;
    switch (base) {
        case 0: name = "DIFFUSE"; break;
        case 1: name = "CURRENT"; break;
        case 2: name = "TEXTURE"; break;
        case 3: name = "TFACTOR"; break;
        case 4: name = "SPECULAR"; break;
        default: name = "ARG(" + std::to_string(base) + ")"; break;
    }
    if (arg & 0x10U) name += "|COMPLEMENT";
    if (arg & 0x20U) name += "|ALPHAREP";
    return name;
}

const char* AddressModeName(uint32_t a) {
    switch (a) {
        case 1: return "WRAP";
        case 2: return "MIRROR";
        case 3: return "CLAMP";
        case 4: return "BORDER";
        default: return "OTHER";
    }
}

struct ScopedD3DTimer {
    Emulator& emu;
    std::chrono::steady_clock::time_point t0;
    explicit ScopedD3DTimer(Emulator& e) noexcept : emu(e), t0(std::chrono::steady_clock::now()) {}
    ~ScopedD3DTimer() {
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - t0).count();
        if (dt > 0) {
            emu.AddD3DTimeNs(static_cast<uint64_t>(dt));
        }
    }
};

}  // namespace

D3DDeviceState::D3DDeviceState(Emulator& emu, uint32_t width, uint32_t height)
    : emu_(emu),
      bb_w_(std::max<uint32_t>(1, width)),
      bb_h_(std::max<uint32_t>(1, height)),
      active_rt_w_(std::max<uint32_t>(1, width)),
      active_rt_h_(std::max<uint32_t>(1, height)),
      vp_w_(std::max<uint32_t>(1, width)),
      vp_h_(std::max<uint32_t>(1, height)) {
    emu_.SetD3DDeviceActive(true);
    world_mat_ = IdentityMatrix();
    view_mat_ = IdentityMatrix();
    proj_mat_ = IdentityMatrix();
    for (auto& tm : tex_mats_) {
        tm = IdentityMatrix();
    }
    render_states_.fill(0);
    for (auto& tss : tss_states_) {
        tss.fill(0);
    }
    render_states_[kD3dRsAlphaBlendEnable] = 0;
    render_states_[kD3dRsSrcBlend] = 5;   // D3DBLEND_SRCALPHA
    render_states_[kD3dRsDestBlend] = 6;  // D3DBLEND_INVSRCALPHA
    render_states_[kD3dRsBlendOp] = 1;    // D3DBLENDOP_ADD
    render_states_[kD3dRsAlphaFunc] = 8;  // D3DCMP_ALWAYS (D3D8/9 default)
    render_states_[kD3dRsTextureFactor] = 0xFFFFFFFFU;
    render_states_[kD3dRsLighting] = 1;   // D3DRS_LIGHTING default TRUE
    render_states_[kD3dRsFogTableMode] = 0;
    render_states_[kD3dRsFogStart] = 0U;
    render_states_[kD3dRsFogEnd] = F32ToBits(1.0f);
    render_states_[kD3dRsFogDensity] = F32ToBits(1.0f);
    render_states_[kD3dRsRangeFogEnable] = 0;
    render_states_[kD3dRsFogVertexMode] = 0;
    render_states_[kD3dRsZEnable] = 1;
    render_states_[kD3dRsZWriteEnable] = 1;
    render_states_[kD3dRsZFunc] = 4;      // D3DCMP_LESSEQUAL
    render_states_[kD3dRsCullMode] = 3;   // D3DCULL_CCW
    tss_states_[0][kD3dTssColorOp] = 4;    // D3DTOP_MODULATE
    tss_states_[0][kD3dTssColorArg1] = 2;  // D3DTA_TEXTURE
    tss_states_[0][kD3dTssColorArg2] = 1;  // D3DTA_CURRENT
    tss_states_[0][kD3dTssAlphaOp] = 4;    // D3DTOP_MODULATE
    tss_states_[0][kD3dTssAlphaArg1] = 2;  // D3DTA_TEXTURE
    tss_states_[0][kD3dTssAlphaArg2] = 1;  // D3DTA_CURRENT
    tss_states_[0][kD3dTssAddressU] = 1;   // D3DTADDRESS_WRAP
    tss_states_[0][kD3dTssAddressV] = 1;   // D3DTADDRESS_WRAP
    for (auto& tss : tss_states_) {
        tss[kD3dTssTextureTransformFlags] = kD3dTtffDisable;
    }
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
    if (active_rt_handle_ == 0) {
        active_rt_w_ = bb_w_;
        active_rt_h_ = bb_h_;
    }
    bb_rgba_.assign(static_cast<size_t>(bb_w_) * bb_h_ * 4, 0);
    if (auto* rb = emu_.RenderBackend()) {
        if (bb_tex_handle_ != 0) {
            rb->DestroyTexture(bb_tex_handle_);
            bb_tex_handle_ = 0;
        }
        rb->Init(bb_w_, bb_h_);
    }
    bb_dirty_ = false;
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

    bb_dirty_ = true;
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

const char* D3DDeviceState::FormatName(uint32_t d3dfmt) {
    switch (d3dfmt) {
        case kD3dFmtUnknown: return "UNKNOWN";
        case kD3dFmtR8G8B8: return "R8G8B8";
        case kD3dFmtA8R8G8B8: return "A8R8G8B8";
        case kD3dFmtX8R8G8B8: return "X8R8G8B8";
        case kD3dFmtR5G6B5: return "R5G6B5";
        case kD3dFmtX1R5G5B5: return "X1R5G5B5";
        case kD3dFmtA1R5G5B5: return "A1R5G5B5";
        case kD3dFmtA4R4G4B4: return "A4R4G4B4";
        case kD3dFmtA8: return "A8";
        case kD3dFmtX4R4G4B4: return "X4R4G4B4";
        case kD3dFmtA8B8G8R8: return "A8B8G8R8";
        case kD3dFmtX8B8G8R8: return "X8B8G8R8";
        case kD3dFmtL8: return "L8";
        case kD3dFmtA8L8: return "A8L8";
        case 70: return "D16_LOCKABLE";
        case 71: return "D32";
        case 73: return "D15S1";
        case 75: return "D24S8";
        case 77: return "D24X8";
        case 80: return "D16";
        default: return "OTHER";
    }
}

const char* D3DDeviceState::PrimitiveTypeName(uint32_t pt) {
    switch (pt) {
        case 1: return "POINTLIST";
        case 2: return "LINELIST";
        case 3: return "LINESTRIP";
        case 4: return "TRIANGLELIST";
        case 5: return "TRIANGLESTRIP";
        case 6: return "TRIANGLEFAN";
        default: return "UNKNOWN";
    }
}

bool D3DDeviceState::IsDumpRecordingOrBuffering() const noexcept {
    return dump_active_this_frame_ || !auto_dump_3d_done_ || !auto_dump_tex20_done_;
}

void D3DDeviceState::EmitFrameDumpLine(const std::string& line) {
    if (!IsDumpRecordingOrBuffering()) return;
    char seq_buf[16];
    std::snprintf(seq_buf, sizeof(seq_buf), "#%04u ", ++dump_seq_);
    std::string tagged = std::string(seq_buf) + line;
    if (dump_active_this_frame_) {
        emu_.Log(LogLevel::Info, "[D3D][DUMP] " + tagged);
    } else if (speculative_frame_lines_.size() < 4096) {
        speculative_frame_lines_.push_back(std::move(tagged));
    }
}

void D3DDeviceState::RecordDumpEvent(const std::string& detail) {
    EmitFrameDumpLine(detail);
}

void D3DDeviceState::RecordDumpStubEvent(const std::string& iface_method, const std::string& detail) {
    EmitFrameDumpLine("[STUB] " + iface_method + (detail.empty() ? "" : (" " + detail)));
}

void D3DDeviceState::LogD3DStub(const std::string& iface_method, const std::string& detail) {
    std::string msg = "[D3D][STUB] " + iface_method + (detail.empty() ? "" : (" " + detail));
    emu_.LogOnceOrCount(LogLevel::Warn, "D3D_STUB:" + iface_method, msg);
    if (IsDumpRecordingOrBuffering()) {
        RecordDumpStubEvent(iface_method, detail);
    }
}

void D3DDeviceState::ActivateFrameDump(const std::string& reason) {
    if (dump_active_this_frame_) return;
    dump_active_this_frame_ = true;
    dump_trigger_reason_ = reason;
    char hdr[256];
    std::snprintf(hdr, sizeof(hdr),
                  "=== FRAME CAPTURE START (reason=%s, Present=%llu, ActiveTextures=%u, BB=%ux%u, VP=(%u,%u,%ux%u)) ===",
                  dump_trigger_reason_.c_str(),
                  static_cast<unsigned long long>(present_count_),
                  created_textures_, bb_w_, bb_h_, vp_x_, vp_y_, vp_w_, vp_h_);
    emu_.Log(LogLevel::Info, std::string("[D3D][DUMP] ") + hdr);
    for (const auto& line : speculative_frame_lines_) {
        emu_.Log(LogLevel::Info, "[D3D][DUMP] " + line);
    }
    speculative_frame_lines_.clear();
}

void D3DDeviceState::CheckPendingDumpTriggersAtFrameStart() {
    if (dump_active_this_frame_ || frame_draw_calls_ > 0 || frame_clear_count_ > 0) {
        return;
    }
    if (emu_.ConsumeD3DFrameDumpRequest()) {
        ActivateFrameDump("MANUAL");
    } else if (auto_dump_tex20_armed_ && !auto_dump_tex20_done_) {
        auto_dump_tex20_armed_ = false;
        auto_dump_tex20_done_ = true;
        ActivateFrameDump("AUTO_ACTIVE_TEXTURES_GE_20");
    }
}

void D3DDeviceState::DumpDrawCall(const char* api_name, uint32_t prim_type, uint32_t prim_count,
                                  uint32_t raw_fvf, uint32_t eff_fvf, uint32_t stride,
                                  const std::string& vb_desc, const std::string& ib_desc,
                                  const std::vector<MetalVertex>& parsed_verts,
                                  const std::vector<uint16_t>& raw_indices,
                                  const D3DDrawCommand& cmd) {
    if (!IsDumpRecordingOrBuffering()) return;

    char head[320];
    std::snprintf(head, sizeof(head),
                  "%s(pt=%u(%s), primCount=%u, fvf=0x%X(%s, raw=0x%X), stride=%u, vb=%s, ib=%s, expandedVerts=%zu, expandedIdx=%zu)",
                  api_name, prim_type, PrimitiveTypeName(prim_type), prim_count,
                  eff_fvf, cmd.is_2d_rhw ? "RHW" : "3D_XYZ", raw_fvf, stride,
                  vb_desc.c_str(), ib_desc.c_str(), cmd.vertices.size(), cmd.indices.size());
    EmitFrameDumpLine(head);

    const auto& t0 = bound_textures_[0];
    if (!t0) {
        EmitFrameDumpLine("  tex0: NULL (effTex=0)");
    } else {
        const char* sup_note = (cmd.texture == 0)
                                   ? (!cmd.has_texcoord ? " [suppressed:no_texcoord_in_FVF]" : " [suppressed:COLOROP_DISABLE]")
                                   : "";
        char tb[256];
        std::snprintf(tb, sizeof(tb),
                      "  tex0: bound(id=%u, %ux%u, d3dfmt=%u(%s), mtlfmt=RGBA8Unorm, lockWrites=%u, unlocks=%u, copyWrites=%u, effTex=%u)%s",
                      t0->backend_handle, t0->width, t0->height, t0->format, FormatName(t0->format),
                      t0->lock_rect_count, t0->unlock_rect_count, t0->copy_write_count, cmd.texture, sup_note);
        EmitFrameDumpLine(tb);
    }

    const uint32_t lighting = GetRenderState(kD3dRsLighting);
    char rs[512];
    std::snprintf(rs, sizeof(rs),
                  "  RS: ZENABLE=%d ZWRITE=%d ZFUNC=%u(%s) CULL=%u(%s) ALPHABLEND=%d SRC=%u(%s) DST=%u(%s) OP=%u(%s) "
                  "ALPHATEST=%d AREF=%.3f AFUNC=%u(%s) LIGHTING=%u FOG=%d FOGCOL=0x%08X FOGSTART=%.2f FOGEND=%.2f "
                  "FOGTBL=%u FOGVTX=%u FOGDEN=%.4f TFACTOR=0x%08X",
                  cmd.z_enable ? 1 : 0, cmd.z_write_enable ? 1 : 0, cmd.z_func, CmpFuncName(cmd.z_func),
                  cmd.cull_mode, CullModeName(cmd.cull_mode),
                  cmd.alpha_blend_enable ? 1 : 0,
                  cmd.src_blend, BlendFactorName(cmd.src_blend),
                  cmd.dst_blend, BlendFactorName(cmd.dst_blend),
                  cmd.blend_op, BlendOpName(cmd.blend_op),
                  cmd.alpha_test_enable ? 1 : 0, cmd.alpha_ref, cmd.alpha_func, CmpFuncName(cmd.alpha_func),
                  lighting,
                  cmd.fog_enable ? 1 : 0, cmd.fog_color, cmd.fog_start, cmd.fog_end,
                  cmd.fog_table_mode, cmd.fog_vertex_mode, cmd.fog_density, cmd.texture_factor);
    EmitFrameDumpLine(rs);

    char tss[416];
    std::snprintf(tss, sizeof(tss),
                  "  TSS0: COLOROP=%u(%s) ARG1=%u(%s) ARG2=%u(%s) ALPHAOP=%u(%s) AARG1=%u(%s) AARG2=%u(%s) "
                  "ADDRU=%u(%s) ADDRV=%u(%s) TEXXF=%u VP=(%u,%u,%ux%u,%.2f..%.2f)",
                  cmd.color_op, TssOpName(cmd.color_op),
                  cmd.color_arg1, TssArgName(cmd.color_arg1).c_str(),
                  cmd.color_arg2, TssArgName(cmd.color_arg2).c_str(),
                  cmd.alpha_op, TssOpName(cmd.alpha_op),
                  cmd.alpha_arg1, TssArgName(cmd.alpha_arg1).c_str(),
                  cmd.alpha_arg2, TssArgName(cmd.alpha_arg2).c_str(),
                  cmd.address_u, AddressModeName(cmd.address_u),
                  cmd.address_v, AddressModeName(cmd.address_v),
                  cmd.tex0_transform_flags,
                  cmd.viewport_x, cmd.viewport_y, cmd.viewport_width, cmd.viewport_height,
                  cmd.viewport_min_z, cmd.viewport_max_z);
    EmitFrameDumpLine(tss);

    const size_t sample_count = raw_indices.empty()
                                    ? std::min<size_t>(4, parsed_verts.size())
                                    : std::min<size_t>(4, raw_indices.size());
    for (size_t i = 0; i < sample_count; ++i) {
        size_t vidx = raw_indices.empty() ? i : static_cast<size_t>(raw_indices[i]);
        if (vidx >= parsed_verts.size()) continue;
        const auto& v = parsed_verts[vidx];
        const uint32_t diffuse_argb = ColorFloatToArgb(v.color);
        char vb_line[320];
        if (cmd.is_2d_rhw) {
            std::snprintf(vb_line, sizeof(vb_line),
                          "  v%zu: pos=(%.3f,%.3f,%.4f,rhw=%.4f) diffuse=0x%08X uv=(%.4f,%.4f)",
                          i, v.pos[0], v.pos[1], v.pos[2], v.pos[3], diffuse_argb, v.uv[0], v.uv[1]);
        } else {
            float clip[4] = {};
            TransformPoint3D(cmd.mvp, v.pos[0], v.pos[1], v.pos[2], clip);
            if (std::fabs(clip[3]) > 1e-6f) {
                float ndc_x = clip[0] / clip[3];
                float ndc_y = clip[1] / clip[3];
                float ndc_z = clip[2] / clip[3];
                std::snprintf(vb_line, sizeof(vb_line),
                              "  v%zu: pos=(%.3f,%.3f,%.3f) diffuse=0x%08X uv=(%.4f,%.4f) "
                              "clip=(%.3f,%.3f,%.3f,%.3f) ndc=(%.4f,%.4f,%.4f)",
                              i, v.pos[0], v.pos[1], v.pos[2], diffuse_argb, v.uv[0], v.uv[1],
                              clip[0], clip[1], clip[2], clip[3], ndc_x, ndc_y, ndc_z);
            } else {
                std::snprintf(vb_line, sizeof(vb_line),
                              "  v%zu: pos=(%.3f,%.3f,%.3f) diffuse=0x%08X uv=(%.4f,%.4f) "
                              "clip=(%.3f,%.3f,%.3f,%.3f) ndc=(div0)",
                              i, v.pos[0], v.pos[1], v.pos[2], diffuse_argb, v.uv[0], v.uv[1],
                              clip[0], clip[1], clip[2], clip[3]);
            }
        }
        EmitFrameDumpLine(vb_line);
    }
}

void D3DDeviceState::EnsureFrameBegun() {
    if (frame_begun_) return;
    if (auto* rb = emu_.RenderBackend()) {
        rb->BeginFrame(1, 0xFF000000U, 1.0f);
        frame_begun_ = true;
        if (active_rt_handle_ != 0) {
            rb->SubmitSetRenderTarget(D3DSetRenderTargetCommand{active_rt_handle_, active_rt_w_, active_rt_h_});
            rt_ops_this_frame_ = true;
        }
    }
}

void D3DDeviceState::SetRenderTarget(std::shared_ptr<D3DSurfaceImpl> surf) {
    ScopedD3DTimer d3d_timer(emu_);
    TextureHandle new_handle = 0;
    uint32_t new_w = bb_w_;
    uint32_t new_h = bb_h_;
    if (surf && !surf->is_backbuffer) {
        if (surf->parent_tex && surf->parent_tex->backend_handle != 0) {
            new_handle = surf->parent_tex->backend_handle;
            new_w = std::max<uint32_t>(1, surf->parent_tex->width);
            new_h = std::max<uint32_t>(1, surf->parent_tex->height);
            ++surf->parent_tex->copy_write_count;
        } else if (surf->backend_handle != 0) {
            new_handle = surf->backend_handle;
            new_w = std::max<uint32_t>(1, surf->width);
            new_h = std::max<uint32_t>(1, surf->height);
        }
    }
    active_rt_surface_ = std::move(surf);
    active_rt_handle_ = new_handle;
    active_rt_w_ = new_w;
    active_rt_h_ = new_h;
    vp_x_ = 0;
    vp_y_ = 0;
    vp_w_ = new_w;
    vp_h_ = new_h;
    vp_min_z_ = 0.0f;
    vp_max_z_ = 1.0f;
    rt_ops_this_frame_ = true;

    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("SetRenderTarget(handle=" + std::to_string(new_handle) +
                          ", " + std::to_string(new_w) + "x" + std::to_string(new_h) + ")");
    }
    if (auto* rb = emu_.RenderBackend()) {
        if (!frame_begun_) {
            rb->BeginFrame(1, 0xFF000000U, 1.0f);
            frame_begun_ = true;
        }
        rb->SubmitSetRenderTarget(D3DSetRenderTargetCommand{new_handle, new_w, new_h});
    }
}

bool D3DDeviceState::StretchRect(const std::shared_ptr<D3DSurfaceImpl>& src, const D3DRect* pSrcRect,
                                 const std::shared_ptr<D3DSurfaceImpl>& dst, const D3DRect* pDstRect) {
    ScopedD3DTimer d3d_timer(emu_);
    if (!src || !dst) return false;

    auto resolve_gpu_handle = [](const std::shared_ptr<D3DSurfaceImpl>& s, bool& is_bb) -> TextureHandle {
        is_bb = s->is_backbuffer;
        if (is_bb) return 0;
        if (s->parent_tex && s->parent_tex->backend_handle != 0) return s->parent_tex->backend_handle;
        if (s->backend_handle != 0) return s->backend_handle;
        return 0;
    };

    bool src_is_bb = false;
    bool dst_is_bb = false;
    TextureHandle src_h = resolve_gpu_handle(src, src_is_bb);
    TextureHandle dst_h = resolve_gpu_handle(dst, dst_is_bb);
    if ((!src_is_bb && src_h == 0) || (!dst_is_bb && dst_h == 0)) {
        return false;  // Caller falls back to CPU CopySurfaceRgba
    }

    D3DStretchRectCommand cmd;
    cmd.src = src_h;
    cmd.src_width = src_is_bb ? bb_w_ : std::max<uint32_t>(1, src->width);
    cmd.src_height = src_is_bb ? bb_h_ : std::max<uint32_t>(1, src->height);
    cmd.src_x1 = pSrcRect ? pSrcRect->x1 : 0;
    cmd.src_y1 = pSrcRect ? pSrcRect->y1 : 0;
    cmd.src_x2 = pSrcRect ? pSrcRect->x2 : static_cast<int32_t>(cmd.src_width);
    cmd.src_y2 = pSrcRect ? pSrcRect->y2 : static_cast<int32_t>(cmd.src_height);

    cmd.dst = dst_h;
    cmd.dst_width = dst_is_bb ? bb_w_ : std::max<uint32_t>(1, dst->width);
    cmd.dst_height = dst_is_bb ? bb_h_ : std::max<uint32_t>(1, dst->height);
    cmd.dst_x1 = pDstRect ? pDstRect->x1 : 0;
    cmd.dst_y1 = pDstRect ? pDstRect->y1 : 0;
    cmd.dst_x2 = pDstRect ? pDstRect->x2 : static_cast<int32_t>(cmd.dst_width);
    cmd.dst_y2 = pDstRect ? pDstRect->y2 : static_cast<int32_t>(cmd.dst_height);
    cmd.force_opaque_alpha = !FormatHasAlpha(dst->format);

    if (dst->parent_tex) {
        ++dst->parent_tex->copy_write_count;
    }
    rt_ops_this_frame_ = true;

    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("StretchRect(src=" + std::to_string(src_h) +
                          "(" + std::to_string(cmd.src_x1) + "," + std::to_string(cmd.src_y1) + ")-(" +
                          std::to_string(cmd.src_x2) + "," + std::to_string(cmd.src_y2) + ")" +
                          " -> dst=" + std::to_string(dst_h) +
                          "(" + std::to_string(cmd.dst_x1) + "," + std::to_string(cmd.dst_y1) + ")-(" +
                          std::to_string(cmd.dst_x2) + "," + std::to_string(cmd.dst_y2) + "))");
    }

    if (auto* rb = emu_.RenderBackend()) {
        EnsureFrameBegun();
        if (src_is_bb) {
            EmitBackbufferQuadIfNeeded();
        }
        rb->SubmitStretchRect(cmd);
    }
    return true;
}

void D3DDeviceState::EmitBackbufferQuadIfNeeded() {
    if (active_rt_handle_ != 0 || !bb_dirty_ || bb_tex_handle_ == 0) return;
    auto* rb = emu_.RenderBackend();
    if (!rb) return;
    EnsureFrameBegun();

    D3DDrawCommand cmd;
    cmd.primitive_type = D3DPrimitiveKind::TriangleList;
    cmd.is_2d_rhw = true;
    cmd.has_texcoord = true;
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
    cmd.z_enable = false;
    cmd.z_write_enable = false;
    cmd.cull_mode = 1;   // D3DCULL_NONE
    cmd.fog_enable = false;
    cmd.viewport_x = 0;
    cmd.viewport_y = 0;
    cmd.viewport_width = bb_w_;
    cmd.viewport_height = bb_h_;
    cmd.viewport_min_z = 0.0f;
    cmd.viewport_max_z = 1.0f;
    cmd.backbuffer_width = bb_w_;
    cmd.backbuffer_height = bb_h_;
    cmd.mvp = IdentityMatrix();
    cmd.mv = IdentityMatrix();
    cmd.tex0_matrix = IdentityMatrix();

    const float fw = static_cast<float>(bb_w_);
    const float fh = static_cast<float>(bb_h_);
    MetalVertex v0{{0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f}};
    MetalVertex v1{{fw,   0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 0.0f}};
    MetalVertex v2{{0.0f, fh,   0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 1.0f}};
    MetalVertex v3{{fw,   fh,   0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 1.0f}};
    cmd.vertices = {v0, v1, v2, v3};
    cmd.indices = {0, 1, 2, 1, 3, 2};
    rb->SubmitDrawCommand(std::move(cmd));
    bb_dirty_ = false;
    ++frame_draw_calls_;
    ++frame_rhw_draw_calls_;
    ++frame_internal_bb_draws_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("[INTERNAL] EmitBackbufferQuad(bbTex=" + std::to_string(bb_tex_handle_) +
                          ", " + std::to_string(bb_w_) + "x" + std::to_string(bb_h_) + ")");
    }
}

void D3DDeviceState::SetRenderState(uint32_t state, uint32_t value) {
    if (state < render_states_.size()) {
        render_states_[state] = value;
    } else {
        extra_render_states_[state] = value;
    }
}

uint32_t D3DDeviceState::GetRenderState(uint32_t state) const {
    if (state < render_states_.size()) {
        return render_states_[state];
    }
    auto it = extra_render_states_.find(state);
    return (it != extra_render_states_.end()) ? it->second : 0;
}

void D3DDeviceState::SetTextureStageState(uint32_t stage, uint32_t type, uint32_t value) {
    if (stage >= tss_states_.size()) return;
    if (type < tss_states_[stage].size()) {
        tss_states_[stage][type] = value;
    } else {
        extra_tss_states_[stage][type] = value;
    }
    if (type == kD3dTssAddressU) {
        sampler_addr_u_[stage] = value;
    } else if (type == kD3dTssAddressV) {
        sampler_addr_v_[stage] = value;
    }
    if (stage > 0 && type == kD3dTssColorOp && value != 1) {
        LogD3DStub("D3DDevice::SetTextureStageState(stage>0)",
                   "stage=" + std::to_string(stage) + " COLOROP=" + std::to_string(value));
    }
}

uint32_t D3DDeviceState::GetTextureStageState(uint32_t stage, uint32_t type) const {
    if (stage >= tss_states_.size()) return 0;
    if (type < tss_states_[stage].size()) {
        return tss_states_[stage][type];
    }
    auto it = extra_tss_states_[stage].find(type);
    return (it != extra_tss_states_[stage].end()) ? it->second : 0;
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
        if (stage > 0 && tex != nullptr) {
            LogD3DStub("D3DDevice::SetTexture(stage>0)", "stage=" + std::to_string(stage));
        }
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
    else if (state >= 16 && state <= 23) {
        tex_mats_[state - 16] = mat;
    } else {
        LogD3DStub("D3DDevice::SetTransform(" + TransformTypeName(state) + ")",
                   "transform state not applied in shader");
    }
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("SetTransform(type=" + TransformTypeName(state) + ", mat=" + FormatMatrix4x4(mat) + ")");
    }
}

void D3DDeviceState::MultiplyTransform(uint32_t state, const std::array<float, 16>& mat) {
    if (state == 2) view_mat_ = MulMatrix(mat, view_mat_);
    else if (state == 3) proj_mat_ = MulMatrix(mat, proj_mat_);
    else if (state == 256 || state == 0) world_mat_ = MulMatrix(mat, world_mat_);
    else if (state >= 16 && state <= 23) {
        uint32_t stage = state - 16;
        tex_mats_[stage] = MulMatrix(mat, tex_mats_[stage]);
    } else {
        LogD3DStub("D3DDevice::MultiplyTransform(" + TransformTypeName(state) + ")",
                   "transform state not applied in shader");
    }
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("MultiplyTransform(type=" + TransformTypeName(state) + ", mat=" + FormatMatrix4x4(mat) + ")");
    }
}

std::array<float, 16> D3DDeviceState::GetTransform(uint32_t state) const {
    if (state == 2) return view_mat_;
    if (state == 3) return proj_mat_;
    if (state >= 16 && state <= 23) return tex_mats_[state - 16];
    return world_mat_;
}

void D3DDeviceState::SetViewport(uint32_t x, uint32_t y, uint32_t w, uint32_t h, float min_z, float max_z) {
    vp_x_ = x;
    vp_y_ = y;
    vp_w_ = std::max<uint32_t>(1, w);
    vp_h_ = std::max<uint32_t>(1, h);
    vp_min_z_ = min_z;
    vp_max_z_ = max_z;
    if (IsDumpRecordingOrBuffering()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "SetViewport(x=%u, y=%u, w=%u, h=%u, minZ=%.3f, maxZ=%.3f)",
                      vp_x_, vp_y_, vp_w_, vp_h_, vp_min_z_, vp_max_z_);
        EmitFrameDumpLine(buf);
    }
}

void D3DDeviceState::SetStreamSource(uint32_t stream, std::shared_ptr<D3DBufferImpl> vb,
                                     uint32_t offset, uint32_t stride) {
    if (stream < streams_.size()) {
        if (stream > 0 && vb != nullptr) {
            LogD3DStub("D3DDevice::SetStreamSource(stream>0)", "stream=" + std::to_string(stream));
        }
        streams_[stream] = StreamSourceBinding{std::move(vb), offset, stride};
    } else if (vb != nullptr) {
        LogD3DStub("D3DDevice::SetStreamSource(out_of_range)", "stream=" + std::to_string(stream));
    }
}

void D3DDeviceState::SetIndices(std::shared_ptr<D3DBufferImpl> ib, uint32_t base_vertex_index) {
    bound_ib_ = std::move(ib);
    ib_base_vertex_ = static_cast<int32_t>(base_vertex_index);
}

void D3DDeviceState::Clear(uint32_t flags, uint32_t argb, float z, const std::vector<D3DRect>& rects) {
    ScopedD3DTimer d3d_timer(emu_);
    CheckPendingDumpTriggersAtFrameStart();
    ++frame_clear_count_;

    struct ClippedRect {
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t w = 0;
        uint32_t h = 0;
    };

    const int64_t clip_x1 = std::clamp<int64_t>(vp_x_, 0, active_rt_w_);
    const int64_t clip_y1 = std::clamp<int64_t>(vp_y_, 0, active_rt_h_);
    const int64_t clip_x2 = std::clamp<int64_t>(static_cast<int64_t>(vp_x_) + static_cast<int64_t>(vp_w_), 0, active_rt_w_);
    const int64_t clip_y2 = std::clamp<int64_t>(static_cast<int64_t>(vp_y_) + static_cast<int64_t>(vp_h_), 0, active_rt_h_);

    std::vector<ClippedRect> eff_rects;
    if (rects.empty()) {
        if (clip_x2 > clip_x1 && clip_y2 > clip_y1) {
            eff_rects.push_back(ClippedRect{
                static_cast<uint32_t>(clip_x1),
                static_cast<uint32_t>(clip_y1),
                static_cast<uint32_t>(clip_x2 - clip_x1),
                static_cast<uint32_t>(clip_y2 - clip_y1),
            });
        }
    } else {
        eff_rects.reserve(rects.size());
        for (const auto& r : rects) {
            int64_t x1 = std::max<int64_t>(r.x1, clip_x1);
            int64_t y1 = std::max<int64_t>(r.y1, clip_y1);
            int64_t x2 = std::min<int64_t>(r.x2, clip_x2);
            int64_t y2 = std::min<int64_t>(r.y2, clip_y2);
            if (x2 > x1 && y2 > y1) {
                eff_rects.push_back(ClippedRect{
                    static_cast<uint32_t>(x1),
                    static_cast<uint32_t>(y1),
                    static_cast<uint32_t>(x2 - x1),
                    static_cast<uint32_t>(y2 - y1),
                });
            }
        }
    }

    const bool need_clear_trace =
        (created_textures_ > 0 && !frame_trace_done_) ||
        (trace_3d_frames_remaining_ > 0 && trace_3d_active_this_frame_ && trace_3d_lines_ < 96);
    if (need_clear_trace) {
        char clear_buf[160];
        std::snprintf(clear_buf, sizeof(clear_buf),
                      "Clear(flags=0x%X, argb=0x%08X, z=%.3f, rects=%zu, eff=%zu, vp=(%u,%u,%ux%u), frameDraws=%llu)",
                      flags, argb, z, rects.size(), eff_rects.size(), vp_x_, vp_y_, vp_w_, vp_h_,
                      static_cast<unsigned long long>(frame_draw_calls_));
        TraceFirstTexturedFrame(clear_buf);
        if (trace_3d_frames_remaining_ > 0 && trace_3d_active_this_frame_ && trace_3d_lines_ < 96) {
            ++trace_3d_lines_;
            emu_.Log(LogLevel::Info, std::string("[D3D][TRACE] 3D ") + clear_buf);
        }
    }

    auto emit_clear_dump = [&](const char* metal_status) {
        if (!IsDumpRecordingOrBuffering()) return;
        std::ostringstream oss;
        oss << "Clear(count=" << rects.size()
            << ", flags=" << ClearFlagsString(flags)
            << ", color=0x";
        char hex_col[16];
        std::snprintf(hex_col, sizeof(hex_col), "%08X", argb);
        oss << hex_col << ", z=" << z << ", rects=[";
        for (size_t i = 0; i < rects.size(); ++i) {
            if (i > 0) oss << ",";
            oss << "(" << rects[i].x1 << "," << rects[i].y1 << ")-(" << rects[i].x2 << "," << rects[i].y2 << ")";
        }
        oss << "], effRects=[";
        for (size_t i = 0; i < eff_rects.size(); ++i) {
            if (i > 0) oss << ",";
            oss << "(" << eff_rects[i].x << "," << eff_rects[i].y << "," << eff_rects[i].w << "x" << eff_rects[i].h << ")";
        }
        oss << "], vp=(" << vp_x_ << "," << vp_y_ << "," << vp_w_ << "x" << vp_h_ << ")"
            << ", metalIssued=" << metal_status << ")";
        EmitFrameDumpLine(oss.str());
    };

    if (eff_rects.empty()) {
        emit_clear_dump("NO(effRectsEmpty)");
        return;
    }

    const bool is_full_bb = (eff_rects.size() == 1 &&
                             eff_rects[0].x == 0 && eff_rects[0].y == 0 &&
                             eff_rects[0].w == active_rt_w_ && eff_rects[0].h == active_rt_h_);

    // Start-of-frame full-screen clear on primary backbuffer: configure the render pass loadAction directly.
    if (active_rt_handle_ == 0 && !rt_ops_this_frame_ && is_full_bb && frame_draw_calls_ == 0) {
        if ((flags & 1U) != 0) {
            bb_dirty_ = false;
            std::fill(bb_rgba_.begin(), bb_rgba_.end(), 0);
        }
        auto* rb = emu_.RenderBackend();
        if (rb) {
            rb->BeginFrame(flags, argb, z);
            frame_begun_ = true;
            emit_clear_dump("YES(BeginFrame_LoadAction)");
        } else {
            emit_clear_dump("NO(noBackend)");
        }
        return;
    }

    // Sub-viewport, pRects, offscreen RT, or mid-frame clear: never discard prior draw calls!
    if (!frame_begun_) {
        if (auto* rb = emu_.RenderBackend()) {
            rb->BeginFrame(3, 0xFF000000U, 1.0f);
            frame_begun_ = true;
            if (active_rt_handle_ != 0) {
                rb->SubmitSetRenderTarget(D3DSetRenderTargetCommand{active_rt_handle_, active_rt_w_, active_rt_h_});
                rt_ops_this_frame_ = true;
            }
        }
    }

    if (active_rt_handle_ == 0 && (flags & 1U) != 0 && bb_dirty_) {
        if (is_full_bb) {
            bb_dirty_ = false;
            std::fill(bb_rgba_.begin(), bb_rgba_.end(), 0);
        } else {
            EmitBackbufferQuadIfNeeded();
            if (bb_rgba_.size() == static_cast<size_t>(bb_w_) * bb_h_ * 4) {
                const uint8_t cr = static_cast<uint8_t>((argb >> 16) & 0xFFU);
                const uint8_t cg = static_cast<uint8_t>((argb >> 8) & 0xFFU);
                const uint8_t cb = static_cast<uint8_t>(argb & 0xFFU);
                for (const auto& r : eff_rects) {
                    for (uint32_t row = 0; row < r.h; ++row) {
                        const uint32_t py = r.y + row;
                        for (uint32_t col = 0; col < r.w; ++col) {
                            const uint32_t px = r.x + col;
                            const size_t off = (static_cast<size_t>(py) * bb_w_ + px) * 4;
                            bb_rgba_[off + 0] = cr;
                            bb_rgba_[off + 1] = cg;
                            bb_rgba_[off + 2] = cb;
                            bb_rgba_[off + 3] = 255;
                        }
                    }
                }
                if (bb_tex_handle_ != 0) {
                    if (auto* rb = emu_.RenderBackend()) {
                        rb->UpdateTexture(bb_tex_handle_, bb_rgba_.data(), bb_w_, bb_h_);
                    }
                }
            }
        }
    }

    if (auto* rb = emu_.RenderBackend()) {
        for (const auto& r : eff_rects) {
            D3DClearCommand cmd;
            cmd.flags = flags;
            cmd.argb = argb;
            cmd.z = z;
            cmd.x = r.x;
            cmd.y = r.y;
            cmd.width = r.w;
            cmd.height = r.h;
            cmd.backbuffer_width = active_rt_w_;
            cmd.backbuffer_height = active_rt_h_;
            rb->SubmitClear(cmd);
        }
        emit_clear_dump(("YES(SubmitClear_Quad x" + std::to_string(eff_rects.size()) + ")").c_str());
    } else {
        emit_clear_dump("NO(noBackend)");
    }
}

void D3DDeviceState::BeginScene() {
    CheckPendingDumpTriggersAtFrameStart();
    if (!logged_first_begin_scene_) {
        logged_first_begin_scene_ = true;
        emu_.Log(LogLevel::Info, "[D3D] First BeginScene");
    }
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine(std::string("BeginScene(frameBegunBefore=") + (frame_begun_ ? "1" : "0") + ")");
    }
    EnsureFrameBegun();
    EmitBackbufferQuadIfNeeded();
}

void D3DDeviceState::EndScene() {
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("EndScene()");
    }
}

void D3DDeviceState::NotifyTextureCreated(uint32_t width, uint32_t height, uint32_t format) {
    ++created_textures_;
    if (created_textures_ == 1) {
        emu_.Log(LogLevel::Info,
                 "[D3D] First CreateTexture (" + std::to_string(width) + "x" +
                     std::to_string(height) + ", fmt=" + std::to_string(format) + ")");
    }
    if (created_textures_ >= 20 && !auto_dump_tex20_done_) {
        if (!dump_active_this_frame_ && frame_draw_calls_ == 0 && frame_clear_count_ == 0) {
            auto_dump_tex20_done_ = true;
            auto_dump_tex20_armed_ = false;
            ActivateFrameDump("AUTO_ACTIVE_TEXTURES_GE_20");
        } else {
            auto_dump_tex20_armed_ = true;
        }
    }
    if (IsDumpRecordingOrBuffering()) {
        EmitFrameDumpLine("CreateTexture(" + std::to_string(width) + "x" + std::to_string(height) +
                          ", fmt=" + std::to_string(format) + "(" + FormatName(format) +
                          "), activeTextures=" + std::to_string(created_textures_) + ")");
    }
}

void D3DDeviceState::Present() {
    {
        ScopedD3DTimer d3d_timer(emu_);
        EmitBackbufferQuadIfNeeded();
        ++present_count_;
        if (dump_active_this_frame_) {
            EmitFrameDumpLine("Present(frame=" + std::to_string(present_count_) + ")");
        }
        if (present_count_ == 1) {
            emu_.Log(LogLevel::Info,
                     "[D3D] First Present (" + std::to_string(vp_w_) + "x" + std::to_string(vp_h_) +
                         ", DrawCalls=" + std::to_string(draw_calls_in_window_) +
                         ", ActiveTextures=" + std::to_string(created_textures_) + ")");
        } else if (present_count_ % 120 == 0) {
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
        if (trace_3d_active_this_frame_ && trace_3d_frames_remaining_ > 0) {
            --trace_3d_frames_remaining_;
            emu_.Log(LogLevel::Info,
                     "[D3D][TRACE] End 3D frame (Present=" + std::to_string(present_count_) +
                         ", remaining=" + std::to_string(trace_3d_frames_remaining_) + ")");
            trace_3d_active_this_frame_ = false;
            trace_3d_matrices_logged_this_frame_ = false;
        }
        auto* rb = emu_.RenderBackend();
        if (rb) {
            rb->EndFrameAndPresent();
        }
        if (dump_active_this_frame_) {
            RenderFrameStats stats = rb ? rb->GetLastFrameStats() : RenderFrameStats{};
            char summary[512];
            std::snprintf(summary, sizeof(summary),
                          "=== FRAME CAPTURE END (reason=%s, Present=%llu, totalDraws=%llu, rhwDraws=%u, "
                          "nonRhw3dDraws=%u, internalBackbufferDraws=%u, clearCalls=%u, "
                          "metalClearOps=%u, metalDrawOps=%u, metalRenderPasses=%u, metalEncoders=%u, "
                          "depthAttached=%d, drawable=%ux%u, activeTextures=%u) ===",
                          dump_trigger_reason_.c_str(),
                          static_cast<unsigned long long>(present_count_),
                          static_cast<unsigned long long>(frame_draw_calls_),
                          frame_rhw_draw_calls_, frame_3d_draw_calls_, frame_internal_bb_draws_,
                          frame_clear_count_, stats.clear_op_count, stats.draw_op_count,
                          stats.render_pass_count, stats.encoder_count,
                          stats.depth_attached ? 1 : 0, stats.drawable_width, stats.drawable_height,
                          created_textures_);
            emu_.Log(LogLevel::Info, std::string("[D3D][DUMP] ") + summary);
            std::string stub_summary = emu_.BuildDiagCategorySummary("D3D_STUB:");
            if (stub_summary != "none") {
                emu_.Log(LogLevel::Info, "[D3D][STUB] Cumulative D3D stub counts: " + stub_summary);
            }
        }
        frame_begun_ = false;
        rt_ops_this_frame_ = false;
        frame_draw_calls_ = 0;
        frame_rhw_draw_calls_ = 0;
        frame_3d_draw_calls_ = 0;
        frame_internal_bb_draws_ = 0;
        frame_clear_count_ = 0;
        dump_seq_ = 0;
        dump_active_this_frame_ = false;
        dump_trigger_reason_.clear();
        speculative_frame_lines_.clear();
        if (emu_.ConsumeD3DFrameDumpRequest()) {
            ActivateFrameDump("MANUAL");
        } else if (auto_dump_tex20_armed_ && !auto_dump_tex20_done_) {
            auto_dump_tex20_armed_ = false;
            auto_dump_tex20_done_ = true;
            ActivateFrameDump("AUTO_ACTIVE_TEXTURES_GE_20");
        }
    }
    PumpDirectSoundFrame(emu_, 735);  // ~44100Hz / 60fps
    emu_.AdvanceVirtualClockMs(16);
    {
        const auto wt0 = std::chrono::steady_clock::now();
        emu_.StepCooperativeTasks();
        auto wns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - wt0).count();
        if (wns > 0) {
            emu_.AddWorkerTimeNs(static_cast<uint64_t>(wns));
        }
    }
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

std::array<float, 16> D3DDeviceState::ComputeModelView() const {
    return MulMatrix(world_mat_, view_mat_);
}

std::array<float, 16> D3DDeviceState::ComputeMvp() const {
    return MulMatrix(MulMatrix(world_mat_, view_mat_), proj_mat_);
}

bool D3DDeviceState::IsPerspectiveProjection() const {
    return std::fabs(proj_mat_[3]) > 1e-6f ||
           std::fabs(proj_mat_[7]) > 1e-6f ||
           std::fabs(proj_mat_[11]) > 1e-6f ||
           std::fabs(proj_mat_[15] - 1.0f) > 1e-5f;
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
                                   std::vector<MetalVertex>& out_verts, bool& out_is_rhw,
                                   bool& out_has_texcoord) const {
    out_verts.clear();
    uint32_t actual_stride = (stride != 0) ? stride : ComputeFvfStride(fvf);
    uint32_t eff_fvf = ResolveEffectiveFvf(fvf, actual_stride);
    uint32_t pos = eff_fvf & 0x00EU;
    out_is_rhw = (pos == kD3dFvfXyzRhw);
    uint32_t tex_count = (eff_fvf & kD3dFvfTexCountMask) >> kD3dFvfTexCountShift;
    out_has_texcoord = (tex_count > 0);
    if (actual_stride == 0) actual_stride = 24;
    if (count == 0) return;

    const auto& mem = emu_.Memory();
    const size_t total_bytes = static_cast<size_t>(count) * actual_stride;
    const uint8_t* raw_ptr = mem.TranslateGuestPtr(addr, total_bytes);
    if (!raw_ptr) {
        scratch_vb_bytes_.resize(total_bytes);
        if (!mem.ReadBytes(addr, scratch_vb_bytes_.data(), total_bytes)) {
            std::memset(scratch_vb_bytes_.data(), 0, total_bytes);
        }
        raw_ptr = scratch_vb_bytes_.data();
    }

    auto load_f32 = [](const uint8_t* p) noexcept -> float {
        float f = 0.0f;
        std::memcpy(&f, p, sizeof(float));
        return f;
    };
    auto load_u32 = [](const uint8_t* p) noexcept -> uint32_t {
        uint32_t u = 0;
        std::memcpy(&u, p, sizeof(uint32_t));
        return u;
    };

    out_verts.resize(count);
    const bool has_normal = (eff_fvf & kD3dFvfNormal) != 0;
    const bool has_psize = (eff_fvf & kD3dFvfPsize) != 0;
    const bool has_diffuse = (eff_fvf & kD3dFvfDiffuse) != 0;
    const bool has_specular = (eff_fvf & kD3dFvfSpecular) != 0;
    const uint32_t pos_extra_skip = (pos != 0 && !out_is_rhw && pos != kD3dFvfXyz)
                                        ? (12 + ((pos - kD3dFvfXyzRhw) / 2) * 4)
                                        : 0;
    const uint32_t pos_size = out_is_rhw ? 16 : ((pos == kD3dFvfXyz) ? 12 : pos_extra_skip);
    const uint32_t diffuse_off = pos_size + (has_normal ? 12U : 0U) + (has_psize ? 4U : 0U);
    const uint32_t uv_off = diffuse_off + (has_diffuse ? 4U : 0U) + (has_specular ? 4U : 0U);

    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* vp = raw_ptr + static_cast<size_t>(i) * actual_stride;
        MetalVertex& v = out_verts[i];
        if (out_is_rhw) {
            v.pos[0] = load_f32(vp + 0);
            v.pos[1] = load_f32(vp + 4);
            v.pos[2] = load_f32(vp + 8);
            v.pos[3] = load_f32(vp + 12);
        } else if (pos != 0) {
            v.pos[0] = load_f32(vp + 0);
            v.pos[1] = load_f32(vp + 4);
            v.pos[2] = load_f32(vp + 8);
            v.pos[3] = 1.0f;
        } else {
            v.pos[0] = v.pos[1] = v.pos[2] = 0.0f;
            v.pos[3] = 1.0f;
        }
        if (has_diffuse) {
            uint32_t argb = load_u32(vp + diffuse_off);
            constexpr float kInv255 = 1.0f / 255.0f;
            v.color[0] = static_cast<float>((argb >> 16) & 0xFFU) * kInv255;
            v.color[1] = static_cast<float>((argb >> 8) & 0xFFU) * kInv255;
            v.color[2] = static_cast<float>(argb & 0xFFU) * kInv255;
            v.color[3] = static_cast<float>((argb >> 24) & 0xFFU) * kInv255;
        } else {
            v.color[0] = v.color[1] = v.color[2] = v.color[3] = 1.0f;
        }
        if (tex_count > 0) {
            v.uv[0] = load_f32(vp + uv_off);
            v.uv[1] = load_f32(vp + uv_off + 4);
        } else {
            v.uv[0] = v.uv[1] = 0.0f;
        }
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

    cmd.texture = (!cmd.has_texcoord || cmd.color_op == 1)
                      ? 0
                      : (bound_textures_[0] ? bound_textures_[0]->backend_handle : 0);
    cmd.texture_has_alpha = bound_textures_[0] ? FormatHasAlpha(bound_textures_[0]->format) : true;
    cmd.alpha_test_enable = GetRenderState(kD3dRsAlphaTestEnable) != 0;
    cmd.alpha_ref = static_cast<float>(GetRenderState(kD3dRsAlphaRef) & 0xFFU) / 255.0f;
    cmd.alpha_func = GetRenderState(kD3dRsAlphaFunc);
    if (cmd.alpha_func == 0) cmd.alpha_func = 8;
    cmd.texture_factor = GetRenderState(kD3dRsTextureFactor);
    cmd.z_enable = GetRenderState(kD3dRsZEnable) != 0;
    cmd.z_write_enable = GetRenderState(kD3dRsZWriteEnable) != 0;
    cmd.z_func = GetRenderState(kD3dRsZFunc);
    if (cmd.z_func == 0) cmd.z_func = 4;
    cmd.cull_mode = GetRenderState(kD3dRsCullMode);
    if (cmd.cull_mode == 0) cmd.cull_mode = 3;
    cmd.fog_enable = GetRenderState(kD3dRsFogEnable) != 0;
    cmd.fog_color = GetRenderState(kD3dRsFogColor);
    cmd.fog_start = BitsToF32(GetRenderState(kD3dRsFogStart));
    cmd.fog_end = BitsToF32(GetRenderState(kD3dRsFogEnd));
    cmd.fog_table_mode = GetRenderState(kD3dRsFogTableMode);
    cmd.fog_vertex_mode = GetRenderState(kD3dRsFogVertexMode);
    cmd.fog_density = BitsToF32(GetRenderState(kD3dRsFogDensity));
    cmd.viewport_x = vp_x_;
    cmd.viewport_y = vp_y_;
    cmd.viewport_width = vp_w_;
    cmd.viewport_height = vp_h_;
    cmd.viewport_min_z = vp_min_z_;
    cmd.viewport_max_z = vp_max_z_;
    cmd.backbuffer_width = active_rt_w_;
    cmd.backbuffer_height = active_rt_h_;
    cmd.mvp = ComputeMvp();
    cmd.mv = ComputeModelView();
    cmd.tex0_matrix = tex_mats_[0];
    cmd.tex0_transform_flags = GetTextureStageState(0, kD3dTssTextureTransformFlags);
    cmd.is_perspective = IsPerspectiveProjection();
    cmd.range_fog_enable = GetRenderState(kD3dRsRangeFogEnable) != 0;
}

void D3DDeviceState::Trace3DDrawStateIfNeeded(const D3DDrawCommand& cmd, const char* api_name,
                                              uint32_t fvf, uint32_t prim_count) {
    if (cmd.is_2d_rhw || trace_3d_frames_remaining_ == 0 || trace_3d_lines_ >= 96) {
        return;
    }
    trace_3d_active_this_frame_ = true;
    auto fmt_mat = [](const std::array<float, 16>& m) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "[(%.2f,%.2f,%.2f,%.2f) (%.2f,%.2f,%.2f,%.2f) (%.2f,%.2f,%.2f,%.2f) (%.2f,%.2f,%.2f,%.2f)]",
                      m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                      m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
        return std::string(buf);
    };
    if (!trace_3d_matrices_logged_this_frame_) {
        trace_3d_matrices_logged_this_frame_ = true;
        char hdr[256];
        std::snprintf(hdr, sizeof(hdr),
                      "3DFrameStart(Present=%llu, vp=(%u,%u,%ux%u,z=%.2f..%.2f), z=(en=%d,wr=%d,fn=%u), cull=%u, "
                      "fog=(en=%d,tbl=%u,vtx=%u,st=%.1f,end=%.1f,den=%.3f,col=0x%08X), "
                      "tss0=(cop=%u,%u,%u, aop=%u,%u,%u, tf=0x%08X))",
                      static_cast<unsigned long long>(present_count_),
                      cmd.viewport_x, cmd.viewport_y, cmd.viewport_width, cmd.viewport_height,
                      cmd.viewport_min_z, cmd.viewport_max_z,
                      cmd.z_enable ? 1 : 0, cmd.z_write_enable ? 1 : 0, cmd.z_func, cmd.cull_mode,
                      cmd.fog_enable ? 1 : 0, cmd.fog_table_mode, cmd.fog_vertex_mode,
                      cmd.fog_start, cmd.fog_end, cmd.fog_density, cmd.fog_color,
                      cmd.color_op, cmd.color_arg1, cmd.color_arg2,
                      cmd.alpha_op, cmd.alpha_arg1, cmd.alpha_arg2, cmd.texture_factor);
        ++trace_3d_lines_;
        emu_.Log(LogLevel::Info, std::string("[D3D][TRACE] ") + hdr);
        if (trace_3d_lines_ < 96) {
            ++trace_3d_lines_;
            emu_.Log(LogLevel::Info, "[D3D][TRACE] 3D View=" + fmt_mat(view_mat_) + " Proj=" + fmt_mat(proj_mat_));
        }
    }
    if (trace_3d_lines_ < 96) {
        std::string v0_str;
        if (!cmd.vertices.empty()) {
            float clip[4] = {};
            TransformPoint3D(cmd.mvp, cmd.vertices[0].pos[0], cmd.vertices[0].pos[1], cmd.vertices[0].pos[2], clip);
            char vb[160];
            std::snprintf(vb, sizeof(vb), " v0=(%.2f,%.2f,%.2f)->clip(%.2f,%.2f,%.2f,%.2f)",
                          cmd.vertices[0].pos[0], cmd.vertices[0].pos[1], cmd.vertices[0].pos[2],
                          clip[0], clip[1], clip[2], clip[3]);
            v0_str = vb;
        }
        char db[192];
        std::snprintf(db, sizeof(db),
                      "3D %s(pt=%d, cnt=%u, fvf=0x%X, tex=%u, hasUV=%d, z=(%d,%d,%u), cull=%u, blend=%d, cop=%u(%u,%u))",
                      api_name, static_cast<int>(cmd.primitive_type), prim_count, fvf, cmd.texture,
                      cmd.has_texcoord ? 1 : 0, cmd.z_enable ? 1 : 0, cmd.z_write_enable ? 1 : 0,
                      cmd.z_func, cmd.cull_mode, static_cast<int>(cmd.blend_mode),
                      cmd.color_op, cmd.color_arg1, cmd.color_arg2);
        ++trace_3d_lines_;
        emu_.Log(LogLevel::Info, std::string("[D3D][TRACE] ") + db + v0_str);
    }
}

void D3DDeviceState::DrawPrimitive(uint32_t prim_type, uint32_t start_vertex, uint32_t prim_count) {
    ScopedD3DTimer d3d_timer(emu_);
    auto* rb = emu_.RenderBackend();
    const auto& s0 = streams_[0];
    if (!rb || !s0.vb || s0.vb->guest_buf == 0) {
        LogD3DStub("D3DDevice::DrawPrimitive(SKIPPED)",
                   !rb ? "noBackend" : (!s0.vb ? "noStream0VB" : "nullGuestBuf"));
        return;
    }

    EmitBackbufferQuadIfNeeded();
    uint32_t fvf = (current_fvf_ != 0) ? current_fvf_ : s0.vb->fvf;
    uint32_t stride = (s0.stride != 0) ? s0.stride : ComputeFvfStride(fvf);
    uint32_t eff_fvf = ResolveEffectiveFvf(fvf, stride);
    uint32_t vcount = ComputeVertexCount(prim_type, prim_count);
    uint64_t addr = s0.vb->guest_buf + s0.offset_bytes + static_cast<uint64_t>(start_vertex) * stride;

    D3DDrawCommand cmd;
    ParseVertices(fvf, addr, vcount, stride, scratch_verts_, cmd.is_2d_rhw, cmd.has_texcoord);
    ExpandTrianglesIfNeeded(prim_type, scratch_verts_, {}, cmd);
    PopulateCommonDrawState(cmd);
    ++frame_draw_calls_;
    if (cmd.is_2d_rhw) ++frame_rhw_draw_calls_;
    else ++frame_3d_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;

    if (!cmd.is_2d_rhw && !auto_dump_3d_done_) {
        auto_dump_3d_done_ = true;
        if (!dump_active_this_frame_) {
            ActivateFrameDump("AUTO_FIRST_3D_XYZ");
        } else {
            dump_trigger_reason_ += "+AUTO_FIRST_3D_XYZ";
        }
    }
    if (IsDumpRecordingOrBuffering()) {
        std::string vb_desc = "bound(len=" + std::to_string(s0.vb->length) + ", startVtx=" +
                              std::to_string(start_vertex) + ", off=" + std::to_string(s0.offset_bytes) + ")";
        DumpDrawCall("DrawPrimitive", prim_type, prim_count, fvf, eff_fvf, stride,
                     vb_desc, "none", scratch_verts_, {}, cmd);
    }

    if ((created_textures_ > 0 && !frame_trace_done_) || (created_textures_ == 0 && !untex_trace_done_)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "DrawPrimitive(pt=%u, count=%u, fvf=0x%X, tex=%u, blend=%d)",
                      prim_type, prim_count, fvf, cmd.texture, static_cast<int>(cmd.blend_mode));
        TraceFirstTexturedFrame(buf);
        TraceFirstUntexturedFrame(buf);
    }
    if (!cmd.is_2d_rhw && trace_3d_frames_remaining_ > 0 && trace_3d_lines_ < 96) {
        Trace3DDrawStateIfNeeded(cmd, "DrawPrimitive", fvf, prim_count);
    }
    rb->SubmitDrawCommand(std::move(cmd));
}

void D3DDeviceState::DrawIndexedPrimitive(uint32_t prim_type, int32_t base_vertex_idx, uint32_t /*min_idx*/,
                                          uint32_t num_verts, uint32_t start_idx, uint32_t prim_count) {
    ScopedD3DTimer d3d_timer(emu_);
    auto* rb = emu_.RenderBackend();
    const auto& s0 = streams_[0];
    if (!rb || !s0.vb || !bound_ib_ || s0.vb->guest_buf == 0 || bound_ib_->guest_buf == 0) {
        LogD3DStub("D3DDevice::DrawIndexedPrimitive(SKIPPED)",
                   !rb ? "noBackend" : (!s0.vb ? "noStream0VB" : (!bound_ib_ ? "noIB" : "nullGuestBuf")));
        return;
    }

    EmitBackbufferQuadIfNeeded();
    uint32_t fvf = (current_fvf_ != 0) ? current_fvf_ : s0.vb->fvf;
    uint32_t stride = (s0.stride != 0) ? s0.stride : ComputeFvfStride(fvf);
    uint32_t eff_fvf = ResolveEffectiveFvf(fvf, stride);
    uint32_t icount = ComputeVertexCount(prim_type, prim_count);
    size_t idx_sz = (bound_ib_->format == 102) ? 4 : 2;  // D3DFMT_INDEX32=102, INDEX16=101

    scratch_indices_.resize(icount);
    uint32_t max_index = 0;
    if (icount > 0) {
        const size_t ib_bytes = static_cast<size_t>(icount) * idx_sz;
        const uint64_t ib_addr = bound_ib_->guest_buf + static_cast<uint64_t>(start_idx) * idx_sz;
        const uint8_t* ib_ptr = emu_.Memory().TranslateGuestPtr(ib_addr, ib_bytes);
        if (!ib_ptr) {
            scratch_ib_bytes_.resize(ib_bytes);
            if (!emu_.Memory().ReadBytes(ib_addr, scratch_ib_bytes_.data(), ib_bytes)) {
                std::memset(scratch_ib_bytes_.data(), 0, ib_bytes);
            }
            ib_ptr = scratch_ib_bytes_.data();
        }
        if (idx_sz == 4) {
            for (uint32_t i = 0; i < icount; ++i) {
                uint32_t v = 0;
                std::memcpy(&v, ib_ptr + static_cast<size_t>(i) * 4, 4);
                scratch_indices_[i] = static_cast<uint16_t>(v);
                max_index = std::max(max_index, v & 0xFFFFU);
            }
        } else {
            for (uint32_t i = 0; i < icount; ++i) {
                uint16_t v = 0;
                std::memcpy(&v, ib_ptr + static_cast<size_t>(i) * 2, 2);
                scratch_indices_[i] = v;
                max_index = std::max<uint32_t>(max_index, v);
            }
        }
    }

    uint32_t verts_to_read = std::max<uint32_t>(num_verts, max_index + 1);
    int64_t v_base = static_cast<int64_t>(s0.vb->guest_buf) + s0.offset_bytes +
                     static_cast<int64_t>(base_vertex_idx) * stride;
    D3DDrawCommand cmd;
    ParseVertices(fvf, static_cast<uint64_t>(std::max<int64_t>(0, v_base)), verts_to_read, stride,
                  scratch_verts_, cmd.is_2d_rhw, cmd.has_texcoord);
    ExpandTrianglesIfNeeded(prim_type, scratch_verts_, scratch_indices_, cmd);
    PopulateCommonDrawState(cmd);
    ++frame_draw_calls_;
    if (cmd.is_2d_rhw) ++frame_rhw_draw_calls_;
    else ++frame_3d_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;

    if (!cmd.is_2d_rhw && !auto_dump_3d_done_) {
        auto_dump_3d_done_ = true;
        if (!dump_active_this_frame_) {
            ActivateFrameDump("AUTO_FIRST_3D_XYZ");
        } else {
            dump_trigger_reason_ += "+AUTO_FIRST_3D_XYZ";
        }
    }
    if (IsDumpRecordingOrBuffering()) {
        std::string vb_desc = "bound(len=" + std::to_string(s0.vb->length) + ", baseVtx=" +
                              std::to_string(base_vertex_idx) + ", numVerts=" + std::to_string(num_verts) + ")";
        std::string ib_desc = "bound(len=" + std::to_string(bound_ib_->length) + ", startIdx=" +
                              std::to_string(start_idx) + ", fmt=" + std::to_string(bound_ib_->format) + ")";
        DumpDrawCall("DrawIndexedPrimitive", prim_type, prim_count, fvf, eff_fvf, stride,
                     vb_desc, ib_desc, scratch_verts_, scratch_indices_, cmd);
    }

    if ((created_textures_ > 0 && !frame_trace_done_) || (created_textures_ == 0 && !untex_trace_done_)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "DrawIndexedPrimitive(pt=%u, count=%u, fvf=0x%X, tex=%u, blend=%d)",
                      prim_type, prim_count, fvf, cmd.texture, static_cast<int>(cmd.blend_mode));
        TraceFirstTexturedFrame(buf);
        TraceFirstUntexturedFrame(buf);
    }
    if (!cmd.is_2d_rhw && trace_3d_frames_remaining_ > 0 && trace_3d_lines_ < 96) {
        Trace3DDrawStateIfNeeded(cmd, "DrawIndexedPrimitive", fvf, prim_count);
    }
    rb->SubmitDrawCommand(std::move(cmd));
}

void D3DDeviceState::DrawPrimitiveUP(uint32_t prim_type, uint32_t prim_count,
                                     uint64_t vertex_data_ptr, uint32_t stride) {
    ScopedD3DTimer d3d_timer(emu_);
    auto* rb = emu_.RenderBackend();
    if (!rb || vertex_data_ptr == 0) {
        LogD3DStub("D3DDevice::DrawPrimitiveUP(SKIPPED)", !rb ? "noBackend" : "nullVertexPtr");
        return;
    }

    EmitBackbufferQuadIfNeeded();
    uint32_t eff_stride = (stride != 0) ? stride : ComputeFvfStride(current_fvf_);
    uint32_t eff_fvf = ResolveEffectiveFvf(current_fvf_, eff_stride);
    uint32_t vcount = ComputeVertexCount(prim_type, prim_count);
    D3DDrawCommand cmd;
    ParseVertices(current_fvf_, vertex_data_ptr, vcount, stride, scratch_verts_, cmd.is_2d_rhw, cmd.has_texcoord);
    ExpandTrianglesIfNeeded(prim_type, scratch_verts_, {}, cmd);
    PopulateCommonDrawState(cmd);
    ++frame_draw_calls_;
    if (cmd.is_2d_rhw) ++frame_rhw_draw_calls_;
    else ++frame_3d_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;

    if (!cmd.is_2d_rhw && !auto_dump_3d_done_) {
        auto_dump_3d_done_ = true;
        if (!dump_active_this_frame_) {
            ActivateFrameDump("AUTO_FIRST_3D_XYZ");
        } else {
            dump_trigger_reason_ += "+AUTO_FIRST_3D_XYZ";
        }
    }
    if (IsDumpRecordingOrBuffering()) {
        DumpDrawCall("DrawPrimitiveUP", prim_type, prim_count, current_fvf_, eff_fvf, eff_stride,
                     "UP(user_ptr)", "none", scratch_verts_, {}, cmd);
    }

    if ((created_textures_ > 0 && !frame_trace_done_) || (created_textures_ == 0 && !untex_trace_done_)) {
        char vb[96] = {};
        if (!cmd.vertices.empty()) {
            std::snprintf(vb, sizeof(vb), " v0=(%.1f,%.1f,uv=%.2f,%.2f,a=%.2f)",
                          cmd.vertices[0].pos[0], cmd.vertices[0].pos[1],
                          cmd.vertices[0].uv[0], cmd.vertices[0].uv[1],
                          cmd.vertices[0].color[3]);
        }
        char buf[224];
        std::snprintf(buf, sizeof(buf), "DrawPrimitiveUP(pt=%u, count=%u, fvf=0x%X, tex=%u, blend=%d)%s",
                      prim_type, prim_count, current_fvf_, cmd.texture, static_cast<int>(cmd.blend_mode), vb);
        TraceFirstTexturedFrame(buf);
        TraceFirstUntexturedFrame(buf);
    }
    if (!cmd.is_2d_rhw && trace_3d_frames_remaining_ > 0 && trace_3d_lines_ < 96) {
        Trace3DDrawStateIfNeeded(cmd, "DrawPrimitiveUP", current_fvf_, prim_count);
    }
    rb->SubmitDrawCommand(std::move(cmd));
}

void D3DDeviceState::DrawIndexedPrimitiveUP(uint32_t prim_type, uint32_t /*min_idx*/, uint32_t num_verts,
                                            uint32_t prim_count, uint64_t index_data_ptr, uint32_t index_fmt,
                                            uint64_t vertex_data_ptr, uint32_t stride) {
    ScopedD3DTimer d3d_timer(emu_);
    auto* rb = emu_.RenderBackend();
    if (!rb || !vertex_data_ptr || !index_data_ptr) {
        LogD3DStub("D3DDevice::DrawIndexedPrimitiveUP(SKIPPED)",
                   !rb ? "noBackend" : (!vertex_data_ptr ? "nullVertexPtr" : "nullIndexPtr"));
        return;
    }

    EmitBackbufferQuadIfNeeded();
    uint32_t eff_stride = (stride != 0) ? stride : ComputeFvfStride(current_fvf_);
    uint32_t eff_fvf = ResolveEffectiveFvf(current_fvf_, eff_stride);
    uint32_t icount = ComputeVertexCount(prim_type, prim_count);
    size_t idx_sz = (index_fmt == 102) ? 4 : 2;
    scratch_indices_.resize(icount);
    uint32_t max_index = 0;
    if (icount > 0) {
        const size_t ib_bytes = static_cast<size_t>(icount) * idx_sz;
        const uint8_t* ib_ptr = emu_.Memory().TranslateGuestPtr(index_data_ptr, ib_bytes);
        if (!ib_ptr) {
            scratch_ib_bytes_.resize(ib_bytes);
            if (!emu_.Memory().ReadBytes(index_data_ptr, scratch_ib_bytes_.data(), ib_bytes)) {
                std::memset(scratch_ib_bytes_.data(), 0, ib_bytes);
            }
            ib_ptr = scratch_ib_bytes_.data();
        }
        if (idx_sz == 4) {
            for (uint32_t i = 0; i < icount; ++i) {
                uint32_t v = 0;
                std::memcpy(&v, ib_ptr + static_cast<size_t>(i) * 4, 4);
                scratch_indices_[i] = static_cast<uint16_t>(v);
                max_index = std::max(max_index, v & 0xFFFFU);
            }
        } else {
            for (uint32_t i = 0; i < icount; ++i) {
                uint16_t v = 0;
                std::memcpy(&v, ib_ptr + static_cast<size_t>(i) * 2, 2);
                scratch_indices_[i] = v;
                max_index = std::max<uint32_t>(max_index, v);
            }
        }
    }

    uint32_t verts_to_read = std::max<uint32_t>(num_verts, max_index + 1);
    D3DDrawCommand cmd;
    ParseVertices(current_fvf_, vertex_data_ptr, verts_to_read, stride, scratch_verts_, cmd.is_2d_rhw, cmd.has_texcoord);
    ExpandTrianglesIfNeeded(prim_type, scratch_verts_, scratch_indices_, cmd);
    PopulateCommonDrawState(cmd);
    ++frame_draw_calls_;
    if (cmd.is_2d_rhw) ++frame_rhw_draw_calls_;
    else ++frame_3d_draw_calls_;
    ++draw_calls_in_window_;
    ++total_draw_calls_;

    if (!cmd.is_2d_rhw && !auto_dump_3d_done_) {
        auto_dump_3d_done_ = true;
        if (!dump_active_this_frame_) {
            ActivateFrameDump("AUTO_FIRST_3D_XYZ");
        } else {
            dump_trigger_reason_ += "+AUTO_FIRST_3D_XYZ";
        }
    }
    if (IsDumpRecordingOrBuffering()) {
        std::string ib_desc = "UP(user_idx_ptr, fmt=" + std::to_string(index_fmt) +
                              ", numVerts=" + std::to_string(num_verts) + ")";
        DumpDrawCall("DrawIndexedPrimitiveUP", prim_type, prim_count, current_fvf_, eff_fvf, eff_stride,
                     "UP(user_ptr)", ib_desc, scratch_verts_, scratch_indices_, cmd);
    }

    if ((created_textures_ > 0 && !frame_trace_done_) || (created_textures_ == 0 && !untex_trace_done_)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "DrawIndexedPrimitiveUP(pt=%u, count=%u, fvf=0x%X, tex=%u, blend=%d)",
                      prim_type, prim_count, current_fvf_, cmd.texture, static_cast<int>(cmd.blend_mode));
        TraceFirstTexturedFrame(buf);
        TraceFirstUntexturedFrame(buf);
    }
    if (!cmd.is_2d_rhw && trace_3d_frames_remaining_ > 0 && trace_3d_lines_ < 96) {
        Trace3DDrawStateIfNeeded(cmd, "DrawIndexedPrimitiveUP", current_fvf_, prim_count);
    }
    rb->SubmitDrawCommand(std::move(cmd));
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

bool D3DDeviceState::FormatHasAlpha(uint32_t d3dfmt) {
    switch (d3dfmt) {
        case kD3dFmtX8R8G8B8:
        case kD3dFmtX8B8G8R8:
        case kD3dFmtR5G6B5:
        case kD3dFmtX1R5G5B5:
        case kD3dFmtX4R4G4B4:
        case kD3dFmtR8G8B8:
        case kD3dFmtL8:
            return false;
        default:
            return true;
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

void D3DDeviceState::TransformPoint3D(const std::array<float, 16>& mvp, float x, float y, float z, float out[4]) {
    for (int col = 0; col < 4; ++col) {
        out[col] = x * mvp[0 + col] + y * mvp[4 + col] + z * mvp[8 + col] + mvp[12 + col];
    }
}

void D3DDeviceState::TransformTexCoord2D(const std::array<float, 16>& tex_mat, uint32_t ttff_flags,
                                        float u, float v, float& out_u, float& out_v) {
    const uint32_t count = ttff_flags & 0xFFU;
    if (count == 0) {
        out_u = u;
        out_v = v;
        return;
    }
    const bool projected = (ttff_flags & kD3dTtffProjected) != 0;
    const float tx = u * tex_mat[0] + v * tex_mat[4] + tex_mat[8];
    const float ty = u * tex_mat[1] + v * tex_mat[5] + tex_mat[9];
    const float tz = u * tex_mat[2] + v * tex_mat[6] + tex_mat[10];
    const float tw = u * tex_mat[3] + v * tex_mat[7] + tex_mat[11];
    if (count == kD3dTtffCount1) {
        out_u = tx;
        out_v = 0.0f;
    } else if (count == kD3dTtffCount2) {
        out_u = tx;
        out_v = ty;
    } else if (count == kD3dTtffCount3) {
        if (projected && std::fabs(tz) > 1e-6f) {
            out_u = tx / tz;
            out_v = ty / tz;
        } else {
            out_u = tx;
            out_v = ty;
        }
    } else {
        if (projected && std::fabs(tw) > 1e-6f) {
            out_u = tx / tw;
            out_v = ty / tw;
        } else {
            out_u = tx;
            out_v = ty;
        }
    }
}

float D3DDeviceState::ComputeLinearFogFactor(float depth, float fog_start, float fog_end) {
    const float range = fog_end - fog_start;
    if (std::fabs(range) < 1e-5f) {
        return (depth <= fog_start) ? 1.0f : 0.0f;
    }
    return std::clamp((fog_end - depth) / range, 0.0f, 1.0f);
}

}  // namespace aetherwin::hle
