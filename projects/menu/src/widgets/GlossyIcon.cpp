#include "GlossyIcon.hpp"
#include "TrophyDraw.hpp"
#include "FolderPalette.hpp"
#include "FolderStyleDraw.hpp"
#include "core/FolderStore.hpp"
#include "core/WidgetStore.hpp"
#include "BatteryDrawing.hpp"
#include "core/DebugLog.hpp"
#include "core/UiMetrics.hpp"
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/GifDecode.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
struct WidgetGifDecodeState {
    std::vector<std::vector<std::uint8_t>> frames;
    std::vector<int> durationsMs;
    int width = 0;
    int height = 0;
    long decodeMilliseconds = 0;
    std::atomic<bool> cancelled{false};
};

namespace {

// Widget card caption: caption role from the type scale, shrunk to fit.
float fitHeaderScale(nxui::Font* font, const std::string& text, float maxWidth, float s) {
    float scale = ui::fontScale(ui::kCaptionPx, ui::kNormalFontPx) * s;
    if (font && !text.empty()) {
        const float w = font->measure(text).x;
        if (w > 0.f && w * scale > maxWidth)
            scale = std::max(0.40f * s, maxWidth / w);
    }
    return scale;
}

std::string ellipsize(nxui::Font* font, const std::string& text, float maxWidth) {
    if (!font || font->measure(text).x <= maxWidth) return text;
    std::string fitted = text;
    while (!fitted.empty() && font->measure(fitted + "...").x > maxWidth) {
        // Drop one whole UTF-8 character.
        while (!fitted.empty()
               && (static_cast<unsigned char>(fitted.back()) & 0xC0u) == 0x80u)
            fitted.pop_back();
        if (!fitted.empty()) fitted.pop_back();
    }
    return fitted + "...";
}

constexpr int kWidgetAnimationMaximumSide = 192;
constexpr std::size_t kWidgetAnimationGpuBytes = 1u * 1024u * 1024u;

bool hasGifExtension(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return path.ends_with(".gif");
}

nxui::Rect centeredCoverSource(const nxui::Texture& texture,
                               const nxui::Rect& destination) {
    const float sourceWidth = static_cast<float>(texture.width());
    const float sourceHeight = static_cast<float>(texture.height());
    if (sourceWidth <= 0.f || sourceHeight <= 0.f ||
        destination.width <= 0.f || destination.height <= 0.f)
        return {0.f, 0.f, sourceWidth, sourceHeight};

    const float sourceAspect = sourceWidth / sourceHeight;
    const float targetAspect = destination.width / destination.height;
    if (sourceAspect > targetAspect) {
        const float croppedWidth = sourceHeight * targetAspect;
        return {(sourceWidth - croppedWidth) * 0.5f, 0.f,
                croppedWidth, sourceHeight};
    }
    const float croppedHeight = sourceWidth / targetAspect;
    return {0.f, (sourceHeight - croppedHeight) * 0.5f,
            sourceWidth, croppedHeight};
}

void decodeWidgetGif(const std::string& path,
                     const std::shared_ptr<WidgetGifDecodeState>& state) {
    if (!state || state->cancelled.load()) return;
    const auto started = std::chrono::steady_clock::now();
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input.is_open()) return;
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(64u * 1024u * 1024u)) return;
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size())) ||
        state->cancelled.load())
        return;

    nxui::gif::Info info;
    if (!nxui::gif::probe(bytes.data(), bytes.size(), info)) {
        DebugLog::log("[widget-gif] probe failed path=%s", path.c_str());
        return;
    }
    constexpr std::int64_t kMaxPixels = 3840ll * 2160ll;
    if (static_cast<std::int64_t>(info.width) * info.height > kMaxPixels) {
        DebugLog::log("[widget-gif] refused %dx%d (>%dx%d) path=%s",
                      info.width, info.height, 3840, 2160, path.c_str());
        return;
    }

    const bool stillOnly = info.frameCount > 1000;
    if (stillOnly) {
        DebugLog::log("[widget-gif] %d frames > 1000; keeping still first frame path=%s",
                      info.frameCount, path.c_str());
    }

    int outputWidth = info.width;
    int outputHeight = info.height;
    if (outputWidth > kWidgetAnimationMaximumSide ||
        outputHeight > kWidgetAnimationMaximumSide) {
        const float scale = std::min(
            static_cast<float>(kWidgetAnimationMaximumSide) / outputWidth,
            static_cast<float>(kWidgetAnimationMaximumSide) / outputHeight);
        outputWidth = std::max(1, static_cast<int>(std::round(outputWidth * scale)));
        outputHeight = std::max(1, static_cast<int>(std::round(outputHeight * scale)));
    }
    const std::size_t bytesPerFrame = static_cast<std::size_t>(outputWidth) *
        outputHeight * 4u;
    const int selectedFrameCount = stillOnly ? 1 : std::min(info.frameCount, static_cast<int>(
        std::max<std::size_t>(1u, kWidgetAnimationGpuBytes /
            std::max<std::size_t>(1u, bytesPerFrame))));

    state->width = outputWidth;
    state->height = outputHeight;
    state->frames.reserve(static_cast<std::size_t>(selectedFrameCount));
    state->durationsMs.reserve(static_cast<std::size_t>(selectedFrameCount));

    int keepCursor = 0;
    int durationAccum = 0;
    bool holding = false;
    std::vector<std::uint8_t> held(bytesPerFrame);

    const bool streamed = nxui::gif::decode(
        bytes.data(), bytes.size(),
        [&](const std::uint8_t* rgba, int width, int height, int delayMs, int index) {
            if (state->cancelled.load())
                return false;
            if (stillOnly) {
                if (index > 0)
                    return false;
            } else if (keepCursor >= selectedFrameCount) {
                return false;
            }

            const int sourceFrame = keepCursor * info.frameCount / selectedFrameCount;
            const int nextSourceFrame = (keepCursor + 1) * info.frameCount / selectedFrameCount;

            if (index == sourceFrame) {
                if (outputWidth == width && outputHeight == height) {
                    std::copy_n(rgba, bytesPerFrame, held.data());
                } else {
                    for (int y = 0; y < outputHeight; ++y) {
                        const int sourceY = y * height / outputHeight;
                        for (int x = 0; x < outputWidth; ++x) {
                            const int sourceX = x * width / outputWidth;
                            const auto* pixel = rgba +
                                (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                            auto* target = held.data() +
                                (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
                            std::copy_n(pixel, 4, target);
                        }
                    }
                }
                durationAccum = delayMs;
                holding = true;
            } else if (holding && index > sourceFrame && index < nextSourceFrame) {
                durationAccum += delayMs;
            }

            if (holding && (index + 1 >= nextSourceFrame || stillOnly)) {
                state->frames.push_back(held);
                state->durationsMs.push_back(std::max(20, durationAccum));
                ++keepCursor;
                holding = false;
                durationAccum = 0;
                if (stillOnly || keepCursor >= selectedFrameCount)
                    return false;
            }
            return true;
        });

    if (!streamed || state->frames.empty() || state->cancelled.load()) {
        state->frames.clear();
        state->durationsMs.clear();
        if (!streamed && !state->cancelled.load())
            DebugLog::log("[widget-gif] decode failed path=%s", path.c_str());
    }
    state->decodeMilliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
}

enum class BatteryGlyphKind { Console, JoyLeft, JoyRight, Pro };

float textureAspect(nxui::Texture* tex, float fallback) {
    if (!tex || !tex->valid())
        return fallback;
    return static_cast<float>(tex->width()) /
        std::max(1.f, static_cast<float>(tex->height()));
}

nxui::Rect containIcon(const nxui::Vec2& center, float maxWidth, float maxHeight,
                       float aspect) {
    nxui::Rect iconRect{center.x - maxWidth * 0.5f,
                        center.y - maxHeight * 0.50f,
                        maxWidth, maxHeight};
    if (aspect > maxWidth / maxHeight) {
        iconRect.height = maxWidth / aspect;
        iconRect.y += (maxHeight - iconRect.height) * 0.5f;
    } else {
        iconRect.width = maxHeight * aspect;
        iconRect.x += (maxWidth - iconRect.width) * 0.5f;
    }
    return iconRect;
}

void drawSwitchAssembly(nxui::Renderer& ren, const nxui::Rect& bounds,
                        nxui::Texture* body, nxui::Texture* left,
                        nxui::Texture* right, const nxui::Color& bodyTint,
                        const nxui::Color& leftTint, const nxui::Color& rightTint) {
    // Tablet-only Console_Screen between independently tinted Joy-Cons.
    // Console.png draws the rails ~95% of the tablet height and centered;
    // standalone Joy-Con glyphs are taller, so match that composite ratio.
    constexpr float kJoyHeightFrac = 238.6f / 250.f;
    const float joyAspect = textureAspect(left, 194.f / 600.f);
    const float rightAspect = textureAspect(right, joyAspect);
    const float bodyAspect = textureAspect(body, 431.f / 250.f);
    float bodyH = bounds.height;
    float joyH = bodyH * kJoyHeightFrac;
    float joyW = joyH * joyAspect;
    float rightW = joyH * rightAspect;
    float bodyW = bodyH * bodyAspect;
    float gap = std::max(1.6f, bodyH * 0.028f);
    float width = joyW + rightW + bodyW + 2.f * gap;
    if (width > bounds.width && width > 1.f) {
        const float scale = bounds.width / width;
        bodyH *= scale;
        joyH *= scale;
        joyW *= scale;
        rightW *= scale;
        bodyW *= scale;
        gap *= scale;
        width = bounds.width;
    }
    const float x0 = bounds.x + (bounds.width - width) * 0.5f;
    const float bodyY = bounds.y + (bounds.height - bodyH) * 0.5f;
    const float joyY = bodyY + (bodyH - joyH) * 0.5f;
    if (left && left->valid())
        ren.drawTexture(left, {x0, joyY, joyW, joyH}, leftTint);
    if (body && body->valid())
        ren.drawTexture(body, {x0 + joyW + gap, bodyY, bodyW, bodyH}, bodyTint);
    if (right && right->valid())
        ren.drawTexture(right,
                        {x0 + joyW + gap + bodyW + gap, joyY, rightW, joyH},
                        rightTint);
}

void drawBatteryRing(nxui::Renderer& ren, const nxui::Vec2& center,
                     float radius, int percent, bool charging,
                     BatteryGlyphKind kind, nxui::Texture* deviceIcon,
                     const nxui::Color& deviceTint,
                     nxui::Texture* consoleBody, nxui::Texture* joyLeft,
                     nxui::Texture* joyRight, const nxui::Color& bodyTint,
                     const nxui::Color& railLeft, const nxui::Color& railRight,
                     nxui::Font* font, float opacity,
                     float percentY, float percentScale,
                     bool lightTheme) {
    constexpr int segments = 64;
    constexpr float tau = 6.28318530718f;
    constexpr float startAngle = -1.57079632679f;
    const float thickness = std::max(3.2f, radius * 0.075f);
    const float progress = std::clamp(percent / 100.f, 0.f, 1.f);
    const nxui::Color track = lightTheme
        ? nxui::Color(0.f, 0.f, 0.f, 0.16f * opacity)
        : nxui::Color::white().withAlpha(0.22f * opacity);
    const nxui::Color activeColor = percent <= 20
        ? nxui::Color(1.f, 0.32f, 0.28f, opacity)
        : nxui::Color(0.18f, 0.86f, 0.48f, opacity);
    const nxui::Color stage = lightTheme
        ? nxui::Color(0.f, 0.f, 0.f, 0.05f * opacity)
        : nxui::Color::white().withAlpha(0.08f * opacity);
    ren.drawCircle(center, std::max(1.f, radius - thickness), stage, 40);
    for (int i = 0; i < segments; ++i) {
        const float a0 = startAngle + tau * static_cast<float>(i) / segments;
        const float a1 = startAngle + tau * static_cast<float>(i + 1) / segments;
        ren.drawLine({center.x + std::cos(a0) * radius,
                      center.y + std::sin(a0) * radius},
                     {center.x + std::cos(a1) * radius,
                      center.y + std::sin(a1) * radius},
                     track, thickness);
    }
    if (progress > 0.f) {
        const int activeSegments = std::max(1,
            static_cast<int>(std::ceil(progress * segments)));
        for (int i = 0; i < activeSegments; ++i) {
            const float t0 = std::min(progress, static_cast<float>(i) / segments);
            const float t1 = std::min(progress, static_cast<float>(i + 1) / segments);
            const float a0 = startAngle + tau * t0;
            const float a1 = startAngle + tau * t1;
            ren.drawLine({center.x + std::cos(a0) * radius,
                          center.y + std::sin(a0) * radius},
                         {center.x + std::cos(a1) * radius,
                          center.y + std::sin(a1) * radius},
                         activeColor, thickness);
        }
        const float endAngle = startAngle + tau * progress;
        const float cap = thickness * 0.5f;
        ren.drawCircle({center.x, center.y - radius}, cap, activeColor, 16);
        ren.drawCircle({center.x + std::cos(endAngle) * radius,
                        center.y + std::sin(endAngle) * radius},
                       cap, activeColor, 16);
    }

    const nxui::Color tint = deviceTint.withAlpha(opacity);
    if (kind == BatteryGlyphKind::Console) {
        // Keep a clear air gap vs the ring (same breathing room as Joy-Cons).
        const nxui::Rect assembly{center.x - radius * 0.82f,
                                  center.y - radius * 0.34f,
                                  radius * 1.64f, radius * 0.68f};
        drawSwitchAssembly(ren, assembly, consoleBody, joyLeft, joyRight,
                           bodyTint.withAlpha(opacity),
                           railLeft.withAlpha(opacity),
                           railRight.withAlpha(opacity));
    } else if (deviceIcon && deviceIcon->valid()) {
        const bool landscape = kind == BatteryGlyphKind::Pro;
        const float maxWidth = radius * (landscape ? 1.58f : 0.58f);
        const float maxHeight = radius * (landscape ? 1.08f : 1.52f);
        const float aspect = textureAspect(deviceIcon, landscape ? 1.44f : 0.33f);
        ren.drawTexture(deviceIcon,
                        containIcon(center, maxWidth, maxHeight, aspect), tint);
    } else if (kind == BatteryGlyphKind::Pro) {
        const nxui::Rect hull{center.x - radius * 0.64f,
                              center.y - radius * 0.24f,
                              radius * 1.28f, radius * 0.48f};
        ren.drawRoundedRect(hull, tint, hull.height * 0.42f);
    } else {
        const float jw = radius * 0.42f;
        const float jh = radius * 1.28f;
        const nxui::Rect joy{center.x - jw * 0.5f, center.y - jh * 0.5f, jw, jh};
        ren.drawRoundedRect(joy, tint, jw * 0.46f);
    }
    // Console charging is already shown in the top HUD; keep the bolt for
    // controller rings only so the handheld glyph stays uncluttered.
    if (charging && kind != BatteryGlyphKind::Console) {
        const nxui::Rect bolt{center.x + radius * 0.42f,
                              center.y - radius * 0.62f,
                              radius * 0.22f, radius * 0.30f};
        switchu::battery_drawing::drawLightningBolt(
            ren, bolt, nxui::Color(1.f, 0.86f, 0.18f, opacity),
            nxui::Color(1.f, 0.64f, 0.08f, opacity * 0.72f),
            std::max(0.8f, radius * 0.018f));
    }
    if (font) {
        const std::string text = std::to_string(percent) + "%";
        const auto measured = font->measure(text);
        const nxui::Color textColor = lightTheme
            ? nxui::Color(0.12f, 0.14f, 0.18f, 0.92f * opacity)
            : nxui::Color::white().withAlpha(0.94f * opacity);
        ren.drawText(text,
                     {center.x - measured.x * percentScale * 0.5f, percentY}, font,
                     textColor, percentScale);
    }
}

} // namespace


GlossyIcon::GlossyIcon() {
    m_animScale.setImmediate(0.f);
    m_appearOpacity.setImmediate(0.f);
    m_focusScale.setImmediate(1.f);
    m_focusGlow.setImmediate(0.f);
    m_jiggleAmount.setImmediate(0.f);
    setCornerRadius(16.f);
    setPadding(8.f);
    setLiquidGlassEnabled(true);
    setBlurEnabled(false);
}

GlossyIcon::~GlossyIcon() {
    if (m_widgetGifDecode)
        m_widgetGifDecode->cancelled.store(true);
    // A mid-unwrap grid refresh used to destroy the icon before onDone ran,
    // leaving the title wrapped and looking like the A press was cancelled.
    completeGiftUnwrapNow();
}

void GlossyIcon::setWidgetData(switchu::widgets::WidgetType type,
                               int columns, int rows,
                               std::string primary, std::string secondary,
                               const std::string& assetPath,
                               nxui::GpuDevice* gpu, nxui::Renderer* renderer,
                               bool deferAssetLoad) {
    m_widgetType = type;
    m_widgetColumns = std::max(1, columns);
    m_widgetRows = std::max(1, rows);
    m_widgetPrimary = std::move(primary);
    m_widgetSecondary = std::move(secondary);
    if (m_widgetGifDecode)
        m_widgetGifDecode->cancelled.store(true);
    m_widgetGifDecode.reset();
    m_widgetGifDecodeFuture = {};
    m_widgetGifUploadIndex = 0;
    m_widgetAssetPath = assetPath;
    m_widgetAssetLoadAttempted = false;
    m_widgetTexture.reset();
    m_widgetAnimation.clear();
    m_widgetExternalTexture = nullptr;
    if (assetPath.empty() || !gpu || !renderer || deferAssetLoad) return;

    loadWidgetImageAsset(*gpu, *renderer);
}

bool GlossyIcon::isWidgetImageAssetLoaded() const {
    return m_widgetAnimation.hasFrames() ||
           (m_widgetTexture && m_widgetTexture->valid());
}

bool GlossyIcon::loadWidgetImageAsset(nxui::GpuDevice& gpu,
                                      nxui::Renderer& renderer) {
    if (m_widgetAssetPath.empty()) return false;
    if (isWidgetImageAssetLoaded()) return true;

    m_widgetAssetLoadAttempted = true;

    std::string extension = m_widgetAssetPath;
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if ((extension.ends_with(".webp") || extension.ends_with(".gif")) &&
        m_widgetAnimation.load(gpu, renderer, m_widgetAssetPath,
                               kWidgetAnimationMaximumSide,
                               kWidgetAnimationGpuBytes)) {
        if (m_widgetAnimation.frameCount() > 0) return true;
    }

    auto texture = std::make_unique<nxui::Texture>();
    if (texture->loadFromFile(gpu, renderer, m_widgetAssetPath, 512)) {
        m_widgetTexture = std::move(texture);
        return true;
    }
    return false;
}

bool GlossyIcon::startWidgetImageAssetLoad(nxui::ThreadPool& threadPool,
                                           nxui::GpuDevice& gpu,
                                           nxui::Renderer& renderer) {
    if (m_widgetAssetPath.empty() || isWidgetImageAssetLoaded() ||
        isWidgetImageAssetLoading())
        return false;
    if (!hasGifExtension(m_widgetAssetPath))
        return loadWidgetImageAsset(gpu, renderer);

    m_widgetAssetLoadAttempted = true;
    m_widgetGifUploadIndex = 0;
    auto state = std::make_shared<WidgetGifDecodeState>();
    m_widgetGifDecode = state;
    const std::string path = m_widgetAssetPath;
    m_widgetGifDecodeFuture = threadPool.submit(
        [state, path]() { decodeWidgetGif(path, state); });
    return true;
}

bool GlossyIcon::pollWidgetImageAssetLoad(nxui::GpuDevice& gpu,
                                          nxui::Renderer& renderer) {
    if (!m_widgetGifDecode) return false;
    if (m_widgetGifDecodeFuture.valid()) {
        if (m_widgetGifDecodeFuture.wait_for(std::chrono::seconds(0)) !=
            std::future_status::ready)
            return false;
        try {
            m_widgetGifDecodeFuture.get();
            DebugLog::log("[widget-gif] decoded frames=%d size=%dx%d in %ldms path=%s",
                          static_cast<int>(m_widgetGifDecode->frames.size()),
                          m_widgetGifDecode->width, m_widgetGifDecode->height,
                          m_widgetGifDecode->decodeMilliseconds,
                          m_widgetAssetPath.c_str());
        } catch (...) {
            m_widgetGifDecode->cancelled.store(true);
        }
    }

    auto state = m_widgetGifDecode;
    if (state->cancelled.load() || state->frames.empty() ||
        state->width <= 0 || state->height <= 0) {
        m_widgetGifDecode.reset();
        m_widgetGifUploadIndex = 0;
        return false;
    }
    if (m_widgetGifUploadIndex >= state->frames.size()) {
        m_widgetGifDecode.reset();
        m_widgetGifUploadIndex = 0;
        return false;
    }

    const std::size_t index = m_widgetGifUploadIndex;
    const bool uploaded = m_widgetAnimation.appendFrame(
        gpu, renderer, state->frames[index].data(),
        state->width, state->height, state->durationsMs[index]);
    if (!uploaded) {
        state->cancelled.store(true);
        m_widgetGifDecode.reset();
        m_widgetGifUploadIndex = 0;
        return false;
    }
    ++m_widgetGifUploadIndex;
    if (m_widgetGifUploadIndex >= state->frames.size()) {
        DebugLog::log("[widget-gif] upload complete frames=%d path=%s",
                      static_cast<int>(state->frames.size()),
                      m_widgetAssetPath.c_str());
        m_widgetGifDecode.reset();
        m_widgetGifUploadIndex = 0;
    }
    return true;
}

bool GlossyIcon::isWidgetImageAssetLoading() const {
    return static_cast<bool>(m_widgetGifDecode);
}

void GlossyIcon::allowWidgetImageAssetRetry() {
    if (!isWidgetImageAssetLoading())
        m_widgetAssetLoadAttempted = false;
}

bool GlossyIcon::unloadWidgetImageAsset() {
    const bool hadGpuAsset = isWidgetImageAssetLoaded();
    if (m_widgetGifDecode)
        m_widgetGifDecode->cancelled.store(true);
    m_widgetGifDecode.reset();
    m_widgetGifDecodeFuture = {};
    m_widgetGifUploadIndex = 0;
    m_widgetAnimation.clear();
    m_widgetTexture.reset();
    m_widgetExternalTexture = nullptr;
    m_widgetAssetLoadAttempted = false;
    return hadGpuAsset;
}

void GlossyIcon::setWidgetGameAssets(std::uint64_t titleId,
                                     const std::string& heroPath,
                                     const std::string& logoPath,
                                     const std::vector<std::uint8_t>& iconData,
                                     nxui::GpuDevice* gpu,
                                     nxui::Renderer* renderer) {
    m_widgetGameTitleId = titleId;
    m_widgetHeroTexture.reset();
    m_widgetLogoTexture.reset();
    m_widgetGameIconTexture.reset();
    m_widgetHero = nullptr;
    m_widgetLogo = nullptr;
    m_widgetGameIcon = nullptr;
    if (titleId == 0 || !gpu || !renderer) return;

    std::error_code error;
    if (!heroPath.empty() && std::filesystem::is_regular_file(heroPath, error)) {
        auto hero = std::make_unique<nxui::Texture>();
        if (hero->loadFromFile(*gpu, *renderer, heroPath, 640)) {
            m_widgetHeroTexture = std::move(hero);
            m_widgetHero = m_widgetHeroTexture.get();
        }
    }
    error.clear();
    if (!logoPath.empty() && std::filesystem::is_regular_file(logoPath, error)) {
        auto logo = std::make_unique<nxui::Texture>();
        if (logo->loadFromFile(*gpu, *renderer, logoPath, 384)) {
            m_widgetLogoTexture = std::move(logo);
            m_widgetLogo = m_widgetLogoTexture.get();
        }
    }
    if (!iconData.empty()) {
        auto gameIcon = std::make_unique<nxui::Texture>();
        if (gameIcon->loadFromMemory(*gpu, *renderer,
                                     iconData.data(), iconData.size(), 192)) {
            m_widgetGameIconTexture = std::move(gameIcon);
            m_widgetGameIcon = m_widgetGameIconTexture.get();
            m_tex = m_widgetGameIcon;
        }
    }
}

void GlossyIcon::setWidgetGameTextures(std::uint64_t titleId,
                                       nxui::Texture* hero,
                                       nxui::Texture* logo,
                                       nxui::Texture* gameIcon) {
    m_widgetGameTitleId = titleId;
    m_widgetHero = hero;
    m_widgetLogo = logo;
    m_widgetGameIcon = gameIcon;
    if (gameIcon) m_tex = gameIcon;
}

void GlossyIcon::copyWidgetPresentationFrom(GlossyIcon& source) {
    m_entryKind = source.m_entryKind;
    m_folderPreviewCount = source.m_folderPreviewCount;
    m_folderVisualSeed = source.m_folderVisualSeed;
    m_folderColorIndex = source.m_folderColorIndex;
    m_folderStyleIndex = source.m_folderStyleIndex;
    m_folderShowCover = source.m_folderShowCover;
    m_folderCover = source.m_folderCover;
    m_folderCoverIsPoster = source.m_folderCoverIsPoster;
    m_folderPeekComposite = source.m_folderPeekComposite;
    m_folderPeeks = source.m_folderPeeks;
    m_folderPeekCount = source.m_folderPeekCount;
    m_folderPeekColumns = source.m_folderPeekColumns;
    m_folderPeekRows = source.m_folderPeekRows;
    m_folderCoverTitleId = source.m_folderCoverTitleId;
    m_themeMode = source.m_themeMode;
    m_widgetType = source.m_widgetType;
    m_widgetColumns = source.m_widgetColumns;
    m_widgetRows = source.m_widgetRows;
    m_widgetPrimary = source.m_widgetPrimary;
    m_widgetSecondary = source.m_widgetSecondary;
    m_widgetHeader = source.m_widgetHeader;
    m_widgetProgress = source.m_widgetProgress;
    m_widgetLines = source.m_widgetLines;
    m_widgetFooter = source.m_widgetFooter;
    m_consoleBatteryPercent = source.m_consoleBatteryPercent;
    m_consoleBatteryCharging = source.m_consoleBatteryCharging;
    m_controllerBatteries = source.m_controllerBatteries;
    m_batteryConsoleIcon = source.m_batteryConsoleIcon;
    m_batteryJoyconLeftIcon = source.m_batteryJoyconLeftIcon;
    m_batteryJoyconRightIcon = source.m_batteryJoyconRightIcon;
    m_batteryProIcon = source.m_batteryProIcon;
    m_batteryRailLeft = source.m_batteryRailLeft;
    m_batteryRailRight = source.m_batteryRailRight;
    m_widgetGameTitleId = source.m_widgetGameTitleId;
    m_widgetHero = source.m_widgetHero;
    m_widgetLogo = source.m_widgetLogo;
    m_widgetGameIcon = source.m_widgetGameIcon;
    m_wideGameHero = source.m_wideGameHero;
    m_wideGameLogo = source.m_wideGameLogo;
    m_tallGamePoster = source.m_tallGamePoster;
    m_widgetExternalTexture = source.m_widgetAnimation.hasFrames()
        ? source.m_widgetAnimation.currentFrame()
        : source.m_widgetTexture.get();
    m_font = source.m_font;
    m_loadingColor = source.m_loadingColor;
    m_tex = source.m_tex;
    setBaseColor(source.baseColor());
}

void GlossyIcon::onFocusGained() {
    m_focused = true;
    m_focusScale.set(1.075f, 0.18f, nxui::Easing::outBack);
    m_focusGlow.set(1.f, 0.16f, nxui::Easing::outCubic);
}

void GlossyIcon::onFocusLost() {
    m_focused = false;
    m_focusScale.set(1.f, 0.20f, nxui::Easing::outCubic);
    m_focusGlow.set(0.f, 0.16f, nxui::Easing::outCubic);
}

void GlossyIcon::startAppear(float delay) {
    m_appearDelay = delay;
    m_appearTimer = 0.f;
    m_appearing   = true;
    m_disappearing = false;
    m_animScale.setImmediate(0.f);
    m_appearOpacity.setImmediate(0.f);
}

void GlossyIcon::startDisappear(const nxui::Rect& target, float delay, float dur) {
    m_appearing = false;
    m_disappearing = true;
    m_appearOrigin = target;
    m_hasAppearOrigin = true;
    m_animScale.set(0.f, dur, nxui::Easing::inCubic, delay);
    m_appearOpacity.set(0.f, dur, nxui::Easing::inCubic, delay);
}

void GlossyIcon::startGlideFrom(const nxui::Rect& from, float dur) {
    // Reuse the appear-origin plumbing: while an origin is armed the tile keeps
    // its full scale and simply lerps from that rect to its slot, so forcing the
    // opacity to 1 makes it a pure translation.
    m_appearing = false;
    m_disappearing = false;
    m_appearDelay = 0.f;
    m_appearTimer = 0.f;
    m_appearOrigin = from;
    m_hasAppearOrigin = true;
    m_appearOpacity.setImmediate(1.f);
    m_animScale.setImmediate(0.f);
    m_animScale.set(1.f, dur, nxui::Easing::outCubic);
}

void GlossyIcon::forceVisible() {
    m_appearing = false;
    m_disappearing = false;
    m_hasAppearOrigin = false;
    m_appearDelay = 0.f;
    m_appearTimer = 0.f;
    m_animScale.setImmediate(1.f);
    m_appearOpacity.setImmediate(1.f);
}

void GlossyIcon::setJiggle(bool on, float phaseSeed) {
    if (on && !m_jiggle)
        m_jigglePhase = 0.f;
    m_jiggle = on;
    m_jiggleSeed = phaseSeed;
    if (!on)
        m_jigglePulseRemain = 0.f;
    m_jiggleAmount.set(on ? 1.f : 0.f, 0.18f, nxui::Easing::outCubic);
}

void GlossyIcon::pulseJiggle(float seconds, float phaseSeed) {
    setJiggle(true, phaseSeed);
    m_jigglePulseRemain = std::max(0.05f, seconds);
}

void GlossyIcon::startGiftUnwrap(nxui::VoidCallback onDone,
                                 nxui::VoidCallback onBurst) {
    if (m_giftUnwrapActive)
        return;
    m_giftUnwrapActive = true;
    m_giftUnwrapRevealed = false;
    m_giftUnwrapBurstSpawned = false;
    m_giftUnwrapT = 0.f;
    m_giftFlash = 0.f;
    m_giftParticles.clear();
    m_onGiftUnwrapDone = std::move(onDone);
    m_onGiftUnwrapBurst = std::move(onBurst);
    // Same jiggle as non-focused tiles in move mode — gift only.
    setJiggle(true, 0.37f);
}

void GlossyIcon::completeGiftUnwrapNow() {
    if (!m_giftUnwrapActive)
        return;
    if (!m_giftUnwrapBurstSpawned && m_onGiftUnwrapBurst) {
        auto burst = std::move(m_onGiftUnwrapBurst);
        m_onGiftUnwrapBurst = {};
        burst();
    } else {
        m_onGiftUnwrapBurst = {};
    }
    if (!m_giftUnwrapRevealed && m_onGiftUnwrapDone) {
        auto cb = std::move(m_onGiftUnwrapDone);
        m_onGiftUnwrapDone = {};
        m_giftUnwrapRevealed = true;
        cb();
    } else {
        m_onGiftUnwrapDone = {};
    }
    m_giftUnwrapActive = false;
    m_giftUnwrapBurstSpawned = false;
    m_giftFlash = 0.f;
    m_giftParticles.clear();
    setJiggle(false);
}

void GlossyIcon::onContentUpdate(float dt) {
    if (m_appearing) {
        m_appearTimer += dt;
        if (m_appearTimer >= m_appearDelay) {
            m_appearing = false;
            m_animScale.set(1.f, 0.4f, nxui::Easing::outExpo);
            m_appearOpacity.set(1.f, 0.3f, nxui::Easing::outExpo);
        }
    }
    if (!m_motionPaused)
        m_suspendPulse += dt * 2.8f;
    if (!m_motionPaused && m_entryKind == GridEntryKind::Widget && m_widgetAnimation.hasFrames())
        m_widgetAnimation.update(dt, true);
    if (!m_motionPaused && (m_jiggle || m_jiggleAmount.value() > 0.001f))
        m_jigglePhase += dt;

    if (m_jigglePulseRemain > 0.f) {
        m_jigglePulseRemain -= dt;
        if (m_jigglePulseRemain <= 0.f) {
            m_jigglePulseRemain = 0.f;
            // Don't kill an in-progress gift wiggle that still owns jiggle.
            if (!(m_giftUnwrapActive && !m_giftUnwrapRevealed))
                setJiggle(false);
        }
    }

    if (m_giftFlash > 0.f)
        m_giftFlash = std::max(0.f, m_giftFlash - dt * 2.4f);

    if (m_giftUnwrapActive && !m_motionPaused) {
        constexpr float kBurstAt = 0.48f;
        constexpr float kRevealAt = 0.62f;
        constexpr float kDoneAt = 1.55f;
        m_giftUnwrapT += dt;

        if (!m_giftUnwrapBurstSpawned && m_giftUnwrapT >= kBurstAt) {
            m_giftUnwrapBurstSpawned = true;
            m_giftFlash = 1.f;
            setJiggle(false);
            if (m_onGiftUnwrapBurst) {
                auto burst = std::move(m_onGiftUnwrapBurst);
                m_onGiftUnwrapBurst = {};
                burst();
            }

            // Screen-filling burst — offsets from tile centre in layout px.
            const nxui::Color kConfetti[] = {
                {0.95f, 0.28f, 0.32f, 1.f},
                {0.98f, 0.78f, 0.22f, 1.f},
                {0.28f, 0.72f, 0.95f, 1.f},
                {0.42f, 0.88f, 0.45f, 1.f},
                {0.95f, 0.48f, 0.82f, 1.f},
                {1.00f, 1.00f, 1.00f, 1.f},
                {0.98f, 0.55f, 0.18f, 1.f},
                {0.55f, 0.40f, 0.98f, 1.f},
            };
            constexpr int kCount = 72;
            m_giftParticles.reserve(kCount);
            for (int i = 0; i < kCount; ++i) {
                GiftParticle p;
                const float t = static_cast<float>(i) / static_cast<float>(kCount);
                const float ang = t * 6.28318f
                    + 0.55f * std::sin(static_cast<float>(i) * 1.7f);
                // Fast ring + slower outer spray so pieces cross most of HOME.
                const float ring = (i % 3 == 0) ? 1.35f : 1.f;
                const float speed = (420.f + 480.f * std::fabs(std::sin(i * 2.1f + 0.4f))) * ring;
                p.x = 0.f;
                p.y = 0.f;
                p.vx = std::cos(ang) * speed;
                p.vy = std::sin(ang) * speed - 160.f
                    - 120.f * std::fabs(std::cos(i * 0.8f));
                p.maxLife = 0.85f + 0.55f * std::fabs(std::sin(i * 0.9f));
                p.life = p.maxLife;
                p.size = 7.f + 12.f * std::fabs(std::sin(i * 1.3f));
                p.spin = (std::sin(i * 2.7f) >= 0.f ? 1.f : -1.f)
                    * (10.f + 14.f * std::fabs(std::cos(i * 1.1f)));
                p.angle = ang;
                p.color = kConfetti[i % 8];
                m_giftParticles.push_back(p);
            }
        }

        for (auto& p : m_giftParticles) {
            if (p.life <= 0.f)
                continue;
            p.life -= dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.vy += 520.f * dt;
            p.vx *= (1.f - 0.35f * dt); // slight air drag
            p.angle += p.spin * dt;
        }

        if (!m_giftUnwrapRevealed && m_giftUnwrapT >= kRevealAt) {
            m_giftUnwrapRevealed = true;
            if (m_onGiftUnwrapDone) {
                auto cb = std::move(m_onGiftUnwrapDone);
                m_onGiftUnwrapDone = {};
                cb();
            }
        }
        if (m_giftUnwrapT >= kDoneAt) {
            m_giftUnwrapActive = false;
            m_giftUnwrapBurstSpawned = false;
            m_giftFlash = 0.f;
            m_giftParticles.clear();
        }
    }
}

void GlossyIcon::onRender(nxui::Renderer& ren) {
    float externalScale = scale();
    float focusS = m_focusScale.value();
    float appear = m_animScale.value();
    float a = m_appearOpacity.value();

    nxui::Rect savedRect = m_rect;
    nxui::Rect base = savedRect;
    float s;
    if (m_hasAppearOrigin) {
        if (appear >= 0.999f && !m_disappearing)
            m_hasAppearOrigin = false;
        base = nxui::Rect::lerp(m_appearOrigin, savedRect, appear);
        s = externalScale * focusS;
    } else {
        s = appear * externalScale * focusS;
    }
    if (s < 0.01f || a < 0.01f) return;

    nxui::Rect drawRect = base;
    if (std::abs(s - 1.f) > 0.001f) {
        float w = base.width * s;
        float h = base.height * s;
        drawRect.x = base.x + (base.width - w) * 0.5f;
        drawRect.y = base.y + (base.height - h) * 0.5f;
        drawRect.width = w;
        drawRect.height = h;
    }

    const float jig = m_jiggleAmount.value();
    if (jig > 0.001f) {
        // Identical to move-mode adjacent-tile jiggle (gift only — no neighbors).
        const float p = m_jigglePhase;
        const float sq = std::sin(p * 10.2f + m_jiggleSeed * 2.3f);
        const float jw = drawRect.width  * (1.f + 0.012f * jig * sq);
        const float jh = drawRect.height * (1.f - 0.012f * jig * sq);
        drawRect.x += (drawRect.width  - jw) * 0.5f
                    + 2.2f * jig * std::sin(p * 9.0f  + m_jiggleSeed);
        drawRect.y += (drawRect.height - jh) * 0.5f
                    + 1.8f * jig * std::sin(p * 11.3f + m_jiggleSeed * 1.7f);
        drawRect.width  = jw;
        drawRect.height = jh;
    }

    // Big pop right as the wrap bursts.
    if (m_giftUnwrapActive && !m_giftUnwrapRevealed && m_giftUnwrapT >= 0.42f) {
        const float u = std::clamp((m_giftUnwrapT - 0.42f) / 0.20f, 0.f, 1.f);
        const float pop = 1.f + 0.48f * std::sin(u * 3.14159f);
        const float pw = drawRect.width * pop;
        const float ph = drawRect.height * pop;
        drawRect.x += (drawRect.width - pw) * 0.5f;
        drawRect.y += (drawRect.height - ph) * 0.5f;
        drawRect.width = pw;
        drawRect.height = ph;
    }

    if (drawRect.x != savedRect.x || drawRect.y != savedRect.y ||
        drawRect.width != savedRect.width || drawRect.height != savedRect.height) {
        m_rect = drawRect;
    }
    setScale(1.f);
    float savedShade = liquidGlassShade();
    // Gift art should stay bright — skip the dimmed "not launchable" glass shade.
    setLiquidGlassShade((m_notLaunchable && !m_gifted) ? 0.58f : 0.0f);

    float savedOp = m_opacity;
    m_opacity = a * savedOp;

    ren.drawRoundedRect({drawRect.x + 1.f, drawRect.y + 6.f,
                         drawRect.width, drawRect.height},
                        nxui::Color(0.02f, 0.04f, 0.06f,
                                    (m_entryKind == GridEntryKind::Empty ? 0.12f : 0.20f) * m_opacity),
                        cornerRadius() + 1.f);

    // Portrait: empty cells must stay see-through so wara-wara passes behind
    // the plate. Liquid-glass capture UVs smear under orthoPortrait; skip the
    // acrylic path and draw a light translucent plate onto the live FB.
    const bool portraitLayout =
        ren.layoutOrientation() == nxui::DisplayOrientation::Rot90
        || ren.layoutOrientation() == nxui::DisplayOrientation::Rot270;
    const bool emptyPortraitPassThrough =
        m_entryKind == GridEntryKind::Empty && portraitLayout;
    const bool savedLg = liquidGlassEnabled();
    const bool savedLgShader = liquidGlassShaderEnabled();
    if (emptyPortraitPassThrough) {
        setLiquidGlassEnabled(false);
        setLiquidGlassShaderEnabled(false);
        const nxui::Color plate = baseColor().withAlpha(
            std::min(0.22f, std::max(0.10f, baseColor().a)) * m_opacity);
        ren.drawRoundedRect(drawRect, plate, cornerRadius());
        if (borderColor().a > 0.01f)
            ren.drawRoundedRectOutline(drawRect,
                borderColor().withAlpha(borderColor().a * 0.80f * m_opacity),
                cornerRadius(), std::max(1.f, borderWidth()));
        if (highlightColor().a > 0.01f)
            ren.drawRoundedRectOutline(drawRect.shrunk(1.f),
                highlightColor().withAlpha(highlightColor().a * 0.55f * m_opacity),
                std::max(0.f, cornerRadius() - 1.f), 1.f);
    } else {
        nxui::GlassWidget::onRender(ren);
    }

    const float cx = drawRect.x + drawRect.width * 0.5f;
    const float cy = drawRect.y + drawRect.height * 0.5f;

    // Expanding flash ring at the burst — sells the "pop".
    if (m_giftFlash > 0.01f) {
        const float flashT = 1.f - m_giftFlash;
        const float ringR = std::max(drawRect.width, drawRect.height)
            * (0.35f + 1.8f * flashT);
        const float ringA = 0.55f * m_giftFlash * a;
        ren.drawCircle({cx, cy}, ringR,
                       nxui::Color::white().withAlpha(ringA * 0.22f));
        ren.drawRoundedRectOutline(
            {cx - ringR, cy - ringR, ringR * 2.f, ringR * 2.f},
            nxui::Color(1.f, 0.92f, 0.55f, ringA),
            ringR, std::max(2.f, 5.f * m_giftFlash));
    }

    // Confetti rides above the tile and sprays across HOME.
    if (!m_giftParticles.empty()) {
        for (std::size_t i = 0; i < m_giftParticles.size(); ++i) {
            const auto& p = m_giftParticles[i];
            if (p.life <= 0.f)
                continue;
            const float fade = std::clamp(p.life / std::max(0.001f, p.maxLife), 0.f, 1.f);
            // Hold solid longer, then drop off — reads better at distance.
            const float alpha = std::min(1.f, fade * 1.35f) * a;
            const float px = cx + p.x;
            const float py = cy + p.y;
            const nxui::Color col = p.color.withAlpha(p.color.a * alpha);
            if ((i % 4) == 0) {
                ren.drawCircle({px, py}, p.size * 0.55f, col);
            } else {
                const float half = p.size * 0.5f;
                const float c = std::cos(p.angle);
                const float sAng = std::sin(p.angle);
                const float dx = c * half;
                const float dy = sAng * half;
                ren.drawRect({px - dx - 1.f, py - dy - 1.f,
                              p.size + 2.f, p.size * 0.45f + 1.f}, col);
                ren.drawRect({px - dy - 1.f, py + dx - 1.f,
                              p.size * 0.45f + 1.f, p.size + 2.f},
                             col.withAlpha(col.a * 0.9f));
            }
        }
    }

    m_opacity = savedOp;
    m_rect = savedRect;
    setLiquidGlassShade(savedShade);
    if (emptyPortraitPassThrough) {
        setLiquidGlassEnabled(savedLg);
        setLiquidGlassShaderEnabled(savedLgShader);
    }
    setScale(externalScale);

    nxui::Rect r = drawRect;
    float rad = cornerRadius();

    float focusGlow = m_focusGlow.value();
    if (focusGlow > 0.01f && s > 0.5f) {
        float breathe = 0.5f + 0.5f * std::sin(m_suspendPulse * 1.8f + 0.4f);
        nxui::Color focusColor = nxui::Color(0.65f, 0.90f, 1.f, (0.08f + 0.04f * breathe) * focusGlow * a);
        ren.drawRoundedRectOutline(r.expanded(5.f * focusGlow), focusColor,
                                   rad + 5.f, 2.f);
    }

    if (m_isGameCard && !m_notLaunchable && s > 0.5f) {
        float badgeW = 66.f * s;
        float badgeH = 48.f * s;
        float badgeX = r.x + 1.f * s;
        float badgeY = r.y + 6.f * s;

        if (m_gameCardTex && m_gameCardTex->valid()) {
            float cardInset = 1.f * s;
            float maxW = badgeW - cardInset * 2;
            float maxH = badgeH - cardInset * 2;
            float aspect = (float)m_gameCardTex->width() / (float)m_gameCardTex->height();
            float texW = maxW;
            float texH = maxH;
            if (aspect > maxW / maxH) {
                texH = maxW / aspect;
            } else {
                texW = maxH * aspect;
            }
            float texX = badgeX + (badgeW - texW) * 0.5f;
            float texY = badgeY + (badgeH - texH) * 0.5f;
            ren.drawTextureRounded(m_gameCardTex, {texX, texY, texW, texH}, 2.f * s,
                                   nxui::Color::white().withAlpha(0.98f * a));
        } else {
            float cardInset = 4.f * s;
            ren.drawRoundedRect({badgeX + cardInset, badgeY + cardInset,
                                 badgeW - cardInset*2, badgeH - cardInset*2},
                                nxui::Color(0.95f, 0.75f, 0.2f, 0.9f * a), 2.f * s);
        }
    }

    if (m_suspended && s > 0.5f) {
        // Soft breathe so an open title reads clearly without looking like focus.
        const float pulse = 0.5f + 0.5f * std::sin(m_suspendPulse);
        const float outerAlpha = (0.28f + 0.42f * pulse) * a;
        const float innerAlpha = (0.55f + 0.35f * pulse) * a;
        const nxui::Color glow(0.20f, 0.92f, 0.50f, 1.f);

        ren.drawRoundedRectOutline(r.expanded(5.f * s),
                                   glow.withAlpha(outerAlpha * 0.55f),
                                   rad + 5.f * s, 4.5f * s);
        ren.drawRoundedRectOutline(r.expanded(2.f * s),
                                   glow.withAlpha(innerAlpha),
                                   rad + 2.f * s, 3.2f * s);

        float badgeSize = 28.f * s;
        float badgeX = r.x + r.width  - badgeSize - 4.f * s;
        float badgeY = r.y + r.height - badgeSize - 4.f * s;

        nxui::Vec2 badgeCenter = { badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f };
        ren.drawCircle(badgeCenter, badgeSize * 0.58f,
                       glow.withAlpha((0.20f + 0.25f * pulse) * a), 20);
        ren.drawCircle(badgeCenter, badgeSize * 0.5f,
                       nxui::Color(0.06f, 0.10f, 0.08f, 0.90f * a), 16);

        float triH = badgeSize * 0.45f;
        float triW = triH * 0.85f;
        nxui::Vec2 p1 = { badgeCenter.x - triW * 0.35f, badgeCenter.y - triH * 0.5f };
        nxui::Vec2 p2 = { badgeCenter.x - triW * 0.35f, badgeCenter.y + triH * 0.5f };
        nxui::Vec2 p3 = { badgeCenter.x + triW * 0.65f, badgeCenter.y };
        ren.drawTriangle(p1, p2, p3, glow.withAlpha(0.98f * a));
    }
}

// One cell: the game's icon (or a trophy) over the count and its bar.
void GlossyIcon::drawSmallAchievements(nxui::Renderer& ren, const nxui::Rect& inner,
                                       const nxui::Color& tint, float s) {
    const std::string count = m_widgetSecondary.substr(0, m_widgetSecondary.find("  "));
    const nxui::Vec2 measure = m_font->measure(count);
    const float barHeight = m_widgetProgress >= 0.f ? 6.f * s : 0.f;
    const float scale = measure.x > 0.f
        ? std::min({0.78f * s, (inner.width - 16.f * s) / measure.x,
                    inner.height * 0.26f / measure.y}) : 0.f;
    const float textHeight = measure.y * scale;
    const float gap = 6.f * s;
    const float below = (textHeight > 0.f ? textHeight + gap : 0.f)
        + (barHeight > 0.f ? barHeight + gap : 0.f);
    const float side = std::min(std::min(inner.width, inner.height) * 0.52f,
                                inner.height - below - 2.f * gap);
    float y = inner.y + (inner.height - side - below) * 0.5f;
    const nxui::Rect iconRect{inner.x + (inner.width - side) * 0.5f, y, side, side};
    if (m_widgetGameIcon && m_widgetGameIcon->valid())
        ren.drawTextureRounded(m_widgetGameIcon, iconRect, std::max(8.f, 12.f * s),
                               nxui::Color::white().withAlpha(m_opacity));
    else
        drawTrophy(ren, iconRect.shrunk(side * 0.06f), tint);
    y += side + gap;
    if (textHeight > 0.f) {
        ren.drawText(count, {inner.x + (inner.width - measure.x * scale) * 0.5f, y}, m_font,
                     nxui::Color::white().withAlpha(0.92f * m_opacity), scale);
        y += textHeight + gap;
    }
    if (barHeight > 0.f) {
        const float width = inner.width * 0.74f;
        const nxui::Rect bar{inner.x + (inner.width - width) * 0.5f, y, width, barHeight};
        ren.drawRoundedRect(bar, nxui::Color::white().withAlpha(0.18f * m_opacity),
                            barHeight * 0.5f);
        const float filled = width * std::clamp(m_widgetProgress, 0.f, 1.f);
        if (filled > 0.f)
            ren.drawRoundedRect({bar.x, y, std::max(barHeight, filled), barHeight}, tint,
                                barHeight * 0.5f);
    }
}

// Two rows: the game on top, then one line per list (played live and stamps) and the overall count.
void GlossyIcon::drawTallAchievements(nxui::Renderer& ren, const nxui::Rect& inner,
                                      const nxui::Color& tint, float s) {
    const bool wide = m_widgetColumns >= 2;
    const float pad = 12.f * s;
    const nxui::Color white = nxui::Color::white();
    const auto textHeight = [&](const std::string& text, float scale) {
        return m_font->measure(text).y * scale;
    };
    const auto fitted = [&](const std::string& text, float width, float scale) {
        const float full = m_font->measure(text).x;
        return full > 0.f ? std::min(scale, width / full) : scale;
    };

    const float headerScale = fitHeaderScale(m_font, m_widgetHeader, inner.width - 2.f * pad, s);
    ren.drawText(ellipsize(m_font, m_widgetHeader, (inner.width - 2.f * pad) / headerScale),
                 {inner.x + pad, inner.y + 8.f * s}, m_font,
                 white.withAlpha(0.68f * m_opacity), headerScale);
    float top = inner.y + 16.f * s + textHeight(m_widgetHeader, headerScale);

    float footerTop = inner.bottom() - 10.f * s;
    if (wide && !m_widgetFooter.empty()) {
        const float scale = fitted(m_widgetFooter, inner.width - 2.f * pad, 0.52f * s);
        footerTop -= textHeight(m_widgetFooter, scale);
        ren.drawText(m_widgetFooter, {inner.x + pad, footerTop}, m_font,
                     white.withAlpha(0.68f * m_opacity), scale);
        footerTop -= 8.f * s;
    }

    // The game: beside its name when there is room, above it otherwise.
    const float body = std::max(40.f, footerTop - top);
    const float side = wide ? std::min(body * 0.42f, inner.width * 0.30f)
                            : std::min(body * 0.40f, inner.width * 0.62f);
    if (m_widgetLines.empty()) // nothing to list yet: the message goes in the middle
        top += (body - side) * (wide ? 0.5f : 0.35f);
    const nxui::Rect iconRect{wide ? inner.x + pad : inner.x + (inner.width - side) * 0.5f,
                              top, side, side};
    if (m_widgetGameIcon && m_widgetGameIcon->valid()) {
        ren.drawTextureRounded(m_widgetGameIcon, iconRect, std::max(8.f, 12.f * s),
                               white.withAlpha(m_opacity));
    } else {
        ren.drawRoundedRect(iconRect, white.withAlpha(0.10f * m_opacity),
                            std::max(8.f, 12.f * s));
        drawTrophy(ren, iconRect.shrunk(side * 0.18f), tint);
    }
    const float nameWidth = wide ? inner.right() - pad - (iconRect.right() + pad)
                                 : inner.width - 2.f * pad;
    const float nameScale = std::max(0.52f * s, fitted(m_widgetPrimary, nameWidth, 0.78f * s));
    const std::string name = ellipsize(m_font, m_widgetPrimary, nameWidth / nameScale);
    const float nameHeight = textHeight(name, nameScale);
    ren.drawText(name, wide
        ? nxui::Vec2{iconRect.right() + pad, iconRect.y + (side - nameHeight) * 0.5f}
        : nxui::Vec2{inner.x + (inner.width - m_font->measure(name).x * nameScale) * 0.5f,
                     iconRect.bottom() + 4.f * s},
        m_font, white.withAlpha(0.96f * m_opacity), nameScale);

    if (m_widgetLines.empty()) return;
    const float linesTop = iconRect.bottom() + (wide ? 8.f * s : nameHeight + 8.f * s);
    const float slot = std::max(12.f, footerTop - linesTop) / static_cast<float>(m_widgetLines.size());
    const float barHeight = std::min(6.f * s, slot * 0.16f);
    const float glyph = std::min(24.f * s, slot * 0.52f);
    const float left = inner.x + pad;
    const float width = inner.width - 2.f * pad;
    float y = linesTop;
    for (const AchievementLine& line : m_widgetLines) {
        const bool complete = line.progress >= 1.f;
        const nxui::Color color = (complete ? kTrophyGold : white).withAlpha(m_opacity);
        const bool bar = line.progress >= 0.f;
        const float block = glyph + (bar ? 5.f * s + barHeight : 0.f);
        const float rowY = y + (slot - block) * 0.5f;
        const nxui::Rect mark{left, rowY, glyph, glyph};
        if (line.stamp) drawStamp(ren, mark, color);
        else drawTrophy(ren, mark, color);
        const nxui::Vec2 count = m_font->measure(line.count);
        const float scale = count.y > 0.f ? std::min(0.70f * s, glyph * 1.15f / count.y) : 0.f;
        const float countScale = fitted(line.count, width * (wide ? 0.6f : 1.f) - glyph - 8.f * s, scale);
        ren.drawText(line.count, {mark.right() + 8.f * s,
                                  rowY + (glyph - count.y * countScale) * 0.5f},
                     m_font, white.withAlpha(0.92f * m_opacity), countScale);
        if (wide) {
            const nxui::Vec2 points = m_font->measure(line.points);
            const float pointsScale = fitted(line.points, width * 0.36f, scale * 0.86f);
            ren.drawText(line.points, {left + width - points.x * pointsScale,
                                       rowY + (glyph - points.y * pointsScale) * 0.5f},
                         m_font, white.withAlpha(0.68f * m_opacity), pointsScale);
        }
        if (bar) {
            const float barY = rowY + glyph + 5.f * s;
            ren.drawRoundedRect({left, barY, width, barHeight},
                                white.withAlpha(0.18f * m_opacity), barHeight * 0.5f);
            const float filled = width * std::clamp(line.progress, 0.f, 1.f);
            if (filled > 0.f)
                ren.drawRoundedRect({left, barY, std::max(barHeight, filled), barHeight}, color,
                                    barHeight * 0.5f);
        }
        y += slot;
    }
}

void GlossyIcon::onContentRender(nxui::Renderer& ren) {
    float s = scale();
    float rad = cornerRadius();

    nxui::Rect r = m_rect;
    if (s < 1.f) {
        float w = r.width  * s;
        float h = r.height * s;
        r.x += (r.width  - w) * 0.5f;
        r.y += (r.height - h) * 0.5f;
        r.width  = w;
        r.height = h;
    }

    if (m_gifted && m_entryKind == GridEntryKind::Application && !m_giftUnwrapRevealed) {
        const float a = m_opacity;
        const float rr = std::max(8.f, rad - 2.f * s);
        if (m_giftTex && m_giftTex->valid()) {
            // Contain the gift art inside the tile with a little inset.
            const float pad = std::max(4.f, 6.f * s);
            nxui::Rect dest{r.x + pad, r.y + pad, r.width - pad * 2.f, r.height - pad * 2.f};
            const float texAspect = static_cast<float>(m_giftTex->width()) /
                std::max(1.f, static_cast<float>(m_giftTex->height()));
            const float boxAspect = dest.width / std::max(1.f, dest.height);
            if (texAspect > boxAspect) {
                const float h = dest.width / texAspect;
                dest.y += (dest.height - h) * 0.5f;
                dest.height = h;
            } else {
                const float w = dest.height * texAspect;
                dest.x += (dest.width - w) * 0.5f;
                dest.width = w;
            }
            float giftA = a;
            if (m_giftUnwrapActive && m_giftUnwrapT >= 0.42f) {
                const float u = std::clamp((m_giftUnwrapT - 0.42f) / 0.20f, 0.f, 1.f);
                giftA *= 1.f - u;
            }
            ren.drawTexture(m_giftTex, dest, nxui::Color::white().withAlpha(giftA));
        } else {
            // Procedural fallback if the PNG failed to load.
            const nxui::Color box(0.95f, 0.78f, 0.22f, a);
            const nxui::Color ribbon(0.90f, 0.24f, 0.30f, a);
            ren.drawRoundedRect(r, box, rr);
            const float band = std::clamp(std::min(r.width, r.height) * 0.14f, 8.f, 18.f) * s;
            ren.drawRect({r.x + (r.width - band) * 0.5f, r.y, band, r.height}, ribbon);
            ren.drawRect({r.x, r.y + r.height * 0.28f - band * 0.5f, r.width, band}, ribbon);
        }
        return;
    }

    if (m_entryKind == GridEntryKind::Empty) {
        ren.drawRoundedRectOutline(r.shrunk(2.f * s),
                                   nxui::Color::white().withAlpha(0.42f * m_opacity),
                                   std::max(8.f, rad - 2.f * s), 1.5f * s);
        return;
    }

    if (m_entryKind == GridEntryKind::WidgetContinuation)
        return;

    if (m_entryKind == GridEntryKind::Widget) {
        const nxui::Rect inner = r.shrunk(std::max(8.f, 10.f * s));
        if (m_widgetType == switchu::widgets::WidgetType::RecentlyPlayed) {
            const nxui::Rect card = inner;
            const float contentRadius = std::max(8.f, rad - 5.f);
            if (m_widgetHero && m_widgetHero->valid()) {
                ren.drawTextureSubRounded(
                    m_widgetHero, centeredCoverSource(*m_widgetHero, card), card,
                    contentRadius, nxui::Color::white().withAlpha(m_opacity));
            } else {
                ren.drawRoundedRect(card, m_loadingColor.withAlpha(0.20f * m_opacity),
                                    contentRadius);
            }
            if (m_font && !m_widgetHeader.empty()) {
                const float headerScale = fitHeaderScale(m_font, m_widgetHeader, card.width - 24.f * s, s);
                ren.drawText(m_widgetHeader,
                    {card.x + 12.f * s, card.y + 9.f * s}, m_font,
                    nxui::Color::white().withAlpha(0.92f * m_opacity),
                    headerScale);
            }
            const nxui::Rect logoArea{card.x + 12.f * s,
                                      card.y + card.height * 0.58f,
                                      card.width * 0.58f,
                                      card.height * 0.32f};
            if (m_widgetLogo && m_widgetLogo->valid()) {
                const float aspect = static_cast<float>(m_widgetLogo->width()) /
                    std::max(1.f, static_cast<float>(m_widgetLogo->height()));
                nxui::Rect logoRect = logoArea;
                if (aspect > logoArea.width / logoArea.height) {
                    logoRect.height = logoArea.width / aspect;
                    logoRect.y += (logoArea.height - logoRect.height) * 0.5f;
                } else {
                    logoRect.width = logoArea.height * aspect;
                    logoRect.y += 0.f;
                }
                ren.drawTexture(m_widgetLogo, logoRect,
                    nxui::Color::white().withAlpha(0.98f * m_opacity));
            } else if (m_widgetGameIcon && m_widgetGameIcon->valid()) {
                const float iconSide = std::min(logoArea.height, 54.f * s);
                ren.drawTextureRounded(m_widgetGameIcon,
                    {logoArea.x, logoArea.y + logoArea.height - iconSide,
                     iconSide, iconSide}, 10.f * s,
                    nxui::Color::white().withAlpha(m_opacity));
            } else if (m_font && !m_widgetPrimary.empty()) {
                const nxui::Vec2 measured = m_font->measure(m_widgetPrimary);
                float scale = 0.70f * s;
                if (measured.x > 0.f)
                    scale = std::min(scale, logoArea.width / measured.x);
                ren.drawText(m_widgetPrimary,
                    {logoArea.x, logoArea.y + (logoArea.height - measured.y * scale) * 0.5f},
                    m_font, nxui::Color::white().withAlpha(0.96f * m_opacity), scale);
            }
            return;
        }

        if (m_widgetType == switchu::widgets::WidgetType::RecentPlaytime) {
            ren.drawRoundedRect(inner, m_loadingColor.withAlpha(0.13f * m_opacity),
                                std::max(9.f, rad - 5.f));
            if (!m_font) return;

            const float headerScale = fitHeaderScale(m_font, m_widgetHeader, inner.width - 20.f * s, s);
            ren.drawText(m_widgetHeader, {inner.x + 10.f * s, inner.y + 8.f * s},
                         m_font, nxui::Color::white().withAlpha(0.68f * m_opacity),
                         headerScale);
            const float headerHeight = m_font->measure(m_widgetHeader).y * headerScale;
            const float bodyTop = inner.y + 12.f * s + headerHeight;
            const float bodyHeight = std::max(28.f, inner.bottom() - bodyTop - 8.f * s);
            const float iconSide = std::min(bodyHeight, inner.width * 0.30f);
            const nxui::Rect iconRect{inner.x + 10.f * s,
                                      bodyTop + (bodyHeight - iconSide) * 0.5f,
                                      iconSide, iconSide};
            if (m_widgetGameIcon && m_widgetGameIcon->valid()) {
                ren.drawTextureRounded(m_widgetGameIcon, iconRect,
                    std::max(8.f, 12.f * s),
                    nxui::Color::white().withAlpha(m_opacity));
            } else {
                ren.drawRoundedRect(iconRect,
                    nxui::Color::white().withAlpha(0.10f * m_opacity),
                    std::max(8.f, 12.f * s));
            }

            const float textX = iconRect.right() + 12.f * s;
            const float textWidth = std::max(20.f, inner.right() - textX - 10.f * s);
            const nxui::Vec2 nameMeasure = m_font->measure(m_widgetPrimary);
            float nameScale = 0.70f * s;
            if (nameMeasure.x > 0.f)
                nameScale = std::min(nameScale, textWidth / nameMeasure.x);
            nameScale = std::max(0.38f * s, nameScale);
            const nxui::Vec2 timeMeasure = m_font->measure(m_widgetSecondary);
            float timeScale = 0.60f * s;
            if (timeMeasure.x > 0.f)
                timeScale = std::min(timeScale, textWidth / timeMeasure.x);
            const float nameHeight = nameMeasure.y * nameScale;
            const float timeHeight = timeMeasure.y * timeScale;
            const float textTop = bodyTop +
                (bodyHeight - nameHeight - timeHeight - 4.f * s) * 0.5f;
            ren.drawText(m_widgetPrimary, {textX, textTop}, m_font,
                         nxui::Color::white().withAlpha(0.96f * m_opacity), nameScale);
            ren.drawText(m_widgetSecondary,
                         {textX, textTop + nameHeight + 4.f * s}, m_font,
                         nxui::Color::white().withAlpha(0.72f * m_opacity), timeScale);
            return;
        }

        if (m_widgetType == switchu::widgets::WidgetType::Achievements) {
            ren.drawRoundedRect(inner, m_loadingColor.withAlpha(0.13f * m_opacity),
                                std::max(9.f, rad - 5.f));
            if (!m_font) return;
            const nxui::Color tint = (m_widgetProgress >= 1.f
                ? kTrophyGold : nxui::Color::white()).withAlpha(m_opacity);
            if (m_widgetRows >= 2) {
                drawTallAchievements(ren, inner, tint, s);
                return;
            }
            if (m_widgetColumns < 2) {
                drawSmallAchievements(ren, inner, tint, s);
                return;
            }

            const float headerScale = fitHeaderScale(m_font, m_widgetHeader, inner.width - 20.f * s, s);
            ren.drawText(m_widgetHeader, {inner.x + 10.f * s, inner.y + 8.f * s},
                         m_font, nxui::Color::white().withAlpha(0.68f * m_opacity),
                         headerScale);
            const float headerHeight = m_font->measure(m_widgetHeader).y * headerScale;
            const float bodyTop = inner.y + 12.f * s + headerHeight;
            const float bodyHeight = std::max(28.f, inner.bottom() - bodyTop - 8.f * s);
            const float iconSide = std::min(bodyHeight, inner.width * 0.30f);
            const nxui::Rect iconRect{inner.x + 10.f * s,
                                      bodyTop + (bodyHeight - iconSide) * 0.5f,
                                      iconSide, iconSide};
            const bool gameIcon = m_widgetGameIcon && m_widgetGameIcon->valid();
            if (gameIcon) {
                ren.drawTextureRounded(m_widgetGameIcon, iconRect,
                    std::max(8.f, 12.f * s),
                    nxui::Color::white().withAlpha(m_opacity));
            } else {
                ren.drawRoundedRect(iconRect,
                    nxui::Color::white().withAlpha(0.10f * m_opacity),
                    std::max(8.f, 12.f * s));
                drawTrophy(ren, iconRect.shrunk(iconSide * 0.18f), tint);
            }

            const float textX = iconRect.right() + 12.f * s;
            const float textWidth = std::max(20.f, inner.right() - textX - 10.f * s);
            const bool bar = m_widgetProgress >= 0.f;
            const nxui::Vec2 nameMeasure = m_font->measure(m_widgetPrimary);
            const nxui::Vec2 countMeasure = m_font->measure(m_widgetSecondary);
            float nameScale = 0.70f * s;
            if (nameMeasure.x > 0.f)
                nameScale = std::clamp(textWidth / nameMeasure.x, 0.52f * s, nameScale);
            // The trophy next to the count is redundant under the large one.
            float trophySide = gameIcon ? 20.f * s : 0.f;
            float trophyGap = gameIcon ? 6.f * s : 0.f;
            float countScale = 0.60f * s;
            if (countMeasure.x > 0.f)
                countScale = std::min(countScale,
                    std::max(20.f, textWidth - trophySide - trophyGap) / countMeasure.x);
            float gap = 4.f * s;
            float barHeight = bar ? 6.f * s : 0.f;
            float barGap = bar ? 6.f * s : 0.f;
            const auto countHeight = [&]() {
                return m_widgetSecondary.empty()
                    ? 0.f : std::max(trophySide, countMeasure.y * countScale);
            };
            const auto contentHeight = [&]() {
                return nameMeasure.y * nameScale + gap + countHeight() + barGap + barHeight;
            };
            // Dense grids have short tiles: shrink the block instead of overlapping the header.
            if (const float fit = bodyHeight / contentHeight(); fit < 1.f) {
                for (float* size : {&nameScale, &countScale, &trophySide, &trophyGap,
                                    &gap, &barHeight, &barGap})
                    *size *= fit;
            }
            float y = bodyTop + (bodyHeight - contentHeight()) * 0.5f;
            ren.drawText(ellipsize(m_font, m_widgetPrimary, textWidth / nameScale),
                         {textX, y}, m_font,
                         nxui::Color::white().withAlpha(0.96f * m_opacity), nameScale);
            y += nameMeasure.y * nameScale + gap;
            if (!m_widgetSecondary.empty()) {
                const float height = countHeight();
                if (gameIcon)
                    drawTrophy(ren, {textX, y + (height - trophySide) * 0.5f,
                                     trophySide, trophySide}, tint);
                ren.drawText(m_widgetSecondary,
                             {textX + trophySide + trophyGap,
                              y + (height - countMeasure.y * countScale) * 0.5f},
                             m_font, nxui::Color::white().withAlpha(0.80f * m_opacity),
                             countScale);
                y += height + barGap;
            }
            if (bar) {
                ren.drawRoundedRect({textX, y, textWidth, barHeight},
                                    nxui::Color::white().withAlpha(0.18f * m_opacity),
                                    barHeight * 0.5f);
                const float filled = textWidth * std::clamp(m_widgetProgress, 0.f, 1.f);
                if (filled > 0.f)
                    ren.drawRoundedRect({textX, y, std::max(barHeight, filled), barHeight},
                                        tint, barHeight * 0.5f);
            }
            return;
        }

        if (m_widgetType == switchu::widgets::WidgetType::Batteries) {
            ren.drawRoundedRect(inner,
                m_loadingColor.withAlpha(0.13f * m_opacity),
                std::max(12.f, rad - 5.f));
            const int capacity = m_widgetRows >= 2 ? 4 : 3;
            const int count = std::min(capacity,
                1 + static_cast<int>(m_controllerBatteries.size()));
            const int columns = capacity == 4 ? 2 : 3;
            const int rows = capacity == 4 ? 2 : 1;
            const float cellW = inner.width / columns;
            const float cellH = inner.height / rows;
            const bool lightTheme = m_themeMode == nxui::ThemeMode::Light;
            const nxui::Vec2 sample = m_font
                ? m_font->measure("100%") : nxui::Vec2{48.f, 28.f};
            const float pad = std::max(8.f, std::min(cellW, cellH) * 0.08f);
            const float gap = std::max(10.f, cellH * 0.08f);
            const float usableW = std::max(28.f, cellW - pad * 2.f);
            const float usableH = std::max(28.f, cellH - pad * 2.f);
            float percentScale = 0.66f;
            if (sample.x > 0.f)
                percentScale = std::min(percentScale, usableW * 0.70f / sample.x);
            percentScale = std::clamp(percentScale, 0.50f, 0.74f);
            const float percentH = sample.y * percentScale;
            const float radius = std::max(18.f, std::min(usableW * 0.48f,
                (usableH - gap - percentH) * 0.5f));
            const float contentH = radius * 2.f + gap + percentH;
            const nxui::Color bodyTint{0.06f, 0.06f, 0.07f, 1.f};
            for (int i = 0; i < count; ++i) {
                const int column = i % columns;
                const int row = i / columns;
                const float cellX = inner.x + cellW * column;
                const float cellY = inner.y + cellH * row;
                const float stackTop = cellY + (cellH - contentH) * 0.5f;
                const nxui::Vec2 center{cellX + cellW * 0.5f, stackTop + radius};
                const float percentY = stackTop + radius * 2.f + gap;
                if (i == 0) {
                    drawBatteryRing(ren, center, radius,
                        m_consoleBatteryPercent, m_consoleBatteryCharging,
                        BatteryGlyphKind::Console, nullptr, bodyTint,
                        m_batteryConsoleIcon, m_batteryJoyconLeftIcon,
                        m_batteryJoyconRightIcon, bodyTint,
                        m_batteryRailLeft, m_batteryRailRight,
                        m_font, m_opacity, percentY, percentScale, lightTheme);
                } else {
                    const auto& controller =
                        m_controllerBatteries[static_cast<std::size_t>(i - 1)];
                    BatteryGlyphKind kind = BatteryGlyphKind::Pro;
                    nxui::Texture* controllerIcon = m_batteryProIcon;
                    nxui::Color tint = controller.hasColor
                        ? controller.tint
                        : (lightTheme
                            ? nxui::Color(0.16f, 0.18f, 0.22f, 1.f)
                            : nxui::Color(0.90f, 0.92f, 0.95f, 1.f));
                    if (controller.kind == GlossyIcon::BatteryDeviceKind::JoyLeft) {
                        kind = BatteryGlyphKind::JoyLeft;
                        controllerIcon = m_batteryJoyconLeftIcon;
                        if (!controller.hasColor)
                            tint = m_batteryRailLeft;
                    } else if (controller.kind == GlossyIcon::BatteryDeviceKind::JoyRight) {
                        kind = BatteryGlyphKind::JoyRight;
                        controllerIcon = m_batteryJoyconRightIcon;
                        if (!controller.hasColor)
                            tint = m_batteryRailRight;
                    }
                    drawBatteryRing(ren, center, radius, controller.percent,
                        controller.charging, kind, controllerIcon, tint,
                        m_batteryConsoleIcon, m_batteryJoyconLeftIcon,
                        m_batteryJoyconRightIcon, bodyTint,
                        m_batteryRailLeft, m_batteryRailRight,
                        m_font, m_opacity, percentY, percentScale, lightTheme);
                }
            }
            return;
        }

        const bool imageWidget = m_widgetType == switchu::widgets::WidgetType::ImagePin
            || m_widgetType == switchu::widgets::WidgetType::RandomScreenshot;
        nxui::Texture* image = m_widgetExternalTexture
            ? m_widgetExternalTexture
            : (m_widgetAnimation.hasFrames()
                ? m_widgetAnimation.currentFrame() : m_widgetTexture.get());
        if (imageWidget && image && image->valid()) {
            const float sourceAspect = static_cast<float>(image->width()) /
                std::max(1.f, static_cast<float>(image->height()));
            const float targetAspect = inner.width / std::max(1.f, inner.height);
            nxui::Rect imageRect = inner;
            if (sourceAspect > targetAspect) {
                imageRect.height = inner.width / sourceAspect;
                imageRect.y += (inner.height - imageRect.height) * 0.5f;
            } else {
                imageRect.width = inner.height * sourceAspect;
                imageRect.x += (inner.width - imageRect.width) * 0.5f;
            }
            ren.drawTextureRounded(image, imageRect,
                                   std::max(8.f, rad - 6.f),
                                   nxui::Color::white().withAlpha(m_opacity));
            if (m_focused)
                ren.drawRoundedRectOutline(inner.expanded(2.f),
                    nxui::Color::white().withAlpha(0.42f * m_opacity),
                    std::max(8.f, rad - 4.f), 2.f);
            return;
        }

        nxui::Color accent = m_loadingColor;
        ren.drawRoundedRect(inner, accent.withAlpha(0.13f * m_opacity),
                            std::max(9.f, rad - 5.f));
        if (!m_font) return;

        std::string primary = m_widgetPrimary;
        std::string secondary = m_widgetSecondary;
        if (m_widgetType == switchu::widgets::WidgetType::Clock) {
            std::time_t now = std::time(nullptr);
            std::tm local{};
            localtime_r(&now, &local);
            char timeBuffer[16]{};
            char dateBuffer[48]{};
            std::strftime(timeBuffer, sizeof(timeBuffer), "%H:%M", &local);
            std::strftime(dateBuffer, sizeof(dateBuffer), "%a %d %b", &local);
            primary = timeBuffer;
            // Wide grid clocks and tall single-row posters both get the date.
            if (m_widgetColumns > 1 || m_posterFrame) secondary = dateBuffer;
        }

        const nxui::Vec2 primaryMeasure = m_font->measure(primary);
        float primaryScale = 0.78f;
        if (m_widgetType == switchu::widgets::WidgetType::Clock) {
            if (m_posterFrame)
                primaryScale = 1.92f;
            else if (m_widgetColumns > 1)
                primaryScale = 1.55f;
            else
                primaryScale = 1.18f;
        }
        if (primaryMeasure.x > 0.f)
            primaryScale = std::min(primaryScale,
                (inner.width - 18.f) / primaryMeasure.x);
        primaryScale = std::max(0.48f, primaryScale);
        const float primaryHeight = primaryMeasure.y * primaryScale;
        float totalHeight = primaryHeight;
        float secondaryScale = m_posterFrame ? 0.78f : 0.62f;
        nxui::Vec2 secondaryMeasure{};
        if (!secondary.empty()) {
            secondaryMeasure = m_font->measure(secondary);
            if (secondaryMeasure.x > 0.f)
                secondaryScale = std::min(secondaryScale,
                    (inner.width - 18.f) / secondaryMeasure.x);
            secondaryScale = std::max(0.42f, secondaryScale);
            totalHeight += (m_posterFrame ? 12.f : 7.f)
                + secondaryMeasure.y * secondaryScale;
        }
        float textY = inner.y + (inner.height - totalHeight) * 0.5f;
        ren.drawText(primary,
            {inner.x + (inner.width - primaryMeasure.x * primaryScale) * 0.5f, textY},
            m_font, nxui::Color::white().withAlpha(0.98f * m_opacity), primaryScale);
        if (!secondary.empty()) {
            textY += primaryHeight + (m_posterFrame ? 12.f : 7.f);
            ren.drawText(secondary,
                {inner.x + (inner.width - secondaryMeasure.x * secondaryScale) * 0.5f,
                 textY},
                m_font, nxui::Color::white().withAlpha(0.72f * m_opacity),
                secondaryScale);
        }
        return;
    }

    // Landscape wide face: 2x1 / 3x1 / 4x1 / 3x2 / 4x2 (gridwide family).
    const bool landscapeWideTile =
        switchu::widgets::isLandscapeWideGameTile(m_widgetColumns, m_widgetRows);
    // Tall poster face: 2x3 (and legacy 1x2). 2x2 / 1x1 always use the icon path.
    const bool tallPosterTile =
        switchu::widgets::isTallPosterGameTile(m_widgetColumns, m_widgetRows);

    // Folder style None is a regular title tile: same insets, cover-fit, and
    // contain rules. Other styles keep folder chrome and peeks.
    if (m_entryKind == GridEntryKind::Folder
        && m_folderStyleIndex == switchu::folders::kFolderStyleNone) {
        nxui::Texture* face = nullptr;
        if (tallPosterTile && m_tallGamePoster && m_tallGamePoster->valid())
            face = m_tallGamePoster;
        else if (landscapeWideTile && !m_posterFrame
                 && m_wideGameHero && m_wideGameHero->valid())
            face = m_wideGameHero;
        else if (m_folderCover && m_folderCover->valid())
            face = m_folderCover;
        else if (m_tex && m_tex->valid())
            face = m_tex;

        const bool cardFace = tallPosterTile
            || (landscapeWideTile && !m_posterFrame)
            || (m_widgetColumns == 2 && m_widgetRows == 2);
        if (face) {
            if (cardFace) {
                const nxui::Rect card = r.shrunk(std::max(8.f, 10.f * s));
                const float contentRadius = std::max(8.f, rad - 5.f);
                ren.drawTextureSubRounded(
                    face, centeredCoverSource(*face, card), card,
                    contentRadius, nxui::Color::white().withAlpha(m_opacity));
                if (landscapeWideTile && !m_posterFrame
                    && m_wideGameLogo && m_wideGameLogo->valid()) {
                    const nxui::Rect logoArea{card.x + 12.f * s,
                                              card.y + card.height * 0.58f,
                                              card.width * 0.58f,
                                              card.height * 0.32f};
                    const float aspect = static_cast<float>(m_wideGameLogo->width()) /
                        std::max(1.f, static_cast<float>(m_wideGameLogo->height()));
                    nxui::Rect logoRect = logoArea;
                    if (aspect > logoArea.width / logoArea.height) {
                        logoRect.height = logoArea.width / aspect;
                        logoRect.y += (logoArea.height - logoRect.height) * 0.5f;
                    } else {
                        logoRect.width = logoArea.height * aspect;
                    }
                    ren.drawTexture(m_wideGameLogo, logoRect,
                                    nxui::Color::white().withAlpha(0.98f * m_opacity));
                }
            } else {
                float inset = 8.f * s;
                nxui::Rect texRect = r.shrunk(inset);
                if (face->width() > 0 && face->height() > 0
                    && texRect.width > 0.f && texRect.height > 0.f) {
                    const float texAspect =
                        (float)face->width() / (float)face->height();
                    const float boxAspect = texRect.width / texRect.height;
                    if (texAspect > boxAspect) {
                        const float h = texRect.width / texAspect;
                        texRect.y += (texRect.height - h) * 0.5f;
                        texRect.height = h;
                    } else if (texAspect < boxAspect) {
                        const float w = texRect.height * texAspect;
                        texRect.x += (texRect.width - w) * 0.5f;
                        texRect.width = w;
                    }
                }
                ren.drawTextureRounded(face, texRect, rad - 3.f,
                    nxui::Color::white().withAlpha(m_opacity));
            }
            return;
        }

        if (m_folderPreviewCount > 0) {
            const nxui::Vec2 center{r.x + r.width * 0.5f, r.y + r.height * 0.5f};
            const float outerRadius = std::clamp(std::min(r.width, r.height) * 0.105f,
                                                 8.f, 16.f) * s;
            const float innerRadius = outerRadius * 0.48f;
            constexpr int kSpokes = 10;
            constexpr float kStep = 6.28318530718f / (float)kSpokes;
            const float angleBase = m_suspendPulse * 2.8f;
            for (int i = 0; i < kSpokes; ++i) {
                const float angle = angleBase + kStep * (float)i;
                const float weight = 1.f - (float)i / (float)kSpokes;
                const nxui::Color color = m_loadingColor.withAlpha(
                    (0.14f + 0.72f * weight) * m_opacity);
                ren.drawLine(
                    {center.x + std::cos(angle) * innerRadius,
                     center.y + std::sin(angle) * innerRadius},
                    {center.x + std::cos(angle) * outerRadius,
                     center.y + std::sin(angle) * outerRadius},
                    color,
                    std::max(1.f, (2.4f - 0.9f * ((float)i / (float)kSpokes)) * s));
            }
            return;
        }

        if (m_font && !m_title.empty()) {
            const nxui::Rect inner = r.shrunk(8.f * s);
            const auto measured = m_font->measure(m_title);
            float textScale = 0.72f * s;
            if (measured.x > 0.f)
                textScale = std::min(textScale, (inner.width - 12.f) / measured.x);
            textScale = std::max(0.40f * s, textScale);
            ren.drawText(m_title,
                {inner.x + (inner.width - measured.x * textScale) * 0.5f,
                 inner.y + (inner.height - measured.y * textScale) * 0.5f},
                m_font, nxui::Color::white().withAlpha(0.96f * m_opacity),
                textScale);
        }
        return;
    }

    // Other folder styles keep chrome. Peeks, custom poster, and poster-wide
    // are drawn inside drawFolderStyle — never as a bare game-tile face.
    if (m_entryKind == GridEntryKind::Folder) {
        (void)landscapeWideTile;
        const int style = m_folderStyleIndex;
        const bool mosaic = style == switchu::folders::kFolderStyleClassic;
        const bool tallFolderPoster = tallPosterTile && m_folderCoverIsPoster
            && m_folderCover && m_folderCover->valid();
        const bool posterChrome = m_posterFrame || tallFolderPoster;
        const float inset = (posterChrome ? 6.f : (mosaic ? 10.f : 8.f)) * s;
        switchu::folders::FolderStyleDrawArgs args;
        args.renderer = &ren;
        args.bounds = r.shrunk(inset);
        args.radius = std::max(12.f, rad - 2.f);
        args.scale = s;
        args.opacity = m_opacity;
        args.styleIndex = style;
        args.accent = switchu::folders::colorForIndex(m_folderColorIndex);
        args.themeMode = m_themeMode;
        args.font = m_font;
        args.title = &m_title;
        args.cover = m_folderCover;
        args.peekCovers = m_folderPeeks;
        args.peekCoverCount = m_folderPeekCount;
        args.peekColumns = m_folderPeekColumns;
        args.peekRows = m_folderPeekRows;
        args.showCover = m_folderShowCover;
        args.focused = m_focused;
        // Grid: always keep the in-tile name (art reserved above). Single-row
        // poster tiles stay title-pill-only when art is present; empty ones
        // still get a centered name.
        const bool hasFolderArt =
            (m_folderCover && m_folderCover->valid())
            || m_folderPeekCount > 0
            || m_folderPeekComposite;
        args.drawName = !m_posterFrame || !hasFolderArt;
        args.posterAspect = posterChrome;
        args.coverIsFolderPoster = m_folderCoverIsPoster;
        args.coverIsPeekComposite = m_folderPeekComposite;
        args.tileColumns = m_widgetColumns;
        args.tileRows = m_widgetRows;
        switchu::folders::drawFolderStyle(args);
        return;
    }

    if (m_entryKind == GridEntryKind::Application && tallPosterTile) {
        const nxui::Rect card = r.shrunk(std::max(8.f, 10.f * s));
        const float contentRadius = std::max(8.f, rad - 5.f);
        // Prefer the dedicated tall face (2×3 / 1×2 / 1×3), cropped to this
        // span. Do not fall back to the streamer texture: page turns rebind a
        // square icon (or an uncropped poster) for a frame and that cover-fits
        // as the wrong art until the customized face returns.
        nxui::Texture* face = (m_tallGamePoster && m_tallGamePoster->valid())
            ? m_tallGamePoster
            : nullptr;
        if (face) {
            // Cover-fit so poster/icon aspect is never stretched into the cell.
            ren.drawTextureSubRounded(
                face, centeredCoverSource(*face, card), card,
                contentRadius, nxui::Color::white().withAlpha(m_opacity));
        } else {
            ren.drawRoundedRect(card,
                m_loadingColor.withAlpha(0.18f * m_opacity), contentRadius);
        }
        return;
    }

    // Single-row posters use m_tex; never draw landscape wide faces there.
    if (m_entryKind == GridEntryKind::Application && landscapeWideTile
        && !m_posterFrame) {
        const nxui::Rect card = r.shrunk(std::max(8.f, 10.f * s));
        const float contentRadius = std::max(8.f, rad - 5.f);
        if (m_wideGameHero && m_wideGameHero->valid()) {
            ren.drawTextureSubRounded(
                m_wideGameHero, centeredCoverSource(*m_wideGameHero, card), card,
                contentRadius, nxui::Color::white().withAlpha(m_opacity));
        } else {
            // Never fall back to m_tex here — IconStreamer often holds the tall
            // Poster (or square icon) which cover-fits as a wrong flash while
            // gridwide is decoding after page wrap / resize / layout morph.
            ren.drawRoundedRect(card,
                m_loadingColor.withAlpha(0.18f * m_opacity), contentRadius);
        }
        const nxui::Rect logoArea{card.x + 12.f * s,
                                  card.y + card.height * 0.58f,
                                  card.width * 0.58f,
                                  card.height * 0.32f};
        if (m_wideGameLogo && m_wideGameLogo->valid()) {
            const float aspect = static_cast<float>(m_wideGameLogo->width()) /
                std::max(1.f, static_cast<float>(m_wideGameLogo->height()));
            nxui::Rect logoRect = logoArea;
            if (aspect > logoArea.width / logoArea.height) {
                logoRect.height = logoArea.width / aspect;
                logoRect.y += (logoArea.height - logoRect.height) * 0.5f;
            } else {
                logoRect.width = logoArea.height * aspect;
            }
            ren.drawTexture(m_wideGameLogo, logoRect,
                            nxui::Color::white().withAlpha(0.98f * m_opacity));
        } else if (m_font && !m_title.empty()
                   && !(m_wideGameHero && m_wideGameHero->valid())
                   && !(m_tex && m_tex->valid())) {
            // Title fallback only on empty wide cards — never overlay hero/icon.
            const auto measured = m_font->measure(m_title);
            float textScale = 0.68f * s;
            if (measured.x > 0.f)
                textScale = std::min(textScale, logoArea.width / measured.x);
            ren.drawText(m_title,
                {logoArea.x, logoArea.y + (logoArea.height - measured.y * textScale) * 0.5f},
                m_font, nxui::Color::white().withAlpha(0.96f * m_opacity),
                textScale);
        }
        return;
    }

    if (!m_tex || !m_tex->valid()) {
        if (m_titleId == 0)
            return;

        const nxui::Vec2 center{r.x + r.width * 0.5f, r.y + r.height * 0.5f};
        const float outerRadius = std::clamp(std::min(r.width, r.height) * 0.105f,
                                             8.f, 16.f) * s;
        const float innerRadius = outerRadius * 0.48f;
        constexpr int kSpokes = 10;
        constexpr float kStep = 6.28318530718f / (float)kSpokes;
        const float angleBase = m_suspendPulse * 2.8f;
        for (int i = 0; i < kSpokes; ++i) {
            const float angle = angleBase + kStep * (float)i;
            const float weight = 1.f - (float)i / (float)kSpokes;
            const nxui::Color color = m_loadingColor.withAlpha(
                (0.14f + 0.72f * weight) * m_opacity);
            ren.drawLine(
                {center.x + std::cos(angle) * innerRadius,
                 center.y + std::sin(angle) * innerRadius},
                {center.x + std::cos(angle) * outerRadius,
                 center.y + std::sin(angle) * outerRadius},
                color,
                std::max(1.f, (2.4f - 0.9f * ((float)i / (float)kSpokes)) * s));
        }
        return;
    }

    // 2×2 custom faces are cropped to the live tile. Cover-fit so HOME fills
    // the card the same way the cropper preview does. Stock icons stay contain.
    if (m_entryKind == GridEntryKind::Application
        && m_widgetColumns == 2 && m_widgetRows == 2
        && m_tex && m_tex->valid()) {
        const nxui::Rect card = r.shrunk(std::max(8.f, 10.f * s));
        const float contentRadius = std::max(8.f, rad - 5.f);
        ren.drawTextureSubRounded(
            m_tex, centeredCoverSource(*m_tex, card), card,
            contentRadius, nxui::Color::white().withAlpha(m_opacity));
        return;
    }

    float inset = 8.f * s;
    nxui::Rect texRect = r.shrunk(inset);
    // Contain-fit: square icons stay square inside tall Poster tiles instead
    // of stretching to fill the 2:3 cell.
    if (m_tex->width() > 0 && m_tex->height() > 0 && texRect.width > 0.f
        && texRect.height > 0.f) {
        const float texAspect = (float)m_tex->width() / (float)m_tex->height();
        const float boxAspect = texRect.width / texRect.height;
        if (texAspect > boxAspect) {
            const float h = texRect.width / texAspect;
            texRect.y += (texRect.height - h) * 0.5f;
            texRect.height = h;
        } else if (texAspect < boxAspect) {
            const float w = texRect.height * texAspect;
            texRect.x += (texRect.width - w) * 0.5f;
            texRect.width = w;
        }
    }
    nxui::Color iconTint = nxui::Color::white().withAlpha(m_opacity);
    if (m_notLaunchable) {
        iconTint.r = 0.80f;
        iconTint.g = 0.80f;
        iconTint.b = 0.80f;
    }
    ren.drawTextureRounded(m_tex, texRect, rad - 3.f, iconTint);
}
