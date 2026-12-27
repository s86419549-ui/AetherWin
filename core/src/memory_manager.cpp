#include "aetherwin/memory_manager.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace aetherwin {

namespace {

constexpr size_t kHostBlockAlignment = 16384;

}  // namespace

AlignedHostBlock::AlignedHostBlock(size_t sz) {
    if (sz == 0) return;
#ifdef _WIN32
    data = static_cast<uint8_t*>(_aligned_malloc(sz, kHostBlockAlignment));
#else
    void* ptr = nullptr;
    if (posix_memalign(&ptr, kHostBlockAlignment, sz) == 0) {
        data = static_cast<uint8_t*>(ptr);
    }
#endif
    if (data) {
        size = sz;
        std::memset(data, 0, sz);
    }
}

AlignedHostBlock::~AlignedHostBlock() {
    if (data) {
#ifdef _WIN32
        _aligned_free(data);
#else
        std::free(data);
#endif
        data = nullptr;
        size = 0;
    }
}

MemoryManager::~MemoryManager() {
    Reset();
}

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
    InvalidateCache();
    uc_ = nullptr;
    regions_.clear();
    virtual_blocks_.clear();
    heap_blocks_.clear();
    heap_free_by_addr_.clear();
    heap_free_by_size_.clear();
    com_free_slots_.clear();
    uc_read_count_ = 0;
    direct_read_count_ = 0;
    next_virtual_cursor_ = 0;
    heap_bump_cursor_ = 0;
    heap_mapped_end_ = 0;
    heap_limit_ = 0;
    com_cursor_ = 0;
    com_end_ = 0;
}

void MemoryManager::InvalidateCache() const noexcept {
    cache_[0] = RegionCacheSlot{};
    cache_[1] = RegionCacheSlot{};
    cache_next_ = 0;
}

bool MemoryManager::FindMappedRegionForRange(uint64_t addr, size_t size, RegionCacheSlot& out_slot) const {
    if (!uc_ || size == 0 || addr + size < addr) {
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        const auto& c = cache_[i];
        if (c.host_ptr && addr >= c.base && addr < c.end && size <= (c.end - addr)) {
            out_slot = c;
            return true;
        }
    }

    auto it = regions_.upper_bound(addr);
    if (it == regions_.begin()) {
        return false;
    }
    --it;
    const uint64_t reg_base = it->first;
    const uint64_t reg_end = reg_base + it->second.size;
    if (addr >= reg_end || size > (reg_end - addr)) {
        return false;
    }
    if (!it->second.host_block || !it->second.host_block->data) {
        return false;
    }

    RegionCacheSlot slot;
    slot.base = reg_base;
    slot.end = reg_end;
    slot.perms = it->second.perms;
    slot.host_ptr = it->second.host_block->data + it->second.host_offset;
    cache_[cache_next_] = slot;
    cache_next_ ^= 1U;
    out_slot = slot;
    return true;
}

const uint8_t* MemoryManager::TranslateGuestPtr(uint64_t addr, size_t size) const {
    RegionCacheSlot slot;
    if (!FindMappedRegionForRange(addr, size, slot)) {
        return nullptr;
    }
    return slot.host_ptr + (addr - slot.base);
}

uint8_t* MemoryManager::TranslateGuestPtrWritable(uint64_t addr, size_t size, bool allow_exec) {
    RegionCacheSlot slot;
    if (!FindMappedRegionForRange(addr, size, slot)) {
        return nullptr;
    }
    if ((slot.perms & UC_PROT_WRITE) == 0) {
        return nullptr;
    }
    if (!allow_exec && (slot.perms & UC_PROT_EXEC) != 0) {
        return nullptr;
    }
    return slot.host_ptr + (addr - slot.base);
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
    InvalidateCache();
    uint64_t cur = start;
    uint64_t end = start + size;

    while (cur < end) {
        auto it = regions_.lower_bound(cur);
        if (it != regions_.begin()) {
            auto prev = std::prev(it);
            if (prev->first + prev->second.size > cur) {
                it = prev;
            }
        }

        if (it != regions_.end() && it->first <= cur && (it->first + it->second.size) > cur) {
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
            auto block = std::make_shared<AlignedHostBlock>(static_cast<size_t>(gap_size));
            uc_err err = UC_ERR_OK;
            if (block->data) {
                err = uc_mem_map_ptr(uc_, cur, static_cast<size_t>(gap_size), perms, block->data);
            } else {
                block.reset();
                err = uc_mem_map(uc_, cur, static_cast<size_t>(gap_size), perms);
            }
            if (err != UC_ERR_OK) {
                return false;
            }
            regions_[cur] = MemRegion{cur, gap_size, perms, std::move(block), 0};
            cur = gap_end;
        }
    }
    return true;
}

bool MemoryManager::Unmap(uint64_t addr, uint64_t size) {
    if (!uc_ || size == 0) {
        return false;
    }
    InvalidateCache();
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
        MemRegion orig = std::move(it->second);
        it = regions_.erase(it);
        if (r_start < start) {
            regions_[r_start] = MemRegion{r_start, start - r_start, orig.perms, orig.host_block, orig.host_offset};
        }
        if (r_end > end) {
            size_t right_off = orig.host_offset + static_cast<size_t>(end - r_start);
            regions_[end] = MemRegion{end, r_end - end, orig.perms, orig.host_block, right_off};
        }
    }
    return true;
}

bool MemoryManager::Protect(uint64_t addr, uint64_t size, uint32_t perms) {
    if (!uc_ || size == 0) {
        return false;
    }
    InvalidateCache();
    uint64_t start = AlignDown(addr, kPageSize);
    uint64_t end = AlignUp(addr + size, kPageSize);
    if (uc_mem_protect(uc_, start, static_cast<size_t>(end - start), perms) != UC_ERR_OK) {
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
        if (r_start >= start && r_end <= end) {
            it->second.perms = perms;
            ++it;
            continue;
        }
        MemRegion orig = std::move(it->second);
        it = regions_.erase(it);
        if (r_start < start) {
            regions_[r_start] = MemRegion{r_start, start - r_start, orig.perms, orig.host_block, orig.host_offset};
        }
        uint64_t mid_start = std::max(r_start, start);
        uint64_t mid_end = std::min(r_end, end);
        regions_[mid_start] = MemRegion{mid_start, mid_end - mid_start, perms, orig.host_block,
                                        orig.host_offset + static_cast<size_t>(mid_start - r_start)};
        if (r_end > end) {
            regions_[end] = MemRegion{end, r_end - end, orig.perms, orig.host_block,
                                      orig.host_offset + static_cast<size_t>(end - r_start)};
        }
    }
    return true;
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

    // Best-fit search in coalesced free-list.
    uint64_t addr = 0;
    uint64_t span = aligned_size;
    auto fit = heap_free_by_size_.lower_bound(aligned_size);
    if (fit != heap_free_by_size_.end()) {
        uint64_t free_size = fit->first;
        addr = fit->second;
        heap_free_by_size_.erase(fit);
        heap_free_by_addr_.erase(addr);
        if (free_size >= aligned_size + 16) {
            uint64_t rem_addr = addr + aligned_size;
            uint64_t rem_size = free_size - aligned_size;
            heap_free_by_addr_[rem_addr] = rem_size;
            heap_free_by_size_.emplace(rem_size, rem_addr);
        } else {
            span = free_size;
        }
    } else {
        addr = AlignUp(heap_bump_cursor_, 16);
        if (addr + aligned_size > heap_limit_) {
            return 0;
        }
        if (addr + aligned_size > heap_mapped_end_) {
            uint64_t map_start = AlignUp(heap_mapped_end_, kPageSize);
            uint64_t map_end = AlignUp(addr + aligned_size, kPageSize);
            map_end = std::max(map_end, std::min<uint64_t>(heap_limit_, map_start + 0x100000ULL));
            if (!EnsureMappedRange(map_start, map_end - map_start, UC_PROT_READ | UC_PROT_WRITE)) {
                return 0;
            }
            heap_mapped_end_ = map_end;
        }
        heap_bump_cursor_ = addr + aligned_size;
    }

    heap_blocks_[addr] = HeapBlock{addr, alloc_size, span};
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
    uint64_t free_addr = it->second.base;
    uint64_t free_size = it->second.span_size;
    heap_blocks_.erase(it);

    auto erase_size_entry = [&](uint64_t sz, uint64_t a) {
        auto range = heap_free_by_size_.equal_range(sz);
        for (auto sit = range.first; sit != range.second; ++sit) {
            if (sit->second == a) {
                heap_free_by_size_.erase(sit);
                break;
            }
        }
    };

    // Coalesce with next adjacent free block
    auto next_it = heap_free_by_addr_.find(free_addr + free_size);
    if (next_it != heap_free_by_addr_.end()) {
        erase_size_entry(next_it->second, next_it->first);
        free_size += next_it->second;
        heap_free_by_addr_.erase(next_it);
    }

    // Coalesce with previous adjacent free block
    auto pos = heap_free_by_addr_.lower_bound(free_addr);
    if (pos != heap_free_by_addr_.begin()) {
        auto prev_it = std::prev(pos);
        if (prev_it->first + prev_it->second == free_addr) {
            erase_size_entry(prev_it->second, prev_it->first);
            free_addr = prev_it->first;
            free_size += prev_it->second;
            heap_free_by_addr_.erase(prev_it);
        }
    }

    heap_free_by_addr_[free_addr] = free_size;
    heap_free_by_size_.emplace(free_size, free_addr);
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
    uint64_t rounded = AlignUp(std::max<uint64_t>(size, 8), 8);
    if (alignment <= 16) {
        auto fit = com_free_slots_.find(rounded);
        if (fit != com_free_slots_.end() && !fit->second.empty()) {
            uint64_t addr = fit->second.back();
            fit->second.pop_back();
            ZeroFill(addr, static_cast<size_t>(rounded));
            return addr;
        }
    }
    uint64_t aligned = AlignUp(com_cursor_, std::max<uint64_t>(alignment, 8));
    uint64_t end = aligned + rounded;
    if (end > com_end_) {
        return 0;
    }
    com_cursor_ = end;
    ZeroFill(aligned, static_cast<size_t>(end - aligned));
    return aligned;
}

void MemoryManager::FreeCom(uint64_t addr, uint64_t size) {
    if (addr == 0 || size == 0) {
        return;
    }
    uint64_t rounded = AlignUp(std::max<uint64_t>(size, 8), 8);
    com_free_slots_[rounded].push_back(addr);
}

bool MemoryManager::ReadBytes(uint64_t addr, void* out, size_t size) const {
    if (!uc_ || (!out && size > 0)) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (const uint8_t* ptr = TranslateGuestPtr(addr, size)) {
        std::memcpy(out, ptr, size);
        ++direct_read_count_;
        return true;
    }
    ++uc_read_count_;
    return uc_mem_read(uc_, addr, out, size) == UC_ERR_OK;
}

bool MemoryManager::WriteBytes(uint64_t addr, const void* data, size_t size) {
    if (!uc_ || (!data && size > 0)) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (uint8_t* ptr = TranslateGuestPtrWritable(addr, size, false)) {
        std::memcpy(ptr, data, size);
        return true;
    }
    return uc_mem_write(uc_, addr, data, size) == UC_ERR_OK;
}

bool MemoryManager::ZeroFill(uint64_t addr, size_t size) {
    if (!uc_ || size == 0) {
        return true;
    }
    if (uint8_t* ptr = TranslateGuestPtrWritable(addr, size, false)) {
        std::memset(ptr, 0, size);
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
    if (!uc_ || addr == 0 || max_len == 0) {
        return out;
    }
    size_t scanned = 0;
    while (scanned < max_len) {
        RegionCacheSlot slot;
        if (FindMappedRegionForRange(addr + scanned, 1, slot)) {
            const uint8_t* p = slot.host_ptr + ((addr + scanned) - slot.base);
            const size_t avail = std::min<size_t>(max_len - scanned, static_cast<size_t>(slot.end - (addr + scanned)));
            const void* nul = std::memchr(p, '\0', avail);
            if (nul) {
                const size_t chunk = static_cast<size_t>(static_cast<const uint8_t*>(nul) - p);
                out.append(reinterpret_cast<const char*>(p), chunk);
                ++direct_read_count_;
                return out;
            }
            out.append(reinterpret_cast<const char*>(p), avail);
            scanned += avail;
            ++direct_read_count_;
            continue;
        }
        uint8_t ch = 0;
        if (!ReadBytes(addr + scanned, &ch, 1) || ch == 0) {
            break;
        }
        out.push_back(static_cast<char>(ch));
        ++scanned;
    }
    return out;
}

std::u16string MemoryManager::ReadWString(uint64_t addr, size_t max_chars) const {
    std::u16string out;
    if (!uc_ || addr == 0 || max_chars == 0) {
        return out;
    }
    size_t scanned = 0;
    while (scanned < max_chars) {
        RegionCacheSlot slot;
        const uint64_t cur_addr = addr + scanned * 2;
        if (FindMappedRegionForRange(cur_addr, 2, slot)) {
            const uint8_t* p = slot.host_ptr + (cur_addr - slot.base);
            const size_t avail_chars = std::min<size_t>(
                max_chars - scanned, static_cast<size_t>(slot.end - cur_addr) / 2);
            for (size_t i = 0; i < avail_chars; ++i) {
                uint16_t ch = 0;
                std::memcpy(&ch, p + i * 2, 2);
                if (ch == 0) {
                    ++direct_read_count_;
                    return out;
                }
                out.push_back(static_cast<char16_t>(ch));
            }
            scanned += avail_chars;
            ++direct_read_count_;
            continue;
        }
        uint16_t ch = 0;
        if (!ReadBytes(cur_addr, &ch, 2) || ch == 0) {
            break;
        }
        out.push_back(static_cast<char16_t>(ch));
        ++scanned;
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
