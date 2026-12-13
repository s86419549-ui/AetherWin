#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace aetherwin {

enum class Arch : uint8_t {
    X86_32,
    X86_64,
};

enum class CallingConv : uint8_t {
    Stdcall,
    Cdecl,
    Thiscall,
    Win64,
};

enum class LogLevel : uint8_t {
    Debug,
    Info,
    Warn,
    Error,
};

using LogCallback = std::function<void(LogLevel, const std::string&)>;
using ConsoleOutputCallback = std::function<void(const std::string&)>;

constexpr uint64_t kPageSize = 0x1000;

constexpr uint64_t AlignDown(uint64_t value, uint64_t alignment = kPageSize) noexcept {
    return value & ~(alignment - 1);
}

constexpr uint64_t AlignUp(uint64_t value, uint64_t alignment = kPageSize) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}

namespace layout32 {
constexpr uint64_t kStackBase = 0x00100000ULL;
constexpr uint64_t kStackSize = 0x00200000ULL;  // 2 MB
constexpr uint64_t kStackInitialEsp = 0x002FF000ULL;
constexpr uint64_t kStackLimit = kStackBase;

constexpr uint64_t kHeapBase = 0x10000000ULL;
constexpr uint64_t kHeapLimit = 0x70000000ULL;

constexpr uint64_t kComBase = 0x7E000000ULL;
constexpr uint64_t kComSize = 0x01000000ULL;  // 16 MB

constexpr uint64_t kTebPebBase = 0x7EFD0000ULL;
constexpr uint64_t kTebPebSize = 0x00030000ULL;  // 192 KB
constexpr uint64_t kGdtAddr = 0x7EFD0000ULL;
constexpr uint64_t kTebAddr = 0x7EFDD000ULL;
constexpr uint64_t kPebAddr = 0x7EFDE000ULL;

constexpr uint64_t kStubBase = 0x7F000000ULL;
constexpr uint64_t kStubSize = 0x00100000ULL;  // 1 MB

constexpr uint64_t kReturnSentinel = 0x7FF00000ULL;
constexpr uint64_t kReturnSentinelSize = 0x1000ULL;
}  // namespace layout32

namespace layout64 {
constexpr uint64_t kStackBase = 0x0000000000800000ULL;
constexpr uint64_t kStackSize = 0x0000000000400000ULL;  // 4 MB
constexpr uint64_t kStackTop = 0x0000000000BFF000ULL;
constexpr uint64_t kStackInitialRsp = kStackTop - 0x28ULL;
constexpr uint64_t kStackLimit = kStackBase;

constexpr uint64_t kHeapBase = 0x0000000200000000ULL;
constexpr uint64_t kHeapLimit = 0x0000001000000000ULL;

constexpr uint64_t kTebPebBase = 0x00007FF000000000ULL;
constexpr uint64_t kTebPebSize = 0x0000000000030000ULL;  // 192 KB
constexpr uint64_t kTebAddr = 0x00007FF000000000ULL;
constexpr uint64_t kPebAddr = 0x00007FF000010000ULL;

constexpr uint64_t kComBase = 0x00007FF100000000ULL;
constexpr uint64_t kComSize = 0x0000000001000000ULL;  // 16 MB

constexpr uint64_t kStubBase = 0x00007FFF00000000ULL;
constexpr uint64_t kStubSize = 0x0000000000100000ULL;  // 1 MB

constexpr uint64_t kReturnSentinel = 0x00007FFFFFF00000ULL;
constexpr uint64_t kReturnSentinelSize = 0x1000ULL;
}  // namespace layout64

constexpr uint64_t kStubStride = 8;

}  // namespace aetherwin
