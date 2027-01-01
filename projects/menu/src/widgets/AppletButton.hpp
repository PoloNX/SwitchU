#pragma once
#include "AdaptiveIconLoad.hpp"
#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Types.hpp>
#include <string>
#include <vector>

class AppletButton : public nxui::GlassWidget {
public:
    AppletButton();
    ~AppletButton() override;

    void setIcon(nxui::Texture* tex)        { m_icon = tex; }
    void setIconCircular(bool enabled)      { m_iconCircular = enabled; }
    // When true, chrome tint (textPrimary) is applied; colour icons leave this
    // false so multiply tint stays white (identity).
    void setIconAdaptive(bool adaptive) { m_iconAdaptive = adaptive; syncIconTint(); }
    void setIconChromeTint(const nxui::Color& tint) {
        m_iconChromeTint = tint;
        syncIconTint();
    }
    // Temporary override while a colourful WebP frame is showing.
    void setIconUsesColorArtwork(bool colorArt) {
        if (m_iconUsesColorArtwork == colorArt)
            return;
        m_iconUsesColorArtwork = colorArt;
        syncIconTint();
    }
    // Colour-pack contrast adapt (Theme > Options). Mask is white×alpha twin.
    void setIconMeanLuma(float luma) { m_iconMeanLuma = luma; syncIconTint(); }
    void setIconContrastMask(nxui::Texture* mask) {
        m_iconContrastMask = mask;
        syncIconTint();
    }
    // When true (Theme > Options adapt + single-row hero), colour icons follow
    // chrome textPrimary — same hero-aware light/dark flip as mono HOME glyphs.
    void setColourContrastAdapt(bool enabled) {
        m_colourContrastAdapt = enabled;
        syncIconTint();
    }
    // Custom tint is baked into the glyph texture on reload; this flag is only
    // used so chrome-follow can still win while a hero is up.
    void setIconCustomTintEnabled(bool enabled) {
        m_iconCustomTint = enabled;
        syncIconTint();
    }
    bool iconAdaptive() const { return m_iconAdaptive; }
    nxui::Texture* icon() const             { return m_icon; }

    void setLabel(const std::string& l);
    void setLabelKey(const std::string& key, const std::string& fallback = "");
    const std::string& label() const    { return m_label; }

    bool hitTest(float sx, float sy) const { return m_rect.contains(sx, sy); }

    /// HOME move-mode wobble (mirrors GlossyIcon::setJiggle).
    void setJiggle(bool on, float phaseSeed = 0.f);
    bool isJiggling() const { return m_jiggle; }

    /// Dim drop-target chrome for empty side-rail holes (no icon).
    void setEmptyHoleStyle(bool on);
    bool isEmptyHole() const { return m_emptyHole; }

    /// Match GlossyIcon: green breathing ring + play badge while suspended.
    void setSuspended(bool suspended) { m_suspended = suspended; }
    bool isSuspended() const { return m_suspended; }

    /// Side-rail gift wrap (same beat as HOME GlossyIcon).
    void setGifted(bool gifted) { m_gifted = gifted; }
    bool isGifted() const { return m_gifted; }
    void setGiftTexture(nxui::Texture* tex) { m_giftTex = tex; }
    void startGiftUnwrap(nxui::VoidCallback onDone = {},
                         nxui::VoidCallback onBurst = {});
    bool isGiftUnwrapping() const { return m_giftUnwrapActive; }
    void completeGiftUnwrapNow();
    void startCartridgeFaceSwap(nxui::Texture* from, bool insert);
    bool cartridgeFaceSwapActive() const { return m_cartridgeSwapActive; }

protected:
    void onRender(nxui::Renderer& ren) override;
    void onContentRender(nxui::Renderer& ren) override;
    void onContentUpdate(float dt) override;

private:
    void refreshLocalizedLabel();
    void syncIconTint();

    nxui::Texture* m_icon = nullptr;
    nxui::Texture* m_iconContrastMask = nullptr;
    nxui::Color    m_iconTint = nxui::Color::white();
    nxui::Color    m_iconChromeTint = nxui::Color::white();
    float          m_iconMeanLuma = 0.5f;
    bool           m_iconAdaptive = false;
    bool           m_iconUsesColorArtwork = false;
    bool           m_colourContrastAdapt = false;
    switchu::icons::ColourIconForce m_lastForce = switchu::icons::ColourIconForce::None;
    bool           m_iconCustomTint = false;
    bool           m_drawContrastMask = false;
    bool           m_iconCircular = false;
    std::string    m_label;
    std::string    m_labelSource;
    std::string    m_labelKey;
    std::string    m_labelFallback;
    bool           m_useLabelKey = false;
    int            m_i18nListenerId = -1;
    bool           m_jiggle = false;
    float          m_jigglePhase = 0.f;
    float          m_jiggleSeed = 0.f;
    float          m_jiggleAmount = 0.f;
    bool           m_emptyHole = false;
    bool           m_suspended = false;
    float          m_suspendPulse = 0.f;

    bool           m_gifted = false;
    nxui::Texture* m_giftTex = nullptr;
    bool           m_giftUnwrapActive = false;
    bool           m_giftUnwrapRevealed = false;
    bool           m_giftUnwrapBurstSpawned = false;
    float          m_giftUnwrapT = 0.f;
    float          m_giftFlash = 0.f;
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

    bool           m_cartridgeSwapActive = false;
    bool           m_cartridgeSwapInsert = true;
    float          m_cartridgeSwapT = 0.f;
    nxui::Texture* m_cartridgeSwapFrom = nullptr;
    float cartridgeSwapEase() const;
    void drawCartridgeSwapOutgoing(nxui::Renderer& ren, const nxui::Rect& iconRect,
                                   float iconCorner);
};
