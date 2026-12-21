#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "aetherwin/memory_manager.hpp"
#include "aetherwin/types.hpp"

struct uc_struct;
struct uc_context;
using uc_engine = struct uc_struct;

namespace aetherwin {

enum class RunStopReason : uint8_t {
    ReachedUntil,
    StubCall,
    Stopped,
    SliceLimit,
    Fault,
};

struct CpuContextSnapshot {
    uc_context* ctx = nullptr;
    ~CpuContextSnapshot();
    CpuContextSnapshot() = default;
    CpuContextSnapshot(const CpuContextSnapshot&) = delete;
    CpuContextSnapshot& operator=(const CpuContextSnapshot&) = delete;
    CpuContextSnapshot(CpuContextSnapshot&& other) noexcept;
    CpuContextSnapshot& operator=(CpuContextSnapshot&& other) noexcept;
};

class CpuEngine {
public:
    CpuEngine() = default;
    ~CpuEngine();

    CpuEngine(const CpuEngine&) = delete;
    CpuEngine& operator=(const CpuEngine&) = delete;

    bool Initialize(Arch arch, MemoryManager& memory, LogCallback logger);
    void Shutdown();

    bool SetupEnvironment(uint64_t image_base, uint64_t stub_base, uint64_t stub_size, uint64_t return_sentinel);

    RunStopReason RunUntil(uint64_t start_ip, uint64_t until_ip, size_t max_insns = 0);
    void RequestStop();

    std::optional<uint32_t> PendingStubId() const noexcept { return pending_stub_id_; }
    void ClearPendingStub() noexcept { pending_stub_id_.reset(); }

    uint64_t GetIP() const;
    void SetIP(uint64_t ip);
    uint64_t GetSP() const;
    void SetSP(uint64_t sp);
    uint64_t GetReg(int uc_reg) const;
    void SetReg(int uc_reg, uint64_t val);
    double GetXmmF64(int index) const;
    float GetXmmF32(int index) const;
    void SetXmmF64(int index, double val);
    void SetXmmF32(int index, float val);
    void SetSt0F64(double val);

    void ResetFpuState(uint16_t fcw = 0x027F);
    uint16_t GetFpuControlWord() const;
    void SetFpuControlWord(uint16_t fcw);
    uint16_t GetFpuStatusWord() const;
    void SetFpuStatusWord(uint16_t fsw);
    uint32_t GetMxcsr() const;
    void SetMxcsr(uint32_t mxcsr);

    CpuContextSnapshot SaveContext() const;
    bool RestoreContext(const CpuContextSnapshot& snapshot);

    void RecordHleCallFast(const char* dll, const char* name, uint64_t ret_addr, bool unimplemented) noexcept;
    void RecordHleCall(const std::string& entry);
    uint64_t HleCallCount() const noexcept { return hle_call_count_; }
    uint64_t ConsumeHleCallCount() noexcept {
        uint64_t v = hle_call_count_;
        hle_call_count_ = 0;
        return v;
    }
    uint64_t CountHookRunCount() const noexcept { return count_hook_runs_; }
    std::string BuildStateDump(const std::string& header, uint64_t fault_addr = 0, int access_size = 0) const;
    std::string BuildCrashReport(const std::string& reason, uint64_t fault_addr = 0, int access_size = 0) const;

    uc_engine* RawHandle() const noexcept { return uc_; }
    Arch Architecture() const noexcept { return arch_; }

private:
    bool InitTebPeb32();
    bool InitTebPeb64();
    bool EnableSse();

    static bool OnUnmappedMem(uc_engine* uc, int type, uint64_t addr, int size, int64_t value, void* user_data);
    static bool OnInvalidInsn(uc_engine* uc, void* user_data);
    static void OnTrampolineCode(uc_engine* uc, uint64_t addr, uint32_t size, void* user_data);

    void Log(LogLevel level, const std::string& msg) const;

    uc_engine* uc_ = nullptr;
    MemoryManager* mem_ = nullptr;
    Arch arch_ = Arch::X86_32;
    LogCallback logger_;

    uint64_t stub_base_ = 0;
    uint64_t stub_size_ = 0;
    uint64_t return_sentinel_ = 0;

    struct HleCallRecord {
        const char* dll = nullptr;
        const char* name = nullptr;
        uint64_t ret_addr = 0;
        bool unimplemented = false;
        std::array<char, 96> note{};
    };
    static constexpr size_t kRecentHleCapacity = 64;

    std::optional<uint32_t> pending_stub_id_;
    bool faulted_ = false;
    bool stop_requested_ = false;
    std::string last_fault_report_;
    std::array<HleCallRecord, kRecentHleCapacity> recent_hle_calls_{};
    size_t recent_hle_head_ = 0;
    size_t recent_hle_count_ = 0;
    uint64_t hle_call_count_ = 0;
    uint64_t count_hook_runs_ = 0;

    std::vector<size_t> hook_handles_;
};

}  // namespace aetherwin
