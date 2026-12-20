#include "aetherwin/hle/com_bridge.hpp"

#include <sstream>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/d3d_common.hpp"

namespace aetherwin::hle {

std::shared_ptr<ComObjectStore> GetComStore(Emulator& emu) {
    if (const auto& cached = emu.CachedComStore()) {
        return cached;
    }
    auto store = emu.GetStateObject<ComObjectStore>("com_store");
    if (!store) {
        store = std::make_shared<ComObjectStore>();
        emu.SetStateObject("com_store", store);
    }
    emu.SetCachedComStore(store);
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
                const bool is_d3d = (iface_name.rfind("IDirect3D", 0) == 0);
                fn = [iface_name, mname, i, is_d3d](HleContext& ctx) -> uint64_t {
                    std::ostringstream oss;
                    if (is_d3d) {
                        oss << "[D3D][STUB] Unimplemented " << iface_name << "::" << mname
                            << " (slot=" << i << ") at IP=0x" << std::hex << ctx.CallerReturnAddress();
                        ctx.GetEmulator().LogOnceOrCount(
                            LogLevel::Warn, "D3D_STUB:" + iface_name + "::" + mname, oss.str());
                        if (auto ref = ctx.GetEmulator().GetStateObject<ActiveD3DDeviceRef>("active_d3d_device")) {
                            if (auto dev = ref->dev.lock()) {
                                if (dev->IsDumpRecordingOrBuffering()) {
                                    dev->RecordDumpStubEvent(iface_name + "::" + mname,
                                                             "unimplemented slot=" + std::to_string(i));
                                }
                            }
                        }
                    } else {
                        oss << "[COM][WARN] Unimplemented " << iface_name << "::" << mname
                            << " at IP=0x" << std::hex << ctx.CallerReturnAddress();
                        ctx.GetEmulator().LogOnceOrCount(
                            LogLevel::Warn, "COM:" + iface_name + "::" + mname, oss.str());
                    }
                    return 0;  // S_OK
                };
            }
            uint64_t stub = disp.AllocateDynamicStub(
                iface_name, mname, CallingConv::Stdcall, m.arg_count_with_this, std::move(fn));
            mem.WritePointer(vtable_addr + i * ptr_sz, stub);
        }
        vtable_cache_[iface_name] = vtable_addr;
    }

    uint64_t slot_size = ptr_sz * 2;
    uint64_t obj_addr = mem.AllocateCom(slot_size, 16);
    if (!obj_addr) {
        return 0;
    }
    uint64_t native_id = next_id_++;
    mem.WritePointer(obj_addr, vtable_addr);
    mem.WriteU64(obj_addr + ptr_sz, native_id);

    objects_[obj_addr] = ObjectRecord{iface_name, 1, slot_size, &emu, emu.LifetimeToken(), std::move(impl)};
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
    Emulator* emu = it->second.emu;
    auto alive = it->second.emu_alive;
    uint64_t slot_size = it->second.slot_size;
    objects_.erase(it);
    if (auto sp = alive.lock(); sp && *sp && emu) {
        emu->Memory().FreeCom(obj_addr, slot_size);
    }
    return 0;
}

void RegisterOle32(Emulator& emu) {
    auto& d = emu.Dispatcher();
    d.Register("ole32.dll", "CoInitialize", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ole32.dll", "CoInitializeEx", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ole32.dll", "CoUninitialize", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ole32.dll", "CoCreateInstance", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t ppv = ctx.Arg(4);
        if (ppv) ctx.Memory().WritePointer(ppv, 0);
        return 0x80004002ULL;  // E_NOINTERFACE
    });
}

}  // namespace aetherwin::hle
