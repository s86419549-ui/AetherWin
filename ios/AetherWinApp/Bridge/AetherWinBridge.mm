#import "AetherWinBridge.h"

#import "../Utilities/IOSJITAllocator.h"
#import "../Backends/AVAudioBackend.h"
#import "../Backends/IOSInputBackend.h"
#import "../Backends/MetalRenderBackend.h"

#include <TargetConditionals.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/pe_loader.hpp"
#include <unicorn/unicorn.h>

@interface AetherWinRunner () {
    std::unique_ptr<aetherwin::Emulator> _emu;
    std::unique_ptr<aetherwin::MetalRenderBackend> _renderBackend;
    std::unique_ptr<aetherwin::AVAudioBackend> _audioBackend;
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
        _inputBackend = std::make_unique<aetherwin::IOSInputBackend>();
        _emu->SetBackends(_renderBackend.get(), _audioBackend.get(), _inputBackend.get());
        _running.store(false);
        _paused.store(false);
        _fps.store(0.0);
        _archName = @"Unknown";

        __weak AetherWinRunner *weakSelf = self;
        _emu->SetLogCallback([weakSelf](aetherwin::LogLevel lvl, const std::string& msg) {
            AetherWinRunner *strongSelf = weakSelf;
            if (!strongSelf || !strongSelf.onLogMessage) return;
            const char *tag = (lvl == aetherwin::LogLevel::Error) ? "[ERR]" :
                              (lvl == aetherwin::LogLevel::Warn) ? "[WARN]" : "[INFO]";
            NSString *line = [NSString stringWithFormat:@"%s %s", tag, msg.c_str()];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (strongSelf.onLogMessage) strongSelf.onLogMessage(line);
            });
        });
        _emu->SetConsoleOutputCallback([weakSelf](const std::string& text) {
            AetherWinRunner *strongSelf = weakSelf;
            if (!strongSelf || !strongSelf.onLogMessage) return;
            NSString *line = [NSString stringWithUTF8String:text.c_str()];
            if (!line) return;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (strongSelf.onLogMessage) strongSelf.onLogMessage(line);
            });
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
#if defined(__APPLE__) && TARGET_OS_IOS
    IOSJITAllocator *allocator = [IOSJITAllocator sharedAllocator];
    if ([allocator preparePoolIfNeeded] && allocator.isPoolPrepared) {
        uc_ios_set_jit_pool(allocator.rxBase, allocator.rwBase, allocator.poolSize);
    }
#endif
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
        using clock = std::chrono::steady_clock;
        auto fps_window_start = clock::now();
        int frame_counter = 0;
        const auto target_frame = std::chrono::microseconds(16667);

        while (_running.load() && !_emu->HasExited() && !_emu->HasFaulted()) {
            if (_paused.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            auto t0 = clock::now();
            _emu->RunFrame();
            ++frame_counter;
            auto now = clock::now();
            auto win_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_window_start).count();
            if (win_ms >= 500) {
                _fps.store(static_cast<double>(frame_counter) * 1000.0 / static_cast<double>(win_ms));
                frame_counter = 0;
                fps_window_start = now;
            }
            auto elapsed = now - t0;
            if (elapsed < target_frame) {
                std::this_thread::sleep_for(target_frame - elapsed);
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
}

- (void)stop {
    _running.store(false);
    if (_emu) _emu->Stop();
    if (_emuThread.joinable()) _emuThread.join();
    if (_audioBackend) _audioBackend->Shutdown();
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
