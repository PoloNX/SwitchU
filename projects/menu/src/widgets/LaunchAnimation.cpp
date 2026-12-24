#include "LaunchAnimation.hpp"
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cmath>

namespace {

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

nxui::Rect lerpRect(const nxui::Rect& a, const nxui::Rect& b, float t) {
    return {a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.width + (b.width - a.width) * t,
            a.height + (b.height - a.height) * t};
}

nxui::Rect posterFrameInTile(const nxui::Rect& tile) {
    // Single-row posters are 2:3. Grid 1x2 / 1x3 must not use this remap.
    constexpr float kPosterAspect = 2.f / 3.f;
    if (tile.width <= 1.f || tile.height <= 1.f)
        return tile;
    float w = tile.width;
    float h = w / kPosterAspect;
    if (h > tile.height) {
        h = tile.height;
        w = h * kPosterAspect;
    }
    return {tile.x + (tile.width - w) * 0.5f,
            tile.y + (tile.height - h) * 0.5f, w, h};
}

nxui::Rect fitAspectRect(float aspect, float canvasW, float canvasH,
                         float maxWFrac, float maxHFrac) {
    const float maxW = std::max(8.f, canvasW * maxWFrac);
    const float maxH = std::max(8.f, canvasH * maxHFrac);
    float w = maxW;
    float h = aspect > 0.01f ? w / aspect : maxH;
    if (h > maxH) {
        h = maxH;
        w = h * aspect;
    }
    return {(canvasW - w) * 0.5f, (canvasH - h) * 0.5f, w, h};
}

// Pull back, snap past the opened frame, then settle. Used only by Expand.
float slingshotEase(float t) {
    t = std::clamp(t, 0.f, 1.f);
    constexpr float kPullEnd = 0.16f;
    constexpr float kPullAmt = 0.05f;
    if (t <= kPullEnd) {
        const float u = t / kPullEnd;
        return -kPullAmt * nxui::Easing::outCubic(u);
    }
    const float u = (t - kPullEnd) / (1.f - kPullEnd);
    const float snapped = nxui::Easing::outBack(u);
    return -kPullAmt + (1.f + kPullAmt) * snapped;
}

} // namespace


void LaunchAnimation::start(const nxui::Rect& from, const nxui::Texture* tex, float cornerRadius,
                            const nxui::Color& panelColor, const nxui::Color& borderColor,
                            uint64_t titleId, AccountUid uid,
                            LaunchCallback onLaunch, nxui::VoidCallback onDone,
                            bool preservePosterAspect, float artInset,
                            const nxui::Texture* parentTex)
{
    m_from         = preservePosterAspect ? posterFrameInTile(from) : from;
    m_artInset     = std::max(0.f, artInset);
    m_tex          = tex;
    m_parentTex    = parentTex;
    m_cornerRadius = cornerRadius;
    m_panelColor   = panelColor;
    m_borderColor  = borderColor;
    m_titleId      = titleId;
    m_uid          = uid;
    m_onLaunch     = std::move(onLaunch);
    m_onDone       = std::move(onDone);
    m_timer        = 0.f;
    m_playing      = true;
    m_resume       = false;
    m_launched     = false;
    m_doneCalled   = false;
    m_postLaunchHold = false;

    if (m_style == 1) {
        const nxui::Texture* art = (m_parentTex && m_parentTex->valid())
            ? m_parentTex
            : m_tex;
        float aspect = m_from.height > 1.f ? m_from.width / m_from.height : 1.f;
        if (art && art->valid() && art->height() > 0)
            aspect = static_cast<float>(art->width())
                / static_cast<float>(art->height());
        const bool portrait = m_canvasH > m_canvasW + 0.5f;
        m_target = fitAspectRect(aspect, m_canvasW, m_canvasH,
                                 portrait ? 0.78f : 0.62f,
                                 portrait ? 0.56f : 0.86f);
        return;
    }

    // Keep the source aspect (square icons stay square; grid tiles keep their
    // span; single-row posters stay 2:3). Tall tiles get a larger zoom so they
    // can cover the clock and title caption.
    const bool poster = preservePosterAspect
        || m_from.height > m_from.width * 1.15f;
    const float zoomScale = poster ? 2.55f : 1.8f;
    const bool portrait = m_canvasH > m_canvasW + 0.5f;
    const float maxW = m_canvasW * (portrait ? (poster ? 0.72f : 0.62f)
                                             : (poster ? 0.42f : 0.55f));
    const float maxH = m_canvasH * (portrait ? (poster ? 0.48f : 0.42f)
                                             : (poster ? 0.92f : 0.72f));
    float tw = std::max(1.f, m_from.width) * zoomScale;
    float th = std::max(1.f, m_from.height) * zoomScale;
    const float fit = std::min(1.f, std::min(maxW / tw, maxH / th));
    tw *= fit;
    th *= fit;
    m_target = {(m_canvasW - tw) * 0.5f, (m_canvasH - th) * 0.5f, tw, th};
}

void LaunchAnimation::startResume(nxui::VoidCallback onDone) {
    m_from = {};
    m_target = {};
    m_tex = nullptr;
    m_parentTex = nullptr;
    m_titleId = 0;
    m_uid = {};
    m_onLaunch = {};
    m_onDone = std::move(onDone);
    m_timer = 0.f;
    m_playing = true;
    m_resume = true;
    m_launched = false;
    m_doneCalled = false;
    m_postLaunchHold = false;
}

void LaunchAnimation::onUpdate(float dt) {
    if (!m_playing) return;
    m_timer += dt;

    if (m_resume) {
        if (m_timer >= kResumeTotalDur) {
            if (!m_doneCalled) {
                m_doneCalled = true;
                if (m_onDone)
                    m_onDone();
                m_postLaunchHold = true;
            }
            // Keep black briefly after the resume command so the menu does not
            // flash back while the applet is handing off.
            if (!m_postLaunchHold || m_timer >= kResumeTotalDur + 0.08f)
                m_playing = false;
        }
        return;
    }

    const float totalDur = totalDuration();
    if (m_timer >= totalDur) {
        if (!m_launched) {
            m_launched = true;
            if (m_titleId != 0 && m_onLaunch) {
                m_onLaunch(m_titleId, m_uid);
                m_postLaunchHold = true;
            }
        }
        if (!m_doneCalled) {
            m_doneCalled = true;
            if (m_onDone) {
                m_onDone();
                m_postLaunchHold = true;
            }
        }
        if (!m_postLaunchHold || m_timer >= totalDur + kPostLaunchBlackHold) {
            m_playing = false;
        }
    }
}

void LaunchAnimation::onRender(nxui::Renderer& ren) {
    if (!m_playing) return;

    if (m_resume) {
        float alpha = 1.f;
        if (m_timer < kResumeFadeDur)
            alpha = nxui::Easing::outCubic(std::min(m_timer / kResumeFadeDur, 1.f));
        ren.drawRect({0, 0, m_canvasW, m_canvasH}, nxui::Color(0, 0, 0, alpha));
        return;
    }

    float t = m_timer;
    const float zoomDur = zoomDuration();
    const float holdDur = holdDuration();
    const float iconEnd = zoomDur + holdDur + fadeDuration();

    float zoomT = std::min(t / zoomDur, 1.f);
    float ez = m_style == 1
        ? slingshotEase(zoomT)
        : nxui::Easing::outCubic(zoomT);
    const float ezClamped = std::clamp(ez, 0.f, 1.f);
    const float fadeAlpha = 1.f;

    // Keep HOME dimmed through the end so the menu never flashes back before launch.
    const float dimTarget = m_style == 1 ? 0.90f : 0.50f;
    float dimAlpha = m_style == 1
        ? dimTarget * nxui::Easing::outCubic(zoomT)
        : dimTarget * ezClamped;
    ren.drawRect({0, 0, m_canvasW, m_canvasH}, nxui::Color(0, 0, 0, dimAlpha));

    auto overlayLaunchBlack = [&]() {
        if (t < iconEnd)
            return;
        float bt = (t - iconEnd) / kBlackDur;
        float blackAlpha = std::min(bt, 1.f);
        ren.drawRect({0, 0, m_canvasW, m_canvasH},
                     nxui::Color(0, 0, 0, blackAlpha));
    };

    if (m_style == 1) {
        nxui::Rect fromFace = m_from.shrunk(m_artInset);
        if (fromFace.width < 2.f || fromFace.height < 2.f)
            fromFace = m_from;
        nxui::Rect animRect = lerpRect(fromFace, m_target, ez);
        // Fade the tile chrome across the whole expand so the border eases out
        // with the crop instead of dropping in the first frames.
        const float chrome = (1.f - nxui::Easing::inOutCubic(ezClamped)) * fadeAlpha;
        const float radius = m_cornerRadius * (1.f - 0.70f * ezClamped);
        if (chrome > 0.01f) {
            nxui::Color body = m_panelColor.withAlpha(m_panelColor.a * chrome);
            ren.drawRoundedRect(animRect, body, radius);
            nxui::Color border = m_borderColor.withAlpha(m_borderColor.a * chrome);
            ren.drawRoundedRectOutline(animRect, border, radius, 1.f);
        }

        const nxui::Texture* parent = (m_parentTex && m_parentTex->valid())
            ? m_parentTex : nullptr;
        // Keep the HOME crop at the start, then let dest aspect open the parent
        // image. Cover-fit into the morphing rect is the crop-to-full transform.
        const float cross = parent
            ? nxui::Easing::inOutCubic(std::clamp((zoomT - 0.08f) / 0.18f, 0.f, 1.f))
            : 0.f;

        if (m_tex && m_tex->valid() && cross < 0.999f) {
            nxui::Rect tileRect = animRect;
            if (fromFace.height > 1.f && animRect.height > 1.f) {
                const float tileAspect = fromFace.width / fromFace.height;
                tileRect.width = animRect.height * tileAspect;
                if (tileRect.width > animRect.width) {
                    tileRect.width = animRect.width;
                    tileRect.height = tileRect.width / tileAspect;
                }
                tileRect.x = animRect.x + (animRect.width - tileRect.width) * 0.5f;
                tileRect.y = animRect.y + (animRect.height - tileRect.height) * 0.5f;
            }
            ren.drawTextureSubRounded(
                m_tex, centeredCoverSource(*m_tex, tileRect), tileRect, radius,
                nxui::Color::white().withAlpha(fadeAlpha * (1.f - cross)));
        }
        if (parent) {
            ren.drawTextureSubRounded(
                parent, centeredCoverSource(*parent, animRect), animRect, radius,
                nxui::Color::white().withAlpha(fadeAlpha * (m_tex && m_tex->valid()
                    ? std::max(cross, 0.001f) : 1.f)));
        }
        overlayLaunchBlack();
        return;
    }

    float x = m_from.x + (m_target.x - m_from.x) * ez;
    float y = m_from.y + (m_target.y - m_from.y) * ez;
    float w = m_from.width  + (m_target.width  - m_from.width)  * ez;
    float h = m_from.height + (m_target.height - m_from.height) * ez;
    float cr = m_cornerRadius * (1.f + 0.3f * ez);

    float pulseScale = 1.f;
    if (t > zoomDur && t < zoomDur + holdDur) {
        float pt = (t - zoomDur) / holdDur;
        pulseScale = 1.f + 0.04f * std::sin(pt * 3.14159f * 2.f);
    }

    float pw = w * pulseScale;
    float ph = h * pulseScale;
    float px = x + (w - pw) * 0.5f;
    float py = y + (h - ph) * 0.5f;
    nxui::Rect animRect = {px, py, pw, ph};

    nxui::Color body = m_panelColor.withAlpha(m_panelColor.a * fadeAlpha);
    ren.drawRoundedRect(animRect, body, cr);

    nxui::Rect shine = {animRect.x, animRect.y, animRect.width, animRect.height * 0.4f};
    ren.drawRoundedRect(shine, nxui::Color(1, 1, 1, 0.06f * fadeAlpha), cr);

    nxui::Color border = m_borderColor.withAlpha(m_borderColor.a * fadeAlpha);
    ren.drawRoundedRectOutline(animRect, border, cr, 1.f);

    if (m_tex && m_tex->valid()) {
        // Scale the HOME face inset with the zoom so dest aspect stays matched
        // to the baked tile crop for the whole animation.
        const float zoom = m_from.width > 1.f ? (animRect.width / m_from.width) : 1.f;
        nxui::Rect texRect = animRect.shrunk(m_artInset * zoom);
        if (texRect.width < 2.f || texRect.height < 2.f)
            texRect = animRect;
        // Cover-fit like GlossyIcon posters — never stretch into the frame.
        ren.drawTextureSubRounded(
            m_tex, centeredCoverSource(*m_tex, texRect), texRect, cr - 4.f,
            nxui::Color::white().withAlpha(fadeAlpha));
    }
    overlayLaunchBlack();
}
