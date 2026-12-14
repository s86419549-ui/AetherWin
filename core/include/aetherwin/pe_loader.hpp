#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "aetherwin/hle/dispatcher.hpp"
#include "aetherwin/memory_manager.hpp"
#include "aetherwin/types.hpp"

namespace aetherwin {

struct LoadedImage {
    Arch arch = Arch::X86_32;
    uint64_t image_base = 0;
    uint64_t image_size = 0;
    uint64_t entry_point = 0;
    uint32_t subsystem = 0;
    std::vector<std::string> unimplemented_imports;
    std::string error_message;
};

class PeLoader {
public:
    static bool DetectArchitecture(const std::vector<uint8_t>& file_bytes, Arch& out_arch, std::string& out_error);
    static bool Load(const std::vector<uint8_t>& file_bytes, MemoryManager& memory,
                     HleDispatcher& dispatcher, LoadedImage& out_image);
};

}  // namespace aetherwin
