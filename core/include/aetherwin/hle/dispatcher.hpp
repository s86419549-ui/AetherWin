#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "aetherwin/cpu_engine.hpp"
#include "aetherwin/memory_manager.hpp"
#include "aetherwin/types.hpp"

namespace aetherwin {

class Emulator;

class HleContext {
public:
    HleContext(Emulator& emulator, CpuEngine& cpu, MemoryManager& memory,
               CallingConv effective_conv, uint64_t sp_at_entry)
        : emulator_(emulator),
          cpu_(cpu),
          memory_(memory),
          conv_(effective_conv),
          sp_(sp_at_entry) {}

    bool Is64Bit() const noexcept { return cpu_.Architecture() == Arch::X86_64; }
    Arch Architecture() const noexcept { return cpu_.Architecture(); }

    uint64_t Arg(size_t index) const;
    int32_t ArgI32(size_t index) const { return static_cast<int32_t>(static_cast<uint32_t>(Arg(index))); }
    int64_t ArgI64(size_t index) const { return static_cast<int64_t>(Arg(index)); }
    float ArgF32(size_t index) const;
    double ArgF64(size_t index) const;

    void SetReturnF32(float val);
    void SetReturnF64(double val);
    bool HasFloatReturn() const noexcept { return has_float_return_; }

    void OverrideReturnConv(CallingConv conv, uint32_t stack_arg_count);
    bool HasConvOverride() const noexcept { return conv_overridden_; }
    CallingConv OverriddenConv() const noexcept { return override_conv_; }
    uint32_t OverriddenStackArgs() const noexcept { return override_stack_args_; }

    uint64_t CallGuestFunction(uint64_t addr, const std::vector<uint64_t>& args);
    uint64_t CallerReturnAddress() const { return memory_.ReadPointer(sp_); }

    Emulator& GetEmulator() noexcept { return emulator_; }
    CpuEngine& Cpu() noexcept { return cpu_; }
    MemoryManager& Memory() noexcept { return memory_; }

private:
    Emulator& emulator_;
    CpuEngine& cpu_;
    MemoryManager& memory_;
    CallingConv conv_;
    uint64_t sp_;
    bool has_float_return_ = false;
    bool conv_overridden_ = false;
    CallingConv override_conv_ = CallingConv::Stdcall;
    uint32_t override_stack_args_ = 0;
};

using HleHandler = std::function<uint64_t(HleContext&)>;

struct StubEntry {
    uint32_t id = 0;
    std::string dll;
    std::string name;
    CallingConv conv = CallingConv::Stdcall;
    uint32_t stack_arg_count = 0;
    HleHandler handler;
    bool implemented = false;
};

class HleDispatcher {
public:
    void Initialize(Arch arch, uint64_t stub_base, uint64_t stub_size, LogCallback logger);
    void Reset();

    void Register(const std::string& dll, const std::string& func_name,
                  CallingConv conv32, uint32_t stack_args32, HleHandler handler);

    uint64_t GetOrCreateStub(const std::string& dll, const std::string& func_name);
    uint64_t FindRegisteredStub(const std::string& dll, const std::string& func_name);
    bool IsImplemented(const std::string& dll, const std::string& func_name) const;
    std::vector<std::string> GetUnimplementedStubNames() const;

    uint64_t AllocateDynamicStub(const std::string& dll, const std::string& func_name,
                                 CallingConv conv32, uint32_t stack_args32, HleHandler handler);

    bool DispatchStub(uint32_t stub_id, Emulator& emulator, CpuEngine& cpu, MemoryManager& memory);

    static std::string NormalizeDllName(std::string dll);

private:
    struct RegisteredApi {
        CallingConv conv32 = CallingConv::Stdcall;
        uint32_t stack_args32 = 0;
        HleHandler handler;
    };

    Arch arch_ = Arch::X86_32;
    uint64_t stub_base_ = 0;
    uint64_t stub_size_ = 0;
    LogCallback logger_;

    std::unordered_map<std::string, RegisteredApi> registry_;
    std::unordered_map<std::string, uint64_t> allocated_stubs_;
    std::deque<StubEntry> stubs_;
    std::unordered_set<std::string> warned_unimplemented_;
};

}  // namespace aetherwin
