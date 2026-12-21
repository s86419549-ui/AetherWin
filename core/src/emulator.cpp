#include "aetherwin/emulator.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/crt.hpp"
#include "aetherwin/hle/d3d8.hpp"
#include "aetherwin/hle/d3d9.hpp"
#include "aetherwin/hle/d3dx9.hpp"
#include "aetherwin/hle/dinput8.hpp"
#include "aetherwin/hle/dsound.hpp"
#include "aetherwin/hle/gdi32.hpp"
#include "aetherwin/hle/kernel32.hpp"
#include "aetherwin/hle/user32.hpp"
#include "aetherwin/hle/winmm.hpp"
#include "aetherwin/hle/xinput.hpp"

namespace aetherwin {

namespace {

struct CallDepthGuard {
    uint32_t& depth;
    explicit CallDepthGuard(uint32_t& d) : depth(d) { ++depth; }
    ~CallDepthGuard() { --depth; }
};

}  // namespace

Emulator::Emulator() {
    lifetime_token_ = std::make_shared<bool>(true);
    tls_allocated_.assign(128, false);
    tls_values_.assign(128, 0);
}

Emulator::~Emulator() {
    if (lifetime_token_) {
        *lifetime_token_ = false;
    }
    Stop();
    if (com_store_cache_) {
        com_store_cache_->Clear();
        com_store_cache_.reset();
    }
    state_objects_.clear();
    guest_threads_.clear();
    worker_snapshot_.clear();
    active_worker_.reset();
    cpu_.Shutdown();
    memory_.Reset();
}

void Emulator::SetBackends(IRenderBackend* render, IAudioBackend* audio, IInputBackend* input) {
    render_backend_ = render;
    audio_backend_ = audio;
    input_backend_ = input;
}

void Emulator::SetLogCallback(LogCallback cb) {
    log_cb_ = std::move(cb);
}

void Emulator::SetConsoleOutputCallback(ConsoleOutputCallback cb) {
    console_cb_ = std::move(cb);
}

void Emulator::SetRuntimeStatsCallback(RuntimeStatsCallback cb) {
    runtime_stats_cb_ = std::move(cb);
}

void Emulator::Configure(const EmulatorConfig& cfg) {
    config_ = cfg;
    virtual_ms_ = cfg.virtual_ticks_ms;
}

void Emulator::Log(LogLevel level, const std::string& msg) const {
    if (log_cb_) {
        log_cb_(level, msg);
    }
}

void Emulator::EmitConsoleOutput(const std::string& text) {
    if (console_cb_) {
        console_cb_(text);
    }
}

uint64_t Emulator::GetReturnSentinel() const noexcept {
    return (loaded_image_.arch == Arch::X86_64) ? layout64::kReturnSentinel : layout32::kReturnSentinel;
}

bool Emulator::LoadExecutable(const std::filesystem::path& exe_path, std::string& out_error) {
    exe_path_ = exe_path;
    exited_ = false;
    faulted_ = false;
    running_ = false;
    frame_boundary_hit_ = false;
    d3d_device_active_ = false;
    exit_code_ = 0;
    last_error_ = 0;
    handles_.Clear();
    state_objects_.clear();
    com_store_cache_.reset();
    perf_reporter_.Reset();
    frame_d3d_ns_ = 0;
    frame_worker_ns_ = 0;
    frame_guest_sleep_ns_ = 0;
    has_last_frame_end_ = false;
    diag_counts_.clear();
    diag_summary_emitted_ = false;
    exit_dump_emitted_ = false;
    d3d_frame_dump_requested_.store(false, std::memory_order_release);
    next_tid_ = 1002;
    call_depth_ = 0;
    worker_yielded_ = false;
    active_worker_.reset();
    guest_threads_.clear();
    worker_snapshot_.clear();
    active_textures_ = 0;
    dispatcher_.Reset();
    std::fill(tls_allocated_.begin(), tls_allocated_.end(), false);
    std::fill(tls_values_.begin(), tls_values_.end(), 0);
    start_time_ = std::chrono::steady_clock::now();
    virtual_ms_ = config_.virtual_ticks_ms;

    std::ifstream ifs(exe_path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        out_error = "Failed to open executable file";
        return false;
    }
    auto sz = ifs.tellg();
    if (sz <= 0) {
        out_error = "Executable file is empty";
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    ifs.read(reinterpret_cast<char*>(bytes.data()), sz);

    Arch arch = Arch::X86_32;
    if (!PeLoader::DetectArchitecture(bytes, arch, out_error)) {
        return false;
    }

    if (!cpu_.Initialize(arch, memory_, log_cb_)) {
        out_error = "Failed to initialize Unicorn CPU engine";
        return false;
    }

    uint64_t stub_base = (arch == Arch::X86_64) ? layout64::kStubBase : layout32::kStubBase;
    uint64_t stub_size = (arch == Arch::X86_64) ? layout64::kStubSize : layout32::kStubSize;
    uint64_t sentinel = (arch == Arch::X86_64) ? layout64::kReturnSentinel : layout32::kReturnSentinel;

    dispatcher_.Initialize(arch, stub_base, stub_size, log_cb_);
    RegisterAllHleModules();

    if (exe_path.has_parent_path()) {
        vfs_.SetGameRoot(exe_path.parent_path());
    }

    if (!PeLoader::Load(bytes, memory_, dispatcher_, loaded_image_)) {
        out_error = loaded_image_.error_message;
        return false;
    }

    {
        auto u8 = exe_path_.u8string();
        std::string exe_utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
        std::ostringstream boot;
        boot << "[BOOT] Exe=" << exe_utf8
             << " Arch=" << (loaded_image_.arch == Arch::X86_64 ? "PE32+ (64-bit x86_64)" : "PE32 (32-bit x86)")
             << " ImageBase=0x" << std::hex << loaded_image_.image_base
             << " EntryPoint=0x" << loaded_image_.entry_point
             << " JIT=" << (config_.jit_status.empty() ? "Host/Default" : config_.jit_status);
        Log(LogLevel::Info, boot.str());
    }

    if (loaded_image_.unimplemented_imports.empty()) {
        Log(LogLevel::Info, "[LOADER] Unimplemented IAT imports (0): none");
    } else {
        std::string joined;
        for (size_t i = 0; i < loaded_image_.unimplemented_imports.size(); ++i) {
            if (i > 0) joined += ", ";
            joined += loaded_image_.unimplemented_imports[i];
        }
        Log(LogLevel::Warn,
            "[LOADER] Unimplemented IAT imports (" +
                std::to_string(loaded_image_.unimplemented_imports.size()) + "): " + joined);
    }

    if (!cpu_.SetupEnvironment(loaded_image_.image_base, stub_base, stub_size, sentinel)) {
        out_error = "Failed to setup virtual memory / TEB / PEB";
        return false;
    }

    cpu_.SetIP(loaded_image_.entry_point);
    return true;
}

void Emulator::RegisterAllHleModules() {
    hle::RegisterKernel32(*this);
    hle::RegisterCrt(*this);
    hle::RegisterUser32(*this);
    hle::RegisterGdi32(*this);
    hle::RegisterWinmm(*this);
    hle::RegisterDirect3D9(*this);
    hle::RegisterDirect3DX9(*this);
    hle::RegisterDirect3D8(*this);
    hle::RegisterDirectSound(*this);
    hle::RegisterDirectInput8(*this);
    hle::RegisterXInput(*this);
    hle::RegisterOle32(*this);
}

bool Emulator::RunToExit(uint32_t max_hle_steps) {
    if (exited_ || faulted_) {
        return !faulted_;
    }
    running_ = true;
    uint64_t sentinel = GetReturnSentinel();

    for (uint32_t step = 0; step < max_hle_steps && running_ && !exited_ && !faulted_; ++step) {
        uint64_t ip = cpu_.GetIP();
        if (ip == sentinel) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            exit_code_ = static_cast<uint32_t>(ret);
            exited_ = true;
            EmitDiagnosticSummary();
            break;
        }
        RunStopReason reason = cpu_.RunUntil(ip, sentinel);
        if (reason == RunStopReason::StubCall) {
            auto stub_id = cpu_.PendingStubId();
            cpu_.ClearPendingStub();
            if (!stub_id.has_value() || !dispatcher_.DispatchStub(*stub_id, *this, cpu_, memory_)) {
                faulted_ = true;
                EmitDiagnosticSummary();
                break;
            }
        } else if (reason == RunStopReason::ReachedUntil) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            exit_code_ = static_cast<uint32_t>(ret);
            exited_ = true;
            EmitDiagnosticSummary();
            break;
        } else if (reason == RunStopReason::Fault) {
            faulted_ = true;
            EmitDiagnosticSummary();
            break;
        } else if (reason == RunStopReason::Stopped) {
            if (!running_) break;
        }
    }
    return !faulted_ && exited_;
}

bool Emulator::RunFrame(uint32_t max_hle_steps_per_frame) {
    if (exited_ || faulted_) {
        return false;
    }
    const auto frame_t0 = std::chrono::steady_clock::now();
    uint64_t pacing_us = 0;
    if (has_last_frame_end_ && frame_t0 > last_frame_end_tp_) {
        pacing_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(frame_t0 - last_frame_end_tp_).count());
    }
    running_ = true;
    frame_boundary_hit_ = false;
    frame_d3d_ns_ = 0;
    frame_worker_ns_ = 0;
    frame_guest_sleep_ns_ = 0;
    uint64_t sentinel = GetReturnSentinel();

    for (uint32_t step = 0; step < max_hle_steps_per_frame && running_ && !exited_ && !faulted_ && !frame_boundary_hit_; ++step) {
        uint64_t ip = cpu_.GetIP();
        if (ip == sentinel) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            exit_code_ = static_cast<uint32_t>(ret);
            exited_ = true;
            EmitDiagnosticSummary();
            break;
        }
        RunStopReason reason = cpu_.RunUntil(ip, sentinel);
        if (reason == RunStopReason::StubCall) {
            auto stub_id = cpu_.PendingStubId();
            cpu_.ClearPendingStub();
            if (!stub_id.has_value() || !dispatcher_.DispatchStub(*stub_id, *this, cpu_, memory_)) {
                faulted_ = true;
                EmitDiagnosticSummary();
                break;
            }
        } else if (reason == RunStopReason::ReachedUntil) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            exit_code_ = static_cast<uint32_t>(ret);
            exited_ = true;
            EmitDiagnosticSummary();
            break;
        } else if (reason == RunStopReason::Fault) {
            faulted_ = true;
            EmitDiagnosticSummary();
            break;
        } else if (reason == RunStopReason::Stopped) {
            if (!running_) break;
        }
    }
    if (!exited_ && !faulted_ && !d3d_device_active_) {
        const auto wt0 = std::chrono::steady_clock::now();
        StepCooperativeTasks();
        const auto wt1 = std::chrono::steady_clock::now();
        auto wns = std::chrono::duration_cast<std::chrono::nanoseconds>(wt1 - wt0).count();
        if (wns > 0) AddWorkerTimeNs(static_cast<uint64_t>(wns));
    }
    if (frame_boundary_hit_ && !faulted_) {
        const auto frame_t1 = std::chrono::steady_clock::now();
        last_frame_end_tp_ = frame_t1;
        has_last_frame_end_ = true;
        const uint64_t run_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(frame_t1 - frame_t0).count());
        const uint64_t d3d_us = (frame_d3d_ns_ + 500ULL) / 1000ULL;
        const uint64_t worker_us = (frame_worker_ns_ + 500ULL) / 1000ULL;
        const uint64_t guest_sleep_us = (frame_guest_sleep_ns_ + 500ULL) / 1000ULL;
        const uint64_t accounted = d3d_us + worker_us + guest_sleep_us;
        const uint64_t cpu_us = (run_us > accounted) ? (run_us - accounted) : 0;
        const uint64_t total_period_us = run_us + pacing_us;
        RenderFrameStats rstats{};
        if (render_backend_) {
            rstats = render_backend_->GetLastFrameStats();
        }
        PerfFrameSample sample;
        sample.frame_us = std::max<uint64_t>(1, total_period_us);
        sample.cpu_emu_us = cpu_us;
        sample.d3d_us = d3d_us;
        sample.worker_us = worker_us;
        sample.guest_sleep_us = guest_sleep_us;
        sample.pacing_us = pacing_us;
        sample.metal_encode_us = rstats.metal_encode_us;
        sample.present_wait_us = rstats.present_wait_us;
        sample.draws = rstats.draw_op_count;
        sample.pre_batch_draws = rstats.pre_batch_draw_count;
        sample.verts = rstats.vertex_count;
        sample.pso_switches = rstats.pso_switch_count;
        sample.buf_allocs = rstats.buf_alloc_count;
        sample.hle_calls = cpu_.ConsumeHleCallCount();
        sample.uc_reads = memory_.ConsumeUcReadCount();
        sample.direct_reads = memory_.ConsumeDirectReadCount();
        sample.active_textures = rstats.active_texture_count > 0 ? rstats.active_texture_count : active_textures_;
        sample.metal_bufs = rstats.active_metal_buffer_count;
        sample.audio_bufs = hle::GetActiveAudioBufferCount(*this);
        if (runtime_stats_cb_) {
            RuntimeStats rt = runtime_stats_cb_();
            sample.jit_used_mb = static_cast<double>(rt.jit_used_bytes) / (1024.0 * 1024.0);
            sample.jit_flushes = rt.jit_flushes;
            sample.rss_mb = static_cast<double>(rt.rss_bytes) / (1024.0 * 1024.0);
        }
        perf_reporter_.RecordFrame(sample);
        std::string perf_line;
        if (perf_reporter_.MaybeEmit(config_.deterministic_clock, perf_line)) {
            Log(LogLevel::Info, perf_line);
        }
    }
    return !faulted_;
}

void Emulator::Stop() {
    running_ = false;
    cpu_.RequestStop();
}

uint64_t Emulator::CallGuestFunction(uint64_t addr, const std::vector<uint64_t>& args) {
    if (addr == 0 || faulted_) {
        return 0;
    }
    CallDepthGuard guard(call_depth_);
    CpuContextSnapshot saved = cpu_.SaveContext();
    uint64_t sentinel = GetReturnSentinel();
    uint64_t sp = cpu_.GetSP();

    if (loaded_image_.arch == Arch::X86_64) {
        // Align stack to 16 bytes, reserve stack args + 32B shadow space + 8B return sentinel
        size_t extra_args = args.size() > 4 ? (args.size() - 4) : 0;
        uint64_t frame_bytes = AlignUp(32 + extra_args * 8 + 8, 16);
        uint64_t new_rsp = (sp & ~0xFULL) - frame_bytes;
        // Make sure RSP % 16 == 8 on entry (callee sees return address at [RSP])
        if ((new_rsp & 0xFULL) == 0) {
            new_rsp -= 8;
        }
        if (args.size() > 0) cpu_.SetReg(UC_X86_REG_RCX, args[0]);
        if (args.size() > 1) cpu_.SetReg(UC_X86_REG_RDX, args[1]);
        if (args.size() > 2) cpu_.SetReg(UC_X86_REG_R8, args[2]);
        if (args.size() > 3) cpu_.SetReg(UC_X86_REG_R9, args[3]);
        for (size_t i = 4; i < args.size(); ++i) {
            memory_.WriteU64(new_rsp + 8 + i * 8, args[i]);
        }
        memory_.WriteU64(new_rsp, sentinel);
        cpu_.SetSP(new_rsp);
    } else {
        uint64_t new_esp = sp - (args.size() + 1) * 4;
        memory_.WriteU32(new_esp, static_cast<uint32_t>(sentinel));
        for (size_t i = 0; i < args.size(); ++i) {
            memory_.WriteU32(new_esp + 4 + i * 4, static_cast<uint32_t>(args[i]));
        }
        cpu_.SetSP(new_esp);
    }

    cpu_.SetIP(addr);

    uint64_t result = 0;
    for (uint32_t step = 0; step < 500000 && !exited_ && !faulted_; ++step) {
        uint64_t ip = cpu_.GetIP();
        if (ip == sentinel) {
            result = (loaded_image_.arch == Arch::X86_64)
                         ? cpu_.GetReg(UC_X86_REG_RAX)
                         : cpu_.GetReg(UC_X86_REG_EAX);
            break;
        }
        RunStopReason reason = cpu_.RunUntil(ip, sentinel);
        if (reason == RunStopReason::StubCall) {
            auto stub_id = cpu_.PendingStubId();
            cpu_.ClearPendingStub();
            if (!stub_id.has_value() || !dispatcher_.DispatchStub(*stub_id, *this, cpu_, memory_)) {
                faulted_ = true;
                break;
            }
        } else if (reason == RunStopReason::ReachedUntil) {
            result = (loaded_image_.arch == Arch::X86_64)
                         ? cpu_.GetReg(UC_X86_REG_RAX)
                         : cpu_.GetReg(UC_X86_REG_EAX);
            break;
        } else if (reason == RunStopReason::Fault) {
            faulted_ = true;
            break;
        } else if (reason == RunStopReason::Stopped && !running_) {
            break;
        }
    }

    cpu_.RestoreContext(saved);
    return result;
}

void Emulator::SetTebThreadId(uint32_t tid) {
    if (loaded_image_.arch == Arch::X86_64) {
        memory_.WriteU32(layout64::kTebAddr + 0x48, tid);
    } else {
        memory_.WriteU32(layout32::kTebAddr + 0x24, tid);
    }
}

std::shared_ptr<GuestThread> Emulator::CreateGuestThread(uint64_t start_addr, uint64_t param,
                                                         uint32_t creation_flags, uint32_t& out_tid) {
    constexpr uint64_t kWorkerStackSize = 0x40000ULL;  // 256 KB
    uint64_t stack_base = memory_.AllocateVirtual(0, kWorkerStackSize, UC_PROT_READ | UC_PROT_WRITE, true);
    if (stack_base == 0) {
        out_tid = 0;
        return nullptr;
    }
    auto th = std::make_shared<GuestThread>();
    th->tid = next_tid_++;
    th->start_addr = start_addr;
    th->param = param;
    th->stack_base = stack_base;
    th->stack_size = kWorkerStackSize;
    th->suspended = (creation_flags & 0x00000004U) != 0;  // CREATE_SUSPENDED
    th->handle = handles_.Allocate(HandleKind::Thread, th);
    out_tid = th->tid;
    guest_threads_.push_back(th);
    return th;
}

bool Emulator::HasActiveGuestThreads() const noexcept {
    for (const auto& th : guest_threads_) {
        if (th && !th->exited && !th->suspended) {
            return true;
        }
    }
    return false;
}

bool Emulator::CheckHandleSignaled(uint64_t handle, bool consume) {
    if (auto ev = handles_.Get<hle::SyncEvent>(handle, HandleKind::Event)) {
        if (!ev->signaled.load(std::memory_order_acquire)) {
            return false;
        }
        if (consume && !ev->manual_reset) {
            ev->signaled.store(false, std::memory_order_release);
        }
        return true;
    }
    if (auto th = handles_.Get<GuestThread>(handle, HandleKind::Thread)) {
        return th->exited;
    }
    if (auto mtx = handles_.Get<hle::SyncMutex>(handle, HandleKind::Mutex)) {
        (void)mtx;
        return true;
    }
    return true;
}

bool Emulator::TrySatisfyWait(const std::vector<uint64_t>& handles, bool wait_all,
                              bool check_msg_queue, size_t msg_count, uint64_t& out_ret) {
    if (handles.empty()) {
        if (check_msg_queue && msg_count > 0) {
            out_ret = 0;  // WAIT_OBJECT_0 + nCount(0)
            return true;
        }
        return false;
    }
    if (wait_all) {
        for (uint64_t h : handles) {
            if (!CheckHandleSignaled(h, false)) {
                return false;
            }
        }
        if (check_msg_queue && msg_count == 0) {
            // For MsgWaitForMultipleObjects with fWaitAll=TRUE, Win32 also checks input queue if wake_mask!=0,
            // wait: if all objects are signaled and queue empty, still check objects vs queue:
            // actually Win32 MWMO_WAITALL waits for all objects AND an input event; for Touhou/standard
            // workers wait_all is FALSE. If wait_all is TRUE and handles are all signaled, allow wake.
        }
        for (uint64_t h : handles) {
            CheckHandleSignaled(h, true);
        }
        out_ret = 0;  // WAIT_OBJECT_0
        return true;
    }

    for (size_t i = 0; i < handles.size(); ++i) {
        if (CheckHandleSignaled(handles[i], true)) {
            out_ret = static_cast<uint64_t>(i);
            return true;
        }
    }
    if (check_msg_queue && msg_count > 0) {
        out_ret = static_cast<uint64_t>(handles.size());
        return true;
    }
    return false;
}

void Emulator::SuspendCurrentWorker(ThreadWaitKind kind, std::vector<uint64_t> wait_handles,
                                      bool wait_all, uint32_t wake_mask, uint64_t timeout_ms) {
    if (!active_worker_) return;
    active_worker_->wait_kind = kind;
    active_worker_->wait_handles = std::move(wait_handles);
    active_worker_->wait_all = wait_all;
    active_worker_->wake_mask = wake_mask;
    if (timeout_ms == 0xFFFFFFFFULL) {
        active_worker_->deadline_ms = UINT64_MAX;
    } else {
        active_worker_->deadline_ms = GetTickCount64() + timeout_ms;
    }
    worker_yielded_ = true;
}

void Emulator::ExitCurrentWorker(uint32_t exit_code) {
    if (!active_worker_) return;
    active_worker_->exit_code = exit_code;
    active_worker_->exited = true;
    active_worker_->wait_kind = ThreadWaitKind::None;
    worker_yielded_ = true;
}

bool Emulator::PostGuestThreadMessage(uint32_t tid, uint32_t message, uint64_t wparam, uint64_t lparam) {
    for (auto& th : guest_threads_) {
        if (th && th->tid == tid && !th->exited) {
            th->msg_queue.push_back(GuestMsg{0, message, wparam, lparam});
            return true;
        }
    }
    return false;
}

void Emulator::RunWorkerSlice(const std::shared_ptr<GuestThread>& th) {
    if (!th || th->exited || th->suspended || exited_ || faulted_) return;

    CallDepthGuard guard(call_depth_);
    CpuContextSnapshot main_ctx = cpu_.SaveContext();
    active_worker_ = th;
    worker_yielded_ = false;
    SetTebThreadId(th->tid);

    uint64_t sentinel = GetReturnSentinel();
    if (!th->started) {
        th->started = true;
        if (loaded_image_.arch == Arch::X86_64) {
            uint64_t rsp = ((th->stack_base + th->stack_size - 48ULL) & ~0xFULL) - 8ULL;
            memory_.WriteU64(rsp, sentinel);
            cpu_.SetSP(rsp);
            cpu_.SetReg(UC_X86_REG_RCX, th->param);
            cpu_.SetIP(th->start_addr);
        } else {
            uint64_t esp = th->stack_base + th->stack_size - 16ULL;
            memory_.WriteU32(esp, static_cast<uint32_t>(sentinel));
            memory_.WriteU32(esp + 4, static_cast<uint32_t>(th->param));
            cpu_.SetSP(esp);
            cpu_.SetIP(th->start_addr);
        }
    } else {
        cpu_.RestoreContext(th->saved_ctx);
        if (th->has_pending_ret) {
            th->has_pending_ret = false;
            if (loaded_image_.arch == Arch::X86_64) {
                cpu_.SetReg(UC_X86_REG_RAX, th->pending_ret);
            } else {
                cpu_.SetReg(UC_X86_REG_EAX, static_cast<uint32_t>(th->pending_ret));
            }
        }
    }

    constexpr uint32_t kMaxWorkerSteps = 256;
    const auto slice_start = std::chrono::steady_clock::now();
    constexpr auto kMaxWorkerWallTime = std::chrono::milliseconds(4);
    for (uint32_t step = 0; step < kMaxWorkerSteps && !worker_yielded_ && !th->exited && !exited_ && !faulted_; ++step) {
        if (!config_.deterministic_clock && step > 0 &&
            (std::chrono::steady_clock::now() - slice_start) >= kMaxWorkerWallTime) {
            break;
        }
        uint64_t ip = cpu_.GetIP();
        if (ip == sentinel) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            th->exit_code = static_cast<uint32_t>(ret);
            th->exited = true;
            break;
        }
        // Always pass count=0 so Unicorn never attaches count_hook or flushes the 32MB JIT cache.
        RunStopReason reason = cpu_.RunUntil(ip, sentinel, 0);
        if (reason == RunStopReason::StubCall) {
            auto stub_id = cpu_.PendingStubId();
            cpu_.ClearPendingStub();
            if (!stub_id.has_value() || !dispatcher_.DispatchStub(*stub_id, *this, cpu_, memory_)) {
                faulted_ = true;
                EmitDiagnosticSummary();
                break;
            }
        } else if (reason == RunStopReason::ReachedUntil) {
            uint64_t ret = (loaded_image_.arch == Arch::X86_64)
                               ? cpu_.GetReg(UC_X86_REG_RAX)
                               : cpu_.GetReg(UC_X86_REG_EAX);
            th->exit_code = static_cast<uint32_t>(ret);
            th->exited = true;
            break;
        } else if (reason == RunStopReason::SliceLimit) {
            break;
        } else if (reason == RunStopReason::Fault) {
            faulted_ = true;
            EmitDiagnosticSummary();
            break;
        } else if (reason == RunStopReason::Stopped) {
            if (!running_) break;
        }
    }

    if (!th->exited && !exited_ && !faulted_) {
        th->saved_ctx = cpu_.SaveContext();
    }

    active_worker_.reset();
    worker_yielded_ = false;
    SetTebThreadId(1001U);
    cpu_.RestoreContext(main_ctx);
}

void Emulator::StepCooperativeTasks() {
    if (active_worker_ || call_depth_ > 0 || exited_ || faulted_) {
        return;
    }
    hle::StepMultimediaTimers(*this);
    if (guest_threads_.empty()) {
        return;
    }

    worker_snapshot_ = guest_threads_;
    uint64_t now_ms = GetTickCount64();
    bool any_exited = false;
    for (const auto& th : worker_snapshot_) {
        if (!th || exited_ || faulted_) continue;
        if (th->exited) {
            any_exited = true;
            continue;
        }
        if (th->suspended) continue;
        if (th->wait_kind == ThreadWaitKind::Sleep) {
            if (now_ms < th->deadline_ms) continue;
            th->wait_kind = ThreadWaitKind::None;
            th->has_pending_ret = true;
            th->pending_ret = 0;
        } else if (th->wait_kind == ThreadWaitKind::WaitObjects) {
            uint64_t ret = 0;
            if (TrySatisfyWait(th->wait_handles, th->wait_all, false, 0, ret)) {
                th->wait_kind = ThreadWaitKind::None;
                th->wait_handles.clear();
                th->has_pending_ret = true;
                th->pending_ret = ret;
            } else if (th->deadline_ms != UINT64_MAX && now_ms >= th->deadline_ms) {
                th->wait_kind = ThreadWaitKind::None;
                th->wait_handles.clear();
                th->has_pending_ret = true;
                th->pending_ret = 0x102ULL;  // WAIT_TIMEOUT
            } else {
                continue;
            }
        } else if (th->wait_kind == ThreadWaitKind::MsgWaitObjects) {
            uint64_t ret = 0;
            if (TrySatisfyWait(th->wait_handles, th->wait_all, true, th->msg_queue.size(), ret)) {
                th->wait_kind = ThreadWaitKind::None;
                th->wait_handles.clear();
                th->has_pending_ret = true;
                th->pending_ret = ret;
            } else if (th->deadline_ms != UINT64_MAX && now_ms >= th->deadline_ms) {
                th->wait_kind = ThreadWaitKind::None;
                th->wait_handles.clear();
                th->has_pending_ret = true;
                th->pending_ret = 0x102ULL;  // WAIT_TIMEOUT
            } else {
                continue;
            }
        }
        RunWorkerSlice(th);
        if (th->exited) {
            any_exited = true;
        }
    }
    worker_snapshot_.clear();
    if (any_exited) {
        auto it = guest_threads_.begin();
        while (it != guest_threads_.end()) {
            const auto& th = *it;
            if (!th || th->exited) {
                if (th) {
                    if (th->stack_base) {
                        memory_.FreeVirtual(th->stack_base);
                        th->stack_base = 0;
                    }
                    th->wait_handles.clear();
                    th->msg_queue.clear();
                    th->saved_ctx = CpuContextSnapshot{};
                }
                it = guest_threads_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

void Emulator::NotifyExitProcess(uint32_t exit_code) {
    exit_code_ = exit_code;
    exited_ = true;
    running_ = false;
    EmitDiagnosticSummary();
    if (!exit_dump_emitted_) {
        exit_dump_emitted_ = true;
        Log(LogLevel::Info, cpu_.BuildStateDump("[EXIT] ExitProcess(code=" + std::to_string(exit_code) + ")"));
    }
    cpu_.RequestStop();
}

void Emulator::LogOnceOrCount(LogLevel level, const std::string& category_key, const std::string& message) {
    auto& entry = diag_counts_[category_key];
    if (entry.count == 0) {
        entry.level = level;
        entry.count = 1;
        Log(level, message);
    } else {
        ++entry.count;
    }
}

void Emulator::EmitDiagnosticSummary() {
    if (diag_summary_emitted_) {
        return;
    }
    diag_summary_emitted_ = true;
    std::vector<std::pair<std::string, DiagCounter>> repeated;
    for (const auto& kv : diag_counts_) {
        if (kv.second.count > 1) {
            repeated.emplace_back(kv.first, kv.second);
        }
    }
    if (repeated.empty()) {
        return;
    }
    std::sort(repeated.begin(), repeated.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& kv : repeated) {
        std::ostringstream oss;
        oss << "[DIAG][SUMMARY] " << kv.first << " total=" << kv.second.count
            << " (suppressed=" << (kv.second.count - 1) << ")";
        Log(kv.second.level, oss.str());
    }
}

void Emulator::RequestD3DFrameDump() {
    d3d_frame_dump_requested_.store(true, std::memory_order_release);
    Log(LogLevel::Info, "[D3D][DUMP] Manual 1-frame capture requested (will capture next frame)");
}

bool Emulator::ConsumeD3DFrameDumpRequest() {
    return d3d_frame_dump_requested_.exchange(false, std::memory_order_acq_rel);
}

std::string Emulator::BuildDiagCategorySummary(const std::string& key_prefix) const {
    std::vector<std::pair<std::string, uint64_t>> items;
    for (const auto& kv : diag_counts_) {
        if (kv.first.rfind(key_prefix, 0) == 0) {
            items.emplace_back(kv.first.substr(key_prefix.size()), kv.second.count);
        }
    }
    if (items.empty()) {
        return "none";
    }
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::ostringstream oss;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << items[i].first << "=" << items[i].second;
    }
    return oss.str();
}

void Emulator::NotifyFrameBoundary() {
    frame_boundary_hit_ = true;
}

uint64_t Emulator::GetTickCount64() {
    if (config_.deterministic_clock) {
        return virtual_ms_;
    }
    auto now = std::chrono::steady_clock::now();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time_).count()) + virtual_ms_;
}

uint64_t Emulator::GetQpcCounter() {
    // 10 MHz (10,000 ticks per ms)
    return GetTickCount64() * 10000ULL;
}

void Emulator::AdvanceVirtualClockMs(uint64_t delta_ms) {
    if (config_.deterministic_clock) {
        virtual_ms_ += delta_ms;
    }
}

uint32_t Emulator::AllocTlsSlot() {
    for (uint32_t i = 0; i < tls_allocated_.size(); ++i) {
        if (!tls_allocated_[i]) {
            tls_allocated_[i] = true;
            tls_values_[i] = 0;
            return i;
        }
    }
    uint32_t idx = static_cast<uint32_t>(tls_allocated_.size());
    tls_allocated_.push_back(true);
    tls_values_.push_back(0);
    return idx;
}

bool Emulator::FreeTlsSlot(uint32_t index) {
    if (index >= tls_allocated_.size() || !tls_allocated_[index]) {
        return false;
    }
    tls_allocated_[index] = false;
    tls_values_[index] = 0;
    return true;
}

uint64_t Emulator::GetTlsValue(uint32_t index) const {
    if (index >= tls_values_.size() || !tls_allocated_[index]) {
        return 0;
    }
    return tls_values_[index];
}

bool Emulator::SetTlsValue(uint32_t index, uint64_t value) {
    if (index >= tls_values_.size() || !tls_allocated_[index]) {
        return false;
    }
    tls_values_[index] = value;
    return true;
}

void Emulator::SetStateObject(const std::string& key, std::shared_ptr<void> obj) {
    state_objects_[key] = std::move(obj);
}

}  // namespace aetherwin
