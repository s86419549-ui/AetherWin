#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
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
#include "aetherwin/perf_stats.hpp"
#include "aetherwin/types.hpp"
#include "aetherwin/vfs.hpp"

namespace aetherwin {

namespace hle {
class ComObjectStore;
}

struct EmulatorConfig {
    bool deterministic_clock = false;
    uint64_t virtual_ticks_ms = 0;
    std::string command_line;
    std::string jit_status;
    bool verbose_input_trace = false;
};

struct RuntimeStats {
    uint64_t jit_used_bytes = 0;
    uint64_t jit_total_bytes = 0;
    uint64_t jit_flushes = 0;
    uint64_t rss_bytes = 0;
};

using RuntimeStatsCallback = std::function<RuntimeStats()>;

struct GuestMsg {
    uint64_t hwnd = 0;
    uint32_t message = 0;
    uint64_t wparam = 0;
    uint64_t lparam = 0;
};

enum class ThreadWaitKind : uint8_t {
    None = 0,
    Sleep,
    WaitObjects,
    MsgWaitObjects,
};

struct GuestThread {
    uint32_t tid = 0;
    uint64_t handle = 0;
    uint64_t start_addr = 0;
    uint64_t param = 0;
    uint64_t stack_base = 0;
    uint64_t stack_size = 0;
    bool started = false;
    bool suspended = false;
    bool exited = false;
    uint32_t exit_code = 0;
    bool has_pending_ret = false;
    uint64_t pending_ret = 0;
    CpuContextSnapshot saved_ctx;
    ThreadWaitKind wait_kind = ThreadWaitKind::None;
    std::vector<uint64_t> wait_handles;
    bool wait_all = false;
    uint32_t wake_mask = 0;
    uint64_t deadline_ms = 0;
    std::deque<GuestMsg> msg_queue;
};

class Emulator {
public:
    Emulator();
    ~Emulator();

    void SetBackends(IRenderBackend* render, IAudioBackend* audio, IInputBackend* input);
    void SetTextRasterizer(ITextRasterizer* rasterizer) noexcept { text_rasterizer_ = rasterizer; }
    void SetLogCallback(LogCallback cb);
    void SetConsoleOutputCallback(ConsoleOutputCallback cb);
    void SetRuntimeStatsCallback(RuntimeStatsCallback cb);
    void Configure(const EmulatorConfig& cfg);
    std::weak_ptr<bool> LifetimeToken() const noexcept { return lifetime_token_; }

    bool LoadExecutable(const std::filesystem::path& exe_path, std::string& out_error);
    bool RunToExit(uint32_t max_hle_steps = 5000000);
    bool RunFrame(uint32_t max_hle_steps_per_frame = 200000);
    void Stop();

    uint64_t CallGuestFunction(uint64_t addr, const std::vector<uint64_t>& args);

    // Cooperative guest threading
    std::shared_ptr<GuestThread> CreateGuestThread(uint64_t start_addr, uint64_t param, uint32_t creation_flags, uint32_t& out_tid);
    void StepCooperativeTasks();
    bool IsOnWorkerThread() const noexcept { return active_worker_ != nullptr; }
    std::shared_ptr<GuestThread> ActiveWorkerThread() const noexcept { return active_worker_; }
    uint32_t CurrentThreadId() const noexcept { return active_worker_ ? active_worker_->tid : 1001U; }
    bool HasActiveGuestThreads() const noexcept;
    void SuspendCurrentWorker(ThreadWaitKind kind, std::vector<uint64_t> wait_handles,
                              bool wait_all, uint32_t wake_mask, uint64_t timeout_ms);
    void ExitCurrentWorker(uint32_t exit_code);
    bool PostGuestThreadMessage(uint32_t tid, uint32_t message, uint64_t wparam, uint64_t lparam);
    bool TrySatisfyWait(const std::vector<uint64_t>& handles, bool wait_all,
                        bool check_msg_queue, size_t msg_count, uint64_t& out_ret);
    bool CheckHandleSignaled(uint64_t handle, bool consume);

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
    ITextRasterizer* TextRasterizer() const noexcept { return text_rasterizer_; }

    const std::string& CommandLineUtf8() const noexcept { return config_.command_line; }
    bool IsDeterministicClock() const noexcept { return config_.deterministic_clock; }
    bool IsVerboseInputTrace() const noexcept { return config_.verbose_input_trace; }
    void AddD3DTimeNs(uint64_t ns) noexcept { frame_d3d_ns_ += ns; }
    void AddWorkerTimeNs(uint64_t ns) noexcept { frame_worker_ns_ += ns; }
    void AddGuestSleepNs(uint64_t ns) noexcept { frame_guest_sleep_ns_ += ns; }
    void IncrementActiveTextures() noexcept { ++active_textures_; }
    void DecrementActiveTextures() noexcept {
        if (active_textures_ > 0) --active_textures_;
    }
    uint32_t ActiveTextureCount() const noexcept { return active_textures_; }

    const std::shared_ptr<hle::ComObjectStore>& CachedComStore() const noexcept { return com_store_cache_; }
    void SetCachedComStore(std::shared_ptr<hle::ComObjectStore> store) { com_store_cache_ = std::move(store); }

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
    void RunWorkerSlice(const std::shared_ptr<GuestThread>& th);
    void SetTebThreadId(uint32_t tid);
    uint64_t GetReturnSentinel() const noexcept;

    CpuEngine cpu_;
    MemoryManager memory_;
    HleDispatcher dispatcher_;
    VirtualFileSystem vfs_;
    HandleTable handles_;

    IRenderBackend* render_backend_ = nullptr;
    IAudioBackend* audio_backend_ = nullptr;
    IInputBackend* input_backend_ = nullptr;
    ITextRasterizer* text_rasterizer_ = nullptr;

    LogCallback log_cb_;
    ConsoleOutputCallback console_cb_;
    RuntimeStatsCallback runtime_stats_cb_;
    std::shared_ptr<bool> lifetime_token_;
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
    std::shared_ptr<hle::ComObjectStore> com_store_cache_;
    PerfReporter perf_reporter_;
    uint64_t frame_d3d_ns_ = 0;
    uint64_t frame_worker_ns_ = 0;
    uint64_t frame_guest_sleep_ns_ = 0;
    std::chrono::steady_clock::time_point last_frame_end_tp_{};
    bool has_last_frame_end_ = false;
    uint32_t active_textures_ = 0;

    struct DiagCounter {
        LogLevel level = LogLevel::Warn;
        uint64_t count = 0;
    };
    std::unordered_map<std::string, DiagCounter> diag_counts_;
    bool diag_summary_emitted_ = false;
    bool exit_dump_emitted_ = false;
    std::atomic<bool> d3d_frame_dump_requested_{false};

    uint32_t next_tid_ = 1002;
    uint32_t call_depth_ = 0;
    bool worker_yielded_ = false;
    std::shared_ptr<GuestThread> active_worker_;
    std::vector<std::shared_ptr<GuestThread>> guest_threads_;
    std::vector<std::shared_ptr<GuestThread>> worker_snapshot_;
};

}  // namespace aetherwin
