#include "AppletButton.hpp"
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cmath>
#include <utility>


AppletButton::AppletButton() {
    setCornerRadius(16.f);
    setPadding(6.f);
    setLiquidGlassEnabled(true);
    setForceLiquidGlass(true);
    setBlurEnabled(false);
    setBorderWidth(2.2f);
    // Sidebar chrome: one tap opens (Album / Settings / Theme Shop / …).
    setActivateOnFirstTouch(true);
    m_i18nListenerId = nxui::I18n::instance().addLanguageChangedListener([this]() {
        refreshLocalizedLabel();
    });
}

AppletButton::~AppletButton() {
    // Persist mid-unwrap before the rail button is torn down (remount / rebuild).
    completeGiftUnwrapNow();
    nxui::I18n::instance().removeLanguageChangedListener(m_i18nListenerId);
}

void AppletButton::setLabel(const std::string& l) {
    m_useLabelKey = false;
    m_labelSource = l;
    refreshLocalizedLabel();
}

void AppletButton::setLabelKey(const std::string& key, const std::string& fallback) {
    m_useLabelKey = true;
    m_labelKey = key;
    m_labelFallback = fallback.empty() ? key : fallback;
    refreshLocalizedLabel();
}

void AppletButton::refreshLocalizedLabel() {
    if (m_useLabelKey)
        m_label = nxui::I18n::instance().tr(m_labelKey, m_labelFallback);
    else
        m_label = nxui::I18n::instance().tr(m_labelSource, m_labelSource);
    setAccessibilityLabel(m_label);
}

void AppletButton::syncIconTint() {
    m_drawContrastMask = false;
    if (m_iconAdaptive && !m_iconUsesColorArtwork) {
        m_iconTint = m_iconChromeTint;
        return;
    }

    // Theme > Options > Adaptive icon contrast: when armed (single-row + hero),
    // colour faces (incl. pack-tinted rail titles) follow HOME chrome via the
    // white×alpha mask — same light/dark flip as mono glyphs. Must win over
    // the colour-artwork early out below.
    if (m_colourContrastAdapt && m_iconContrastMask && m_iconContrastMask->valid()
        && !m_iconAdaptive) {
        m_drawContrastMask = true;
        m_iconTint = m_iconChromeTint;
        return;
    }

    // Animated WebP / authored colour (or HSL-baked tint) keeps identity multiply.
    if (m_iconUsesColorArtwork) {
        m_iconTint = nxui::Color::white();
        return;
    }

    // Custom tint is baked into the colour texture via HSL adjust on load —
    // draw authored (shifted) pixels with identity multiply.
    m_iconTint = nxui::Color::white();
}

void AppletButton::setJiggle(bool on, float phaseSeed) {
    if (on && !m_jiggle)
        m_jigglePhase = 0.f;
    m_jiggle = on;
    m_jiggleSeed = phaseSeed;
    if (!on) {
        m_jiggleAmount = 0.f;
        setScale(1.f);
    }
}

void AppletButton::setEmptyHoleStyle(bool on) {
    m_emptyHole = on;
    if (!on)
        return;
    // Solid hole — liquid glass alone is nearly invisible on bright themes.
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setBlurEnabled(false);
    setBackingEnabled(true);
    setBackingColor({0.04f, 0.05f, 0.08f, 0.62f});
    setBaseColor({0.12f, 0.14f, 0.18f, 0.55f});
    setBorderColor({1.f, 1.f, 1.f, 0.42f});
    setBorderWidth(2.4f);
    setOpacity(1.f);
    setPanelOpacity(0.72f);
}

void AppletButton::startGiftUnwrap(nxui::VoidCallback onDone,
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
    setJiggle(true, 0.37f);
}

void AppletButton::completeGiftUnwrapNow() {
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

void AppletButton::startCartridgeFaceSwap(nxui::Texture* from, bool insert) {
    m_cartridgeSwapFrom = from;
    m_cartridgeSwapInsert = insert;
    m_cartridgeSwapT = 0.f;
    m_cartridgeSwapActive = true;
}

float AppletButton::cartridgeSwapEase() const {
    const float t = std::clamp(m_cartridgeSwapT, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

void AppletButton::drawCartridgeSwapOutgoing(nxui::Renderer& ren,
                                             const nxui::Rect& iconRect,
                                             float iconCorner) {
    if (!m_cartridgeSwapActive || !m_cartridgeSwapFrom || !m_cartridgeSwapFrom->valid())
        return;
    const float ease = cartridgeSwapEase();
    nxui::Rect dest = iconRect;
    float alpha = m_opacity;
    if (m_cartridgeSwapInsert)
        alpha *= std::clamp(1.f - ease * 1.8f, 0.f, 1.f);
    else {
        dest.y -= (dest.height + 6.f) * ease;
        alpha *= std::clamp((1.f - ease) / 0.25f, 0.f, 1.f);
    }
    if (alpha <= 0.01f)
        return;
    ren.drawTextureRounded(m_cartridgeSwapFrom, dest, iconCorner,
                           nxui::Color::white().withAlpha(alpha));
}

void AppletButton::onContentUpdate(float dt) {
    if (m_suspended)
        m_suspendPulse += dt * 2.8f;
    if (m_cartridgeSwapActive) {
        m_cartridgeSwapT = std::min(1.f, m_cartridgeSwapT + dt / 0.34f);
        if (m_cartridgeSwapT >= 1.f) {
            m_cartridgeSwapActive = false;
            m_cartridgeSwapFrom = nullptr;
        }
    }

    if (m_jiggle || m_jiggleAmount > 0.001f) {
        m_jigglePhase += dt;
        const float target = m_jiggle ? 1.f : 0.f;
        m_jiggleAmount += (target - m_jiggleAmount) * std::min(1.f, dt * 8.f);
        // Gift unwrap owns draw-rect jiggle in onRender (same beat as GlossyIcon).
        if (!(m_giftUnwrapActive && !m_giftUnwrapRevealed)) {
            const float jig = m_jiggleAmount;
            const float p = m_jigglePhase;
            const float pulse = 1.f
                + 0.045f * jig * std::sin(p * 10.2f + m_jiggleSeed * 2.3f);
            setScale(pulse);
        } else {
            setScale(1.f);
        }
    }

    if (m_giftFlash > 0.f)
        m_giftFlash = std::max(0.f, m_giftFlash - dt * 2.4f);

    if (m_giftUnwrapActive) {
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
                const float ring = (i % 3 == 0) ? 1.35f : 1.f;
                const float speed =
                    (420.f + 480.f * std::fabs(std::sin(i * 2.1f + 0.4f))) * ring;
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
            p.vx *= (1.f - 0.35f * dt);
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

    nxui::GlassWidget::onContentUpdate(dt);
}

void AppletButton::onRender(nxui::Renderer& ren) {
    const float externalScale = scale();
    const nxui::Rect savedRect = m_rect;
    nxui::Rect drawRect = savedRect;
    const float a = m_opacity;

    const float jig = (m_giftUnwrapActive && !m_giftUnwrapRevealed)
        ? m_jiggleAmount : 0.f;
    if (jig > 0.001f) {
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

    nxui::GlassWidget::onRender(ren);

    const float cx = drawRect.x + drawRect.width * 0.5f;
    const float cy = drawRect.y + drawRect.height * 0.5f;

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

    if (!m_giftParticles.empty()) {
        for (std::size_t i = 0; i < m_giftParticles.size(); ++i) {
            const auto& p = m_giftParticles[i];
            if (p.life <= 0.f)
                continue;
            const float fade =
                std::clamp(p.life / std::max(0.001f, p.maxLife), 0.f, 1.f);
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

    m_rect = savedRect;
    setScale(externalScale);

    if (!m_suspended || m_emptyHole)
        return;
    const float s = scale();
    if (s <= 0.5f)
        return;
    const float rad = cornerRadius();
    const nxui::Rect r = m_rect;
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

    const float badgeSize = 22.f * s;
    const float badgeX = r.x + r.width - badgeSize - 3.f * s;
    const float badgeY = r.y + r.height - badgeSize - 3.f * s;
    const nxui::Vec2 badgeCenter = {badgeX + badgeSize * 0.5f,
                                    badgeY + badgeSize * 0.5f};
    ren.drawCircle(badgeCenter, badgeSize * 0.58f,
                   glow.withAlpha((0.20f + 0.25f * pulse) * a), 20);
    ren.drawCircle(badgeCenter, badgeSize * 0.5f,
                   nxui::Color(0.06f, 0.10f, 0.08f, 0.90f * a), 16);

    const float triH = badgeSize * 0.45f;
    const float triW = triH * 0.85f;
    const nxui::Vec2 p1 = {badgeCenter.x - triW * 0.35f, badgeCenter.y - triH * 0.5f};
    const nxui::Vec2 p2 = {badgeCenter.x - triW * 0.35f, badgeCenter.y + triH * 0.5f};
    const nxui::Vec2 p3 = {badgeCenter.x + triW * 0.65f, badgeCenter.y};
    ren.drawTriangle(p1, p2, p3, glow.withAlpha(0.98f * a));
}

void AppletButton::onContentRender(nxui::Renderer& ren) {
    nxui::Rect cr = contentRect();
    if (m_emptyHole) {
        const float cx = cr.x + cr.width * 0.5f;
        const float cy = cr.y + cr.height * 0.5f;
        const float arm = std::min(cr.width, cr.height) * 0.22f;
        const float thick = std::max(2.f, arm * 0.28f);
        const nxui::Color ink{1.f, 1.f, 1.f, 0.55f * m_opacity};
        ren.drawRoundedRect({cx - arm, cy - thick * 0.5f, arm * 2.f, thick},
                            ink, thick * 0.45f);
        ren.drawRoundedRect({cx - thick * 0.5f, cy - arm, thick, arm * 2.f},
                            ink, thick * 0.45f);
        return;
    }

    const float s = scale();
    const float rad = cornerRadius();

    if (m_gifted && !m_giftUnwrapRevealed) {
        const float a = m_opacity;
        const float rr = std::max(8.f, rad - 2.f * s);
        nxui::Rect r = m_rect;
        if (s < 1.f) {
            const float w = r.width * s;
            const float h = r.height * s;
            r.x += (r.width - w) * 0.5f;
            r.y += (r.height - h) * 0.5f;
            r.width = w;
            r.height = h;
        }
        if (m_giftTex && m_giftTex->valid()) {
            const float pad = std::max(4.f, 6.f * s);
            nxui::Rect dest{r.x + pad, r.y + pad,
                            r.width - pad * 2.f, r.height - pad * 2.f};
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
            const nxui::Color box(0.95f, 0.78f, 0.22f, a);
            const nxui::Color ribbon(0.90f, 0.24f, 0.30f, a);
            ren.drawRoundedRect(r, box, rr);
            const float band =
                std::clamp(std::min(r.width, r.height) * 0.14f, 8.f, 18.f) * s;
            ren.drawRect({r.x + (r.width - band) * 0.5f, r.y, band, r.height}, ribbon);
            ren.drawRect({r.x, r.y + r.height * 0.28f - band * 0.5f, r.width, band},
                         ribbon);
        }
        return;
    }

    nxui::Texture* tex = m_icon;
    if (m_drawContrastMask && m_iconContrastMask && m_iconContrastMask->valid())
        tex = m_iconContrastMask;
    if (!tex || !tex->valid()) {
        if (!m_cartridgeSwapActive)
            return;
        float iconSz = std::min(cr.width, cr.height);
        nxui::Rect iconRect{cr.x + (cr.width - iconSz) * 0.5f,
                            cr.y + (cr.height - iconSz) * 0.5f, iconSz, iconSz};
        const float iconCorner = m_iconCircular ? (iconSz * 0.5f) : (cornerRadius() - 4.f);
        ren.pushClipRect(m_rect);
        drawCartridgeSwapOutgoing(ren, iconRect, iconCorner);
        ren.popClipRect();
        return;
    }

    float iconSz = std::min(cr.width, cr.height);
    float ix = cr.x + (cr.width  - iconSz) * 0.5f;
    float iy = cr.y + (cr.height - iconSz) * 0.5f;
    nxui::Rect iconRect{ix, iy, iconSz, iconSz};
    // Custom rail art keeps its source aspect. Stretching a portrait face into
    // the square button hid the crop the editor is supposed to preview.
    if (m_iconUsesColorArtwork && tex->width() > 0 && tex->height() > 0) {
        const float texAspect = static_cast<float>(tex->width())
            / static_cast<float>(tex->height());
        if (texAspect > 1.f) {
            iconRect.height = iconSz / texAspect;
            iconRect.y += (iconSz - iconRect.height) * 0.5f;
        } else if (texAspect < 1.f) {
            iconRect.width = iconSz * texAspect;
            iconRect.x += (iconSz - iconRect.width) * 0.5f;
        }
    }

    float iconCorner = m_iconCircular ? (iconSz * 0.5f) : (cornerRadius() - 4.f);
    const nxui::Rect restIcon = iconRect;
    if (m_cartridgeSwapActive && m_cartridgeSwapInsert)
        iconRect.y -= (iconRect.height + 6.f) * (1.f - cartridgeSwapEase());
    struct CartridgeSwapOutgoing {
        AppletButton* button;
        nxui::Renderer& ren;
        nxui::Rect iconRect;
        float iconCorner;
        bool clip;
        ~CartridgeSwapOutgoing() {
            button->drawCartridgeSwapOutgoing(ren, iconRect, iconCorner);
            if (clip)
                ren.popClipRect();
        }
    } cartridgeSwapOutgoing{this, ren, restIcon, iconCorner, m_cartridgeSwapActive};
    if (m_cartridgeSwapActive)
        ren.pushClipRect(m_rect);
    nxui::Color tint = m_iconTint.withAlpha(m_iconTint.a * m_opacity);
    if (m_cartridgeSwapActive && !m_cartridgeSwapInsert)
        tint.a *= std::clamp((cartridgeSwapEase() - 0.55f) / 0.45f, 0.f, 1.f);
    ren.drawTextureRounded(tex, iconRect, iconCorner, tint);
}
