#include "aetherwin/cp932.hpp"

#include <algorithm>
#include <iterator>

#include "cp932_table.inl"

namespace aetherwin {

namespace {

uint16_t LookupDbcs(uint16_t code) noexcept {
    const auto* begin = std::begin(kCp932DbcsToUnicode);
    const auto* end = std::end(kCp932DbcsToUnicode);
    auto it = std::lower_bound(begin, end, code,
                               [](const Cp932Pair& pair, uint16_t target) {
                                   return pair.cp932 < target;
                               });
    if (it != end && it->cp932 == code) {
        return it->unicode;
    }
    return 0xFFFD;
}

uint16_t LookupUnicodeToCp932(uint16_t ch) noexcept {
    const auto* begin = std::begin(kUnicodeToCp932);
    const auto* end = std::end(kUnicodeToCp932);
    auto it = std::lower_bound(begin, end, ch,
                               [](const UnicodeCp932Pair& pair, uint16_t target) {
                                   return pair.unicode < target;
                               });
    if (it != end && it->unicode == ch) {
        return it->cp932;
    }
    return 0;
}

}  // namespace

bool IsCp932LeadByte(uint8_t byte) noexcept {
    return (byte >= 0x81 && byte <= 0x9F) || (byte >= 0xE0 && byte <= 0xFC);
}

std::u16string Cp932ToUtf16(std::string_view cp932) {
    std::u16string out;
    out.reserve(cp932.size());
    for (size_t i = 0; i < cp932.size(); ++i) {
        uint8_t b = static_cast<uint8_t>(cp932[i]);
        if (IsCp932LeadByte(b) && (i + 1) < cp932.size()) {
            uint8_t trail = static_cast<uint8_t>(cp932[i + 1]);
            const bool valid_trail = (trail >= 0x40 && trail <= 0x7E) || (trail >= 0x80 && trail <= 0xFC);
            if (valid_trail) {
                uint16_t code = static_cast<uint16_t>((b << 8) | trail);
                uint16_t u = LookupDbcs(code);
                out.push_back(static_cast<char16_t>(u));
                ++i;
                continue;
            }
        }
        uint16_t sb = kCp932SingleByte[b];
        if (sb != 0 || b == 0) {
            out.push_back(static_cast<char16_t>(sb));
        } else {
            out.push_back(u'\uFFFD');
        }
    }
    return out;
}

std::string Utf16ToCp932(std::u16string_view utf16) {
    std::string out;
    out.reserve(utf16.size() * 2);
    for (size_t i = 0; i < utf16.size(); ++i) {
        uint16_t ch = static_cast<uint16_t>(utf16[i]);
        if (ch == 0) {
            out.push_back('\0');
            continue;
        }
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
            continue;
        }
        // Skip surrogate pair low half as replacement
        if (ch >= 0xD800 && ch <= 0xDBFF && (i + 1) < utf16.size()) {
            uint16_t low = static_cast<uint16_t>(utf16[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                out.push_back('?');
                ++i;
                continue;
            }
        }
        uint16_t code = LookupUnicodeToCp932(ch);
        if (code == 0) {
            out.push_back('?');
        } else if (code <= 0xFF) {
            out.push_back(static_cast<char>(code & 0xFF));
        } else {
            out.push_back(static_cast<char>((code >> 8) & 0xFF));
            out.push_back(static_cast<char>(code & 0xFF));
        }
    }
    return out;
}

std::u16string Utf8ToUtf16(std::string_view utf8) {
    std::u16string out;
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size()) {
        uint8_t b0 = static_cast<uint8_t>(utf8[i]);
        uint32_t cp = 0xFFFD;
        if (b0 < 0x80) {
            cp = b0;
            ++i;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            if ((b1 & 0xC0) == 0x80) {
                cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
                i += 2;
            } else {
                ++i;
            }
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
                i += 3;
            } else {
                ++i;
            }
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
            uint8_t b3 = static_cast<uint8_t>(utf8[i + 3]);
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                cp = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
                i += 4;
            } else {
                ++i;
            }
        } else {
            ++i;
        }

        if (cp <= 0xFFFF) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

std::string Utf16ToUtf8(std::u16string_view utf16) {
    std::string out;
    out.reserve(utf16.size() * 3);
    for (size_t i = 0; i < utf16.size(); ++i) {
        uint32_t cp = static_cast<uint16_t>(utf16[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && (i + 1) < utf16.size()) {
            uint32_t low = static_cast<uint16_t>(utf16[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                ++i;
            }
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::string Cp932ToUtf8(std::string_view cp932) {
    return Utf16ToUtf8(Cp932ToUtf16(cp932));
}

std::string Utf8ToCp932(std::string_view utf8) {
    return Utf16ToCp932(Utf8ToUtf16(utf8));
}

std::u16string MultiByteToUtf16(uint32_t code_page, std::string_view bytes) {
    if (code_page == 65001) {
        return Utf8ToUtf16(bytes);
    }
    // CP_ACP(0), CP_OEMCP(1), CP_THREAD_ACP(3), 932 -> CP932
    return Cp932ToUtf16(bytes);
}

std::string MultiByteToUtf8(uint32_t code_page, std::string_view bytes) {
    if (code_page == 65001) {
        return std::string(bytes);
    }
    return Cp932ToUtf8(bytes);
}

std::string Utf16ToMultiByte(uint32_t code_page, std::u16string_view utf16) {
    if (code_page == 65001) {
        return Utf16ToUtf8(utf16);
    }
    return Utf16ToCp932(utf16);
}

}  // namespace aetherwin
