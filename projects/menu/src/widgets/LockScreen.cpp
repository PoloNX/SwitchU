#include "LockScreen.hpp"
#include "BatteryDrawing.hpp"
#include "services/ClockService.hpp"
#include "steamgriddb/FaceUpload.hpp"
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
float g_lockW = 1280.f;
float g_lockH = 720.f;
constexpr float kMargin = 56.f;
constexpr float kInputGuard = 0.35f;
constexpr int kTimeFontPt = 88;
constexpr float kDateScale = 1.21f;
constexpr float kDateSettleDelay = 1.05f;
// Unlock durations — AnimatedFloat is driven by AnimationManager only
// (do not also call .update here or motions run ~2×).
constexpr float kCurtainEnterSec = 0.70f;
constexpr float kCurtainUnlockSec = 0.78f;
constexpr float kDissolveEnterSec = 1.15f;
constexpr float kDissolveExitSec = 1.15f;
constexpr float kZoomEnterSec = 0.78f;
constexpr float kZoomExitSec = 0.78f;
constexpr float kWipeEnterSec = 0.72f;
constexpr float kWipeExitSec = 0.72f;
constexpr float kEnterAnimDelay = 0.05f;  // hitch after hiding HOME / focusing Lock
constexpr float kUnlockAnimDelay = 0.05f; // hitch after restoring HOME under Lock
// Zoom scale endpoints (Out grows away / In shrinks in).
constexpr float kZoomOutEnter = 1.48f;
constexpr float kZoomInEnter = 0.52f;
constexpr float kZoomOutExit = 1.58f;
constexpr float kZoomInExit = 0.48f;
constexpr float kResumeBtnW = 280.f;
constexpr float kResumeBtnH = 52.f;
constexpr float kResumeBtnYLandscape = 520.f;
constexpr float kIconSize = 148.f;
constexpr float kIconRadius = 16.f; // match GlossyIcon grid tiles
constexpr float kClockBottom = 230.f;
constexpr float kSwipeCommit = 0.28f;
constexpr float kSwipeFlickPx = 140.f;
constexpr float kSwipeDeadzone = 18.f;

float curtainTravel() { return g_lockH + 20.f; }
float resumeBtnY() {
    // Keep near the bottom of whatever canvas we're on.
    return std::max(kResumeBtnYLandscape, g_lockH - 200.f);
}
float iconY() {
    // Sit between the clock band and the resume button, with enough gap
    // above the button for the "Press B to unlock" hint on tall canvases.
    const float top = kClockBottom + 24.f;
    const float bottom = resumeBtnY() - 72.f;
    const float mid = (top + bottom) * 0.5f - kIconSize * 0.5f;
    return std::clamp(mid, top, std::max(top, bottom - kIconSize));
}
float unlockHintY() {
    // Always below the resume control so it never sits on the suspended tile.
    return resumeBtnY() + kResumeBtnH + 28.f;
}

std::string replaceAll(std::string text, const std::string& token, const std::string& value) {
    for (std::size_t pos = text.find(token); pos != std::string::npos;
         pos = text.find(token, pos + value.size()))
        text.replace(pos, token.size(), value);
    return text;
}

nxui::Vec2 mapLockPt(float x, float y, float dx, float dy, float zoom) {
    const float cx = g_lockW * 0.5f;
    const float cy = g_lockH * 0.5f;
    return {cx + (x - cx) * zoom + dx, cy + (y - cy) * zoom + dy};
}

void drawCentered(nxui::Renderer& ren, const std::string& text, float y,
                  nxui::Font* font, const nxui::Color& color, float scale,
                  float dx, float dy, float zoom = 1.f) {
    if (!font || text.empty())
        return;
    const nxui::Vec2 sz = font->measure(text);
    const float w = sz.x * scale;
    const float h = sz.y * scale;
    const float x = (g_lockW - w) * 0.5f;
    const nxui::Vec2 c = mapLockPt(x + w * 0.5f, y + h * 0.5f, dx, dy, zoom);
    const float zs = scale * zoom;
    ren.drawText(text, {c.x - sz.x * zs * 0.5f, c.y - sz.y * zs * 0.5f}, font, color, zs);
}

nxui::Rect resumeButtonRect(float dy) {
    return {(g_lockW - kResumeBtnW) * 0.5f, resumeBtnY() + dy, kResumeBtnW, kResumeBtnH};
}

nxui::Rect iconRect(float dy) {
    return {(g_lockW - kIconSize) * 0.5f, iconY() + dy, kIconSize, kIconSize};
}
}

void LockScreen::setCanvasSize(float width, float height) {
    g_lockW = width > 1.f ? width : 1280.f;
    g_lockH = height > 1.f ? height : 720.f;
    setRect({0.f, 0.f, g_lockW, g_lockH});
}

LockScreen::LockScreen() {
    setRect({0.f, 0.f, g_lockW, g_lockH});
    setVisible(false);
    setFocusable(true);
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setLiquidGlassShaderEnabled(false);
    setBlurEnabled(false);
    setFrameworkTouchEnabled(false);
    wireActions();
}

void LockScreen::wireActions() {
    clearActions();
    auto primary = [this]() {
        if (m_canResume)
            resumeGame();
        else
            unlock();
    };
    for (auto button : {nxui::Button::A, nxui::Button::Plus})
        addAction(static_cast<std::uint64_t>(button), primary);

    auto secondary = [this]() { unlock(); };
    for (auto button : {nxui::Button::B, nxui::Button::X, nxui::Button::Y,
                        nxui::Button::L, nxui::Button::R, nxui::Button::ZL, nxui::Button::ZR,
                        nxui::Button::Minus,
                        nxui::Button::DUp, nxui::Button::DDown,
                        nxui::Button::DLeft, nxui::Button::DRight})
        addAction(static_cast<std::uint64_t>(button), secondary);
}

void LockScreen::warmTimeFont() {
    if (!m_gpu || !m_ren || m_timeFontPath.empty())
        return;
    if (m_timeFont && m_timeFont->ptSize() == kTimeFontPt)
        return;
    auto font = std::make_unique<nxui::Font>();
    if (font->load(*m_gpu, *m_ren, m_timeFontPath, kTimeFontPt))
        m_timeFont = std::move(font);
}

void LockScreen::loadPendingHero() {
    if (m_hasHero) {
        m_heroTex = nxui::Texture();
        m_hasHero = false;
    }
    if (!m_gpu || !m_ren || m_pendingHeroW <= 0 || m_pendingHeroH <= 0)
        return;
    if (!m_pendingHeroCompressed.blocks.empty()) {
        constexpr std::uint64_t kTextReserve = 6u * 1024u * 1024u;
        if (m_gpu->imageMemoryAvailable()
            <= kTextReserve + m_pendingHeroCompressed.blocks.size())
            return;
        m_hasHero = steamgriddb::artwork::uploadCompressedFace(
            m_heroTex, *m_gpu, *m_ren, m_pendingHeroCompressed);
        if (m_hasHero)
            return;
    }
    if (m_pendingHero.empty()
        || m_pendingHero.size() != static_cast<size_t>(m_pendingHeroW) * m_pendingHeroH * 4u)
        return;
    constexpr std::uint64_t kTextReserve = 6u * 1024u * 1024u;
    const int gpuW = (m_pendingHeroW + 3) & ~3;
    const int gpuH = (m_pendingHeroH + 3) & ~3;
    const std::uint64_t bcBytes =
        static_cast<std::uint64_t>(gpuW / 4) * static_cast<std::uint64_t>(gpuH / 4) * 16u;
    const std::uint64_t rgbaBytes =
        static_cast<std::uint64_t>(m_pendingHeroW) * m_pendingHeroH * 4u;
    if (m_gpu->imageMemoryAvailable() <= kTextReserve + bcBytes)
        return;
    auto compressed = steamgriddb::artwork::compressRgba(
        m_pendingHero.data(), m_pendingHeroW, m_pendingHeroH);
    if (!compressed.blocks.empty()) {
        m_hasHero = steamgriddb::artwork::uploadFacePreferCompressed(
            m_heroTex, *m_gpu, *m_ren, m_pendingHero.data(),
            m_pendingHeroW, m_pendingHeroH, compressed, "lock-hero");
        if (m_hasHero)
            return;
    }
    if (m_gpu->imageMemoryAvailable() <= kTextReserve + rgbaBytes)
        return;
    m_hasHero = m_heroTex.loadFromPixels(*m_gpu, *m_ren, m_pendingHero.data(),
                                         m_pendingHeroW, m_pendingHeroH);
}

void LockScreen::loadPendingIcon() {
    if (m_hasIcon) {
        m_iconTex = nxui::Texture();
        m_hasIcon = false;
    }
    if (!m_gpu || !m_ren || m_pendingIcon.empty() || m_pendingIconW <= 0 || m_pendingIconH <= 0)
        return;
    if (m_pendingIcon.size() != static_cast<size_t>(m_pendingIconW) * m_pendingIconH * 4u)
        return;
    constexpr std::uint64_t kTextReserve = 4u * 1024u * 1024u;
    const int gpuW = (m_pendingIconW + 3) & ~3;
    const int gpuH = (m_pendingIconH + 3) & ~3;
    const std::uint64_t bcBytes =
        static_cast<std::uint64_t>(gpuW / 4) * static_cast<std::uint64_t>(gpuH / 4) * 16u;
    const std::uint64_t rgbaBytes =
        static_cast<std::uint64_t>(m_pendingIconW) * m_pendingIconH * 4u;
    if (m_gpu->imageMemoryAvailable() <= kTextReserve + bcBytes)
        return;
    m_hasIcon = steamgriddb::artwork::uploadRgbaBc7(
        m_iconTex, *m_gpu, *m_ren, m_pendingIcon.data(),
        m_pendingIconW, m_pendingIconH, "lock-icon");
    if (m_hasIcon)
        return;
    if (m_gpu->imageMemoryAvailable() <= kTextReserve + rgbaBytes)
        return;
    m_hasIcon = m_iconTex.loadFromPixels(*m_gpu, *m_ren, m_pendingIcon.data(),
                                         m_pendingIconW, m_pendingIconH);
}

void LockScreen::show(bool instant) {
    auto& i18n = nxui::I18n::instance();
    if (m_canResume) {
        m_unlockText = i18n.tr("lock.unlock_home", "Press B to unlock");
        m_resumeText = i18n.tr("lock.resume", "Press A to resume");
    } else {
        m_unlockText = i18n.tr("lock.enter", "Press A to enter");
        m_resumeText.clear();
    }

    warmTimeFont();
    loadPendingHero();
    loadPendingIcon();
    m_pendingHero.clear();
    m_pendingHero.shrink_to_fit();
    m_pendingHeroCompressed = {};
    m_pendingHeroW = 0;
    m_pendingHeroH = 0;
    m_pendingIcon.clear();
    m_pendingIcon.shrink_to_fit();
    m_pendingIconW = 0;
    m_pendingIconH = 0;
    m_releaseTimer = 0.f;

    m_active = true;
    m_unlocking = false;
    m_awaitEnterSettle = !instant;
    m_age = 0.f;
    m_clockTimer = 0.f;
    m_atmosPhase = 0.f;
    m_suspendPulse = 0.f;
    m_dateRevealStarted = instant;
    m_lastMinute = -1;
    resetSwipe();
    m_curtain.setImmediate(0.f);
    m_zoom.setImmediate(1.f);
    if (instant) {
        m_fade.setImmediate(1.f);
        m_dateReveal.setImmediate(1.f);
        // Match animated enter: callers rely on settle to hide HOME / capture.
        if (m_onEnterSettled)
            m_onEnterSettled();
    } else {
        float enterDur = kCurtainEnterSec;
        if (m_transition == Transition::Dissolve) enterDur = kDissolveEnterSec;
        else if (m_transition == Transition::Zoom) enterDur = kZoomEnterSec;
        else if (m_transition == Transition::Wipe) enterDur = kWipeEnterSec;

        // Curtain / Wipe enter mirrors exit: opaque plane from frame one, only
        // the curtain/clip moves. Dissolve / Zoom fade the whole plane together.
        if (m_transition == Transition::Curtain || m_transition == Transition::Wipe) {
            m_fade.setImmediate(1.f);
            m_dateReveal.setImmediate(1.f);
            m_dateRevealStarted = true;
            m_curtain.setImmediate(1.f);
            m_curtain.set(0.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
        } else if (m_transition == Transition::Zoom) {
            m_fade.setImmediate(0.f);
            m_dateReveal.setImmediate(0.f);
            m_dateRevealStarted = true;
            const float z0 = (m_zoomDir == 1) ? kZoomInEnter : kZoomOutEnter;
            m_zoom.setImmediate(z0);
            m_fade.set(1.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
            m_dateReveal.set(1.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
            m_zoom.set(1.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
        } else { // Dissolve
            m_fade.setImmediate(0.f);
            m_dateReveal.setImmediate(0.f);
            m_dateRevealStarted = true;
            m_fade.set(1.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
            m_dateReveal.set(1.f, enterDur, nxui::Easing::inOutCubic, kEnterAnimDelay);
        }
    }
    refreshClock();
    setVisible(true);
}

void LockScreen::hide() {
    m_active = false;
    m_unlocking = false;
    m_awaitEnterSettle = false;
    setVisible(false);
    m_releaseTimer = 0.f;
    resetSwipe();
    m_curtain.setImmediate(0.f);
}

void LockScreen::releaseArt() {
    if (m_hasHero)
        m_heroTex = nxui::Texture();
    m_hasHero = false;
    if (m_hasIcon)
        m_iconTex = nxui::Texture();
    m_hasIcon = false;
}

void LockScreen::tickRelease(float dt) {
    if (m_active || (!m_hasHero && !m_hasIcon))
        return;
    m_releaseTimer += dt;
    if (m_releaseTimer >= 1.5f)
        releaseArt();
}

void LockScreen::resetSwipe() {
    m_swipeActive = false;
    m_swipeDragging = false;
    m_curtainHomeShown = false;
    m_swipeStartY = 0.f;
}

void LockScreen::beginCurtainUnlock() {
    if (!m_active || m_unlocking)
        return;
    m_unlocking = true;
    m_swipeActive = false;
    m_swipeDragging = false;

    // Dissolve/Zoom: defer HOME chrome until the Lock plane has mostly faded so
    // the suspended tile under Lock doesn't pop early / stick around.
    // Curtain/Wipe need HOME under the moving plane immediately.
    const bool deferHome = (m_transition == Transition::Dissolve
                            || m_transition == Transition::Zoom);
    if (!deferHome && !m_curtainHomeShown && m_onUnlocking) {
        m_onUnlocking();
        m_curtainHomeShown = true;
    }

    // Brief delay so the HOME restore hitch doesn't eat the first frames.
    if (m_transition == Transition::Dissolve) {
        m_curtain.setImmediate(0.f);
        m_fade.set(0.f, kDissolveExitSec, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        m_dateReveal.set(0.f, kDissolveExitSec, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        return;
    }

    if (m_transition == Transition::Zoom) {
        const float z1 = (m_zoomDir == 1) ? kZoomInExit : kZoomOutExit;
        m_fade.set(0.f, kZoomExitSec, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        m_dateReveal.set(0.f, kZoomExitSec, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        m_zoom.set(z1, kZoomExitSec, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        m_curtain.set(1.f, kZoomExitSec, nxui::Easing::linear, kUnlockAnimDelay);
        return;
    }

    if (m_transition == Transition::Wipe) {
        m_fade.setImmediate(1.f);
        const float remaining = std::clamp(1.f - m_curtain.value(), 0.05f, 1.f);
        m_curtain.set(1.f, kWipeExitSec * remaining, nxui::Easing::inOutCubic, kUnlockAnimDelay);
        return;
    }

    m_fade.setImmediate(1.f);
    const float remaining = std::clamp(1.f - m_curtain.value(), 0.05f, 1.f);
    m_curtain.set(1.f, kCurtainUnlockSec * remaining, nxui::Easing::inOutCubic, kUnlockAnimDelay);
}

void LockScreen::unlock() {
    if (!m_active || m_unlocking || m_age < kInputGuard)
        return;
    if (m_authGate && !m_authGate(false)) {
        // Swipe may have pulled the curtain — ease it shut while Sign-in shows.
        if (m_curtain.value() > 0.01f) {
            m_curtain.set(0.f, 0.28f, nxui::Easing::outCubic);
            m_fade.set(1.f, 0.28f, nxui::Easing::outCubic);
            m_zoom.set(1.f, 0.28f, nxui::Easing::outCubic);
        }
        return;
    }
    beginCurtainUnlock();
}

void LockScreen::resumeGame() {
    if (!m_active || !m_canResume || m_unlocking || m_age < kInputGuard)
        return;
    if (m_authGate && !m_authGate(true))
        return;
    // Keep Lock painted until the suspended title takes the foreground —
    // hiding here flashed HOME for a frame.
    if (m_onResume)
        m_onResume();
}

void LockScreen::completeResumeAfterAuth() {
    if (!m_active || !m_canResume || m_unlocking)
        return;
    if (m_onResume)
        m_onResume();
}

void LockScreen::handleTouch(nxui::Input& input) {
    if (!m_active || m_unlocking)
        return;

    if (input.touchDown()) {
        if (m_age < kInputGuard)
            return;
        m_swipeActive = true;
        m_swipeDragging = false;
        m_swipeStartY = input.touchY();
        return;
    }

    if (!m_swipeActive)
        return;

    if (input.isTouching()) {
        const float dy = m_swipeStartY - input.touchY(); // up = positive
        if (!m_swipeDragging) {
            if (std::fabs(input.touchDeltaX()) > std::fabs(dy) + 12.f &&
                std::fabs(input.touchDeltaX()) > kSwipeDeadzone) {
                return;
            }
            if (dy < kSwipeDeadzone)
                return;
            m_swipeDragging = true;
        }
        const float progress = std::clamp(dy / curtainTravel(), 0.f, 1.f);
        m_curtain.setImmediate(progress);
        if (m_transition == Transition::Dissolve)
            m_fade.setImmediate(1.f - progress);
        else if (m_transition == Transition::Zoom) {
            m_fade.setImmediate(1.f - progress * 0.9f);
            const float z1 = (m_zoomDir == 1) ? kZoomInExit : kZoomOutExit;
            m_zoom.setImmediate(1.f + (z1 - 1.f) * progress);
        } else {
            m_fade.setImmediate(1.f);
            m_zoom.setImmediate(1.f);
        }
        return;
    }

    if (!input.touchUp())
        return;

    const bool wasDragging = m_swipeDragging;
    const float progress = m_curtain.value();
    const float flick = m_swipeStartY - input.touchY();
    m_swipeActive = false;
    m_swipeDragging = false;

    if (wasDragging) {
        if (progress >= kSwipeCommit || flick >= kSwipeFlickPx) {
            unlock(); // auth gate may intercept
        } else {
            m_curtain.set(0.f, 0.28f, nxui::Easing::outCubic);
            m_fade.set(1.f, 0.28f, nxui::Easing::outCubic);
            m_zoom.set(1.f, 0.28f, nxui::Easing::outCubic);
        }
        return;
    }

    if (m_canResume) {
        const auto r = resumeButtonRect(0.f);
        const float x = input.touchX();
        const float y = input.touchY();
        if (x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height) {
            resumeGame();
            return;
        }
        const auto ir = iconRect(0.f);
        if (x >= ir.x && x <= ir.x + ir.width && y >= ir.y && y <= ir.y + ir.height) {
            resumeGame();
            return;
        }
    }
    unlock();
}

void LockScreen::refreshClock() {
    if (!m_clock)
        return;
    const auto snapshot = m_clock->refresh();
    if (!snapshot.valid)
        return;
    const auto& cal = snapshot.calendar;
    const int minuteOfDay = static_cast<int>(cal.hour) * 60 + cal.minute;
    if (minuteOfDay == m_lastMinute)
        return;
    m_lastMinute = minuteOfDay;

    char buf[32];
    if (m_use12Hour) {
        int hour = cal.hour % 12;
        if (hour == 0) hour = 12;
        std::snprintf(buf, sizeof(buf), "%d:%02d", hour, cal.minute);
    } else {
        std::snprintf(buf, sizeof(buf), "%02u:%02u", static_cast<unsigned>(cal.hour),
                      static_cast<unsigned>(cal.minute));
    }
    m_timeStr = buf;

    auto& i18n = nxui::I18n::instance();
    static const char* const kWeekdayFallback[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* const kMonthFallback[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"};
    const unsigned wday = std::min<unsigned>(snapshot.additional.wday, 6u);
    const unsigned month = std::clamp<unsigned>(cal.month, 1u, 12u);
    std::string weekday = i18n.tr("lock.weekday." + std::to_string(wday), kWeekdayFallback[wday]);
    std::string monthName = i18n.tr("lock.month." + std::to_string(month), kMonthFallback[month - 1]);
    std::string out = i18n.tr("lock.date_format", "{weekday}, {month} {day}");
    out = replaceAll(out, "{weekday}", weekday);
    out = replaceAll(out, "{month}", monthName);
    out = replaceAll(out, "{day}", std::to_string(static_cast<unsigned>(cal.day)));
    out = replaceAll(out, "{year}", std::to_string(static_cast<unsigned>(cal.year)));
    m_dateStr = out;
}

void LockScreen::update(float dt) {
    if (!m_active)
        return;
    m_age += dt;
    m_atmosPhase += dt;
    if (m_canResume)
        m_suspendPulse += dt * 2.8f;
    // Curtain / fade / zoom / dateReveal are driven by AnimationManager —
    // do not double-tick them here (that made unlocks feel truncated).
    m_clockTimer += dt;
    if (m_clockTimer >= 1.f) {
        m_clockTimer = 0.f;
        refreshClock();
    }
    if (!m_dateRevealStarted && !m_unlocking && m_age >= kDateSettleDelay) {
        m_dateRevealStarted = true;
        m_dateReveal.set(1.f, 0.52f, nxui::Easing::outCubic);
    }

    if (m_awaitEnterSettle && !m_unlocking) {
        bool settled = false;
        if (m_transition == Transition::Curtain || m_transition == Transition::Wipe)
            settled = m_curtain.value() <= 0.005f;
        else if (m_transition == Transition::Zoom)
            settled = m_fade.value() >= 0.995f && std::fabs(m_zoom.value() - 1.f) < 0.01f;
        else
            settled = m_fade.value() >= 0.995f;
        if (settled) {
            m_awaitEnterSettle = false;
            if (m_onEnterSettled)
                m_onEnterSettled();
        }
    }

    // Bring HOME under Dissolve/Zoom once the Lock plane is mostly gone.
    if (m_unlocking && !m_curtainHomeShown && keepsHomeUnderlay()
        && m_fade.value() <= 0.42f && m_onUnlocking) {
        m_onUnlocking();
        m_curtainHomeShown = true;
    }

    bool done = false;
    if (m_unlocking) {
        if (m_transition == Transition::Dissolve)
            done = m_fade.value() <= 0.01f;
        else if (m_transition == Transition::Zoom) {
            const float z1 = (m_zoomDir == 1) ? kZoomInExit : kZoomOutExit;
            const bool zoomDone = (m_zoomDir == 1)
                ? (m_zoom.value() <= z1 + 0.02f)
                : (m_zoom.value() >= z1 - 0.02f);
            done = m_fade.value() <= 0.02f && zoomDone;
        } else
            done = m_curtain.value() >= 0.999f;
    }
    if (done) {
        m_active = false;
        m_unlocking = false;
        setVisible(false);
        if (m_onUnlocked)
            m_onUnlocked();
    }
}

void LockScreen::drawAtmosphere(nxui::Renderer& ren, float dx, float dy, float zoom,
                                float fade) const {
    if (fade <= 0.01f)
        return;
    auto at = [&](nxui::Rect r) {
        const nxui::Vec2 tl = mapLockPt(r.x, r.y, dx, dy, zoom);
        const nxui::Vec2 br = mapLockPt(r.x + r.width, r.y + r.height, dx, dy, zoom);
        return nxui::Rect{tl.x, tl.y, br.x - tl.x, br.y - tl.y};
    };
    const float breath = 0.5f + 0.5f * std::sin(m_atmosPhase * 0.7f);
    const float vig = (m_hasHero ? 0.34f : 0.28f) + 0.10f * breath;

    // Top / bottom vignette only (no side bars).
    ren.drawGradientRect(at({0.f, 0.f, g_lockW, 210.f}),
                         nxui::Color(0.f, 0.f, 0.f, vig * fade),
                         nxui::Color(0.f, 0.f, 0.f, 0.f));
    ren.drawGradientRect(at({0.f, g_lockH - 240.f, g_lockW, 240.f}),
                         nxui::Color(0.f, 0.f, 0.f, 0.f),
                         nxui::Color(0.f, 0.f, 0.f, (vig + 0.12f) * fade));

    if (m_hasHero) {
        // Cinematic bottom wash so Resume sits in the poster.
        ren.drawGradientRect(at({0.f, 300.f, g_lockW, 420.f}),
                             nxui::Color(0.f, 0.f, 0.f, 0.f),
                             nxui::Color(0.f, 0.f, 0.f, 0.58f * fade));
    }
}

void LockScreen::drawClock(nxui::Renderer& ren, float dx, float dy, float zoom, float fade,
                           const nxui::Color& ink, const nxui::Color& inkSoft) const {
    nxui::Font* dateFont = m_font ? m_font : m_smallFont;
    const float dateT = std::clamp(m_dateReveal.value(), 0.f, 1.f);
    const float dateDrop = (1.f - dateT) * 16.f;
    drawCentered(ren, m_dateStr, 72.f + dateDrop, dateFont,
                 inkSoft.withAlpha(inkSoft.a * dateT), kDateScale, dx, dy, zoom);

    const float colonPulse = 0.45f + 0.55f * (0.5f + 0.5f * std::sin(m_atmosPhase * 2.4f));
    auto drawTimePass = [&](const nxui::Color& color) {
        if (m_timeFont) {
            const auto colon = m_timeStr.find(':');
            if (colon != std::string::npos) {
                const std::string left = m_timeStr.substr(0, colon);
                const std::string right = m_timeStr.substr(colon + 1);
                const nxui::Vec2 leftSz = m_timeFont->measure(left);
                const nxui::Vec2 colonSz = m_timeFont->measure(":");
                const nxui::Vec2 rightSz = m_timeFont->measure(right);
                const float total = leftSz.x + colonSz.x + rightSz.x;
                const float baseX = (g_lockW - total) * 0.5f;
                const float baseY = 122.f;
                auto drawGlyph = [&](const std::string& g, float gx, float gw,
                                     const nxui::Color& c) {
                    const nxui::Vec2 cpt = mapLockPt(gx + gw * 0.5f, baseY + leftSz.y * 0.5f,
                                                    dx, dy, zoom);
                    ren.drawText(g, {cpt.x - gw * zoom * 0.5f, cpt.y - leftSz.y * zoom * 0.5f},
                                 m_timeFont.get(), c, zoom);
                };
                drawGlyph(left, baseX, leftSz.x, color);
                drawGlyph(":", baseX + leftSz.x, colonSz.x,
                          color.withAlpha(color.a * colonPulse));
                drawGlyph(right, baseX + leftSz.x + colonSz.x, rightSz.x, color);
                return total;
            }
            const nxui::Vec2 tsz = m_timeFont->measure(m_timeStr);
            const nxui::Vec2 cpt = mapLockPt((g_lockW) * 0.5f, 122.f + tsz.y * 0.5f, dx, dy, zoom);
            ren.drawText(m_timeStr, {cpt.x - tsz.x * zoom * 0.5f, cpt.y - tsz.y * zoom * 0.5f},
                         m_timeFont.get(), color, zoom);
            return tsz.x;
        }
        drawCentered(ren, m_timeStr, 128.f, m_font, color, 2.35f, dx, dy, zoom);
        return m_font ? m_font->measure(m_timeStr).x * 2.35f : 0.f;
    };

    const float totalW = drawTimePass(ink);
    // Soft highlight wave drifting through the digits.
    if (totalW > 1.f && fade > 0.05f) {
        const float band = std::max(72.f, totalW * 0.32f) * zoom;
        const float span = totalW * zoom + band * 2.f;
        const float waveX = std::fmod(m_atmosPhase * 95.f, span) - band;
        const nxui::Vec2 origin = mapLockPt((g_lockW - totalW) * 0.5f, 122.f, dx, dy, zoom);
        const float clockH = (m_timeFont ? static_cast<float>(m_timeFont->ptSize()) * 1.35f
                                         : 90.f) * zoom;
        ren.pushClipRect({origin.x + waveX, origin.y - 8.f * zoom, band, clockH});
        const nxui::Color hi = nxui::Color::lerp(ink, nxui::Color::white(), 0.55f)
                                   .withAlpha(ink.a * 0.55f);
        drawTimePass(hi);
        ren.popClipRect();
    }
}

void LockScreen::render(nxui::Renderer& ren) {
    if (!m_active || !m_theme || !m_font)
        return;

    const float curtainT = m_curtain.value();
    const float zoom = std::max(0.01f, m_zoom.value());
    // Wallpaper/hero never shrink below fullscreen — only grow on Zoom Out.
    const float bgZoom = std::max(zoom, 1.f);
    // Wipe stays put — clip only. Curtain is the only plane that translates.
    const float dx = 0.f;
    const float dy = (m_transition == Transition::Curtain) ? (-curtainT * curtainTravel()) : 0.f;
    if (dy <= -g_lockH)
        return;

    // Zoom: scale Lock chrome around screen center (BG uses bgZoom separately).
    auto atZoom = [&](nxui::Rect r, float z) {
        if (std::fabs(z - 1.f) < 0.001f) {
            r.x += dx;
            r.y += dy;
            return r;
        }
        const nxui::Vec2 tl = mapLockPt(r.x, r.y, dx, dy, z);
        const nxui::Vec2 br = mapLockPt(r.x + r.width, r.y + r.height, dx, dy, z);
        return nxui::Rect{tl.x, tl.y, br.x - tl.x, br.y - tl.y};
    };
    auto at = [&](nxui::Rect r) { return atZoom(r, zoom); };

    const nxui::Theme& th = *m_theme;
    const float fade = std::clamp(m_fade.value(), 0.f, 1.f);

    bool clipped = false;
    if (m_transition == Transition::Wipe
        && (curtainT > 0.001f || m_unlocking || m_awaitEnterSettle || m_swipeDragging)) {
        const float remain = std::clamp(1.f - curtainT, 0.f, 1.f);
        nxui::Rect clip = {0.f, 0.f, g_lockW, g_lockH};
        switch (m_wipeDir) {
            case 0: // Up — wipe reveals from bottom
                clip = {0.f, g_lockH * (1.f - remain), g_lockW, g_lockH * remain};
                break;
            case 2: // Down — wipe reveals from top
                clip = {0.f, 0.f, g_lockW, g_lockH * remain};
                break;
            case 3: // Left — wipe reveals from right
                clip = {g_lockW * (1.f - remain), 0.f, g_lockW * remain, g_lockH};
                break;
            default: // Right — wipe reveals from left
                clip = {0.f, 0.f, g_lockW * remain, g_lockH};
                break;
        }
        ren.pushClipRect(clip);
        clipped = true;
    }

    // Settled no-hero used to skip the plane and rely on bgLayer under Lock.
    // Settings / Theme Shop live on overlayLayer *under* Lock and cover that
    // wallpaper — always paint so Lock stays opaque over open menus.
    if (fade > 0.01f) {
        if (m_hasHero) {
            const nxui::Rect heroDest = atZoom({0.f, 0.f, g_lockW, g_lockH}, bgZoom);
            const float tw = static_cast<float>(m_heroTex.width());
            const float th = static_cast<float>(m_heroTex.height());
            nxui::Rect heroSrc{0.f, 0.f, tw, th};
            if (tw > 1.f && th > 1.f && heroDest.width > 1.f && heroDest.height > 1.f) {
                const float sa = tw / th;
                const float da = heroDest.width / heroDest.height;
                if (sa > da) {
                    const float cw = th * da;
                    heroSrc = {(tw - cw) * 0.5f, 0.f, cw, th};
                } else {
                    const float ch = tw / da;
                    heroSrc = {0.f, (th - ch) * 0.5f, tw, ch};
                }
            }
            ren.drawTextureSub(&m_heroTex, heroSrc, heroDest,
                            nxui::Color::white().withAlpha(fade));
            ren.drawRect(atZoom({0.f, 0.f, g_lockW, g_lockH}, bgZoom),
                         nxui::Color(0.f, 0.f, 0.f, (m_unlocking ? 0.55f : 0.42f) * fade));
        } else if (m_customWallpaper && m_customWallpaper->valid()) {
            const nxui::Rect dest = atZoom({0.f, 0.f, g_lockW, g_lockH}, bgZoom);
            const float tw = static_cast<float>(m_customWallpaper->width());
            const float thTex = static_cast<float>(m_customWallpaper->height());
            nxui::Rect src{0.f, 0.f, tw, thTex};
            if (tw > 1.f && thTex > 1.f && dest.width > 1.f && dest.height > 1.f) {
                const float sa = tw / thTex;
                const float da = dest.width / dest.height;
                if (m_customWallpaperCover) {
                    if (sa > da) {
                        const float cw = thTex * da;
                        const float fx = std::clamp(m_customWallpaperFocusX, 0.f, 1.f);
                        src = {(tw - cw) * fx, 0.f, cw, thTex};
                    } else {
                        const float ch = tw / da;
                        const float fy = std::clamp(m_customWallpaperFocusY, 0.f, 1.f);
                        src = {0.f, (thTex - ch) * fy, tw, ch};
                    }
                } else if (sa > da) {
                    const float h = dest.width / sa;
                    // contain: letterbox via dest shrink is harder here; cover-ish fallback
                    (void)h;
                }
            }
            ren.drawTextureSub(m_customWallpaper, src, dest,
                               nxui::Color::white().withAlpha(fade));
        } else if (m_onDrawBackdrop) {
            m_onDrawBackdrop(ren, dy, fade, bgZoom);
        } else {
            ren.drawRect(atZoom({0.f, 0.f, g_lockW, g_lockH}, bgZoom),
                         th.background.withAlpha(fade));
        }
    }

    // Vignette is part of the BG wash — keep it fullscreen on Zoom In.
    drawAtmosphere(ren, dx, dy, bgZoom, fade);

    const bool lightInk = m_hasHero;
    const nxui::Color ink = (lightInk ? nxui::Color(1.f, 1.f, 1.f, 1.f) : th.textPrimary)
                                .withAlpha(fade);
    const nxui::Color inkSoft = (lightInk ? nxui::Color(1.f, 1.f, 1.f, 1.f) : th.textSecondary)
                                    .withAlpha((lightInk ? 0.82f : 0.90f) * fade);
    nxui::Font* small = m_smallFont ? m_smallFont : m_font;

    if (m_battery >= 0) {
        const std::string pct = std::to_string(m_battery) + "%";
        const nxui::Vec2 psz = small->measure(pct);
        const float right = g_lockW - kMargin;
        const nxui::Vec2 pctC = mapLockPt(right - psz.x * 0.5f, 44.f + psz.y * 0.5f, dx, dy, zoom);
        ren.drawText(pct, {pctC.x - psz.x * zoom * 0.5f, pctC.y - psz.y * zoom * 0.5f},
                     small, inkSoft, zoom);
        const nxui::Rect body = at({right - psz.x - 52.f, 48.f, 40.f, 20.f});
        ren.drawRoundedRectOutline(body, inkSoft, 4.f * zoom, 1.6f * zoom);
        ren.drawRect({body.right() + 2.f * zoom, body.y + 5.f * zoom, 3.f * zoom, 10.f * zoom}, inkSoft);
        const float fill = std::clamp(m_battery / 100.f, 0.f, 1.f);
        ren.drawRoundedRect({body.x + 2.5f * zoom, body.y + 2.5f * zoom,
                             (body.width - 5.f * zoom) * fill, body.height - 5.f * zoom},
                            ink.withAlpha(fade * 0.92f), 2.5f * zoom);
        if (m_charging)
            switchu::battery_drawing::drawLightningBolt(
                ren, {body.x + 10.f * zoom, body.y - 2.f * zoom, 18.f * zoom, 22.f * zoom},
                ink, th.background.withAlpha(fade), 1.f);
    }

    drawClock(ren, dx, dy, zoom, fade, ink, inkSoft);

    if (m_canResume) {
        if (m_hasIcon) {
            const nxui::Rect ir = at(iconRect(0.f));
            nxui::Rect iconDest = ir;
            // Keep the 1x1 face aspect. A portrait icon must not stretch to the
            // square lock tile, or it disagrees with HOME and the crop preview.
            if (m_iconTex.width() > 0 && m_iconTex.height() > 0) {
                const float texAspect = static_cast<float>(m_iconTex.width())
                    / static_cast<float>(m_iconTex.height());
                if (texAspect > 1.f) {
                    iconDest.height = ir.width / texAspect;
                    iconDest.y += (ir.height - iconDest.height) * 0.5f;
                } else if (texAspect < 1.f) {
                    iconDest.width = ir.height * texAspect;
                    iconDest.x += (ir.width - iconDest.width) * 0.5f;
                }
            }
            // Tint with fade so the resume tile dissolves with the Lock plane.
            ren.drawTextureRounded(&m_iconTex, iconDest, kIconRadius * zoom,
                                   nxui::Color::white().withAlpha(fade));

            // Match GlossyIcon suspended chrome: breathing green ring + play badge.
            const float pulse = 0.5f + 0.5f * std::sin(m_suspendPulse);
            const float outerAlpha = (0.28f + 0.42f * pulse) * fade;
            const float innerAlpha = (0.55f + 0.35f * pulse) * fade;
            const nxui::Color glow(0.20f, 0.92f, 0.50f, 1.f);
            ren.drawRoundedRectOutline(ir.expanded(5.f * zoom),
                                       glow.withAlpha(outerAlpha * 0.55f),
                                       kIconRadius * zoom + 5.f * zoom, 4.5f);
            ren.drawRoundedRectOutline(ir.expanded(2.f * zoom),
                                       glow.withAlpha(innerAlpha),
                                       kIconRadius * zoom + 2.f * zoom, 3.2f);

            const float badgeSize = 28.f * zoom;
            const float badgeX = ir.x + ir.width - badgeSize - 4.f * zoom;
            const float badgeY = ir.y + ir.height - badgeSize - 4.f * zoom;
            const nxui::Vec2 badgeCenter = {badgeX + badgeSize * 0.5f,
                                            badgeY + badgeSize * 0.5f};
            ren.drawCircle(badgeCenter, badgeSize * 0.58f,
                           glow.withAlpha((0.20f + 0.25f * pulse) * fade), 20);
            ren.drawCircle(badgeCenter, badgeSize * 0.5f,
                           nxui::Color(0.06f, 0.10f, 0.08f, 0.90f * fade), 16);
            const float triH = badgeSize * 0.45f;
            const float triW = triH * 0.85f;
            const nxui::Vec2 p1 = {badgeCenter.x - triW * 0.35f, badgeCenter.y - triH * 0.5f};
            const nxui::Vec2 p2 = {badgeCenter.x - triW * 0.35f, badgeCenter.y + triH * 0.5f};
            const nxui::Vec2 p3 = {badgeCenter.x + triW * 0.65f, badgeCenter.y};
            ren.drawTriangle(p1, p2, p3, glow.withAlpha(0.98f * fade));
        } else if (!m_suspendedTitle.empty()) {
            drawCentered(ren, m_suspendedTitle, 300.f, m_font, inkSoft, 1.0f, dx, dy, zoom);
        }

        const nxui::Rect btn = at(resumeButtonRect(0.f));
        ren.drawRoundedRect(btn, ink.withAlpha(fade * 0.22f), 12.f * zoom);
        ren.drawRoundedRectOutline(btn, inkSoft, 12.f * zoom, 1.5f);
        const nxui::Vec2 rsz = m_font->measure(m_resumeText);
        ren.drawText(m_resumeText,
                     {btn.x + (btn.width - rsz.x * zoom) * 0.5f,
                      btn.y + (btn.height - rsz.y * zoom) * 0.5f},
                     m_font, ink, zoom);
        drawCentered(ren, m_unlockText, unlockHintY(), small, inkSoft, 1.0f, dx, dy, zoom);
    } else {
        // No suspended tile: vertically center on the canvas (348 was landscape-only).
        constexpr float kEnterScale = 1.05f;
        float enterY = 348.f;
        if (m_font && !m_unlockText.empty()) {
            const nxui::Vec2 sz = m_font->measure(m_unlockText);
            enterY = (g_lockH - sz.y * kEnterScale) * 0.5f;
        } else {
            enterY = g_lockH * 0.5f;
        }
        drawCentered(ren, m_unlockText, enterY, m_font, inkSoft, kEnterScale, dx, dy, zoom);
    }

    if (clipped)
        ren.popClipRect();
}
