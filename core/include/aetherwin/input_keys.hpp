#pragma once

#include <array>
#include <cstdint>

namespace aetherwin {

// DirectInput8 DIK_* scan codes (subset covering all common keys)
namespace dik {
constexpr uint8_t ESCAPE = 0x01;
constexpr uint8_t KEY_1 = 0x02;
constexpr uint8_t KEY_2 = 0x03;
constexpr uint8_t KEY_3 = 0x04;
constexpr uint8_t KEY_4 = 0x05;
constexpr uint8_t KEY_5 = 0x06;
constexpr uint8_t KEY_6 = 0x07;
constexpr uint8_t KEY_7 = 0x08;
constexpr uint8_t KEY_8 = 0x09;
constexpr uint8_t KEY_9 = 0x0A;
constexpr uint8_t KEY_0 = 0x0B;
constexpr uint8_t BACK = 0x0E;
constexpr uint8_t TAB = 0x0F;
constexpr uint8_t Q = 0x10;
constexpr uint8_t W = 0x11;
constexpr uint8_t E = 0x12;
constexpr uint8_t R = 0x13;
constexpr uint8_t T = 0x14;
constexpr uint8_t Y = 0x15;
constexpr uint8_t U = 0x16;
constexpr uint8_t I = 0x17;
constexpr uint8_t O = 0x18;
constexpr uint8_t P = 0x19;
constexpr uint8_t RETURN = 0x1C;
constexpr uint8_t LCONTROL = 0x1D;
constexpr uint8_t A = 0x1E;
constexpr uint8_t S = 0x1F;
constexpr uint8_t D = 0x20;
constexpr uint8_t F = 0x21;
constexpr uint8_t G = 0x22;
constexpr uint8_t H = 0x23;
constexpr uint8_t J = 0x24;
constexpr uint8_t K = 0x25;
constexpr uint8_t L = 0x26;
constexpr uint8_t LSHIFT = 0x2A;
constexpr uint8_t Z = 0x2C;
constexpr uint8_t X = 0x2D;
constexpr uint8_t C = 0x2E;
constexpr uint8_t V = 0x2F;
constexpr uint8_t B = 0x30;
constexpr uint8_t N = 0x31;
constexpr uint8_t M = 0x32;
constexpr uint8_t RSHIFT = 0x36;
constexpr uint8_t LALT = 0x38;
constexpr uint8_t SPACE = 0x39;
constexpr uint8_t F1 = 0x3B;
constexpr uint8_t F2 = 0x3C;
constexpr uint8_t F3 = 0x3D;
constexpr uint8_t F4 = 0x3E;
constexpr uint8_t F5 = 0x3F;
constexpr uint8_t F6 = 0x40;
constexpr uint8_t F7 = 0x41;
constexpr uint8_t F8 = 0x42;
constexpr uint8_t F9 = 0x43;
constexpr uint8_t F10 = 0x44;
constexpr uint8_t RCONTROL = 0x9D;
constexpr uint8_t RALT = 0xB8;
constexpr uint8_t HOME = 0xC7;
constexpr uint8_t UP = 0xC8;
constexpr uint8_t PRIOR = 0xC9;
constexpr uint8_t LEFT = 0xCB;
constexpr uint8_t RIGHT = 0xCD;
constexpr uint8_t END = 0xCF;
constexpr uint8_t DOWN = 0xD0;
constexpr uint8_t NEXT = 0xD1;
constexpr uint8_t INSERT = 0xD2;
constexpr uint8_t DEL = 0xD3;
}  // namespace dik

inline uint8_t DikToVk(uint8_t d) noexcept {
    switch (d) {
        case dik::ESCAPE: return 0x1B;
        case dik::KEY_1: return '1';
        case dik::KEY_2: return '2';
        case dik::KEY_3: return '3';
        case dik::KEY_4: return '4';
        case dik::KEY_5: return '5';
        case dik::KEY_6: return '6';
        case dik::KEY_7: return '7';
        case dik::KEY_8: return '8';
        case dik::KEY_9: return '9';
        case dik::KEY_0: return '0';
        case dik::BACK: return 0x08;
        case dik::TAB: return 0x09;
        case dik::Q: return 'Q';
        case dik::W: return 'W';
        case dik::E: return 'E';
        case dik::R: return 'R';
        case dik::T: return 'T';
        case dik::Y: return 'Y';
        case dik::U: return 'U';
        case dik::I: return 'I';
        case dik::O: return 'O';
        case dik::P: return 'P';
        case dik::RETURN: return 0x0D;
        case dik::LCONTROL: return 0x11;  // VK_CONTROL
        case dik::RCONTROL: return 0xA3;
        case dik::A: return 'A';
        case dik::S: return 'S';
        case dik::D: return 'D';
        case dik::F: return 'F';
        case dik::G: return 'G';
        case dik::H: return 'H';
        case dik::J: return 'J';
        case dik::K: return 'K';
        case dik::L: return 'L';
        case dik::LSHIFT: return 0x10;    // VK_SHIFT
        case dik::RSHIFT: return 0xA1;
        case dik::Z: return 'Z';
        case dik::X: return 'X';
        case dik::C: return 'C';
        case dik::V: return 'V';
        case dik::B: return 'B';
        case dik::N: return 'N';
        case dik::M: return 'M';
        case dik::LALT: return 0x12;      // VK_MENU
        case dik::RALT: return 0xA5;
        case dik::SPACE: return 0x20;
        case dik::F1: return 0x70;
        case dik::F2: return 0x71;
        case dik::F3: return 0x72;
        case dik::F4: return 0x73;
        case dik::F5: return 0x74;
        case dik::F6: return 0x75;
        case dik::F7: return 0x76;
        case dik::F8: return 0x77;
        case dik::F9: return 0x78;
        case dik::F10: return 0x79;
        case dik::HOME: return 0x24;
        case dik::UP: return 0x26;        // VK_UP
        case dik::PRIOR: return 0x21;
        case dik::LEFT: return 0x25;      // VK_LEFT
        case dik::RIGHT: return 0x27;     // VK_RIGHT
        case dik::END: return 0x23;
        case dik::DOWN: return 0x28;      // VK_DOWN
        case dik::NEXT: return 0x22;
        case dik::INSERT: return 0x2D;
        case dik::DEL: return 0x2E;
        default: return 0;
    }
}

inline uint8_t VkToDik(uint32_t vk) noexcept {
    switch (vk) {
        case 0x1B: return dik::ESCAPE;
        case 0x08: return dik::BACK;
        case 0x09: return dik::TAB;
        case 0x0D: return dik::RETURN;
        case 0x10:
        case 0xA0: return dik::LSHIFT;
        case 0xA1: return dik::RSHIFT;
        case 0x11:
        case 0xA2: return dik::LCONTROL;
        case 0xA3: return dik::RCONTROL;
        case 0x12:
        case 0xA4: return dik::LALT;
        case 0xA5: return dik::RALT;
        case 0x20: return dik::SPACE;
        case 0x25: return dik::LEFT;
        case 0x26: return dik::UP;
        case 0x27: return dik::RIGHT;
        case 0x28: return dik::DOWN;
        case '0': return dik::KEY_0;
        case '1': return dik::KEY_1;
        case '2': return dik::KEY_2;
        case '3': return dik::KEY_3;
        case '4': return dik::KEY_4;
        case '5': return dik::KEY_5;
        case '6': return dik::KEY_6;
        case '7': return dik::KEY_7;
        case '8': return dik::KEY_8;
        case '9': return dik::KEY_9;
        case 'A': return dik::A;
        case 'B': return dik::B;
        case 'C': return dik::C;
        case 'D': return dik::D;
        case 'E': return dik::E;
        case 'F': return dik::F;
        case 'G': return dik::G;
        case 'H': return dik::H;
        case 'I': return dik::I;
        case 'J': return dik::J;
        case 'K': return dik::K;
        case 'L': return dik::L;
        case 'M': return dik::M;
        case 'N': return dik::N;
        case 'O': return dik::O;
        case 'P': return dik::P;
        case 'Q': return dik::Q;
        case 'R': return dik::R;
        case 'S': return dik::S;
        case 'T': return dik::T;
        case 'U': return dik::U;
        case 'V': return dik::V;
        case 'W': return dik::W;
        case 'X': return dik::X;
        case 'Y': return dik::Y;
        case 'Z': return dik::Z;
        case 0x70: return dik::F1;
        case 0x71: return dik::F2;
        case 0x72: return dik::F3;
        case 0x73: return dik::F4;
        case 0x74: return dik::F5;
        case 0x75: return dik::F6;
        case 0x76: return dik::F7;
        case 0x77: return dik::F8;
        case 0x78: return dik::F9;
        case 0x79: return dik::F10;
        default: return 0;
    }
}

}  // namespace aetherwin
