#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

namespace aetherwin {

struct PerfFrameSample {
    uint64_t frame_us = 0;
    uint64_t cpu_emu_us = 0;
    uint64_t d3d_us = 0;
    uint64_t worker_us = 0;
    uint64_t guest_sleep_us = 0;
    uint64_t pacing_us = 0;
    uint64_t metal_encode_us = 0;
    uint64_t present_wait_us = 0;
    uint64_t draws = 0;
    uint64_t pre_batch_draws = 0;
    uint64_t verts = 0;
    uint64_t pso_switches = 0;
    uint64_t buf_allocs = 0;
    uint64_t hle_calls = 0;
    uint64_t uc_reads = 0;
    uint64_t direct_reads = 0;
    uint32_t active_textures = 0;
    uint32_t metal_bufs = 0;
    uint32_t audio_bufs = 0;
    double jit_used_mb = 0.0;
    uint64_t jit_flushes = 0;
    double rss_mb = 0.0;
};

class PerfReporter {
public:
    static constexpr uint32_t kWindowFrameThreshold = 120;
    static constexpr double kWindowSecondsThreshold = 2.0;

    void Reset() noexcept {
        window_frames_ = 0;
        max_frame_us_ = 0;
        sum_ = PerfFrameSample{};
        window_start_ = std::chrono::steady_clock::now();
        started_ = true;
    }

    void RecordFrame(const PerfFrameSample& sample) noexcept {
        if (!started_) {
            window_start_ = std::chrono::steady_clock::now();
            started_ = true;
        }
        ++window_frames_;
        if (sample.frame_us > max_frame_us_) {
            max_frame_us_ = sample.frame_us;
        }
        sum_.frame_us += sample.frame_us;
        sum_.cpu_emu_us += sample.cpu_emu_us;
        sum_.d3d_us += sample.d3d_us;
        sum_.worker_us += sample.worker_us;
        sum_.guest_sleep_us += sample.guest_sleep_us;
        sum_.pacing_us += sample.pacing_us;
        sum_.metal_encode_us += sample.metal_encode_us;
        sum_.present_wait_us += sample.present_wait_us;
        sum_.draws += sample.draws;
        sum_.pre_batch_draws += sample.pre_batch_draws;
        sum_.verts += sample.verts;
        sum_.pso_switches += sample.pso_switches;
        sum_.buf_allocs += sample.buf_allocs;
        sum_.hle_calls += sample.hle_calls;
        sum_.uc_reads += sample.uc_reads;
        sum_.direct_reads += sample.direct_reads;
        last_active_textures_ = sample.active_textures;
        last_metal_bufs_ = sample.metal_bufs;
        last_audio_bufs_ = sample.audio_bufs;
        last_jit_used_mb_ = sample.jit_used_mb;
        last_jit_flushes_ = sample.jit_flushes;
        last_rss_mb_ = sample.rss_mb;
    }

    bool MaybeEmit(bool deterministic_clock, std::string& out_line) {
        if (window_frames_ == 0) {
            return false;
        }
        auto now = std::chrono::steady_clock::now();
        double wall_sec = std::chrono::duration<double>(now - window_start_).count();

        bool should_emit = (window_frames_ >= kWindowFrameThreshold);
        if (!deterministic_clock && wall_sec >= kWindowSecondsThreshold) {
            should_emit = true;
        }
        if (!should_emit) {
            return false;
        }

        double denom = static_cast<double>(window_frames_);
        double avg_frame_ms = (static_cast<double>(sum_.frame_us) / 1000.0) / denom;
        double fps = 0.0;
        if (!deterministic_clock && wall_sec > 1e-4) {
            fps = denom / wall_sec;
            avg_frame_ms = (wall_sec * 1000.0) / denom;
        } else if (avg_frame_ms > 1e-4) {
            fps = 1000.0 / avg_frame_ms;
        }

        double avg_cpu_ms = (static_cast<double>(sum_.cpu_emu_us) / 1000.0) / denom;
        double avg_d3d_ms = (static_cast<double>(sum_.d3d_us) / 1000.0) / denom;
        double avg_worker_ms = (static_cast<double>(sum_.worker_us) / 1000.0) / denom;
        double avg_gsleep_ms = (static_cast<double>(sum_.guest_sleep_us) / 1000.0) / denom;
        double avg_pacing_ms = (static_cast<double>(sum_.pacing_us) / 1000.0) / denom;
        double avg_encode_ms = (static_cast<double>(sum_.metal_encode_us) / 1000.0) / denom;
        double avg_wait_ms = (static_cast<double>(sum_.present_wait_us) / 1000.0) / denom;
        double max_frame_ms = static_cast<double>(max_frame_us_) / 1000.0;

        unsigned long long avg_draws = static_cast<unsigned long long>(sum_.draws / window_frames_);
        unsigned long long avg_pre_draws = static_cast<unsigned long long>(sum_.pre_batch_draws / window_frames_);
        unsigned long long avg_verts = static_cast<unsigned long long>(sum_.verts / window_frames_);
        unsigned long long avg_pso = static_cast<unsigned long long>(sum_.pso_switches / window_frames_);
        unsigned long long avg_buf_allocs = static_cast<unsigned long long>(sum_.buf_allocs / window_frames_);
        unsigned long long avg_hle = static_cast<unsigned long long>(sum_.hle_calls / window_frames_);
        unsigned long long avg_uc_reads = static_cast<unsigned long long>(sum_.uc_reads / window_frames_);

        char buf[544];
        if (avg_pre_draws > avg_draws) {
            std::snprintf(
                buf, sizeof(buf),
                "[PERF] fps=%.1f frameMs=%.1f maxMs=%.1f (cpuEmu=%.1f d3d=%.2f worker=%.1f gSleep=%.1f pacing=%.1f | metalEncode=%.2f presentWait=%.1f) "
                "draws=%llu preDraws=%llu verts=%llu psoSwitches=%llu bufAllocs=%llu hleCalls=%llu ucReads=%llu "
                "activeTex=%u metalBufs=%u audioBufs=%u jitUsedMB=%.1f jitFlushes=%llu rssMB=%.1f",
                fps, avg_frame_ms, max_frame_ms, avg_cpu_ms, avg_d3d_ms, avg_worker_ms, avg_gsleep_ms, avg_pacing_ms,
                avg_encode_ms, avg_wait_ms,
                avg_draws, avg_pre_draws, avg_verts, avg_pso, avg_buf_allocs, avg_hle, avg_uc_reads,
                last_active_textures_, last_metal_bufs_, last_audio_bufs_,
                last_jit_used_mb_, static_cast<unsigned long long>(last_jit_flushes_), last_rss_mb_);
        } else {
            std::snprintf(
                buf, sizeof(buf),
                "[PERF] fps=%.1f frameMs=%.1f maxMs=%.1f (cpuEmu=%.1f d3d=%.2f worker=%.1f gSleep=%.1f pacing=%.1f | metalEncode=%.2f presentWait=%.1f) "
                "draws=%llu verts=%llu psoSwitches=%llu bufAllocs=%llu hleCalls=%llu ucReads=%llu "
                "activeTex=%u metalBufs=%u audioBufs=%u jitUsedMB=%.1f jitFlushes=%llu rssMB=%.1f",
                fps, avg_frame_ms, max_frame_ms, avg_cpu_ms, avg_d3d_ms, avg_worker_ms, avg_gsleep_ms, avg_pacing_ms,
                avg_encode_ms, avg_wait_ms,
                avg_draws, avg_verts, avg_pso, avg_buf_allocs, avg_hle, avg_uc_reads,
                last_active_textures_, last_metal_bufs_, last_audio_bufs_,
                last_jit_used_mb_, static_cast<unsigned long long>(last_jit_flushes_), last_rss_mb_);
        }
        out_line.assign(buf);

        window_frames_ = 0;
        max_frame_us_ = 0;
        sum_ = PerfFrameSample{};
        window_start_ = now;
        return true;
    }

    uint32_t WindowFrames() const noexcept { return window_frames_; }

private:
    bool started_ = false;
    uint32_t window_frames_ = 0;
    uint64_t max_frame_us_ = 0;
    PerfFrameSample sum_{};
    uint32_t last_active_textures_ = 0;
    uint32_t last_metal_bufs_ = 0;
    uint32_t last_audio_bufs_ = 0;
    double last_jit_used_mb_ = 0.0;
    uint64_t last_jit_flushes_ = 0;
    double last_rss_mb_ = 0.0;
    std::chrono::steady_clock::time_point window_start_{};
};

}  // namespace aetherwin
