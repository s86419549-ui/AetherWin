#import "IOSJITAllocator.h"

#include <TargetConditionals.h>
#include <arm/arch.h>
#include <cstring>
#include <mach/arm/thread_status.h>
#include <mach/mach.h>
#include <mutex>
#include <signal.h>
#include <sys/ucontext.h>
#include <unistd.h>

#if __has_include(<mach/vm_map.h>)
#include <mach/vm_map.h>
#else
extern "C" {
kern_return_t vm_remap(vm_map_t target_task,
                       vm_address_t *target_address,
                       vm_size_t size,
                       vm_address_t mask,
                       int flags,
                       vm_map_t src_task,
                       vm_address_t src_address,
                       boolean_t copy,
                       vm_prot_t *cur_protection,
                       vm_prot_t *max_protection,
                       vm_inherit_t inheritance);
kern_return_t vm_protect(vm_map_t target_task,
                         vm_address_t address,
                         vm_size_t size,
                         boolean_t set_maximum,
                         vm_prot_t new_protection);
kern_return_t vm_deallocate(vm_map_t target_task,
                            vm_address_t address,
                            vm_size_t size);
}
#endif

extern "C" int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);

namespace {

constexpr size_t kTXMJITPoolSize = 32ULL * 1024ULL * 1024ULL;
constexpr unsigned int kCSOpsStatus = 0;
constexpr unsigned int kCSDebuggedFlag = 0x10000000U;

volatile sig_atomic_t g_inJIT26Probe = 0;
volatile sig_atomic_t g_jit26Trapped = 0;

void jit26SigtrapHandler(int sig, siginfo_t *info, void *ucontextVoid) {
    (void)sig;
    (void)info;
    if (!g_inJIT26Probe || ucontextVoid == nullptr) {
        return;
    }
    g_jit26Trapped = 1;
#if defined(__aarch64__)
    auto *uctx = static_cast<ucontext_t *>(ucontextVoid);
    if (uctx->uc_mcontext != nullptr) {
        uctx->uc_mcontext->__ss.__x[0] = 0;
#if defined(__DARWIN_OPAQUE_ARM_THREAD_STATE64) && __DARWIN_OPAQUE_ARM_THREAD_STATE64
        uintptr_t pc = reinterpret_cast<uintptr_t>(arm_thread_state64_get_pc(uctx->uc_mcontext->__ss));
        arm_thread_state64_set_pc_fptr(uctx->uc_mcontext->__ss, reinterpret_cast<void *>(pc + 4));
#else
        uctx->uc_mcontext->__ss.__pc += 4;
#endif
    }
#endif
}

#if defined(__aarch64__)
__attribute__((naked, noinline, used))
void *JIT26PrepareRegion(void *address, size_t length) {
    __asm__ __volatile__(
        "mov x16, #1\n\t"
        "brk #0xf00d\n\t"
        "ret\n\t"
    );
}

__attribute__((naked, noinline, used))
void JIT26Detach(void) {
    __asm__ __volatile__(
        "mov x16, #0\n\t"
        "brk #0xf00d\n\t"
        "ret\n\t"
    );
}
#else
void *JIT26PrepareRegion(void *address, size_t length) {
    (void)address;
    (void)length;
    return nullptr;
}

void JIT26Detach(void) {}
#endif

template <typename Fn>
auto InvokeWithSigtrapGuard(Fn &&fn, bool &didTrap) -> decltype(fn()) {
    struct sigaction sa{};
    struct sigaction oldSa{};
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = jit26SigtrapHandler;

    g_jit26Trapped = 0;
    const bool installed = (sigaction(SIGTRAP, &sa, &oldSa) == 0);
    g_inJIT26Probe = 1;
    auto result = fn();
    g_inJIT26Probe = 0;
    didTrap = (g_jit26Trapped != 0);
    if (installed) {
        sigaction(SIGTRAP, &oldSa, nullptr);
    }
    return result;
}

void DetachWithSigtrapGuard(void) {
    bool didTrap = false;
    InvokeWithSigtrapGuard([]() -> int {
        JIT26Detach();
        return 0;
    }, didTrap);
    (void)didTrap;
}

} // namespace

@interface IOSJITAllocator () {
    std::mutex _mutex;
    void *_rxBase;
    void *_rwBase;
    size_t _poolSize;
    BOOL _poolPrepared;
    NSString *_statusSummary;
}
@end

@implementation IOSJITAllocator

+ (instancetype)sharedAllocator {
    static IOSJITAllocator *instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [[IOSJITAllocator alloc] init];
    });
    return instance;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _rxBase = nullptr;
        _rwBase = nullptr;
        _poolSize = 0;
        _poolPrepared = NO;
        _statusSummary = @"未初期化";
    }
    return self;
}

- (BOOL)isCSDebugged {
    uint32_t flags = 0;
    if (csops(getpid(), kCSOpsStatus, &flags, sizeof(flags)) == 0) {
        return (flags & kCSDebuggedFlag) != 0;
    }
    return NO;
}

- (BOOL)isPoolPrepared {
    std::lock_guard<std::mutex> lock(_mutex);
    return _poolPrepared;
}

- (nullable void *)rxBase {
    std::lock_guard<std::mutex> lock(_mutex);
    return _rxBase;
}

- (nullable void *)rwBase {
    std::lock_guard<std::mutex> lock(_mutex);
    return _rwBase;
}

- (size_t)poolSize {
    std::lock_guard<std::mutex> lock(_mutex);
    return _poolSize;
}

- (NSString *)statusSummary {
    std::lock_guard<std::mutex> lock(_mutex);
    return _statusSummary;
}

- (BOOL)preparePoolIfNeeded {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_poolPrepared) {
        return YES;
    }

    if (![self isCSDebugged]) {
        _statusSummary = @"JIT 未有効（CS_DEBUGGED なし）";
        return NO;
    }

#if !(defined(__APPLE__) && TARGET_OS_IOS && defined(__aarch64__))
    _statusSummary = @"非 iOS ARM64 環境";
    return NO;
#else
    bool trapped = false;
    void *rx = InvokeWithSigtrapGuard([&]() {
        return JIT26PrepareRegion(nullptr, kTXMJITPoolSize);
    }, trapped);

    if (trapped || rx == nullptr) {
        _statusSummary = @"CS_DEBUGGED 検出済・StikDebug universal.js 未接続";
        return NO;
    }

    vm_address_t rwAddr = 0;
    vm_prot_t curProt = VM_PROT_NONE;
    vm_prot_t maxProt = VM_PROT_NONE;
    kern_return_t kr = vm_remap(
        mach_task_self(),
        &rwAddr,
        static_cast<vm_size_t>(kTXMJITPoolSize),
        0,
        VM_FLAGS_ANYWHERE,
        mach_task_self(),
        reinterpret_cast<vm_address_t>(rx),
        FALSE,
        &curProt,
        &maxProt,
        VM_INHERIT_NONE
    );

    if (kr != KERN_SUCCESS || rwAddr == 0) {
        DetachWithSigtrapGuard();
        _statusSummary = [NSString stringWithFormat:@"vm_remap 失敗 (kr=%d)", kr];
        return NO;
    }

    kr = vm_protect(
        mach_task_self(),
        rwAddr,
        static_cast<vm_size_t>(kTXMJITPoolSize),
        FALSE,
        VM_PROT_READ | VM_PROT_WRITE
    );
    if (kr != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rwAddr, static_cast<vm_size_t>(kTXMJITPoolSize));
        DetachWithSigtrapGuard();
        _statusSummary = [NSString stringWithFormat:@"vm_protect RW 失敗 (kr=%d)", kr];
        return NO;
    }

    DetachWithSigtrapGuard();

    // Confirm RW writeability and, if RX allows read, shared physical backing.
    volatile uint32_t *rwProbe = reinterpret_cast<volatile uint32_t *>(rwAddr);
    constexpr uint32_t kProbeMagic = 0xD503201FU; // ARM64 NOP encoding
    *rwProbe = kProbeMagic;
    __asm__ __volatile__("dsb ish" ::: "memory");
    if ((curProt & VM_PROT_READ) != 0) {
        volatile uint32_t *rxProbe = reinterpret_cast<volatile uint32_t *>(rx);
        const bool aliasOK = (*rxProbe == kProbeMagic);
        if (!aliasOK) {
            *rwProbe = 0;
            vm_deallocate(mach_task_self(), rwAddr, static_cast<vm_size_t>(kTXMJITPoolSize));
            _statusSummary = @"TXM Split-W^X エイリアス検証失敗";
            return NO;
        }
    }
    *rwProbe = 0;

    _rxBase = rx;
    _rwBase = reinterpret_cast<void *>(rwAddr);
    _poolSize = kTXMJITPoolSize;
    _poolPrepared = YES;
    _statusSummary = @"TXM Split-W^X 32MB 準備完了";
    return YES;
#endif
}

@end
