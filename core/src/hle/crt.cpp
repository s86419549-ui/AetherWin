#include "aetherwin/hle/crt.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "aetherwin/cp932.hpp"
#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

namespace {

struct CrtFileObj {
    std::fstream stream;
    std::string mode;
    bool eof = false;
    bool err = false;
    int std_fd = -1;  // 0=stdin, 1=stdout, 2=stderr, -1=normal
};

struct CrtState {
    uint32_t rng_state = 1;
    uint64_t iob_base = 0;  // 3 slots of 64 bytes for stdin/stdout/stderr
    uint64_t argc_addr = 0;
    uint64_t argv_addr = 0;
    uint64_t env_ptr_addr = 0;
    uint64_t commode_addr = 0;
    uint64_t fmode_addr = 0;
    std::unordered_map<uint64_t, std::shared_ptr<CrtFileObj>> files;
    std::vector<uint64_t> atexit_funcs;
};

std::shared_ptr<CrtState> GetCrtState(Emulator& emu) {
    auto st = emu.GetStateObject<CrtState>("crt");
    if (!st) {
        st = std::make_shared<CrtState>();
        auto& mem = emu.Memory();
        st->iob_base = mem.AllocateHeap(64 * 3, true);
        for (int i = 0; i < 3; ++i) {
            auto f = std::make_shared<CrtFileObj>();
            f->std_fd = i;
            st->files[st->iob_base + static_cast<uint64_t>(i) * 64] = f;
        }
        st->argc_addr = mem.AllocateHeap(8, true);
        mem.WriteU32(st->argc_addr, 1);

        std::string cmd = emu.CommandLineUtf8();
        if (cmd.empty()) cmd = "app.exe";
        uint64_t arg0 = mem.AllocateHeap(cmd.size() + 1, false);
        mem.WriteCString(arg0, Utf8ToCp932(cmd));
        uint64_t argv_arr = mem.AllocateHeap(16, true);
        mem.WritePointer(argv_arr, arg0);
        st->argv_addr = mem.AllocateHeap(8, true);
        mem.WritePointer(st->argv_addr, argv_arr);

        uint64_t env_arr = mem.AllocateHeap(16, true);
        st->env_ptr_addr = mem.AllocateHeap(8, true);
        mem.WritePointer(st->env_ptr_addr, env_arr);

        st->commode_addr = mem.AllocateHeap(8, true);
        st->fmode_addr = mem.AllocateHeap(8, true);
        emu.SetStateObject("crt", st);
    }
    return st;
}

class GuestArgReader {
public:
    GuestArgReader(HleContext& ctx, size_t first_idx, bool is_valist, uint64_t valist_addr)
        : ctx_(ctx), idx_(first_idx), is_valist_(is_valist), va_addr_(valist_addr) {}

    uint64_t NextU64() {
        if (is_valist_) {
            if (ctx_.Is64Bit()) {
                uint64_t v = ctx_.Memory().ReadU64(va_addr_);
                va_addr_ += 8;
                return v;
            } else {
                uint64_t v = ctx_.Memory().ReadU32(va_addr_);
                va_addr_ += 4;
                return v;
            }
        }
        return ctx_.Arg(idx_++);
    }

    uint64_t NextInt64() {
        if (ctx_.Is64Bit()) {
            return NextU64();
        }
        uint64_t lo = NextU64();
        uint64_t hi = NextU64();
        return (hi << 32) | lo;
    }

    double NextDouble() {
        if (ctx_.Is64Bit()) {
            uint64_t bits = NextU64();
            double d = 0.0;
            std::memcpy(&d, &bits, sizeof(d));
            return d;
        }
        uint64_t lo = NextU64();
        uint64_t hi = NextU64();
        uint64_t bits = (hi << 32) | lo;
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }

private:
    HleContext& ctx_;
    size_t idx_;
    bool is_valist_;
    uint64_t va_addr_;
};

std::string FormatGuestPrintf(HleContext& ctx, const std::string& fmt,
                              size_t first_idx, bool is_valist, uint64_t valist_addr) {
    GuestArgReader reader(ctx, first_idx, is_valist, valist_addr);
    std::string out;
    out.reserve(fmt.size() * 2);

    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') {
            out.push_back(fmt[i]);
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
            out.push_back('%');
            ++i;
            continue;
        }

        size_t spec_start = i;
        ++i;
        std::string spec = "%";
        while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0')) {
            spec.push_back(fmt[i++]);
        }
        if (i < fmt.size() && fmt[i] == '*') {
            int w = static_cast<int>(static_cast<uint32_t>(reader.NextU64()));
            spec += std::to_string(w);
            ++i;
        } else {
            while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                spec.push_back(fmt[i++]);
            }
        }
        if (i < fmt.size() && fmt[i] == '.') {
            spec.push_back('.');
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                int p = static_cast<int>(static_cast<uint32_t>(reader.NextU64()));
                spec += std::to_string(p);
                ++i;
            } else {
                while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                    spec.push_back(fmt[i++]);
                }
            }
        }

        bool is_long_long = false;
        bool is_long = false;
        if (i < fmt.size()) {
            if (fmt.compare(i, 3, "I64") == 0) {
                is_long_long = true;
                i += 3;
            } else if (fmt.compare(i, 2, "ll") == 0) {
                is_long_long = true;
                i += 2;
            } else if (fmt[i] == 'l') {
                is_long = true;
                ++i;
            } else if (fmt[i] == 'z') {
                is_long_long = ctx.Is64Bit();
                ++i;
            } else if (fmt[i] == 'h') {
                ++i;
                if (i < fmt.size() && fmt[i] == 'h') ++i;
            }
        }

        if (i >= fmt.size()) {
            out += fmt.substr(spec_start);
            break;
        }

        char conv = fmt[i];
        char buf[512] = {};
        if (conv == 'd' || conv == 'i') {
            if (is_long_long) {
                long long v = static_cast<long long>(reader.NextInt64());
                std::string f = spec + "lld";
                std::snprintf(buf, sizeof(buf), f.c_str(), v);
            } else {
                int v = static_cast<int>(static_cast<int32_t>(reader.NextU64()));
                std::string f = spec + "d";
                std::snprintf(buf, sizeof(buf), f.c_str(), v);
            }
            out += buf;
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            if (is_long_long) {
                unsigned long long v = static_cast<unsigned long long>(reader.NextInt64());
                std::string f = spec + "ll" + conv;
                std::snprintf(buf, sizeof(buf), f.c_str(), v);
            } else {
                unsigned int v = static_cast<unsigned int>(static_cast<uint32_t>(reader.NextU64()));
                std::string f = spec + conv;
                std::snprintf(buf, sizeof(buf), f.c_str(), v);
            }
            out += buf;
        } else if (conv == 'p') {
            uint64_t v = reader.NextU64();
            std::snprintf(buf, sizeof(buf), ctx.Is64Bit() ? "%016llX" : "%08llX", static_cast<unsigned long long>(v));
            out += buf;
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            double v = reader.NextDouble();
            std::string f = spec + conv;
            std::snprintf(buf, sizeof(buf), f.c_str(), v);
            out += buf;
        } else if (conv == 'c') {
            int ch = static_cast<int>(reader.NextU64() & 0xFFU);
            out.push_back(static_cast<char>(ch));
        } else if (conv == 's') {
            uint64_t ptr = reader.NextU64();
            std::string s;
            if (ptr == 0) {
                s = "(null)";
            } else if (is_long) {
                s = Utf16ToUtf8(ctx.Memory().ReadWString(ptr));
            } else {
                s = ctx.Memory().ReadCString(ptr);
            }
            std::string f = spec + "s";
            if (s.size() + 32 < sizeof(buf)) {
                std::snprintf(buf, sizeof(buf), f.c_str(), s.c_str());
                out += buf;
            } else {
                out += s;
            }
        } else {
            out.push_back(conv);
        }
    }
    return out;
}

std::shared_ptr<CrtFileObj> OpenCrtFile(Emulator& emu, const std::string& filename_cp932, const std::string& mode) {
    bool write_mode = mode.find('w') != std::string::npos || mode.find('a') != std::string::npos || mode.find('+') != std::string::npos;
    auto path = emu.Vfs().ResolveCp932Path(filename_cp932, write_mode);
    if (path.empty()) return nullptr;

    std::ios::openmode om = std::ios::binary;
    if (mode.find('w') != std::string::npos) {
        om |= std::ios::out | std::ios::trunc;
        if (mode.find('+') != std::string::npos) om |= std::ios::in;
    } else if (mode.find('a') != std::string::npos) {
        om |= std::ios::out | std::ios::app;
        if (mode.find('+') != std::string::npos) om |= std::ios::in;
    } else {
        om |= std::ios::in;
        if (mode.find('+') != std::string::npos) om |= std::ios::out;
    }

    if (write_mode && path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    auto obj = std::make_shared<CrtFileObj>();
    obj->mode = mode;
    obj->stream.open(path, om);
    if (!obj->stream.is_open()) return nullptr;
    emu.Vfs().InvalidateCache();
    return obj;
}

constexpr uint32_t kMsvcSwInexact = 0x00000001U;
constexpr uint32_t kMsvcSwUnderflow = 0x00000002U;
constexpr uint32_t kMsvcSwOverflow = 0x00000004U;
constexpr uint32_t kMsvcSwZerodivide = 0x00000008U;
constexpr uint32_t kMsvcSwInvalid = 0x00000010U;
constexpr uint32_t kMsvcSwDenormal = 0x00080000U;

constexpr uint32_t kMsvcEmInexact = 0x00000001U;
constexpr uint32_t kMsvcEmUnderflow = 0x00000002U;
constexpr uint32_t kMsvcEmOverflow = 0x00000004U;
constexpr uint32_t kMsvcEmZerodivide = 0x00000008U;
constexpr uint32_t kMsvcEmInvalid = 0x00000010U;
constexpr uint32_t kMsvcEmDenormal = 0x00080000U;

constexpr uint32_t kMsvcRcMask = 0x00000300U;
constexpr uint32_t kMsvcPcMask = 0x00030000U;
constexpr uint32_t kMsvcPc64 = 0x00000000U;
constexpr uint32_t kMsvcPc53 = 0x00010000U;
constexpr uint32_t kMsvcPc24 = 0x00020000U;
constexpr uint32_t kMsvcIcAffine = 0x00040000U;

uint32_t X87FcwToMsvcCw(uint16_t fcw) {
    uint32_t cw = 0;
    if (fcw & 0x0001U) cw |= kMsvcEmInvalid;
    if (fcw & 0x0002U) cw |= kMsvcEmDenormal;
    if (fcw & 0x0004U) cw |= kMsvcEmZerodivide;
    if (fcw & 0x0008U) cw |= kMsvcEmOverflow;
    if (fcw & 0x0010U) cw |= kMsvcEmUnderflow;
    if (fcw & 0x0020U) cw |= kMsvcEmInexact;

    cw |= (static_cast<uint32_t>((fcw >> 10) & 0x3U) << 8) & kMsvcRcMask;

    uint32_t pc = (fcw >> 8) & 0x3U;
    if (pc == 0U) cw |= kMsvcPc24;
    else if (pc == 2U) cw |= kMsvcPc53;
    else cw |= kMsvcPc64;

    if (fcw & 0x1000U) cw |= kMsvcIcAffine;
    return cw;
}

uint16_t MsvcCwToX87Fcw(uint32_t cw, uint16_t base_fcw) {
    uint16_t fcw = static_cast<uint16_t>((base_fcw & 0xE0C0U) | 0x0040U);
    if (cw & kMsvcEmInvalid) fcw |= 0x0001U;
    if (cw & kMsvcEmDenormal) fcw |= 0x0002U;
    if (cw & kMsvcEmZerodivide) fcw |= 0x0004U;
    if (cw & kMsvcEmOverflow) fcw |= 0x0008U;
    if (cw & kMsvcEmUnderflow) fcw |= 0x0010U;
    if (cw & kMsvcEmInexact) fcw |= 0x0020U;

    uint16_t rc = static_cast<uint16_t>((cw & kMsvcRcMask) >> 8);
    fcw |= static_cast<uint16_t>((rc & 0x3U) << 10);

    uint32_t pc = cw & kMsvcPcMask;
    if (pc == kMsvcPc24) {
        // 00 << 8
    } else if (pc == kMsvcPc53) {
        fcw |= 0x0200U;
    } else {
        fcw |= 0x0300U;
    }

    if (cw & kMsvcIcAffine) {
        fcw |= 0x1000U;
    }
    return fcw;
}

uint32_t ApplyControl87(CpuEngine& cpu, uint32_t new_val, uint32_t mask) {
    uint16_t fcw = cpu.GetFpuControlWord();
    uint32_t cur = X87FcwToMsvcCw(fcw);
    uint32_t updated = (cur & ~mask) | (new_val & mask);
    if (mask != 0) {
        uint16_t new_fcw = MsvcCwToX87Fcw(updated, fcw);
        cpu.SetFpuControlWord(new_fcw);

        uint32_t mxcsr = cpu.GetMxcsr();
        // Sync x87 exception mask bits (0..5) -> MXCSR bits (7..12) and RC (10..11) -> MXCSR (13..14)
        mxcsr &= ~((0x3FU << 7) | (0x3U << 13));
        mxcsr |= (static_cast<uint32_t>(new_fcw & 0x3FU) << 7);
        mxcsr |= (static_cast<uint32_t>((new_fcw >> 10) & 0x3U) << 13);
        cpu.SetMxcsr(mxcsr);
    }
    return updated;
}

uint32_t X87FswToMsvcSw(uint16_t fsw) {
    uint32_t sw = 0;
    if (fsw & 0x0001U) sw |= kMsvcSwInvalid;
    if (fsw & 0x0002U) sw |= kMsvcSwDenormal;
    if (fsw & 0x0004U) sw |= kMsvcSwZerodivide;
    if (fsw & 0x0008U) sw |= kMsvcSwOverflow;
    if (fsw & 0x0010U) sw |= kMsvcSwUnderflow;
    if (fsw & 0x0020U) sw |= kMsvcSwInexact;
    return sw;
}

}  // namespace

void RegisterCrt(Emulator& emu) {
    auto& d = emu.Dispatcher();

    // --- Heap / Memory ---
    d.Register("ucrtbase.dll", "malloc", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().AllocateHeap(ctx.Arg(0), false);
    });
    d.Register("ucrtbase.dll", "calloc", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t count = ctx.Arg(0);
        uint64_t size = ctx.Arg(1);
        return ctx.Memory().AllocateHeap(count * size, true);
    });
    d.Register("ucrtbase.dll", "realloc", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReallocHeap(ctx.Arg(0), ctx.Arg(1), false);
    });
    d.Register("ucrtbase.dll", "free", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.Memory().FreeHeap(ctx.Arg(0));
        return 0;
    });
    d.Register("ucrtbase.dll", "_aligned_malloc", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().AllocateHeap(ctx.Arg(0), false);
    });
    d.Register("ucrtbase.dll", "_aligned_free", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.Memory().FreeHeap(ctx.Arg(0));
        return 0;
    });
    d.Register("ucrtbase.dll", "_msize", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().HeapBlockSize(ctx.Arg(0));
    });

    // --- Memory operations ---
    d.Register("ucrtbase.dll", "memcpy", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0), src = ctx.Arg(1), n = ctx.Arg(2);
        if (n > 0) {
            std::vector<uint8_t> buf(static_cast<size_t>(n));
            ctx.Memory().ReadBytes(src, buf.data(), buf.size());
            ctx.Memory().WriteBytes(dst, buf.data(), buf.size());
        }
        return dst;
    });
    d.Register("ucrtbase.dll", "memmove", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0), src = ctx.Arg(1), n = ctx.Arg(2);
        if (n > 0) {
            std::vector<uint8_t> buf(static_cast<size_t>(n));
            ctx.Memory().ReadBytes(src, buf.data(), buf.size());
            ctx.Memory().WriteBytes(dst, buf.data(), buf.size());
        }
        return dst;
    });
    d.Register("ucrtbase.dll", "memset", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        uint8_t val = static_cast<uint8_t>(ctx.Arg(1));
        size_t n = static_cast<size_t>(ctx.Arg(2));
        if (n > 0) {
            std::vector<uint8_t> buf(n, val);
            ctx.Memory().WriteBytes(dst, buf.data(), buf.size());
        }
        return dst;
    });
    d.Register("ucrtbase.dll", "memcmp", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        size_t n = static_cast<size_t>(ctx.Arg(2));
        if (n == 0) return 0;
        std::vector<uint8_t> a(n), b(n);
        ctx.Memory().ReadBytes(ctx.Arg(0), a.data(), n);
        ctx.Memory().ReadBytes(ctx.Arg(1), b.data(), n);
        int r = std::memcmp(a.data(), b.data(), n);
        return static_cast<uint64_t>(static_cast<int64_t>(r));
    });
    d.Register("ucrtbase.dll", "memchr", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        uint8_t c = static_cast<uint8_t>(ctx.Arg(1));
        size_t n = static_cast<size_t>(ctx.Arg(2));
        for (size_t i = 0; i < n; ++i) {
            if (ctx.Memory().ReadU8(ptr + i) == c) return ptr + i;
        }
        return 0;
    });

    // --- Strings ---
    d.Register("ucrtbase.dll", "strlen", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReadCString(ctx.Arg(0)).size();
    });
    d.Register("ucrtbase.dll", "strcpy", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        ctx.Memory().WriteCString(dst, ctx.Memory().ReadCString(ctx.Arg(1)));
        return dst;
    });
    d.Register("ucrtbase.dll", "strcpy_s", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        size_t sz = static_cast<size_t>(ctx.Arg(1));
        std::string s = ctx.Memory().ReadCString(ctx.Arg(2));
        if (sz > 0) ctx.Memory().WriteCString(dst, s.substr(0, sz - 1));
        return 0;
    });
    d.Register("ucrtbase.dll", "strncpy", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        std::string s = ctx.Memory().ReadCString(ctx.Arg(1));
        size_t n = static_cast<size_t>(ctx.Arg(2));
        std::vector<uint8_t> out(n, 0);
        std::memcpy(out.data(), s.data(), std::min(n, s.size()));
        ctx.Memory().WriteBytes(dst, out.data(), n);
        return dst;
    });
    d.Register("ucrtbase.dll", "strcat", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        std::string a = ctx.Memory().ReadCString(dst);
        std::string b = ctx.Memory().ReadCString(ctx.Arg(1));
        ctx.Memory().WriteCString(dst, a + b);
        return dst;
    });
    d.Register("ucrtbase.dll", "strcmp", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string a = ctx.Memory().ReadCString(ctx.Arg(0));
        std::string b = ctx.Memory().ReadCString(ctx.Arg(1));
        int r = a.compare(b);
        return static_cast<uint64_t>(static_cast<int64_t>(r < 0 ? -1 : (r > 0 ? 1 : 0)));
    });
    d.Register("ucrtbase.dll", "strncmp", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        size_t n = static_cast<size_t>(ctx.Arg(2));
        std::string a = ctx.Memory().ReadCString(ctx.Arg(0), n);
        std::string b = ctx.Memory().ReadCString(ctx.Arg(1), n);
        int r = a.compare(b);
        return static_cast<uint64_t>(static_cast<int64_t>(r < 0 ? -1 : (r > 0 ? 1 : 0)));
    });
    d.Register("ucrtbase.dll", "_stricmp", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string a = ctx.Memory().ReadCString(ctx.Arg(0));
        std::string b = ctx.Memory().ReadCString(ctx.Arg(1));
        for (char& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        int r = a.compare(b);
        return static_cast<uint64_t>(static_cast<int64_t>(r < 0 ? -1 : (r > 0 ? 1 : 0)));
    });
    d.Register("ucrtbase.dll", "strchr", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(0);
        char target = static_cast<char>(ctx.Arg(1));
        std::string s = ctx.Memory().ReadCString(p);
        size_t pos = s.find(target);
        if (pos == std::string::npos) return target == '\0' ? (p + s.size()) : 0;
        return p + pos;
    });
    d.Register("ucrtbase.dll", "strstr", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(0);
        std::string h = ctx.Memory().ReadCString(p);
        std::string n = ctx.Memory().ReadCString(ctx.Arg(1));
        size_t pos = h.find(n);
        return (pos == std::string::npos) ? 0 : (p + pos);
    });
    d.Register("ucrtbase.dll", "wcslen", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReadWString(ctx.Arg(0)).size();
    });

    // --- Stdio & Formatting ---
    d.Register("ucrtbase.dll", "__acrt_iob_func", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint32_t idx = static_cast<uint32_t>(ctx.Arg(0));
        auto st = GetCrtState(ctx.GetEmulator());
        return st->iob_base + static_cast<uint64_t>(std::min<uint32_t>(idx, 2)) * 64;
    });
    d.Register("ucrtbase.dll", "__iob_func", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->iob_base;
    });

    auto emit_to_stream = [](HleContext& ctx, uint64_t stream_ptr, const std::string& text) {
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(stream_ptr);
        if (it == st->files.end() || it->second->std_fd == 1 || it->second->std_fd == 2) {
            ctx.GetEmulator().EmitConsoleOutput(text);
        } else {
            it->second->stream.write(text.data(), text.size());
            it->second->stream.flush();
        }
    };

    d.Register("ucrtbase.dll", "__stdio_common_vfprintf", CallingConv::Cdecl, 0, [emit_to_stream](HleContext& ctx) -> uint64_t {
        // 32bit: options is uint64_t (2 slots: 0,1), stream=2, format=3, locale=4, arglist=5
        // 64bit: options=0, stream=1, format=2, locale=3, arglist=4
        uint64_t stream = ctx.Is64Bit() ? ctx.Arg(1) : ctx.Arg(2);
        uint64_t fmt_ptr = ctx.Is64Bit() ? ctx.Arg(2) : ctx.Arg(3);
        uint64_t arglist = ctx.Is64Bit() ? ctx.Arg(4) : ctx.Arg(5);
        std::string fmt = ctx.Memory().ReadCString(fmt_ptr);
        std::string text = FormatGuestPrintf(ctx, fmt, 0, true, arglist);
        emit_to_stream(ctx, stream, text);
        return text.size();
    });

    d.Register("ucrtbase.dll", "__stdio_common_vsprintf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        // 32bit: options(0,1), buf(2), bufcount(3), fmt(4), locale(5), arglist(6)
        // 64bit: options(0), buf(1), bufcount(2), fmt(3), locale(4), arglist(5)
        uint64_t buf = ctx.Is64Bit() ? ctx.Arg(1) : ctx.Arg(2);
        size_t count = static_cast<size_t>(ctx.Is64Bit() ? ctx.Arg(2) : ctx.Arg(3));
        uint64_t fmt_ptr = ctx.Is64Bit() ? ctx.Arg(3) : ctx.Arg(4);
        uint64_t arglist = ctx.Is64Bit() ? ctx.Arg(5) : ctx.Arg(6);
        std::string text = FormatGuestPrintf(ctx, ctx.Memory().ReadCString(fmt_ptr), 0, true, arglist);
        if (buf && count > 0) {
            ctx.Memory().WriteCString(buf, text.substr(0, count - 1));
        }
        return text.size();
    });

    d.Register("ucrtbase.dll", "printf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(0));
        std::string text = FormatGuestPrintf(ctx, fmt, 1, false, 0);
        ctx.GetEmulator().EmitConsoleOutput(text);
        return text.size();
    });

    d.Register("ucrtbase.dll", "fprintf", CallingConv::Cdecl, 0, [emit_to_stream](HleContext& ctx) -> uint64_t {
        uint64_t stream = ctx.Arg(0);
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(1));
        std::string text = FormatGuestPrintf(ctx, fmt, 2, false, 0);
        emit_to_stream(ctx, stream, text);
        return text.size();
    });

    d.Register("ucrtbase.dll", "sprintf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(1));
        std::string text = FormatGuestPrintf(ctx, fmt, 2, false, 0);
        if (dst) ctx.Memory().WriteCString(dst, text);
        return text.size();
    });

    auto snprintf_impl = [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        size_t n = static_cast<size_t>(ctx.Arg(1));
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(2));
        std::string text = FormatGuestPrintf(ctx, fmt, 3, false, 0);
        if (dst && n > 0) ctx.Memory().WriteCString(dst, text.substr(0, n - 1));
        return text.size();
    };
    d.Register("ucrtbase.dll", "snprintf", CallingConv::Cdecl, 0, snprintf_impl);
    d.Register("ucrtbase.dll", "_snprintf", CallingConv::Cdecl, 0, snprintf_impl);

    d.Register("ucrtbase.dll", "vsprintf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(1));
        std::string text = FormatGuestPrintf(ctx, fmt, 0, true, ctx.Arg(2));
        if (dst) ctx.Memory().WriteCString(dst, text);
        return text.size();
    });

    d.Register("ucrtbase.dll", "vsnprintf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        size_t n = static_cast<size_t>(ctx.Arg(1));
        std::string fmt = ctx.Memory().ReadCString(ctx.Arg(2));
        std::string text = FormatGuestPrintf(ctx, fmt, 0, true, ctx.Arg(3));
        if (dst && n > 0) ctx.Memory().WriteCString(dst, text.substr(0, n - 1));
        return text.size();
    });

    d.Register("ucrtbase.dll", "puts", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string s = ctx.Memory().ReadCString(ctx.Arg(0));
        ctx.GetEmulator().EmitConsoleOutput(s + "\n");
        return 1;
    });

    d.Register("ucrtbase.dll", "putchar", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        char c = static_cast<char>(ctx.Arg(0) & 0xFF);
        ctx.GetEmulator().EmitConsoleOutput(std::string(1, c));
        return static_cast<uint8_t>(c);
    });

    // --- File I/O (C stdio) ---
    d.Register("ucrtbase.dll", "fopen", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string fname = ctx.Memory().ReadCString(ctx.Arg(0));
        std::string mode = ctx.Memory().ReadCString(ctx.Arg(1));
        auto obj = OpenCrtFile(ctx.GetEmulator(), fname, mode);
        if (!obj) return 0;
        uint64_t fp = ctx.Memory().AllocateHeap(64, true);
        GetCrtState(ctx.GetEmulator())->files[fp] = obj;
        return fp;
    });

    d.Register("ucrtbase.dll", "fopen_s", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t out_fp = ctx.Arg(0);
        std::string fname = ctx.Memory().ReadCString(ctx.Arg(1));
        std::string mode = ctx.Memory().ReadCString(ctx.Arg(2));
        auto obj = OpenCrtFile(ctx.GetEmulator(), fname, mode);
        if (!obj) {
            if (out_fp) ctx.Memory().WritePointer(out_fp, 0);
            return 2;
        }
        uint64_t fp = ctx.Memory().AllocateHeap(64, true);
        GetCrtState(ctx.GetEmulator())->files[fp] = obj;
        if (out_fp) ctx.Memory().WritePointer(out_fp, fp);
        return 0;
    });

    d.Register("ucrtbase.dll", "fread", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(0);
        size_t size = static_cast<size_t>(ctx.Arg(1));
        size_t count = static_cast<size_t>(ctx.Arg(2));
        uint64_t fp = ctx.Arg(3);
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(fp);
        if (it == st->files.end() || size == 0 || count == 0) return 0;
        size_t total = size * count;
        std::vector<char> tmp(total);
        it->second->stream.read(tmp.data(), static_cast<std::streamsize>(total));
        size_t got = static_cast<size_t>(it->second->stream.gcount());
        if (got > 0) ctx.Memory().WriteBytes(buf, tmp.data(), got);
        if (it->second->stream.eof()) it->second->eof = true;
        return got / size;
    });

    d.Register("ucrtbase.dll", "fwrite", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(0);
        size_t size = static_cast<size_t>(ctx.Arg(1));
        size_t count = static_cast<size_t>(ctx.Arg(2));
        uint64_t fp = ctx.Arg(3);
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(fp);
        if (it == st->files.end() || size == 0 || count == 0) return 0;
        size_t total = size * count;
        std::vector<char> tmp(total);
        ctx.Memory().ReadBytes(buf, tmp.data(), total);
        if (it->second->std_fd == 1 || it->second->std_fd == 2) {
            ctx.GetEmulator().EmitConsoleOutput(std::string(tmp.data(), total));
            return count;
        }
        it->second->stream.write(tmp.data(), static_cast<std::streamsize>(total));
        it->second->stream.flush();
        return it->second->stream.good() ? count : 0;
    });

    d.Register("ucrtbase.dll", "fseek", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t fp = ctx.Arg(0);
        long offset = static_cast<long>(ctx.ArgI32(1));
        int origin = ctx.ArgI32(2);
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(fp);
        if (it == st->files.end()) return static_cast<uint64_t>(-1);
        std::ios::seekdir dir = std::ios::beg;
        if (origin == 1) dir = std::ios::cur;
        else if (origin == 2) dir = std::ios::end;
        it->second->stream.clear();
        it->second->eof = false;
        it->second->stream.seekg(offset, dir);
        it->second->stream.seekp(offset, dir);
        return 0;
    });

    d.Register("ucrtbase.dll", "ftell", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(ctx.Arg(0));
        if (it == st->files.end()) return static_cast<uint64_t>(-1);
        return static_cast<uint64_t>(it->second->stream.tellg());
    });

    d.Register("ucrtbase.dll", "fclose", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t fp = ctx.Arg(0);
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(fp);
        if (it == st->files.end()) return static_cast<uint64_t>(-1);
        if (it->second->std_fd < 0) {
            it->second->stream.close();
            st->files.erase(it);
            ctx.Memory().FreeHeap(fp);
        }
        return 0;
    });

    d.Register("ucrtbase.dll", "fflush", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t fp = ctx.Arg(0);
        auto st = GetCrtState(ctx.GetEmulator());
        auto it = st->files.find(fp);
        if (it != st->files.end() && it->second->std_fd < 0) {
            it->second->stream.flush();
        }
        return 0;
    });

    // --- Process / Exit ---
    auto exit_fn = [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().NotifyExitProcess(static_cast<uint32_t>(ctx.Arg(0)));
        return 0;
    };
    d.Register("ucrtbase.dll", "exit", CallingConv::Cdecl, 0, exit_fn);
    d.Register("ucrtbase.dll", "_exit", CallingConv::Cdecl, 0, exit_fn);
    d.Register("ucrtbase.dll", "_cexit", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_c_exit", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "abort", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().NotifyExitProcess(3);
        return 0;
    });

    // --- Conversion & Math & RNG ---
    d.Register("ucrtbase.dll", "atoi", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        std::string s = ctx.Memory().ReadCString(ctx.Arg(0));
        return static_cast<uint64_t>(static_cast<int64_t>(std::atoi(s.c_str())));
    });
    d.Register("ucrtbase.dll", "strtol", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t str_addr = ctx.Arg(0);
        uint64_t endptr_addr = ctx.Arg(1);
        int base = ctx.ArgI32(2);
        std::string s = ctx.Memory().ReadCString(str_addr);
        char* endp = nullptr;
        long val = std::strtol(s.c_str(), &endp, base);
        if (endptr_addr) {
            uint64_t diff = endp ? static_cast<uint64_t>(endp - s.c_str()) : 0;
            ctx.Memory().WritePointer(endptr_addr, str_addr + diff);
        }
        return static_cast<uint64_t>(static_cast<int64_t>(val));
    });
    d.Register("ucrtbase.dll", "strtoul", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t str_addr = ctx.Arg(0);
        uint64_t endptr_addr = ctx.Arg(1);
        int base = ctx.ArgI32(2);
        std::string s = ctx.Memory().ReadCString(str_addr);
        char* endp = nullptr;
        unsigned long val = std::strtoul(s.c_str(), &endp, base);
        if (endptr_addr) {
            uint64_t diff = endp ? static_cast<uint64_t>(endp - s.c_str()) : 0;
            ctx.Memory().WritePointer(endptr_addr, str_addr + diff);
        }
        return val;
    });

    d.Register("ucrtbase.dll", "sin", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::sin(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "cos", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::cos(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "sqrt", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::sqrt(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "atan2", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        double y = ctx.ArgF64(0);
        double x = ctx.Is64Bit() ? ctx.ArgF64(1) : ctx.ArgF64(2);
        ctx.SetReturnF64(std::atan2(y, x));
        return 0;
    });
    d.Register("ucrtbase.dll", "floor", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::floor(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "ceil", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::ceil(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "pow", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        double b = ctx.ArgF64(0);
        double e = ctx.Is64Bit() ? ctx.ArgF64(1) : ctx.ArgF64(2);
        ctx.SetReturnF64(std::pow(b, e));
        return 0;
    });
    d.Register("ucrtbase.dll", "fabs", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF64(std::fabs(ctx.ArgF64(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "sinf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF32(std::sin(ctx.ArgF32(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "cosf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF32(std::cos(ctx.ArgF32(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "sqrtf", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.SetReturnF32(std::sqrt(ctx.ArgF32(0)));
        return 0;
    });
    d.Register("ucrtbase.dll", "_libm_sse2_sin_precise", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        double v = std::sin(ctx.Cpu().GetXmmF64(0));
        ctx.SetReturnF64(v);
        ctx.Cpu().SetXmmF64(0, v);
        return 0;
    });
    d.Register("ucrtbase.dll", "_libm_sse2_cos_precise", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        double v = std::cos(ctx.Cpu().GetXmmF64(0));
        ctx.SetReturnF64(v);
        ctx.Cpu().SetXmmF64(0, v);
        return 0;
    });
    d.Register("ucrtbase.dll", "_libm_sse2_sqrt_precise", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        double v = std::sqrt(ctx.Cpu().GetXmmF64(0));
        ctx.SetReturnF64(v);
        ctx.Cpu().SetXmmF64(0, v);
        return 0;
    });

    d.Register("ucrtbase.dll", "srand", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        GetCrtState(ctx.GetEmulator())->rng_state = static_cast<uint32_t>(ctx.Arg(0));
        return 0;
    });
    d.Register("ucrtbase.dll", "rand", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        auto st = GetCrtState(ctx.GetEmulator());
        st->rng_state = st->rng_state * 214013U + 2531011U;
        return (st->rng_state >> 16) & 0x7FFFU;
    });

    // --- MSVC /MD CRT initialization helpers ---
    d.Register("ucrtbase.dll", "_initterm", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t start = ctx.Arg(0);
        uint64_t end = ctx.Arg(1);
        size_t ptr_sz = ctx.Memory().PointerSize();
        for (uint64_t cur = start; cur < end; cur += ptr_sz) {
            uint64_t fn = ctx.Memory().ReadPointer(cur);
            if (fn != 0) {
                ctx.CallGuestFunction(fn, {});
            }
        }
        return 0;
    });
    d.Register("ucrtbase.dll", "_initterm_e", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t start = ctx.Arg(0);
        uint64_t end = ctx.Arg(1);
        size_t ptr_sz = ctx.Memory().PointerSize();
        for (uint64_t cur = start; cur < end; cur += ptr_sz) {
            uint64_t fn = ctx.Memory().ReadPointer(cur);
            if (fn != 0) {
                uint64_t r = ctx.CallGuestFunction(fn, {});
                if (static_cast<int32_t>(r) != 0) return r;
            }
        }
        return 0;
    });
    d.Register("ucrtbase.dll", "_configure_narrow_argv", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_configure_wide_argv", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_initialize_narrow_environment", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_initialize_wide_environment", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_get_initial_narrow_environment", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReadPointer(GetCrtState(ctx.GetEmulator())->env_ptr_addr);
    });
    d.Register("ucrtbase.dll", "_set_app_type", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "__set_app_type", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_seh_filter_exe", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_set_fmode", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_get_fmode", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        if (ctx.Arg(0)) ctx.Memory().WriteU32(ctx.Arg(0), 0x4000U);
        return 0;
    });
    d.Register("ucrtbase.dll", "__p__commode", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->commode_addr;
    });
    d.Register("ucrtbase.dll", "__p___argc", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->argc_addr;
    });
    d.Register("ucrtbase.dll", "__p___argv", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->argv_addr;
    });
    d.Register("ucrtbase.dll", "_initialize_onexit_table", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_register_onexit_function", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_execute_onexit_table", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_crt_atexit", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        GetCrtState(ctx.GetEmulator())->atexit_funcs.push_back(ctx.Arg(0));
        return 0;
    });
    d.Register("ucrtbase.dll", "_register_thread_local_exe_atexit_callback", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "__setusermatherr", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_set_new_mode", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_configthreadlocale", CallingConv::Cdecl, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("ucrtbase.dll", "_control87", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ApplyControl87(ctx.Cpu(), static_cast<uint32_t>(ctx.Arg(0)), static_cast<uint32_t>(ctx.Arg(1)));
    });
    d.Register("ucrtbase.dll", "_controlfp", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return ApplyControl87(ctx.Cpu(), static_cast<uint32_t>(ctx.Arg(0)),
                              static_cast<uint32_t>(ctx.Arg(1)) & ~kMsvcEmDenormal);
    });
    d.Register("ucrtbase.dll", "_controlfp_s", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t out_ptr = ctx.Arg(0);
        uint32_t r = ApplyControl87(ctx.Cpu(), static_cast<uint32_t>(ctx.Arg(1)),
                                    static_cast<uint32_t>(ctx.Arg(2)) & ~kMsvcEmDenormal);
        if (out_ptr) ctx.Memory().WriteU32(out_ptr, r);
        return 0;
    });
    d.Register("ucrtbase.dll", "_fpreset", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        ctx.Cpu().ResetFpuState(0x027F);
        return 0;
    });
    auto statusfp_fn = [](HleContext& ctx) -> uint64_t {
        return X87FswToMsvcSw(ctx.Cpu().GetFpuStatusWord());
    };
    d.Register("ucrtbase.dll", "_statusfp", CallingConv::Cdecl, 0, statusfp_fn);
    d.Register("ucrtbase.dll", "_status87", CallingConv::Cdecl, 0, statusfp_fn);
    auto clearfp_fn = [](HleContext& ctx) -> uint64_t {
        uint16_t fsw = ctx.Cpu().GetFpuStatusWord();
        uint32_t prev = X87FswToMsvcSw(fsw);
        ctx.Cpu().SetFpuStatusWord(static_cast<uint16_t>(fsw & ~0x80FFU));
        return prev;
    };
    d.Register("ucrtbase.dll", "_clearfp", CallingConv::Cdecl, 0, clearfp_fn);
    d.Register("ucrtbase.dll", "_clear87", CallingConv::Cdecl, 0, clearfp_fn);
    d.Register("ucrtbase.dll", "__current_exception", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->commode_addr;
    });
    d.Register("ucrtbase.dll", "__current_exception_context", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        return GetCrtState(ctx.GetEmulator())->fmode_addr;
    });
    d.Register("ucrtbase.dll", "memset", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        uint8_t val = static_cast<uint8_t>(ctx.Arg(1));
        size_t n = static_cast<size_t>(ctx.Arg(2));
        if (n > 0) {
            std::vector<uint8_t> buf(n, val);
            ctx.Memory().WriteBytes(dst, buf.data(), buf.size());
        }
        return dst;
    });
    d.Register("ucrtbase.dll", "_beginthread", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t start_addr = ctx.Arg(0);
        uint64_t arglist = ctx.Arg(2);
        uint32_t tid = 0;
        auto th = ctx.GetEmulator().CreateGuestThread(start_addr, arglist, 0, tid);
        return th ? th->handle : static_cast<uint64_t>(-1);
    });
    d.Register("ucrtbase.dll", "_beginthreadex", CallingConv::Cdecl, 0, [](HleContext& ctx) -> uint64_t {
        uint64_t start_addr = ctx.Arg(2);
        uint64_t arglist = ctx.Arg(3);
        uint32_t initflag = static_cast<uint32_t>(ctx.Arg(4));
        uint64_t thrdaddr = ctx.Arg(5);
        uint32_t tid = 0;
        auto th = ctx.GetEmulator().CreateGuestThread(start_addr, arglist, initflag, tid);
        if (!th) return 0;
        if (thrdaddr) ctx.Memory().WriteU32(thrdaddr, tid);
        return th->handle;
    });
    auto endthread_fn = [](HleContext& ctx) -> uint64_t {
        uint32_t code = static_cast<uint32_t>(ctx.Arg(0));
        if (ctx.GetEmulator().IsOnWorkerThread()) {
            ctx.GetEmulator().ExitCurrentWorker(code);
        }
        return 0;
    };
    d.Register("ucrtbase.dll", "_endthread", CallingConv::Cdecl, 0, endthread_fn);
    d.Register("ucrtbase.dll", "_endthreadex", CallingConv::Cdecl, 0, endthread_fn);
}

}  // namespace aetherwin::hle
