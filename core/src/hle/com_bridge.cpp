#include "aetherwin/hle/com_bridge.hpp"

#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

std::shared_ptr<ComObjectStore> GetComStore(Emulator& emu) {
    auto store = emu.GetStateObject<ComObjectStore>("com_store");
    if (!store) {
        store = std::make_shared<ComObjectStore>();
        emu.SetStateObject("com_store", store);
    }
    return store;
}

uint64_t ComObjectStore::CreateObject(Emulator& emu, const std::string& iface_name,
                                      const std::vector<ComMethodDesc>& methods,
                                      std::shared_ptr<void> impl) {
    auto& mem = emu.Memory();
    auto& disp = emu.Dispatcher();
    size_t ptr_sz = mem.PointerSize();

    uint64_t vtable_addr = 0;
    auto vt_it = vtable_cache_.find(iface_name);
    if (vt_it != vtable_cache_.end()) {
        vtable_addr = vt_it->second;
    } else {
        vtable_addr = mem.AllocateCom(methods.size() * ptr_sz, 16);
        if (!vtable_addr) {
            return 0;
        }
        for (size_t i = 0; i < methods.size(); ++i) {
            const auto& m = methods[i];
            std::string mname = m.name.empty() ? ("Slot_" + std::to_string(i)) : m.name;
            HleHandler fn = m.handler;
            if (!fn) {
                fn = [iface_name, mname](HleContext& ctx) -> uint64_t {
                    ctx.GetEmulator().Log(LogLevel::Warn, "[COM][WARN] Unimplemented " + iface_name + "::" + mname);
                    return 0;  // S_OK
                };
            }
            uint64_t stub = disp.AllocateDynamicStub(
                iface_name, mname, CallingConv::Stdcall, m.arg_count_with_this, std::move(fn));
            mem.WritePointer(vtable_addr + i * ptr_sz, stub);
        }
        vtable_cache_[iface_name] = vtable_addr;
    }

    uint64_t obj_addr = mem.AllocateCom(ptr_sz * 2, 16);
    if (!obj_addr) {
        return 0;
    }
    uint64_t native_id = next_id_++;
    mem.WritePointer(obj_addr, vtable_addr);
    mem.WriteU64(obj_addr + ptr_sz, native_id);

    objects_[obj_addr] = ObjectRecord{iface_name, 1, std::move(impl)};
    return obj_addr;
}

uint32_t ComObjectStore::AddRef(uint64_t obj_addr) {
    auto it = objects_.find(obj_addr);
    if (it == objects_.end()) return 0;
    return ++it->second.ref_count;
}

uint32_t ComObjectStore::Release(uint64_t obj_addr) {
    auto it = objects_.find(obj_addr);
    if (it == objects_.end()) return 0;
    if (it->second.ref_count > 1) {
        return --it->second.ref_count;
    }
    objects_.erase(it);
    return 0;
}

}  // namespace aetherwin::hle
