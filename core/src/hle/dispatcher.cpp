#include "aetherwin/hle/dispatcher.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

#include "aetherwin/emulator.hpp"

namespace aetherwin {

namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string MakeKey(const std::string& dll, const std::string& func) {
    return HleDispatcher::NormalizeDllName(dll) + "!" + func;
}

}  // namespace

uint64_t HleContext::Arg(size_t index) const {
    if (conv_ == CallingConv::Win64) {
        switch (index) {
            case 0: return cpu_.GetReg(UC_X86_REG_RCX);
            case 1: return cpu_.GetReg(UC_X86_REG_RDX);
            case 2: return cpu_.GetReg(UC_X86_REG_R8);
            case 3: return cpu_.GetReg(UC_X86_REG_R9);
            default: return memory_.ReadU64(sp_ + 8 + index * 8);
        }
    }
    if (conv_ == CallingConv::Thiscall) {
        if (index == 0) {
            return static_cast<uint32_t>(cpu_.GetReg(UC_X86_REG_ECX));
        }
        return memory_.ReadU32(sp_ + 4 + (index - 1) * 4);
    }
    // 32-bit Stdcall / Cdecl
    return memory_.ReadU32(sp_ + 4 + index * 4);
}

float HleContext::ArgF32(size_t index) const {
    if (conv_ == CallingConv::Win64 && index < 4) {
        return cpu_.GetXmmF32(static_cast<int>(index));
    }
    uint32_t bits = static_cast<uint32_t>(Arg(index));
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

double HleContext::ArgF64(size_t index) const {
    if (conv_ == CallingConv::Win64) {
        if (index < 4) {
            return cpu_.GetXmmF64(static_cast<int>(index));
        }
        uint64_t bits = Arg(index);
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }
    uint32_t lo = static_cast<uint32_t>(Arg(index));
    uint32_t hi = static_cast<uint32_t>(Arg(index + 1));
    uint64_t bits = (static_cast<uint64_t>(hi) << 32) | lo;
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
}

void HleContext::SetReturnF32(float val) {
    has_float_return_ = true;
    if (Is64Bit()) {
        cpu_.SetXmmF32(0, val);
    } else {
        cpu_.SetSt0F64(static_cast<double>(val));
    }
}

void HleContext::SetReturnF64(double val) {
    has_float_return_ = true;
    if (Is64Bit()) {
        cpu_.SetXmmF64(0, val);
    } else {
        cpu_.SetSt0F64(val);
    }
}

void HleContext::OverrideReturnConv(CallingConv conv, uint32_t stack_arg_count) {
    conv_overridden_ = true;
    override_conv_ = conv;
    override_stack_args_ = stack_arg_count;
}

uint64_t HleContext::CallGuestFunction(uint64_t addr, const std::vector<uint64_t>& args) {
    return emulator_.CallGuestFunction(addr, args);
}

std::string HleDispatcher::NormalizeDllName(std::string dll) {
    // Strip path if any
    size_t slash = dll.find_last_of("\\/");
    if (slash != std::string::npos) {
        dll = dll.substr(slash + 1);
    }
    dll = ToLowerAscii(dll);

    if (dll.rfind("api-ms-win-crt-", 0) == 0 ||
        dll.rfind("ext-ms-win-crt-", 0) == 0 ||
        dll == "msvcrt.dll" ||
        dll.rfind("vcruntime140", 0) == 0 ||
        dll.rfind("msvcr", 0) == 0) {
        return "ucrtbase.dll";
    }
    if (dll == "xinput1_3.dll" || dll == "xinput9_1_0.dll") {
        return "xinput1_4.dll";
    }
    if (dll.rfind("api-ms-win-core-", 0) == 0) {
        return "kernel32.dll";
    }
    return dll;
}

void HleDispatcher::Initialize(Arch arch, uint64_t stub_base, uint64_t stub_size, LogCallback logger) {
    arch_ = arch;
    stub_base_ = stub_base;
    stub_size_ = stub_size;
    logger_ = std::move(logger);
    allocated_stubs_.clear();
    stubs_.clear();
    warned_unimplemented_.clear();
}

void HleDispatcher::Reset() {
    registry_.clear();
    allocated_stubs_.clear();
    stubs_.clear();
    warned_unimplemented_.clear();
}

void HleDispatcher::Register(const std::string& dll, const std::string& func_name,
                             CallingConv conv32, uint32_t stack_args32, HleHandler handler) {
    std::string key = MakeKey(dll, func_name);
    registry_[key] = RegisteredApi{conv32, stack_args32, std::move(handler)};
}

uint64_t HleDispatcher::AllocateDynamicStub(const std::string& dll, const std::string& func_name,
                                            CallingConv conv32, uint32_t stack_args32, HleHandler handler) {
    uint32_t id = static_cast<uint32_t>(stubs_.size());
    uint64_t addr = stub_base_ + static_cast<uint64_t>(id) * kStubStride;
    if (addr + kStubStride > stub_base_ + stub_size_) {
        if (logger_) {
            logger_(LogLevel::Error, "HLE trampoline region exhausted!");
        }
        return 0;
    }
    StubEntry entry;
    entry.id = id;
    entry.dll = NormalizeDllName(dll);
    entry.name = func_name;
    entry.conv = (arch_ == Arch::X86_64) ? CallingConv::Win64 : conv32;
    entry.stack_arg_count = stack_args32;
    entry.handler = std::move(handler);
    entry.implemented = true;
    stubs_.push_back(std::move(entry));
    return addr;
}

uint64_t HleDispatcher::GetOrCreateStub(const std::string& dll, const std::string& func_name) {
    std::string norm_dll = NormalizeDllName(dll);
    std::string key = norm_dll + "!" + func_name;
    auto it = allocated_stubs_.find(key);
    if (it != allocated_stubs_.end()) {
        return it->second;
    }

    uint32_t id = static_cast<uint32_t>(stubs_.size());
    uint64_t addr = stub_base_ + static_cast<uint64_t>(id) * kStubStride;
    if (addr + kStubStride > stub_base_ + stub_size_) {
        if (logger_) {
            logger_(LogLevel::Error, "HLE trampoline region exhausted!");
        }
        return 0;
    }

    StubEntry entry;
    entry.id = id;
    entry.dll = norm_dll;
    entry.name = func_name;

    auto reg_it = registry_.find(key);
    if (reg_it != registry_.end()) {
        entry.conv = (arch_ == Arch::X86_64) ? CallingConv::Win64 : reg_it->second.conv32;
        entry.stack_arg_count = reg_it->second.stack_args32;
        entry.handler = reg_it->second.handler;
        entry.implemented = true;
    } else {
        entry.conv = (arch_ == Arch::X86_64) ? CallingConv::Win64 : CallingConv::Stdcall;
        entry.stack_arg_count = 0;
        entry.implemented = false;
    }

    stubs_.push_back(std::move(entry));
    allocated_stubs_[key] = addr;
    return addr;
}

uint64_t HleDispatcher::FindRegisteredStub(const std::string& dll, const std::string& func_name) {
    std::string norm_dll = NormalizeDllName(dll);
    std::string key = norm_dll + "!" + func_name;
    auto reg_it = registry_.find(key);
    if (reg_it == registry_.end()) {
        return 0;
    }
    return GetOrCreateStub(norm_dll, func_name);
}

bool HleDispatcher::IsImplemented(const std::string& dll, const std::string& func_name) const {
    std::string key = MakeKey(dll, func_name);
    return registry_.find(key) != registry_.end();
}

std::vector<std::string> HleDispatcher::GetUnimplementedStubNames() const {
    std::vector<std::string> names;
    for (const auto& s : stubs_) {
        if (!s.implemented) {
            names.push_back(s.dll + "!" + s.name);
        }
    }
    return names;
}

bool HleDispatcher::DispatchStub(uint32_t stub_id, Emulator& emulator, CpuEngine& cpu, MemoryManager& memory) {
    if (stub_id >= stubs_.size()) {
        if (logger_) {
            logger_(LogLevel::Error, "Invalid HLE stub_id: " + std::to_string(stub_id));
        }
        return false;
    }
    const StubEntry& entry = stubs_[stub_id];
    uint64_t sp = cpu.GetSP();
    uint64_t ret_addr = memory.ReadPointer(sp);

    {
        std::ostringstream oss;
        oss << entry.dll << "!" << entry.name << " (ret=0x" << std::hex << ret_addr << ")";
        if (!entry.implemented || !entry.handler) {
            oss << " [UNIMPL]";
        }
        cpu.RecordHleCall(oss.str());
    }

    uint64_t ret_val = 0;
    CallingConv eff_conv = entry.conv;
    uint32_t eff_stack_args = entry.stack_arg_count;
    bool has_float_ret = false;

    if (entry.implemented && entry.handler) {
        HleContext ctx(emulator, cpu, memory, entry.conv, sp);
        ret_val = entry.handler(ctx);
        has_float_ret = ctx.HasFloatReturn();
        if (ctx.HasConvOverride()) {
            eff_conv = ctx.OverriddenConv();
            eff_stack_args = ctx.OverriddenStackArgs();
        }
    } else {
        std::string key = entry.dll + "!" + entry.name;
        if (warned_unimplemented_.insert(key).second && logger_) {
            std::ostringstream oss;
            oss << "[HLE][WARN] Unimplemented API: " << key << " at IP=0x" << std::hex << ret_addr;
            logger_(LogLevel::Warn, oss.str());
        }
        ret_val = 0;
    }

    if (!has_float_ret) {
        if (cpu.Architecture() == Arch::X86_64) {
            cpu.SetReg(UC_X86_REG_RAX, ret_val);
        } else {
            cpu.SetReg(UC_X86_REG_EAX, static_cast<uint32_t>(ret_val));
        }
    }

    if (cpu.Architecture() == Arch::X86_64) {
        cpu.SetSP(sp + 8);
    } else {
        uint64_t pop_bytes = 4;
        if (eff_conv == CallingConv::Stdcall || eff_conv == CallingConv::Thiscall) {
            pop_bytes += static_cast<uint64_t>(eff_stack_args) * 4;
        }
        cpu.SetSP(sp + pop_bytes);
    }

    cpu.SetIP(ret_addr);
    return true;
}

}  // namespace aetherwin
