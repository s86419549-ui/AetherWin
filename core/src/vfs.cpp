#include "aetherwin/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "aetherwin/cp932.hpp"

namespace aetherwin {

namespace {

std::filesystem::path Utf8ToFsPath(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return std::filesystem::path(u8);
}

std::string FsFilenameToUtf8(const std::filesystem::path& p) {
    std::u8string u8 = p.filename().u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string ToLowerUtf8Ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::vector<std::string> SplitPathSegments(const std::string& raw, bool& is_absolute) {
    std::string s = raw;
    std::replace(s.begin(), s.end(), '/', '\\');
    is_absolute = false;

    // Handle C:\ or \Game\ or \\?\C:\ etc.
    if (s.rfind("\\\\?\\", 0) == 0) {
        s = s.substr(4);
    }
    if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
        is_absolute = true;
        s = s.substr(2);
    } else if (!s.empty() && s[0] == '\\') {
        is_absolute = true;
    }

    std::vector<std::string> segs;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, '\\')) {
        if (item.empty() || item == ".") {
            continue;
        }
        segs.push_back(item);
    }

    // If path starts with C:\Game\..., strip leading "Game" since game_root_ IS C:\Game
    if (is_absolute && !segs.empty() && ToLowerUtf8Ascii(segs[0]) == "game") {
        segs.erase(segs.begin());
    }
    return segs;
}

}  // namespace

void VirtualFileSystem::SetGameRoot(const std::filesystem::path& host_dir) {
    std::error_code ec;
    game_root_ = std::filesystem::weakly_canonical(host_dir, ec);
    if (ec) {
        game_root_ = host_dir;
    }
    current_dir_win32_ = "C:\\Game";
    current_rel_segments_.clear();
    path_cache_.clear();
}

void VirtualFileSystem::InvalidateCache() {
    path_cache_.clear();
}

bool VirtualFileSystem::SetCurrentDirectoryWin32(const std::string& win32_path_utf8) {
    std::filesystem::path host = ResolvePath(win32_path_utf8, false);
    if (host.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(host, ec)) {
        return false;
    }

    bool is_abs = false;
    auto segs = SplitPathSegments(win32_path_utf8, is_abs);
    std::vector<std::string> resolved = is_abs ? std::vector<std::string>{} : current_rel_segments_;
    for (const auto& s : segs) {
        if (s == "..") {
            if (resolved.empty()) {
                return false;
            }
            resolved.pop_back();
        } else {
            resolved.push_back(s);
        }
    }
    current_rel_segments_ = resolved;
    current_dir_win32_ = "C:\\Game";
    for (const auto& s : current_rel_segments_) {
        current_dir_win32_ += "\\" + s;
    }
    return true;
}

std::filesystem::path VirtualFileSystem::ResolveCp932Path(const std::string& win32_path_cp932, bool for_creation) {
    return ResolvePath(Cp932ToUtf8(win32_path_cp932), for_creation);
}

std::filesystem::path VirtualFileSystem::ResolvePath(const std::string& win32_path_utf8, bool for_creation) {
    if (game_root_.empty() || win32_path_utf8.empty()) {
        return {};
    }

    bool is_abs = false;
    std::vector<std::string> raw_segs = SplitPathSegments(win32_path_utf8, is_abs);
    std::vector<std::string> norm_segs = is_abs ? std::vector<std::string>{} : current_rel_segments_;

    for (const auto& seg : raw_segs) {
        if (seg == "..") {
            if (norm_segs.empty()) {
                // Path traversal outside sandbox rejected
                return {};
            }
            norm_segs.pop_back();
        } else {
            norm_segs.push_back(seg);
        }
    }

    std::string cache_key;
    for (const auto& s : norm_segs) {
        cache_key += "/" + ToLowerUtf8Ascii(s);
    }
    if (!for_creation) {
        auto it = path_cache_.find(cache_key);
        if (it != path_cache_.end()) {
            std::error_code ec;
            if (std::filesystem::exists(it->second, ec)) {
                return it->second;
            }
            path_cache_.erase(it);
        }
    }

    std::filesystem::path resolved = ResolveCaseInsensitive(game_root_, norm_segs, for_creation);
    if (!resolved.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(resolved, ec)) {
            path_cache_[cache_key] = resolved;
        }
    }
    return resolved;
}

std::filesystem::path VirtualFileSystem::ResolveCaseInsensitive(
    const std::filesystem::path& base, const std::vector<std::string>& segments, bool for_creation) {
    std::filesystem::path cur = base;
    for (size_t i = 0; i < segments.size(); ++i) {
        const std::string& seg = segments[i];
        std::filesystem::path direct = cur / Utf8ToFsPath(seg);
        std::error_code ec;
        if (std::filesystem::exists(direct, ec)) {
            cur = direct;
            continue;
        }

        // Case-insensitive directory scan
        bool matched = false;
        if (std::filesystem::is_directory(cur, ec)) {
            std::string target_lower = ToLowerUtf8Ascii(seg);
            for (const auto& entry : std::filesystem::directory_iterator(cur, ec)) {
                std::string name_utf8 = FsFilenameToUtf8(entry.path());
                if (ToLowerUtf8Ascii(name_utf8) == target_lower) {
                    cur = entry.path();
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            if (for_creation && i == segments.size() - 1) {
                cur = direct;
            } else {
                // Still return candidate path on last segment for creation or nonexistent lookup
                cur = direct;
                for (size_t j = i + 1; j < segments.size(); ++j) {
                    cur /= Utf8ToFsPath(segments[j]);
                }
                return cur;
            }
        }
    }
    return cur;
}

}  // namespace aetherwin
