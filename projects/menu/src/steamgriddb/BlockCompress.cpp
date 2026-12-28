#include "BlockCompress.hpp"

#include <algorithm>
#include <cstring>

namespace steamgriddb::artwork {
namespace {

int align4(int value) {
    return (value + 3) & ~3;
}

std::uint16_t toRgb565(int r, int g, int b) {
    return static_cast<std::uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void fromRgb565(std::uint16_t c, int& r, int& g, int& b) {
    r = ((c >> 11) & 31) * 255 / 31;
    g = ((c >> 5) & 63) * 255 / 63;
    b = (c & 31) * 255 / 31;
}

int dist2(int r0, int g0, int b0, int r1, int g1, int b1) {
    const int dr = r0 - r1;
    const int dg = g0 - g1;
    const int db = b0 - b1;
    return dr * dr + dg * dg + db * db;
}

void readBlock(const std::uint8_t* rgba, int width, int height,
               int bx, int by, std::uint8_t out[16][4]) {
    for (int y = 0; y < 4; ++y) {
        const int sy = std::min(height - 1, by * 4 + y);
        for (int x = 0; x < 4; ++x) {
            const int sx = std::min(width - 1, bx * 4 + x);
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(sy) * width + sx) * 4;
            std::uint8_t* d = out[y * 4 + x];
            d[0] = p[0];
            d[1] = p[1];
            d[2] = p[2];
            d[3] = p[3];
        }
    }
}

void encodeBc1Block(const std::uint8_t block[16][4], std::uint8_t out[8]) {
    int minL = 256, maxL = -1;
    int minC[3] = {255, 255, 255};
    int maxC[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const int r = block[i][0], g = block[i][1], b = block[i][2];
        const int l = r * 2 + g * 3 + b;
        if (l < minL) {
            minL = l;
            minC[0] = r; minC[1] = g; minC[2] = b;
        }
        if (l > maxL) {
            maxL = l;
            maxC[0] = r; maxC[1] = g; maxC[2] = b;
        }
    }
    std::uint16_t c0 = toRgb565(maxC[0], maxC[1], maxC[2]);
    std::uint16_t c1 = toRgb565(minC[0], minC[1], minC[2]);
    if (c0 < c1)
        std::swap(c0, c1);
    if (c0 == c1 && c0 < 0xFFFF)
        ++c0;

    int p[4][3];
    fromRgb565(c0, p[0][0], p[0][1], p[0][2]);
    fromRgb565(c1, p[1][0], p[1][1], p[1][2]);
    for (int c = 0; c < 3; ++c) {
        p[2][c] = (2 * p[0][c] + p[1][c]) / 3;
        p[3][c] = (p[0][c] + 2 * p[1][c]) / 3;
    }

    std::uint32_t indices = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 0;
        int bestD = dist2(block[i][0], block[i][1], block[i][2], p[0][0], p[0][1], p[0][2]);
        for (int k = 1; k < 4; ++k) {
            const int d = dist2(block[i][0], block[i][1], block[i][2], p[k][0], p[k][1], p[k][2]);
            if (d < bestD) {
                bestD = d;
                best = k;
            }
        }
        indices |= static_cast<std::uint32_t>(best) << (i * 2);
    }

    out[0] = static_cast<std::uint8_t>(c0 & 0xFF);
    out[1] = static_cast<std::uint8_t>(c0 >> 8);
    out[2] = static_cast<std::uint8_t>(c1 & 0xFF);
    out[3] = static_cast<std::uint8_t>(c1 >> 8);
    out[4] = static_cast<std::uint8_t>(indices);
    out[5] = static_cast<std::uint8_t>(indices >> 8);
    out[6] = static_cast<std::uint8_t>(indices >> 16);
    out[7] = static_cast<std::uint8_t>(indices >> 24);
}

struct BitWriter {
    std::uint8_t bytes[16]{};
    int bit = 0;

    void put(std::uint32_t value, int count) {
        for (int i = 0; i < count; ++i) {
            if (value & (1u << i))
                bytes[bit >> 3] |= static_cast<std::uint8_t>(1u << (bit & 7));
            ++bit;
        }
    }
};

int quantize7(int value, int pbit) {
    int q = (value - pbit + 1) >> 1;
    return std::clamp(q, 0, 127);
}

int expand7(int q, int pbit) {
    return (q << 1) | pbit;
}

void encodeBc7Mode6Block(const std::uint8_t block[16][4], std::uint8_t out[16]) {
    int minC[4] = {255, 255, 255, 255};
    int maxC[4] = {0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 4; ++c) {
            minC[c] = std::min(minC[c], static_cast<int>(block[i][c]));
            maxC[c] = std::max(maxC[c], static_cast<int>(block[i][c]));
        }
    }

    int bestP0 = 0, bestP1 = 0;
    int q0[4]{}, q1[4]{};
    int bestErr = 0x7fffffff;
    for (int p0 = 0; p0 <= 1; ++p0) {
        for (int p1 = 0; p1 <= 1; ++p1) {
            int cand0[4], cand1[4], err = 0;
            for (int c = 0; c < 4; ++c) {
                cand0[c] = quantize7(minC[c], p0);
                cand1[c] = quantize7(maxC[c], p1);
                err += std::abs(expand7(cand0[c], p0) - minC[c]);
                err += std::abs(expand7(cand1[c], p1) - maxC[c]);
            }
            if (err < bestErr) {
                bestErr = err;
                bestP0 = p0;
                bestP1 = p1;
                std::memcpy(q0, cand0, sizeof(q0));
                std::memcpy(q1, cand1, sizeof(q1));
            }
        }
    }

    int e0[4], e1[4];
    for (int c = 0; c < 4; ++c) {
        e0[c] = expand7(q0[c], bestP0);
        e1[c] = expand7(q1[c], bestP1);
    }

    int indices[16];
    for (int i = 0; i < 16; ++i) {
        int best = 0;
        int bestD = 0x7fffffff;
        for (int k = 0; k < 16; ++k) {
            int d = 0;
            for (int c = 0; c < 4; ++c) {
                const int v = e0[c] + ((e1[c] - e0[c]) * k) / 15;
                const int diff = v - block[i][c];
                d += diff * diff;
            }
            if (d < bestD) {
                bestD = d;
                best = k;
            }
        }
        indices[i] = best;
    }

    // Anchor index must have MSB clear; swap endpoints if needed.
    if (indices[0] >= 8) {
        for (int c = 0; c < 4; ++c)
            std::swap(q0[c], q1[c]);
        std::swap(bestP0, bestP1);
        for (int i = 0; i < 16; ++i)
            indices[i] = 15 - indices[i];
    }

    BitWriter bits;
    bits.put(0, 6);
    bits.put(1, 1); // mode 6
    for (int c = 0; c < 4; ++c) {
        bits.put(static_cast<std::uint32_t>(q0[c]), 7);
        bits.put(static_cast<std::uint32_t>(q1[c]), 7);
    }
    bits.put(static_cast<std::uint32_t>(bestP0), 1);
    bits.put(static_cast<std::uint32_t>(bestP1), 1);
    bits.put(static_cast<std::uint32_t>(indices[0]), 3);
    for (int i = 1; i < 16; ++i)
        bits.put(static_cast<std::uint32_t>(indices[i]), 4);
    std::memcpy(out, bits.bytes, 16);
}

} // namespace

bool rgbaHasTransparency(const std::uint8_t* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0)
        return false;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    for (std::size_t i = 0; i < count; ++i) {
        if (rgba[i * 4 + 3] != 255)
            return true;
    }
    return false;
}

CompressedImage compressRgba(const std::uint8_t* rgba, int width, int height) {
    CompressedImage out;
    if (!rgba || width <= 0 || height <= 0)
        return out;

    out.width = width;
    out.height = height;
    out.gpuWidth = align4(width);
    out.gpuHeight = align4(height);
    // BC1's 4-color RGB565 blocks showed as 8-bit posterization on single-row
    // faces. Keep every poster on BC7 until that quality pass is settled.
    constexpr bool kUseBc1ForOpaque = false;
    const bool alpha = rgbaHasTransparency(rgba, width, height);
    const bool useBc1 = kUseBc1ForOpaque && !alpha;
    out.format = useBc1 ? BlockFormat::Bc1 : BlockFormat::Bc7;

    const int blocksX = out.gpuWidth / 4;
    const int blocksY = out.gpuHeight / 4;
    const int blockBytes = useBc1 ? 8 : 16;
    out.blocks.resize(static_cast<std::size_t>(blocksX) * blocksY * blockBytes);

    std::uint8_t pixels[16][4];
    for (int by = 0; by < blocksY; ++by) {
        for (int bx = 0; bx < blocksX; ++bx) {
            readBlock(rgba, width, height, bx, by, pixels);
            std::uint8_t* dst = out.blocks.data()
                + (static_cast<std::size_t>(by) * blocksX + bx) * blockBytes;
            if (useBc1)
                encodeBc1Block(pixels, dst);
            else
                encodeBc7Mode6Block(pixels, dst);
        }
    }
    return out;
}

} // namespace steamgriddb::artwork
