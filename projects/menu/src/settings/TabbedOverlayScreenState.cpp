#include "TabbedOverlayScreen.hpp"
#include "core/DebugLog.hpp"

#include <algorithm>

namespace {

float easeOutCubic(float t) {
    float f = 1.f - t;
    return 1.f - f * f * f;
}

float easeInCubic(float t) {
    return t * t * t;
}

} // namespace

void TabbedOverlayScreen::stashFocusForLanguageRestore() {
    m_stashFocusRestore = true;
    m_stashTabIndex = m_tabIndex;
    m_stashContentIdx = m_contentIdx;
    m_stashScrollY = m_scrollTarget;
    m_stashFocusArea = m_focusArea;
}

bool TabbedOverlayScreen::applyStashedFocusRestore() {
    if (!m_stashFocusRestore || !canApplyStashedFocusRestore())
        return false;

    // User left the tab that triggered the language refresh — drop the stash
    // instead of restoring content/scroll onto a different tab.
    if (m_tabIndex != m_stashTabIndex) {
        m_stashFocusRestore = false;
        return false;
    }

    m_stashFocusRestore = false;
    m_focusArea = m_stashFocusArea;
    clampContentIdx();
    if (focusableCount() > 0)
        m_contentIdx = std::clamp(m_stashContentIdx, 0, focusableCount() - 1);
    else
        m_contentIdx = 0;

    const nxui::Rect cr = contentRect();
    const float viewH = std::max(1.f, cr.height - contentStickyHeaderHeight());
    float maxScroll = std::max(0.f, contentTotalHeight() + contentListTopPad() - viewH + 20.f);
    m_scrollTarget = std::clamp(m_stashScrollY, 0.f, maxScroll);
    scrollToFocused();
    m_scrollY = m_scrollTarget;
    return true;
}

void TabbedOverlayScreen::refreshTranslations() {
    DebugLog::log("[settings] refreshTranslations()");
    int oldTab = m_tabIndex;
    stashFocusForLanguageRestore();

    buildTabs();

    if (!m_tabs.empty()) {
        m_tabIndex = std::clamp(oldTab, 0, (int)m_tabs.size() - 1);
    } else {
        m_tabIndex = 0;
    }

    m_focusArea = m_stashFocusArea;
    m_contentIdx = m_stashContentIdx;
    m_scrollTarget = m_stashScrollY;
    m_scrollY = m_stashScrollY;

    rebuildTabBar();
    rebuildContentItems();

    // Sync overlays apply immediately; lazy Settings waits for pollTabLoaders.
    applyStashedFocusRestore();
}

void TabbedOverlayScreen::rebuildCurrentTab() {
    int oldTab = m_tabIndex;
    int oldFocus = m_contentIdx;
    float oldScroll = m_scrollTarget;

    const bool needsStructuralRebuild = !usesCustomContentLayout() || m_tabs.empty();
    if (needsStructuralRebuild)
        buildTabs();

    if (!m_tabs.empty()) {
        m_tabIndex = std::clamp(oldTab, 0, (int)m_tabs.size() - 1);
    } else {
        m_tabIndex = 0;
    }

    clampContentIdx();
    if (focusableCount() > 0)
        m_contentIdx = std::clamp(oldFocus, 0, focusableCount() - 1);
    else
        m_contentIdx = 0;
    m_scrollTarget = oldScroll;
    m_scrollY = oldScroll;

    if (needsStructuralRebuild || !usesCustomContentLayout())
        rebuildTabBar();
    rebuildContentItems();
}

void TabbedOverlayScreen::refreshCurrentTabWidgets() {
    if (usesCustomContentLayout()) {
        rebuildContentItems();
        return;
    }

    if (m_tabIndex >= 0 && m_tabIndex < (int)m_cachedTabContentWidgets.size())
        m_cachedTabContentWidgets[(size_t)m_tabIndex].clear();

    clampContentIdx();
    m_contentIdx = std::clamp(m_contentIdx, 0, std::max(0, focusableCount() - 1));
    rebuildContentItems();
}

void TabbedOverlayScreen::requestDialog(const std::string& title, const std::string& msg,
                                   std::vector<DialogButtonDef> buttons) {
    if (m_dialogRequestCb) m_dialogRequestCb(title, msg, std::move(buttons));
}

void TabbedOverlayScreen::requestDateTimeEditor(
    const DateTimeEditorValue& initial, DateTimeCommitCb onCommit) {
    if (m_dateTimeEditorRequestCb)
        m_dateTimeEditorRequestCb(initial, std::move(onCommit));
}

void TabbedOverlayScreen::requestTimezonePicker(
    const std::vector<std::string>& zones,
    int selectedIndex,
    TimezoneSelectCb onSelect,
    TimezoneSearchCb onSearch) {
    if (m_timezonePickerRequestCb)
        m_timezonePickerRequestCb(zones, selectedIndex, std::move(onSelect),
                                  std::move(onSearch));
}

void TabbedOverlayScreen::requestTextEntry(
    const std::string& title, const std::string& guide,
    const std::string& initial, int maxLength,
    TextEntryAcceptCb onAccept) {
    if (m_textEntryRequestCb)
        m_textEntryRequestCb(title, guide, initial, maxLength, std::move(onAccept));
}

void TabbedOverlayScreen::requestToast(const std::string& msg, float holdSeconds) {
    if (msg.empty()) return;
    m_toastText = msg;
    m_trackToastHold = std::max(0.f, holdSeconds);
    m_trackToastFading = false;
    m_trackToastAnim.setImmediate(1.f);
}

void TabbedOverlayScreen::warmup() {
    int oldTab = m_tabIndex;
    int oldContent = m_contentIdx;
    float oldScrollTarget = m_scrollTarget;
    float oldScrollY = m_scrollY;

    buildTabs();

    if (m_tabs.empty()) {
        m_tabIndex = 0;
        m_contentIdx = 0;
        m_scrollTarget = 0.f;
        m_scrollY = 0.f;
        m_cachedTabContentWidgets.clear();
        return;
    }

    // setTheme() may have resized the cache while m_tabs was still empty.
    if (m_cachedTabContentWidgets.size() != m_tabs.size()) {
        m_cachedTabContentWidgets.clear();
        m_cachedTabContentWidgets.resize(m_tabs.size());
    }

    m_tabIndex = std::clamp(oldTab, 0, (int)m_tabs.size() - 1);
    clampContentIdx();
    if (focusableCount() > 0)
        m_contentIdx = std::clamp(oldContent, 0, focusableCount() - 1);
    else
        m_contentIdx = 0;
    m_scrollTarget = oldScrollTarget;
    m_scrollY = oldScrollY;

    rebuildTabBar();

    // Deliberately instantiate only the selected tab. Building every tab used
    // to synchronously enumerate storage, profiles, network and Bluetooth on
    // the menu-opening frame.
    rebuildContentItems();
}

bool TabbedOverlayScreen::itemFocusable(const SettingItem& item) const {
    if (item.hidden || !item.enabled)
        return false;
    if (item.focusable())
        return true;
    const bool isSection = item.type == ItemType::Section;
    const bool isInfoLike = item.type == ItemType::Info
        || item.type == ItemType::InfoDeck
        || item.type == ItemType::Loading;
    if (!isInfoLike && !isSection)
        return false;
    if (m_accessibilityVoiceEnabled)
        return true;
    return !isSection && tabIsTextOnly();
}

bool TabbedOverlayScreen::tabIsTextOnly() const {
    if (m_tabIndex < 0 || m_tabIndex >= static_cast<int>(m_tabs.size()))
        return false;
    for (const auto& item : m_tabs[m_tabIndex].items) {
        if (item.focusable())
            return false;
    }
    return true;
}

int TabbedOverlayScreen::focusableCount() const {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return 0;
    int count = 0;
    for (auto& item : m_tabs[m_tabIndex].items)
        if (itemFocusable(item)) ++count;
    return count;
}

int TabbedOverlayScreen::rawIndexFromFocusable(int focIdx) const {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return 0;
    auto& items = m_tabs[m_tabIndex].items;
    int count = 0;
    for (int i = 0; i < (int)items.size(); ++i) {
        if (itemFocusable(items[i])) {
            if (count == focIdx) return i;
            ++count;
        }
    }
    return 0;
}

void TabbedOverlayScreen::clampContentIdx() {
    int count = focusableCount();
    if (count <= 0) m_contentIdx = 0;
    else m_contentIdx = std::clamp(m_contentIdx, 0, count - 1);
}

bool TabbedOverlayScreen::focusedItemPeeksBackground() const {
    if (!m_active || !m_showing || m_dropdownOpen)
        return false;
    if (m_focusArea != FocusArea::Content || focusableCount() <= 0)
        return false;
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return false;
    const auto& items = m_tabs[m_tabIndex].items;
    const int raw = rawIndexFromFocusable(m_contentIdx);
    if (raw < 0 || raw >= (int)items.size())
        return false;
    return items[raw].peekBackground && items[raw].enabled;
}

float TabbedOverlayScreen::backgroundPeekAmount() const {
    return std::clamp(m_backgroundPeek.value(), 0.f, 1.f);
}

float TabbedOverlayScreen::visibilityProgress() const {
    float t = std::clamp(m_animT, 0.f, 1.f);
    return m_showing ? easeOutCubic(t) : 1.f - easeInCubic(t);
}

void TabbedOverlayScreen::syncPanelState(float eased) {
    setOpacity(std::max(eased, 0.001f));
    setScale(0.92f + 0.08f * eased);
}

void TabbedOverlayScreen::invalidateBackdropCache() {
    m_backdropCacheValid = false;
    m_cachedPreBlurRadius = -1.f;
    m_cachedBlurIterations = -1;
}

nxui::Rect TabbedOverlayScreen::panelRect() const {
    return rect();
}

nxui::Rect TabbedOverlayScreen::panelRect(float scale) const {
    nxui::Rect panel = panelRect();
    if (scale < 1.f) {
        float width = panel.width * scale;
        float height = panel.height * scale;
        panel.x += (panel.width - width) * 0.5f;
        panel.y += (panel.height - height) * 0.5f;
        panel.width = width;
        panel.height = height;
    }
    return panel;
}

nxui::Rect TabbedOverlayScreen::tabsRect() const {
    nxui::Rect panel = panelRect();
    return tabsRect(panel);
}

nxui::Rect TabbedOverlayScreen::tabsRect(const nxui::Rect& panel) const {
    const float headerH = overlayHeaderHeight();
    if (useTopTabRail()) {
        // Horizontal strip under the title/folder header (or panel top).
        const float rowH = useIconOnlyTopTabs() ? 52.f : kTabRowHeight;
        const float stripH = rowH + kTabRailInset * 2.f + topTabRailBranchStripHeight();
        return { panel.x + kInnerPad, panel.y + kInnerPad + headerH,
                 std::max(0.f, panel.width - 2.f * kInnerPad), stripH };
    }
    // Side tab rail keeps full height — footer is content-column only.
    return { panel.x + kInnerPad, panel.y + kInnerPad + headerH,
             overlayTabWidth(), panel.height - 2 * kInnerPad - headerH };
}

nxui::Rect TabbedOverlayScreen::contentRect() const {
    nxui::Rect panel = panelRect();
    return contentRect(panel);
}

nxui::Rect TabbedOverlayScreen::contentRect(const nxui::Rect& panel) const {
    const float headerH = overlayHeaderHeight();
    const float footerH = overlayFooterHeight();
    if (useTopTabRail()) {
        const nxui::Rect tr = tabsRect(panel);
        const float titleH = selectedTabTitleHeight();
        // Extra air after the title chip so the page doesn't crowd it.
        const float top = tr.bottom() + (titleH > 0.f ? titleH + 12.f : 12.f);
        return { panel.x + kInnerPad, top,
                 std::max(0.f, panel.width - 2.f * kInnerPad),
                 std::max(0.f, panel.bottom() - kInnerPad - footerH - top) };
    }
    float left = panel.x + kInnerPad + overlayTabWidth() + kInnerPad;
    const float top = panel.y + kInnerPad + headerH;
    const float bottom = panel.bottom() - kInnerPad - footerH;
    return { left, top,
             panel.right() - kInnerPad - left, std::max(0.f, bottom - top) };
}

nxui::Rect TabbedOverlayScreen::footerRect() const {
    // Legend sits under the content column only (not under the side tab rail).
    // Span content-bottom → panel-bottom so chips can vertically center with
    // padding (reserved footer band + bottom inner pad).
    nxui::Rect panel = panelRect(scale());
    const float y = panel.bottom() - kInnerPad - overlayFooterHeight();
    const float h = std::max(0.f, panel.bottom() - y);
    if (useTopTabRail()) {
        return { panel.x + kInnerPad, y,
                 std::max(0.f, panel.width - 2.f * kInnerPad), h };
    }
    const float left = panel.x + kInnerPad + overlayTabWidth() + kInnerPad;
    return { left, y, std::max(0.f, panel.right() - kInnerPad - left), h };
}

float TabbedOverlayScreen::contentTotalHeight() const {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return 0;
    std::vector<ContentItemLayout> layout;
    float totalH = 0.f;
    computeContentLayout(contentRect(), layout, &totalH);
    return totalH;
}
