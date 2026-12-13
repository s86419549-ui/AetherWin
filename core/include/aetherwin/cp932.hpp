#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace aetherwin {

bool IsCp932LeadByte(uint8_t byte) noexcept;

std::u16string Cp932ToUtf16(std::string_view cp932);
std::string Utf16ToCp932(std::u16string_view utf16);

std::string Cp932ToUtf8(std::string_view cp932);
std::string Utf8ToCp932(std::string_view utf8);

std::u16string Utf8ToUtf16(std::string_view utf8);
std::string Utf16ToUtf8(std::u16string_view utf16);

std::string MultiByteToUtf8(uint32_t code_page, std::string_view bytes);
std::u16string MultiByteToUtf16(uint32_t code_page, std::string_view bytes);
std::string Utf16ToMultiByte(uint32_t code_page, std::u16string_view utf16);

}  // namespace aetherwin
