#pragma once

#include "steamgriddb/SteamGridDbManager.hpp"

#include <nxui/Theme.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/widgets/GlassWidget.hpp>

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

class SteamGridDbPickerScreen final : public nxui::GlassWidget {
public:
    using BrowseResult = SteamGridDbManager::BrowseResult;
    using Candidate = SteamGridDbManager::Candidate;
    using GameMatch = SteamGridDbManager::GameMatch;

    SteamGridDbPickerScreen(nxui::GpuDevice& gpu, nxui::Renderer& renderer,
                            nxui::ThreadPool& threadPool);

    void setFont(nxui::Font* font) { m_font = font; }
    void setSmallFont(nxui::Font* font) { m_smallFont = font; }
    void setTheme(const nxui::Theme* theme) { m_theme = theme; }
    void showLoading(std::uint64_t titleId, const std::string& title,
                     const std::string& query, SteamGridDbManager::ArtworkKind kind,
                     bool preserveGameMatches = false);
    void setResult(BrowseResult result);
    void setMessage(const std::string& message, bool loading = false);
    void hide();
    void wait();
    bool isActive() const { return m_active; }
    bool isLoading() const { return m_loading; }
    int zoomLevel() const { return m_zoomLevel; }
    int candidateCount() const { return artworkCount(); }
    int gameMatchCount() const { return gameListCount(); }
    // Logical canvas (1280×720 landscape, 720×1280 portrait).
    void setCanvasSize(float width, float height);
    bool pickingGame() const { return m_pickingGame; }
    /// Survives game-folder drill-down / setResult; source of truth for X Search.
    const std::string& query() const { return m_searchQuery; }
    std::uint64_t titleId() const { return m_result.titleId; }
    SteamGridDbManager::ArtworkKind artworkKind() const { return m_result.kind; }
    const std::string& title() const { return m_result.title; }

    void onClosed(std::function<void()> cb) { m_closedCb = std::move(cb); }
    void onSearch(std::function<void()> cb) { m_searchCb = std::move(cb); }
    void onApply(std::function<void(const BrowseResult&, const Candidate&)> cb) {
        m_applyCb = std::move(cb);
    }
    void onPickGame(std::function<void(const BrowseResult&, const GameMatch&)> cb) {
        m_pickGameCb = std::move(cb);
    }
    void handleTouch(nxui::Input& input);

protected:
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& renderer) override;

private:
    struct DecodedImage {
        std::vector<std::uint8_t> rgba;
        int width = 0;
        int height = 0;
    };
    struct DecodeState {
        DecodedImage image;
        std::atomic<bool> cancelled{false};
    };
    struct PreviewSlot {
        Candidate candidate;
        nxui::Texture texture;
        std::shared_ptr<DecodeState> state;
        std::future<void> future;
        bool ready = false;
        bool failed = false;
        std::uint64_t generation = 0;
    };

    static DecodedImage decodePreview(const std::vector<std::uint8_t>& bytes,
                                      int maxW, int maxH);
    static nxui::Rect containRect(const nxui::Texture& texture, const nxui::Rect& area);
    void schedulePreviews();
    void schedulePreview(std::size_t index);
    void moveSelection(int dx, int dy);
    void activateSelection();
    void goBack();
    void showGameList(const std::vector<GameMatch>& matches);
    void adjustZoom(int delta);
    void previewCanvasSize(int& outW, int& outH) const;
    void cardMetrics(float& outW, float& outH, float& outGapX, float& outGapY,
                     int& outColumns, int& outRows) const;
    bool isPortraitCanvas() const { return m_canvasH > m_canvasW + 0.5f; }
    nxui::Rect panelRect() const;
    float contentTop() const;
    float footerY() const;
    int gameListCount() const;
    int artworkCount() const;
    int perPage() const;
    std::string kindLabel() const;

    nxui::GpuDevice& m_gpu;
    nxui::Renderer& m_renderer;
    nxui::ThreadPool& m_threadPool;
    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    const nxui::Theme* m_theme = nullptr;
    BrowseResult m_result;
    std::string m_searchQuery;
    std::vector<GameMatch> m_gameMatches;
    std::array<PreviewSlot, 18> m_slots;
    std::vector<std::future<void>> m_retiredFutures;
    std::array<nxui::Rect, 18> m_visibleRects{};
    std::uint64_t m_generation = 0;
    int m_selected = 0;
    int m_zoomLevel = 2; // 0..4 (ZL/ZR); default mid
    bool m_active = false;
    bool m_loading = false;
    bool m_pickingGame = false;
    std::string m_message;
    float m_spinner = 0.f;
    std::function<void()> m_closedCb;
    std::function<void()> m_searchCb;
    std::function<void(const BrowseResult&, const Candidate&)> m_applyCb;
    std::function<void(const BrowseResult&, const GameMatch&)> m_pickGameCb;
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;
};
