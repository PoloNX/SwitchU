#include "SidebarManager.hpp"
#include "core/UiMetrics.hpp"
#include "core/DebugLog.hpp"
#include "icons/IconPackManager.hpp"
#include "widgets/AdaptiveIconLoad.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Animation.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <system_error>

namespace {

constexpr int kSidebarSystemIconCount =
    static_cast<int>(switchu::siderail::SystemId::Count);
constexpr float kSidebarButtonSize = 70.f;
constexpr float kSidebarColumnGap = 16.f;
constexpr float kSidebarMarginX = ui::kMargin;
constexpr float kDynamicStripButtonSize = 56.f;
constexpr float kDynamicStripGap = 10.f;
constexpr float kDynamicStripY = 17.f;
constexpr float kDynamicLeftGroupX = 190.f;
constexpr float kDynamicRightGroupX = 902.f;
// Mirrors IconGrid::kLayoutMorphDuration so chrome and tiles land together.
constexpr float kSidebarGlideDuration = 0.40f;
// Tiny cascade across buttons: reads as one gesture, not six snaps.
constexpr float kSidebarGlideStagger = 0.022f;

// Single-row strip order. Idle packs occupied slots. Move mode keeps empty
// holes toward the center: left rail empties on the right, right rail empties
// on the left, occupied icons toward the outer edges.
void collectDynamicVisualSlots(const switchu::siderail::Side& side, bool leftSide,
                               bool showEmpty, int* outSlots, int& outCount) {
    outCount = 0;
    auto pushOccupied = [&]() {
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            if (!side[static_cast<std::size_t>(i)].empty())
                outSlots[outCount++] = i;
        }
    };
    auto pushEmpty = [&]() {
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            if (side[static_cast<std::size_t>(i)].empty())
                outSlots[outCount++] = i;
        }
    };
    if (!showEmpty) {
        pushOccupied();
        return;
    }
    if (leftSide) {
        pushOccupied();
        pushEmpty();
    } else {
        pushEmpty();
        pushOccupied();
    }
}

int dynamicVisualIndex(const switchu::siderail::Side& side, bool leftSide,
                       bool showEmpty, int slotIndex) {
    int slots[switchu::siderail::kSlotsPerSide];
    int count = 0;
    collectDynamicVisualSlots(side, leftSide, showEmpty, slots, count);
    for (int i = 0; i < count; ++i) {
        if (slots[i] == slotIndex)
            return i;
    }
    return -1;
}

bool pathExists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

std::string joinPath(const std::string& base, const std::string& name) {
    if (base.empty())
        return name;
    if (base.back() == '/')
        return base + name;
    return base + "/" + name;
}

} // namespace


void SidebarManager::setCanvasSize(float width, float height) {
    const float nextW = width > 0.f ? width : 1280.f;
    const float nextH = height > 0.f ? height : 720.f;
    const bool sizeChanged = std::abs(nextW - m_canvasW) > 0.5f
        || std::abs(nextH - m_canvasH) > 0.5f;
    m_canvasW = nextW;
    m_canvasH = nextH;
    if (sizeChanged && m_buttonsBuilt)
        arrangeButtonLayouts(false);
}

float SidebarManager::stackTotalHeight(int occupied, float btnSize, float gap) const {
    if (occupied <= 0)
        return 0.f;
    if (occupied == 1)
        return btnSize;
    return static_cast<float>(occupied) * btnSize
        + static_cast<float>(occupied - 1) * gap;
}

std::function<void()> SidebarManager::systemAction(
    switchu::siderail::SystemId id, const Actions& actions) const {
    using switchu::siderail::SystemId;
    switch (id) {
        case SystemId::Album:       return actions.onAlbum;
        case SystemId::MiiEditor:   return actions.onMiiEditor;
        case SystemId::Controllers: return actions.onControllers;
        case SystemId::Sleep:       return actions.onSleep;
        case SystemId::ThemeShop:   return actions.onMiiverse;
        case SystemId::Settings:    return actions.onSettings;
        case SystemId::Count:       break;
    }
    return {};
}

void SidebarManager::rebuildButtons(const Actions& actions) {
    const float btnSize = kSidebarButtonSize;
    const float gap = kSidebarColumnGap;
    const float leftX = kSidebarMarginX;
    const float rightX = m_canvasW - kSidebarMarginX - btnSize;

    m_leftButtons.clear();
    m_rightButtons.clear();
    m_leftMeta.clear();
    m_rightMeta.clear();
    m_settingsButton = nullptr;
    m_themeShopButton = nullptr;
    m_albumButton    = nullptr;
    m_buttonGlides.clear();
    m_layoutArranged = false;
    m_anims.clear();

    auto makeSystemBtn = [&](switchu::siderail::SystemId sysId,
                             std::function<void()> action) {
        const int iconIdx = static_cast<int>(sysId);
        nxui::Texture* tex = (iconIdx >= 0 && iconIdx < static_cast<int>(m_icons.size()))
            ? &m_icons[static_cast<std::size_t>(iconIdx)] : nullptr;
        const char* labelKey = switchu::siderail::systemLabelKey(sysId);
        const char* fallback = switchu::siderail::systemLabelFallback(sysId);
        auto btn = std::make_shared<AppletButton>();
        btn->setIcon(tex);
        btn->setLabelKey(labelKey, fallback);
        btn->setAccessibilityLabel(fallback);
        btn->setAccessibilityRole(
            nxui::I18n::instance().tr("accessibility.roles.button", "button"));
        btn->setAccessibilityHint(
            nxui::I18n::instance().tr("accessibility.hints.open", "A to open."));
        btn->setOnActivate(std::move(action));
        btn->setFocusable(true);
        return btn;
    };

    auto makeTitleBtn = [&](std::uint64_t titleId, std::function<void()> action) {
        auto btn = std::make_shared<AppletButton>();
        btn->setIcon(nullptr);
        btn->setIconUsesColorArtwork(true);
        btn->setIconAdaptive(false);
        char tidLabel[24];
        std::snprintf(tidLabel, sizeof(tidLabel), "%016llX",
                      static_cast<unsigned long long>(titleId));
        btn->setLabel(tidLabel);
        btn->setAccessibilityLabel(tidLabel);
        btn->setAccessibilityRole(
            nxui::I18n::instance().tr("accessibility.roles.button", "button"));
        btn->setAccessibilityHint(
            nxui::I18n::instance().tr("accessibility.hints.open", "A to open."));
        btn->setOnActivate(std::move(action));
        btn->setFocusable(true);
        return btn;
    };

    auto makeEmptyBtn = [&]() {
        auto btn = std::make_shared<AppletButton>();
        btn->setIcon(nullptr);
        btn->setLabel("");
        btn->setEmptyHoleStyle(true);
        btn->setAccessibilityLabel(
            nxui::I18n::instance().tr("siderail.empty_slot", "Empty side rail slot"));
        btn->setAccessibilityRole(
            nxui::I18n::instance().tr("accessibility.roles.button", "button"));
        btn->setOnActivate([]() {});
        btn->setFocusable(true);
        return btn;
    };

    // Always materialize all 5 slot widgets. Empty holes stay in the tree
    // (hidden when idle) so move mode only toggles visibility + rearrange —
    // never remounts under an in-flight edit focus.
    auto appendSide = [&](const switchu::siderail::Side& side,
                          std::vector<std::shared_ptr<AppletButton>>& outBtns,
                          std::vector<ButtonSlotMeta>& outMeta,
                          float x, bool isLeft) {
        const int shown = m_showEmptySlots
            ? switchu::siderail::kSlotsPerSide
            : switchu::siderail::occupiedCount(side);
        const float stackH = stackTotalHeight(std::max(1, shown), btnSize, gap);
        const float startY = m_canvasH * 0.5f - stackH * 0.5f;
        int vis = 0;
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            const auto& slot = side[static_cast<std::size_t>(i)];

            ButtonSlotMeta meta{};
            meta.slotIndex = i;
            meta.kind = slot.kind;

            std::shared_ptr<AppletButton> btn;
            if (slot.empty()) {
                meta.kind = switchu::siderail::SlotKind::Empty;
                btn = makeEmptyBtn();
                const bool showHole = m_showEmptySlots;
                btn->setVisible(showHole);
                btn->setFocusable(showHole);
            } else if (slot.isSystem()) {
                meta.systemId = slot.systemId;
                btn = makeSystemBtn(slot.systemId, systemAction(slot.systemId, actions));
                if (slot.systemId == switchu::siderail::SystemId::Album)
                    m_albumButton = btn.get();
                else if (slot.systemId == switchu::siderail::SystemId::Settings)
                    m_settingsButton = btn.get();
                else if (slot.systemId == switchu::siderail::SystemId::ThemeShop)
                    m_themeShopButton = btn.get();
            } else if (slot.isTitle()) {
                meta.titleId = slot.titleId;
                std::uint64_t tid = slot.titleId;
                btn = makeTitleBtn(tid, [actions, tid]() {
                    if (actions.onTitle)
                        actions.onTitle(tid);
                });
            } else if (slot.kind == switchu::siderail::SlotKind::Title
                       && slot.titleId == 0) {
                // Repair corrupt Title-with-0 slots as empty holes.
                meta.kind = switchu::siderail::SlotKind::Empty;
                btn = makeEmptyBtn();
                btn->setVisible(m_showEmptySlots);
                btn->setFocusable(m_showEmptySlots);
            } else {
                continue;
            }

            const bool emptyHole = meta.kind == switchu::siderail::SlotKind::Empty;
            const int row = m_showEmptySlots ? i
                : (emptyHole ? 0 : vis++);
            if (!m_showEmptySlots && emptyHole) {
                // Park off-layout; setShowEmptySlots will rearrange into view.
                btn->setRect({x, -btnSize * 2.f, btnSize, btnSize});
            } else {
                btn->setRect({x,
                              startY + static_cast<float>(row) * (btnSize + gap),
                              btnSize, btnSize});
            }
            outMeta.push_back(meta);
            outBtns.push_back(std::move(btn));
        }
        (void)isLeft;
        return switchu::siderail::kSlotsPerSide;
    };

    appendSide(m_state.left, m_leftButtons, m_leftMeta, leftX, true);
    appendSide(m_state.right, m_rightButtons, m_rightMeta, rightX, false);

    if (!m_leftButtons.empty()) {
        m_leftButtons.front()->setCustomNavigation(
            nxui::FocusDirection::UP, m_leftButtons.front().get());
        m_leftButtons.back()->setCustomNavigation(
            nxui::FocusDirection::DOWN, m_leftButtons.back().get());
    }
    if (!m_rightButtons.empty()) {
        m_rightButtons.front()->setCustomNavigation(
            nxui::FocusDirection::UP, m_rightButtons.front().get());
        m_rightButtons.back()->setCustomNavigation(
            nxui::FocusDirection::DOWN, m_rightButtons.back().get());
    }
}

void SidebarManager::build(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                           const std::string& assetsBase,
                           const Actions& actions) {
  m_storedActions = actions;
  m_icons.clear();
  m_icons.resize(static_cast<std::size_t>(kSidebarSystemIconCount));
  invalidateAssetsCache();
  rebuildButtons(actions);
  m_buttonsBuilt = true;
  (void)gpu;
  (void)ren;
  (void)assetsBase;
}

void SidebarManager::setState(const switchu::siderail::State& state) {
    m_state = state;
    if (!m_buttonsBuilt)
        return;
    rebuildButtons(m_storedActions);
    arrangeButtonLayouts(false);
    // Keep loaded pack textures. Invalidating here forced a full disk reload on
    // every vacate/reorder (600ms+) and raced the edit ghost's borrowed icons
    // (Atmosphere 2168-0002 / data abort while moving rail titles).
}

void SidebarManager::setTitleLabel(std::uint64_t titleId, const std::string& label) {
    if (titleId == 0 || label.empty())
        return;
    if (AppletButton* btn = findButtonForTitle(titleId)) {
        btn->setLabel(label);
        btn->setAccessibilityLabel(label);
    }
}

nxui::Texture* SidebarManager::systemIcon(switchu::siderail::SystemId id) {
    const int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(m_icons.size()))
        return nullptr;
    nxui::Texture& tex = m_icons[static_cast<std::size_t>(idx)];
    return tex.valid() ? &tex : nullptr;
}

void SidebarManager::invokeSystem(switchu::siderail::SystemId id) {
    if (auto act = systemAction(id, m_storedActions))
        act();
}

void SidebarManager::setTitleIcon(std::uint64_t titleId, nxui::Texture* texture,
                                  nxui::Texture* contrastMask) {
    AppletButton* btn = findButtonForTitle(titleId);
    if (!btn)
        return;
    btn->setIcon(texture);
    btn->setIconUsesColorArtwork(texture != nullptr);
    btn->setIconAdaptive(false);
    const bool haveMask = contrastMask && contrastMask->valid();
    btn->setIconContrastMask(haveMask ? contrastMask : nullptr);
    btn->setColourContrastAdapt(haveMask && m_colourContrastAdapt);
}

void SidebarManager::setSystemIcon(switchu::siderail::SystemId id,
                                   nxui::Texture* texture) {
    AppletButton* btn = findButtonForSystem(id);
    if (!btn)
        return;
    // WebP focus anim would overwrite a custom face every frame — drop it.
    m_anims.erase(std::remove_if(m_anims.begin(), m_anims.end(),
                                 [btn](const AnimEntry& e) {
                                     return e.button == btn;
                                 }),
                  m_anims.end());
    const int iconIdx = static_cast<int>(id);
    if (iconIdx < 0 || iconIdx >= static_cast<int>(m_icons.size()))
        return;
    const std::size_t idx = static_cast<std::size_t>(iconIdx);
    if (texture && texture->valid()) {
        btn->setIcon(texture);
        btn->setIconUsesColorArtwork(true);
        btn->setIconAdaptive(false);
        btn->setIconContrastMask(nullptr);
        btn->setIconCustomTintEnabled(false);
        return;
    }
    // Restore pack / theme glyph (+ contrast flags). Anim is not reattached
    // here — next reloadAssets rebuilds WebP entries for pack faces.
    btn->setIconAdaptive(m_iconAdaptive[idx]);
    btn->setIconMeanLuma(m_iconMeanLumas[idx]);
    btn->setIconContrastMask(
        (!m_iconAdaptive[idx] && m_iconContrastMasks[idx].valid())
            ? &m_iconContrastMasks[idx] : nullptr);
    btn->setColourContrastAdapt(m_colourContrastAdapt);
    btn->setIconCustomTintEnabled(m_hslAdjust.enabled);
    btn->setIconUsesColorArtwork(false);
    btn->setIcon(m_icons[idx].valid() ? &m_icons[idx] : nullptr);
}

const SidebarManager::ButtonSlotMeta* SidebarManager::leftButtonMeta(
    std::size_t index) const {
    return index < m_leftMeta.size() ? &m_leftMeta[index] : nullptr;
}

const SidebarManager::ButtonSlotMeta* SidebarManager::rightButtonMeta(
    std::size_t index) const {
    return index < m_rightMeta.size() ? &m_rightMeta[index] : nullptr;
}

AppletButton* SidebarManager::findButtonForSystem(
    switchu::siderail::SystemId id) const {
    if (id >= switchu::siderail::SystemId::Count)
        return nullptr;
    auto scan = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons,
                    const std::vector<ButtonSlotMeta>& meta) -> AppletButton* {
        for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
            if (meta[i].isSystem() && meta[i].systemId == id)
                return buttons[i].get();
        }
        return nullptr;
    };
    if (AppletButton* b = scan(m_leftButtons, m_leftMeta))
        return b;
    return scan(m_rightButtons, m_rightMeta);
}

AppletButton* SidebarManager::findButtonForTitle(std::uint64_t titleId) const {
    if (titleId == 0)
        return nullptr;
    auto scan = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons,
                    const std::vector<ButtonSlotMeta>& meta) -> AppletButton* {
        for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
            if (meta[i].isTitle() && meta[i].titleId == titleId)
                return buttons[i].get();
        }
        return nullptr;
    };
    if (AppletButton* b = scan(m_leftButtons, m_leftMeta))
        return b;
    return scan(m_rightButtons, m_rightMeta);
}

void SidebarManager::glideButtonTo(AppletButton* button, const nxui::Rect& target,
                                   float delay) {
    if (!button)
        return;
    const nxui::Rect current = button->rect();
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.01f; };
    if (near(current.x, target.x) && near(current.y, target.y) &&
        near(current.width, target.width) && near(current.height, target.height)) {
        button->setRect(target);
        for (auto& glide : m_buttonGlides)
            if (glide.button == button)
                glide.active = false;
        return;
    }

    ButtonGlide* slot = nullptr;
    for (auto& glide : m_buttonGlides)
        if (glide.button == button)
            slot = &glide;
    if (!slot) {
        m_buttonGlides.push_back(ButtonGlide{});
        slot = &m_buttonGlides.back();
    }
    slot->button  = button;
    slot->from    = current;
    slot->to      = target;
    slot->elapsed = 0.f;
    slot->delay   = delay;
    slot->active  = true;
}

void SidebarManager::updateButtonGlides(float dt) {
    for (auto& glide : m_buttonGlides) {
        if (!glide.active || !glide.button)
            continue;
        glide.elapsed += dt;
        const float t = (glide.elapsed - glide.delay) / kSidebarGlideDuration;
        if (t <= 0.f)
            continue;
        if (t >= 1.f) {
            glide.button->setRect(glide.to);
            glide.active = false;
            continue;
        }
        glide.button->setRect(nxui::Rect::lerp(glide.from, glide.to,
                                               nxui::Easing::inOutCubic(t)));
    }
}

void SidebarManager::dynamicStripLayout(int leftShown, int rightShown,
                                        float& btn, float& gap, float& stripY,
                                        float& leftGroupX, float& rightGroupX) const {
    btn = kDynamicStripButtonSize;
    gap = kDynamicStripGap;
    const bool portrait = m_canvasH > m_canvasW + 0.5f;
    stripY = portrait ? 98.f : kDynamicStripY;

    auto groupW = [&](int shown) {
        return stackTotalHeight(std::max(1, shown), btn, gap);
    };
    float leftGroupW = groupW(leftShown);
    float rightGroupW = groupW(rightShown);
    leftGroupX = kDynamicLeftGroupX;
    rightGroupX = kDynamicRightGroupX;

    if (portrait) {
        // Portrait single-row: the strip is under the HUD, so landscape gutters
        // do not apply. Each side centers in its half of the full-width row,
        // matching landscape's "center the filled slots" behaviour. 5+5 still
        // fits; shrink only if a half cannot hold its group.
        const float margin = kSidebarMarginX;
        const float mid = m_canvasW * 0.5f;
        auto halves = [&](float useGap, float& leftMin, float& leftMax,
                          float& rightMin, float& rightMax) {
            leftMin = margin;
            leftMax = mid - useGap * 0.5f;
            rightMin = mid + useGap * 0.5f;
            rightMax = m_canvasW - margin;
        };
        float leftMin = 0.f, leftMax = 0.f, rightMin = 0.f, rightMax = 0.f;
        halves(gap, leftMin, leftMax, rightMin, rightMax);
        const float half = std::max(1.f, std::min(leftMax - leftMin, rightMax - rightMin));
        const float need = std::max(leftGroupW, rightGroupW);
        if (need > half) {
            const float scale = half / need;
            btn *= scale;
            gap *= scale;
            leftGroupW = groupW(leftShown);
            rightGroupW = groupW(rightShown);
            halves(gap, leftMin, leftMax, rightMin, rightMax);
        }
        leftGroupX = leftMin
            + std::max(0.f, (leftMax - leftMin - leftGroupW) * 0.5f);
        rightGroupX = rightMin
            + std::max(0.f, (rightMax - rightMin - rightGroupW) * 0.5f);
        leftGroupX = std::clamp(leftGroupX, leftMin,
                                std::max(leftMin, leftMax - leftGroupW));
        rightGroupX = std::clamp(rightGroupX, rightMin,
                                 std::max(rightMin, rightMax - rightGroupW));
        return;
    }

    if (m_dynLeftMaxX > m_dynLeftMinX + 1.f
        && m_dynRightMaxX > m_dynRightMinX + 1.f) {
        leftGroupX = m_dynLeftMinX
            + std::max(0.f, (m_dynLeftMaxX - m_dynLeftMinX - leftGroupW) * 0.5f);
        rightGroupX = m_dynRightMinX
            + std::max(0.f, (m_dynRightMaxX - m_dynRightMinX - rightGroupW) * 0.5f);
        leftGroupX = std::clamp(leftGroupX, m_dynLeftMinX,
                                std::max(m_dynLeftMinX, m_dynLeftMaxX - leftGroupW));
        rightGroupX = std::clamp(rightGroupX, m_dynRightMinX,
                                 std::max(m_dynRightMinX, m_dynRightMaxX - rightGroupW));
    } else {
        const float scaleX = m_canvasW / 1280.f;
        leftGroupX *= scaleX;
        rightGroupX *= scaleX;
    }
}

void SidebarManager::arrangeButtonLayouts(bool animate) {
    std::vector<AppletButton*> ordered;
    ordered.reserve(m_leftButtons.size() + m_rightButtons.size());
    for (auto& button : m_leftButtons) ordered.push_back(button.get());
    for (auto& button : m_rightButtons) ordered.push_back(button.get());
    if (ordered.empty()) return;

    for (auto* button : ordered) {
        button->setCustomNavigation(nxui::FocusDirection::LEFT, nullptr);
        button->setCustomNavigation(nxui::FocusDirection::RIGHT, nullptr);
        button->setCustomNavigation(nxui::FocusDirection::UP, nullptr);
        button->setCustomNavigation(nxui::FocusDirection::DOWN, nullptr);
    }

    const bool doAnimate = animate && m_layoutArranged;
    m_layoutArranged = true;
    const auto place = [&](AppletButton* button, const nxui::Rect& target, int order) {
        if (!doAnimate) {
            button->setRect(target);
            for (auto& glide : m_buttonGlides)
                if (glide.button == button)
                    glide.active = false;
            return;
        }
        glideButtonTo(button, target,
                      static_cast<float>(order) * kSidebarGlideStagger);
    };

    if (m_dynamicLine) {
        int leftSlots[switchu::siderail::kSlotsPerSide];
        int rightSlots[switchu::siderail::kSlotsPerSide];
        int leftShown = 0;
        int rightShown = 0;
        collectDynamicVisualSlots(m_state.left, true, m_showEmptySlots,
                                  leftSlots, leftShown);
        collectDynamicVisualSlots(m_state.right, false, m_showEmptySlots,
                                  rightSlots, rightShown);

        float btn = kDynamicStripButtonSize;
        float gap = kDynamicStripGap;
        float stripY = kDynamicStripY;
        float leftGroupX = kDynamicLeftGroupX;
        float rightGroupX = kDynamicRightGroupX;
        dynamicStripLayout(leftShown, rightShown, btn, gap, stripY,
                           leftGroupX, rightGroupX);

        auto findSlotButton = [](std::vector<std::shared_ptr<AppletButton>>& buttons,
                                 const std::vector<ButtonSlotMeta>& meta,
                                 int slot) -> AppletButton* {
            for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
                if (buttons[i] && meta[i].slotIndex == slot)
                    return buttons[i].get();
            }
            return nullptr;
        };
        auto placeSide = [&](std::vector<std::shared_ptr<AppletButton>>& buttons,
                             const std::vector<ButtonSlotMeta>& meta,
                             const int* slots, int shown, float groupX) {
            bool placed[switchu::siderail::kSlotsPerSide] = {};
            for (int v = 0; v < shown; ++v) {
                AppletButton* button = findSlotButton(buttons, meta, slots[v]);
                if (!button)
                    continue;
                placed[slots[v]] = true;
                place(button,
                      {groupX + static_cast<float>(v) * (btn + gap),
                       stripY, btn, btn},
                      v);
            }
            for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
                if (!buttons[i])
                    continue;
                const int slot = meta[i].slotIndex;
                if (slot >= 0 && slot < switchu::siderail::kSlotsPerSide && placed[slot])
                    continue;
                buttons[i]->setRect({groupX, -btn * 2.f, btn, btn});
            }
        };
        placeSide(m_leftButtons, m_leftMeta, leftSlots, leftShown, leftGroupX);
        placeSide(m_rightButtons, m_rightMeta, rightSlots, rightShown, rightGroupX);

        std::vector<AppletButton*> visible;
        visible.reserve(static_cast<std::size_t>(leftShown + rightShown));
        auto appendVisible = [&](std::vector<std::shared_ptr<AppletButton>>& buttons,
                                 const std::vector<ButtonSlotMeta>& meta,
                                 const int* slots, int shown) {
            for (int v = 0; v < shown; ++v) {
                for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
                    if (buttons[i] && meta[i].slotIndex == slots[v]) {
                        visible.push_back(buttons[i].get());
                        break;
                    }
                }
            }
        };
        appendVisible(m_leftButtons, m_leftMeta, leftSlots, leftShown);
        appendVisible(m_rightButtons, m_rightMeta, rightSlots, rightShown);
        for (std::size_t i = 0; i < visible.size(); ++i) {
            visible[i]->setCustomNavigation(nxui::FocusDirection::LEFT,
                                            i > 0 ? visible[i - 1] : visible[i]);
            visible[i]->setCustomNavigation(
                nxui::FocusDirection::RIGHT,
                i + 1 < visible.size() ? visible[i + 1] : visible[i]);
        }
        return;
    }

    const float btnSize = kSidebarButtonSize;
    const float gap = kSidebarColumnGap;
    const float rightX = m_canvasW - kSidebarMarginX - btnSize;

    // Idle: pack occupied tiles and vertically center that group (3 → center
    // of 3, 4 → center of 4). Move mode (empty holes shown): expand to the
    // fixed 5-slot column so drops land on real slot indices — still centered.
    auto placeSide = [&](std::vector<std::shared_ptr<AppletButton>>& buttons,
                         const std::vector<ButtonSlotMeta>& meta,
                         const switchu::siderail::Side& sideSlots,
                         float x) {
        const int shown = m_showEmptySlots
            ? switchu::siderail::kSlotsPerSide
            : switchu::siderail::occupiedCount(sideSlots);
        const float stackH = stackTotalHeight(std::max(1, shown), btnSize, gap);
        const float startY = m_canvasH * 0.5f - stackH * 0.5f;

        int vis = 0;
        for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
            if (!buttons[i])
                continue;
            const int slot = std::clamp(meta[i].slotIndex, 0,
                                        switchu::siderail::kSlotsPerSide - 1);
            const bool empty = meta[i].kind == switchu::siderail::SlotKind::Empty
                || sideSlots[static_cast<std::size_t>(slot)].empty();
            if (!m_showEmptySlots && empty)
                continue;
            const int row = m_showEmptySlots ? slot : vis++;
            place(buttons[i].get(),
                  {x, startY + static_cast<float>(row) * (btnSize + gap),
                   btnSize, btnSize},
                  row);
        }
        // Vertical wrap at first/last *visible* focusable button.
        AppletButton* first = nullptr;
        AppletButton* last = nullptr;
        for (auto& b : buttons) {
            if (!b || !b->isVisible() || !b->isFocusable())
                continue;
            if (!first) first = b.get();
            last = b.get();
        }
        if (first) {
            first->setCustomNavigation(nxui::FocusDirection::UP, first);
            if (last)
                last->setCustomNavigation(nxui::FocusDirection::DOWN, last);
        }
    };
    placeSide(m_leftButtons, m_leftMeta, m_state.left, kSidebarMarginX);
    placeSide(m_rightButtons, m_rightMeta, m_state.right, rightX);
}

void SidebarManager::setDynamicLineLayout(bool enabled, bool animate) {
    m_dynamicLine = enabled;
    if (!m_buttonsBuilt)
        return;
    arrangeButtonLayouts(animate);
}

void SidebarManager::setDynamicLineGutters(float leftMinX, float leftMaxX,
                                           float rightMinX, float rightMaxX) {
    m_dynLeftMinX = leftMinX;
    m_dynLeftMaxX = leftMaxX;
    m_dynRightMinX = rightMinX;
    m_dynRightMaxX = rightMaxX;
    if (m_buttonsBuilt && m_dynamicLine)
        arrangeButtonLayouts(false);
}

void SidebarManager::setShowEmptySlots(bool show) {
    if (m_showEmptySlots == show)
        return;
    m_showEmptySlots = show;
    if (!m_buttonsBuilt)
        return;
    // Visibility + rearrange only — never rebuild (keeps edit focus / ghost
    // pointers alive). Glide between packed-idle and 5-slot move layouts.
    auto apply = [&](std::vector<std::shared_ptr<AppletButton>>& buttons,
                     const std::vector<ButtonSlotMeta>& meta) {
        for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
            if (meta[i].kind != switchu::siderail::SlotKind::Empty)
                continue;
            if (!buttons[i])
                continue;
            buttons[i]->setVisible(show);
            buttons[i]->setFocusable(show);
            if (show)
                buttons[i]->setEmptyHoleStyle(true);
        }
    };
    apply(m_leftButtons, m_leftMeta);
    apply(m_rightButtons, m_rightMeta);
    // Snap — glide from parked off-screen empties reads as a top-left cursor hop.
    arrangeButtonLayouts(false);
}

AppletButton* SidebarManager::findButtonForSlot(int side, int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= switchu::siderail::kSlotsPerSide)
        return nullptr;
    const auto& buttons = side == 0 ? m_leftButtons : m_rightButtons;
    const auto& meta = side == 0 ? m_leftMeta : m_rightMeta;
    for (std::size_t i = 0; i < buttons.size() && i < meta.size(); ++i) {
        if (meta[i].slotIndex == slotIndex)
            return buttons[i].get();
    }
    return nullptr;
}

nxui::Rect SidebarManager::slotScreenRect(int side, int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= switchu::siderail::kSlotsPerSide)
        return {};
    // Prefer the live widget only when it's on-canvas. Fresh empty holes can
    // still be parked off-screen / mid-glide after showEmptySlots — that was
    // parking the edit cursor at the top-left on the first grid→rail hop.
    if (AppletButton* btn = findButtonForSlot(side, slotIndex)) {
        const nxui::Rect r = btn->focusRect();
        if (r.width > 1.f && r.height > 1.f
            && r.x > 1.f && r.y > 1.f
            && r.y + r.height < m_canvasH + 1.f)
            return r;
    }

    if (m_dynamicLine) {
        int leftSlots[switchu::siderail::kSlotsPerSide];
        int rightSlots[switchu::siderail::kSlotsPerSide];
        int leftShown = 0;
        int rightShown = 0;
        collectDynamicVisualSlots(m_state.left, true, m_showEmptySlots,
                                  leftSlots, leftShown);
        collectDynamicVisualSlots(m_state.right, false, m_showEmptySlots,
                                  rightSlots, rightShown);
        (void)leftSlots;
        (void)rightSlots;
        float btn = kDynamicStripButtonSize;
        float gap = kDynamicStripGap;
        float stripY = kDynamicStripY;
        float leftGroupX = kDynamicLeftGroupX;
        float rightGroupX = kDynamicRightGroupX;
        dynamicStripLayout(leftShown, rightShown, btn, gap, stripY,
                           leftGroupX, rightGroupX);
        const auto& sideSlots = side == 0 ? m_state.left : m_state.right;
        const int vis = dynamicVisualIndex(sideSlots, side == 0, m_showEmptySlots,
                                           slotIndex);
        if (vis < 0)
            return {};
        const float groupX = side == 0 ? leftGroupX : rightGroupX;
        return {groupX + static_cast<float>(vis) * (btn + gap), stripY, btn, btn};
    }

    const float btnSize = kSidebarButtonSize;
    const float gap = kSidebarColumnGap;
    const int leftCount = m_showEmptySlots
        ? switchu::siderail::kSlotsPerSide
        : switchu::siderail::occupiedCount(m_state.left);
    const int rightCount = m_showEmptySlots
        ? switchu::siderail::kSlotsPerSide
        : switchu::siderail::occupiedCount(m_state.right);
    const float totalH = stackTotalHeight(side == 0 ? leftCount : rightCount,
                                          btnSize, gap);
    const float startY = m_canvasH * 0.5f - totalH * 0.5f;
    const float x = side == 0
        ? kSidebarMarginX
        : m_canvasW - kSidebarMarginX - btnSize;
    int vis = 0;
    const auto& sideSlots = side == 0 ? m_state.left : m_state.right;
    for (int i = 0; i < slotIndex; ++i) {
        if (m_showEmptySlots || !sideSlots[static_cast<std::size_t>(i)].empty())
            ++vis;
    }
    if (!m_showEmptySlots && sideSlots[static_cast<std::size_t>(slotIndex)].empty())
        return {};
    return {x, startY + static_cast<float>(vis) * (btnSize + gap), btnSize, btnSize};
}

void SidebarManager::setDynamicLineDownAction(std::function<void()> action) {
    auto configure = [&action](std::shared_ptr<AppletButton>& button) {
        button->setCustomNavigation(nxui::FocusDirection::DOWN, nullptr);
        button->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
        button->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
        button->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
        if (action)
            button->addDirectionAction(nxui::FocusDirection::DOWN, action);
    };
    for (auto& button : m_leftButtons) configure(button);
    for (auto& button : m_rightButtons) configure(button);
}

void SidebarManager::setDynamicLineUpTarget(nxui::Widget* target) {
    for (auto& button : m_leftButtons)
        button->setCustomNavigation(nxui::FocusDirection::UP, target);
    for (auto& button : m_rightButtons)
        button->setCustomNavigation(nxui::FocusDirection::UP, target);
}

void SidebarManager::setDynamicLineProfileTarget(nxui::Widget* profile) {
    if (m_leftButtons.empty())
        return;
    m_leftButtons.front()->setCustomNavigation(nxui::FocusDirection::LEFT, profile);
}

void SidebarManager::reloadAssets(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                  const std::string& assetsBase,
                                  const std::string& customIconsBase,
                                  const std::string& iconPackId) {
    if (!m_buttonsBuilt || (m_leftButtons.empty() && m_rightButtons.empty()))
        return;

    const std::string packId = iconPackId.empty()
        ? switchu::icons::kDefaultPackId : iconPackId;

    if (m_assetsLoaded
        && m_loadedAssetsBase == assetsBase
        && m_loadedCustomIconsBase == customIconsBase
        && m_loadedIconPackId == packId) {
        DebugLog::log("[sidebar-anim] reload skipped: assets unchanged (custom=%s pack=%s)",
                      customIconsBase.empty() ? "<empty>" : customIconsBase.c_str(),
                      packId.c_str());
        return;
    }

    loadAssets(gpu, ren, assetsBase, customIconsBase, packId);
}

void SidebarManager::invalidateAssetsCache() {
    m_loadedAssetsBase.clear();
    m_loadedCustomIconsBase.clear();
    m_loadedIconPackId.clear();
    m_assetsLoaded = false;
}

void SidebarManager::loadAssets(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                const std::string& assetsBase,
                                const std::string& customIconsBase,
                                const std::string& iconPackId) {
    gpu.waitIdle();

    const std::string packId = iconPackId.empty()
        ? switchu::icons::kDefaultPackId : iconPackId;
    const bool useCustomStaticIcons = !customIconsBase.empty();
    auto packAssetPath = [&](const char* fileName) {
        return switchu::icons::resolveGlyphPath(assetsBase, packId, fileName);
    };
    auto resolveAsset = [&](const char* fileName) {
        if (!customIconsBase.empty()) {
            std::string customPath = joinPath(customIconsBase, fileName);
            if (pathExists(customPath))
                return customPath;
        }
        return packAssetPath(fileName);
    };

    m_iconAdaptive = {};
    auto loadIconTexture = [&](int iconIdx, const char* fileName) {
        auto tryPath = [&](const std::string& path) -> bool {
            bool adaptive = false;
            float meanLuma = 0.5f;
            if (!switchu::icons::loadMaybeAdaptiveIcon(
                    m_icons[static_cast<std::size_t>(iconIdx)], gpu, ren, path,
                    &adaptive, 128, &meanLuma,
                    &m_iconContrastMasks[static_cast<std::size_t>(iconIdx)],
                    m_hslAdjust.enabled ? &m_hslAdjust : nullptr))
                return false;
            m_iconAdaptive[static_cast<std::size_t>(iconIdx)] = adaptive;
            m_iconMeanLumas[static_cast<std::size_t>(iconIdx)] = meanLuma;
            return true;
        };

        if (useCustomStaticIcons) {
            std::string customPath = joinPath(customIconsBase, fileName);
            if (pathExists(customPath)) {
                if (tryPath(customPath))
                    return;
                DebugLog::log("[sidebar-assets] custom icon load failed, falling back: %s",
                              customPath.c_str());
            }
        }

        const std::string fallbackPath = packAssetPath(fileName);
        if (!fallbackPath.empty() && tryPath(fallbackPath))
            return;
        m_iconAdaptive[static_cast<std::size_t>(iconIdx)] = false;
        m_iconMeanLumas[static_cast<std::size_t>(iconIdx)] = 0.5f;
        DebugLog::log("[sidebar-assets] pack icon load failed: pack=%s file=%s path=%s",
                      packId.c_str(),
                      fileName,
                      fallbackPath.empty() ? "<empty>" : fallbackPath.c_str());
    };

    if ((int)m_icons.size() != kSidebarSystemIconCount)
        m_icons.resize(static_cast<std::size_t>(kSidebarSystemIconCount));
    m_iconContrastMasks.clear();
    m_iconContrastMasks.resize(static_cast<std::size_t>(kSidebarSystemIconCount));
    m_iconMeanLumas.assign(static_cast<std::size_t>(kSidebarSystemIconCount), 0.5f);

    for (int sys = 0; sys < kSidebarSystemIconCount; ++sys) {
        const auto sysId = static_cast<switchu::siderail::SystemId>(sys);
        loadIconTexture(sys, switchu::siderail::systemGlyphFile(sysId));
    }

    m_loadedAssetsBase = assetsBase;
    m_loadedCustomIconsBase = customIconsBase;
    m_loadedIconPackId = packId;
    m_assetsLoaded = true;

    // Bind glyphs / animations to whatever rail buttons exist now.
    m_anims.clear();
    if (useCustomStaticIcons) {
        DebugLog::log("[sidebar-anim] custom theme icons use PNG only; skipping WebP animations (%s)",
                      customIconsBase.c_str());
    }

    static const struct {
        switchu::siderail::SystemId sys;
        const char* webpFile;
        bool useFirstFrame;
    } animDefs[] = {
        { switchu::siderail::SystemId::Album,       "album.webp",      false },
        { switchu::siderail::SystemId::MiiEditor,   "mii_editor.webp", false },
        { switchu::siderail::SystemId::Controllers, "controller.webp", true  },
        { switchu::siderail::SystemId::Sleep,       "power.webp",      false },
        { switchu::siderail::SystemId::ThemeShop,   "themes.webp",     false },
        { switchu::siderail::SystemId::Settings,    "settings.webp",   false },
    };

    for (std::size_t i = 0; i < m_leftButtons.size() && i < m_leftMeta.size(); ++i) {
        const auto& meta = m_leftMeta[i];
        if (!meta.isSystem())
            continue;
        AppletButton* btn = m_leftButtons[i].get();
        const int iconIdx = static_cast<int>(meta.systemId);
        const std::size_t idx = static_cast<std::size_t>(iconIdx);
        btn->setIconAdaptive(m_iconAdaptive[idx]);
        btn->setIconMeanLuma(m_iconMeanLumas[idx]);
        btn->setIconContrastMask(
            (!m_iconAdaptive[idx] && m_iconContrastMasks[idx].valid())
                ? &m_iconContrastMasks[idx] : nullptr);
        btn->setColourContrastAdapt(m_colourContrastAdapt);
        btn->setIconCustomTintEnabled(m_hslAdjust.enabled);
        btn->setIconUsesColorArtwork(false);
        if (useCustomStaticIcons) {
            btn->setIcon(&m_icons[idx]);
            continue;
        }
        const char* webp = nullptr;
        bool useFirst = false;
        for (const auto& def : animDefs) {
            if (def.sys == meta.systemId) {
                webp = def.webpFile;
                useFirst = def.useFirstFrame;
                break;
            }
        }
        nxui::Texture* staticTex = &m_icons[idx];
        nxui::Texture* idleTex = useFirst ? nullptr : staticTex;
        if (webp)
            tryLoadAnimation(gpu, ren, resolveAsset(webp), btn, idleTex);
        btn->setIcon(idleTex ? idleTex : staticTex);
    }

    for (std::size_t i = 0; i < m_rightButtons.size() && i < m_rightMeta.size(); ++i) {
        const auto& meta = m_rightMeta[i];
        if (!meta.isSystem())
            continue;
        AppletButton* btn = m_rightButtons[i].get();
        const int iconIdx = static_cast<int>(meta.systemId);
        const std::size_t idx = static_cast<std::size_t>(iconIdx);
        btn->setIconAdaptive(m_iconAdaptive[idx]);
        btn->setIconMeanLuma(m_iconMeanLumas[idx]);
        btn->setIconContrastMask(
            (!m_iconAdaptive[idx] && m_iconContrastMasks[idx].valid())
                ? &m_iconContrastMasks[idx] : nullptr);
        btn->setColourContrastAdapt(m_colourContrastAdapt);
        btn->setIconCustomTintEnabled(m_hslAdjust.enabled);
        btn->setIconUsesColorArtwork(false);
        if (useCustomStaticIcons) {
            btn->setIcon(&m_icons[idx]);
            continue;
        }
        const char* webp = nullptr;
        bool useFirst = false;
        for (const auto& def : animDefs) {
            if (def.sys == meta.systemId) {
                webp = def.webpFile;
                useFirst = def.useFirstFrame;
                break;
            }
        }
        nxui::Texture* staticTex = &m_icons[idx];
        nxui::Texture* idleTex = useFirst ? nullptr : staticTex;
        if (webp)
            tryLoadAnimation(gpu, ren, resolveAsset(webp), btn, idleTex);
        btn->setIcon(idleTex ? idleTex : staticTex);
    }
}

void SidebarManager::tryLoadAnimation(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                      const std::string& webpPath,
                                      AppletButton* button,
                                      nxui::Texture* staticIcon) {
    if (webpPath.empty())
        return;
    AnimEntry entry;
    entry.button    = button;
    entry.staticTex = staticIcon;
    if (entry.anim.load(gpu, ren, webpPath)) {
        m_anims.push_back(std::move(entry));
    }
}

void SidebarManager::update(float dt, nxui::Widget* focusedWidget) {
    updateButtonGlides(dt);
    for (auto& e : m_anims) {
        if (!e.button) continue;
        bool focused = (focusedWidget == e.button);
        e.anim.update(dt, focused);
        if (focused && e.anim.hasFrames()) {
            e.button->setIcon(e.anim.currentFrame());
            e.button->setIconUsesColorArtwork(true);
        } else {
            nxui::Texture* idle = e.staticTex ? e.staticTex
                                              : (e.anim.hasFrames() ? e.anim.currentFrame() : nullptr);
            e.button->setIcon(idle);
            e.button->setIconUsesColorArtwork(e.staticTex == nullptr && e.anim.hasFrames());
        }
    }
}


void SidebarManager::applyTheme(const nxui::Theme& theme) {
    const nxui::Color iconTint = theme.textPrimary.withAlpha(0.92f);
    auto apply = [&](std::shared_ptr<AppletButton>& btn) {
        btn->setBaseColor(theme.iconDefault);
        btn->setBorderColor(theme.panelBorder.withAlpha(0.14f));
        btn->setHighlightColor(theme.panelHighlight.withAlpha(
            theme.mode == nxui::ThemeMode::Dark ? 0.08f : 0.20f));
        btn->setIconChromeTint(iconTint);
        btn->setColourContrastAdapt(m_colourContrastAdapt);
        btn->setIconCustomTintEnabled(m_hslAdjust.enabled);
        btn->setLiquidGlassEnabled(true);
        btn->setForceLiquidGlass(true);
        btn->setBlurEnabled(false);
        btn->setBorderWidth(1.5f);
    };
    for (auto& btn : m_leftButtons)  apply(btn);
    for (auto& btn : m_rightButtons) apply(btn);
}

void SidebarManager::setColourIconContrast(bool enabled) {
    m_colourContrastAdapt = enabled;
    auto apply = [&](std::shared_ptr<AppletButton>& btn) {
        if (!btn) return;
        btn->setColourContrastAdapt(enabled);
        btn->setIconCustomTintEnabled(m_hslAdjust.enabled);
    };
    for (auto& btn : m_leftButtons)  apply(btn);
    for (auto& btn : m_rightButtons) apply(btn);
}

void SidebarManager::setIconHslAdjust(const switchu::icons::HslAdjust& adj) {
    m_hslAdjust = adj;
}