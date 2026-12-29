#include "AdaptiveIconLoad.hpp"

#include "core/ReturnSnapshot.hpp"
#include <cstdio>

#include <nxui/core/ImageDecode.hpp>
#include <nxui/third_party/stb/stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace switchu::icons {
namespace {

struct MonoStats {
    bool mono = false;
    float meanLuma = 0.5f;
};

MonoStats sampleMonochrome(const std::uint8_t* rgba, int w, int h) {
    MonoStats stats;
    if (!rgba || w <= 0 || h <= 0)
        return stats;

    // Sparse sample - icons are usually 256-512; a full scan is fine but this
    // keeps custom 1024s cheap.
    const int stepX = std::max(1, w / 64);
    const int stepY = std::max(1, h / 64);
    int opaque = 0;
    int colorful = 0;
    double lumaSum = 0.0;
    for (int y = 0; y < h; y += stepY) {
        for (int x = 0; x < w; x += stepX) {
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)
                                   + static_cast<std::size_t>(x)) * 4u;
            const int a = rgba[i + 3];
            if (a < 24)
                continue;
            ++opaque;
            const int r = rgba[i];
            const int g = rgba[i + 1];
            const int b = rgba[i + 2];
            const int chroma = std::max({r, g, b}) - std::min({r, g, b});
            if (chroma > 28)
                ++colorful;
            lumaSum += (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0;
        }
    }
    if (opaque < 8)
        return stats;
    // A few anti-aliased edge samples can pick up theme-panel bleed; require a
    // clear colourful majority to treat as a colour icon.
    stats.mono = (static_cast<float>(colorful) / static_cast<float>(opaque)) < 0.03f;
    stats.meanLuma = static_cast<float>(lumaSum / opaque);
    return stats;
}

// Encode grayscale (and solid black/white glyphs) as a white RGB × coverage
// alpha mask so multiply tinting by chrome textPrimary yields light or dark
// icons while mid-tone gradients survive in alpha - not flat stark silhouettes.
void normalizeToTintableMask(std::uint8_t* rgba, int w, int h, float meanLuma) {
    // Dark ink (near-black glyphs): coverage rises as luma falls.
    // Light / gray-gradient ink: coverage follows luma so soft fills keep shape.
    const bool darkInk = meanLuma < 0.45f;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        const float r = rgba[p] / 255.f;
        const float g = rgba[p + 1] / 255.f;
        const float b = rgba[p + 2] / 255.f;
        const float a = rgba[p + 3] / 255.f;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        const float ink = darkInk ? (1.f - luma) : luma;
        const float coverage = std::clamp(ink * a, 0.f, 1.f);
        // Premultiplied-safe: empty texels stay RGB 0 so tint never flashes a
        // solid white/black plate behind transparent mosaic cells.
        if (coverage <= 0.001f) {
            rgba[p] = 0;
            rgba[p + 1] = 0;
            rgba[p + 2] = 0;
            rgba[p + 3] = 0;
        } else {
            rgba[p] = 255;
            rgba[p + 1] = 255;
            rgba[p + 2] = 255;
            rgba[p + 3] = static_cast<std::uint8_t>(coverage * 255.f + 0.5f);
        }
    }
}

// Colour artwork → white×alpha *luminance* mask so multiply tint / B/W force
// keeps internal shading and gradients instead of a flat silhouette.
void buildColourCoverageMask(std::uint8_t* rgba, int w, int h) {
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        const float r = rgba[p] / 255.f;
        const float g = rgba[p + 1] / 255.f;
        const float b = rgba[p + 2] / 255.f;
        const float a = rgba[p + 3] / 255.f;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        // Mild lift so near-black ink still reads when tinted light, without
        // flattening mid-tones into a solid plate.
        const float ink = std::clamp(luma * 0.88f + 0.12f, 0.f, 1.f);
        const float coverage = std::clamp(ink * a, 0.f, 1.f);
        if (coverage <= 0.001f) {
            rgba[p] = 0;
            rgba[p + 1] = 0;
            rgba[p + 2] = 0;
            rgba[p + 3] = 0;
        } else {
            rgba[p] = 255;
            rgba[p + 1] = 255;
            rgba[p + 2] = 255;
            rgba[p + 3] = static_cast<std::uint8_t>(coverage * 255.f + 0.5f);
        }
    }
}

// Flatten: solid silhouette — shape from alpha only, no luminance/gradient detail.
void buildFlatSilhouetteMask(std::uint8_t* rgba, int w, int h) {
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        const float a = rgba[p + 3] / 255.f;
        if (a <= 0.04f) {
            rgba[p] = 0;
            rgba[p + 1] = 0;
            rgba[p + 2] = 0;
            rgba[p + 3] = 0;
        } else {
            rgba[p] = 255;
            rgba[p + 1] = 255;
            rgba[p + 2] = 255;
            // Keep source alpha for edge AA; RGB is flat white (no fill shading).
            rgba[p + 3] = static_cast<std::uint8_t>(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f);
        }
    }
}

void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    l = (mx + mn) * 0.5f;
    if (mx <= mn + 1e-6f) {
        h = 0.f;
        s = 0.f;
        return;
    }
    const float d = mx - mn;
    s = l > 0.5f ? d / (2.f - mx - mn) : d / (mx + mn);
    if (mx == r)
        h = (g - b) / d + (g < b ? 6.f : 0.f);
    else if (mx == g)
        h = (b - r) / d + 2.f;
    else
        h = (r - g) / d + 4.f;
    h /= 6.f;
}

float hue2rgb(float p, float q, float t) {
    if (t < 0.f) t += 1.f;
    if (t > 1.f) t -= 1.f;
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
}

void hslToRgb(float h, float s, float l, float& r, float& g, float& b) {
    if (s <= 1e-6f) {
        r = g = b = l;
        return;
    }
    const float q = l < 0.5f ? l * (1.f + s) : l + s - l * s;
    const float p = 2.f * l - q;
    r = hue2rgb(p, q, h + 1.f / 3.f);
    g = hue2rgb(p, q, h);
    b = hue2rgb(p, q, h - 1.f / 3.f);
}

float adjustChannelPivot(float value, float pivot) {
    // 0.5 = identity. Below desaturates/darkens toward 0; above pushes to 1.
    pivot = std::clamp(pivot, 0.f, 1.f);
    if (pivot <= 0.5f)
        return value * (pivot * 2.f);
    return value + (1.f - value) * ((pivot - 0.5f) * 2.f);
}

// Mean HSL of opaque pixels — Flatten uses this so the silhouette keeps the
// pack's character instead of jumping to chrome black/white.
bool sampleMeanHsl(const std::uint8_t* rgba, int w, int h,
                   float& outH, float& outS, float& outL) {
    outH = 0.f;
    outS = 0.45f;
    outL = 0.55f;
    if (!rgba || w <= 0 || h <= 0)
        return false;

    double sumR = 0.0, sumG = 0.0, sumB = 0.0;
    int count = 0;
    const int stepX = std::max(1, w / 48);
    const int stepY = std::max(1, h / 48);
    for (int y = 0; y < h; y += stepY) {
        for (int x = 0; x < w; x += stepX) {
            const std::size_t p = (static_cast<std::size_t>(y) * w + x) * 4u;
            if (rgba[p + 3] < 32)
                continue;
            sumR += rgba[p] / 255.0;
            sumG += rgba[p + 1] / 255.0;
            sumB += rgba[p + 2] / 255.0;
            ++count;
        }
    }
    if (count <= 0)
        return false;

    float r = static_cast<float>(sumR / count);
    float g = static_cast<float>(sumG / count);
    float b = static_cast<float>(sumB / count);
    rgbToHsl(r, g, b, outH, outS, outL);
    if (outS < 0.08f)
        outS = 0.45f; // near-gray art still gets a usable flat colour
    outL = std::clamp(outL, 0.22f, 0.82f);
    return true;
}

void fillSilhouetteWithHsl(std::uint8_t* rgba, int w, int h,
                           float hue, float sat, float light) {
    if (!rgba || w <= 0 || h <= 0)
        return;
    float r = 0.f, g = 0.f, b = 0.f;
    hslToRgb(std::clamp(hue, 0.f, 1.f),
             std::clamp(sat, 0.f, 1.f),
             std::clamp(light, 0.f, 1.f),
             r, g, b);
    const auto R = static_cast<std::uint8_t>(r * 255.f + 0.5f);
    const auto G = static_cast<std::uint8_t>(g * 255.f + 0.5f);
    const auto B = static_cast<std::uint8_t>(b * 255.f + 0.5f);
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        if (rgba[p + 3] < 8)
            continue;
        rgba[p] = R;
        rgba[p + 1] = G;
        rgba[p + 2] = B;
    }
}

void applyGrayscaleRgb(std::uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0)
        return;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        if (rgba[p + 3] < 8)
            continue;
        const float r = rgba[p] / 255.f;
        const float g = rgba[p + 1] / 255.f;
        const float b = rgba[p + 2] / 255.f;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        const auto v = static_cast<std::uint8_t>(std::clamp(luma, 0.f, 1.f) * 255.f + 0.5f);
        rgba[p] = v;
        rgba[p + 1] = v;
        rgba[p + 2] = v;
    }
}

// Rotate every pixel's hue and pivot sat/light - keeps multi-colour artwork
// multi-colour (Photoshop Hue/Saturation style), unlike a flat colorize.
void applyHslAdjust(std::uint8_t* rgba, int w, int h, const HslAdjust& adj,
                    bool chromaticOnly = false) {
    if (!rgba || w <= 0 || h <= 0 || !adj.enabled)
        return;
    const float hueOff = std::clamp(adj.hue, 0.f, 1.f) - 0.5f;
    const bool hueId = std::fabs(hueOff) < 0.0005f;
    const bool satId = std::fabs(adj.sat - 0.5f) < 0.0005f;
    const bool lightId = std::fabs(adj.light - 0.5f) < 0.0005f;
    if (hueId && satId && lightId)
        return;

    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        if (rgba[p + 3] < 8)
            continue;
        const int chroma = std::max({rgba[p], rgba[p + 1], rgba[p + 2]})
            - std::min({rgba[p], rgba[p + 1], rgba[p + 2]});
        if (chromaticOnly && chroma <= 28)
            continue;
        float r = rgba[p] / 255.f;
        float g = rgba[p + 1] / 255.f;
        float b = rgba[p + 2] / 255.f;
        float h = 0.f, s = 0.f, l = 0.f;
        rgbToHsl(r, g, b, h, s, l);
        if (!hueId) {
            h += hueOff;
            h -= std::floor(h);
        }
        if (!satId)
            s = std::clamp(adjustChannelPivot(s, adj.sat), 0.f, 1.f);
        if (!lightId)
            l = std::clamp(adjustChannelPivot(l, adj.light), 0.f, 1.f);
        hslToRgb(h, s, l, r, g, b);
        rgba[p] = static_cast<std::uint8_t>(std::clamp(r, 0.f, 1.f) * 255.f + 0.5f);
        rgba[p + 1] = static_cast<std::uint8_t>(std::clamp(g, 0.f, 1.f) * 255.f + 0.5f);
        rgba[p + 2] = static_cast<std::uint8_t>(std::clamp(b, 0.f, 1.f) * 255.f + 0.5f);
    }
}

// Grayscale plate → single-hue colorize (absolute H/S; Light pivots luma).
void applyGrayscaleColorize(std::uint8_t* rgba, int w, int h, const HslAdjust& adj) {
    if (!rgba || w <= 0 || h <= 0 || !adj.enabled)
        return;
    const float hue = std::clamp(adj.hue, 0.f, 1.f);
    const float sat = std::clamp(adj.sat, 0.f, 1.f);
    const float light = std::clamp(adj.light, 0.f, 1.f);
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = i * 4u;
        if (rgba[p + 3] < 8)
            continue;
        // Expect gray R=G=B; recompute luma if a colour pixel slipped through.
        const float r0 = rgba[p] / 255.f;
        const float g0 = rgba[p + 1] / 255.f;
        const float b0 = rgba[p + 2] / 255.f;
        const float luma = 0.2126f * r0 + 0.7152f * g0 + 0.0722f * b0;
        const float l = std::clamp(adjustChannelPivot(luma, light), 0.f, 1.f);
        float r = 0.f, g = 0.f, b = 0.f;
        hslToRgb(hue, sat, l, r, g, b);
        rgba[p] = static_cast<std::uint8_t>(std::clamp(r, 0.f, 1.f) * 255.f + 0.5f);
        rgba[p + 1] = static_cast<std::uint8_t>(std::clamp(g, 0.f, 1.f) * 255.f + 0.5f);
        rgba[p + 2] = static_cast<std::uint8_t>(std::clamp(b, 0.f, 1.f) * 255.f + 0.5f);
    }
}

} // namespace

void applyHslAdjustToRgba(std::uint8_t* rgba, int w, int h, const HslAdjust& adj) {
    applyHslAdjust(rgba, w, h, adj);
}

bool meanHslFromRgba(const std::uint8_t* rgba, int w, int h,
                     float& outH, float& outS, float& outL) {
    return sampleMeanHsl(rgba, w, h, outH, outS, outL);
}

void applyFollowPackTintToRgba(std::uint8_t* rgba, int w, int h,
                               const FollowPackTintRequest& req) {
    if (!rgba || w <= 0 || h <= 0)
        return;
    const HslAdjust& pack = req.pack;
    if (!pack.enabled && !pack.flatten && !pack.grayscale)
        return;

    // Same presentation the pack glyphs already use. Match theme writes its
    // computed hue/sat/light pivots into pack, so Follow just reapplies them.
    if (pack.flatten) {
        float meanH = 0.f, meanS = 0.45f, meanL = 0.55f;
        sampleMeanHsl(rgba, w, h, meanH, meanS, meanL);
        buildFlatSilhouetteMask(rgba, w, h);
        float fillH = meanH;
        float fillS = meanS;
        float fillL = meanL;
        if (pack.grayscale) {
            if (pack.enabled) {
                fillH = std::clamp(pack.hue, 0.f, 1.f);
                fillS = std::clamp(pack.sat, 0.f, 1.f);
                fillL = std::clamp(adjustChannelPivot(meanL, pack.light), 0.f, 1.f);
            } else {
                fillS = 0.f;
            }
        } else if (pack.enabled) {
            const float hueOff = std::clamp(pack.hue, 0.f, 1.f) - 0.5f;
            fillH += hueOff;
            fillH -= std::floor(fillH);
            fillS = std::clamp(adjustChannelPivot(meanS, pack.sat), 0.f, 1.f);
            fillL = std::clamp(adjustChannelPivot(meanL, pack.light), 0.f, 1.f);
        }
        fillSilhouetteWithHsl(rgba, w, h, fillH, fillS, fillL);
        return;
    }

    if (pack.grayscale) {
        applyGrayscaleRgb(rgba, w, h);
        if (pack.enabled)
            applyGrayscaleColorize(rgba, w, h, pack);
        return;
    }

    if (!pack.enabled)
        return;

    // Colour mode is the pack's relative HSL rotate. White/gray have no hue
    // (rgbToHsl stores 0); sat toward 1 would paint that fake hue. Leave them.
    applyHslAdjust(rgba, w, h, pack, true);
}

void buildColourContrastMaskInPlace(std::uint8_t* rgba, int w, int h) {
    buildColourCoverageMask(rgba, w, h);
}

ColourIconForce resolveColourIconContrast(float iconMeanLuma,
                                          float backdropLuma,
                                          ColourIconForce previous) {
    // Adaptive contrast exists to rescue artwork that would disappear against
    // the plate behind it, not to flatten every colour icon into a silhouette.
    // So: keep the authored colours as soon as the glyph is clearly lighter or
    // darker than the plate, and only force black/white when the two are too
    // close to read.
    if (!(backdropLuma >= 0.f) || !(iconMeanLuma >= 0.f))
        return ColourIconForce::None;

    const float delta = std::fabs(iconMeanLuma - backdropLuma);
    // Hysteresis: once forced, require a slightly larger gap to go back to
    // colour so focus skims do not flicker.
    const float keepColourDelta = (previous == ColourIconForce::None) ? 0.22f : 0.26f;
    if (delta >= keepColourDelta)
        return ColourIconForce::None;

    return backdropLuma < 0.5f ? ColourIconForce::White : ColourIconForce::Black;
}

bool decodeMaybeAdaptiveIcon(const std::string& path,
                             DecodedAdaptiveIcon& out,
                             int maxSide,
                             const HslAdjust* hslAdjust,
                             bool wantContrastMask) {
    out = DecodedAdaptiveIcon{};
    if (path.empty())
        return false;

    int w = 0, h = 0;
    // Shrink during decode so a large pack/preview PNG does not keep a full
    // RGBA buffer only to nearest-neighbour it down immediately after.
    std::uint8_t* data = nxui::image::decodeFile(path.c_str(), maxSide, w, h);
    if (!data || w <= 0 || h <= 0) {
        if (data)
            std::free(data);
        return false;
    }

    std::uint8_t* owned = data;
    if (maxSide > 0 && (w > maxSide || h > maxSide)) {
        const float scale = std::min(static_cast<float>(maxSide) / w,
                                     static_cast<float>(maxSide) / h);
        const int dw = std::max(1, static_cast<int>(w * scale));
        const int dh = std::max(1, static_cast<int>(h * scale));
        auto* scaled = static_cast<std::uint8_t*>(
            std::malloc(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4u));
        if (scaled) {
            for (int y = 0; y < dh; ++y) {
                const int sy = y * h / dh;
                for (int x = 0; x < dw; ++x) {
                    const int sx = x * w / dw;
                    std::memcpy(scaled + (static_cast<std::size_t>(y) * dw + x) * 4u,
                                data + (static_cast<std::size_t>(sy) * w + sx) * 4u,
                                4u);
                }
            }
            std::free(data);
            owned = scaled;
            w = dw;
            h = dh;
        }
    }

    out.w = w;
    out.h = h;

    const bool hasPresentation = hslAdjust
        && (hslAdjust->enabled || hslAdjust->flatten || hslAdjust->grayscale);

    // Plain screenshots/covers (theme previews): never run icon mono heuristics.
    // Flat Default Light/Dark cards were classified as mono masks, which produced
    // broken GPU uploads and soft-locks when opening detail.
    if (!wantContrastMask && !hasPresentation) {
        out.adaptive = false;
        out.meanLuma = 0.f;
        out.rgba.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
        std::free(owned);
        return true;
    }

    const MonoStats mono = sampleMonochrome(owned, w, h);
    out.meanLuma = mono.meanLuma;

    const bool forceMono = hslAdjust && hslTreatsAsMono(*hslAdjust);
    const bool grayColour = hslAdjust && hslAdjust->grayscale && hslAdjust->enabled
        && !hslAdjust->flatten;

    // Flatten: solid silhouette filled with the icon's mean colour (keeps hue).
    // Custom tint pivots that mean H/S/L; +Grayscale with tint uses absolute H/S
    // (uniform accent fill). Never chrome B/W — that was forcing black on Light.
    if (hslAdjust && hslAdjust->flatten) {
        float meanH = 0.f, meanS = 0.45f, meanL = 0.55f;
        sampleMeanHsl(owned, w, h, meanH, meanS, meanL);
        buildFlatSilhouetteMask(owned, w, h);

        float fillH = meanH;
        float fillS = meanS;
        float fillL = meanL;
        if (hslAdjust->grayscale) {
            if (hslAdjust->enabled) {
                fillH = std::clamp(hslAdjust->hue, 0.f, 1.f);
                fillS = std::clamp(hslAdjust->sat, 0.f, 1.f);
                fillL = std::clamp(adjustChannelPivot(meanL, hslAdjust->light), 0.f, 1.f);
            } else {
                fillS = 0.f;
            }
        } else if (hslAdjust->enabled) {
            const float hueOff = std::clamp(hslAdjust->hue, 0.f, 1.f) - 0.5f;
            fillH += hueOff;
            fillH -= std::floor(fillH);
            fillS = std::clamp(adjustChannelPivot(meanS, hslAdjust->sat), 0.f, 1.f);
            fillL = std::clamp(adjustChannelPivot(meanL, hslAdjust->light), 0.f, 1.f);
        }
        fillSilhouetteWithHsl(owned, w, h, fillH, fillS, fillL);

        out.adaptive = false;
        out.rgba.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
        std::free(owned);
        return !out.rgba.empty();
    }

    if (forceMono || mono.mono) {
        normalizeToTintableMask(owned, w, h, mono.meanLuma);
        out.adaptive = true;
        out.rgba.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
        std::free(owned);
        return true;
    }

    if (grayColour) {
        applyGrayscaleRgb(owned, w, h);
        applyGrayscaleColorize(owned, w, h, *hslAdjust);
        if (wantContrastMask) {
            out.contrastMask.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
            buildColourCoverageMask(out.contrastMask.data(), w, h);
        }
        out.adaptive = false;
        out.rgba.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
        std::free(owned);
        return !out.rgba.empty();
    }

    if (wantContrastMask) {
        out.contrastMask.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
        buildColourCoverageMask(out.contrastMask.data(), w, h);
    }
    if (hslAdjust && hslAdjust->enabled)
        applyHslAdjust(owned, w, h, *hslAdjust);

    out.adaptive = false;
    out.rgba.assign(owned, owned + static_cast<std::size_t>(w) * h * 4u);
    std::free(owned);
    return !out.rgba.empty();
}

bool loadPlainTexture(nxui::Texture& out, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                      const std::string& path, int maxSide) {
    namespace snap = switchu::return_snapshot;
    if (!snap::active())
        return out.loadFromFile(gpu, ren, path, maxSide);
    const std::uint64_t stamp = snap::fileStamp(path);
    const std::string key = path + "|plain|" + std::to_string(maxSide);
    snap::Rgba cached;
    if (snap::getRgba(key, stamp, cached))
        return out.loadFromPixels(gpu, ren, cached.pixels.data(), cached.w, cached.h);
    int w = 0, h = 0;
    std::uint8_t* data = stamp ? nxui::image::decodeFile(path.c_str(), maxSide, w, h) : nullptr;
    if (!data)
        return out.loadFromFile(gpu, ren, path, maxSide);
    cached.w = w;
    cached.h = h;
    cached.pixels.assign(data, data + static_cast<std::size_t>(w) * h * 4u);
    snap::putRgba(key, stamp, cached);
    const bool ok = out.loadFromPixels(gpu, ren, data, w, h);
    std::free(data);
    return ok;
}

bool loadMaybeAdaptiveIcon(nxui::Texture& out,
                           nxui::GpuDevice& gpu,
                           nxui::Renderer& ren,
                           const std::string& path,
                           bool* outAdaptive,
                           int maxSide,
                           float* outMeanLuma,
                           nxui::Texture* outContrastMask,
                           const HslAdjust* hslAdjust) {
    if (outAdaptive)
        *outAdaptive = false;
    if (outMeanLuma)
        *outMeanLuma = 0.5f;

    DecodedAdaptiveIcon decoded;
    namespace snap = switchu::return_snapshot;
    std::string snapKey;
    std::uint64_t snapStamp = 0;
    bool fromSnapshot = false;
    if (snap::active() && !path.empty()) {
        char params[128];
        const HslAdjust hsl = hslAdjust ? *hslAdjust : HslAdjust{};
        std::snprintf(params, sizeof(params), "|ui|%d|%d|%d|%.4f|%.4f|%.4f|%d|%d",
                      maxSide, outContrastMask ? 1 : 0, hslAdjust && hsl.enabled ? 1 : 0,
                      hsl.hue, hsl.sat, hsl.light, hsl.flatten ? 1 : 0, hsl.grayscale ? 1 : 0);
        snapKey = path + params;
        snapStamp = snap::fileStamp(path);
        snap::Rgba cached;
        if (snap::getRgba(snapKey, snapStamp, cached)
            && (cached.extra.empty() || cached.extra.size() == cached.pixels.size())) {
            decoded.w = cached.w;
            decoded.h = cached.h;
            decoded.adaptive = (cached.flags & 1u) != 0;
            decoded.meanLuma = cached.value;
            decoded.rgba = std::move(cached.pixels);
            decoded.contrastMask = std::move(cached.extra);
            fromSnapshot = true;
        }
    }
    if (!fromSnapshot) {
        if (!decodeMaybeAdaptiveIcon(path, decoded, maxSide, hslAdjust, outContrastMask != nullptr))
            return false;
        if (snapStamp != 0) {
            snap::Rgba entry;
            entry.w = decoded.w;
            entry.h = decoded.h;
            entry.flags = decoded.adaptive ? 1u : 0u;
            entry.value = decoded.meanLuma;
            entry.pixels = decoded.rgba;
            entry.extra = decoded.contrastMask;
            snap::putRgba(snapKey, snapStamp, entry);
        }
    }

    if (outMeanLuma)
        *outMeanLuma = decoded.meanLuma;
    if (outAdaptive)
        *outAdaptive = decoded.adaptive;

    const bool ok = out.loadFromPixels(gpu, ren, decoded.rgba.data(), decoded.w, decoded.h);
    if (ok && outContrastMask && !decoded.contrastMask.empty())
        outContrastMask->loadFromPixels(gpu, ren, decoded.contrastMask.data(), decoded.w, decoded.h);
    return ok;
}

namespace {

// Icon-pack discovery calls probeIconLooksColour for every pack on every Theme
// Shop refresh, and each call fully decodes a PNG from the SD card (200+ ms in
// total on a stocked console). The answer only changes when the file does, so
// remember it keyed by path and validated against file size + mtime.
struct ColourProbeEntry {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
    bool colour = false;
};
struct MeanHslProbeEntry {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
    float h = 0.f;
    float s = 0.45f;
    float l = 0.55f;
    bool ok = false;
};
std::mutex g_colourProbeMutex;
std::unordered_map<std::string, ColourProbeEntry> g_colourProbeCache;
std::unordered_map<std::string, MeanHslProbeEntry> g_meanHslProbeCache;

} // namespace

bool probeIconLooksColour(const std::string& path) {
    if (path.empty())
        return false;

    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    const bool haveSize = !ec;
    ec.clear();
    const auto mtime = std::filesystem::last_write_time(path, ec);
    const bool haveStamp = haveSize && !ec;
    if (haveStamp) {
        std::lock_guard<std::mutex> lock(g_colourProbeMutex);
        const auto it = g_colourProbeCache.find(path);
        if (it != g_colourProbeCache.end()
            && it->second.size == size && it->second.mtime == mtime)
            return it->second.colour;
    }

    int w = 0, h = 0;
    // Colour-vs-mono only samples pixels; 128 px is enough and avoids a full
    // decode of a large custom icon just to classify it.
    std::uint8_t* data = nxui::image::decodeFile(path.c_str(), 128, w, h);
    if (!data || w <= 0 || h <= 0) {
        if (data)
            std::free(data);
        return false;
    }
    const MonoStats stats = sampleMonochrome(data, w, h);
    std::free(data);
    const bool colour = !stats.mono;
    if (haveStamp) {
        std::lock_guard<std::mutex> lock(g_colourProbeMutex);
        if (g_colourProbeCache.size() >= 256)
            g_colourProbeCache.clear();
        g_colourProbeCache[path] = ColourProbeEntry{size, mtime, colour};
    }
    return colour;
}

bool probeIconMeanHsl(const std::string& path, float& outH, float& outS, float& outL) {
    outH = 0.f;
    outS = 0.45f;
    outL = 0.55f;
    if (path.empty())
        return false;

    std::error_code stampEc;
    const std::uintmax_t size = std::filesystem::file_size(path, stampEc);
    const bool haveSize = !stampEc;
    stampEc.clear();
    const auto mtime = std::filesystem::last_write_time(path, stampEc);
    const bool haveStamp = haveSize && !stampEc;
    if (haveStamp) {
        std::lock_guard<std::mutex> lock(g_colourProbeMutex);
        const auto it = g_meanHslProbeCache.find(path);
        if (it != g_meanHslProbeCache.end()
            && it->second.size == size && it->second.mtime == mtime) {
            outH = it->second.h;
            outS = it->second.s;
            outL = it->second.l;
            return it->second.ok;
        }
    }

    namespace snap = switchu::return_snapshot;
    const bool useSnap = haveSize && size > 0 && snap::active();
    const std::string snapKey = useSnap ? path + "|hsl" : std::string();
    snap::Blob cached;
    bool ok = false;
    if (useSnap && snap::get(snapKey, size, cached) && cached.size() == sizeof(float) * 4) {
        float v[4];
        std::memcpy(v, cached.data(), sizeof(v));
        outH = v[0];
        outS = v[1];
        outL = v[2];
        ok = v[3] != 0.f;
    } else {
        int w = 0, h = 0;
        std::uint8_t* data = nxui::image::decodeFile(path.c_str(), 128, w, h);
        if (!data || w <= 0 || h <= 0) {
            if (data)
                std::free(data);
            return false;
        }
        ok = sampleMeanHsl(data, w, h, outH, outS, outL);
        std::free(data);
        if (useSnap) {
            const float v[4] = {outH, outS, outL, ok ? 1.f : 0.f};
            snap::Blob blob(sizeof(v));
            std::memcpy(blob.data(), v, sizeof(v));
            snap::put(snapKey, size, blob);
        }
    }
    if (haveStamp) {
        std::lock_guard<std::mutex> lock(g_colourProbeMutex);
        if (g_meanHslProbeCache.size() >= 256)
            g_meanHslProbeCache.clear();
        g_meanHslProbeCache[path] = MeanHslProbeEntry{size, mtime, outH, outS, outL, ok};
    }
    return ok;
}

namespace {

float pivotToReach(float from, float target) {
    from = std::clamp(from, 0.001f, 0.999f);
    target = std::clamp(target, 0.f, 1.f);
    if (std::fabs(from - target) < 0.0005f)
        return 0.5f;
    if (target <= from) {
        // target = from * (pivot * 2) when pivot <= 0.5
        return std::clamp(target / (2.f * from), 0.f, 0.5f);
    }
    // target = from + (1 - from) * ((pivot - 0.5) * 2)
    return std::clamp((target - from) / (2.f * (1.f - from)) + 0.5f, 0.5f, 1.f);
}

} // namespace

MatchThemePivots computeMatchThemePivots(float meanH, float meanS, float meanL,
                                        float accentH, float accentS, float accentL) {
    MatchThemePivots out;
    meanH -= std::floor(meanH);
    accentH -= std::floor(accentH);
    meanS = std::clamp(meanS, 0.f, 1.f);
    meanL = std::clamp(meanL, 0.f, 1.f);
    accentS = std::clamp(accentS, 0.f, 1.f);
    accentL = std::clamp(accentL, 0.f, 1.f);
    // Weak / near-gray accents still get a usable colour (same floor Flatten uses).
    if (accentS < 0.08f)
        accentS = 0.45f;
    accentL = std::clamp(accentL, 0.22f, 0.82f);

    float hue = 0.5f + (accentH - meanH);
    hue -= std::floor(hue);
    out.hue = std::clamp(hue, 0.f, 1.f);
    out.sat = pivotToReach(meanS, accentS);
    out.light = pivotToReach(meanL, accentL);
    return out;
}

} // namespace switchu::icons
