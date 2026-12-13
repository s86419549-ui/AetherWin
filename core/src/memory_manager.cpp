#include "aetherwin/memory_manager.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <cstring>

namespace aetherwin {

void MemoryManager::Initialize(uc_engine* uc, Arch arch) {
    Reset();
    uc_ = uc;
    arch_ = arch;
    if (arch == Arch::X86_32) {
        next_virtual_cursor_ = layout32::kHeapBase;
        heap_bump_cursor_ = 0x20000000ULL;
        heap_mapped_end_ = heap_bump_cursor_;
        heap_limit_ = layout32::kHeapLimit;
        com_cursor_ = layout32::kComBase;
        com_end_ = layout32::kComBase + layout32::kComSize;
    } else {
        next_virtual_cursor_ = layout64::kHeapBase;
        heap_bump_cursor_ = 0x0000000400000000ULL;
        heap_mapped_end_ = heap_bump_cursor_;
        heap_limit_ = layout64::kHeapLimit;
        com_cursor_ = layout64::kComBase;
        com_end_ = layout64::kComBase + layout64::kComSize;
    }
}

void MemoryManager::Reset() {
    uc_ = nullptr;
    regions_.clear();
    virtual_blocks_.clear();
    heap_blocks_.clear();
    next_virtual_cursor_ = 0;
    heap_bump_cursor_ = 0;
    heap_mapped_end_ = 0;
    heap_limit_ = 0;
    com_cursor_ = 0;
    com_end_ = 0;
}

bool MemoryManager::Map(uint64_t addr, uint64_t size, uint32_t perms) {
    if (!uc_ || size == 0) {
        return false;
    }
    uint64_t start = AlignDown(addr, kPageSize);
    uint64_t end = AlignUp(addr + size, kPageSize);
    return EnsureMappedRange(start, end - start, perms);
}

bool MemoryManager::EnsureMappedRange(uint64_t start, uint64_t size, uint32_t perms) {
    if (!uc_ || size == 0) {
        return false;
    }
    uint64_t cur = start;
    uint64_t end = start + size;

    while (cur < end) {
        // Find first region overlapping or after cur
        auto it = regions_.lower_bound(cur);
        if (it != regions_.begin()) {
            auto prev = std::prev(it);
            if (prev->first + prev->second.size > cur) {
                it = prev;
            }
        }

        if (it != regions_.end() && it->first <= cur && (it->first + it->second.size) > cur) {
            // Already mapped here; advance to end of existing region
            uint64_t reg_end = it->first + it->second.size;
            uint64_t overlap_end = std::min(end, reg_end);
            uint32_t merged_perms = it->second.perms | perms;
            if (merged_perms != it->second.perms) {
                uc_mem_protect(uc_, it->first, static_cast<size_t>(it->second.size), merged_perms);
                it->second.perms = merged_perms;
            }
            cur = overlap_end;
            continue;
        }

        uint64_t gap_end = end;
        if (it != regions_.end() && it->first < gap_end) {
            gap_end = it->first;
        }
        uint64_t gap_size = gap_end - cur;
        if (gap_size > 0) {
            uc_err err = uc_mem_map(uc_, cur, static_cast<size_t>(gap_size), perms);
            if (err != UC_ERR_OK) {
                return false;
            }
            regions_[cur] = MemRegion{cur, gap_size, perms};
            cur = gap_end;
        }
    }
    return true;
}

bool MemoryManager::Unmap(uint64_t addr, uint64_t size) {
    if (!uc_ || size == 0) {
        return false;
    }
    uint64_t start = AlignDown(addr, kPageSize);
    uint64_t end = AlignUp(addr + size, kPageSize);
    if (uc_mem_unmap(uc_, start, static_cast<size_t>(end - start)) != UC_ERR_OK) {
        return false;
    }
    auto it = regions_.begin();
    while (it != regions_.end()) {
        uint64_t r_start = it->first;
        uint64_t r_end = r_start + it->second.size;
        if (r_end <= start || r_start >= end) {
            ++it;
            continue;
        }
        uint32_t perms = it->second.perms;
        it = regions_.erase(it);
        if (r_start < start) {
            regions_[r_start] = MemRegion{r_start, start - r_start, perms};
        }
        if (r_end > end) {
            regions_[end] = MemRegion{end, r_end - end, perms};
        }
    }
    return true;
}

bool MemoryManager::Protect(uint64_t addr, uint64_t size, uint32_t perms) {
    if (!uc_ || size == 0) {
        return false;
    }
    uint64_t start = AlignDown(addr, kPageSize);
    uint64_t end = AlignUp(addr + size, kPageSize);
    return uc_mem_protect(uc_, start, static_cast<size_t>(end - start), perms) == UC_ERR_OK;
}

bool MemoryManager::IsMapped(uint64_t addr, uint64_t size) const {
    if (size == 0) {
        return true;
    }
    uint64_t cur = addr;
    uint64_t end = addr + size;
    while (cur < end) {
        auto it = regions_.upper_bound(cur);
        if (it == regions_.begin()) {
            return false;
        }
        --it;
        if (it->first + it->second.size <= cur) {
            return false;
        }
        cur = it->first + it->second.size;
    }
    return true;
}

uint64_t MemoryManager::FindFreeRange(uint64_t min_addr, uint64_t max_addr, uint64_t aligned_size) const {
    uint64_t candidate = AlignUp(min_addr, kPageSize);
    for (const auto& [base, reg] : regions_) {
        uint64_t reg_end = base + reg.size;
        if (reg_end <= candidate) {
            continue;
        }
        if (candidate + aligned_size <= base) {
            return candidate;
        }
        if (reg_end > candidate) {
            candidate = AlignUp(reg_end, kPageSize);
        }
        if (candidate + aligned_size > max_addr) {
            return 0;
        }
    }
    if (candidate + aligned_size <= max_addr) {
        return candidate;
    }
    return 0;
}

uint64_t MemoryManager::AllocateVirtual(uint64_t preferred_addr, uint64_t size, uint32_t perms, bool zero_init) {
    if (!uc_ || size == 0) {
        return 0;
    }
    uint64_t aligned_size = AlignUp(size, kPageSize);
    uint64_t addr = 0;
    if (preferred_addr != 0) {
        uint64_t pref = AlignDown(preferred_addr, kPageSize);
        uint64_t end = AlignUp(preferred_addr + size, kPageSize);
        aligned_size = end - pref;
        // Check if requested range overlaps existing mapped regions
        bool overlap = false;
        for (const auto& [base, reg] : regions_) {
            if (!(base + reg.size <= pref || base >= end)) {
                overlap = true;
                break;
            }
        }
        if (!overlap) {
            addr = pref;
        }
    }
    if (addr == 0) {
        uint64_t min_base = (arch_ == Arch::X86_32) ? layout32::kHeapBase : layout64::kHeapBase;
        uint64_t max_base = (arch_ == Arch::X86_32) ? 0x20000000ULL : 0x0000000400000000ULL;
        addr = FindFreeRange(std::max(next_virtual_cursor_, min_base), max_base, aligned_size);
        if (addr == 0) {
            addr = FindFreeRange(min_base, max_base, aligned_size);
        }
        if (addr != 0) {
            next_virtual_cursor_ = addr + aligned_size;
        }
    }
    if (addr == 0) {
        return 0;
    }
    if (!EnsureMappedRange(addr, aligned_size, perms)) {
        return 0;
    }
    if (zero_init) {
        ZeroFill(addr, static_cast<size_t>(aligned_size));
    }
    virtual_blocks_[addr] = VirtualAllocBlock{addr, aligned_size};
    return addr;
}

bool MemoryManager::FreeVirtual(uint64_t addr) {
    if (addr == 0) {
        return true;
    }
    auto it = virtual_blocks_.find(AlignDown(addr, kPageSize));
    if (it == virtual_blocks_.end()) {
        return false;
    }
    uint64_t size = it->second.size;
    virtual_blocks_.erase(it);
    return Unmap(addr, size);
}

uint64_t MemoryManager::AllocateHeap(uint64_t size, bool zero_init) {
    if (!uc_) {
        return 0;
    }
    uint64_t alloc_size = std::max<uint64_t>(size, 16);
    uint64_t aligned_size = AlignUp(alloc_size, 16);

    uint64_t addr = AlignUp(heap_bump_cursor_, 16);
    if (addr + aligned_size > heap_limit_) {
        return 0;
    }
    if (addr + aligned_size > heap_mapped_end_) {
        uint64_t map_start = AlignUp(heap_mapped_end_, kPageSize);
        uint64_t map_end = AlignUp(addr + aligned_size, kPageSize);
        // Reserve at least 64KB chunk to reduce uc_mem_map calls
        map_end = std::max(map_end, std::min(heap_limit_, map_start + 0x10000ULL));
        if (!EnsureMappedRange(map_start, map_end - map_start, UC_PROT_READ | UC_PROT_WRITE)) {
            return 0;
        }
        heap_mapped_end_ = map_end;
    }

    heap_bump_cursor_ = addr + aligned_size;
    heap_blocks_[addr] = HeapBlock{addr, alloc_size, heap_mapped_end_};
    if (zero_init) {
        ZeroFill(addr, static_cast<size_t>(aligned_size));
    }
    return addr;
}

uint64_t MemoryManager::ReallocHeap(uint64_t old_addr, uint64_t new_size, bool zero_init) {
    if (old_addr == 0) {
        return AllocateHeap(new_size, zero_init);
    }
    auto it = heap_blocks_.find(old_addr);
    uint64_t old_size = (it != heap_blocks_.end()) ? it->second.size : 0;
    if (new_size <= old_size && it != heap_blocks_.end()) {
        it->second.size = new_size;
        return old_addr;
    }
    uint64_t new_addr = AllocateHeap(new_size, zero_init);
    if (new_addr == 0) {
        return 0;
    }
    if (old_size > 0) {
        std::vector<uint8_t> buf(static_cast<size_t>(std::min(old_size, new_size)));
        if (ReadBytes(old_addr, buf.data(), buf.size())) {
            WriteBytes(new_addr, buf.data(), buf.size());
        }
    }
    FreeHeap(old_addr);
    return new_addr;
}

bool MemoryManager::FreeHeap(uint64_t addr) {
    if (addr == 0) {
        return true;
    }
    auto it = heap_blocks_.find(addr);
    if (it == heap_blocks_.end()) {
        return false;
    }
    heap_blocks_.erase(it);
    return true;
}

uint64_t MemoryManager::HeapBlockSize(uint64_t addr) const {
    auto it = heap_blocks_.find(addr);
    if (it == heap_blocks_.end()) {
        return 0;
    }
    return it->second.size;
}

uint64_t MemoryManager::AllocateCom(uint64_t size, uint64_t alignment) {
    uint64_t aligned = AlignUp(com_cursor_, std::max<uint64_t>(alignment, 8));
    uint64_t end = aligned + AlignUp(size, 8);
    if (end > com_end_) {
        return 0;
    }
    com_cursor_ = end;
    ZeroFill(aligned, static_cast<size_t>(end - aligned));
    return aligned;
}

bool MemoryManager::ReadBytes(uint64_t addr, void* out, size_t size) const {
    if (!uc_ || (!out && size > 0)) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    return uc_mem_read(uc_, addr, out, size) == UC_ERR_OK;
}

bool MemoryManager::WriteBytes(uint64_t addr, const void* data, size_t size) {
    if (!uc_ || (!data && size > 0)) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    return uc_mem_write(uc_, addr, data, size) == UC_ERR_OK;
}

bool MemoryManager::ZeroFill(uint64_t addr, size_t size) {
    if (!uc_ || size == 0) {
        return true;
    }
    constexpr size_t kChunk = 4096;
    static const uint8_t kZeros[kChunk] = {};
    size_t offset = 0;
    while (offset < size) {
        size_t n = std::min(kChunk, size - offset);
        if (uc_mem_write(uc_, addr + offset, kZeros, n) != UC_ERR_OK) {
            return false;
        }
        offset += n;
    }
    return true;
}

uint8_t MemoryManager::ReadU8(uint64_t addr) const {
    uint8_t v = 0;
    ReadBytes(addr, &v, sizeof(v));
    return v;
}

uint16_t MemoryManager::ReadU16(uint64_t addr) const {
    uint16_t v = 0;
    ReadBytes(addr, &v, sizeof(v));
    return v;
}

uint32_t MemoryManager::ReadU32(uint64_t addr) const {
    uint32_t v = 0;
    ReadBytes(addr, &v, sizeof(v));
    return v;
}

uint64_t MemoryManager::ReadU64(uint64_t addr) const {
    uint64_t v = 0;
    ReadBytes(addr, &v, sizeof(v));
    return v;
}

uint64_t MemoryManager::ReadPointer(uint64_t addr) const {
    return (arch_ == Arch::X86_64) ? ReadU64(addr) : static_cast<uint64_t>(ReadU32(addr));
}

bool MemoryManager::WriteU8(uint64_t addr, uint8_t value) {
    return WriteBytes(addr, &value, sizeof(value));
}

bool MemoryManager::WriteU16(uint64_t addr, uint16_t value) {
    return WriteBytes(addr, &value, sizeof(value));
}

bool MemoryManager::WriteU32(uint64_t addr, uint32_t value) {
    return WriteBytes(addr, &value, sizeof(value));
}

bool MemoryManager::WriteU64(uint64_t addr, uint64_t value) {
    return WriteBytes(addr, &value, sizeof(value));
}

bool MemoryManager::WritePointer(uint64_t addr, uint64_t value) {
    if (arch_ == Arch::X86_64) {
        return WriteU64(addr, value);
    }
    return WriteU32(addr, static_cast<uint32_t>(value));
}

std::string MemoryManager::ReadCString(uint64_t addr, size_t max_len) const {
    std::string out;
    if (!uc_ || addr == 0) {
        return out;
    }
    for (size_t i = 0; i < max_len; ++i) {
        uint8_t ch = 0;
        if (!ReadBytes(addr + i, &ch, 1) || ch == 0) {
            break;
        }
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::u16string MemoryManager::ReadWString(uint64_t addr, size_t max_chars) const {
    std::u16string out;
    if (!uc_ || addr == 0) {
        return out;
    }
    for (size_t i = 0; i < max_chars; ++i) {
        uint16_t ch = 0;
        if (!ReadBytes(addr + i * 2, &ch, 2) || ch == 0) {
            break;
        }
        out.push_back(static_cast<char16_t>(ch));
    }
    return out;
}

bool MemoryManager::WriteCString(uint64_t addr, const std::string& str) {
    return WriteBytes(addr, str.data(), str.size()) && WriteU8(addr + str.size(), 0);
}

bool MemoryManager::WriteWString(uint64_t addr, const std::u16string& str) {
    return WriteBytes(addr, str.data(), str.size() * 2) && WriteU16(addr + str.size() * 2, 0);
}

}  // namespace aetherwin
