#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace aetherwin {

enum class HandleKind : uint8_t {
    File,
    Heap,
    Window,
    DC,
    Bitmap,
    Brush,
    Font,
    Mutex,
    Event,
    Thread,
    Find,
    D3DObject,
};

struct HandleEntry {
    HandleKind kind = HandleKind::File;
    std::shared_ptr<void> data;
};

constexpr uint64_t kStdInPseudoHandle = 0xFFFFFFF6ULL;
constexpr uint64_t kStdOutPseudoHandle = 0xFFFFFFF5ULL;
constexpr uint64_t kStdErrPseudoHandle = 0xFFFFFFF4ULL;
constexpr uint64_t kFirstNormalHandle = 0x00010000ULL;

class HandleTable {
public:
    uint64_t Allocate(HandleKind kind, std::shared_ptr<void> data) {
        uint64_t h = next_handle_++;
        entries_[h] = HandleEntry{kind, std::move(data)};
        return h;
    }

    template <typename T>
    std::shared_ptr<T> Get(uint64_t handle, HandleKind expected_kind) const {
        auto it = entries_.find(handle);
        if (it == entries_.end() || it->second.kind != expected_kind) {
            return nullptr;
        }
        return std::static_pointer_cast<T>(it->second.data);
    }

    bool Contains(uint64_t handle) const {
        return entries_.find(handle) != entries_.end();
    }

    bool Close(uint64_t handle) {
        return entries_.erase(handle) > 0;
    }

    void Clear() {
        entries_.clear();
        next_handle_ = kFirstNormalHandle;
    }

private:
    uint64_t next_handle_ = kFirstNormalHandle;
    std::unordered_map<uint64_t, HandleEntry> entries_;
};

}  // namespace aetherwin
