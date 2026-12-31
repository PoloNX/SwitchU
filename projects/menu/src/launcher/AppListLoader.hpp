#pragma once
#include "core/GridModel.hpp"
#include "launcher/IconStreamer.hpp"
#include <nxui/core/Texture.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <vector>
#include <string>
#include <future>
#include <cstdint>
#include <functional>
#include <exception>
#include <memory>

struct PendingApp {
    std::string         id;
    std::string         title;
    std::string         englishTitle;
    uint64_t            titleId = 0;
    uint32_t            viewFlags = 0;
    bool                userRequired = true;
    bool                startupUserKnown = true;
    uint8_t             startupUserAccount = 1;
    uint8_t             startupUserAccountOption = 0;
    std::vector<uint8_t> iconData;
    GridEntryKind        kind = GridEntryKind::Application;
    std::uint32_t        folderId = 0;
    int                  folderPreviewCount = 0;
    int                  folderColorIndex = 0;
    std::uint64_t        folderCoverTitleId = 0;
    std::uint32_t        widgetId = 0;
    switchu::widgets::WidgetType widgetType = switchu::widgets::WidgetType::Clock;
    int                  widgetColumns = 1;
    int                  widgetRows = 1;
    std::string          widgetAssetRef;
};

class AppListLoader {
public:
    using PendingTransform = std::function<void(std::vector<PendingApp>&)>;
    // preferPoster: load SteamGridDB Poster (tall cover) when present, else icon.
    // cols/rows: tile span of the consumer. Only a 2x2 span reads slot_2x2.img;
    // the default 1x1 (lock screen, folders, peeks) never does.
    static std::vector<uint8_t> loadIconData(uint64_t titleId, bool preferPoster = false,
                                             int cols = 1, int rows = 1);

    // Streaming path: fetch apps and hand compressed icon data to the streamer.
    void load(GridModel& model, IconStreamer& streamer);

    void startAsync(nxui::ThreadPool& pool);

    bool isReady() const;

    bool finalize(GridModel& model, IconStreamer& streamer);

    void setPendingTransform(PendingTransform transform) {
        m_pendingTransform = std::move(transform);
    }
    void setPrefetchIcons(bool enabled) { m_prefetchIcons = enabled; }
    /// Fast HOME return: trust applist.bin; do not open .meta per title during convert.
    void setLeanCatalog(bool enabled) { m_leanCatalog = enabled; }

private:
    static void fetchApps(std::vector<PendingApp>& output, bool prefetchIcons,
                          bool leanCatalog);

    struct AsyncLoadState {
        std::vector<PendingApp> pending;
        std::exception_ptr error;
    };

    std::future<void>       m_future;
    std::vector<PendingApp> m_pending;
    std::shared_ptr<AsyncLoadState> m_asyncState;
    PendingTransform        m_pendingTransform;
    bool                    m_prefetchIcons = true;
    bool                    m_leanCatalog = false;
};
