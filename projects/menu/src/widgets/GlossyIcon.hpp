#pragma once
#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/Theme.hpp>
#include "core/GridModel.hpp"
#include "core/FolderStore.hpp"
#include "widgets/FolderStyleDraw.hpp"
#include "sidebar/SidebarAnimation.hpp"
#include <array>
#include <string>
#include <memory>
#include <vector>
#include <algorithm>
#include <future>
#include <functional>
#include <nxui/core/Types.hpp>

namespace nxui { class Font; class ThreadPool; }
struct WidgetGifDecodeState;



class GlossyIcon : public nxui::GlassWidget {
public:
    GlossyIcon();
    ~GlossyIcon() override;

    void setTitle(const std::string& t) { m_title = t; }
    const std::string& title() const    { return m_title; }

    void setTexture(nxui::Texture* tex) { m_tex = tex; }
    nxui::Texture* texture() const      { return m_tex; }

    // Single-row only: tall 2:3 frame (apps with poster art, or folders when
    // posters are enabled). Grid view ignores this.
    void setPosterFrame(bool enabled) { m_posterFrame = enabled; }
    bool usesPosterFrame() const { return m_posterFrame; }

    void setGameCardTexture(nxui::Texture* tex) { m_gameCardTex = tex; }
    nxui::Texture* gameCardTexture() const      { return m_gameCardTex; }

    void setTitleId(uint64_t id)  { m_titleId = id; }
    uint64_t titleId() const      { return m_titleId; }

    void setSuspended(bool s)     { m_suspended = s; }
    bool isSuspended() const      { return m_suspended; }
    void setMotionPaused(bool paused) { m_motionPaused = paused; }
    bool motionPaused() const { return m_motionPaused; }

    void setIsGameCard(bool gc)     { m_isGameCard = gc; }
    bool isGameCard() const         { return m_isGameCard; }

    void setNotLaunchable(bool nl)  { m_notLaunchable = nl; }
    bool isNotLaunchable() const    { return m_notLaunchable; }
    // 3DS-style wrap: draw a gift face instead of title art (always 1×1).
    void setGifted(bool gifted) { m_gifted = gifted; }
    bool isGifted() const { return m_gifted; }
    void setGiftTexture(nxui::Texture* tex) { m_giftTex = tex; }
    nxui::Texture* giftTexture() const { return m_giftTex; }
    // Wiggle → pop + confetti, then invoke onDone (persist unwrap / reveal art).
    // onBurst fires once at the confetti pop (good for SFX).
    void startGiftUnwrap(nxui::VoidCallback onDone = {},
                         nxui::VoidCallback onBurst = {});
    bool isGiftUnwrapping() const { return m_giftUnwrapActive; }
    // Finish early (grid rebuild / destructor) so the store unwrap is not lost.
    void completeGiftUnwrapNow();
    void setLoadingColor(const nxui::Color& color) { m_loadingColor = color; }
    void setEntryKind(GridEntryKind kind) { m_entryKind = kind; }
    GridEntryKind entryKind() const { return m_entryKind; }
    void setFolderPreviewCount(int count) { m_folderPreviewCount = count; }
    void setFolderVisualSeed(std::uint32_t seed) { m_folderVisualSeed = seed; }
    void setFolderColorIndex(int index) { m_folderColorIndex = index; }
    void setFolderStyleIndex(int index) {
        m_folderStyleIndex = switchu::folders::normalizeFolderStyle(index);
    }
    int folderStyleIndex() const { return m_folderStyleIndex; }
    void setFolderShowCover(bool show) { m_folderShowCover = show; }
    void setFolderCoverTexture(nxui::Texture* tex) { m_folderCover = tex; }
    nxui::Texture* folderCoverTexture() const { return m_folderCover; }
    void setFolderCoverTitleId(std::uint64_t id) { m_folderCoverTitleId = id; }
    void setFolderCoverIsPoster(bool isPoster) { m_folderCoverIsPoster = isPoster; }
    bool folderCoverIsPoster() const { return m_folderCoverIsPoster; }
    void setFolderPeekComposite(bool composite) { m_folderPeekComposite = composite; }
    bool folderPeekComposite() const { return m_folderPeekComposite; }
    void setFolderPeekTextures(const std::array<nxui::Texture*, switchu::folders::kFolderPeekMax>& peeks,
                               int count) {
        m_folderPeeks = peeks;
        m_folderPeekCount = std::clamp(count, 0, switchu::folders::kFolderPeekMax);
    }
    void setFolderPeekGrid(int columns, int rows) {
        m_folderPeekColumns = std::clamp(columns, 1, switchu::folders::kFolderPeekMaxColumns);
        m_folderPeekRows = std::clamp(rows, 1, switchu::folders::kFolderPeekMaxRows);
    }
    int folderPeekColumns() const { return m_folderPeekColumns; }
    int folderPeekRows() const { return m_folderPeekRows; }
    int folderPeekCount() const { return m_folderPeekCount; }
    void clearFolderPeeks() {
        m_folderPeeks.fill(nullptr);
        m_folderPeekCount = 0;
        m_folderPeekColumns = 2;
        m_folderPeekRows = 3;
    }
    void setThemeMode(nxui::ThemeMode mode) { m_themeMode = mode; }
    void setFont(nxui::Font* font) { m_font = font; }  // folder tiles carry their name
    void setWidgetData(switchu::widgets::WidgetType type, int columns, int rows,
                       std::string primary, std::string secondary,
                       const std::string& assetPath,
                       nxui::GpuDevice* gpu, nxui::Renderer* renderer,
                       bool deferAssetLoad = false);
    bool hasWidgetImageAsset() const { return !m_widgetAssetPath.empty(); }
    const std::string& widgetImageAssetPath() const { return m_widgetAssetPath; }
    bool isWidgetImageAssetLoaded() const;
    bool widgetImageAssetLoadAttempted() const { return m_widgetAssetLoadAttempted; }
    bool loadWidgetImageAsset(nxui::GpuDevice& gpu, nxui::Renderer& renderer);
    bool startWidgetImageAssetLoad(nxui::ThreadPool& threadPool,
                                   nxui::GpuDevice& gpu,
                                   nxui::Renderer& renderer);
    bool pollWidgetImageAssetLoad(nxui::GpuDevice& gpu,
                                  nxui::Renderer& renderer);
    bool isWidgetImageAssetLoading() const;
    bool unloadWidgetImageAsset();
    void allowWidgetImageAssetRetry();
    void setWidgetHeader(std::string header) { m_widgetHeader = std::move(header); }
    // Achievements widget. One line per list of the game; a negative progress shows the points
    // instead of a bar.
    struct AchievementLine {
        bool stamp = false;
        std::string count;
        std::string points;
        float progress = -1.f;
    };
    struct AchievementTotal {
        enum Icon { Live, Stamps, Points } icon = Live;
        std::string text;
    };
    struct LatestAchievement {
        bool stamp = false;
        std::string name;
        std::string detail;
        std::string pointsLabel;
        int points = 0;
    };
    struct Achievements {
        std::string title;
        std::string hint; ///< second line when there is nothing to show yet
        std::vector<AchievementLine> lines;
        std::vector<AchievementTotal> totals;
        std::string latestLabel;
        std::vector<LatestAchievement> latest;
    };
    void setWidgetAchievements(Achievements data) {
        m_widgetPrimary = std::move(data.title);
        m_widgetFooter = std::move(data.hint);
        m_widgetLines = std::move(data.lines);
        m_widgetTotals = std::move(data.totals);
        m_widgetLatestLabel = std::move(data.latestLabel);
        m_widgetLatest = std::move(data.latest);
    }
    void setWidgetGameAssets(std::uint64_t titleId,
                             const std::string& heroPath,
                             const std::string& logoPath,
                             const std::vector<std::uint8_t>& iconData,
                             nxui::GpuDevice* gpu, nxui::Renderer* renderer);
    void setWidgetGameTextures(std::uint64_t titleId,
                               nxui::Texture* hero,
                               nxui::Texture* logo,
                               nxui::Texture* gameIcon);
    switchu::widgets::WidgetType widgetType() const { return m_widgetType; }
    std::uint64_t widgetGameTitleId() const { return m_widgetGameTitleId; }
    void copyWidgetPresentationFrom(GlossyIcon& source);
    void setGridSpan(int columns, int rows) {
        m_widgetColumns = std::max(1, columns);
        m_widgetRows = std::max(1, rows);
    }
    void setConsoleBattery(int percentage, bool charging) {
        m_consoleBatteryPercent = std::clamp(percentage, 0, 100);
        m_consoleBatteryCharging = charging;
    }
    enum class BatteryDeviceKind { JoyLeft, JoyRight, Pro };
    struct ControllerBattery {
        int percent = 0;
        bool charging = false;
        std::string label;
        BatteryDeviceKind kind = BatteryDeviceKind::Pro;
        nxui::Color tint{1.f, 1.f, 1.f, 1.f};
        bool hasColor = false;
    };
    void setControllerBatteries(std::vector<ControllerBattery> batteries) {
        m_controllerBatteries = std::move(batteries);
    }
    void setConsoleRailColors(nxui::Color left, nxui::Color right) {
        m_batteryRailLeft = left;
        m_batteryRailRight = right;
    }
    void setBatteryIconTextures(nxui::Texture* console,
                                nxui::Texture* joyconLeft,
                                nxui::Texture* joyconRight,
                                nxui::Texture* pro = nullptr) {
        m_batteryConsoleIcon = console;
        m_batteryJoyconLeftIcon = joyconLeft;
        m_batteryJoyconRightIcon = joyconRight;
        m_batteryProIcon = pro;
    }
    void setWideGameTextures(nxui::Texture* hero, nxui::Texture* logo) {
        m_wideGameHero = hero;
        m_wideGameLogo = logo;
    }
    nxui::Texture* wideGameHero() const { return m_wideGameHero; }
    nxui::Texture* wideGameLogo() const { return m_wideGameLogo; }
    void setTallGamePoster(nxui::Texture* poster) { m_tallGamePoster = poster; }
    nxui::Texture* tallGamePoster() const { return m_tallGamePoster; }
    int gridSpanColumns() const { return m_widgetColumns; }
    int gridSpanRows() const { return m_widgetRows; }

    void startAppear(float delay);
    // Reverse of a tile appear: fly back into `target` while shrinking out.
    void startDisappear(const nxui::Rect& target, float delay, float dur);
    // Travel into the laid-out slot from `from` without scaling or fading.
    // Used when two tiles trade places and each one slides across the gap the
    // other left behind.
    void startGlideFrom(const nxui::Rect& from, float dur);
    void forceVisible();

    void setAppearOrigin(const nxui::Rect& origin) {
        m_appearOrigin = origin; m_hasAppearOrigin = true;
    }

    void setJiggle(bool on, float phaseSeed = 0.f);
    // One-shot celebrate jiggle (same motion as edit-mode, auto-stops).
    void pulseJiggle(float seconds, float phaseSeed = 0.f);
    bool isJiggling() const { return m_jiggle; }

    void setFocusable(bool f) { m_focusable = f; }
    bool isFocusable() const override { return m_focusable; }
    void onFocusGained() override;
    void onFocusLost() override;
    /// Live focus pop applied at draw time (SelectionCursor must match this).
    float focusScaleValue() const { return m_focusScale.value(); }
    float focusScaleTarget() const { return m_focusScale.target(); }

protected:
    void onRender(nxui::Renderer& ren) override;
    void onContentUpdate(float dt) override;
    void onContentRender(nxui::Renderer& ren) override;
    void drawAchievements(nxui::Renderer& ren, const nxui::Rect& inner, float radius);

private:
    std::string m_title;
    nxui::Texture*    m_tex = nullptr;
    nxui::Texture*    m_gameCardTex = nullptr;
    nxui::Texture*    m_wideGameHero = nullptr;
    nxui::Texture*    m_wideGameLogo = nullptr;
    nxui::Texture*    m_tallGamePoster = nullptr;
    uint64_t    m_titleId = 0;
    bool        m_focused = false;
    bool        m_focusable = true;
    bool        m_suspended = false;
    bool        m_motionPaused = false;
    bool        m_isGameCard = false;
    bool        m_notLaunchable = false;
    bool        m_gifted = false;
    nxui::Texture* m_giftTex = nullptr;
    bool        m_giftUnwrapActive = false;
    bool        m_giftUnwrapRevealed = false;
    bool        m_giftUnwrapBurstSpawned = false;
    float       m_giftUnwrapT = 0.f;
    nxui::VoidCallback m_onGiftUnwrapDone;
    nxui::VoidCallback m_onGiftUnwrapBurst;
    struct GiftParticle {
        float x = 0.f, y = 0.f;
        float vx = 0.f, vy = 0.f;
        float life = 0.f, maxLife = 0.f;
        float size = 4.f;
        float spin = 0.f, angle = 0.f;
        nxui::Color color{1.f, 1.f, 1.f, 1.f};
    };
    std::vector<GiftParticle> m_giftParticles;
    bool        m_posterFrame = false;
    nxui::Color m_loadingColor = nxui::Color::white();
    float       m_suspendPulse = 0.f;
    int         m_consoleBatteryPercent = 0;
    bool        m_consoleBatteryCharging = false;
    std::vector<ControllerBattery> m_controllerBatteries;
    nxui::Texture* m_batteryConsoleIcon = nullptr;
    nxui::Texture* m_batteryJoyconLeftIcon = nullptr;
    nxui::Texture* m_batteryJoyconRightIcon = nullptr;
    nxui::Texture* m_batteryProIcon = nullptr;
    nxui::Color m_batteryRailLeft{0.043f, 0.725f, 0.902f, 1.f};
    nxui::Color m_batteryRailRight{0.902f, 0.f, 0.071f, 1.f};

    nxui::AnimatedFloat m_animScale;
    nxui::AnimatedFloat m_appearOpacity;
    nxui::AnimatedFloat m_focusScale;
    nxui::AnimatedFloat m_focusGlow;
    nxui::AnimatedFloat m_jiggleAmount;
    bool          m_jiggle      = false;
    float         m_jigglePhase = 0.f;
    float         m_jiggleSeed  = 0.f;
    float         m_jigglePulseRemain = 0.f;
    float         m_giftFlash = 0.f;
    float         m_appearDelay = 0.f;
    float         m_appearTimer = 0.f;
    bool          m_appearing   = false;
    nxui::Rect    m_appearOrigin{};
    bool          m_hasAppearOrigin = false;
    bool          m_disappearing = false;
    GridEntryKind m_entryKind = GridEntryKind::Application;
    int           m_folderPreviewCount = 0;
    std::uint32_t m_folderVisualSeed = 0;
    int           m_folderColorIndex = 0;
    int           m_folderStyleIndex = 0;
    bool          m_folderShowCover = false;
    nxui::Texture* m_folderCover = nullptr;
    bool          m_folderCoverIsPoster = false;
    bool          m_folderPeekComposite = false;
    std::array<nxui::Texture*, switchu::folders::kFolderPeekMax> m_folderPeeks{};
    int           m_folderPeekCount = 0;
    int           m_folderPeekColumns = 2;
    int           m_folderPeekRows = 3;
    std::uint64_t m_folderCoverTitleId = 0;
    nxui::ThemeMode m_themeMode = nxui::ThemeMode::Dark;
    nxui::Font*   m_font = nullptr;
    switchu::widgets::WidgetType m_widgetType = switchu::widgets::WidgetType::Clock;
    int m_widgetColumns = 1;
    int m_widgetRows = 1;
    std::string m_widgetPrimary;
    std::string m_widgetSecondary;
    std::string m_widgetHeader;
    std::vector<AchievementLine> m_widgetLines;
    std::vector<AchievementTotal> m_widgetTotals;
    std::vector<LatestAchievement> m_widgetLatest;
    std::string m_widgetLatestLabel;
    std::string m_widgetFooter;
    std::string m_widgetAssetPath;
    bool m_widgetAssetLoadAttempted = false;
    std::shared_ptr<WidgetGifDecodeState> m_widgetGifDecode;
    std::future<void> m_widgetGifDecodeFuture;
    std::size_t m_widgetGifUploadIndex = 0;
    std::unique_ptr<nxui::Texture> m_widgetTexture;
    nxui::Texture* m_widgetExternalTexture = nullptr;
    std::unique_ptr<nxui::Texture> m_widgetHeroTexture;
    std::unique_ptr<nxui::Texture> m_widgetLogoTexture;
    std::unique_ptr<nxui::Texture> m_widgetGameIconTexture;
    nxui::Texture* m_widgetHero = nullptr;
    nxui::Texture* m_widgetLogo = nullptr;
    nxui::Texture* m_widgetGameIcon = nullptr;
    std::uint64_t m_widgetGameTitleId = 0;
    SidebarAnimation m_widgetAnimation;
};
