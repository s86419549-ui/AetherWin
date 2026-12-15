#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "aetherwin/backends.hpp"
#include "aetherwin/cpu_engine.hpp"
#include "aetherwin/hle/dispatcher.hpp"
#include "aetherwin/hle/handle_table.hpp"
#include "aetherwin/memory_manager.hpp"
#include "aetherwin/pe_loader.hpp"
#include "aetherwin/types.hpp"
#include "aetherwin/vfs.hpp"

namespace aetherwin {

struct EmulatorConfig {
    bool deterministic_clock = false;
    uint64_t virtual_ticks_ms = 0;
    std::string command_line;
    std::string jit_status;
};

class Emulator {
public:
    Emulator();
    ~Emulator();

    void SetBackends(IRenderBackend* render, IAudioBackend* audio, IInputBackend* input);
    void SetLogCallback(LogCallback cb);
    void SetConsoleOutputCallback(ConsoleOutputCallback cb);
    void Configure(const EmulatorConfig& cfg);

    bool LoadExecutable(const std::filesystem::path& exe_path, std::string& out_error);
    bool RunToExit(uint32_t max_hle_steps = 5000000);
    bool RunFrame(uint32_t max_hle_steps_per_frame = 200000);
    void Stop();

    uint64_t CallGuestFunction(uint64_t addr, const std::vector<uint64_t>& args);

    void NotifyExitProcess(uint32_t exit_code);
    void NotifyFrameBoundary();
    void SetD3DDeviceActive(bool active) noexcept { d3d_device_active_ = active; }
    bool IsD3DDeviceActive() const noexcept { return d3d_device_active_; }
    void EmitConsoleOutput(const std::string& text);
    void Log(LogLevel level, const std::string& msg) const;
    void LogOnceOrCount(LogLevel level, const std::string& category_key, const std::string& message);
    void EmitDiagnosticSummary();
    void RequestD3DFrameDump();
    bool ConsumeD3DFrameDumpRequest();
    bool HasPendingD3DFrameDumpRequest() const noexcept {
        return d3d_frame_dump_requested_.load(std::memory_order_acquire);
    }
    std::string BuildDiagCategorySummary(const std::string& key_prefix) const;

    bool HasExited() const noexcept { return exited_; }
    bool HasFaulted() const noexcept { return faulted_; }
    uint32_t ExitCode() const noexcept { return exit_code_; }
    Arch Architecture() const noexcept { return loaded_image_.arch; }
    uint64_t ImageBase() const noexcept { return loaded_image_.image_base; }
    const std::filesystem::path& LoadedExePath() const noexcept { return exe_path_; }

    // Clock & error state
    uint64_t GetTickCount64();
    uint64_t GetQpcCounter();
    void AdvanceVirtualClockMs(uint64_t delta_ms);
    void SetLastError(uint32_t err) noexcept { last_error_ = err; }
    uint32_t GetLastError() const noexcept { return last_error_; }

    // Subsystems
    CpuEngine& Cpu() noexcept { return cpu_; }
    MemoryManager& Memory() noexcept { return memory_; }
    HleDispatcher& Dispatcher() noexcept { return dispatcher_; }
    VirtualFileSystem& Vfs() noexcept { return vfs_; }
    HandleTable& Handles() noexcept { return handles_; }

    IRenderBackend* RenderBackend() const noexcept { return render_backend_; }
    IAudioBackend* AudioBackend() const noexcept { return audio_backend_; }
    IInputBackend* InputBackend() const noexcept { return input_backend_; }

    const std::string& CommandLineUtf8() const noexcept { return config_.command_line; }

    // TLS slots
    uint32_t AllocTlsSlot();
    bool FreeTlsSlot(uint32_t index);
    uint64_t GetTlsValue(uint32_t index) const;
    bool SetTlsValue(uint32_t index, uint64_t value);

    // Sub-state pointers (managed by HLE modules)
    void SetStateObject(const std::string& key, std::shared_ptr<void> obj);
    template <typename T>
    std::shared_ptr<T> GetStateObject(const std::string& key) const {
        auto it = state_objects_.find(key);
        if (it == state_objects_.end()) {
            return nullptr;
        }
        return std::static_pointer_cast<T>(it->second);
    }

private:
    void RegisterAllHleModules();
    uint64_t GetReturnSentinel() const noexcept;

    CpuEngine cpu_;
    MemoryManager memory_;
    HleDispatcher dispatcher_;
    VirtualFileSystem vfs_;
    HandleTable handles_;

    IRenderBackend* render_backend_ = nullptr;
    IAudioBackend* audio_backend_ = nullptr;
    IInputBackend* input_backend_ = nullptr;

    LogCallback log_cb_;
    ConsoleOutputCallback console_cb_;
    EmulatorConfig config_;

    std::filesystem::path exe_path_;
    LoadedImage loaded_image_;

    bool running_ = false;
    bool exited_ = false;
    bool faulted_ = false;
    bool frame_boundary_hit_ = false;
    bool d3d_device_active_ = false;
    uint32_t exit_code_ = 0;
    uint32_t last_error_ = 0;

    std::chrono::steady_clock::time_point start_time_;
    uint64_t virtual_ms_ = 0;

    std::vector<bool> tls_allocated_;
    std::vector<uint64_t> tls_values_;
    std::unordered_map<std::string, std::shared_ptr<void>> state_objects_;

    struct DiagCounter {
        LogLevel level = LogLevel::Warn;
        uint64_t count = 0;
    };
    std::unordered_map<std::string, DiagCounter> diag_counts_;
    bool diag_summary_emitted_ = false;
    bool exit_dump_emitted_ = false;
    std::atomic<bool> d3d_frame_dump_requested_{false};
};

}  // namespace aetherwin
