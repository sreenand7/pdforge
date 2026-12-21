#pragma once

#include "pdf/Protocol.h"
#include "ui/TileCache.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QList>
#include <QRectF>
#include <QSet>
#include <QSize>

class WorkerClient;

using TileCache = offlinepdf::ui::TileCache;
using TileKey = offlinepdf::ui::TileKey;

class PageView final : public QAbstractScrollArea
{
    Q_OBJECT

public:
    enum class ZoomMode {
        Custom,
        FitWidth,
        FitPage,
    };

    static constexpr int kTileSize = 512;

    explicit PageView(WorkerClient *workerClient, QWidget *parent = nullptr);

    void setDocument(const offlinepdf::protocol::DocumentMetadata &metadata);
    void clearDocument();

    bool hasDocument() const;
    int currentPage() const;
    int pageCount() const;
    int zoomPercent() const;
    ZoomMode zoomMode() const;
    bool isRendering() const;
    bool canZoomIn() const;
    bool canZoomOut() const;
    QSize pagePixelSize() const;
    qsizetype cachedTileCount() const;
    qsizetype cachedBytes() const;

    void goToPage(int pageIndex);
    void previousPage();
    void nextPage();

    void zoomIn();
    void zoomOut();
    void resetZoom();
    void fitWidth();
    void fitPage();

signals:
    void pageChanged(int pageIndex);
    void zoomChanged(int percent);
    void renderStateChanged(bool rendering);
    void renderFailed(int pageIndex, const QString &code, const QString &message);

protected:
    bool viewportEvent(QEvent *event) override;

private:
    struct PendingTile {
        TileKey key;
        double priority = 0.0;
    };

    void handleTileRendered(quint64 requestId, offlinepdf::protocol::RenderedTile tile);
    void handleTileError(quint64 requestId, const QString &code, const QString &message);

    void handleViewportResize();
    void paintViewport();
    void updateLayout(bool resetScroll);
    void updateScrollBars();
    void updateVisibleTiles();
    void requestNextTile();
    void updateRenderStatus(bool missingVisibleTile);
    void handleScrollPositionChanged();

    offlinepdf::protocol::PageSize currentPageSize() const;
    QSize pagePixelSizeForZoom(qreal percent) const;
    qreal maximumZoomPercent() const;
    qreal minimumZoomPercent() const;
    qreal computedZoomForMode(ZoomMode mode) const;
    qreal clampedZoom(qreal percent) const;
    bool recomputeZoomForMode();
    void setCustomZoom(qreal percent);
    void layoutAfterViewChange(bool resetScroll);

    TileKey makeTileKey(int x, int y, int width, int height) const;
    QRectF pageRectInViewport() const;
    QRectF visiblePageDeviceRect() const;
    bool keyMatchesCurrentView(const TileKey &key) const;
    bool responseMatchesKey(const TileKey &key,
                            const offlinepdf::protocol::RenderedTile &tile) const;
    bool takeInFlightTile(quint64 requestId, TileKey &key);
    void discardInFlightTiles();

    WorkerClient *workerClient_ = nullptr;
    TileCache cache_;
    offlinepdf::protocol::DocumentMetadata metadata_;
    quint64 documentGeneration_ = 0;
    quint64 nextDocumentGeneration_ = 1;
    int currentPage_ = -1;
    qreal zoomPercent_ = 100.0;
    ZoomMode zoomMode_ = ZoomMode::FitPage;
    QSize pagePixelSize_;

    QList<PendingTile> pendingTiles_;
    QHash<quint64, TileKey> inFlightTiles_;
    QSet<TileKey> inFlightKeys_;
    QSet<TileKey> failedKeys_;
    bool rendering_ = false;
    bool layoutUpdating_ = false;
    bool resizePending_ = false;
};
