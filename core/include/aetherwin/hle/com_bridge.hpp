#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "aetherwin/hle/dispatcher.hpp"

namespace aetherwin {

class Emulator;

namespace hle {

struct ComMethodDesc {
    std::string name;
    uint32_t arg_count_with_this = 1;  // 32bit stdcall stack args (including `this`)
    HleHandler handler;
};

class ComObjectStore {
public:
    uint64_t CreateObject(Emulator& emu, const std::string& iface_name,
                          const std::vector<ComMethodDesc>& methods,
                          std::shared_ptr<void> impl);

    template <typename T>
    std::shared_ptr<T> GetImpl(uint64_t obj_addr) const {
        auto it = objects_.find(obj_addr);
        if (it == objects_.end()) {
            return nullptr;
        }
        return std::static_pointer_cast<T>(it->second.impl);
    }

    uint32_t AddRef(uint64_t obj_addr);
    uint32_t Release(uint64_t obj_addr);
    void Clear() { objects_.clear(); }

private:
    struct ObjectRecord {
        std::string iface_name;
        uint32_t ref_count = 1;
        uint64_t slot_size = 0;
        Emulator* emu = nullptr;
        std::weak_ptr<bool> emu_alive;
        std::shared_ptr<void> impl;
    };

    std::unordered_map<std::string, uint64_t> vtable_cache_;
    std::unordered_map<uint64_t, ObjectRecord> objects_;
    uint64_t next_id_ = 1;
};

std::shared_ptr<ComObjectStore> GetComStore(Emulator& emu);
void RegisterOle32(Emulator& emu);

}  // namespace hle
}  // namespace aetherwin
