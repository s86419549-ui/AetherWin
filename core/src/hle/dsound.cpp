#include "aetherwin/hle/dsound.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/hle/com_bridge.hpp"

namespace aetherwin::hle {

namespace {

struct SoundBufferImpl {
    uint64_t guest_buf = 0;
    uint32_t buffer_bytes = 0;
    uint16_t channels = 2;
    uint32_t sample_rate = 44100;
    uint16_t bits_per_sample = 16;
    uint32_t frequency = 44100;
    int32_t volume_mb = 0;  // 0 .. -10000
    int32_t pan_mb = 0;
    bool playing = false;
    bool looping = false;
    bool is_primary = false;
    double play_pos_samples = 0.0;
};

struct DirectSoundState {
    std::mutex mu;
    std::vector<std::shared_ptr<SoundBufferImpl>> buffers;
    bool audio_initialized = false;
};

std::shared_ptr<DirectSoundState> GetDsState(Emulator& emu) {
    auto st = emu.GetStateObject<DirectSoundState>("dsound");
    if (!st) {
        st = std::make_shared<DirectSoundState>();
        emu.SetStateObject("dsound", st);
    }
    return st;
}

float ReadSampleNormalized(const MemoryManager& mem, const SoundBufferImpl& buf, uint32_t sample_idx, uint16_t ch) {
    uint32_t bytes_per_sample = std::max<uint32_t>(1, buf.bits_per_sample / 8);
    uint32_t frame_bytes = bytes_per_sample * buf.channels;
    uint32_t total_frames = buf.buffer_bytes / std::max<uint32_t>(1, frame_bytes);
    if (total_frames == 0) return 0.0f;

    uint32_t wrapped_idx = buf.looping ? (sample_idx % total_frames) : std::min(sample_idx, total_frames - 1);
    uint16_t c = std::min<uint16_t>(ch, buf.channels - 1);
    uint64_t addr = buf.guest_buf + static_cast<uint64_t>(wrapped_idx) * frame_bytes +
                    static_cast<uint64_t>(c) * bytes_per_sample;
    if (buf.bits_per_sample == 8) {
        uint8_t s = mem.ReadU8(addr);
        return (static_cast<float>(s) - 128.0f) / 128.0f;
    }
    int16_t s = static_cast<int16_t>(mem.ReadU16(addr));
    return static_cast<float>(s) / 32768.0f;
}

void MixActiveBuffers(Emulator& emu, DirectSoundState& st, int16_t* out_interleaved, size_t frame_count) {
    std::lock_guard<std::mutex> lock(st.mu);
    std::vector<float> accum(frame_count * 2, 0.0f);
    const auto& mem = emu.Memory();

    for (auto& buf : st.buffers) {
        if (!buf || !buf->playing || buf->is_primary || buf->guest_buf == 0 || buf->buffer_bytes == 0) {
            continue;
        }
        uint32_t bytes_per_sample = std::max<uint32_t>(1, buf->bits_per_sample / 8);
        uint32_t frame_bytes = std::max<uint32_t>(1, bytes_per_sample * buf->channels);
        uint32_t total_frames = buf->buffer_bytes / frame_bytes;
        if (total_frames == 0) continue;

        double gain = (buf->volume_mb <= -10000) ? 0.0 : std::pow(10.0, static_cast<double>(buf->volume_mb) / 2000.0);
        double step = static_cast<double>(buf->frequency) / 44100.0;

        for (size_t i = 0; i < frame_count; ++i) {
            if (!buf->looping && buf->play_pos_samples >= static_cast<double>(total_frames)) {
                buf->playing = false;
                buf->play_pos_samples = 0.0;
                break;
            }
            uint32_t idx0 = static_cast<uint32_t>(buf->play_pos_samples);
            double frac = buf->play_pos_samples - static_cast<double>(idx0);
            uint32_t idx1 = idx0 + 1;

            float l0 = ReadSampleNormalized(mem, *buf, idx0, 0);
            float l1 = ReadSampleNormalized(mem, *buf, idx1, 0);
            float r0 = (buf->channels > 1) ? ReadSampleNormalized(mem, *buf, idx0, 1) : l0;
            float r1 = (buf->channels > 1) ? ReadSampleNormalized(mem, *buf, idx1, 1) : l1;

            float l = static_cast<float>((l0 + (l1 - l0) * frac) * gain);
            float r = static_cast<float>((r0 + (r1 - r0) * frac) * gain);
            accum[i * 2 + 0] += l;
            accum[i * 2 + 1] += r;

            buf->play_pos_samples += step;
            if (buf->looping && buf->play_pos_samples >= static_cast<double>(total_frames)) {
                buf->play_pos_samples = std::fmod(buf->play_pos_samples, static_cast<double>(total_frames));
            }
        }
    }

    for (size_t i = 0; i < frame_count * 2; ++i) {
        float clamped = std::clamp(accum[i], -1.0f, 1.0f);
        out_interleaved[i] = static_cast<int16_t>(clamped * 32767.0f);
    }
}

uint64_t CreateBufferComObject(Emulator& emu, std::shared_ptr<SoundBufferImpl> impl);

std::vector<ComMethodDesc> BuildSoundBufferMethods() {
    auto com = [](Emulator& e) { return GetComStore(e); };
    return {
        {"QueryInterface", 3, [](HleContext& ctx) -> uint64_t {
            if (ctx.Arg(2)) ctx.Memory().WritePointer(ctx.Arg(2), ctx.Arg(0));
            GetComStore(ctx.GetEmulator())->AddRef(ctx.Arg(0));
            return 0;
        }},
        {"AddRef", 1, [com](HleContext& ctx) -> uint64_t { return com(ctx.GetEmulator())->AddRef(ctx.Arg(0)); }},
        {"Release", 1, [com](HleContext& ctx) -> uint64_t { return com(ctx.GetEmulator())->Release(ctx.Arg(0)); }},
        {"GetCaps", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint64_t p = ctx.Arg(1);
            if (!buf || !p) return 0x80070057ULL;
            ctx.Memory().WriteU32(p + 8, buf->buffer_bytes);
            return 0;
        }},
        {"GetCurrentPosition", 3, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf) return 0x80070057ULL;
            uint32_t bytes_per_frame = std::max<uint32_t>(1, (buf->bits_per_sample / 8) * buf->channels);
            uint32_t pos_bytes = static_cast<uint32_t>(buf->play_pos_samples) * bytes_per_frame;
            if (buf->buffer_bytes > 0) pos_bytes %= buf->buffer_bytes;
            if (ctx.Arg(1)) ctx.Memory().WriteU32(ctx.Arg(1), pos_bytes);
            if (ctx.Arg(2)) ctx.Memory().WriteU32(ctx.Arg(2), (pos_bytes + 1764) % std::max<uint32_t>(1, buf->buffer_bytes));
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
                uint32_t s = 0;
                if (buf->playing) s |= 1U;  // DSBSTATUS_PLAYING
                if (buf->looping) s |= 4U;  // DSBSTATUS_LOOPING
                ctx.Memory().WriteU32(ctx.Arg(1), s);
            }
            return 0;
        }},
        {"Initialize", 3, [](HleContext&) -> uint64_t { return 0; }},
        {"Lock", 8, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf || buf->buffer_bytes == 0 || buf->guest_buf == 0) return 0x80070057ULL;
            uint32_t dwOffset = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t dwBytes = static_cast<uint32_t>(ctx.Arg(2));
            uint64_t ppv1 = ctx.Arg(3);
            uint64_t pdw1 = ctx.Arg(4);
            uint64_t ppv2 = ctx.Arg(5);
            uint64_t pdw2 = ctx.Arg(6);
            uint32_t dwFlags = static_cast<uint32_t>(ctx.Arg(7));

            if (dwFlags & 0x00000002U) {  // DSBLOCK_ENTIREBUFFER
                dwBytes = buf->buffer_bytes;
            }
            uint32_t off = dwOffset % buf->buffer_bytes;
            dwBytes = std::min(dwBytes, buf->buffer_bytes);
            uint32_t part1 = std::min(dwBytes, buf->buffer_bytes - off);
            uint32_t part2 = dwBytes - part1;

            if (ppv1) ctx.Memory().WritePointer(ppv1, buf->guest_buf + off);
            if (pdw1) ctx.Memory().WriteU32(pdw1, part1);
            if (ppv2) ctx.Memory().WritePointer(ppv2, part2 > 0 ? buf->guest_buf : 0);
            if (pdw2) ctx.Memory().WriteU32(pdw2, part2);
            return 0;
        }},
        {"Play", 4, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf) return 0x80070057ULL;
            uint32_t flags = static_cast<uint32_t>(ctx.Arg(3));
            buf->playing = true;
            buf->looping = (flags & 1U) != 0;  // DSBPLAY_LOOPING
            return 0;
        }},
        {"SetCurrentPosition", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (!buf) return 0x80070057ULL;
            uint32_t pos = static_cast<uint32_t>(ctx.Arg(1));
            uint32_t frame_bytes = std::max<uint32_t>(1, (buf->bits_per_sample / 8) * buf->channels);
            buf->play_pos_samples = static_cast<double>(pos / frame_bytes);
            return 0;
        }},
        {"SetFormat", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            uint64_t pwfx = ctx.Arg(1);
            if (buf && pwfx) {
                buf->channels = std::max<uint16_t>(1, ctx.Memory().ReadU16(pwfx + 2));
                buf->sample_rate = std::max<uint32_t>(8000, ctx.Memory().ReadU32(pwfx + 4));
                buf->bits_per_sample = std::max<uint16_t>(8, ctx.Memory().ReadU16(pwfx + 14));
                buf->frequency = buf->sample_rate;
            }
            return 0;
        }},
        {"SetVolume", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) buf->volume_mb = std::clamp(ctx.ArgI32(1), -10000, 0);
            return 0;
        }},
        {"SetPan", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) buf->pan_mb = std::clamp(ctx.ArgI32(1), -10000, 10000);
            return 0;
        }},
        {"SetFrequency", 2, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) buf->frequency = std::max<uint32_t>(100, static_cast<uint32_t>(ctx.Arg(1)));
            return 0;
        }},
        {"Stop", 1, [](HleContext& ctx) -> uint64_t {
            auto buf = GetComStore(ctx.GetEmulator())->GetImpl<SoundBufferImpl>(ctx.Arg(0));
            if (buf) buf->playing = false;
            return 0;
        }},
        {"Unlock", 5, [](HleContext&) -> uint64_t { return 0; }},
        {"Restore", 1, [](HleContext&) -> uint64_t { return 0; }},
    };
}

uint64_t CreateBufferComObject(Emulator& emu, std::shared_ptr<SoundBufferImpl> impl) {
    return GetComStore(emu)->CreateObject(emu, "IDirectSoundBuffer", BuildSoundBufferMethods(), std::move(impl));
}

uint64_t CreateDirectSound8Object(Emulator& emu) {
    auto st = GetDsState(emu);
    if (!st->audio_initialized) {
        st->audio_initialized = true;
        if (auto* ab = emu.AudioBackend()) {
            ab->Init(44100, 2);
            ab->SetMixerCallback([&emu, st](int16_t* out, size_t frames) {
                MixActiveBuffers(emu, *st, out, frames);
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

            auto impl = std::make_shared<SoundBufferImpl>();
            impl->is_primary = (flags & 1U) != 0;  // DSBCAPS_PRIMARYBUFFER
            impl->buffer_bytes = std::max<uint32_t>(buf_bytes, impl->is_primary ? 4096 : 16);
            if (pwfx != 0) {
                impl->channels = std::max<uint16_t>(1, mem.ReadU16(pwfx + 2));
                impl->sample_rate = std::max<uint32_t>(8000, mem.ReadU32(pwfx + 4));
                impl->bits_per_sample = std::max<uint16_t>(8, mem.ReadU16(pwfx + 14));
                impl->frequency = impl->sample_rate;
            }
            impl->guest_buf = mem.AllocateHeap(impl->buffer_bytes, true);

            auto st_local = GetDsState(ctx.GetEmulator());
            {
                std::lock_guard<std::mutex> lock(st_local->mu);
                st_local->buffers.push_back(impl);
            }

            uint64_t obj = CreateBufferComObject(ctx.GetEmulator(), impl);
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
            auto dup = std::make_shared<SoundBufferImpl>(*orig);
            dup->playing = false;
            dup->play_pos_samples = 0.0;
            auto st_local = GetDsState(ctx.GetEmulator());
            {
                std::lock_guard<std::mutex> lock(st_local->mu);
                st_local->buffers.push_back(dup);
            }
            ctx.Memory().WritePointer(ppdup, CreateBufferComObject(ctx.GetEmulator(), dup));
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

void PumpDirectSoundFrame(Emulator& emu, size_t frame_count) {
    auto* ab = emu.AudioBackend();
    if (!ab || frame_count == 0) return;
    auto st = emu.GetStateObject<DirectSoundState>("dsound");
    if (!st) return;

    std::vector<int16_t> pcm(frame_count * 2, 0);
    MixActiveBuffers(emu, *st, pcm.data(), frame_count);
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
