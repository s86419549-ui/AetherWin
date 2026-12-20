#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "aetherwin/types.hpp"

struct uc_struct;
using uc_engine = struct uc_struct;

namespace aetherwin {

struct AlignedHostBlock {
    uint8_t* data = nullptr;
    size_t size = 0;

    AlignedHostBlock() = default;
    explicit AlignedHostBlock(size_t sz);
    ~AlignedHostBlock();

    AlignedHostBlock(const AlignedHostBlock&) = delete;
    AlignedHostBlock& operator=(const AlignedHostBlock&) = delete;
};

struct MemRegion {
    uint64_t base = 0;
    uint64_t size = 0;
    uint32_t perms = 0;
    std::shared_ptr<AlignedHostBlock> host_block;
    size_t host_offset = 0;
};

struct VirtualAllocBlock {
    uint64_t base = 0;
    uint64_t size = 0;
};

struct HeapBlock {
    uint64_t base = 0;
    uint64_t size = 0;
    uint64_t span_size = 0;
};

class MemoryManager {
public:
    MemoryManager() = default;
    ~MemoryManager();

    void Initialize(uc_engine* uc, Arch arch);
    void Reset();

    bool Map(uint64_t addr, uint64_t size, uint32_t perms);
    bool Unmap(uint64_t addr, uint64_t size);
    bool Protect(uint64_t addr, uint64_t size, uint32_t perms);
    bool IsMapped(uint64_t addr, uint64_t size = 1) const;

    uint64_t AllocateVirtual(uint64_t preferred_addr, uint64_t size, uint32_t perms, bool zero_init = true);
    bool FreeVirtual(uint64_t addr);

    uint64_t AllocateHeap(uint64_t size, bool zero_init = false);
    uint64_t ReallocHeap(uint64_t old_addr, uint64_t new_size, bool zero_init = false);
    bool FreeHeap(uint64_t addr);
    uint64_t HeapBlockSize(uint64_t addr) const;

    uint64_t AllocateCom(uint64_t size, uint64_t alignment = 16);
    void FreeCom(uint64_t addr, uint64_t size);

    const uint8_t* TranslateGuestPtr(uint64_t addr, size_t size) const;
    uint8_t* TranslateGuestPtrWritable(uint64_t addr, size_t size, bool allow_exec = false);

    bool ReadBytes(uint64_t addr, void* out, size_t size) const;
    bool WriteBytes(uint64_t addr, const void* data, size_t size);
    bool ZeroFill(uint64_t addr, size_t size);

    uint8_t ReadU8(uint64_t addr) const;
    uint16_t ReadU16(uint64_t addr) const;
    uint32_t ReadU32(uint64_t addr) const;
    uint64_t ReadU64(uint64_t addr) const;
    uint64_t ReadPointer(uint64_t addr) const;

    bool WriteU8(uint64_t addr, uint8_t value);
    bool WriteU16(uint64_t addr, uint16_t value);
    bool WriteU32(uint64_t addr, uint32_t value);
    bool WriteU64(uint64_t addr, uint64_t value);
    bool WritePointer(uint64_t addr, uint64_t value);

    std::string ReadCString(uint64_t addr, size_t max_len = 65536) const;
    std::u16string ReadWString(uint64_t addr, size_t max_chars = 65536) const;
    bool WriteCString(uint64_t addr, const std::string& str);
    bool WriteWString(uint64_t addr, const std::u16string& str);

    size_t PointerSize() const noexcept { return arch_ == Arch::X86_64 ? 8 : 4; }
    Arch Architecture() const noexcept { return arch_; }

    uint64_t UcReadCount() const noexcept { return uc_read_count_; }
    uint64_t DirectReadCount() const noexcept { return direct_read_count_; }
    uint64_t ConsumeUcReadCount() noexcept {
        uint64_t v = uc_read_count_;
        uc_read_count_ = 0;
        return v;
    }
    uint64_t ConsumeDirectReadCount() noexcept {
        uint64_t v = direct_read_count_;
        direct_read_count_ = 0;
        return v;
    }

private:
    struct RegionCacheSlot {
        uint64_t base = 0;
        uint64_t end = 0;
        uint32_t perms = 0;
        uint8_t* host_ptr = nullptr;
    };

    void InvalidateCache() const noexcept;
    bool FindMappedRegionForRange(uint64_t addr, size_t size, RegionCacheSlot& out_slot) const;
    uint64_t FindFreeRange(uint64_t min_addr, uint64_t max_addr, uint64_t aligned_size) const;
    bool EnsureMappedRange(uint64_t start, uint64_t size, uint32_t perms);

    uc_engine* uc_ = nullptr;
    Arch arch_ = Arch::X86_32;

    std::map<uint64_t, MemRegion> regions_;
    std::map<uint64_t, VirtualAllocBlock> virtual_blocks_;
    std::map<uint64_t, HeapBlock> heap_blocks_;
    std::map<uint64_t, uint64_t> heap_free_by_addr_;
    std::multimap<uint64_t, uint64_t> heap_free_by_size_;
    std::map<uint64_t, std::vector<uint64_t>> com_free_slots_;

    mutable RegionCacheSlot cache_[2]{};
    mutable uint8_t cache_next_ = 0;
    mutable uint64_t uc_read_count_ = 0;
    mutable uint64_t direct_read_count_ = 0;

    uint64_t next_virtual_cursor_ = 0;
    uint64_t heap_bump_cursor_ = 0;
    uint64_t heap_mapped_end_ = 0;
    uint64_t heap_limit_ = 0;

    uint64_t com_cursor_ = 0;
    uint64_t com_end_ = 0;
};

}  // namespace aetherwin
