// Included from Texture.cpp / Texture_sdl2.cpp after STB_IMAGE_IMPLEMENTATION
// so stbi__gif_load_next and friends are visible in this TU.

#include <nxui/core/GifDecode.hpp>

#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace nxui::gif {
namespace {

bool readU16(const std::uint8_t* data, std::size_t size, std::size_t& i, int& out) {
    if (i + 2 > size)
        return false;
    out = data[i] | (data[i + 1] << 8);
    i += 2;
    return true;
}

bool skipSubBlocks(const std::uint8_t* data, std::size_t size, std::size_t& i) {
    while (i < size) {
        const std::uint8_t len = data[i++];
        if (len == 0)
            return true;
        if (i + len > size)
            return false;
        i += len;
    }
    return false;
}

} // namespace

bool probe(const std::uint8_t* data, std::size_t size, Info& out) {
    out = {};
    if (!data || size < 13)
        return false;
    if (std::memcmp(data, "GIF87a", 6) != 0 && std::memcmp(data, "GIF89a", 6) != 0)
        return false;

    std::size_t i = 6;
    int w = 0, h = 0;
    if (!readU16(data, size, i, w) || !readU16(data, size, i, h))
        return false;
    if (w <= 0 || h <= 0)
        return false;

    const std::uint8_t packed = data[i++];
    i += 2; // background + aspect
    if (i > size)
        return false;
    if (packed & 0x80) {
        const int gctBytes = 3 * (1 << ((packed & 0x07) + 1));
        if (i + static_cast<std::size_t>(gctBytes) > size)
            return false;
        i += static_cast<std::size_t>(gctBytes);
    }

    int frames = 0;
    while (i < size) {
        const std::uint8_t block = data[i++];
        if (block == 0x3B)
            break;
        if (block == 0x21) {
            if (i >= size)
                return false;
            ++i; // extension label
            if (!skipSubBlocks(data, size, i))
                return false;
            continue;
        }
        if (block == 0x2C) {
            if (i + 9 > size)
                return false;
            const std::uint8_t ipacked = data[i + 8];
            i += 9;
            if (ipacked & 0x80) {
                const int lctBytes = 3 * (1 << ((ipacked & 0x07) + 1));
                if (i + static_cast<std::size_t>(lctBytes) > size)
                    return false;
                i += static_cast<std::size_t>(lctBytes);
            }
            if (i >= size)
                return false;
            ++i; // LZW minimum code size
            if (!skipSubBlocks(data, size, i))
                return false;
            ++frames;
            continue;
        }
        return false;
    }

    if (frames <= 0)
        return false;
    out.width = w;
    out.height = h;
    out.frameCount = frames;
    return true;
}

bool decode(const std::uint8_t* data, std::size_t size,
            const std::function<bool(const std::uint8_t*, int, int, int, int)>& onFrame) {
    if (!data || size == 0 || !onFrame)
        return false;

    stbi__context s;
    stbi__start_mem(&s, data, static_cast<int>(size));
    if (!stbi__gif_test(&s))
        return false;

    stbi__gif g;
    std::memset(&g, 0, sizeof(g));
    int comp = 0;
    stbi_uc* twoBack = nullptr;
    stbi_uc* prevCopy = nullptr;
    stbi_uc* twoBackCopy = nullptr;
    int index = 0;
    bool ok = true;

    for (;;) {
        stbi_uc* u = stbi__gif_load_next(&s, &g, &comp, 4, twoBack);
        if (u == reinterpret_cast<stbi_uc*>(&s))
            u = nullptr;
        if (!u)
            break;

        const int delayMs = g.delay > 0 ? g.delay : 100;
        if (!onFrame(u, g.w, g.h, delayMs, index)) {
            ok = true; // caller stopped early — still a successful stream
            break;
        }
        ++index;

        const int stride = g.w * g.h * 4;
        if (stride <= 0) {
            ok = false;
            break;
        }

        // Keep previous / two-back canvases for disposal method 3.
        if (!prevCopy) {
            prevCopy = static_cast<stbi_uc*>(STBI_MALLOC(static_cast<std::size_t>(stride)));
            if (!prevCopy) {
                ok = false;
                break;
            }
            std::memcpy(prevCopy, u, static_cast<std::size_t>(stride));
            twoBack = nullptr;
        } else {
            if (!twoBackCopy) {
                twoBackCopy = static_cast<stbi_uc*>(STBI_MALLOC(static_cast<std::size_t>(stride)));
                if (!twoBackCopy) {
                    ok = false;
                    break;
                }
            }
            std::memcpy(twoBackCopy, prevCopy, static_cast<std::size_t>(stride));
            std::memcpy(prevCopy, u, static_cast<std::size_t>(stride));
            twoBack = twoBackCopy;
        }
    }

    STBI_FREE(g.out);
    STBI_FREE(g.history);
    STBI_FREE(g.background);
    STBI_FREE(prevCopy);
    STBI_FREE(twoBackCopy);
    return ok && index > 0;
}

} // namespace nxui::gif
