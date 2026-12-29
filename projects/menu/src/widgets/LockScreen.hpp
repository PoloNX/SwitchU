#pragma once

#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/Theme.hpp>
#include <nxui/core/Texture.hpp>
#include "steamgriddb/BlockCompress.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace switchu::services { class ClockService; }

/// Lock *view* content. Theme / WaraWara stay on the bg layer while idle;
/// the curtain plane can re-draw that wallpaper so it slides with unlock.
/// Optional suspended 1×1 tile + Resume / Unlock.
class LockScreen : public nxui::GlassWidget {
public:
    using BackdropDraw = std::function<void(nxui::Renderer& ren, float dy, float opacity, float scale)>;

    enum class Transition : int {
        Curtain = 0,
        Dissolve = 1,
        Zoom = 2,
        Wipe = 3,
    };

    LockScreen();

    void setFonts(nxui::Font* body, nxui::Font* small) { m_font = body; m_smallFont = small; }
    /// Logical canvas size. Portrait (720×1280) reflows chrome to the tall viewport.
    void setCanvasSize(float width, float height);
    void setTimeFontSource(nxui::GpuDevice* gpu, nxui::Renderer* ren, std::string path) {
        if (path != m_timeFontPath)
            m_timeFont.reset();
        m_gpu = gpu;
        m_ren = ren;
        m_timeFontPath = std::move(path);
    }
    void invalidateTimeFont() { m_timeFont.reset(); }
    void setTheme(const nxui::Theme* theme) { m_theme = theme; }
    void setClockService(switchu::services::ClockService* clock) { m_clock = clock; }
    void setUse12HourClock(bool enabled) { m_use12Hour = enabled; m_lastMinute = -1; }
    void setBatteryStatus(int percent, bool charging) { m_battery = percent; m_charging = charging; }
    void setBackdropDrawer(BackdropDraw cb) { m_onDrawBackdrop = std::move(cb); }
    /// Optional Customize lock wallpaper (idle Lock only; hero still wins).
    void setCustomWallpaper(nxui::Texture* tex, bool cover = true,
                            float focusX = 0.5f, float focusY = 0.5f) {
        m_customWallpaper = tex;
        m_customWallpaperCover = cover;
        m_customWallpaperFocusX = focusX;
        m_customWallpaperFocusY = focusY;
    }
    void setTransition(Transition mode) { m_transition = mode; }
    void setZoomDir(int dir) { m_zoomDir = std::clamp(dir, 0, 1); } // 0 Out, 1 In
    void setWipeDir(int dir) { m_wipeDir = std::clamp(dir, 0, 3); } // U R D L
    Transition transition() const { return m_transition; }

    /// Fired when the unlock curtain starts (HOME chrome should show under it).
    void setOnUnlocking(std::function<void()> cb) { m_onUnlocking = std::move(cb); }
    /// Fired when unlock curtain finishes (restore focus / clear lock view).
    void setOnUnlocked(std::function<void()> cb) { m_onUnlocked = std::move(cb); }
    /// Leave Lock by resuming the suspended title (lock stays up until exit).
    void setOnResume(std::function<void()> cb) { m_onResume = std::move(cb); }
    /// Optional gate before Unlock/Resume (Sign-in). Return true to proceed.
    void setAuthGate(std::function<bool(bool resume)> cb) { m_authGate = std::move(cb); }
    /// Continue Unlock/Resume after Sign-in succeeded (skips gate).
    void completeUnlockAfterAuth() { beginCurtainUnlock(); }
    void completeResumeAfterAuth();
    /// Fired once enter motion settles (hide HOME under Curtain/Wipe).
    void setOnEnterSettled(std::function<void()> cb) { m_onEnterSettled = std::move(cb); }
    /// Dissolve/Zoom fade/zoom the Lock plane as one unit over the live wallpaper.
    bool keepsHomeUnderlay() const {
        return m_transition == Transition::Dissolve || m_transition == Transition::Zoom;
    }
    /// Curtain/Wipe enter keep HOME chrome under the sliding/clipped plane.
    /// Dissolve/Zoom enter only need the live wallpaper (icons would peek early).
    bool keepsHomeDuringEnter() const {
        return m_transition == Transition::Curtain || m_transition == Transition::Wipe;
    }

    void warmTimeFont();
    void show(bool instant = false);
    void hide();

    void setGameArt(std::vector<std::uint8_t> heroRgba, int width, int height) {
        m_pendingHero = std::move(heroRgba);
        m_pendingHeroW = width;
        m_pendingHeroH = height;
        m_pendingHeroCompressed = {};
    }
    void setGameArtCompressed(steamgriddb::artwork::CompressedImage compressed,
                              int width, int height) {
        m_pendingHeroCompressed = std::move(compressed);
        m_pendingHero.clear();
        m_pendingHeroW = width;
        m_pendingHeroH = height;
    }
    /// Square title icon (decoded RGBA). Empty clears.
    void setGameIcon(std::vector<std::uint8_t> rgba, int width, int height) {
        m_pendingIcon = std::move(rgba);
        m_pendingIconW = width;
        m_pendingIconH = height;
    }
    void setSuspendedTitle(std::string title, bool canResume) {
        m_suspendedTitle = std::move(title);
        m_canResume = canResume;
    }
    bool hasHero() const { return m_hasHero; }
    bool canResume() const { return m_canResume; }

    void tickRelease(float dt);
    void rearmInput() { m_age = 0.f; }
    void refreshNow() { m_lastMinute = -1; refreshClock(); }
    void handleTouch(nxui::Input& input);
    void requestUnlock() { unlock(); }

    bool isActive() const { return m_active; }
    bool isUnlocking() const { return m_unlocking; }

    void update(float dt) override;
    void render(nxui::Renderer& ren) override;

private:
    void wireActions();
    void releaseArt();
    void unlock();
    void resumeGame();
    void beginCurtainUnlock();
    void refreshClock();
    void loadPendingHero();
    void loadPendingIcon();
    void resetSwipe();
    void drawAtmosphere(nxui::Renderer& ren, float dx, float dy, float zoom, float fade) const;
    void drawClock(nxui::Renderer& ren, float dx, float dy, float zoom, float fade,
                   const nxui::Color& ink, const nxui::Color& inkSoft) const;

    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    std::unique_ptr<nxui::Font> m_timeFont;
    nxui::GpuDevice* m_gpu = nullptr;
    nxui::Renderer* m_ren = nullptr;
    std::string m_timeFontPath;

    const nxui::Theme* m_theme = nullptr;
    switchu::services::ClockService* m_clock = nullptr;
    bool m_use12Hour = false;
    Transition m_transition = Transition::Curtain;
    int m_zoomDir = 0; // 0 Out, 1 In
    int m_wipeDir = 1; // 0 Up, 1 Right, 2 Down, 3 Left

    std::string m_unlockText;
    std::string m_resumeText;
    std::string m_suspendedTitle;
    std::string m_timeStr = "--:--";
    std::string m_dateStr;
    int m_lastMinute = -1;
    int m_battery = -1;
    bool m_charging = false;
    bool m_canResume = false;

    nxui::Texture m_heroTex;
    std::vector<std::uint8_t> m_pendingHero;
    steamgriddb::artwork::CompressedImage m_pendingHeroCompressed;
    int m_pendingHeroW = 0;
    int m_pendingHeroH = 0;
    bool m_hasHero = false;
    nxui::Texture* m_customWallpaper = nullptr;
    bool m_customWallpaperCover = true;
    float m_customWallpaperFocusX = 0.5f;
    float m_customWallpaperFocusY = 0.5f;

    nxui::Texture m_iconTex;
    std::vector<std::uint8_t> m_pendingIcon;
    int m_pendingIconW = 0;
    int m_pendingIconH = 0;
    bool m_hasIcon = false;
    float m_releaseTimer = 0.f;

    bool m_active = false;
    bool m_unlocking = false;
    bool m_awaitEnterSettle = false;
    float m_age = 0.f;
    float m_clockTimer = 0.f;
    float m_atmosPhase = 0.f;
    bool m_dateRevealStarted = false;
    nxui::AnimatedFloat m_curtain{0.f};
    nxui::AnimatedFloat m_fade{0.f};
    nxui::AnimatedFloat m_dateReveal{0.f};
    nxui::AnimatedFloat m_zoom{1.f};
    bool m_swipeActive = false;
    bool m_swipeDragging = false;
    bool m_curtainHomeShown = false;
    float m_swipeStartY = 0.f;
    float m_suspendPulse = 0.f;
    BackdropDraw m_onDrawBackdrop;
    std::function<void()> m_onUnlocking;
    std::function<void()> m_onUnlocked;
    std::function<void()> m_onResume;
    std::function<void()> m_onEnterSettled;
    std::function<bool(bool resume)> m_authGate;
};
