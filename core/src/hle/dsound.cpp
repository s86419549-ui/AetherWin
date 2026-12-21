#include "aetherwin/hle/dsound.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"
#include "aetherwin/hle/kernel32.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t kDsbCapsPrimaryBuffer = 0x00000001U;
constexpr uint32_t kDsbPlayLooping = 0x00000001U;
constexpr uint32_t kDsbLockFromWriteCursor = 0x00000001U;
constexpr uint32_t kDsbLockEntireBuffer = 0x00000002U;
constexpr uint32_t kDsbpnOffsetStop = 0xFFFFFFFFU;

struct SharedPcmBuffer {
    uint64_t guest_buf = 0;
    uint32_t buffer_bytes = 0;
    Emulator* owner_emu = nullptr;
    std::weak_ptr<bool> emu_alive;
    std::vector<uint8_t> host_pcm;
    uint64_t unlock_write_count = 0;
    uint64_t total_bytes_written = 0;

    ~SharedPcmBuffer() {
        auto alive = emu_alive.lock();
        if (alive && *alive && owner_emu && guest_buf != 0) {
            owner_emu->Memory().FreeHeap(guest_buf);
            guest_buf = 0;
        }
    }
};

struct NotifyPosition {
    uint32_t offset_bytes = 0;
    std::shared_ptr<SyncEvent> event;
};

struct SoundBufferImpl {
    uint32_t id = 0;
    std::shared_ptr<SharedPcmBuffer> shared_pcm;
    uint16_t channels = 2;
    uint32_t sample_rate = 44100;
    uint16_t bits_per_sample = 16;
    uint32_t frequency = 44100;
    int32_t volume_mb = 0;  // 0 .. -10000
    int32_t pan_mb = 0;     // -10000 .. +10000
    bool playing = false;
    bool looping = false;
    bool is_primary = false;
    bool logged_first_play = false;
    double play_pos_samples = 0.0;

    // De-click envelope (0.0 .. 1.0)
    float env_gain = 0.0f;
    bool fading_out = false;

    // Lock-free snapshots updated under DirectSoundState::mu by mixer / transport ops
    std::atomic<uint32_t> cached_play_bytes{0};
    std::atomic<uint32_t> cached_write_bytes{0};

    // Last Lock range (fallback if Unlock passes 0 bytes)
    uint32_t last_lock_off1 = 0;
    uint32_t last_lock_len1 = 0;
    uint32_t last_lock_len2 = 0;

    // IDirectSoundNotify positions
    std::vector<NotifyPosition> notify_positions;
};

struct DirectSoundState {
    std::mutex mu;
    std::vector<std::shared_ptr<SoundBufferImpl>> buffers;
    uint32_t next_buffer_id = 1;
    bool audio_initialized = false;
    uint32_t hw_sample_rate = 44100;
    std::atomic<uint64_t> clip_count{0};
    std::atomic<uint64_t> get_pos_calls{0};
    std::atomic<uint64_t> unlock_calls{0};
    std::atomic<uint64_t> notify_fires{0};
    std::chrono::steady_clock::time_point last_stats_log{};
    bool has_logged_stats = false;
    float limiter_gain = 1.0f;
    std::vector<uint8_t> unlock_scratch1;
    std::vector<uint8_t> unlock_scratch2;
};

std::shared_ptr<DirectSoundState> GetDsState(Emulator& emu) {
    auto st = emu.GetStateObject<DirectSoundState>("dsound");
    if (!st) {
        st = std::make_shared<DirectSoundState>();
        emu.SetStateObject("dsound", st);
    }
    return st;
}

bool IsGuidEqual(const MemoryManager& mem, uint64_t guid_ptr, uint32_t d1, uint16_t d2, uint16_t d3,
                 const uint8_t d4[8]) {
    if (!guid_ptr) return false;
    if (mem.ReadU32(guid_ptr + 0) != d1) return false;
    if (mem.ReadU16(guid_ptr + 4) != d2) return false;
    if (mem.ReadU16(guid_ptr + 6) != d3) return false;
    uint8_t b[8] = {};
    if (!mem.ReadBytes(guid_ptr + 8, b, 8)) return false;
    return std::memcmp(b, d4, 8) == 0;
}

bool IsIidDirectSoundNotify(const MemoryManager& mem, uint64_t riid) {
    // IID_IDirectSoundNotify = {b0210783-89cd-11d0-af08-00a0c925cd16}
    static constexpr uint8_t kD4[8] = {0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16};
    return IsGuidEqual(mem, riid, 0xB0210783U, 0x89CDU, 0x11D0U, kD4);
}

uint32_t ComputeFrameBytes(const SoundBufferImpl& buf) {
    uint32_t bps = std::max<uint32_t>(1, buf.bits_per_sample / 8);
    return std::max<uint32_t>(1, bps * std::max<uint16_t>(1, buf.channels));
}

uint32_t ComputePlayBytePosLocked(const SoundBufferImpl& buf) {
    if (!buf.shared_pcm || buf.shared_pcm->buffer_bytes == 0) return 0;
    uint32_t frame_bytes = ComputeFrameBytes(buf);
    uint32_t total_frames = buf.shared_pcm->buffer_bytes / frame_bytes;
    if (total_frames == 0) return 0;
    uint32_t frame = static_cast<uint32_t>(std::floor(std::max(0.0, buf.play_pos_samples)));
    frame %= total_frames;
    return (frame * frame_bytes) % buf.shared_pcm->buffer_bytes;
}

uint32_t ComputeWriteBytePosLocked(const SoundBufferImpl& buf, uint32_t play_bytes) {
    if (!buf.shared_pcm || buf.shared_pcm->buffer_bytes == 0) return 0;
    if (!buf.playing) return play_bytes;
    uint32_t frame_bytes = ComputeFrameBytes(buf);
    uint32_t total_frames = buf.shared_pcm->buffer_bytes / frame_bytes;
    if (total_frames <= 1) return play_bytes;
    // Safe ~15ms write-ahead cursor aligned to nBlockAlign
    uint32_t ahead_frames = std::clamp<uint32_t>((buf.frequency * 15U) / 1000U, 1U, total_frames - 1U);
    uint32_t ahead_bytes = ahead_frames * frame_bytes;
    return (play_bytes + ahead_bytes) % buf.shared_pcm->buffer_bytes;
}

void SyncCachedPositionsLocked(SoundBufferImpl& buf) noexcept {
    const uint32_t pb = ComputePlayBytePosLocked(buf);
    const uint32_t wb = ComputeWriteBytePosLocked(buf, pb);
    buf.cached_play_bytes.store(pb, std::memory_order_release);
    buf.cached_write_bytes.store(wb, std::memory_order_release);
}

void FireCrossedNotifications(DirectSoundState& st, const SoundBufferImpl& buf,
                              uint32_t old_bytes, uint32_t new_bytes, uint32_t buffer_bytes,
                              bool wrapped_full, bool stopped) {
    if (buf.notify_positions.empty()) return;
    for (const auto& np : buf.notify_positions) {
        if (!np.event) continue;
        if (np.offset_bytes == kDsbpnOffsetStop) {
            if (stopped) {
                np.event->signaled.store(true, std::memory_order_release);
                st.notify_fires.fetch_add(1, std::memory_order_relaxed);
            }
            continue;
        }
        if (buffer_bytes == 0) continue;
        uint32_t target = np.offset_bytes % buffer_bytes;
        bool crossed = false;
        if (wrapped_full) {
            crossed = true;
        } else if (new_bytes > old_bytes) {
            crossed = (target >= old_bytes && target < new_bytes);
        } else if (new_bytes < old_bytes) {
            crossed = (target >= old_bytes || target < new_bytes);
        }
        if (crossed) {
            np.event->signaled.store(true, std::memory_order_release);
            st.notify_fires.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

float ReadHostSampleNormalized(const SharedPcmBuffer& pcm, const SoundBufferImpl& buf,
                               uint32_t sample_idx, uint16_t ch) {
    uint32_t bytes_per_sample = std::max<uint32_t>(1, buf.bits_per_sample / 8);
    uint32_t frame_bytes = std::max<uint32_t>(1, bytes_per_sample * buf.channels);
    uint32_t total_frames = static_cast<uint32_t>(pcm.host_pcm.size()) / frame_bytes;
    if (total_frames == 0) return 0.0f;

    uint32_t idx = buf.looping ? (sample_idx % total_frames) : std::min(sample_idx, total_frames - 1);
    uint16_t c = std::min<uint16_t>(ch, buf.channels - 1);
    size_t off = static_cast<size_t>(idx) * frame_bytes + static_cast<size_t>(c) * bytes_per_sample;
    if (off + bytes_per_sample > pcm.host_pcm.size()) return 0.0f;

    if (buf.bits_per_sample == 8) {
        uint8_t s = pcm.host_pcm[off];
        return (static_cast<float>(s) - 128.0f) / 128.0f;
    }
    int16_t s = 0;
    std::memcpy(&s, pcm.host_pcm.data() + off, sizeof(s));
    return static_cast<float>(s) / 32768.0f;
}

void MixActiveBuffersFloat(DirectSoundState& st, float* out_interleaved, size_t frame_count, uint32_t output_sample_rate) {
    if (!out_interleaved || frame_count == 0) return;
    const uint32_t out_rate = output_sample_rate ? output_sample_rate : 44100U;
    const float ramp_step = 1.0f / static_cast<float>(std::max<uint32_t>(1U, (out_rate * 25U) / 10000U));  // 2.5ms
    constexpr float kMixHeadroom = 0.60f;

    constexpr size_t kChunkFrames = 512;
    float accum[kChunkFrames * 2];

    size_t offset = 0;
    while (offset < frame_count) {
        const size_t chunk = std::min(kChunkFrames, frame_count - offset);
        std::memset(accum, 0, chunk * 2 * sizeof(float));

        {
            std::lock_guard<std::mutex> lock(st.mu);
            for (auto& buf : st.buffers) {
                if (!buf || buf->is_primary || !buf->shared_pcm) continue;
                if (!buf->playing && !buf->fading_out) continue;
                const auto& pcm = *buf->shared_pcm;
                if (pcm.host_pcm.empty()) continue;

                uint32_t frame_bytes = ComputeFrameBytes(*buf);
                uint32_t total_frames = static_cast<uint32_t>(pcm.host_pcm.size()) / frame_bytes;
                if (total_frames == 0) continue;

                float base_gain = VolumeMillibelsToGain(buf->volume_mb);
                float pan_l = 1.0f, pan_r = 1.0f;
                ComputePanGains(buf->pan_mb, pan_l, pan_r);
                const float gain_l = base_gain * pan_l;
                const float gain_r = base_gain * pan_r;
                const double step = static_cast<double>(buf->frequency) / static_cast<double>(out_rate);

                const uint32_t old_bytes = ComputePlayBytePosLocked(*buf);
                const double start_samples = buf->play_pos_samples;
                bool stopped_now = false;

                for (size_t i = 0; i < chunk; ++i) {
                    if (!buf->looping && buf->play_pos_samples >= static_cast<double>(total_frames)) {
                        buf->playing = false;
                        buf->fading_out = false;
                        buf->env_gain = 0.0f;
                        buf->play_pos_samples = 0.0;
                        stopped_now = true;
                        break;
                    }

                    if (buf->fading_out) {
                        buf->env_gain = std::max(0.0f, buf->env_gain - ramp_step);
                        if (buf->env_gain <= 0.0f) {
                            buf->fading_out = false;
                            break;
                        }
                    } else if (buf->env_gain < 1.0f) {
                        buf->env_gain = std::min(1.0f, buf->env_gain + ramp_step);
                    }

                    uint32_t idx0 = static_cast<uint32_t>(buf->play_pos_samples);
                    double frac = buf->play_pos_samples - static_cast<double>(idx0);
                    uint32_t idx1 = idx0 + 1;

                    float l0 = ReadHostSampleNormalized(pcm, *buf, idx0, 0);
                    float l1 = ReadHostSampleNormalized(pcm, *buf, idx1, 0);
                    float r0 = (buf->channels > 1) ? ReadHostSampleNormalized(pcm, *buf, idx0, 1) : l0;
                    float r1 = (buf->channels > 1) ? ReadHostSampleNormalized(pcm, *buf, idx1, 1) : l1;

                    float l = static_cast<float>(l0 + (l1 - l0) * frac) * gain_l * buf->env_gain;
                    float r = static_cast<float>(r0 + (r1 - r0) * frac) * gain_r * buf->env_gain;
                    accum[i * 2 + 0] += l;
                    accum[i * 2 + 1] += r;

                    buf->play_pos_samples += step;
                    if (buf->looping && buf->play_pos_samples >= static_cast<double>(total_frames)) {
                        buf->play_pos_samples = std::fmod(buf->play_pos_samples, static_cast<double>(total_frames));
                    }
                }

                if (buf->playing || stopped_now) {
                    uint32_t new_bytes = stopped_now ? 0 : ComputePlayBytePosLocked(*buf);
                    double advanced = buf->play_pos_samples - start_samples;
                    bool wrapped_full = (buf->looping && (static_cast<double>(chunk) * step >= static_cast<double>(total_frames)));
                    if (stopped_now || advanced != 0.0 || !buf->notify_positions.empty()) {
                        FireCrossedNotifications(st, *buf, old_bytes, new_bytes, pcm.buffer_bytes, wrapped_full, stopped_now);
                    }
                    SyncCachedPositionsLocked(*buf);
                }
            }
        }

        uint64_t clips_in_chunk = 0;
        for (size_t i = 0; i < chunk; ++i) {
            float l = accum[i * 2 + 0] * kMixHeadroom;
            float r = accum[i * 2 + 1] * kMixHeadroom;
            ApplyStereoPeakLimiter(l, r, st.limiter_gain, out_rate);
            bool clipped_l = false;
            bool clipped_r = false;
            out_interleaved[(offset + i) * 2 + 0] = ApplySoftClip(l, clipped_l);
            out_interleaved[(offset + i) * 2 + 1] = ApplySoftClip(r, clipped_r);
            if (clipped_l) ++clips_in_chunk;
            if (clipped_r) ++clips_in_chunk;
        }
        if (clips_in_chunk > 0) {
            st.clip_count.fetch_add(clips_in_chunk, std::memory_order_relaxed);
        }
        offset += chunk;
    }
}

void MixActiveBuffersInt16(DirectSoundState& st, int16_t* out_interleaved, size_t frame_count, uint32_t output_sample_rate) {
    if (!out_interleaved || frame_count == 0) return;
    constexpr size_t kChunkFrames = 512;
    float fbuf[kChunkFrames * 2];
    size_t offset = 0;
    while (offset < frame_count) {
        size_t chunk = std::min(kChunkFrames, frame_count - offset);
        MixActiveBuffersFloat(st, fbuf, chunk, output_sample_rate);
        for (size_t i = 0; i < chunk * 2; ++i) {
            float s = std::clamp(fbuf[i], -1.0f, 1.0f);
            out_interleaved[offset * 2 + i] = static_cast<int16_t>(std::lround(s * 32767.0f));
        }
        offset += chunk;
    }
}

void MaybeLogAudioStats(Emulator& emu, DirectSoundState& st) {
    auto now = std::chrono::steady_clock::now();
    if (st.has_logged_stats) {
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - st.last_stats_log).count();
        if (elapsed_ms < 5000) return;
    }

    uint32_t active_voices = 0;
    uint32_t total_buffers = 0;
    uint64_t total_unlock_writes = 0;
    std::ostringstream voice_oss;
    {
        std::lock_guard<std::mutex> lock(st.mu);
        for (const auto& buf : st.buffers) {
            if (!buf || buf->is_primary) continue;
            ++total_buffers;
            if (buf->shared_pcm) {
                total_unlock_writes += buf->shared_pcm->unlock_write_count;
            }
            if (buf->playing) {
                ++active_voices;
                if (active_voices <= 4) {
                    uint32_t pos_b = ComputePlayBytePosLocked(*buf);
                    uint32_t sz_b = buf->shared_pcm ? buf->shared_pcm->buffer_bytes : 0;
                    if (active_voices > 1) voice_oss << " ";
                    voice_oss << "#" << buf->id << ":" << buf->frequency << "Hz/" << buf->channels << "ch/"
                              << buf->bits_per_sample << "b pos=" << pos_b << "/" << sz_b
                              << " vol=" << buf->volume_mb << " loop=" << (buf->looping ? 1 : 0);
                }
            }
        }
    }

    if (active_voices == 0 && st.has_logged_stats) return;
    if (total_buffers == 0) return;

    st.has_logged_stats = true;
    st.last_stats_log = now;
    uint64_t underruns = emu.AudioBackend() ? emu.AudioBackend()->UnderrunCount() : 0;
    uint32_t hw_rate = emu.AudioBackend() ? emu.AudioBackend()->OutputSampleRate() : st.hw_sample_rate;
    st.hw_sample_rate = hw_rate;

    std::ostringstream oss;
    oss << "[AUDIO][STATS] activeVoices=" << active_voices
        << " totalBufs=" << total_buffers
        << " hwRate=" << hw_rate
        << " underruns=" << underruns
        << " clips=" << st.clip_count.load(std::memory_order_relaxed)
        << " getPosCalls=" << st.get_pos_calls.load(std::memory_order_relaxed)
        << " unlockWrites=" << st.unlock_calls.load(std::memory_order_relaxed)
        << " notifyFires=" << st.notify_fires.load(std::memory_order_relaxed);
    if (active_voices > 0) {
        oss << " voices=[" << voice_oss.str() << "]";
    }
    emu.Log(LogLevel::Info, oss.str());
}

uint64_t CreateSoundNotifyCom(Emulator& emu, std::shared_ptr<SoundBufferImpl> buf) {
    std::vector<ComMethodDesc> m = {
        {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
            GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
            return 0;
        }},
        {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }},
        {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }},
        {"SetNotificationPositions", 3, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint32_t count = static_cast<uint32_t>(ctx.Arg(1));
            uint64_t p_notifies = ctx.Arg(2);
            if (!buf) return 0x80070057ULL;
            std::vector<NotifyPosition> list;
            if (count > 0 && p_notifies != 0) {
                uint32_t safe_cnt = std::min<uint32_t>(count, 64);
                size_t entry_sz = ctx.Is64Bit() ? 16 : 8;
                size_t evt_off = ctx.Is64Bit() ? 8 : 4;
                list.reserve(safe_cnt);
                for (uint32_t i = 0; i < safe_cnt; ++i) {
                    uint64_t addr = p_notifies + static_cast<uint64_t>(i) * entry_sz;
                    uint32_t off = ctx.Memory().ReadU32(addr);
                    uint64_t hevt = ctx.Memory().ReadPointer(addr + evt_off);
                    auto ev = ctx.GetEmulator().Handles().Get<SyncEvent>(hevt, HandleKind::Event);
                    if (ev) {
                        list.push_back(NotifyPosition{off, std::move(ev)});
                    }
                }
            }
            auto st = GetDsState(ctx.GetEmulator());
            {
                std::lock_guard<std::mutex> lock(st->mu);
                buf->notify_positions = std::move(list);
            }
            char msg[128];
            std::snprintf(msg, sizeof(msg), "[AUDIO][STATS] SetNotificationPositions(buf=#%u, count=%u)",
                          buf->id, count);
            ctx.GetEmulator().Log(LogLevel::Info, msg);
            return 0;
        }},
    };
    return GetComStore(emu)->CreateObject(emu, "IDirectSoundNotify", m, std::move(buf));
}

uint64_t CreateBufferComObject(Emulator& emu, const std::shared_ptr<DirectSoundState>& st,
                               std::shared_ptr<SoundBufferImpl> impl);

std::vector<ComMethodDesc> BuildSoundBufferMethods(const std::shared_ptr<DirectSoundState>& st) {
    std::weak_ptr<DirectSoundState> st_weak = st;
    auto resolve_st = [st_weak](Emulator& e) -> std::shared_ptr<DirectSoundState> {
        if (auto locked = st_weak.lock()) return locked;
        return GetDsState(e);
    };
    return {
        {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
            uint64_t riid = ctx.Arg(1);
            uint64_t ppv = ctx.Arg(2);
            if (!ppv) return 0x80070057ULL;
            if (IsIidDirectSoundNotify(ctx.Memory(), riid)) {
                auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
                if (!buf) return 0x80004002ULL;
                uint64_t notify_obj = CreateSoundNotifyCom(ctx.GetEmulator(), buf);
                ctx.Memory().WritePointer(ppv, notify_obj);
                return 0;
            }
            ctx.Memory().WritePointer(ppv, ctx.Arg(0));
            GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
            return 0;
        }},
        {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }},
        {"Release", 1, [resolve_st](HleContext& ctx) -> uint64_t {
            uint64_t obj = ctx.Arg(0);
            auto store = GetComStore(ctx.GetEmulator());
            auto buf = store->GetImpl<SoundBufferImpl>(obj);
            uint32_t refs = store->Release(obj);
            if (refs == 0 && buf) {
                auto st = resolve_st(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                buf->playing = false;
                buf->looping = false;
                buf->fading_out = false;
                buf->notify_positions.clear();
                auto it = std::find(st->buffers.begin(), st->buffers.end(), buf);
                if (it != st->buffers.end()) {
                    st->buffers.erase(it);
                }
            }
            return refs;
        }},
        {"GetCaps", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint64_t p = ctx.Arg(1);
            if (!buf || !p) return 0x80070057ULL;
            uint32_t sz = buf->shared_pcm ? buf->shared_pcm->buffer_bytes : 0;
            ctx.Memory().WriteU32(p + 8, sz);
            return 0;
        }},
        {"GetCurrentPosition", 3, [resolve_st](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf || !buf->shared_pcm) return 0x80070057ULL;
            auto state = resolve_st(ctx.GetEmulator());
            state->get_pos_calls.fetch_add(1, std::memory_order_relaxed);
            const uint32_t play_bytes = buf->cached_play_bytes.load(std::memory_order_acquire);
            const uint32_t write_bytes = buf->cached_write_bytes.load(std::memory_order_acquire);
            if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), play_bytes);
            if (ctx.Arg(2)) ctx.Memory().WriteU32(ctx.Arg(2), write_bytes);
            return 0;
        }},
        {"GetFormat", 4, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint64_t pwfx = ctx.Arg(1);
            uint32_t alloc = static_cast<uint32_t>(ctx.Arg(2));
            uint64_t written = ctx.Arg(3);
            if (written) ctx.Memory().WriteU32(written, 18);
            if (pwfx && alloc >= 16 && buf) {
                ctx.Memory().WriteU16(pwfx + 0, 1);  // PCM
                ctx.Memory().WriteU16(pwfx + 2, buf->channels);
                ctx.Memory().WriteU32(pwfx + 4, buf->sample_rate);
                uint32_t block_align = (buf->bits_per_sample / 8) * buf->channels;
                ctx.Memory().WriteU32(pwfx + 8, buf->sample_rate * block_align);
                ctx.Memory().WriteU16(pwfx + 12, static_cast<uint16_t>(block_align));
                ctx.Memory().WriteU16(pwfx + 14, buf->bits_per_sample);
            }
            return 0;
        }},
        {"GetVolume", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf && ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), static_cast<uint32_t>(buf->volume_mb));
            return 0;
        }},
        {"GetPan", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf && ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), static_cast<uint32_t>(buf->pan_mb));
            return 0;
        }},
        {"GetFrequency", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf && ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), buf->frequency);
            return 0;
        }},
        {"GetStatus", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf && ctx.Arg(1)) {
                auto st = GetDsState(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                uint32_t s = 0;
                if (buf->playing) s |= 1U;  // DSBSTATUS_PLAYING
                if (buf->looping && buf->playing) s |= 4U;  // DSBSTATUS_LOOPING
                ctx.Memory().WriteU32(ctx.Arg(1), s);
            }
            return 0;
        }},
        {"Initialize", 3, [](HleContext&) -> uint64_t { return 0; }},
        {"Lock", 8, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf || !buf->shared_pcm || buf->shared_pcm->buffer_bytes == 0 || buf->shared_pcm->guest_buf == 0) {
                return 0x80070057ULL;
            }
            uint32_t dwOffset = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t dwBytes = static_cast<uint32_t>(ctx.Arg(2));
            uint64_t ppv1 = ctx.Arg(3);
            uint64_t pdw1 = ctx.Arg(4);
            uint64_t ppv2 = ctx.Arg(5);
            uint64_t pdw2 = ctx.Arg(6);
            uint32_t dwFlags = static_cast<uint32_t>(ctx.Arg(7));

            auto st = GetDsState(ctx.GetEmulator());
            uint32_t buf_bytes = buf->shared_pcm->buffer_bytes;
            uint64_t guest_buf = buf->shared_pcm->guest_buf;
            if (dwFlags & kDsbLockFromWriteCursor) {
                std::lock_guard<std::mutex> lock(st->mu);
                uint32_t play_b = ComputePlayBytePosLocked(*buf);
                dwOffset = ComputeWriteBytePosLocked(*buf, play_b);
            }
            if (dwFlags & kDsbLockEntireBuffer) {
                dwBytes = buf_bytes;
            }
            uint32_t off = dwOffset % buf_bytes;
            dwBytes = std::min(dwBytes, buf_bytes);
            uint32_t part1 = std::min(dwBytes, buf_bytes - off);
            uint32_t part2 = dwBytes - part1;

            buf->last_lock_off1 = off;
            buf->last_lock_len1 = part1;
            buf->last_lock_len2 = part2;

            if (ppv1) ctx.Memory().WritePointer(ppv1, guest_buf + off);
            if (pdw1) ctx.Memory().WriteU32(pdw1, part1);
            if (ppv2) ctx.Memory().WritePointer(ppv2, part2 > 0 ? guest_buf : 0);
            if (pdw2) ctx.Memory().WriteU32(pdw2, part2);
            return 0;
        }},
        {"Play", 4, [resolve_st](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf) return 0x80070057ULL;
            uint32_t flags = static_cast<uint32_t>(ctx.Arg(3));
            auto st = resolve_st(ctx.GetEmulator());
            bool should_log = false;
            uint32_t buf_bytes = 0;
            {
                std::lock_guard<std::mutex> lock(st->mu);
                buf->playing = true;
                buf->fading_out = false;
                buf->looping = (flags & kDsbPlayLooping) != 0;
                buf->env_gain = 0.0f;  // smooth 2.5ms fade-in prevents start/retrigger click
                SyncCachedPositionsLocked(*buf);
                if (!buf->logged_first_play && !buf->is_primary) {
                    buf->logged_first_play = true;
                    should_log = true;
                }
                buf_bytes = buf->shared_pcm ? buf->shared_pcm->buffer_bytes : 0;
            }
            if (should_log) {
                uint32_t hw_rate = ctx.GetEmulator().AudioBackend()
                                       ? ctx.GetEmulator().AudioBackend()->OutputSampleRate()
                                       : st->hw_sample_rate;
                char msg[256];
                std::snprintf(msg, sizeof(msg),
                              "[AUDIO][STATS] Play buf=#%u fmt=%uHz/%uch/%ubit freq=%u vol=%dmb pan=%dmb size=%uB loop=%d hwRate=%u",
                              buf->id, buf->sample_rate, buf->channels, buf->bits_per_sample,
                              buf->frequency, buf->volume_mb, buf->pan_mb, buf_bytes,
                              (flags & kDsbPlayLooping) ? 1 : 0, hw_rate);
                ctx.GetEmulator().Log(LogLevel::Info, msg);
            }
            return 0;
        }},
        {"SetCurrentPosition", 2, [resolve_st](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf || !buf->shared_pcm) return 0x80070057ULL;
            uint32_t pos = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t frame_bytes = ComputeFrameBytes(*buf);
            uint32_t total_frames = std::max<uint32_t>(1, buf->shared_pcm->buffer_bytes / frame_bytes);
            auto st = resolve_st(ctx.GetEmulator());
            {
                std::lock_guard<std::mutex> lock(st->mu);
                uint32_t target_frame = (pos / frame_bytes) % total_frames;
                buf->play_pos_samples = static_cast<double>(target_frame);
                if (buf->playing) {
                    buf->env_gain = 0.0f;
                }
                SyncCachedPositionsLocked(*buf);
            }
            return 0;
        }},
        {"SetFormat", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint64_t pwfx = ctx.Arg(1);
            if (buf && pwfx) {
                auto st = GetDsState(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                buf->channels = std::max<uint16_t>(1, ctx.Memory().ReadU16(pwfx + 2));
                buf->sample_rate = std::max<uint32_t>(8000, ctx.Memory().ReadU32(pwfx + 4));
                buf->bits_per_sample = std::max<uint16_t>(8, ctx.Memory().ReadU16(pwfx + 14));
                buf->frequency = buf->sample_rate;
            }
            return 0;
        }},
        {"SetVolume", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) {
                auto st = GetDsState(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                buf->volume_mb = std::clamp(ctx.ArgI32(1), -10000, 0);
            }
            return 0;
        }},
        {"SetPan", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) {
                auto st = GetDsState(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                buf->pan_mb = std::clamp(ctx.ArgI32(1), -10000, 10000);
            }
            return 0;
        }},
        {"SetFrequency", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) {
                auto st = GetDsState(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                uint32_t req = static_cast<uint32_t>(ctx.Arg(1));
                buf->frequency = (req == 0) ? buf->sample_rate : std::max<uint32_t>(100, req);
            }
            return 0;
        }},
        {"Stop", 1, [resolve_st](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) {
                auto st = resolve_st(ctx.GetEmulator());
                std::lock_guard<std::mutex> lock(st->mu);
                if (buf->playing) {
                    buf->playing = false;
                    buf->fading_out = (buf->env_gain > 0.0f);
                }
                SyncCachedPositionsLocked(*buf);
            }
            return 0;
        }},
        {"Unlock", 5, [resolve_st](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf || !buf->shared_pcm || buf->shared_pcm->guest_buf == 0) return 0;
            uint64_t ptr1 = ctx.Arg(1);
            uint32_t bytes1 = static_cast<uint32_t>(ctx.Arg(2));
            uint64_t ptr2 = ctx.Arg(3);
            uint32_t bytes2 = static_cast<uint32_t>(ctx.Arg(4));

            auto& pcm = *buf->shared_pcm;
            uint64_t guest_base = pcm.guest_buf;
            uint32_t buf_bytes = pcm.buffer_bytes;
            if (buf_bytes == 0) return 0;

            uint32_t off1 = 0, len1 = 0, off2 = 0, len2 = 0;
            if (ptr1 >= guest_base && ptr1 < guest_base + buf_bytes && bytes1 > 0) {
                off1 = static_cast<uint32_t>(ptr1 - guest_base);
                len1 = std::min(bytes1, buf_bytes - off1);
            }
            if (ptr2 >= guest_base && ptr2 < guest_base + buf_bytes && bytes2 > 0) {
                off2 = static_cast<uint32_t>(ptr2 - guest_base);
                len2 = std::min(bytes2, buf_bytes - off2);
            }

            auto st = resolve_st(ctx.GetEmulator());
            st->unlock_calls.fetch_add(1, std::memory_order_relaxed);
            auto& mem = ctx.Memory();
            const uint8_t* src1 = (len1 > 0) ? mem.TranslateGuestPtr(guest_base + off1, len1) : nullptr;
            const uint8_t* src2 = (len2 > 0) ? mem.TranslateGuestPtr(guest_base + off2, len2) : nullptr;
            if (len1 > 0 && !src1) {
                st->unlock_scratch1.resize(len1);
                mem.ReadBytes(guest_base + off1, st->unlock_scratch1.data(), len1);
                src1 = st->unlock_scratch1.data();
            }
            if (len2 > 0 && !src2) {
                st->unlock_scratch2.resize(len2);
                mem.ReadBytes(guest_base + off2, st->unlock_scratch2.data(), len2);
                src2 = st->unlock_scratch2.data();
            }
            {
                std::lock_guard<std::mutex> lock(st->mu);
                if (pcm.host_pcm.size() != buf_bytes) {
                    pcm.host_pcm.resize(buf_bytes, 0);
                }
                if (len1 > 0 && src1) {
                    std::memcpy(pcm.host_pcm.data() + off1, src1, len1);
                }
                if (len2 > 0 && src2) {
                    std::memcpy(pcm.host_pcm.data() + off2, src2, len2);
                }
                ++pcm.unlock_write_count;
                pcm.total_bytes_written += static_cast<uint64_t>(len1) + len2;
            }
            return 0;
        }},
        {"Restore", 1, [](HleContext&) -> uint64_t { return 0; }},
    };
}

uint64_t CreateBufferComObject(Emulator& emu, const std::shared_ptr<DirectSoundState>& st,
                               std::shared_ptr<SoundBufferImpl> impl) {
    return GetComStore(emu)->CreateObject(emu, "IDirectSoundBuffer", BuildSoundBufferMethods(st), std::move(impl));
}

uint64_t CreateDirectSound8Object(Emulator& emu) {
    auto st = GetDsState(emu);
    if (!st->audio_initialized) {
        st->audio_initialized = true;
        if (auto* ab = emu.AudioBackend()) {
            ab->Init(44100, 2);
            st->hw_sample_rate = ab->OutputSampleRate();
            ab->SetFloatMixerCallback([st](float* out, size_t frames, uint32_t out_rate) {
                MixActiveBuffersFloat(*st, out, frames, out_rate);
            });
            ab->SetMixerCallback([st, ab](int16_t* out, size_t frames) {
                MixActiveBuffersInt16(*st, out, frames, ab->OutputSampleRate());
            });
        }
    }

    auto ds_impl = std::make_shared<int>(1);
    std::vector<ComMethodDesc> methods = {
        {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
            GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
            return 0;
        }},
        {"AddRef", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }},
        {"Release", 1, [](HleContext& ctx) -> uint64_t { return GetComStore(ctx.GetEmulator())->Release(ctx.Arg(0)); }},
        {"CreateSoundBuffer", 4, [](HleContext& ctx) -> uint64_t {
            uint64_t pdesc = ctx.Arg(1);
            uint64_t ppbuf = ctx.Arg(2);
            if (!pdesc || !ppbuf) return 0x80070057ULL;
            auto& mem = ctx.Memory();
            uint32_t flags = mem.ReadU32(pdesc + 4);
            uint32_t buf_bytes = mem.ReadU32(pdesc + 8);
            uint64_t pwfx = ctx.Is64Bit() ? mem.ReadU64(pdesc + 16) : mem.ReadU32(pdesc + 16);

            auto st_local = GetDsState(ctx.GetEmulator());
            auto impl = std::make_shared<SoundBufferImpl>();
            impl->is_primary = (flags & kDsbCapsPrimaryBuffer) != 0;
            uint32_t alloc_bytes = std::max<uint32_t>(buf_bytes, impl->is_primary ? 4096U : 16U);
            if (pwfx != 0) {
                impl->channels = std::max<uint16_t>(1, mem.ReadU16(pwfx + 2));
                impl->sample_rate = std::max<uint32_t>(8000, mem.ReadU32(pwfx + 4));
                impl->bits_per_sample = std::max<uint16_t>(8, mem.ReadU16(pwfx + 14));
                impl->frequency = impl->sample_rate;
            }
            auto pcm = std::make_shared<SharedPcmBuffer>();
            pcm->buffer_bytes = alloc_bytes;
            pcm->owner_emu = &ctx.GetEmulator();
            pcm->emu_alive = ctx.GetEmulator().LifetimeToken();
            pcm->guest_buf = mem.AllocateHeap(alloc_bytes, true);
            pcm->host_pcm.assign(alloc_bytes, 0);
            impl->shared_pcm = std::move(pcm);

            {
                std::lock_guard<std::mutex> lock(st_local->mu);
                impl->id = st_local->next_buffer_id++;
                st_local->buffers.push_back(impl);
            }

            if (!impl->is_primary) {
                uint32_t hw_rate = ctx.GetEmulator().AudioBackend()
                                       ? ctx.GetEmulator().AudioBackend()->OutputSampleRate()
                                       : st_local->hw_sample_rate;
                char msg[200];
                std::snprintf(msg, sizeof(msg),
                              "[AUDIO][STATS] CreateSoundBuffer buf=#%u size=%uB fmt=%uHz/%uch/%ubit flags=0x%X hwRate=%u",
                              impl->id, alloc_bytes, impl->sample_rate, impl->channels,
                              impl->bits_per_sample, flags, hw_rate);
                ctx.GetEmulator().Log(LogLevel::Info, msg);
            }

            uint64_t obj = CreateBufferComObject(ctx.GetEmulator(), st_local, impl);
            mem.WritePointer(ppbuf, obj);
            return 0;
        }},
        {"GetCaps", 2, [](HleContext& ctx) -> uint64_t {
            uint64_t p = ctx.Arg(1);
            if (p) ctx.Memory().WriteU32(p + 4, 0x00000FFFU);
            return 0;
        }},
        {"DuplicateSoundBuffer", 3, [](HleContext& ctx) -> uint64_t {
            auto orig = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(1));
            uint64_t ppdup = ctx.Arg(2);
            if (!orig || !ppdup) return 0x80070057ULL;
            auto st_local = GetDsState(ctx.GetEmulator());
            auto dup = std::make_shared<SoundBufferImpl>();
            dup->shared_pcm = orig->shared_pcm;
            dup->channels = orig->channels;
            dup->sample_rate = orig->sample_rate;
            dup->bits_per_sample = orig->bits_per_sample;
            dup->frequency = orig->frequency;
            dup->volume_mb = orig->volume_mb;
            dup->pan_mb = orig->pan_mb;
            dup->is_primary = orig->is_primary;
            {
                std::lock_guard<std::mutex> lock(st_local->mu);
                dup->id = st_local->next_buffer_id++;
                st_local->buffers.push_back(dup);
            }
            ctx.Memory().WritePointer(ppdup, CreateBufferComObject(ctx.GetEmulator(), st_local, dup));
            return 0;
        }},
        {"SetCooperativeLevel", 3, [](HleContext&) -> uint64_t { return 0; }},
        {"Compact", 1, [](HleContext&) -> uint64_t { return 0; }},
        {"GetSpeakerConfig", 2, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), 2);
            return 0;
        }},
        {"SetSpeakerConfig", 2, [](HleContext&) -> uint64_t { return 0; }},
        {"Initialize", 2, [](HleContext&) -> uint64_t { return 0; }},
        {"VerifyCertification", 2, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), 0);
            return 0;
        }},
    };
    return GetComStore(emu)->CreateObject(emu, "IDirectSound8", methods, ds_impl);
}

}  // namespace

float VolumeMillibelsToGain(int32_t volume_mb) {
    if (volume_mb <= -10000) return 0.0f;
    if (volume_mb >= 0) return 1.0f;
    return std::pow(10.0f, static_cast<float>(volume_mb) / 2000.0f);
}

void ComputePanGains(int32_t pan_mb, float& out_left, float& out_right) {
    int32_t clamped = std::clamp(pan_mb, -10000, 10000);
    if (clamped == 0) {
        out_left = 1.0f;
        out_right = 1.0f;
    } else if (clamped < 0) {
        out_left = 1.0f;
        out_right = VolumeMillibelsToGain(clamped);
    } else {
        out_left = VolumeMillibelsToGain(-clamped);
        out_right = 1.0f;
    }
}

void ApplyStereoPeakLimiter(float& l, float& r, float& limiter_gain, uint32_t sample_rate) {
    constexpr float kCeiling = 0.82f;  // Safely below ApplySoftClip threshold (0.85f)
    const uint32_t sr = std::max<uint32_t>(8000U, sample_rate);
    const float release_coeff = 1.0f - std::exp(-1.0f / (0.120f * static_cast<float>(sr)));  // ~120ms release

    const float peak = std::max(std::fabs(l), std::fabs(r));
    const float target_gain = (peak > kCeiling) ? (kCeiling / peak) : 1.0f;
    if (target_gain < limiter_gain) {
        limiter_gain = target_gain;  // Immediate attack prevents transient overshoot/clipping
    } else {
        limiter_gain += (1.0f - limiter_gain) * release_coeff;
    }
    limiter_gain = std::clamp(limiter_gain, 0.0f, 1.0f);
    l *= limiter_gain;
    r *= limiter_gain;
}

float ApplySoftClip(float x, bool& clipped) {
    constexpr float kThreshold = 0.85f;
    constexpr float kHeadroom = 1.0f - kThreshold;
    float ax = std::fabs(x);
    if (ax <= kThreshold) {
        clipped = false;
        return x;
    }
    clipped = true;
    float excess = (ax - kThreshold) / kHeadroom;
    float shaped = kThreshold + kHeadroom * std::tanh(excess);
    float signed_val = (x < 0.0f) ? -shaped : shaped;
    return std::clamp(signed_val, -1.0f, 1.0f);
}

uint32_t GetActiveAudioBufferCount(Emulator& emu) {
    auto st = emu.GetStateObject<DirectSoundState>("dsound");
    if (!st) return 0;
    std::lock_guard<std::mutex> lock(st->mu);
    return static_cast<uint32_t>(st->buffers.size());
}

void PumpDirectSoundFrame(Emulator& emu, size_t frame_count) {
    auto* ab = emu.AudioBackend();
    if (!ab) return;
    auto st = emu.GetStateObject<DirectSoundState>("dsound");
    if (!st) return;

    MaybeLogAudioStats(emu, *st);

    if (ab->IsRealtimePull() || frame_count == 0) {
        return;
    }

    std::vector<int16_t> pcm(frame_count * 2, 0);
    MixActiveBuffersInt16(*st, pcm.data(), frame_count, ab->OutputSampleRate());
    ab->SubmitMixedPCM(pcm.data(), frame_count);
}

void RegisterDirectSound(Emulator& emu) {
    auto& d = emu.Dispatcher();

    auto ds_create = [](HleContext& ctx) -> uint64_t {
        uint64_t ppds = ctx.Arg(1);
        if (!ppds) return 0x80070057ULL;
        uint64_t obj = CreateDirectSound8Object(ctx.GetEmulator());
        ctx.Memory().WritePointer(ppds, obj);
        return 0;
    };
    d.Register("dsound.dll", "DirectSoundCreate8", CallingConv::Stdcall, 3, ds_create);
    d.Register("dsound.dll", "DirectSoundCreate", CallingConv::Stdcall, 3, ds_create);
    d.Register("dsound.dll", "Ordinal_11", CallingConv::Stdcall, 3, ds_create);
    d.Register("dsound.dll", "Ordinal_1", CallingConv::Stdcall, 3, ds_create);
}

}  // namespace aetherwin::hle
