#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace aetherwin {

struct VfsFindEntry {
    std::string filename_utf8;
    bool is_directory = false;
    uint64_t size = 0;
};

class VirtualFileSystem {
public:
    void SetGameRoot(const std::filesystem::path& host_dir);
    const std::filesystem::path& GameRoot() const noexcept { return game_root_; }

    std::string GetCurrentDirectoryWin32() const { return current_dir_win32_; }
    bool SetCurrentDirectoryWin32(const std::string& win32_path_utf8);

    // Resolve a Windows path (UTF-8) to a sandboxed host path.
    // Returns empty path if traversal escapes sandbox.
    std::filesystem::path ResolvePath(const std::string& win32_path_utf8, bool for_creation = false);
    std::filesystem::path ResolveCp932Path(const std::string& win32_path_cp932, bool for_creation = false);

    void InvalidateCache();

private:
    std::filesystem::path ResolveCaseInsensitive(const std::filesystem::path& base,
                                                 const std::vector<std::string>& segments,
                                                 bool for_creation);

    std::filesystem::path game_root_;
    std::string current_dir_win32_ = "C:\\Game";
    std::vector<std::string> current_rel_segments_;
    std::unordered_map<std::string, std::filesystem::path> path_cache_;
};

}  // namespace aetherwin
