#include "aetherwin/hle/kernel32.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "aetherwin/cp932.hpp"
#include "aetherwin/emulator.hpp"

namespace aetherwin::hle {

namespace {

constexpr uint32_t kInvalidHandleValue32 = 0xFFFFFFFFU;
constexpr uint64_t kInvalidHandleValue64 = 0xFFFFFFFFFFFFFFFFULL;
constexpr uint32_t kInvalidFileAttributes = 0xFFFFFFFFU;

uint64_t InvalidHandle(const HleContext& ctx) {
    return ctx.Is64Bit() ? kInvalidHandleValue64 : kInvalidHandleValue32;
}

struct OpenFileHandle {
    std::fstream stream;
    std::filesystem::path host_path;
    bool writable = false;
};

struct FindHandleData {
    std::vector<std::filesystem::directory_entry> entries;
    size_t index = 0;
};

struct HeapObject {
    uint32_t id = 0;
};

struct Kernel32State {
    uint64_t default_heap_handle = 0x00010001ULL;
    uint64_t cmdline_a_addr = 0;
    uint64_t cmdline_w_addr = 0;
    uint64_t env_w_addr = 0;
    uint64_t env_a_addr = 0;
    uint64_t unhandled_exception_filter = 0;
    std::unordered_map<std::string, std::string> env_vars;
};

std::shared_ptr<Kernel32State> GetK32State(Emulator& emu) {
    auto s = emu.GetStateObject<Kernel32State>("kernel32");
    if (!s) {
        s = std::make_shared<Kernel32State>();
        emu.SetStateObject("kernel32", s);
    }
    return s;
}

uint64_t DoWaitForObjects(HleContext& ctx, const std::vector<uint64_t>& handles,
                          bool wait_all, uint32_t timeout_ms) {
    auto& emu = ctx.GetEmulator();
    uint64_t ret = 0;
    if (emu.IsOnWorkerThread()) {
        if (emu.TrySatisfyWait(handles, wait_all, false, 0, ret)) {
            return ret;
        }
        if (timeout_ms == 0) {
            return 0x102ULL;  // WAIT_TIMEOUT
        }
        emu.SuspendCurrentWorker(ThreadWaitKind::WaitObjects, handles, wait_all, 0, timeout_ms);
        return 0x102ULL;
    }

    if (emu.TrySatisfyWait(handles, wait_all, false, 0, ret)) {
        return ret;
    }
    if (timeout_ms == 0) {
        return emu.HasActiveGuestThreads() ? 0x102ULL : 0ULL;
    }
    const int max_iters = (timeout_ms == 0xFFFFFFFFU)
                              ? 64
                              : std::min<int>(64, std::max<int>(1, static_cast<int>(timeout_ms / 16 + 1)));
    for (int i = 0; i < max_iters; ++i) {
        emu.StepCooperativeTasks();
        if (emu.TrySatisfyWait(handles, wait_all, false, 0, ret)) {
            return ret;
        }
        if (!emu.HasActiveGuestThreads()) {
            break;
        }
        emu.AdvanceVirtualClockMs(16);
    }
    return emu.HasActiveGuestThreads() ? 0x102ULL : 0ULL;
}

uint16_t ClassifyCharType1(uint32_t ch) {
    uint16_t flags = 0x0200;  // C1_DEFINED
    if (ch <= 0x7FU) {
        if (ch < 0x20U || ch == 0x7FU) {
            flags |= 0x0020;  // C1_CNTRL
        }
        if (ch == ' ' || (ch >= 0x09U && ch <= 0x0DU)) {
            flags |= 0x0008;  // C1_SPACE
        }
        if (ch == ' ' || ch == '\t') {
            flags |= 0x0040;  // C1_BLANK
        }
        if (ch >= 'A' && ch <= 'Z') {
            flags |= 0x0001 | 0x0100;  // C1_UPPER | C1_ALPHA
        } else if (ch >= 'a' && ch <= 'z') {
            flags |= 0x0002 | 0x0100;  // C1_LOWER | C1_ALPHA
        } else if (ch >= '0' && ch <= '9') {
            flags |= 0x0004 | 0x0080;  // C1_DIGIT | C1_XDIGIT
        } else if (ch >= 0x21U && ch <= 0x7EU) {
            flags |= 0x0010;  // C1_PUNCT
        }
        if ((ch >= 'A' && ch <= 'F') || (ch >= 'a' && ch <= 'f')) {
            flags |= 0x0080;  // C1_XDIGIT
        }
    }
    return flags;
}

uint64_t GetOrAllocEnvironmentStringsA(HleContext& ctx) {
    auto st = GetK32State(ctx.GetEmulator());
    if (!st->env_a_addr) {
        const char env[] = "PATH=C:\\Game\0\0";
        st->env_a_addr = ctx.Memory().AllocateHeap(sizeof(env), false);
        ctx.Memory().WriteBytes(st->env_a_addr, env, sizeof(env));
    }
    return st->env_a_addr;
}

uint64_t HandleGetStringTypeA(HleContext& ctx) {
    uint32_t info_type = static_cast<uint32_t>(ctx.Arg(1));
    uint64_t src_ptr = ctx.Arg(2);
    int32_t cch = ctx.ArgI32(3);
    uint64_t out_ptr = ctx.Arg(4);
    if (!src_ptr || !out_ptr) return 0;

    std::string raw;
    if (cch < 0) {
        raw = ctx.Memory().ReadCString(src_ptr);
        raw.push_back('\0');
    } else if (cch > 0) {
        raw.resize(static_cast<size_t>(cch));
        ctx.Memory().ReadBytes(src_ptr, raw.data(), static_cast<size_t>(cch));
    }

    size_t out_idx = 0;
    for (size_t i = 0; i < raw.size(); ++i) {
        uint8_t b = static_cast<uint8_t>(raw[i]);
        uint16_t flags = (info_type == 1U) ? ClassifyCharType1(b) : 0;
        if (IsCp932LeadByte(b) && (i + 1) < raw.size()) {
            flags = (info_type == 1U) ? 0x0200U : 0;  // C1_DEFINED for DBCS char
            ++i;
        }
        ctx.Memory().WriteU16(out_ptr + out_idx * 2, flags);
        ++out_idx;
    }
    return 1;
}

uint64_t HandleGetStringTypeW(HleContext& ctx, uint32_t info_type, uint64_t src_ptr, int32_t cch, uint64_t out_ptr) {
    if (!src_ptr || !out_ptr) return 0;
    std::u16string s;
    if (cch < 0) {
        s = ctx.Memory().ReadWString(src_ptr);
        s.push_back(u'\0');
    } else if (cch > 0) {
        s.resize(static_cast<size_t>(cch));
        ctx.Memory().ReadBytes(src_ptr, s.data(), static_cast<size_t>(cch) * 2);
    }
    for (size_t i = 0; i < s.size(); ++i) {
        uint16_t flags = (info_type == 1U) ? ClassifyCharType1(s[i]) : 0;
        ctx.Memory().WriteU16(out_ptr + i * 2, flags);
    }
    return 1;
}

uint32_t FileTimeLow(uint64_t ft) { return static_cast<uint32_t>(ft & 0xFFFFFFFFULL); }
uint32_t FileTimeHigh(uint64_t ft) { return static_cast<uint32_t>(ft >> 32); }

uint64_t CurrentFileTime100Ns(Emulator& emu) {
    // 100ns intervals since Jan 1, 1601 + elapsed ms
    constexpr uint64_t kBase2026 = 134100000000000000ULL;
    return kBase2026 + emu.GetTickCount64() * 10000ULL;
}

void WriteSystemTime(MemoryManager& mem, uint64_t addr, uint64_t tick_ms) {
    if (!addr) return;
    uint64_t total_sec = tick_ms / 1000;
    uint16_t ms = static_cast<uint16_t>(tick_ms % 1000);
    uint16_t sec = static_cast<uint16_t>(total_sec % 60);
    uint16_t min = static_cast<uint16_t>((total_sec / 60) % 60);
    uint16_t hour = static_cast<uint16_t>((total_sec / 3600) % 24);
    mem.WriteU16(addr + 0, 2026);
    mem.WriteU16(addr + 2, 12);
    mem.WriteU16(addr + 4, 0);
    mem.WriteU16(addr + 6, 13);
    mem.WriteU16(addr + 8, hour);
    mem.WriteU16(addr + 10, min);
    mem.WriteU16(addr + 12, sec);
    mem.WriteU16(addr + 14, ms);
}

bool WildcardMatch(const std::string& pattern, const std::string& str) {
    if (pattern == "*" || pattern == "*.*") {
        return true;
    }
    size_t p = 0, s = 0, star = std::string::npos, match = 0;
    while (s < str.size()) {
        if (p < pattern.size() && (pattern[p] == '?' ||
            std::tolower(static_cast<unsigned char>(pattern[p])) ==
            std::tolower(static_cast<unsigned char>(str[s])))) {
            ++p;
            ++s;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = s;
        } else if (star != std::string::npos) {
            p = star + 1;
            s = ++match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

std::string FsPathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.filename().u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

uint64_t OpenVirtualFile(Emulator& emu, const std::filesystem::path& host_path,
                         uint32_t desired_access, uint32_t creation_disp,
                         const std::string& requested_path) {
    auto log_vfs_miss = [&]() {
        if (!requested_path.empty()) {
            emu.LogOnceOrCount(
                LogLevel::Warn,
                "VFS_MISS:" + requested_path,
                "[VFS][MISS] " + requested_path);
        }
    };
    if (host_path.empty()) {
        log_vfs_miss();
        emu.SetLastError(3);  // ERROR_PATH_NOT_FOUND
        return 0;
    }

    constexpr uint32_t kGenericWrite = 0x40000000U;
    constexpr uint32_t kGenericAll = 0x10000000U;
    bool want_write = (desired_access & (kGenericWrite | kGenericAll | 0x02U)) != 0;

    std::error_code ec;
    bool exists = std::filesystem::exists(host_path, ec);

    // Creation dispositions:
    // 1: CREATE_NEW, 2: CREATE_ALWAYS, 3: OPEN_EXISTING, 4: OPEN_ALWAYS, 5: TRUNCATE_EXISTING
    std::ios::openmode mode = std::ios::binary | std::ios::in;
    bool create_file = false;
    bool truncate = false;

    switch (creation_disp) {
        case 1:  // CREATE_NEW
            if (exists) {
                emu.SetLastError(80);  // ERROR_FILE_EXISTS
                return 0;
            }
            create_file = true;
            truncate = true;
            want_write = true;
            break;
        case 2:  // CREATE_ALWAYS
            create_file = true;
            truncate = true;
            want_write = true;
            break;
        case 3:  // OPEN_EXISTING
            if (!exists) {
                log_vfs_miss();
                emu.SetLastError(2);  // ERROR_FILE_NOT_FOUND
                return 0;
            }
            break;
        case 4:  // OPEN_ALWAYS
            if (!exists) {
                create_file = true;
            }
            break;
        case 5:  // TRUNCATE_EXISTING
            if (!exists) {
                log_vfs_miss();
                emu.SetLastError(2);
                return 0;
            }
            truncate = true;
            want_write = true;
            break;
        default:
            emu.SetLastError(87);  // ERROR_INVALID_PARAMETER
            return 0;
    }

    if (create_file) {
        if (host_path.has_parent_path()) {
            std::filesystem::create_directories(host_path.parent_path(), ec);
        }
        std::ofstream touch(host_path, std::ios::binary | std::ios::trunc);
        if (!touch.is_open()) {
            emu.SetLastError(5);  // ERROR_ACCESS_DENIED
            return 0;
        }
        touch.close();
        emu.Vfs().InvalidateCache();
    } else if (truncate) {
        std::ofstream trunc_out(host_path, std::ios::binary | std::ios::trunc);
        if (!trunc_out.is_open()) {
            emu.SetLastError(5);
            return 0;
        }
        trunc_out.close();
    }

    if (want_write) {
        mode |= std::ios::out;
    }

    auto fh = std::make_shared<OpenFileHandle>();
    fh->host_path = host_path;
    fh->writable = want_write;
    fh->stream.open(host_path, mode);
    if (!fh->stream.is_open()) {
        log_vfs_miss();
        emu.SetLastError(2);
        return 0;
    }
    emu.SetLastError(0);
    return emu.Handles().Allocate(HandleKind::File, fh);
}

void FillFindDataA(MemoryManager& mem, uint64_t addr, const std::filesystem::directory_entry& ent) {
    mem.ZeroFill(addr, 320);
    std::error_code ec;
    bool is_dir = ent.is_directory(ec);
    uint64_t size = is_dir ? 0 : ent.file_size(ec);
    mem.WriteU32(addr + 0, is_dir ? 0x10U : 0x80U);
    mem.WriteU32(addr + 28, static_cast<uint32_t>(size >> 32));
    mem.WriteU32(addr + 32, static_cast<uint32_t>(size & 0xFFFFFFFFULL));
    std::string cp932 = Utf8ToCp932(FsPathToUtf8(ent.path()));
    if (cp932.size() > 259) cp932.resize(259);
    mem.WriteCString(addr + 44, cp932);
}

void FillFindDataW(MemoryManager& mem, uint64_t addr, const std::filesystem::directory_entry& ent) {
    mem.ZeroFill(addr, 592);
    std::error_code ec;
    bool is_dir = ent.is_directory(ec);
    uint64_t size = is_dir ? 0 : ent.file_size(ec);
    mem.WriteU32(addr + 0, is_dir ? 0x10U : 0x80U);
    mem.WriteU32(addr + 28, static_cast<uint32_t>(size >> 32));
    mem.WriteU32(addr + 32, static_cast<uint32_t>(size & 0xFFFFFFFFULL));
    std::u16string u16 = Utf8ToUtf16(FsPathToUtf8(ent.path()));
    if (u16.size() > 259) u16.resize(259);
    mem.WriteWString(addr + 44, u16);
}

uint64_t BeginFind(Emulator& emu, const std::string& win32_utf8, bool& ok) {
    ok = false;
    std::filesystem::path resolved = emu.Vfs().ResolvePath(win32_utf8, false);
    if (resolved.empty()) {
        emu.SetLastError(2);
        return 0;
    }
    std::filesystem::path dir = resolved.parent_path();
    std::string pat = FsPathToUtf8(resolved);

    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        emu.SetLastError(2);
        return 0;
    }
    auto data = std::make_shared<FindHandleData>();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (WildcardMatch(pat, FsPathToUtf8(entry.path()))) {
            data->entries.push_back(entry);
        }
    }
    if (data->entries.empty()) {
        emu.SetLastError(2);
        return 0;
    }
    ok = true;
    emu.SetLastError(0);
    return emu.Handles().Allocate(HandleKind::Find, data);
}

}  // namespace

void RegisterKernel32(Emulator& emu) {
    auto& d = emu.Dispatcher();

    // --- Memory ---
    d.Register("kernel32.dll", "VirtualAlloc", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint64_t lpAddr = ctx.Arg(0);
        uint64_t size = ctx.Arg(1);
        uint32_t flAllocType = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t flProtect = static_cast<uint32_t>(ctx.Arg(3));
        if (size == 0) return 0;

        uint32_t perms = UC_PROT_READ | UC_PROT_WRITE;
        if ((flProtect & 0xF0U) != 0) perms |= UC_PROT_EXEC;

        // MEM_COMMIT (0x1000) without MEM_RESERVE (0x2000) on already mapped address
        if ((flAllocType & 0x2000U) == 0 && lpAddr != 0 && ctx.Memory().IsMapped(lpAddr, size)) {
            return lpAddr;
        }
        uint64_t res = ctx.Memory().AllocateVirtual(lpAddr, size, perms, true);
        if (!res) ctx.GetEmulator().SetLastError(8);
        return res;
    });

    d.Register("kernel32.dll", "VirtualFree", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t addr = ctx.Arg(0);
        uint32_t dwFreeType = static_cast<uint32_t>(ctx.Arg(2));
        if (dwFreeType == 0x8000U) {  // MEM_RELEASE
            return ctx.Memory().FreeVirtual(addr) ? 1 : 0;
        }
        return 1;
    });

    d.Register("kernel32.dll", "VirtualProtect", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint64_t addr = ctx.Arg(0);
        uint64_t size = ctx.Arg(1);
        uint32_t new_prot = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t old_prot_ptr = ctx.Arg(3);
        if (old_prot_ptr) ctx.Memory().WriteU32(old_prot_ptr, 0x04);
        uint32_t perms = UC_PROT_READ | UC_PROT_WRITE;
        if ((new_prot & 0xF0U) != 0) perms |= UC_PROT_EXEC;
        return ctx.Memory().Protect(addr, size, perms) ? 1 : 0;
    });

    d.Register("kernel32.dll", "GetProcessHeap", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return GetK32State(ctx.GetEmulator())->default_heap_handle;
    });

    d.Register("kernel32.dll", "HeapCreate", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        auto h = std::make_shared<HeapObject>();
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Heap, h);
    });

    d.Register("kernel32.dll", "HeapDestroy", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Close(ctx.Arg(0)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "HeapAlloc", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t bytes = ctx.Arg(2);
        bool zero = (flags & 0x08U) != 0;
        return ctx.Memory().AllocateHeap(bytes, zero);
    });

    d.Register("kernel32.dll", "HeapReAlloc", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t mem_ptr = ctx.Arg(2);
        uint64_t bytes = ctx.Arg(3);
        bool zero = (flags & 0x08U) != 0;
        return ctx.Memory().ReallocHeap(mem_ptr, bytes, zero);
    });

    d.Register("kernel32.dll", "HeapFree", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().FreeHeap(ctx.Arg(2)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "HeapSize", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t sz = ctx.Memory().HeapBlockSize(ctx.Arg(2));
        return sz ? sz : static_cast<uint64_t>(-1);
    });

    d.Register("kernel32.dll", "HeapValidate", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t {
        return 1;
    });

    d.Register("kernel32.dll", "GlobalAlloc", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t bytes = ctx.Arg(1);
        return ctx.Memory().AllocateHeap(bytes, (flags & 0x40U) != 0);
    });
    d.Register("kernel32.dll", "GlobalLock", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t { return ctx.Arg(0); });
    d.Register("kernel32.dll", "GlobalUnlock", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });
    d.Register("kernel32.dll", "GlobalFree", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.Memory().FreeHeap(ctx.Arg(0));
        return 0;
    });
    d.Register("kernel32.dll", "LocalAlloc", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t bytes = ctx.Arg(1);
        return ctx.Memory().AllocateHeap(bytes, (flags & 0x40U) != 0);
    });
    d.Register("kernel32.dll", "LocalFree", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.Memory().FreeHeap(ctx.Arg(0));
        return 0;
    });

    // --- File I/O ---
    d.Register("kernel32.dll", "GetStdHandle", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t n = static_cast<uint32_t>(ctx.Arg(0));
        if (n == static_cast<uint32_t>(-10)) return ctx.Is64Bit() ? 0xFFFFFFFFFFFFFFF6ULL : kStdInPseudoHandle;
        if (n == static_cast<uint32_t>(-11)) return ctx.Is64Bit() ? 0xFFFFFFFFFFFFFFF5ULL : kStdOutPseudoHandle;
        if (n == static_cast<uint32_t>(-12)) return ctx.Is64Bit() ? 0xFFFFFFFFFFFFFFF4ULL : kStdErrPseudoHandle;
        return InvalidHandle(ctx);
    });

    d.Register("kernel32.dll", "SetStdHandle", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });

    d.Register("kernel32.dll", "SetHandleCount", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return static_cast<uint32_t>(ctx.Arg(0));
    });

    d.Register("kernel32.dll", "GetFileType", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t h = ctx.Arg(0);
        uint32_t h32 = static_cast<uint32_t>(h);
        if (h == 0 || h32 == kInvalidHandleValue32 || h == kInvalidHandleValue64) {
            ctx.GetEmulator().SetLastError(6);  // ERROR_INVALID_HANDLE
            return 0;  // FILE_TYPE_UNKNOWN
        }
        ctx.GetEmulator().SetLastError(0);
        if (h32 == kStdInPseudoHandle || h32 == kStdOutPseudoHandle || h32 == kStdErrPseudoHandle) {
            return 2;  // FILE_TYPE_CHAR
        }
        return 1;  // FILE_TYPE_DISK
    });

    d.Register("kernel32.dll", "CreateFileA", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        std::string cp932 = ctx.Memory().ReadCString(ctx.Arg(0));
        uint32_t access = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t disp = static_cast<uint32_t>(ctx.Arg(4));
        bool for_create = (disp == 1 || disp == 2 || disp == 4);
        auto host_path = ctx.GetEmulator().Vfs().ResolveCp932Path(cp932, for_create);
        std::string req_utf8 = Cp932ToUtf8(cp932);
        uint64_t h = OpenVirtualFile(ctx.GetEmulator(), host_path, access, disp, req_utf8);
        return h ? h : InvalidHandle(ctx);
    });

    d.Register("kernel32.dll", "CreateFileW", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        std::string utf8 = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0)));
        uint32_t access = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t disp = static_cast<uint32_t>(ctx.Arg(4));
        bool for_create = (disp == 1 || disp == 2 || disp == 4);
        auto host_path = ctx.GetEmulator().Vfs().ResolvePath(utf8, for_create);
        uint64_t h = OpenVirtualFile(ctx.GetEmulator(), host_path, access, disp, utf8);
        return h ? h : InvalidHandle(ctx);
    });

    d.Register("kernel32.dll", "ReadFile", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t h = ctx.Arg(0);
        uint64_t buf = ctx.Arg(1);
        uint32_t to_read = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t read_ptr = ctx.Arg(3);
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(h, HandleKind::File);
        if (!fh) {
            if (read_ptr) ctx.Memory().WriteU32(read_ptr, 0);
            ctx.GetEmulator().SetLastError(6);
            return 0;
        }
        fh->stream.clear();
        std::vector<char> tmp(to_read);
        fh->stream.read(tmp.data(), to_read);
        uint32_t actual = static_cast<uint32_t>(fh->stream.gcount());
        if (actual > 0) {
            ctx.Memory().WriteBytes(buf, tmp.data(), actual);
        }
        if (read_ptr) ctx.Memory().WriteU32(read_ptr, actual);
        return 1;
    });

    d.Register("kernel32.dll", "WriteFile", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t h = ctx.Arg(0);
        uint64_t buf = ctx.Arg(1);
        uint32_t to_write = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t written_ptr = ctx.Arg(3);

        uint32_t h32 = static_cast<uint32_t>(h);
        if (h32 == static_cast<uint32_t>(kStdOutPseudoHandle) || h32 == static_cast<uint32_t>(kStdErrPseudoHandle)) {
            std::string raw(to_write, '\0');
            if (to_write > 0) {
                ctx.Memory().ReadBytes(buf, raw.data(), to_write);
            }
            ctx.GetEmulator().EmitConsoleOutput(raw);
            if (written_ptr) ctx.Memory().WriteU32(written_ptr, to_write);
            return 1;
        }

        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(h, HandleKind::File);
        if (!fh || !fh->writable) {
            if (written_ptr) ctx.Memory().WriteU32(written_ptr, 0);
            ctx.GetEmulator().SetLastError(6);
            return 0;
        }
        std::vector<char> tmp(to_write);
        if (to_write > 0) {
            ctx.Memory().ReadBytes(buf, tmp.data(), to_write);
            fh->stream.clear();
            fh->stream.write(tmp.data(), to_write);
            fh->stream.flush();
        }
        if (written_ptr) ctx.Memory().WriteU32(written_ptr, to_write);
        return fh->stream.good() ? 1 : 0;
    });

    d.Register("kernel32.dll", "SetFilePointer", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(ctx.Arg(0), HandleKind::File);
        if (!fh) return static_cast<uint32_t>(-1);
        int32_t dist_lo = ctx.ArgI32(1);
        uint64_t dist_hi_ptr = ctx.Arg(2);
        uint32_t method = static_cast<uint32_t>(ctx.Arg(3));
        int64_t dist = dist_lo;
        if (dist_hi_ptr) {
            int32_t hi = static_cast<int32_t>(ctx.Memory().ReadU32(dist_hi_ptr));
            dist = (static_cast<int64_t>(hi) << 32) | static_cast<uint32_t>(dist_lo);
        }
        std::ios::seekdir dir = std::ios::beg;
        if (method == 1) dir = std::ios::cur;
        else if (method == 2) dir = std::ios::end;

        fh->stream.clear();
        fh->stream.seekg(dist, dir);
        fh->stream.seekp(dist, dir);
        auto pos = static_cast<uint64_t>(fh->stream.tellg());
        if (dist_hi_ptr) ctx.Memory().WriteU32(dist_hi_ptr, static_cast<uint32_t>(pos >> 32));
        return static_cast<uint32_t>(pos & 0xFFFFFFFFULL);
    });

    d.Register("kernel32.dll", "SetFilePointerEx", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(ctx.Arg(0), HandleKind::File);
        if (!fh) return 0;
        int64_t dist = 0;
        uint64_t new_ptr = 0;
        uint32_t method = 0;
        if (ctx.Is64Bit()) {
            dist = ctx.ArgI64(1);
            new_ptr = ctx.Arg(2);
            method = static_cast<uint32_t>(ctx.Arg(3));
        } else {
            uint64_t lo = ctx.Arg(1);
            uint64_t hi = ctx.Arg(2);
            dist = static_cast<int64_t>((hi << 32) | lo);
            new_ptr = ctx.Arg(3);
            method = static_cast<uint32_t>(ctx.Arg(4));
        }
        std::ios::seekdir dir = std::ios::beg;
        if (method == 1) dir = std::ios::cur;
        else if (method == 2) dir = std::ios::end;
        fh->stream.clear();
        fh->stream.seekg(dist, dir);
        fh->stream.seekp(dist, dir);
        uint64_t pos = static_cast<uint64_t>(fh->stream.tellg());
        if (new_ptr) ctx.Memory().WriteU64(new_ptr, pos);
        return 1;
    });

    d.Register("kernel32.dll", "GetFileSize", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(ctx.Arg(0), HandleKind::File);
        if (!fh) return static_cast<uint32_t>(-1);
        std::error_code ec;
        uint64_t sz = std::filesystem::file_size(fh->host_path, ec);
        if (ec) return static_cast<uint32_t>(-1);
        uint64_t hi_ptr = ctx.Arg(1);
        if (hi_ptr) ctx.Memory().WriteU32(hi_ptr, static_cast<uint32_t>(sz >> 32));
        return static_cast<uint32_t>(sz & 0xFFFFFFFFULL);
    });

    d.Register("kernel32.dll", "GetFileSizeEx", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(ctx.Arg(0), HandleKind::File);
        if (!fh) return 0;
        std::error_code ec;
        uint64_t sz = std::filesystem::file_size(fh->host_path, ec);
        if (ec) return 0;
        uint64_t out_ptr = ctx.Arg(1);
        if (out_ptr) ctx.Memory().WriteU64(out_ptr, sz);
        return 1;
    });

    d.Register("kernel32.dll", "GetFileAttributesA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolveCp932Path(ctx.Memory().ReadCString(ctx.Arg(0)));
        std::error_code ec;
        if (path.empty() || !std::filesystem::exists(path, ec)) {
            ctx.GetEmulator().SetLastError(2);
            return kInvalidFileAttributes;
        }
        return std::filesystem::is_directory(path, ec) ? 0x10U : 0x80U;
    });

    d.Register("kernel32.dll", "GetFileAttributesW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolvePath(Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))));
        std::error_code ec;
        if (path.empty() || !std::filesystem::exists(path, ec)) {
            ctx.GetEmulator().SetLastError(2);
            return kInvalidFileAttributes;
        }
        return std::filesystem::is_directory(path, ec) ? 0x10U : 0x80U;
    });

    d.Register("kernel32.dll", "FlushFileBuffers", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto fh = ctx.GetEmulator().Handles().Get<OpenFileHandle>(ctx.Arg(0), HandleKind::File);
        if (fh) fh->stream.flush();
        return 1;
    });

    d.Register("kernel32.dll", "DeleteFileA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolveCp932Path(ctx.Memory().ReadCString(ctx.Arg(0)));
        std::error_code ec;
        bool ok = !path.empty() && std::filesystem::remove(path, ec);
        if (ok) ctx.GetEmulator().Vfs().InvalidateCache();
        return ok ? 1 : 0;
    });

    d.Register("kernel32.dll", "DeleteFileW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolvePath(Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))));
        std::error_code ec;
        bool ok = !path.empty() && std::filesystem::remove(path, ec);
        if (ok) ctx.GetEmulator().Vfs().InvalidateCache();
        return ok ? 1 : 0;
    });

    d.Register("kernel32.dll", "CreateDirectoryA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolveCp932Path(ctx.Memory().ReadCString(ctx.Arg(0)), true);
        std::error_code ec;
        bool ok = !path.empty() && std::filesystem::create_directories(path, ec);
        if (ok) ctx.GetEmulator().Vfs().InvalidateCache();
        return ok ? 1 : 0;
    });

    d.Register("kernel32.dll", "CreateDirectoryW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto path = ctx.GetEmulator().Vfs().ResolvePath(Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))), true);
        std::error_code ec;
        bool ok = !path.empty() && std::filesystem::create_directories(path, ec);
        if (ok) ctx.GetEmulator().Vfs().InvalidateCache();
        return ok ? 1 : 0;
    });

    d.Register("kernel32.dll", "FindFirstFileA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        std::string utf8 = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(0)));
        bool ok = false;
        uint64_t h = BeginFind(ctx.GetEmulator(), utf8, ok);
        if (!ok) return InvalidHandle(ctx);
        auto data = ctx.GetEmulator().Handles().Get<FindHandleData>(h, HandleKind::Find);
        FillFindDataA(ctx.Memory(), ctx.Arg(1), data->entries[0]);
        data->index = 1;
        return h;
    });

    d.Register("kernel32.dll", "FindFirstFileW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        std::string utf8 = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0)));
        bool ok = false;
        uint64_t h = BeginFind(ctx.GetEmulator(), utf8, ok);
        if (!ok) return InvalidHandle(ctx);
        auto data = ctx.GetEmulator().Handles().Get<FindHandleData>(h, HandleKind::Find);
        FillFindDataW(ctx.Memory(), ctx.Arg(1), data->entries[0]);
        data->index = 1;
        return h;
    });

    d.Register("kernel32.dll", "FindNextFileA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto data = ctx.GetEmulator().Handles().Get<FindHandleData>(ctx.Arg(0), HandleKind::Find);
        if (!data || data->index >= data->entries.size()) {
            ctx.GetEmulator().SetLastError(18);  // ERROR_NO_MORE_FILES
            return 0;
        }
        FillFindDataA(ctx.Memory(), ctx.Arg(1), data->entries[data->index++]);
        return 1;
    });

    d.Register("kernel32.dll", "FindNextFileW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto data = ctx.GetEmulator().Handles().Get<FindHandleData>(ctx.Arg(0), HandleKind::Find);
        if (!data || data->index >= data->entries.size()) {
            ctx.GetEmulator().SetLastError(18);
            return 0;
        }
        FillFindDataW(ctx.Memory(), ctx.Arg(1), data->entries[data->index++]);
        return 1;
    });

    d.Register("kernel32.dll", "FindClose", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Close(ctx.Arg(0)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "CloseHandle", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t h = ctx.Arg(0);
        if (h == kInvalidHandleValue32 || h == kInvalidHandleValue64) return 0;
        return ctx.GetEmulator().Handles().Close(h) ? 1 : 1;
    });

    d.Register("kernel32.dll", "GetCurrentDirectoryA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t buf_len = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t buf_addr = ctx.Arg(1);
        std::string cp932 = Utf8ToCp932(ctx.GetEmulator().Vfs().GetCurrentDirectoryWin32());
        if (buf_addr && buf_len > cp932.size()) {
            ctx.Memory().WriteCString(buf_addr, cp932);
            return cp932.size();
        }
        return cp932.size() + 1;
    });

    d.Register("kernel32.dll", "GetCurrentDirectoryW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t buf_len = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t buf_addr = ctx.Arg(1);
        std::u16string u16 = Utf8ToUtf16(ctx.GetEmulator().Vfs().GetCurrentDirectoryWin32());
        if (buf_addr && buf_len > u16.size()) {
            ctx.Memory().WriteWString(buf_addr, u16);
            return u16.size();
        }
        return u16.size() + 1;
    });

    d.Register("kernel32.dll", "SetCurrentDirectoryA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        std::string utf8 = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(0)));
        return ctx.GetEmulator().Vfs().SetCurrentDirectoryWin32(utf8) ? 1 : 0;
    });

    d.Register("kernel32.dll", "SetCurrentDirectoryW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        std::string utf8 = Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0)));
        return ctx.GetEmulator().Vfs().SetCurrentDirectoryWin32(utf8) ? 1 : 0;
    });

    // --- Time ---
    d.Register("kernel32.dll", "GetTickCount", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return static_cast<uint32_t>(ctx.GetEmulator().GetTickCount64() & 0xFFFFFFFFULL);
    });

    d.Register("kernel32.dll", "GetTickCount64", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().GetTickCount64();
    });

    d.Register("kernel32.dll", "QueryPerformanceFrequency", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (ptr) ctx.Memory().WriteU64(ptr, 10000000ULL);  // 10 MHz
        return 1;
    });

    d.Register("kernel32.dll", "QueryPerformanceCounter", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (ptr) ctx.Memory().WriteU64(ptr, ctx.GetEmulator().GetQpcCounter());
        return 1;
    });

    d.Register("kernel32.dll", "Sleep", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t ms = static_cast<uint32_t>(ctx.Arg(0));
        auto& emu = ctx.GetEmulator();
        if (emu.IsOnWorkerThread()) {
            emu.SuspendCurrentWorker(ThreadWaitKind::Sleep, {}, false, 0, ms);
            return 0;
        }
        if (emu.IsDeterministicClock()) {
            emu.AdvanceVirtualClockMs(ms == 0 ? 1 : ms);
        } else {
            const auto st0 = std::chrono::steady_clock::now();
            if (ms == 0) {
                std::this_thread::yield();
            } else if (ms == 1) {
                std::this_thread::sleep_for(std::chrono::microseconds(emu.IsD3DDeviceActive() ? 250 : 500));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(ms, 16U)));
            }
            const auto sns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - st0).count();
            if (sns > 0) {
                emu.AddGuestSleepNs(static_cast<uint64_t>(sns));
            }
        }
        {
            const auto wt0 = std::chrono::steady_clock::now();
            emu.StepCooperativeTasks();
            const auto wns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - wt0).count();
            if (wns > 0) {
                emu.AddWorkerTimeNs(static_cast<uint64_t>(wns));
            }
        }
        if (!emu.IsD3DDeviceActive()) {
            emu.NotifyFrameBoundary();
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetLocalTime", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        WriteSystemTime(ctx.Memory(), ctx.Arg(0), ctx.GetEmulator().GetTickCount64());
        return 0;
    });

    d.Register("kernel32.dll", "GetSystemTime", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        WriteSystemTime(ctx.Memory(), ctx.Arg(0), ctx.GetEmulator().GetTickCount64());
        return 0;
    });

    d.Register("kernel32.dll", "GetSystemTimeAsFileTime", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (ptr) {
            uint64_t ft = CurrentFileTime100Ns(ctx.GetEmulator());
            ctx.Memory().WriteU32(ptr + 0, FileTimeLow(ft));
            ctx.Memory().WriteU32(ptr + 4, FileTimeHigh(ft));
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetTimeZoneInformation", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (ptr) {
            ctx.Memory().ZeroFill(ptr, 172);  // sizeof(TIME_ZONE_INFORMATION)
            ctx.Memory().WriteU32(ptr + 0, static_cast<uint32_t>(-540));  // JST UTC+9 (Bias in minutes)
            ctx.Memory().WriteWString(ptr + 4, u"Tokyo Standard Time");
            ctx.Memory().WriteWString(ptr + 88, u"Tokyo Daylight Time");
        }
        return 0;  // TIME_ZONE_ID_UNKNOWN
    });

    // --- Process / DLL ---
    d.Register("kernel32.dll", "GetModuleHandleA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t name_ptr = ctx.Arg(0);
        if (name_ptr == 0) return ctx.GetEmulator().ImageBase();
        return 0x70000000ULL;
    });

    d.Register("kernel32.dll", "GetModuleHandleW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t name_ptr = ctx.Arg(0);
        if (name_ptr == 0) return ctx.GetEmulator().ImageBase();
        return 0x70000000ULL;
    });

    d.Register("kernel32.dll", "GetModuleHandleExW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t phModule = ctx.Arg(2);
        if (phModule) ctx.Memory().WritePointer(phModule, ctx.GetEmulator().ImageBase());
        return 1;
    });

    d.Register("kernel32.dll", "GetModuleFileNameA", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(1);
        uint32_t size = static_cast<uint32_t>(ctx.Arg(2));
        auto fname = FsPathToUtf8(ctx.GetEmulator().LoadedExePath());
        std::string full = Utf8ToCp932("C:\\Game\\" + fname);
        if (buf && size > 0) {
            std::string trimmed = full.substr(0, size - 1);
            ctx.Memory().WriteCString(buf, trimmed);
            return trimmed.size();
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetModuleFileNameW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(1);
        uint32_t size = static_cast<uint32_t>(ctx.Arg(2));
        auto fname = FsPathToUtf8(ctx.GetEmulator().LoadedExePath());
        std::u16string full = Utf8ToUtf16("C:\\Game\\" + fname);
        if (buf && size > 0) {
            std::u16string trimmed = full.substr(0, size - 1);
            ctx.Memory().WriteWString(buf, trimmed);
            return trimmed.size();
        }
        return 0;
    });

    d.Register("kernel32.dll", "LoadLibraryA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        std::string name = HleDispatcher::NormalizeDllName(ctx.Memory().ReadCString(ctx.Arg(0)));
        uint64_t mod = ctx.Memory().AllocateHeap(name.size() + 1, false);
        ctx.Memory().WriteCString(mod, name);
        return mod;
    });

    d.Register("kernel32.dll", "LoadLibraryW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        std::string name = HleDispatcher::NormalizeDllName(Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))));
        uint64_t mod = ctx.Memory().AllocateHeap(name.size() + 1, false);
        ctx.Memory().WriteCString(mod, name);
        return mod;
    });

    d.Register("kernel32.dll", "LoadLibraryExW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        std::string name = HleDispatcher::NormalizeDllName(Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))));
        uint64_t mod = ctx.Memory().AllocateHeap(name.size() + 1, false);
        ctx.Memory().WriteCString(mod, name);
        return mod;
    });

    d.Register("kernel32.dll", "FreeLibrary", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });

    d.Register("kernel32.dll", "GetProcAddress", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t hmod = ctx.Arg(0);
        uint64_t name_or_ord = ctx.Arg(1);
        std::string dll = "kernel32.dll";
        if (hmod != 0 && hmod != ctx.GetEmulator().ImageBase() && hmod != 0x70000000ULL) {
            std::string candidate = ctx.Memory().ReadCString(hmod, 260);
            if (!candidate.empty()) dll = candidate;
        }
        std::string func;
        if ((name_or_ord >> 16) == 0) {
            func = "Ordinal_" + std::to_string(name_or_ord & 0xFFFFU);
        } else {
            func = ctx.Memory().ReadCString(name_or_ord, 260);
        }
        uint64_t stub = ctx.GetEmulator().Dispatcher().FindRegisteredStub(dll, func);
        if (stub == 0 && dll == "kernel32.dll") {
            // Try common DLLs if hModule came from GetModuleHandle(NULL)/unknown
            for (const char* try_dll : {"user32.dll", "gdi32.dll", "ucrtbase.dll", "winmm.dll", "d3d9.dll", "d3d8.dll", "dsound.dll", "dinput8.dll", "ole32.dll"}) {
                stub = ctx.GetEmulator().Dispatcher().FindRegisteredStub(try_dll, func);
                if (stub != 0) break;
            }
        }
        {
            std::string full = HleDispatcher::NormalizeDllName(dll) + "!" + func;
            std::string rec = "GetProcAddress(" + full + ")";
            if (stub == 0) {
                rec += " -> NULL [UNIMPL]";
                ctx.GetEmulator().SetLastError(127);  // ERROR_PROC_NOT_FOUND
                ctx.GetEmulator().LogOnceOrCount(
                    LogLevel::Warn,
                    "HLE_MISS:" + full,
                    "[HLE][MISS] " + full);
            } else {
                char buf[32];
                std::snprintf(buf, sizeof(buf), " -> 0x%llx", static_cast<unsigned long long>(stub));
                rec += buf;
            }
            ctx.Cpu().RecordHleCall(rec);
        }
        return stub;
    });

    d.Register("kernel32.dll", "ExitProcess", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t code = static_cast<uint32_t>(ctx.Arg(0));
        ctx.GetEmulator().NotifyExitProcess(code);
        return 0;
    });

    d.Register("kernel32.dll", "TerminateProcess", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().NotifyExitProcess(static_cast<uint32_t>(ctx.Arg(1)));
        return 1;
    });

    d.Register("kernel32.dll", "GetCurrentProcess", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Is64Bit() ? 0xFFFFFFFFFFFFFFFFULL : 0xFFFFFFFFULL;
    });
    d.Register("kernel32.dll", "GetCurrentProcessId", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 1000; });
    d.Register("kernel32.dll", "GetCurrentThread", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.Is64Bit() ? 0xFFFFFFFFFFFFFFFEULL : 0xFFFFFFFEULL;
    });
    d.Register("kernel32.dll", "GetCurrentThreadId", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().CurrentThreadId();
    });

    d.Register("kernel32.dll", "GetCommandLineA", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        auto st = GetK32State(ctx.GetEmulator());
        if (!st->cmdline_a_addr) {
            std::string cmd = ctx.GetEmulator().CommandLineUtf8();
            if (cmd.empty()) cmd = "app.exe";
            std::string cp = Utf8ToCp932(cmd);
            st->cmdline_a_addr = ctx.Memory().AllocateHeap(cp.size() + 1, false);
            ctx.Memory().WriteCString(st->cmdline_a_addr, cp);
        }
        return st->cmdline_a_addr;
    });

    d.Register("kernel32.dll", "GetCommandLineW", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        auto st = GetK32State(ctx.GetEmulator());
        if (!st->cmdline_w_addr) {
            std::string cmd = ctx.GetEmulator().CommandLineUtf8();
            if (cmd.empty()) cmd = "app.exe";
            std::u16string u16 = Utf8ToUtf16(cmd);
            st->cmdline_w_addr = ctx.Memory().AllocateHeap((u16.size() + 1) * 2, false);
            ctx.Memory().WriteWString(st->cmdline_w_addr, u16);
        }
        return st->cmdline_w_addr;
    });

    d.Register("kernel32.dll", "GetStartupInfoA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        uint32_t sz = ctx.Is64Bit() ? 104U : 68U;
        if (ptr) {
            ctx.Memory().ZeroFill(ptr, sz);
            ctx.Memory().WriteU32(ptr, sz);
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetStartupInfoW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        uint32_t sz = ctx.Is64Bit() ? 104U : 68U;
        if (ptr) {
            ctx.Memory().ZeroFill(ptr, sz);
            ctx.Memory().WriteU32(ptr, sz);
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetEnvironmentStrings", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return GetOrAllocEnvironmentStringsA(ctx);
    });

    d.Register("kernel32.dll", "GetEnvironmentStringsA", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return GetOrAllocEnvironmentStringsA(ctx);
    });

    d.Register("kernel32.dll", "GetEnvironmentStringsW", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        auto st = GetK32State(ctx.GetEmulator());
        if (!st->env_w_addr) {
            const char16_t env[] = u"PATH=C:\\Game\0";
            st->env_w_addr = ctx.Memory().AllocateHeap(sizeof(env) + 2, true);
            ctx.Memory().WriteBytes(st->env_w_addr, env, sizeof(env));
        }
        return st->env_w_addr;
    });

    d.Register("kernel32.dll", "FreeEnvironmentStringsA", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });
    d.Register("kernel32.dll", "FreeEnvironmentStringsW", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });

    d.Register("kernel32.dll", "GetVersion", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 0x0A280105ULL; });
    d.Register("kernel32.dll", "GetVersionExA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(0);
        if (!p) return 0;
        uint32_t sz = ctx.Memory().ReadU32(p);
        ctx.Memory().WriteU32(p + 4, 5);     // dwMajorVersion (Windows XP)
        ctx.Memory().WriteU32(p + 8, 1);     // dwMinorVersion
        ctx.Memory().WriteU32(p + 12, 2600); // dwBuildNumber
        ctx.Memory().WriteU32(p + 16, 2);    // VER_PLATFORM_WIN32_NT
        if (sz >= 148U) {
            ctx.Memory().ZeroFill(p + 20, 128);
        } else {
            ctx.Memory().WriteU8(p + 20, 0);
        }
        return 1;
    });
    d.Register("kernel32.dll", "GetVersionExW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(0);
        if (!p) return 0;
        uint32_t sz = ctx.Memory().ReadU32(p);
        ctx.Memory().WriteU32(p + 4, 5);
        ctx.Memory().WriteU32(p + 8, 1);
        ctx.Memory().WriteU32(p + 12, 2600);
        ctx.Memory().WriteU32(p + 16, 2);
        if (sz >= 276U) {
            ctx.Memory().ZeroFill(p + 20, 256);
        } else {
            ctx.Memory().WriteU16(p + 20, 0);
        }
        return 1;
    });

    d.Register("kernel32.dll", "GetLastError", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().GetLastError();
    });
    d.Register("kernel32.dll", "SetLastError", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().SetLastError(static_cast<uint32_t>(ctx.Arg(0)));
        return 0;
    });

    d.Register("kernel32.dll", "GetConsoleMode", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t mode_ptr = ctx.Arg(1);
        if (mode_ptr) ctx.Memory().WriteU32(mode_ptr, 0x0007U);
        return 1;
    });
    d.Register("kernel32.dll", "GetConsoleCP", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 932; });
    d.Register("kernel32.dll", "GetConsoleOutputCP", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 932; });
    d.Register("kernel32.dll", "IsProcessorFeaturePresent", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t feat = static_cast<uint32_t>(ctx.Arg(0));
        return (feat == 6 || feat == 10 || feat == 13 || feat == 23) ? 1 : 0;  // SSE/SSE2/FastFail
    });
    d.Register("kernel32.dll", "IsDebuggerPresent", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 0; });
    d.Register("kernel32.dll", "SetUnhandledExceptionFilter", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        auto st = GetK32State(ctx.GetEmulator());
        uint64_t prev = st->unhandled_exception_filter;
        st->unhandled_exception_filter = ctx.Arg(0);
        return prev;
    });
    d.Register("kernel32.dll", "UnhandledExceptionFilter", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 1; });

    d.Register("kernel32.dll", "InterlockedIncrement", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (!ptr) return 0;
        int32_t val = static_cast<int32_t>(ctx.Memory().ReadU32(ptr)) + 1;
        ctx.Memory().WriteU32(ptr, static_cast<uint32_t>(val));
        return static_cast<uint32_t>(val);
    });
    d.Register("kernel32.dll", "InterlockedDecrement", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (!ptr) return 0;
        int32_t val = static_cast<int32_t>(ctx.Memory().ReadU32(ptr)) - 1;
        ctx.Memory().WriteU32(ptr, static_cast<uint32_t>(val));
        return static_cast<uint32_t>(val);
    });
    d.Register("kernel32.dll", "InterlockedExchange", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        uint32_t val = static_cast<uint32_t>(ctx.Arg(1));
        if (!ptr) return 0;
        uint32_t prev = ctx.Memory().ReadU32(ptr);
        ctx.Memory().WriteU32(ptr, val);
        return prev;
    });
    d.Register("kernel32.dll", "InterlockedCompareExchange", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        uint32_t exch = static_cast<uint32_t>(ctx.Arg(1));
        uint32_t comp = static_cast<uint32_t>(ctx.Arg(2));
        if (!ptr) return 0;
        uint32_t prev = ctx.Memory().ReadU32(ptr);
        if (prev == comp) {
            ctx.Memory().WriteU32(ptr, exch);
        }
        return prev;
    });
    d.Register("kernel32.dll", "EncodePointer", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t { return ctx.Arg(0); });
    d.Register("kernel32.dll", "DecodePointer", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t { return ctx.Arg(0); });

    // --- Synchronization & TLS ---
    d.Register("kernel32.dll", "InitializeCriticalSection", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("kernel32.dll", "InitializeCriticalSectionAndSpinCount", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("kernel32.dll", "InitializeCriticalSectionEx", CallingConv::Stdcall, 3, [](HleContext&) -> uint64_t { return 1; });
    d.Register("kernel32.dll", "EnterCriticalSection", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("kernel32.dll", "LeaveCriticalSection", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });
    d.Register("kernel32.dll", "DeleteCriticalSection", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });

    d.Register("kernel32.dll", "TlsAlloc", CallingConv::Stdcall, 0, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().AllocTlsSlot();
    });
    d.Register("kernel32.dll", "TlsFree", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().FreeTlsSlot(static_cast<uint32_t>(ctx.Arg(0))) ? 1 : 0;
    });
    d.Register("kernel32.dll", "TlsGetValue", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().SetLastError(0);
        return ctx.GetEmulator().GetTlsValue(static_cast<uint32_t>(ctx.Arg(0)));
    });
    d.Register("kernel32.dll", "TlsSetValue", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().SetTlsValue(static_cast<uint32_t>(ctx.Arg(0)), ctx.Arg(1)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "FlsAlloc", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().AllocTlsSlot();
    });
    d.Register("kernel32.dll", "FlsFree", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().FreeTlsSlot(static_cast<uint32_t>(ctx.Arg(0))) ? 1 : 0;
    });
    d.Register("kernel32.dll", "FlsGetValue", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().SetLastError(0);
        return ctx.GetEmulator().GetTlsValue(static_cast<uint32_t>(ctx.Arg(0)));
    });
    d.Register("kernel32.dll", "FlsSetValue", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().SetTlsValue(static_cast<uint32_t>(ctx.Arg(0)), ctx.Arg(1)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "CreateMutexA", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Mutex, std::make_shared<SyncMutex>());
    });
    d.Register("kernel32.dll", "CreateMutexW", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Mutex, std::make_shared<SyncMutex>());
    });
    d.Register("kernel32.dll", "CreateEventA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        auto ev = std::make_shared<SyncEvent>();
        ev->manual_reset = ctx.Arg(1) != 0;
        ev->signaled.store(ctx.Arg(2) != 0, std::memory_order_release);
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Event, ev);
    });
    d.Register("kernel32.dll", "CreateEventW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        auto ev = std::make_shared<SyncEvent>();
        ev->manual_reset = ctx.Arg(1) != 0;
        ev->signaled.store(ctx.Arg(2) != 0, std::memory_order_release);
        return ctx.GetEmulator().Handles().Allocate(HandleKind::Event, ev);
    });
    d.Register("kernel32.dll", "SetEvent", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        if (auto ev = ctx.GetEmulator().Handles().Get<SyncEvent>(ctx.Arg(0), HandleKind::Event)) {
            ev->signaled.store(true, std::memory_order_release);
            return 1;
        }
        return 0;
    });
    d.Register("kernel32.dll", "ResetEvent", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        if (auto ev = ctx.GetEmulator().Handles().Get<SyncEvent>(ctx.Arg(0), HandleKind::Event)) {
            ev->signaled.store(false, std::memory_order_release);
            return 1;
        }
        return 0;
    });
    d.Register("kernel32.dll", "PulseEvent", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        if (auto ev = ctx.GetEmulator().Handles().Get<SyncEvent>(ctx.Arg(0), HandleKind::Event)) {
            ev->signaled.store(true, std::memory_order_release);
            return 1;
        }
        return 0;
    });
    d.Register("kernel32.dll", "WaitForSingleObject", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t h = ctx.Arg(0);
        uint32_t timeout_ms = static_cast<uint32_t>(ctx.Arg(1));
        return DoWaitForObjects(ctx, {h}, false, timeout_ms);
    });
    d.Register("kernel32.dll", "WaitForMultipleObjects", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t count = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t p_handles = ctx.Arg(1);
        bool wait_all = ctx.Arg(2) != 0;
        uint32_t timeout_ms = static_cast<uint32_t>(ctx.Arg(3));
        if (count == 0 || !p_handles) return 0xFFFFFFFFULL;
        uint32_t safe_cnt = std::min<uint32_t>(count, 64);
        std::vector<uint64_t> handles;
        handles.reserve(safe_cnt);
        size_t ptr_sz = ctx.Memory().PointerSize();
        for (uint32_t i = 0; i < safe_cnt; ++i) {
            handles.push_back(ctx.Memory().ReadPointer(p_handles + i * ptr_sz));
        }
        return DoWaitForObjects(ctx, handles, wait_all, timeout_ms);
    });

    d.Register("kernel32.dll", "CreateThread", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t start_addr = ctx.Arg(2);
        uint64_t param = ctx.Arg(3);
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(4));
        uint64_t tid_ptr = ctx.Arg(5);
        uint32_t tid = 0;
        auto th = ctx.GetEmulator().CreateGuestThread(start_addr, param, flags, tid);
        if (!th) {
            ctx.GetEmulator().SetLastError(8);
            return 0;
        }
        if (tid_ptr) ctx.Memory().WriteU32(tid_ptr, tid);
        return th->handle;
    });
    d.Register("kernel32.dll", "ExitThread", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t code = static_cast<uint32_t>(ctx.Arg(0));
        if (ctx.GetEmulator().IsOnWorkerThread()) {
            ctx.GetEmulator().ExitCurrentWorker(code);
        } else {
            ctx.GetEmulator().NotifyExitProcess(code);
        }
        return 0;
    });
    d.Register("kernel32.dll", "SuspendThread", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        if (auto th = ctx.GetEmulator().Handles().Get<GuestThread>(ctx.Arg(0), HandleKind::Thread)) {
            uint32_t prev = th->suspended ? 1U : 0U;
            th->suspended = true;
            return prev;
        }
        return 0xFFFFFFFFULL;
    });
    d.Register("kernel32.dll", "ResumeThread", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        if (auto th = ctx.GetEmulator().Handles().Get<GuestThread>(ctx.Arg(0), HandleKind::Thread)) {
            uint32_t prev = th->suspended ? 1U : 0U;
            th->suspended = false;
            return prev;
        }
        return 0xFFFFFFFFULL;
    });
    d.Register("kernel32.dll", "GetExitCodeThread", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        auto th = ctx.GetEmulator().Handles().Get<GuestThread>(ctx.Arg(0), HandleKind::Thread);
        uint64_t pcode = ctx.Arg(1);
        if (!th || !pcode) return 0;
        ctx.Memory().WriteU32(pcode, th->exited ? th->exit_code : 259U /* STILL_ACTIVE */);
        return 1;
    });
    d.Register("kernel32.dll", "TerminateThread", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        if (auto th = ctx.GetEmulator().Handles().Get<GuestThread>(ctx.Arg(0), HandleKind::Thread)) {
            th->exit_code = static_cast<uint32_t>(ctx.Arg(1));
            th->exited = true;
            return 1;
        }
        return 0;
    });
    d.Register("kernel32.dll", "SetThreadPriority", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t { return 1; });
    d.Register("kernel32.dll", "GetThreadPriority", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });

    d.Register("kernel32.dll", "InitializeSListHead", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t ptr = ctx.Arg(0);
        if (ptr) ctx.Memory().ZeroFill(ptr, ctx.Is64Bit() ? 16 : 8);
        return 0;
    });
    d.Register("kernel32.dll", "InterlockedFlushSList", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t { return 0; });

    // --- Codepage & String ---
    d.Register("kernel32.dll", "GetACP", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 932; });
    d.Register("kernel32.dll", "GetOEMCP", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t { return 932; });
    d.Register("kernel32.dll", "IsDBCSLeadByte", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return IsCp932LeadByte(static_cast<uint8_t>(ctx.Arg(0))) ? 1 : 0;
    });
    d.Register("kernel32.dll", "IsDBCSLeadByteEx", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t cp = static_cast<uint32_t>(ctx.Arg(0));
        if (cp == 0 || cp == 1 || cp == 932) {
            return IsCp932LeadByte(static_cast<uint8_t>(ctx.Arg(1))) ? 1 : 0;
        }
        return 0;
    });

    d.Register("kernel32.dll", "GetCPInfo", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t cp = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t ptr = ctx.Arg(1);
        if (!ptr) return 0;
        ctx.Memory().ZeroFill(ptr, 20);
        if (cp == 65001) {
            ctx.Memory().WriteU32(ptr + 0, 4);
            ctx.Memory().WriteU8(ptr + 4, '?');
        } else {
            ctx.Memory().WriteU32(ptr + 0, 2);
            ctx.Memory().WriteU8(ptr + 4, '?');
            uint8_t lead[12] = {0x81, 0x9F, 0xE0, 0xFC, 0, 0};
            ctx.Memory().WriteBytes(ptr + 6, lead, sizeof(lead));
        }
        return 1;
    });

    d.Register("kernel32.dll", "MultiByteToWideChar", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint32_t cp = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t src_ptr = ctx.Arg(2);
        int32_t src_len = ctx.ArgI32(3);
        uint64_t dst_ptr = ctx.Arg(4);
        int32_t dst_len = ctx.ArgI32(5);
        if (!src_ptr) return 0;

        std::string src;
        if (src_len < 0) {
            src = ctx.Memory().ReadCString(src_ptr);
            src.push_back('\0');
        } else {
            src.resize(static_cast<size_t>(src_len));
            ctx.Memory().ReadBytes(src_ptr, src.data(), static_cast<size_t>(src_len));
        }
        std::u16string u16 = MultiByteToUtf16(cp, src);
        if (dst_len == 0) {
            return u16.size();
        }
        size_t copy_n = std::min<size_t>(u16.size(), static_cast<size_t>(dst_len));
        ctx.Memory().WriteBytes(dst_ptr, u16.data(), copy_n * 2);
        return copy_n;
    });

    d.Register("kernel32.dll", "WideCharToMultiByte", CallingConv::Stdcall, 8, [](HleContext& ctx) -> uint64_t {
        uint32_t cp = static_cast<uint32_t>(ctx.Arg(0));
        uint64_t src_ptr = ctx.Arg(2);
        int32_t src_len = ctx.ArgI32(3);
        uint64_t dst_ptr = ctx.Arg(4);
        int32_t dst_len = ctx.ArgI32(5);
        if (!src_ptr) return 0;

        std::u16string src;
        if (src_len < 0) {
            src = ctx.Memory().ReadWString(src_ptr);
            src.push_back(u'\0');
        } else {
            src.resize(static_cast<size_t>(src_len));
            ctx.Memory().ReadBytes(src_ptr, src.data(), static_cast<size_t>(src_len) * 2);
        }
        std::string mb = Utf16ToMultiByte(cp, src);
        if (dst_len == 0) {
            return mb.size();
        }
        size_t copy_n = std::min<size_t>(mb.size(), static_cast<size_t>(dst_len));
        ctx.Memory().WriteBytes(dst_ptr, mb.data(), copy_n);
        return copy_n;
    });

    d.Register("kernel32.dll", "LCMapStringA", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t src_ptr = ctx.Arg(2);
        int32_t src_len = ctx.ArgI32(3);
        uint64_t dst_ptr = ctx.Arg(4);
        int32_t dst_len = ctx.ArgI32(5);
        if (!src_ptr) return 0;
        std::string s = (src_len < 0) ? (ctx.Memory().ReadCString(src_ptr) + '\0') : ([&] {
            std::string t(static_cast<size_t>(src_len), '\0');
            ctx.Memory().ReadBytes(src_ptr, t.data(), static_cast<size_t>(src_len));
            return t;
        }());
        if (flags & 0x0100U) {  // LCMAP_LOWERCASE
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (flags & 0x0200U) {  // LCMAP_UPPERCASE
            for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        if (dst_len == 0) return s.size();
        if (!dst_ptr) return 0;
        size_t n = std::min<size_t>(s.size(), static_cast<size_t>(dst_len));
        ctx.Memory().WriteBytes(dst_ptr, s.data(), n);
        return n;
    });

    d.Register("kernel32.dll", "LCMapStringW", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t src_ptr = ctx.Arg(2);
        int32_t src_len = ctx.ArgI32(3);
        uint64_t dst_ptr = ctx.Arg(4);
        int32_t dst_len = ctx.ArgI32(5);
        if (!src_ptr) return 0;
        std::u16string s = (src_len < 0) ? (ctx.Memory().ReadWString(src_ptr) + u'\0') : ([&] {
            std::u16string t(static_cast<size_t>(src_len), u'\0');
            ctx.Memory().ReadBytes(src_ptr, t.data(), static_cast<size_t>(src_len) * 2);
            return t;
        }());
        if (flags & 0x0100U) {  // LCMAP_LOWERCASE
            for (char16_t& c : s) {
                if (c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c + (u'a' - u'A'));
            }
        } else if (flags & 0x0200U) {  // LCMAP_UPPERCASE
            for (char16_t& c : s) {
                if (c >= u'a' && c <= u'z') c = static_cast<char16_t>(c - (u'a' - u'A'));
            }
        }
        if (dst_len == 0) return s.size();
        if (!dst_ptr) return 0;
        size_t n = std::min<size_t>(s.size(), static_cast<size_t>(dst_len));
        ctx.Memory().WriteBytes(dst_ptr, s.data(), n * 2);
        return n;
    });

    d.Register("kernel32.dll", "LCMapStringEx", CallingConv::Stdcall, 9, [](HleContext& ctx) -> uint64_t {
        uint64_t src_ptr = ctx.Arg(2);
        int32_t src_len = ctx.ArgI32(3);
        uint64_t dst_ptr = ctx.Arg(4);
        int32_t dst_len = ctx.ArgI32(5);
        if (!src_ptr) return 0;
        std::u16string s = (src_len < 0) ? (ctx.Memory().ReadWString(src_ptr) + u'\0') : ([&] {
            std::u16string t(static_cast<size_t>(src_len), u'\0');
            ctx.Memory().ReadBytes(src_ptr, t.data(), static_cast<size_t>(src_len) * 2);
            return t;
        }());
        if (dst_len == 0) return s.size();
        if (!dst_ptr) return 0;
        size_t n = std::min<size_t>(s.size(), static_cast<size_t>(dst_len));
        ctx.Memory().WriteBytes(dst_ptr, s.data(), n * 2);
        return n;
    });

    d.Register("kernel32.dll", "GetStringTypeA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        return HandleGetStringTypeA(ctx);
    });

    d.Register("kernel32.dll", "GetStringTypeExA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        return HandleGetStringTypeA(ctx);
    });

    d.Register("kernel32.dll", "GetStringTypeW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        return HandleGetStringTypeW(ctx, static_cast<uint32_t>(ctx.Arg(0)),
                                    ctx.Arg(1), ctx.ArgI32(2), ctx.Arg(3));
    });

    d.Register("kernel32.dll", "GetStringTypeExW", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        return HandleGetStringTypeW(ctx, static_cast<uint32_t>(ctx.Arg(1)),
                                    ctx.Arg(2), ctx.ArgI32(3), ctx.Arg(4));
    });

    d.Register("kernel32.dll", "lstrlenA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReadCString(ctx.Arg(0)).size();
    });
    d.Register("kernel32.dll", "lstrlenW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        return ctx.Memory().ReadWString(ctx.Arg(0)).size();
    });
    d.Register("kernel32.dll", "lstrcpyA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        ctx.Memory().WriteCString(dst, ctx.Memory().ReadCString(ctx.Arg(1)));
        return dst;
    });
    d.Register("kernel32.dll", "lstrcpyW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(0);
        ctx.Memory().WriteWString(dst, ctx.Memory().ReadWString(ctx.Arg(1)));
        return dst;
    });
    d.Register("kernel32.dll", "OutputDebugStringA", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().Log(LogLevel::Debug, "[OutputDebugStringA] " + Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(0))));
        return 0;
    });
    d.Register("kernel32.dll", "OutputDebugStringW", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        ctx.GetEmulator().Log(LogLevel::Debug, "[OutputDebugStringW] " + Utf16ToUtf8(ctx.Memory().ReadWString(ctx.Arg(0))));
        return 0;
    });

    d.Register("kernel32.dll", "GetConsoleTitleA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(0);
        uint32_t sz = static_cast<uint32_t>(ctx.Arg(1));
        if (buf && sz > 0) ctx.Memory().WriteU8(buf, 0);
        return 0;
    });

    d.Register("kernel32.dll", "GetLocaleInfoA", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t lctype = static_cast<uint32_t>(ctx.Arg(1)) & 0xFFFFU;
        uint64_t dst = ctx.Arg(2);
        int32_t cch = ctx.ArgI32(3);
        std::string val = "0";
        if (lctype == 0x1004U || lctype == 0x000BU) val = "932";  // IDEFAULTANSICODEPAGE / IDEFAULTCODEPAGE
        else if (lctype == 0x000EU) val = ".";                    // SDECIMAL
        else if (lctype == 0x000FU) val = ",";                    // STHOUSAND
        else if (lctype == 0x001DU) val = "yyyy/MM/dd";           // SSHORTDATE
        else if (lctype == 0x0001U) val = "JPN";                  // SABBREVLANGNAME
        uint32_t needed = static_cast<uint32_t>(val.size() + 1);
        if (cch == 0) return needed;
        if (!dst || cch < static_cast<int32_t>(needed)) {
            ctx.GetEmulator().SetLastError(122);  // ERROR_INSUFFICIENT_BUFFER
            return 0;
        }
        ctx.Memory().WriteCString(dst, val);
        return needed;
    });

    d.Register("kernel32.dll", "RaiseException", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t code = static_cast<uint32_t>(ctx.Arg(0));
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t caller = ctx.CallerReturnAddress();
        uint16_t fcw = ctx.Cpu().GetFpuControlWord();
        uint32_t mxcsr = ctx.Cpu().GetMxcsr();

        char key[32];
        std::snprintf(key, sizeof(key), "RAISE_EXC:0x%08X", code);

        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "[RaiseException] code=0x%08X flags=0x%X caller=0x%llX fcw=0x%04X mxcsr=0x%08X",
                      code, flags, static_cast<unsigned long long>(caller), fcw, mxcsr);
        ctx.GetEmulator().LogOnceOrCount(LogLevel::Warn, key, buf);
        return 0;
    });

    d.Register("kernel32.dll", "RtlUnwind", CallingConv::Stdcall, 4, [](HleContext&) -> uint64_t {
        return 0;
    });

    d.Register("kernel32.dll", "VirtualQuery", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t addr = ctx.Arg(0);
        uint64_t buf = ctx.Arg(1);
        uint32_t len = static_cast<uint32_t>(ctx.Arg(2));
        uint32_t mbi_size = ctx.Is64Bit() ? 48U : 28U;
        if (!buf || len < mbi_size) {
            ctx.GetEmulator().SetLastError(87);
            return 0;
        }
        ctx.Memory().ZeroFill(buf, mbi_size);
        uint64_t page = addr & ~0xFFFULL;
        bool mapped = (addr != 0) && ctx.Memory().IsMapped(page, 0x1000);
        uint32_t state = mapped ? 0x1000U : 0x10000U;  // MEM_COMMIT : MEM_FREE
        uint32_t prot = mapped ? 0x40U : 0x01U;       // PAGE_EXECUTE_READWRITE : PAGE_NOACCESS
        uint32_t type = mapped ? 0x20000U : 0U;       // MEM_PRIVATE
        if (ctx.Is64Bit()) {
            ctx.Memory().WriteU64(buf + 0, page);
            ctx.Memory().WriteU64(buf + 8, page);
            ctx.Memory().WriteU32(buf + 16, prot);
            ctx.Memory().WriteU64(buf + 24, 0x10000ULL);
            ctx.Memory().WriteU32(buf + 32, state);
            ctx.Memory().WriteU32(buf + 36, prot);
            ctx.Memory().WriteU32(buf + 40, type);
        } else {
            ctx.Memory().WriteU32(buf + 0, static_cast<uint32_t>(page));
            ctx.Memory().WriteU32(buf + 4, static_cast<uint32_t>(page));
            ctx.Memory().WriteU32(buf + 8, prot);
            ctx.Memory().WriteU32(buf + 12, 0x10000U);
            ctx.Memory().WriteU32(buf + 16, state);
            ctx.Memory().WriteU32(buf + 20, prot);
            ctx.Memory().WriteU32(buf + 24, type);
        }
        return mbi_size;
    });

    d.Register("kernel32.dll", "GetSystemInfo", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t p = ctx.Arg(0);
        if (!p) return 0;
        if (ctx.Is64Bit()) {
            ctx.Memory().ZeroFill(p, 48);
            ctx.Memory().WriteU16(p + 0, 9);                // PROCESSOR_ARCHITECTURE_AMD64
            ctx.Memory().WriteU32(p + 4, 4096);             // dwPageSize
            ctx.Memory().WriteU64(p + 8, 0x00010000ULL);    // lpMinimumApplicationAddress
            ctx.Memory().WriteU64(p + 16, 0x7FFFFFFEFFFFULL);
            ctx.Memory().WriteU64(p + 24, 1ULL);            // dwActiveProcessorMask
            ctx.Memory().WriteU32(p + 32, 1);               // dwNumberOfProcessors
            ctx.Memory().WriteU32(p + 36, 8664);            // dwProcessorType
            ctx.Memory().WriteU32(p + 40, 65536);           // dwAllocationGranularity
            ctx.Memory().WriteU16(p + 44, 6);
        } else {
            ctx.Memory().ZeroFill(p, 36);
            ctx.Memory().WriteU16(p + 0, 0);                // PROCESSOR_ARCHITECTURE_INTEL
            ctx.Memory().WriteU32(p + 4, 4096);             // dwPageSize
            ctx.Memory().WriteU32(p + 8, 0x00010000U);      // lpMinimumApplicationAddress
            ctx.Memory().WriteU32(p + 12, 0x7FFEFFFFU);     // lpMaximumApplicationAddress
            ctx.Memory().WriteU32(p + 16, 1);               // dwActiveProcessorMask
            ctx.Memory().WriteU32(p + 20, 1);               // dwNumberOfProcessors
            ctx.Memory().WriteU32(p + 24, 586);             // dwProcessorType
            ctx.Memory().WriteU32(p + 28, 65536);           // dwAllocationGranularity
            ctx.Memory().WriteU16(p + 32, 6);               // wProcessorLevel
        }
        return 0;
    });

    d.Register("kernel32.dll", "CompareStringA", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t p1 = ctx.Arg(2);
        int32_t c1 = ctx.ArgI32(3);
        uint64_t p2 = ctx.Arg(4);
        int32_t c2 = ctx.ArgI32(5);
        if (!p1 || !p2) return 0;
        auto read_part = [&](uint64_t p, int32_t c) -> std::string {
            if (c < 0) return ctx.Memory().ReadCString(p);
            std::string s(static_cast<size_t>(c), '\0');
            if (c > 0) ctx.Memory().ReadBytes(p, s.data(), static_cast<size_t>(c));
            return s;
        };
        std::string s1 = read_part(p1, c1);
        std::string s2 = read_part(p2, c2);
        if (flags & 0x0001U) {  // NORM_IGNORECASE
            for (char& ch : s1) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            for (char& ch : s2) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        int cmp = s1.compare(s2);
        return (cmp < 0) ? 1ULL : (cmp > 0 ? 3ULL : 2ULL);  // CSTR_LESS_THAN / EQUAL / GREATER_THAN
    });

    d.Register("kernel32.dll", "CompareStringW", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint32_t flags = static_cast<uint32_t>(ctx.Arg(1));
        uint64_t p1 = ctx.Arg(2);
        int32_t c1 = ctx.ArgI32(3);
        uint64_t p2 = ctx.Arg(4);
        int32_t c2 = ctx.ArgI32(5);
        if (!p1 || !p2) return 0;
        auto read_part = [&](uint64_t p, int32_t c) -> std::u16string {
            if (c < 0) return ctx.Memory().ReadWString(p);
            std::u16string s(static_cast<size_t>(c), u'\0');
            if (c > 0) ctx.Memory().ReadBytes(p, s.data(), static_cast<size_t>(c) * 2);
            return s;
        };
        std::u16string s1 = read_part(p1, c1);
        std::u16string s2 = read_part(p2, c2);
        if (flags & 0x0001U) {  // NORM_IGNORECASE
            for (char16_t& ch : s1) {
                if (ch >= u'A' && ch <= u'Z') ch = static_cast<char16_t>(ch + (u'a' - u'A'));
            }
            for (char16_t& ch : s2) {
                if (ch >= u'A' && ch <= u'Z') ch = static_cast<char16_t>(ch + (u'a' - u'A'));
            }
        }
        int cmp = s1.compare(s2);
        return (cmp < 0) ? 1ULL : (cmp > 0 ? 3ULL : 2ULL);
    });

    d.Register("kernel32.dll", "IsBadWritePtr", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t lp = ctx.Arg(0);
        uint64_t ucb = ctx.Arg(1);
        if (ucb == 0) return 0;
        return (lp == 0 || !ctx.Memory().IsMapped(lp, ucb)) ? 1 : 0;
    });
    d.Register("kernel32.dll", "IsBadReadPtr", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t lp = ctx.Arg(0);
        uint64_t ucb = ctx.Arg(1);
        if (ucb == 0) return 0;
        return (lp == 0 || !ctx.Memory().IsMapped(lp, ucb)) ? 1 : 0;
    });
    d.Register("kernel32.dll", "IsBadCodePtr", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t lp = ctx.Arg(0);
        return (lp == 0 || !ctx.Memory().IsMapped(lp, 1)) ? 1 : 0;
    });

    d.Register("kernel32.dll", "GetTimeFormatA", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(4);
        int32_t cch = ctx.ArgI32(5);
        const std::string val = "12:00:00";
        uint32_t needed = static_cast<uint32_t>(val.size() + 1);
        if (cch == 0) return needed;
        if (!dst || cch < static_cast<int32_t>(needed)) return 0;
        ctx.Memory().WriteCString(dst, val);
        return needed;
    });

    d.Register("kernel32.dll", "GetDateFormatA", CallingConv::Stdcall, 6, [](HleContext& ctx) -> uint64_t {
        uint64_t dst = ctx.Arg(4);
        int32_t cch = ctx.ArgI32(5);
        const std::string val = "2026/12/14";
        uint32_t needed = static_cast<uint32_t>(val.size() + 1);
        if (cch == 0) return needed;
        if (!dst || cch < static_cast<int32_t>(needed)) return 0;
        ctx.Memory().WriteCString(dst, val);
        return needed;
    });

    d.Register("kernel32.dll", "SetEnvironmentVariableA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t lpName = ctx.Arg(0);
        uint64_t lpValue = ctx.Arg(1);
        if (!lpName) {
            ctx.GetEmulator().SetLastError(87);
            return 0;
        }
        std::string key = Cp932ToUtf8(ctx.Memory().ReadCString(lpName));
        for (char& ch : key) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        auto st = GetK32State(ctx.GetEmulator());
        if (!lpValue) {
            st->env_vars.erase(key);
        } else {
            st->env_vars[key] = ctx.Memory().ReadCString(lpValue);
        }
        return 1;
    });

    d.Register("kernel32.dll", "SetEnvironmentVariableW", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t lpName = ctx.Arg(0);
        uint64_t lpValue = ctx.Arg(1);
        if (!lpName) {
            ctx.GetEmulator().SetLastError(87);
            return 0;
        }
        std::string key = Utf16ToUtf8(ctx.Memory().ReadWString(lpName));
        for (char& ch : key) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        auto st = GetK32State(ctx.GetEmulator());
        if (!lpValue) {
            st->env_vars.erase(key);
        } else {
            st->env_vars[key] = Utf8ToCp932(Utf16ToUtf8(ctx.Memory().ReadWString(lpValue)));
        }
        return 1;
    });

    d.Register("kernel32.dll", "GetEnvironmentVariableA", CallingConv::Stdcall, 3, [](HleContext& ctx) -> uint64_t {
        uint64_t lpName = ctx.Arg(0);
        uint64_t lpBuffer = ctx.Arg(1);
        uint32_t nSize = static_cast<uint32_t>(ctx.Arg(2));
        if (!lpName) {
            ctx.GetEmulator().SetLastError(203);
            return 0;
        }
        std::string key = Cp932ToUtf8(ctx.Memory().ReadCString(lpName));
        for (char& ch : key) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        auto st = GetK32State(ctx.GetEmulator());
        auto it = st->env_vars.find(key);
        if (it == st->env_vars.end()) {
            ctx.GetEmulator().SetLastError(203);  // ERROR_ENVVAR_NOT_FOUND
            return 0;
        }
        uint32_t needed = static_cast<uint32_t>(it->second.size() + 1);
        if (nSize < needed || !lpBuffer) {
            return needed;
        }
        ctx.Memory().WriteCString(lpBuffer, it->second);
        ctx.GetEmulator().SetLastError(0);
        return static_cast<uint64_t>(it->second.size());
    });

    // --- Locale / Resource / Console / Process APIs (th12.exe compatibility) ---
    d.Register("kernel32.dll", "GetUserDefaultLCID", CallingConv::Stdcall, 0, [](HleContext&) -> uint64_t {
        return 0x0411U;  // Japanese (Japan)
    });

    d.Register("kernel32.dll", "SetConsoleCtrlHandler", CallingConv::Stdcall, 2, [](HleContext&) -> uint64_t {
        return 1;  // TRUE
    });

    d.Register("kernel32.dll", "CreateProcessA", CallingConv::Stdcall, 10, [](HleContext& ctx) -> uint64_t {
        uint64_t lpProcessInformation = ctx.Arg(9);
        if (lpProcessInformation) {
            ctx.Memory().ZeroFill(lpProcessInformation, ctx.Is64Bit() ? 24 : 16);
        }
        ctx.GetEmulator().SetLastError(2);  // ERROR_FILE_NOT_FOUND
        return 0;
    });

    d.Register("kernel32.dll", "GetExitCodeProcess", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t lpExitCode = ctx.Arg(1);
        if (lpExitCode) {
            ctx.Memory().WriteU32(lpExitCode, 0);
        }
        return 1;
    });

    auto find_pe_resource = [](const MemoryManager& mem, uint64_t base,
                               uint64_t type_arg, uint64_t name_arg, bool wide,
                               uint64_t& out_data_va, uint32_t& out_size) -> bool {
        out_data_va = 0;
        out_size = 0;
        if (!base) return false;
        if (mem.ReadU16(base) != 0x5A4DU) return false;  // 'MZ'
        uint32_t e_lfanew = mem.ReadU32(base + 0x3C);
        uint64_t nt = base + e_lfanew;
        if (mem.ReadU32(nt) != 0x00004550U) return false;  // 'PE\0\0'
        uint64_t opt = nt + 24;
        uint16_t magic = mem.ReadU16(opt);
        uint64_t dd_off = (magic == 0x20BU) ? (opt + 112) : (opt + 96);
        uint32_t rsrc_rva = mem.ReadU32(dd_off + 2 * 8);
        uint32_t rsrc_sz = mem.ReadU32(dd_off + 2 * 8 + 4);
        if (rsrc_rva == 0 || rsrc_sz == 0) return false;
        uint64_t rsrc_base = base + rsrc_rva;

        auto match_entry = [&](uint64_t dir_addr, uint64_t target, bool is_str_target,
                               uint64_t& out_offset, bool& out_is_dir) -> bool {
            uint16_t num_named = mem.ReadU16(dir_addr + 12);
            uint16_t num_id = mem.ReadU16(dir_addr + 14);
            uint32_t total = static_cast<uint32_t>(num_named) + num_id;
            std::u16string target_w;
            if (is_str_target) {
                target_w = wide ? mem.ReadWString(target, 256) : Utf8ToUtf16(Cp932ToUtf8(mem.ReadCString(target, 256)));
            }
            for (uint32_t i = 0; i < total; ++i) {
                uint64_t ent = dir_addr + 16 + static_cast<uint64_t>(i) * 8;
                uint32_t name_field = mem.ReadU32(ent + 0);
                uint32_t data_field = mem.ReadU32(ent + 4);
                bool entry_is_str = (name_field & 0x80000000U) != 0;
                bool matched = false;
                if (target == 0) {
                    matched = true;  // First entry wildcard (e.g., language)
                } else if (is_str_target && entry_is_str) {
                    uint64_t saddr = rsrc_base + (name_field & 0x7FFFFFFFU);
                    uint16_t slen = mem.ReadU16(saddr);
                    std::u16string entry_w;
                    entry_w.reserve(slen);
                    for (uint16_t k = 0; k < slen; ++k) {
                        entry_w.push_back(static_cast<char16_t>(mem.ReadU16(saddr + 2 + k * 2)));
                    }
                    if (entry_w.size() == target_w.size()) {
                        matched = true;
                        for (size_t k = 0; k < entry_w.size(); ++k) {
                            char16_t a = entry_w[k];
                            char16_t b = target_w[k];
                            if (a >= 'a' && a <= 'z') a -= 32;
                            if (b >= 'a' && b <= 'z') b -= 32;
                            if (a != b) { matched = false; break; }
                        }
                    }
                } else if (!is_str_target && !entry_is_str) {
                    matched = (name_field == static_cast<uint32_t>(target));
                }
                if (matched) {
                    out_is_dir = (data_field & 0x80000000U) != 0;
                    out_offset = data_field & 0x7FFFFFFFU;
                    return true;
                }
            }
            return false;
        };

        uint64_t off1 = 0, off2 = 0, off3 = 0;
        bool dir1 = false, dir2 = false, dir3 = false;
        if (!match_entry(rsrc_base, type_arg, (type_arg >> 16) != 0, off1, dir1) || !dir1) return false;
        if (!match_entry(rsrc_base + off1, name_arg, (name_arg >> 16) != 0, off2, dir2) || !dir2) return false;
        if (!match_entry(rsrc_base + off2, 0, false, off3, dir3) || dir3) return false;
        uint64_t data_entry = rsrc_base + off3;
        uint32_t data_rva = mem.ReadU32(data_entry + 0);
        uint32_t data_sz = mem.ReadU32(data_entry + 4);
        if (data_rva == 0) return false;
        out_data_va = base + data_rva;
        out_size = data_sz;
        return true;
    };

    auto register_find_resource = [&](const char* name, bool wide) {
        d.Register("kernel32.dll", name, CallingConv::Stdcall, 3,
                   [find_pe_resource, wide](HleContext& ctx) -> uint64_t {
            uint64_t hmod = ctx.Arg(0);
            uint64_t lpName = ctx.Arg(1);
            uint64_t lpType = ctx.Arg(2);
            uint64_t base = (hmod == 0) ? ctx.GetEmulator().ImageBase() : hmod;
            uint64_t data_va = 0;
            uint32_t data_sz = 0;
            if (!find_pe_resource(ctx.Memory(), base, lpType, lpName, wide, data_va, data_sz)) {
                ctx.GetEmulator().SetLastError(1813);  // ERROR_RESOURCE_TYPE_NOT_FOUND
                return 0;
            }
            uint64_t hrsrc = ctx.Memory().AllocateHeap(16, true);
            ctx.Memory().WriteU64(hrsrc + 0, data_va);
            ctx.Memory().WriteU32(hrsrc + 8, data_sz);
            return hrsrc;
        });
    };
    register_find_resource("FindResourceA", false);
    register_find_resource("FindResourceW", true);

    d.Register("kernel32.dll", "LoadResource", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t hResInfo = ctx.Arg(1);
        return hResInfo;
    });

    d.Register("kernel32.dll", "LockResource", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint64_t hResData = ctx.Arg(0);
        if (!hResData) return 0;
        return ctx.Memory().ReadU64(hResData + 0);
    });

    d.Register("kernel32.dll", "FreeResource", CallingConv::Stdcall, 1, [](HleContext&) -> uint64_t {
        return 0;
    });

    d.Register("kernel32.dll", "SizeofResource", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t hResInfo = ctx.Arg(1);
        if (!hResInfo) return 0;
        return ctx.Memory().ReadU32(hResInfo + 8);
    });

    d.Register("kernel32.dll", "FormatMessageA", CallingConv::Stdcall, 7, [](HleContext& ctx) -> uint64_t {
        uint32_t dwFlags = static_cast<uint32_t>(ctx.Arg(0));
        uint32_t dwMessageId = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t lpBuffer = ctx.Arg(4);
        uint32_t nSize = static_cast<uint32_t>(ctx.Arg(5));
        if (!lpBuffer) return 0;
        char msg[64];
        std::snprintf(msg, sizeof(msg), "Error 0x%08X", dwMessageId);
        size_t len = std::strlen(msg);
        if ((dwFlags & 0x00000100U) != 0) {  // FORMAT_MESSAGE_ALLOCATE_BUFFER
            uint64_t buf = ctx.Memory().AllocateHeap(len + 1, true);
            ctx.Memory().WriteCString(buf, msg);
            ctx.Memory().WritePointer(lpBuffer, buf);
            return len;
        }
        if (nSize == 0) return 0;
        std::string trimmed(msg, std::min<size_t>(len, nSize - 1));
        ctx.Memory().WriteCString(lpBuffer, trimmed);
        return trimmed.size();
    });

    d.Register("kernel32.dll", "IsValidCodePage", CallingConv::Stdcall, 1, [](HleContext& ctx) -> uint64_t {
        uint32_t cp = static_cast<uint32_t>(ctx.Arg(0));
        return (cp == 932 || cp == 1252 || cp == 65001 || cp == 20127 || cp == 437) ? 1 : 0;
    });

    d.Register("kernel32.dll", "FatalAppExitA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        std::string msg = Cp932ToUtf8(ctx.Memory().ReadCString(ctx.Arg(1), 512));
        ctx.GetEmulator().Log(LogLevel::Error, "[FATAL] FatalAppExitA: " + msg);
        ctx.GetEmulator().NotifyExitProcess(1);
        return 0;
    });

    d.Register("kernel32.dll", "EnumSystemLocalesA", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint64_t cb = ctx.Arg(0);
        if (!cb) return 0;
        const char* locales[2] = {"00000411", "00000409"};
        for (const char* loc : locales) {
            uint64_t buf = ctx.Memory().AllocateHeap(16, true);
            ctx.Memory().WriteCString(buf, loc);
            uint64_t keep = ctx.CallGuestFunction(cb, {buf});
            ctx.Memory().FreeHeap(buf);
            if (!keep) break;
        }
        return 1;
    });

    d.Register("kernel32.dll", "IsValidLocale", CallingConv::Stdcall, 2, [](HleContext& ctx) -> uint64_t {
        uint32_t lcid = static_cast<uint32_t>(ctx.Arg(0));
        return (lcid == 0x0411U || lcid == 0x0409U || lcid == 0x0400U || lcid == 0x0800U || lcid == 0x007FU) ? 1 : 0;
    });

    d.Register("kernel32.dll", "GetLocaleInfoW", CallingConv::Stdcall, 4, [](HleContext& ctx) -> uint64_t {
        uint32_t lcid = static_cast<uint32_t>(ctx.Arg(0));
        uint32_t lctype = static_cast<uint32_t>(ctx.Arg(1)) & 0x0FFFFFFFU;
        uint64_t lpLCData = ctx.Arg(2);
        int32_t cchData = ctx.ArgI32(3);
        const bool is_jp = ((lcid & 0x3FFU) == 0x11U) || lcid == 0x0400U || lcid == 0x0800U;
        std::u16string val;
        switch (lctype) {
            case 0x00001004: val = is_jp ? u"932" : u"1252"; break;          // LOCALE_IDEFAULTANSICODEPAGE
            case 0x0000000B: val = is_jp ? u"932" : u"437"; break;           // LOCALE_IDEFAULTCODEPAGE
            case 0x00000059: val = is_jp ? u"ja" : u"en"; break;             // LOCALE_SISO639LANGNAME
            case 0x0000005A: val = is_jp ? u"JP" : u"US"; break;             // LOCALE_SISO3166CTRYNAME
            case 0x00000002: val = is_jp ? u"Japanese (Japan)" : u"English (United States)"; break;
            case 0x00001001: val = is_jp ? u"Japanese" : u"English"; break;
            case 0x00001002: val = is_jp ? u"Japan" : u"United States"; break;
            default: val = is_jp ? u"JP" : u"US"; break;
        }
        uint32_t needed = static_cast<uint32_t>(val.size() + 1);
        if (cchData == 0) return needed;
        if (!lpLCData || cchData < static_cast<int32_t>(needed)) return 0;
        ctx.Memory().WriteWString(lpLCData, val);
        return needed;
    });

    d.Register("kernel32.dll", "WriteConsoleA", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(1);
        uint32_t chars = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t written_ptr = ctx.Arg(3);
        if (buf && chars > 0) {
            std::string bytes(chars, '\0');
            ctx.Memory().ReadBytes(buf, bytes.data(), chars);
            ctx.GetEmulator().EmitConsoleOutput(Cp932ToUtf8(bytes));
        }
        if (written_ptr) ctx.Memory().WriteU32(written_ptr, chars);
        return 1;
    });

    d.Register("kernel32.dll", "WriteConsoleW", CallingConv::Stdcall, 5, [](HleContext& ctx) -> uint64_t {
        uint64_t buf = ctx.Arg(1);
        uint32_t chars = static_cast<uint32_t>(ctx.Arg(2));
        uint64_t written_ptr = ctx.Arg(3);
        if (buf && chars > 0) {
            std::u16string wbuf(chars, u'\0');
            ctx.Memory().ReadBytes(buf, wbuf.data(), static_cast<size_t>(chars) * 2);
            ctx.GetEmulator().EmitConsoleOutput(Utf16ToUtf8(wbuf));
        }
        if (written_ptr) ctx.Memory().WriteU32(written_ptr, chars);
        return 1;
    });
}

}  // namespace aetherwin::hle
