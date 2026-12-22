#import "AetherWinBridge.h"

#import "../Utilities/IOSJITAllocator.h"
#import "../Backends/AVAudioBackend.h"
#import "../Backends/CoreTextRasterizer.h"
#import "../Backends/IOSInputBackend.h"
#import "../Backends/MetalRenderBackend.h"

#include <TargetConditionals.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <execinfo.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <limits.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/pe_loader.hpp"
#include <unicorn/unicorn.h>

namespace {

std::mutex g_log_fd_mutex;
int g_latest_log_fd = -1;
int g_session_log_fd = -1;
constexpr size_t kMaxRecentLogLines = 200;
std::deque<std::string> g_recent_log_lines;
bool g_crash_handlers_installed = false;
struct sigaction g_prev_sigsegv {};
struct sigaction g_prev_sigbus {};
struct sigaction g_prev_sigabrt {};
struct sigaction g_prev_sigill {};
NSUncaughtExceptionHandler *g_prev_exception_handler = nullptr;

void WriteAllFd(int fd, const char *data, size_t len) {
    if (fd < 0 || !data || len == 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t written = write(fd, data + off, len - off);
        if (written <= 0) break;
        off += static_cast<size_t>(written);
    }
}

void AppendLineToActiveFdsLocked(const char *line, size_t len, bool force_sync) {
    if (!line || len == 0) return;
    const bool needs_nl = (line[len - 1] != '\n');
    auto write_target = [&](int fd) {
        if (fd < 0) return;
        WriteAllFd(fd, line, len);
        if (needs_nl) WriteAllFd(fd, "\n", 1);
        if (force_sync) fsync(fd);
    };
    write_target(g_session_log_fd);
    write_target(g_latest_log_fd);
}

void AppendFormattedLog(const std::string& line, bool force_sync) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_now {};
    localtime_r(&tt, &tm_now);
    char prefix[32];
    std::snprintf(prefix, sizeof(prefix), "[%02d:%02d:%02d] ",
                  tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    std::string full = std::string(prefix) + line;
    std::lock_guard<std::mutex> lock(g_log_fd_mutex);
    if (g_recent_log_lines.size() >= kMaxRecentLogLines) {
        g_recent_log_lines.pop_front();
    }
    g_recent_log_lines.push_back(full);
    AppendLineToActiveFdsLocked(full.data(), full.size(), force_sync);
}

void ClearRecentLogs() {
    std::lock_guard<std::mutex> lock(g_log_fd_mutex);
    g_recent_log_lines.clear();
}

uint64_t QueryProcessFootprintBytes() {
    task_vm_info_data_t vm_info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm_info), &count) == KERN_SUCCESS) {
        return static_cast<uint64_t>(vm_info.phys_footprint);
    }
    return 0;
}

void SyncActiveFds() {
    std::lock_guard<std::mutex> lock(g_log_fd_mutex);
    if (g_session_log_fd >= 0) fsync(g_session_log_fd);
    if (g_latest_log_fd >= 0) fsync(g_latest_log_fd);
}

const char *SignalName(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV";
        case SIGBUS: return "SIGBUS";
        case SIGABRT: return "SIGABRT";
        case SIGILL: return "SIGILL";
        default: return "UNKNOWN";
    }
}

void FormatHexU64AsyncSafe(uintptr_t val, char *out, size_t out_sz) {
    if (out_sz < 4) return;
    static const char kHex[] = "0123456789abcdef";
    char tmp[24];
    int pos = 0;
    if (val == 0) {
        tmp[pos++] = '0';
    } else {
        while (val > 0 && pos < 16) {
            tmp[pos++] = kHex[val & 0xFU];
            val >>= 4;
        }
    }
    size_t idx = 0;
    out[idx++] = '0';
    out[idx++] = 'x';
    while (pos > 0 && idx + 1 < out_sz) {
        out[idx++] = tmp[--pos];
    }
    out[idx] = '\0';
}

void AetherWinSignalHandler(int sig, siginfo_t *info, void * /*uap*/) {
    char hex_addr[24];
    FormatHexU64AsyncSafe(info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0, hex_addr, sizeof(hex_addr));

    char header[192];
    const char *sname = SignalName(sig);
    size_t pos = 0;
    auto push_str = [&](const char *s) {
        while (*s && pos + 1 < sizeof(header)) {
            header[pos++] = *s++;
        }
    };
    push_str("\n=== [CRASH] Fatal signal ");
    push_str(sname);
    push_str(" addr=");
    push_str(hex_addr);
    push_str(" ===\n");
    header[pos] = '\0';

    void *frames[64];
    int frame_count = backtrace(frames, 64);

    if (g_session_log_fd >= 0) {
        WriteAllFd(g_session_log_fd, header, pos);
        if (frame_count > 0) backtrace_symbols_fd(frames, frame_count, g_session_log_fd);
        fsync(g_session_log_fd);
    }
    if (g_latest_log_fd >= 0) {
        WriteAllFd(g_latest_log_fd, header, pos);
        if (frame_count > 0) backtrace_symbols_fd(frames, frame_count, g_latest_log_fd);
        fsync(g_latest_log_fd);
    }

    // Restore default handler and re-raise so standard termination occurs cleanly.
    struct sigaction sa_dfl {};
    sa_dfl.sa_handler = SIG_DFL;
    sigemptyset(&sa_dfl.sa_mask);
    sigaction(sig, &sa_dfl, nullptr);
    raise(sig);
}

void AetherWinExceptionHandler(NSException *exception) {
    NSString *msg = [NSString stringWithFormat:@"[CRASH] Uncaught NSException: %@ (%@)\nCallStack:\n%@",
                     exception.name ?: @"Unknown",
                     exception.reason ?: @"",
                     [[exception callStackSymbols] componentsJoinedByString:@"\n"]];
    if (msg) {
        AppendFormattedLog([msg UTF8String], true);
    }
    if (g_prev_exception_handler) {
        g_prev_exception_handler(exception);
    }
}

}  // namespace

@interface AetherWinRunner () {
    std::unique_ptr<aetherwin::Emulator> _emu;
    std::unique_ptr<aetherwin::MetalRenderBackend> _renderBackend;
    std::unique_ptr<aetherwin::AVAudioBackend> _audioBackend;
    std::unique_ptr<aetherwin::CoreTextRasterizer> _textRasterizer;
    std::unique_ptr<aetherwin::IOSInputBackend> _inputBackend;
    std::thread _emuThread;
    std::atomic<bool> _running;
    std::atomic<bool> _paused;
    std::atomic<double> _fps;
    NSString *_archName;
}
@end

@implementation AetherWinRunner

- (instancetype)init {
    self = [super init];
    if (self) {
        _emu = std::make_unique<aetherwin::Emulator>();
        _renderBackend = std::make_unique<aetherwin::MetalRenderBackend>();
        _audioBackend = std::make_unique<aetherwin::AVAudioBackend>();
        _textRasterizer = std::make_unique<aetherwin::CoreTextRasterizer>();
        _inputBackend = std::make_unique<aetherwin::IOSInputBackend>();
        _emu->SetBackends(_renderBackend.get(), _audioBackend.get(), _inputBackend.get());
        _emu->SetTextRasterizer(_textRasterizer.get());
        _running.store(false);
        _paused.store(false);
        _fps.store(0.0);
        _archName = @"Unknown";

        __weak AetherWinRunner *weakSelf = self;
        (void)weakSelf;
        _inputBackend->SetLogCallback([](const std::string& msg) {
            std::string formatted = std::string("[INFO] ") + msg;
            AppendFormattedLog(formatted, false);
        });
        _emu->SetLogCallback([](aetherwin::LogLevel lvl, const std::string& msg) {
            const char *tag = (lvl == aetherwin::LogLevel::Error) ? "[ERR]" :
                              (lvl == aetherwin::LogLevel::Warn) ? "[WARN]" : "[INFO]";
            std::string formatted = std::string(tag) + " " + msg;
            bool is_d3d_dump = (msg.rfind("[D3D][DUMP]", 0) == 0);
            bool sync_now = (lvl != aetherwin::LogLevel::Info) ||
                            msg.rfind("[BOOT]", 0) == 0 ||
                            msg.rfind("[EXIT]", 0) == 0;
            if (is_d3d_dump) {
                sync_now = (msg.find("=== FRAME CAPTURE") != std::string::npos) ||
                           (msg.find("Manual 1-frame capture") != std::string::npos);
            }
            AppendFormattedLog(formatted, sync_now);
        });
        _emu->SetConsoleOutputCallback([](const std::string& text) {
            AppendFormattedLog("[STDOUT] " + text, false);
        });
        _emu->SetRuntimeStatsCallback([]() -> aetherwin::RuntimeStats {
            aetherwin::RuntimeStats st{};
            st.rss_bytes = QueryProcessFootprintBytes();
#if defined(__APPLE__) && TARGET_OS_IOS
            uint64_t used = 0, total = 0, flushes = 0;
            uc_ios_get_jit_stats(&used, &total, &flushes);
            st.jit_used_bytes = used;
            st.jit_total_bytes = total;
            st.jit_flushes = flushes;
#endif
            return st;
        });
    }
    return self;
}

- (void)dealloc {
    [self stop];
}

- (double)currentFPS {
    return _fps.load();
}

- (NSString *)architectureName {
    return _archName;
}

- (BOOL)loadExecutableAtPath:(NSString *)exePath error:(NSError **)error {
    [self stop];
    ClearRecentLogs();
    aetherwin::EmulatorConfig cfg;
#if defined(__APPLE__) && TARGET_OS_IOS
    IOSJITAllocator *allocator = [IOSJITAllocator sharedAllocator];
    if ([allocator preparePoolIfNeeded] && allocator.isPoolPrepared) {
        uc_ios_set_jit_pool(allocator.rxBase, allocator.rwBase, allocator.poolSize);
    }
    NSString *jitSummary = [allocator statusSummary];
    if (jitSummary) {
        cfg.jit_status = [jitSummary UTF8String];
    }
#else
    cfg.jit_status = "Desktop/Host";
#endif
    _emu->Configure(cfg);
    std::string err;
    std::filesystem::path p([exePath UTF8String]);
    if (!_emu->LoadExecutable(p, err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"com.aetherwin"
                                         code:1
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:err.c_str()]}];
        }
        return NO;
    }
    _archName = (_emu->Architecture() == aetherwin::Arch::X86_64) ? @"x86_64 (64-bit)" : @"x86 (32-bit)";
    return YES;
}

- (void)attachMetalView:(MTKView *)mtkView {
    if (_renderBackend) {
        _renderBackend->AttachMTKView(mtkView);
    }
}

- (void)start {
    if (_running.load()) {
        _paused.store(false);
        return;
    }
    _running.store(true);
    _paused.store(false);
    _emuThread = std::thread([self]() {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        mach_timebase_info_data_t tb{};
        mach_timebase_info(&tb);
        auto ns_to_mach = [&](uint64_t ns) -> uint64_t {
            if (tb.numer == 0) return ns;
            return (ns * tb.denom) / tb.numer;
        };

        using clock = std::chrono::steady_clock;
        constexpr auto kTargetFrame = std::chrono::microseconds(16667);
        auto fps_window_start = clock::now();
        auto next_deadline = fps_window_start;
        int frame_counter = 0;

        while (_running.load() && !_emu->HasExited() && !_emu->HasFaulted()) {
            if (_paused.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                next_deadline = clock::now();
                fps_window_start = next_deadline;
                frame_counter = 0;
                continue;
            }
            @autoreleasepool {
                _emu->RunFrame();
            }
            ++frame_counter;
            next_deadline += kTargetFrame;
            auto now = clock::now();
            auto win_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_window_start).count();
            if (win_ms >= 500) {
                _fps.store(static_cast<double>(frame_counter) * 1000.0 / static_cast<double>(win_ms));
                frame_counter = 0;
                fps_window_start = now;
            }
            if (now < next_deadline) {
                auto wait_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(next_deadline - now).count();
                if (wait_ns > 0) {
                    mach_wait_until(mach_absolute_time() + ns_to_mach(static_cast<uint64_t>(wait_ns)));
                }
            } else if (now - next_deadline > kTargetFrame) {
                next_deadline = now;
            }
        }
        if (_emu->HasExited() && self.onProcessExited) {
            uint32_t code = _emu->ExitCode();
            dispatch_async(dispatch_get_main_queue(), ^{
                if (self.onProcessExited) self.onProcessExited(code);
            });
        }
        _running.store(false);
    });
}

- (void)pause {
    _paused.store(true);
    if (_inputBackend) _inputBackend->ReleaseAll();
}

- (void)stop {
    _running.store(false);
    if (_inputBackend) _inputBackend->ReleaseAll();
    if (_emu) _emu->Stop();
    if (_emuThread.joinable()) _emuThread.join();
    if (_audioBackend) _audioBackend->Shutdown();
    SyncActiveFds();
}

- (void)applyInputProfileJSON:(NSString *)jsonString {
    if (_inputBackend && jsonString) {
        _inputBackend->ApplyProfileJSON([jsonString UTF8String]);
    }
}

- (void)sendVirtualKey:(uint8_t)dikCode pressed:(BOOL)pressed {
    if (_inputBackend) _inputBackend->SetVirtualKey(dikCode, pressed);
}

- (void)sendTouchDeltaX:(float)dx deltaY:(float)dy {
    if (_inputBackend) _inputBackend->AddTouchDelta(dx, dy);
}

- (void)sendVirtualMouseButton:(uint32_t)buttonIndex pressed:(BOOL)pressed {
    if (_inputBackend) _inputBackend->SetVirtualMouseButton(buttonIndex, pressed);
}

- (void)sendVirtualGamepadButton:(uint32_t)xinputMask pressed:(BOOL)pressed {
    if (_inputBackend) _inputBackend->SetVirtualGamepadButton(xinputMask, pressed);
}

- (void)sendVirtualGamepadLeftStickX:(float)x y:(float)y {
    if (_inputBackend) _inputBackend->SetVirtualGamepadLeftStick(x, y);
}

- (void)releaseAllInputs {
    if (_inputBackend) _inputBackend->ReleaseAll();
}

- (void)requestD3DFrameDump {
    if (_emu) _emu->RequestD3DFrameDump();
}

- (NSArray<NSString *> *)recentLogLines {
    std::lock_guard<std::mutex> lock(g_log_fd_mutex);
    NSMutableArray<NSString *> *arr = [NSMutableArray arrayWithCapacity:g_recent_log_lines.size()];
    for (const auto& s : g_recent_log_lines) {
        NSString *ns = [NSString stringWithUTF8String:s.c_str()];
        if (ns) [arr addObject:ns];
    }
    return arr;
}

+ (BOOL)isJITEnabled {
    return [[IOSJITAllocator sharedAllocator] isCSDebugged];
}

+ (BOOL)isJITPoolPrepared {
    return [[IOSJITAllocator sharedAllocator] isPoolPrepared];
}

+ (BOOL)prepareJITPool {
    return [[IOSJITAllocator sharedAllocator] preparePoolIfNeeded];
}

+ (NSString *)jitStatusDetail {
    return [[IOSJITAllocator sharedAllocator] statusSummary];
}

+ (int32_t)currentProcessID {
    return static_cast<int32_t>(getpid());
}

+ (void)installCrashHandlersWithLatestLogPath:(NSString *)latestLogPath {
    {
        std::lock_guard<std::mutex> lock(g_log_fd_mutex);
        if (latestLogPath && g_latest_log_fd < 0) {
            g_latest_log_fd = open([latestLogPath UTF8String], O_WRONLY | O_CREAT | O_APPEND, 0644);
        }
        if (g_crash_handlers_installed) return;
        g_crash_handlers_installed = true;
    }

    g_prev_exception_handler = NSGetUncaughtExceptionHandler();
    NSSetUncaughtExceptionHandler(&AetherWinExceptionHandler);

    struct sigaction sa {};
    sa.sa_sigaction = &AetherWinSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigaction(SIGSEGV, &sa, &g_prev_sigsegv);
    sigaction(SIGBUS, &sa, &g_prev_sigbus);
    sigaction(SIGABRT, &sa, &g_prev_sigabrt);
    sigaction(SIGILL, &sa, &g_prev_sigill);
}

+ (void)setActiveSessionLogPath:(nullable NSString *)sessionLogPath latestLogPath:(NSString *)latestLogPath {
    std::lock_guard<std::mutex> lock(g_log_fd_mutex);
    if (g_session_log_fd >= 0) {
        fsync(g_session_log_fd);
        close(g_session_log_fd);
        g_session_log_fd = -1;
    }
    if (g_latest_log_fd >= 0) {
        fsync(g_latest_log_fd);
        close(g_latest_log_fd);
        g_latest_log_fd = -1;
    }
    if (latestLogPath && [latestLogPath length] > 0) {
        g_latest_log_fd = open([latestLogPath UTF8String], O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (sessionLogPath && [sessionLogPath length] > 0) {
        g_session_log_fd = open([sessionLogPath UTF8String], O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
}

+ (void)appendLogLineToActiveFiles:(NSString *)line {
    if (!line) return;
    AppendFormattedLog([line UTF8String], true);
}

+ (nullable NSString *)detectPEArchitectureAtPath:(NSString *)exePath {
    std::ifstream ifs([exePath UTF8String], std::ios::binary);
    if (!ifs.is_open()) return nil;
    std::vector<uint8_t> hdr(4096);
    ifs.read(reinterpret_cast<char*>(hdr.data()), hdr.size());
    hdr.resize(static_cast<size_t>(ifs.gcount()));
    aetherwin::Arch arch = aetherwin::Arch::X86_32;
    std::string err;
    if (!aetherwin::PeLoader::DetectArchitecture(hdr, arch, err)) return nil;
    return (arch == aetherwin::Arch::X86_64) ? @"PE32+ (64-bit)" : @"PE32 (32-bit)";
}

+ (NSArray<NSString *> *)connectedControllerNames {
    auto names = aetherwin::IOSInputBackend::ConnectedControllerNames();
    NSMutableArray<NSString *> *arr = [NSMutableArray arrayWithCapacity:names.size()];
    for (const auto& n : names) {
        [arr addObject:[NSString stringWithUTF8String:n.c_str()]];
    }
    return arr;
}

+ (BOOL)isPhysicalKeyboardConnected {
    return aetherwin::IOSInputBackend::IsPhysicalKeyboardConnected();
}

+ (BOOL)isPhysicalMouseConnected {
    return aetherwin::IOSInputBackend::IsPhysicalMouseConnected();
}

@end
