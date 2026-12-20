#include "aetherwin/image_decoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace aetherwin {

namespace {

inline uint16_t ReadU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int32_t ReadI32LE(const uint8_t* p) {
    uint32_t v = ReadU32LE(p);
    int32_t out = 0;
    std::memcpy(&out, &v, sizeof(out));
    return out;
}

inline uint16_t ReadU16BE(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

inline uint32_t ReadU32BE(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline uint8_t ClampU8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

constexpr uint64_t kMaxImagePixels = 16384ULL * 16384ULL;

bool CheckDimensions(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return false;
    if (w > 16384 || h > 16384) return false;
    if (static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxImagePixels) return false;
    return true;
}

// ---------------------------------------------------------------------------
// RFC 1950 (zlib) + RFC 1951 (DEFLATE) Inflater for PNG IDAT streams
// ---------------------------------------------------------------------------
struct DeflateBitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_count = 0;

    bool EnsureBits(int n) {
        while (bit_count < n) {
            if (byte_pos >= size) return false;
            bit_buf |= static_cast<uint32_t>(data[byte_pos++]) << bit_count;
            bit_count += 8;
        }
        return true;
    }

    uint32_t ReadBits(int n, bool& ok) {
        if (n == 0) return 0;
        if (!EnsureBits(n)) {
            ok = false;
            return 0;
        }
        uint32_t val = bit_buf & ((1U << n) - 1U);
        bit_buf >>= n;
        bit_count -= n;
        return val;
    }

    void AlignToByte() {
        int drop = bit_count & 7;
        bit_buf >>= drop;
        bit_count -= drop;
    }

    bool ReadBytes(uint8_t* out, size_t n) {
        AlignToByte();
        for (size_t i = 0; i < n; ++i) {
            if (bit_count >= 8) {
                out[i] = static_cast<uint8_t>(bit_buf & 0xFFU);
                bit_buf >>= 8;
                bit_count -= 8;
            } else if (byte_pos < size) {
                out[i] = data[byte_pos++];
            } else {
                return false;
            }
        }
        return true;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool Build(const uint8_t* lengths, int num_syms) {
        count.fill(0);
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] > kMaxBits) return false;
            count[lengths[i]]++;
        }
        if (count[0] == num_syms) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;  // Over-subscribed
        }
        std::array<int, kMaxBits + 1> offs{};
        offs[1] = 0;
        for (int len = 1; len < kMaxBits; ++len) {
            offs[len + 1] = offs[len] + count[len];
        }
        symbols.assign(static_cast<size_t>(num_syms), 0);
        for (int sym = 0; sym < num_syms; ++sym) {
            if (lengths[sym] != 0) {
                symbols[static_cast<size_t>(offs[lengths[sym]]++)] = sym;
            }
        }
        return true;
    }

    int Decode(DeflateBitReader& br, bool& ok) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = br.ReadBits(1, ok);
            if (!ok) return -1;
            code |= static_cast<int>(bit);
            int c = count[len];
            if (code - c < first) {
                return symbols[static_cast<size_t>(index + (code - first))];
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        ok = false;
        return -1;
    }
};

bool InflateZlib(const uint8_t* src, size_t src_size, std::vector<uint8_t>& out, size_t max_out) {
    if (src_size < 6) return false;
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0FU) != 8U) return false;                 // CM == deflate
    if (((static_cast<uint16_t>(cmf) << 8) | flg) % 31U != 0) return false;
    if ((flg & 0x20U) != 0) return false;                  // FDICT unsupported in PNG

    DeflateBitReader br;
    br.data = src + 2;
    br.size = src_size - 2;

    static constexpr int kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr int kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr int kCodeLenOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    out.clear();
    if (max_out > 0 && max_out <= 64U * 1024U * 1024U) {
        out.reserve(max_out);
    }

    bool ok = true;
    int bfinal = 0;
    do {
        bfinal = static_cast<int>(br.ReadBits(1, ok));
        int btype = static_cast<int>(br.ReadBits(2, ok));
        if (!ok) return false;

        if (btype == 0) {
            uint8_t hdr[4] = {};
            if (!br.ReadBytes(hdr, 4)) return false;
            uint16_t len = ReadU16LE(hdr);
            uint16_t nlen = ReadU16LE(hdr + 2);
            if ((len ^ nlen) != 0xFFFFU) return false;
            if (max_out > 0 && out.size() + len > max_out) return false;
            size_t prev = out.size();
            out.resize(prev + len);
            if (len > 0 && !br.ReadBytes(out.data() + prev, len)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTable litlen_tab;
            HuffTable dist_tab;
            if (btype == 1) {
                std::array<uint8_t, 288> ll{};
                for (int i = 0; i <= 143; ++i) ll[static_cast<size_t>(i)] = 8;
                for (int i = 144; i <= 255; ++i) ll[static_cast<size_t>(i)] = 9;
                for (int i = 256; i <= 279; ++i) ll[static_cast<size_t>(i)] = 7;
                for (int i = 280; i <= 287; ++i) ll[static_cast<size_t>(i)] = 8;
                std::array<uint8_t, 32> dl{};
                dl.fill(5);
                if (!litlen_tab.Build(ll.data(), 288) || !dist_tab.Build(dl.data(), 32)) {
                    return false;
                }
            } else {
                int hlit = static_cast<int>(br.ReadBits(5, ok)) + 257;
                int hdist = static_cast<int>(br.ReadBits(5, ok)) + 1;
                int hclen = static_cast<int>(br.ReadBits(4, ok)) + 4;
                if (!ok || hlit > 286 || hdist > 30) return false;

                std::array<uint8_t, 19> cl_lens{};
                for (int i = 0; i < hclen; ++i) {
                    cl_lens[static_cast<size_t>(kCodeLenOrder[i])] = static_cast<uint8_t>(br.ReadBits(3, ok));
                }
                if (!ok) return false;
                HuffTable cl_tab;
                if (!cl_tab.Build(cl_lens.data(), 19)) return false;

                std::vector<uint8_t> lengths(static_cast<size_t>(hlit + hdist), 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = cl_tab.Decode(br, ok);
                    if (!ok || sym < 0) return false;
                    if (sym < 16) {
                        lengths[static_cast<size_t>(idx++)] = static_cast<uint8_t>(sym);
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        int rep = 3 + static_cast<int>(br.ReadBits(2, ok));
                        uint8_t val = lengths[static_cast<size_t>(idx - 1)];
                        while (rep-- > 0 && idx < hlit + hdist) {
                            lengths[static_cast<size_t>(idx++)] = val;
                        }
                    } else if (sym == 17) {
                        int rep = 3 + static_cast<int>(br.ReadBits(3, ok));
                        while (rep-- > 0 && idx < hlit + hdist) {
                            lengths[static_cast<size_t>(idx++)] = 0;
                        }
                    } else if (sym == 18) {
                        int rep = 11 + static_cast<int>(br.ReadBits(7, ok));
                        while (rep-- > 0 && idx < hlit + hdist) {
                            lengths[static_cast<size_t>(idx++)] = 0;
                        }
                    } else {
                        return false;
                    }
                    if (!ok) return false;
                }
                if (!litlen_tab.Build(lengths.data(), hlit) ||
                    !dist_tab.Build(lengths.data() + hlit, hdist)) {
                    return false;
                }
            }

            while (true) {
                int sym = litlen_tab.Decode(br, ok);
                if (!ok || sym < 0) return false;
                if (sym < 256) {
                    if (max_out > 0 && out.size() >= max_out) return false;
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    int length = kLenBase[lidx] + static_cast<int>(br.ReadBits(kLenExtra[lidx], ok));
                    int dsym = dist_tab.Decode(br, ok);
                    if (!ok || dsym < 0 || dsym >= 30) return false;
                    int dist = kDistBase[dsym] + static_cast<int>(br.ReadBits(kDistExtra[dsym], ok));
                    if (dist <= 0 || static_cast<size_t>(dist) > out.size()) return false;
                    if (max_out > 0 && out.size() + static_cast<size_t>(length) > max_out) return false;
                    for (int k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - static_cast<size_t>(dist)]);
                    }
                }
            }
        } else {
            return false;
        }
    } while (bfinal == 0);

    return true;
}

// ---------------------------------------------------------------------------
// PNG Decoder
// ---------------------------------------------------------------------------
inline uint8_t PaethPredictor(uint8_t a, uint8_t b, uint8_t c) {
    int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
    int pa = std::abs(p - static_cast<int>(a));
    int pb = std::abs(p - static_cast<int>(b));
    int pc = std::abs(p - static_cast<int>(c));
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

void UnfilterScanline(uint8_t filter, uint8_t* row, const uint8_t* prev, size_t row_bytes, size_t bpp) {
    switch (filter) {
        case 0:
            break;
        case 1:  // Sub
            for (size_t i = bpp; i < row_bytes; ++i) {
                row[i] = static_cast<uint8_t>(row[i] + row[i - bpp]);
            }
            break;
        case 2:  // Up
            if (prev) {
                for (size_t i = 0; i < row_bytes; ++i) {
                    row[i] = static_cast<uint8_t>(row[i] + prev[i]);
                }
            }
            break;
        case 3:  // Average
            for (size_t i = 0; i < row_bytes; ++i) {
                uint8_t a = (i >= bpp) ? row[i - bpp] : 0;
                uint8_t b = prev ? prev[i] : 0;
                row[i] = static_cast<uint8_t>(row[i] + ((static_cast<int>(a) + static_cast<int>(b)) >> 1));
            }
            break;
        case 4:  // Paeth
            for (size_t i = 0; i < row_bytes; ++i) {
                uint8_t a = (i >= bpp) ? row[i - bpp] : 0;
                uint8_t b = prev ? prev[i] : 0;
                uint8_t c = (prev && i >= bpp) ? prev[i - bpp] : 0;
                row[i] = static_cast<uint8_t>(row[i] + PaethPredictor(a, b, c));
            }
            break;
        default:
            break;
    }
}

uint32_t SampleBits(const uint8_t* row, uint32_t x, uint32_t bit_depth) {
    if (bit_depth == 8) return row[x];
    if (bit_depth == 16) return ReadU16BE(row + x * 2) >> 8;
    uint32_t bit_pos = x * bit_depth;
    uint32_t byte_idx = bit_pos >> 3;
    uint32_t shift = 8U - bit_depth - (bit_pos & 7U);
    return (row[byte_idx] >> shift) & ((1U << bit_depth) - 1U);
}

bool DecodePng(const uint8_t* data, size_t size, DecodedImage& out) {
    static constexpr uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (size < 8 || std::memcmp(data, kSig, 8) != 0) return false;

    uint32_t width = 0, height = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    bool got_ihdr = false;
    std::array<uint8_t, 256 * 4> palette{};
    size_t palette_count = 0;
    for (size_t i = 0; i < 256; ++i) palette[i * 4 + 3] = 255;
    bool has_trns_rgb = false;
    uint16_t trns_r = 0, trns_g = 0, trns_b = 0;
    std::vector<uint8_t> idat;

    size_t pos = 8;
    while (pos + 12 <= size) {
        uint32_t len = ReadU32BE(data + pos);
        const char* type = reinterpret_cast<const char*>(data + pos + 4);
        pos += 8;
        if (pos + len + 4 > size) break;
        const uint8_t* chunk = data + pos;

        if (std::memcmp(type, "IHDR", 4) == 0 && len >= 13) {
            width = ReadU32BE(chunk);
            height = ReadU32BE(chunk + 4);
            bit_depth = chunk[8];
            color_type = chunk[9];
            uint8_t comp = chunk[10];
            uint8_t filt = chunk[11];
            interlace = chunk[12];
            if (!CheckDimensions(width, height) || comp != 0 || filt != 0 || interlace > 1) {
                return false;
            }
            got_ihdr = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            palette_count = std::min<size_t>(256, len / 3);
            for (size_t i = 0; i < palette_count; ++i) {
                palette[i * 4 + 0] = chunk[i * 3 + 0];
                palette[i * 4 + 1] = chunk[i * 3 + 1];
                palette[i * 4 + 2] = chunk[i * 3 + 2];
                palette[i * 4 + 3] = 255;
            }
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            if (color_type == 3) {
                size_t n = std::min<size_t>(256, len);
                for (size_t i = 0; i < n; ++i) {
                    palette[i * 4 + 3] = chunk[i];
                }
            } else if (color_type == 0 && len >= 2) {
                has_trns_rgb = true;
                trns_r = ReadU16BE(chunk);
                if (bit_depth < 16) trns_r &= ((1U << bit_depth) - 1U);
            } else if (color_type == 2 && len >= 6) {
                has_trns_rgb = true;
                trns_r = ReadU16BE(chunk);
                trns_g = ReadU16BE(chunk + 2);
                trns_b = ReadU16BE(chunk + 4);
                if (bit_depth < 16) {
                    uint16_t mask = static_cast<uint16_t>((1U << bit_depth) - 1U);
                    trns_r &= mask;
                    trns_g &= mask;
                    trns_b &= mask;
                }
            }
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), chunk, chunk + len);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
        pos += len + 4;  // Skip CRC
    }

    if (!got_ihdr || idat.empty()) return false;

    uint32_t channels = 0;
    switch (color_type) {
        case 0: channels = 1; break;
        case 2: channels = 3; break;
        case 3: channels = 1; break;
        case 4: channels = 2; break;
        case 6: channels = 4; break;
        default: return false;
    }
    if (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 && bit_depth != 8 && bit_depth != 16) {
        return false;
    }
    if ((color_type == 2 || color_type == 4 || color_type == 6) && bit_depth < 8) return false;
    if (color_type == 3 && bit_depth > 8) return false;

    const size_t bits_per_pixel = static_cast<size_t>(channels) * bit_depth;
    const size_t filter_bpp = std::max<size_t>(1, (bits_per_pixel + 7) / 8);

    std::vector<uint8_t> raw;
    size_t max_raw = 0;
    if (interlace == 0) {
        size_t rb = (static_cast<size_t>(width) * bits_per_pixel + 7) / 8;
        max_raw = (rb + 1) * height;
    } else {
        static constexpr int kX0[7] = {0, 4, 0, 2, 0, 1, 0};
        static constexpr int kY0[7] = {0, 0, 4, 0, 2, 0, 1};
        static constexpr int kDx[7] = {8, 8, 4, 4, 2, 2, 1};
        static constexpr int kDy[7] = {8, 8, 8, 4, 4, 2, 2};
        for (int p = 0; p < 7; ++p) {
            if (width <= static_cast<uint32_t>(kX0[p]) || height <= static_cast<uint32_t>(kY0[p])) continue;
            uint32_t pw = (width - kX0[p] + kDx[p] - 1) / kDx[p];
            uint32_t ph = (height - kY0[p] + kDy[p] - 1) / kDy[p];
            size_t rb = (static_cast<size_t>(pw) * bits_per_pixel + 7) / 8;
            max_raw += (rb + 1) * ph;
        }
    }

    if (!InflateZlib(idat.data(), idat.size(), raw, max_raw + 16)) {
        return false;
    }

    out.width = width;
    out.height = height;
    out.format = ImageFormat::Png;
    out.rgba.assign(static_cast<size_t>(width) * height * 4, 0);

    auto write_pixel = [&](uint32_t x, uint32_t y, const uint8_t* row, uint32_t sx) {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (color_type == 0) {
            uint32_t v = SampleBits(row, sx, bit_depth);
            if (has_trns_rgb && ((bit_depth == 16 ? ReadU16BE(row + sx * 2) : v) == trns_r)) {
                a = 0;
            }
            if (bit_depth < 8) {
                v = (v * 255U) / ((1U << bit_depth) - 1U);
            }
            r = g = b = static_cast<uint8_t>(v);
        } else if (color_type == 2) {
            if (bit_depth == 8) {
                r = row[sx * 3 + 0];
                g = row[sx * 3 + 1];
                b = row[sx * 3 + 2];
                if (has_trns_rgb && r == trns_r && g == trns_g && b == trns_b) a = 0;
            } else {
                uint16_t rr = ReadU16BE(row + sx * 6 + 0);
                uint16_t gg = ReadU16BE(row + sx * 6 + 2);
                uint16_t bb = ReadU16BE(row + sx * 6 + 4);
                r = static_cast<uint8_t>(rr >> 8);
                g = static_cast<uint8_t>(gg >> 8);
                b = static_cast<uint8_t>(bb >> 8);
                if (has_trns_rgb && rr == trns_r && gg == trns_g && bb == trns_b) a = 0;
            }
        } else if (color_type == 3) {
            uint32_t idx = SampleBits(row, sx, bit_depth);
            if (idx < 256) {
                r = palette[idx * 4 + 0];
                g = palette[idx * 4 + 1];
                b = palette[idx * 4 + 2];
                a = palette[idx * 4 + 3];
            }
        } else if (color_type == 4) {
            if (bit_depth == 8) {
                r = g = b = row[sx * 2 + 0];
                a = row[sx * 2 + 1];
            } else {
                r = g = b = row[sx * 4 + 0];
                a = row[sx * 4 + 2];
            }
        } else if (color_type == 6) {
            if (bit_depth == 8) {
                r = row[sx * 4 + 0];
                g = row[sx * 4 + 1];
                b = row[sx * 4 + 2];
                a = row[sx * 4 + 3];
            } else {
                r = row[sx * 8 + 0];
                g = row[sx * 8 + 2];
                b = row[sx * 8 + 4];
                a = row[sx * 8 + 6];
            }
        }
        size_t oidx = (static_cast<size_t>(y) * width + x) * 4;
        out.rgba[oidx + 0] = r;
        out.rgba[oidx + 1] = g;
        out.rgba[oidx + 2] = b;
        out.rgba[oidx + 3] = a;
    };

    size_t raw_off = 0;
    if (interlace == 0) {
        size_t row_bytes = (static_cast<size_t>(width) * bits_per_pixel + 7) / 8;
        std::vector<uint8_t> cur(row_bytes, 0);
        std::vector<uint8_t> prev(row_bytes, 0);
        for (uint32_t y = 0; y < height; ++y) {
            if (raw_off + 1 + row_bytes > raw.size()) return false;
            uint8_t filter = raw[raw_off++];
            std::memcpy(cur.data(), raw.data() + raw_off, row_bytes);
            raw_off += row_bytes;
            UnfilterScanline(filter, cur.data(), y == 0 ? nullptr : prev.data(), row_bytes, filter_bpp);
            for (uint32_t x = 0; x < width; ++x) {
                write_pixel(x, y, cur.data(), x);
            }
            std::swap(cur, prev);
        }
    } else {
        static constexpr int kX0[7] = {0, 4, 0, 2, 0, 1, 0};
        static constexpr int kY0[7] = {0, 0, 4, 0, 2, 0, 1};
        static constexpr int kDx[7] = {8, 8, 4, 4, 2, 2, 1};
        static constexpr int kDy[7] = {8, 8, 8, 4, 4, 2, 2};
        for (int p = 0; p < 7; ++p) {
            if (width <= static_cast<uint32_t>(kX0[p]) || height <= static_cast<uint32_t>(kY0[p])) continue;
            uint32_t pw = (width - kX0[p] + kDx[p] - 1) / kDx[p];
            uint32_t ph = (height - kY0[p] + kDy[p] - 1) / kDy[p];
            size_t row_bytes = (static_cast<size_t>(pw) * bits_per_pixel + 7) / 8;
            std::vector<uint8_t> cur(row_bytes, 0);
            std::vector<uint8_t> prev(row_bytes, 0);
            for (uint32_t py = 0; py < ph; ++py) {
                if (raw_off + 1 + row_bytes > raw.size()) return false;
                uint8_t filter = raw[raw_off++];
                std::memcpy(cur.data(), raw.data() + raw_off, row_bytes);
                raw_off += row_bytes;
                UnfilterScanline(filter, cur.data(), py == 0 ? nullptr : prev.data(), row_bytes, filter_bpp);
                uint32_t dy = static_cast<uint32_t>(kY0[p]) + py * static_cast<uint32_t>(kDy[p]);
                for (uint32_t px = 0; px < pw; ++px) {
                    uint32_t dx = static_cast<uint32_t>(kX0[p]) + px * static_cast<uint32_t>(kDx[p]);
                    write_pixel(dx, dy, cur.data(), px);
                }
                std::swap(cur, prev);
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// BMP Decoder (1/4/8/16/24/32-bit, BI_RGB and BI_BITFIELDS)
// ---------------------------------------------------------------------------
uint8_t ExtractMaskedChannel(uint32_t v, uint32_t mask) {
    if (mask == 0) return 0;
    uint32_t shift = 0;
    uint32_t m = mask;
    while ((m & 1U) == 0) {
        m >>= 1;
        shift++;
    }
    uint32_t max_val = m;
    uint32_t val = (v & mask) >> shift;
    if (max_val == 255) return static_cast<uint8_t>(val);
    return static_cast<uint8_t>((val * 255U + max_val / 2U) / max_val);
}

bool DecodeBmp(const uint8_t* data, size_t size, DecodedImage& out) {
    if (size < 54 || data[0] != 'B' || data[1] != 'M') return false;
    uint32_t data_off = ReadU32LE(data + 10);
    uint32_t hdr_size = ReadU32LE(data + 14);
    if (hdr_size < 40 || 14 + hdr_size > size) return false;

    int32_t raw_w = ReadI32LE(data + 18);
    int32_t raw_h = ReadI32LE(data + 22);
    uint16_t planes = ReadU16LE(data + 26);
    uint16_t bpp = ReadU16LE(data + 28);
    uint32_t compression = ReadU32LE(data + 30);
    uint32_t colors_used = ReadU32LE(data + 46);

    if (planes != 1 || raw_w <= 0 || raw_h == 0) return false;
    bool top_down = raw_h < 0;
    uint32_t width = static_cast<uint32_t>(raw_w);
    uint32_t height = static_cast<uint32_t>(top_down ? -raw_h : raw_h);
    if (!CheckDimensions(width, height)) return false;
    if (compression != 0 && compression != 3) return false;

    uint32_t r_mask = 0x00FF0000U, g_mask = 0x0000FF00U, b_mask = 0x000000FFU, a_mask = 0;
    if (compression == 3) {
        if (hdr_size >= 52) {
            r_mask = ReadU32LE(data + 54);
            g_mask = ReadU32LE(data + 58);
            b_mask = ReadU32LE(data + 62);
            if (hdr_size >= 56) a_mask = ReadU32LE(data + 66);
        } else if (14 + hdr_size + 12 <= size) {
            r_mask = ReadU32LE(data + 14 + hdr_size + 0);
            g_mask = ReadU32LE(data + 14 + hdr_size + 4);
            b_mask = ReadU32LE(data + 14 + hdr_size + 8);
        } else {
            return false;
        }
    } else if (bpp == 16) {
        r_mask = 0x7C00U; g_mask = 0x03E0U; b_mask = 0x001FU; a_mask = 0;
    }

    std::array<uint8_t, 256 * 4> palette{};
    if (bpp <= 8) {
        uint32_t pal_count = colors_used > 0 ? std::min<uint32_t>(colors_used, 256) : (1U << bpp);
        size_t pal_off = 14 + hdr_size;
        for (uint32_t i = 0; i < pal_count && pal_off + i * 4 + 4 <= size; ++i) {
            palette[i * 4 + 0] = data[pal_off + i * 4 + 2];
            palette[i * 4 + 1] = data[pal_off + i * 4 + 1];
            palette[i * 4 + 2] = data[pal_off + i * 4 + 0];
            palette[i * 4 + 3] = 255;
        }
    }

    size_t row_stride = ((static_cast<size_t>(width) * bpp + 31U) / 32U) * 4U;
    if (data_off >= size) return false;

    out.width = width;
    out.height = height;
    out.format = ImageFormat::Bmp;
    out.rgba.assign(static_cast<size_t>(width) * height * 4, 255);

    bool any_alpha_nonzero = false;
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t src_y = top_down ? y : (height - 1U - y);
        size_t row_off = static_cast<size_t>(data_off) + static_cast<size_t>(src_y) * row_stride;
        if (row_off + row_stride > size) {
            if (row_off >= size) break;
        }
        const uint8_t* row = data + row_off;
        size_t avail = size - row_off;
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bpp == 1) {
                if ((x >> 3) < avail) {
                    uint32_t idx = (row[x >> 3] >> (7 - (x & 7))) & 1U;
                    r = palette[idx * 4 + 0]; g = palette[idx * 4 + 1]; b = palette[idx * 4 + 2];
                }
            } else if (bpp == 4) {
                if ((x >> 1) < avail) {
                    uint32_t idx = (x & 1) ? (row[x >> 1] & 0x0FU) : (row[x >> 1] >> 4);
                    r = palette[idx * 4 + 0]; g = palette[idx * 4 + 1]; b = palette[idx * 4 + 2];
                }
            } else if (bpp == 8) {
                if (x < avail) {
                    uint32_t idx = row[x];
                    r = palette[idx * 4 + 0]; g = palette[idx * 4 + 1]; b = palette[idx * 4 + 2];
                }
            } else if (bpp == 16) {
                if (x * 2 + 2 <= avail) {
                    uint16_t px = ReadU16LE(row + x * 2);
                    r = ExtractMaskedChannel(px, r_mask);
                    g = ExtractMaskedChannel(px, g_mask);
                    b = ExtractMaskedChannel(px, b_mask);
                    a = a_mask ? ExtractMaskedChannel(px, a_mask) : 255;
                    if (a_mask && a != 0) any_alpha_nonzero = true;
                }
            } else if (bpp == 24) {
                if (x * 3 + 3 <= avail) {
                    b = row[x * 3 + 0];
                    g = row[x * 3 + 1];
                    r = row[x * 3 + 2];
                }
            } else if (bpp == 32) {
                if (x * 4 + 4 <= avail) {
                    uint32_t px = ReadU32LE(row + x * 4);
                    if (compression == 3) {
                        r = ExtractMaskedChannel(px, r_mask);
                        g = ExtractMaskedChannel(px, g_mask);
                        b = ExtractMaskedChannel(px, b_mask);
                        a = a_mask ? ExtractMaskedChannel(px, a_mask) : 255;
                        if (a_mask && a != 0) any_alpha_nonzero = true;
                    } else {
                        b = row[x * 4 + 0];
                        g = row[x * 4 + 1];
                        r = row[x * 4 + 2];
                        a = row[x * 4 + 3];
                        if (a != 0) any_alpha_nonzero = true;
                    }
                }
            } else {
                return false;
            }
            size_t oidx = (static_cast<size_t>(y) * width + x) * 4;
            out.rgba[oidx + 0] = r;
            out.rgba[oidx + 1] = g;
            out.rgba[oidx + 2] = b;
            out.rgba[oidx + 3] = a;
        }
    }
    // Many 32-bit BI_RGB BMPs leave the reserved alpha byte at 0; treat all-zero as opaque.
    if ((bpp == 32 && compression == 0 && !any_alpha_nonzero) ||
        ((bpp == 16 || bpp == 32) && compression == 3 && a_mask != 0 && !any_alpha_nonzero)) {
        for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Baseline JPEG Decoder (SOF0/SOF1, YCbCr/Grayscale, 8x8 IDCT)
// ---------------------------------------------------------------------------
static constexpr uint8_t kJpegZigZag[64] = {
    0,  1,  8, 16,  9,  2,  3, 10,
   17, 24, 32, 25, 18, 11,  4,  5,
   12, 19, 26, 33, 40, 48, 41, 34,
   27, 20, 13,  6,  7, 14, 21, 28,
   35, 42, 49, 56, 57, 50, 43, 36,
   29, 22, 15, 23, 30, 37, 44, 51,
   58, 59, 52, 45, 38, 31, 39, 46,
   53, 60, 61, 54, 47, 55, 62, 63
};

struct JpegHuff {
    bool valid = false;
    std::array<int, 17> max_code{};
    std::array<int, 17> val_offset{};
    std::array<int, 256> values{};
};

struct JpegComp {
    uint8_t id = 0;
    uint8_t h_samp = 1;
    uint8_t v_samp = 1;
    uint8_t q_id = 0;
    uint8_t dc_id = 0;
    uint8_t ac_id = 0;
    int dc_pred = 0;
    std::vector<uint8_t> plane;
};

struct JpegBitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t bit_buf = 0;
    int bit_count = 0;
    bool eoi = false;

    void ResetBits() {
        bit_buf = 0;
        bit_count = 0;
    }

    int NextByte() {
        if (pos >= size) {
            eoi = true;
            return 0;
        }
        uint8_t b = data[pos++];
        if (b == 0xFF) {
            if (pos >= size) {
                eoi = true;
                return 0;
            }
            uint8_t next = data[pos++];
            if (next == 0x00) {
                return 0xFF;
            }
            // Restart or marker encountered
            pos -= 2;
            eoi = true;
            return 0;
        }
        return b;
    }

    int ReadBit() {
        if (bit_count == 0) {
            int b = NextByte();
            bit_buf = static_cast<uint32_t>(b);
            bit_count = 8;
        }
        bit_count--;
        return static_cast<int>((bit_buf >> bit_count) & 1U);
    }

    int ReadBits(int n) {
        int val = 0;
        for (int i = 0; i < n; ++i) {
            val = (val << 1) | ReadBit();
        }
        return val;
    }

    int DecodeHuff(const JpegHuff& h) {
        int code = 0;
        for (int len = 1; len <= 16; ++len) {
            code = (code << 1) | ReadBit();
            if (code <= h.max_code[static_cast<size_t>(len)]) {
                int idx = h.val_offset[static_cast<size_t>(len)] + code;
                if (idx >= 0 && idx < 256) {
                    return h.values[static_cast<size_t>(idx)];
                }
                return -1;
            }
        }
        return -1;
    }

    int ReceiveExtend(int n) {
        if (n == 0) return 0;
        int v = ReadBits(n);
        if (v < (1 << (n - 1))) {
            v -= (1 << n) - 1;
        }
        return v;
    }
};

void Idct8x8(const float coeff[64], uint8_t out_block[64]) {
    static bool init = false;
    static float cos_tab[8][8];
    if (!init) {
        constexpr float kPi = 3.14159265358979323846f;
        for (int x = 0; x < 8; ++x) {
            for (int u = 0; u < 8; ++u) {
                float c = (u == 0) ? 0.7071067811865475f : 1.0f;
                cos_tab[u][x] = c * std::cos(((2.0f * x + 1.0f) * u * kPi) / 16.0f);
            }
        }
        init = true;
    }

    float tmp[64];
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            float sum = 0.0f;
            for (int u = 0; u < 8; ++u) {
                sum += coeff[y * 8 + u] * cos_tab[u][x];
            }
            tmp[y * 8 + x] = sum * 0.5f;
        }
    }
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            float sum = 0.0f;
            for (int v = 0; v < 8; ++v) {
                sum += tmp[v * 8 + x] * cos_tab[v][y];
            }
            out_block[y * 8 + x] = ClampU8(static_cast<int>(std::lround(sum * 0.5f + 128.0f)));
        }
    }
}

bool DecodeJpeg(const uint8_t* data, size_t size, DecodedImage& out) {
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;

    std::array<std::array<float, 64>, 4> qtabs{};
    std::array<bool, 4> qtab_valid{};
    std::array<JpegHuff, 4> dc_huff{};
    std::array<JpegHuff, 4> ac_huff{};
    uint16_t restart_interval = 0;
    uint32_t width = 0, height = 0;
    uint8_t max_h = 1, max_v = 1;
    std::vector<JpegComp> comps;
    bool got_sof = false;

    size_t pos = 2;
    while (pos + 1 < size) {
        if (data[pos] != 0xFF) {
            ++pos;
            continue;
        }
        while (pos < size && data[pos] == 0xFF) ++pos;
        if (pos >= size) break;
        uint8_t marker = data[pos++];
        if (marker == 0xD9) break;  // EOI
        if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) continue;
        if (pos + 2 > size) return false;
        uint16_t seg_len = ReadU16BE(data + pos);
        if (seg_len < 2 || pos + seg_len > size) return false;
        const uint8_t* seg = data + pos + 2;
        size_t slen = seg_len - 2;
        pos += seg_len;

        if (marker == 0xDB) {  // DQT
            size_t i = 0;
            while (i < slen) {
                uint8_t pq_tq = seg[i++];
                uint8_t prec = pq_tq >> 4;
                uint8_t id = pq_tq & 0x0FU;
                if (id >= 4) return false;
                size_t bytes = prec ? 128 : 64;
                if (i + bytes > slen) return false;
                for (int k = 0; k < 64; ++k) {
                    uint16_t qv = prec ? ReadU16BE(seg + i + k * 2) : seg[i + k];
                    qtabs[id][kJpegZigZag[k]] = static_cast<float>(qv);
                }
                qtab_valid[id] = true;
                i += bytes;
            }
        } else if (marker == 0xC4) {  // DHT
            size_t i = 0;
            while (i + 17 <= slen) {
                uint8_t tc_th = seg[i++];
                uint8_t tc = tc_th >> 4;
                uint8_t th = tc_th & 0x0FU;
                if (th >= 4) return false;
                uint8_t counts[16];
                int total = 0;
                for (int b = 0; b < 16; ++b) {
                    counts[b] = seg[i++];
                    total += counts[b];
                }
                if (i + static_cast<size_t>(total) > slen || total > 256) return false;
                JpegHuff& h = (tc == 0) ? dc_huff[th] : ac_huff[th];
                h.max_code.fill(-1);
                h.val_offset.fill(0);
                int code = 0;
                int vidx = 0;
                for (int b = 1; b <= 16; ++b) {
                    int cnt = counts[b - 1];
                    if (cnt > 0) {
                        h.val_offset[static_cast<size_t>(b)] = vidx - code;
                        for (int k = 0; k < cnt; ++k) {
                            h.values[static_cast<size_t>(vidx++)] = seg[i++];
                        }
                        code += cnt;
                        h.max_code[static_cast<size_t>(b)] = code - 1;
                    }
                    code <<= 1;
                }
                h.valid = true;
            }
        } else if (marker == 0xDD) {  // DRI
            if (slen >= 2) restart_interval = ReadU16BE(seg);
        } else if (marker == 0xC0 || marker == 0xC1) {  // SOF0 / SOF1
            if (slen < 6) return false;
            uint8_t precision = seg[0];
            height = ReadU16BE(seg + 1);
            width = ReadU16BE(seg + 3);
            uint8_t nf = seg[5];
            if (precision != 8 || !CheckDimensions(width, height) || (nf != 1 && nf != 3)) return false;
            if (slen < 6 + static_cast<size_t>(nf) * 3) return false;
            comps.resize(nf);
            max_h = 1;
            max_v = 1;
            for (int c = 0; c < nf; ++c) {
                comps[static_cast<size_t>(c)].id = seg[6 + c * 3 + 0];
                uint8_t samp = seg[6 + c * 3 + 1];
                comps[static_cast<size_t>(c)].h_samp = std::max<uint8_t>(1, samp >> 4);
                comps[static_cast<size_t>(c)].v_samp = std::max<uint8_t>(1, samp & 0x0FU);
                comps[static_cast<size_t>(c)].q_id = seg[6 + c * 3 + 2];
                if (comps[static_cast<size_t>(c)].h_samp > 2 || comps[static_cast<size_t>(c)].v_samp > 2) {
                    return false;
                }
                max_h = std::max(max_h, comps[static_cast<size_t>(c)].h_samp);
                max_v = std::max(max_v, comps[static_cast<size_t>(c)].v_samp);
            }
            got_sof = true;
        } else if (marker == 0xC2) {
            return false;  // Progressive JPEG not supported
        } else if (marker == 0xDA) {  // SOS
            if (!got_sof || slen < 1) return false;
            uint8_t ns = seg[0];
            if (ns != comps.size() || slen < 1 + static_cast<size_t>(ns) * 2 + 3) return false;
            for (int s = 0; s < ns; ++s) {
                uint8_t cid = seg[1 + s * 2];
                uint8_t td_ta = seg[2 + s * 2];
                for (auto& comp : comps) {
                    if (comp.id == cid) {
                        comp.dc_id = td_ta >> 4;
                        comp.ac_id = td_ta & 0x0FU;
                    }
                }
            }
            for (const auto& comp : comps) {
                if (comp.q_id >= 4 || !qtab_valid[comp.q_id]) return false;
                if (comp.dc_id >= 4 || !dc_huff[comp.dc_id].valid) return false;
                if (comp.ac_id >= 4 || !ac_huff[comp.ac_id].valid) return false;
            }

            uint32_t mcu_w = static_cast<uint32_t>(max_h) * 8U;
            uint32_t mcu_h = static_cast<uint32_t>(max_v) * 8U;
            uint32_t mcus_x = (width + mcu_w - 1U) / mcu_w;
            uint32_t mcus_y = (height + mcu_h - 1U) / mcu_h;
            uint32_t pad_w = mcus_x * mcu_w;
            uint32_t pad_h = mcus_y * mcu_h;

            for (auto& comp : comps) {
                uint32_t cw = mcus_x * comp.h_samp * 8U;
                uint32_t ch = mcus_y * comp.v_samp * 8U;
                comp.plane.assign(static_cast<size_t>(cw) * ch, 128);
            }

            JpegBitReader br;
            br.data = data;
            br.size = size;
            br.pos = pos;

            uint32_t mcu_count = 0;
            for (uint32_t my = 0; my < mcus_y; ++my) {
                for (uint32_t mx = 0; mx < mcus_x; ++mx) {
                    if (restart_interval > 0 && mcu_count > 0 && (mcu_count % restart_interval) == 0) {
                        for (auto& comp : comps) comp.dc_pred = 0;
                        br.ResetBits();
                        while (br.pos + 1 < br.size && !(br.data[br.pos] == 0xFF && br.data[br.pos + 1] >= 0xD0 && br.data[br.pos + 1] <= 0xD7)) {
                            ++br.pos;
                        }
                        if (br.pos + 1 < br.size) br.pos += 2;
                        br.eoi = false;
                    }
                    for (auto& comp : comps) {
                        uint32_t cw = mcus_x * comp.h_samp * 8U;
                        const auto& qt = qtabs[comp.q_id];
                        const auto& dch = dc_huff[comp.dc_id];
                        const auto& ach = ac_huff[comp.ac_id];
                        for (uint32_t bv = 0; bv < comp.v_samp; ++bv) {
                            for (uint32_t bh = 0; bh < comp.h_samp; ++bh) {
                                float coeff[64] = {};
                                int t = br.DecodeHuff(dch);
                                if (t < 0) return false;
                                int diff = br.ReceiveExtend(t);
                                comp.dc_pred += diff;
                                coeff[0] = static_cast<float>(comp.dc_pred) * qt[0];
                                for (int k = 1; k < 64; ++k) {
                                    int rs = br.DecodeHuff(ach);
                                    if (rs < 0) break;
                                    if (rs == 0x00) break;
                                    int run = rs >> 4;
                                    int cat = rs & 0x0F;
                                    if (rs == 0xF0) {
                                        k += 15;
                                        continue;
                                    }
                                    k += run;
                                    if (k >= 64) break;
                                    int ac = br.ReceiveExtend(cat);
                                    uint8_t idx = kJpegZigZag[k];
                                    coeff[idx] = static_cast<float>(ac) * qt[idx];
                                }
                                uint8_t blk[64];
                                Idct8x8(coeff, blk);
                                uint32_t ox = (mx * comp.h_samp + bh) * 8U;
                                uint32_t oy = (my * comp.v_samp + bv) * 8U;
                                for (uint32_t r = 0; r < 8; ++r) {
                                    std::memcpy(comp.plane.data() + (oy + r) * cw + ox, blk + r * 8, 8);
                                }
                            }
                        }
                    }
                    ++mcu_count;
                }
            }

            (void)pad_w;
            (void)pad_h;
            out.width = width;
            out.height = height;
            out.format = ImageFormat::Jpg;
            out.rgba.assign(static_cast<size_t>(width) * height * 4, 255);

            if (comps.size() == 1) {
                uint32_t cw = mcus_x * comps[0].h_samp * 8U;
                for (uint32_t y = 0; y < height; ++y) {
                    for (uint32_t x = 0; x < width; ++x) {
                        uint8_t yy = comps[0].plane[static_cast<size_t>(y) * cw + x];
                        size_t o = (static_cast<size_t>(y) * width + x) * 4;
                        out.rgba[o + 0] = yy;
                        out.rgba[o + 1] = yy;
                        out.rgba[o + 2] = yy;
                        out.rgba[o + 3] = 255;
                    }
                }
            } else {
                uint32_t yw = mcus_x * comps[0].h_samp * 8U;
                uint32_t cbw = mcus_x * comps[1].h_samp * 8U;
                uint32_t crw = mcus_x * comps[2].h_samp * 8U;
                uint32_t s_cbx = max_h / comps[1].h_samp;
                uint32_t s_cby = max_v / comps[1].v_samp;
                uint32_t s_crx = max_h / comps[2].h_samp;
                uint32_t s_cry = max_v / comps[2].v_samp;
                for (uint32_t y = 0; y < height; ++y) {
                    for (uint32_t x = 0; x < width; ++x) {
                        float yy = comps[0].plane[static_cast<size_t>(y) * yw + x];
                        float cb = static_cast<float>(comps[1].plane[static_cast<size_t>(y / s_cby) * cbw + (x / s_cbx)]) - 128.0f;
                        float cr = static_cast<float>(comps[2].plane[static_cast<size_t>(y / s_cry) * crw + (x / s_crx)]) - 128.0f;
                        size_t o = (static_cast<size_t>(y) * width + x) * 4;
                        out.rgba[o + 0] = ClampU8(static_cast<int>(std::lround(yy + 1.402f * cr)));
                        out.rgba[o + 1] = ClampU8(static_cast<int>(std::lround(yy - 0.344136f * cb - 0.714136f * cr)));
                        out.rgba[o + 2] = ClampU8(static_cast<int>(std::lround(yy + 1.772f * cb)));
                        out.rgba[o + 3] = 255;
                    }
                }
            }
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// TGA Decoder (Uncompressed & RLE, 8/16/24/32-bit)
// ---------------------------------------------------------------------------
bool DecodeTga(const uint8_t* data, size_t size, DecodedImage& out) {
    if (size < 18) return false;
    uint8_t id_len = data[0];
    uint8_t cmap_type = data[1];
    uint8_t img_type = data[2];
    uint16_t cmap_len = ReadU16LE(data + 5);
    uint8_t cmap_bpp = data[7];
    uint16_t width = ReadU16LE(data + 12);
    uint16_t height = ReadU16LE(data + 14);
    uint8_t bpp = data[16];
    uint8_t desc = data[17];

    if (cmap_type != 0) return false;
    if (img_type != 2 && img_type != 3 && img_type != 10 && img_type != 11) return false;
    if (!CheckDimensions(width, height)) return false;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return false;

    size_t pix_bytes = bpp / 8;
    size_t pos = 18 + id_len + static_cast<size_t>(cmap_len) * ((cmap_bpp + 7) / 8);
    if (pos >= size) return false;

    bool top_origin = (desc & 0x20U) != 0;
    size_t total_pixels = static_cast<size_t>(width) * height;
    out.width = width;
    out.height = height;
    out.format = ImageFormat::Tga;
    out.rgba.assign(total_pixels * 4, 255);

    auto decode_px = [&](const uint8_t* p, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
        if (bpp == 8) {
            r = g = b = p[0];
            a = 255;
        } else if (bpp == 16) {
            uint16_t v = ReadU16LE(p);
            r = ExtractMaskedChannel(v, 0x7C00U);
            g = ExtractMaskedChannel(v, 0x03E0U);
            b = ExtractMaskedChannel(v, 0x001FU);
            a = (v & 0x8000U) ? 255 : 0;
        } else if (bpp == 24) {
            b = p[0]; g = p[1]; r = p[2]; a = 255;
        } else {
            b = p[0]; g = p[1]; r = p[2]; a = p[3];
        }
    };

    auto store_px = [&](size_t idx, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        uint32_t x = static_cast<uint32_t>(idx % width);
        uint32_t y = static_cast<uint32_t>(idx / width);
        if (!top_origin) y = height - 1U - y;
        size_t o = (static_cast<size_t>(y) * width + x) * 4;
        out.rgba[o + 0] = r;
        out.rgba[o + 1] = g;
        out.rgba[o + 2] = b;
        out.rgba[o + 3] = a;
    };

    if (img_type == 2 || img_type == 3) {
        if (pos + total_pixels * pix_bytes > size) return false;
        for (size_t i = 0; i < total_pixels; ++i) {
            uint8_t r, g, b, a;
            decode_px(data + pos + i * pix_bytes, r, g, b, a);
            store_px(i, r, g, b, a);
        }
    } else {
        size_t written = 0;
        while (written < total_pixels && pos < size) {
            uint8_t hdr = data[pos++];
            size_t count = static_cast<size_t>(hdr & 0x7FU) + 1U;
            if (hdr & 0x80U) {
                if (pos + pix_bytes > size) return false;
                uint8_t r, g, b, a;
                decode_px(data + pos, r, g, b, a);
                pos += pix_bytes;
                for (size_t k = 0; k < count && written < total_pixels; ++k) {
                    store_px(written++, r, g, b, a);
                }
            } else {
                if (pos + count * pix_bytes > size) return false;
                for (size_t k = 0; k < count && written < total_pixels; ++k) {
                    uint8_t r, g, b, a;
                    decode_px(data + pos, r, g, b, a);
                    pos += pix_bytes;
                    store_px(written++, r, g, b, a);
                }
            }
        }
        if (written < total_pixels) return false;
    }
    return true;
}

}  // namespace

bool DecodeImageFromMemory(const uint8_t* data, size_t size, DecodedImage& out) {
    if (!data || size < 4) return false;
    if (size >= 8 && data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47) {
        return DecodePng(data, size, out);
    }
    if (data[0] == 'B' && data[1] == 'M') {
        return DecodeBmp(data, size, out);
    }
    if (data[0] == 0xFF && data[1] == 0xD8) {
        return DecodeJpeg(data, size, out);
    }
    // Check TGA footer or try decoding as TGA
    return DecodeTga(data, size, out);
}

void ApplyColorKeyAndBlitRgba(const uint8_t* src_rgba, uint32_t src_w, uint32_t src_h,
                              int32_t src_x, int32_t src_y, uint32_t src_rect_w, uint32_t src_rect_h,
                              uint8_t* dst_rgba, uint32_t dst_w, uint32_t dst_h,
                              int32_t dst_x, int32_t dst_y, uint32_t dst_rect_w, uint32_t dst_rect_h,
                              uint32_t color_key_argb) {
    if (!src_rgba || !dst_rgba || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) return;
    if (src_rect_w == 0 || src_rect_h == 0 || dst_rect_w == 0 || dst_rect_h == 0) return;

    const bool use_key = (color_key_argb != 0);
    const uint8_t key_a = static_cast<uint8_t>((color_key_argb >> 24) & 0xFFU);
    const uint8_t key_r = static_cast<uint8_t>((color_key_argb >> 16) & 0xFFU);
    const uint8_t key_g = static_cast<uint8_t>((color_key_argb >> 8) & 0xFFU);
    const uint8_t key_b = static_cast<uint8_t>(color_key_argb & 0xFFU);

    for (uint32_t dy = 0; dy < dst_rect_h; ++dy) {
        int32_t ty = dst_y + static_cast<int32_t>(dy);
        if (ty < 0 || static_cast<uint32_t>(ty) >= dst_h) continue;
        uint32_t sy_off = (dst_rect_h == src_rect_h)
            ? dy
            : static_cast<uint32_t>((static_cast<uint64_t>(dy) * src_rect_h) / dst_rect_h);
        int32_t sy = src_y + static_cast<int32_t>(sy_off);
        if (sy < 0 || static_cast<uint32_t>(sy) >= src_h) continue;

        const uint8_t* srow = src_rgba + static_cast<size_t>(sy) * src_w * 4;
        uint8_t* drow = dst_rgba + static_cast<size_t>(ty) * dst_w * 4;
        for (uint32_t dx = 0; dx < dst_rect_w; ++dx) {
            int32_t tx = dst_x + static_cast<int32_t>(dx);
            if (tx < 0 || static_cast<uint32_t>(tx) >= dst_w) continue;
            uint32_t sx_off = (dst_rect_w == src_rect_w)
                ? dx
                : static_cast<uint32_t>((static_cast<uint64_t>(dx) * src_rect_w) / dst_rect_w);
            int32_t sx = src_x + static_cast<int32_t>(sx_off);
            if (sx < 0 || static_cast<uint32_t>(sx) >= src_w) continue;

            uint8_t r = srow[static_cast<size_t>(sx) * 4 + 0];
            uint8_t g = srow[static_cast<size_t>(sx) * 4 + 1];
            uint8_t b = srow[static_cast<size_t>(sx) * 4 + 2];
            uint8_t a = srow[static_cast<size_t>(sx) * 4 + 3];
            if (use_key && r == key_r && g == key_g && b == key_b && (key_a == 0 || a == key_a)) {
                r = 0;
                g = 0;
                b = 0;
                a = 0;
            }
            size_t di = static_cast<size_t>(tx) * 4;
            drow[di + 0] = r;
            drow[di + 1] = g;
            drow[di + 2] = b;
            drow[di + 3] = a;
        }
    }
}

}  // namespace aetherwin
