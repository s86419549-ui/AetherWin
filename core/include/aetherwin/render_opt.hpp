#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include "aetherwin/backends.hpp"

namespace aetherwin {

class RingBumpAllocator {
public:
    static constexpr uint32_t kDefaultSlots = 3;
    static constexpr size_t kPageAlign = 4096;

    struct AllocResult {
        size_t offset = 0;
        size_t new_capacity = 0;
        bool grew = false;
    };

    explicit RingBumpAllocator(size_t initial_capacity_bytes = 4 * 1024 * 1024) {
        size_t aligned_cap = AlignUpSize(std::max<size_t>(initial_capacity_bytes, kPageAlign), kPageAlign);
        for (auto& slot : slots_) {
            slot.capacity = aligned_cap;
            slot.offset = 0;
            slot.total_grows = 0;
        }
    }

    void BeginFrame(uint32_t slot_index) noexcept {
        slots_[slot_index % kDefaultSlots].offset = 0;
    }

    bool Reserve(uint32_t slot_index, size_t additional_bytes, size_t& out_new_capacity) noexcept {
        SlotState& slot = slots_[slot_index % kDefaultSlots];
        if (slot.offset + additional_bytes <= slot.capacity) {
            out_new_capacity = slot.capacity;
            return false;
        }
        size_t new_cap = std::max<size_t>(slot.capacity, kPageAlign);
        const size_t min_needed = std::max(additional_bytes, slot.capacity + 1);
        while (new_cap < min_needed) {
            new_cap *= 2;
        }
        new_cap = AlignUpSize(new_cap, kPageAlign);
        slot.capacity = new_cap;
        slot.offset = 0;
        ++slot.total_grows;
        out_new_capacity = new_cap;
        return true;
    }

    AllocResult Allocate(uint32_t slot_index, size_t size_bytes, size_t alignment) noexcept {
        SlotState& slot = slots_[slot_index % kDefaultSlots];
        size_t align = std::max<size_t>(alignment, 1);
        size_t aligned = AlignUpSize(slot.offset, align);
        size_t needed = aligned + size_bytes;

        bool grew = false;
        if (needed > slot.capacity) {
            size_t new_cap = std::max<size_t>(slot.capacity, kPageAlign);
            while (new_cap < needed) {
                new_cap *= 2;
            }
            new_cap = AlignUpSize(new_cap, kPageAlign);
            slot.capacity = new_cap;
            ++slot.total_grows;
            grew = true;
        }

        slot.offset = needed;
        return AllocResult{aligned, slot.capacity, grew};
    }

    size_t SlotCapacity(uint32_t slot_index) const noexcept {
        return slots_[slot_index % kDefaultSlots].capacity;
    }

    size_t SlotUsed(uint32_t slot_index) const noexcept {
        return slots_[slot_index % kDefaultSlots].offset;
    }

    uint64_t TotalGrows() const noexcept {
        uint64_t total = 0;
        for (const auto& s : slots_) {
            total += s.total_grows;
        }
        return total;
    }

private:
    static size_t AlignUpSize(size_t v, size_t align) noexcept {
        return (v + align - 1) & ~(align - 1);
    }

    struct SlotState {
        size_t capacity = 0;
        size_t offset = 0;
        uint64_t total_grows = 0;
    };

    std::array<SlotState, kDefaultSlots> slots_{};
};

inline uint64_t MakePsoCacheKey(bool alpha_blend_enable, uint32_t src_blend, uint32_t dst_blend,
                                uint32_t blend_op, bool depth_attached) noexcept {
    uint64_t key = 0;
    key |= (alpha_blend_enable ? 1ULL : 0ULL);
    key |= (static_cast<uint64_t>(depth_attached ? 1U : 0U) << 1);
    key |= (static_cast<uint64_t>(blend_op & 0xFU) << 4);
    key |= (static_cast<uint64_t>(src_blend & 0x1FU) << 8);
    key |= (static_cast<uint64_t>(dst_blend & 0x1FU) << 16);
    return key;
}

inline uint32_t MakeDepthStencilCacheKey(bool z_enable, bool z_write_enable, uint32_t z_func) noexcept {
    uint32_t key = 0;
    key |= (z_enable ? 1U : 0U);
    key |= (z_write_enable ? 2U : 0U);
    key |= ((z_func & 0xFU) << 4);
    return key;
}

inline uint32_t MakeSamplerCacheKey(uint32_t address_u, uint32_t address_v) noexcept {
    return (address_u & 0xFFFFU) | ((address_v & 0xFFFFU) << 16);
}

inline bool CanBatchDrawCommands(const D3DDrawCommand& a, const D3DDrawCommand& b) noexcept {
    if (a.primitive_type != D3DPrimitiveKind::TriangleList ||
        b.primitive_type != D3DPrimitiveKind::TriangleList) {
        return false;
    }
    if (a.vertices.empty() || b.vertices.empty()) {
        return false;
    }
    if (a.vertices.size() + b.vertices.size() > 65535U) {
        return false;
    }
    if (a.is_2d_rhw != b.is_2d_rhw ||
        a.has_texcoord != b.has_texcoord ||
        a.blend_mode != b.blend_mode ||
        a.alpha_blend_enable != b.alpha_blend_enable ||
        a.src_blend != b.src_blend ||
        a.dst_blend != b.dst_blend ||
        a.blend_op != b.blend_op ||
        a.texture != b.texture ||
        a.texture_has_alpha != b.texture_has_alpha ||
        a.alpha_test_enable != b.alpha_test_enable ||
        a.alpha_ref != b.alpha_ref ||
        a.alpha_func != b.alpha_func ||
        a.texture_factor != b.texture_factor ||
        a.color_op != b.color_op ||
        a.color_arg1 != b.color_arg1 ||
        a.color_arg2 != b.color_arg2 ||
        a.alpha_op != b.alpha_op ||
        a.alpha_arg1 != b.alpha_arg1 ||
        a.alpha_arg2 != b.alpha_arg2 ||
        a.address_u != b.address_u ||
        a.address_v != b.address_v ||
        a.z_enable != b.z_enable ||
        a.z_write_enable != b.z_write_enable ||
        a.z_func != b.z_func ||
        a.cull_mode != b.cull_mode ||
        a.fog_enable != b.fog_enable ||
        a.fog_color != b.fog_color ||
        a.fog_start != b.fog_start ||
        a.fog_end != b.fog_end ||
        a.fog_table_mode != b.fog_table_mode ||
        a.fog_vertex_mode != b.fog_vertex_mode ||
        a.fog_density != b.fog_density ||
        a.range_fog_enable != b.range_fog_enable ||
        a.viewport_x != b.viewport_x ||
        a.viewport_y != b.viewport_y ||
        a.viewport_width != b.viewport_width ||
        a.viewport_height != b.viewport_height ||
        a.viewport_min_z != b.viewport_min_z ||
        a.viewport_max_z != b.viewport_max_z ||
        a.backbuffer_width != b.backbuffer_width ||
        a.backbuffer_height != b.backbuffer_height ||
        a.tex0_transform_flags != b.tex0_transform_flags ||
        a.is_perspective != b.is_perspective) {
        return false;
    }
    if (!a.is_2d_rhw) {
        if (a.mvp != b.mvp || a.mv != b.mv) {
            return false;
        }
    }
    if (a.tex0_transform_flags != 0) {
        if (a.tex0_matrix != b.tex0_matrix) {
            return false;
        }
    }
    return true;
}

inline bool TryAppendBatchedDraw(D3DDrawCommand& dst, const D3DDrawCommand& src) {
    if (!CanBatchDrawCommands(dst, src)) {
        return false;
    }
    if (dst.indices.empty() && src.indices.empty()) {
        dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
        return true;
    }

    if (dst.indices.empty()) {
        dst.indices.reserve(dst.vertices.size());
        for (size_t i = 0; i < dst.vertices.size(); ++i) {
            dst.indices.push_back(static_cast<uint16_t>(i));
        }
    }
    const uint16_t base_vtx = static_cast<uint16_t>(dst.vertices.size());
    dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
    if (src.indices.empty()) {
        dst.indices.reserve(dst.indices.size() + src.vertices.size());
        for (size_t i = 0; i < src.vertices.size(); ++i) {
            dst.indices.push_back(static_cast<uint16_t>(base_vtx + i));
        }
    } else {
        dst.indices.reserve(dst.indices.size() + src.indices.size());
        for (uint16_t idx : src.indices) {
            dst.indices.push_back(static_cast<uint16_t>(base_vtx + idx));
        }
    }
    return true;
}

}  // namespace aetherwin
