#include "SidebarAnimation.hpp"
#include "core/ChunkedIo.hpp"
#include "core/DebugLog.hpp"
#include <nxui/core/GifDecode.hpp>
#include <webp/demux.h>
#include <fstream>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

// Wireframe loaders (white-on-dark) often ship with opaque near-black fills that
// draw as a white blob under straight-alpha blending. If the frame lacks real
// transparency, rebuild alpha from luma and force line RGB to white.
void repairWireframeAlpha(std::uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0)
        return;
    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    std::size_t transparent = 0;
    const std::size_t step = std::max<std::size_t>(1u, count / 256u);
    for (std::size_t i = 0; i < count; i += step) {
        if (rgba[i * 4u + 3u] < 16u)
            ++transparent;
    }
    if (transparent > 8u)
        return; // already has a usable alpha hole

    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* p = rgba + i * 4u;
        const int luma = (static_cast<int>(p[0]) * 3 + static_cast<int>(p[1]) * 4
                          + static_cast<int>(p[2])) / 8;
        if (luma < 28) {
            p[0] = p[1] = p[2] = p[3] = 0;
        } else {
            p[0] = p[1] = p[2] = 255;
            p[3] = static_cast<std::uint8_t>(std::min(255, luma + 40));
        }
    }
}

} // namespace

bool SidebarAnimation::load(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                            const std::string& webpPath,
                            int maximumSide,
                            std::size_t maximumGpuBytes) {
    m_frames.clear();
    m_durationsMs.clear();
    m_frameIndex  = 0;
    m_elapsedMs   = 0.f;

    std::ifstream input(webpPath, std::ios::binary | std::ios::ate);
    if (!input.is_open()) {
        DebugLog::log("[sidebar-anim] not found: %s", webpPath.c_str());
        return false;
    }

    const std::streamoff sz = input.tellg();
    if (sz <= 0 || sz > (16ll << 20))
        return false;
    input.seekg(0, std::ios::beg);

    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    if (!switchu::io::readChunked(input, bytes.data(), bytes.size()))
        return false;

    std::string lowerPath = webpPath;
    std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (lowerPath.ends_with(".gif")) {
        nxui::gif::Info info;
        if (!nxui::gif::probe(bytes.data(), bytes.size(), info)) {
            DebugLog::log("[sidebar-anim] GIF probe failed: %s", webpPath.c_str());
            return false;
        }
        constexpr std::int64_t kMaxPixels = 3840ll * 2160ll;
        if (static_cast<std::int64_t>(info.width) * info.height > kMaxPixels) {
            DebugLog::log("[sidebar-anim] refused GIF %dx%d (>%dx%d): %s",
                          info.width, info.height, 3840, 2160, webpPath.c_str());
            return false;
        }

        const bool stillOnly = info.frameCount > 1000;
        if (stillOnly) {
            DebugLog::log("[sidebar-anim] %d GIF frames > 1000; still first frame: %s",
                          info.frameCount, webpPath.c_str());
        }

        const int uploadSideLimit = maximumSide > 0 ? maximumSide : 384;
        int uploadWidth = info.width;
        int uploadHeight = info.height;
        if (uploadWidth > uploadSideLimit || uploadHeight > uploadSideLimit) {
            const float scale = std::min(
                static_cast<float>(uploadSideLimit) / uploadWidth,
                static_cast<float>(uploadSideLimit) / uploadHeight);
            uploadWidth = std::max(1, static_cast<int>(std::round(uploadWidth * scale)));
            uploadHeight = std::max(1, static_cast<int>(std::round(uploadHeight * scale)));
        }
        const std::size_t uploadBudget = maximumGpuBytes > 0
            ? maximumGpuBytes : 12u * 1024u * 1024u;
        const std::size_t bytesPerFrame = static_cast<std::size_t>(uploadWidth) *
            uploadHeight * 4u;
        const int framesToUpload = stillOnly ? 1 : std::min(info.frameCount, static_cast<int>(
            std::max<std::size_t>(1u, uploadBudget /
                std::max<std::size_t>(1u, bytesPerFrame))));

        std::vector<std::uint8_t> scaled(bytesPerFrame);
        m_frames.reserve(static_cast<std::size_t>(framesToUpload));
        m_durationsMs.reserve(static_cast<std::size_t>(framesToUpload));

        int keepCursor = 0;
        int durationAccum = 0;
        bool holding = false;
        bool uploadOk = true;

        const bool streamed = nxui::gif::decode(
            bytes.data(), bytes.size(),
            [&](const std::uint8_t* rgba, int width, int height, int delayMs, int index) {
                if (!uploadOk)
                    return false;
                if (stillOnly) {
                    if (index > 0)
                        return false;
                } else if (keepCursor >= framesToUpload) {
                    return false;
                }

                const int sourceFrame = keepCursor * info.frameCount / framesToUpload;
                const int nextSourceFrame = (keepCursor + 1) * info.frameCount / framesToUpload;

                if (index == sourceFrame) {
                    if (uploadWidth != width || uploadHeight != height) {
                        for (int y = 0; y < uploadHeight; ++y) {
                            const int sourceY = y * height / uploadHeight;
                            for (int x = 0; x < uploadWidth; ++x) {
                                const int sourceX = x * width / uploadWidth;
                                const auto* pixel = rgba +
                                    (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                                auto* target = scaled.data() +
                                    (static_cast<std::size_t>(y) * uploadWidth + x) * 4u;
                                std::copy_n(pixel, 4, target);
                            }
                        }
                    } else {
                        std::memcpy(scaled.data(), rgba, bytesPerFrame);
                    }
                    durationAccum = delayMs;
                    holding = true;
                } else if (holding && index > sourceFrame && index < nextSourceFrame) {
                    durationAccum += delayMs;
                }

                if (holding && (index + 1 >= nextSourceFrame || stillOnly)) {
                    repairWireframeAlpha(scaled.data(), uploadWidth, uploadHeight);
                    nxui::Texture texture;
                    if (!texture.loadFromPixels(
                            gpu, ren, scaled.data(), uploadWidth, uploadHeight)) {
                        uploadOk = false;
                        return false;
                    }
                    m_frames.push_back(std::move(texture));
                    m_durationsMs.push_back(std::max(20, durationAccum));
                    ++keepCursor;
                    holding = false;
                    durationAccum = 0;
                    if (stillOnly || keepCursor >= framesToUpload)
                        return false;
                }
                return true;
            });

        if (!streamed || m_frames.empty()) {
            m_frames.clear();
            m_durationsMs.clear();
            if (!streamed)
                DebugLog::log("[sidebar-anim] GIF decode failed: %s", webpPath.c_str());
            return false;
        }
        DebugLog::log("[sidebar-anim] loaded GIF frames=%d/%d size=%dx%d from %s",
                      static_cast<int>(m_frames.size()), info.frameCount,
                      uploadWidth, uploadHeight, webpPath.c_str());
        return true;
    }

    WebPData webpData;
    webpData.bytes = bytes.data();
    webpData.size  = bytes.size();

    WebPAnimDecoderOptions opts;
    if (!WebPAnimDecoderOptionsInit(&opts)) return false;
    opts.color_mode = MODE_RGBA;

    WebPAnimDecoder* dec = WebPAnimDecoderNew(&webpData, &opts);
    if (!dec) return false;

    WebPAnimInfo info;
    if (!WebPAnimDecoderGetInfo(dec, &info) ||
        info.canvas_width <= 0 || info.canvas_height <= 0) {
        WebPAnimDecoderDelete(dec);
        return false;
    }

    constexpr int kHardMaxSide = 2048;
    if (static_cast<int>(info.canvas_width)  > kHardMaxSide ||
        static_cast<int>(info.canvas_height) > kHardMaxSide) {
        DebugLog::log("[sidebar-anim] canvas too large (%dx%d)",
                      info.canvas_width, info.canvas_height);
        WebPAnimDecoderDelete(dec);
        return false;
    }

    const int uploadSideLimit = maximumSide > 0 ? maximumSide : 64;
    int uploadW = static_cast<int>(info.canvas_width);
    int uploadH = static_cast<int>(info.canvas_height);
    bool needScale = (uploadW > uploadSideLimit || uploadH > uploadSideLimit);
    if (needScale) {
        float scale = std::min(static_cast<float>(uploadSideLimit) / uploadW,
                               static_cast<float>(uploadSideLimit) / uploadH);
        uploadW = std::max(1, static_cast<int>(std::round(uploadW * scale)));
        uploadH = std::max(1, static_cast<int>(std::round(uploadH * scale)));
    }

    std::vector<uint8_t> scaledBuf;
    if (needScale)
        scaledBuf.resize(static_cast<size_t>(uploadW) * uploadH * 4u);

    const size_t uploadBudget = maximumGpuBytes > 0
        ? maximumGpuBytes : 2u * 1024u * 1024u;
    size_t bytesPerFrame = static_cast<size_t>(uploadW) * uploadH * 4u;
    size_t maxFrames = std::max<size_t>(1u, uploadBudget /
        std::max<size_t>(1u, bytesPerFrame));
    size_t reserve   = std::min<size_t>(maxFrames, std::max<size_t>(1u, info.frame_count));
    m_frames.reserve(reserve);
    m_durationsMs.reserve(reserve);

    int prevTs = 0;
    std::size_t decodedIndex = 0;
    std::size_t selectedFrames = 0;
    while (WebPAnimDecoderHasMoreFrames(dec)) {
        uint8_t* rgba = nullptr;
        int timestamp  = 0;
        if (!WebPAnimDecoderGetNext(dec, &rgba, &timestamp) || !rgba)
            break;

        int durationMs = timestamp - prevTs;
        if (durationMs <= 0) durationMs = 1;
        prevTs = timestamp;
        const std::size_t selectedIndex = selectedFrames < reserve
            ? selectedFrames * static_cast<std::size_t>(info.frame_count) / reserve
            : static_cast<std::size_t>(info.frame_count);
        const bool uploadFrame = decodedIndex == selectedIndex;
        ++decodedIndex;
        if (!uploadFrame) {
            if (!m_durationsMs.empty())
                m_durationsMs.back() += durationMs;
            continue;
        }

        // Always copy into a mutable buffer so we can repair alpha in-place.
        if (scaledBuf.size() < bytesPerFrame)
            scaledBuf.resize(bytesPerFrame);
        if (needScale) {
            for (int y = 0; y < uploadH; ++y) {
                int srcY = (y * static_cast<int>(info.canvas_height)) / uploadH;
                const uint8_t* srcRow = rgba + static_cast<size_t>(srcY) * info.canvas_width * 4u;
                uint8_t* dstRow = scaledBuf.data() + static_cast<size_t>(y) * uploadW * 4u;
                for (int x = 0; x < uploadW; ++x) {
                    int srcX = (x * static_cast<int>(info.canvas_width)) / uploadW;
                    const uint8_t* s = srcRow + static_cast<size_t>(srcX) * 4u;
                    uint8_t* d = dstRow + static_cast<size_t>(x) * 4u;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                }
            }
        } else {
            std::memcpy(scaledBuf.data(), rgba, bytesPerFrame);
        }
        repairWireframeAlpha(scaledBuf.data(), uploadW, uploadH);
        const uint8_t* uploadPixels = scaledBuf.data();

        nxui::Texture tex;
        if (tex.loadFromPixels(gpu, ren, uploadPixels, uploadW, uploadH)) {
            m_frames.push_back(std::move(tex));
            m_durationsMs.push_back(durationMs);
            ++selectedFrames;
        } else {
            DebugLog::log("[sidebar-anim] frame upload failed at %d",
                          static_cast<int>(m_frames.size()));
            break;
        }
    }

    WebPAnimDecoderDelete(dec);

    if (m_frames.empty()) {
        DebugLog::log("[sidebar-anim] decode failed: %s", webpPath.c_str());
        return false;
    }
    if (!m_durationsMs.empty() && m_durationsMs[0] <= 0)
        m_durationsMs[0] = 1;

    DebugLog::log("[sidebar-anim] loaded %d/%d frames (%dx%d -> %dx%d) from %s",
                  static_cast<int>(m_frames.size()), info.frame_count,
                  info.canvas_width, info.canvas_height, uploadW, uploadH,
                  webpPath.c_str());
    return true;
}

void SidebarAnimation::update(float dt, bool focused) {
    if (!focused || m_frames.empty()) {
        m_frameIndex  = 0;
        m_elapsedMs   = 0.f;
        return;
    }

    m_elapsedMs += dt * 1000.f;
    while (m_elapsedMs >= static_cast<float>(m_durationsMs[m_frameIndex])) {
        m_elapsedMs -= static_cast<float>(m_durationsMs[m_frameIndex]);
        m_frameIndex = (m_frameIndex + 1) % static_cast<int>(m_frames.size());
    }
}

nxui::Texture* SidebarAnimation::currentFrame() {
    if (m_frames.empty()) return nullptr;
    return &m_frames[m_frameIndex];
}

void SidebarAnimation::reset() {
    m_frameIndex = 0;
    m_elapsedMs  = 0.f;
}

void SidebarAnimation::clear() {
    m_frames.clear();
    m_frames.shrink_to_fit();
    m_durationsMs.clear();
    m_durationsMs.shrink_to_fit();
    m_frameIndex = 0;
    m_elapsedMs = 0.f;
}

bool SidebarAnimation::appendFrame(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                   const std::uint8_t* rgba,
                                   int width, int height, int durationMs) {
    if (!rgba || width <= 0 || height <= 0) return false;
    nxui::Texture texture;
    if (!texture.loadFromPixels(gpu, ren, rgba, width, height))
        return false;
    m_frames.push_back(std::move(texture));
    m_durationsMs.push_back(std::max(1, durationMs));
    return true;
}
