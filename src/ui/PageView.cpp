#include "ui/PageView.h"

#include "pdf/WorkerClient.h"

#include <QEvent>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QScrollBar>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace {

constexpr qreal kBasePixelsPerPoint = 96.0 / 72.0;
constexpr qreal kMinZoomPercent = 10.0;
constexpr qreal kMaxZoomPercent = 800.0;
constexpr int kPageMargin = 16;
constexpr int kMaxPrefetchTiles = 12;
constexpr qreal kTextNoteSizePoints = 20.0;
constexpr qreal kInkBorderWidth = 2.0;
constexpr qreal kMinimumAnnotationDragPixels = 3.0;
constexpr qreal kInkMinimumPointDistancePixels = 0.75;
constexpr std::array<qreal, 12> kZoomSteps = {
    10.0, 25.0, 50.0, 75.0, 100.0, 125.0,
    150.0, 200.0, 300.0, 400.0, 600.0, 800.0,
};

QColor annotationColor(PageView::AnnotationTool tool)
{
    switch (tool) {
    case PageView::AnnotationTool::Highlight:
        return QColor(255, 235, 59, 128);
    case PageView::AnnotationTool::Underline:
        return QColor(220, 38, 38, 255);
    case PageView::AnnotationTool::Ink:
        return QColor(30, 64, 175, 255);
    case PageView::AnnotationTool::Text:
        return QColor(255, 220, 0, 255);
    case PageView::AnnotationTool::None:
        break;
    }
    return QColor(0, 0, 0, 255);
}

offlinepdf::protocol::AnnotationColor protocolColor(const QColor &color)
{
    offlinepdf::protocol::AnnotationColor result;
    result.red = static_cast<quint8>(color.red());
    result.green = static_cast<quint8>(color.green());
    result.blue = static_cast<quint8>(color.blue());
    result.alpha = static_cast<quint8>(color.alpha());
    return result;
}

} // namespace

PageView::PageView(WorkerClient *workerClient, QWidget *parent)
    : QAbstractScrollArea(parent)
    , workerClient_(workerClient)
{
    setObjectName(QStringLiteral("pageView"));
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    viewport()->setObjectName(QStringLiteral("pageViewport"));
    viewport()->setFocusPolicy(Qt::StrongFocus);

    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this]() { handleScrollPositionChanged(); });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this]() { handleScrollPositionChanged(); });

    if (workerClient_ != nullptr) {
        connect(workerClient_, &WorkerClient::tileRendered, this,
                &PageView::handleTileRendered);
        connect(workerClient_, &WorkerClient::tileError, this, &PageView::handleTileError);
    }
}

void PageView::setDocument(const offlinepdf::protocol::DocumentMetadata &metadata)
{
    documentGeneration_ = nextDocumentGeneration_++;
    metadata_ = metadata;
    currentPage_ = metadata.pageCount > 0 ? 0 : -1;
    zoomMode_ = ZoomMode::FitPage;
    zoomPercent_ = computedZoomForMode(zoomMode_);
    cache_.clear();
    pendingTiles_.clear();
    inFlightTiles_.clear();
    inFlightKeys_.clear();
    failedKeys_.clear();
    rendering_ = false;
    resizePending_ = false;
    resetAnnotationInteraction();

    updateLayout(true);
    emit pageChanged(currentPage_);
    emit zoomChanged(qRound(zoomPercent_));
    requestNextTile();
}

void PageView::clearDocument()
{
    documentGeneration_ = nextDocumentGeneration_++;
    metadata_ = {};
    currentPage_ = -1;
    pagePixelSize_ = {};
    zoomMode_ = ZoomMode::FitPage;
    zoomPercent_ = 100.0;
    cache_.clear();
    pendingTiles_.clear();
    inFlightTiles_.clear();
    inFlightKeys_.clear();
    failedKeys_.clear();
    annotationTool_ = AnnotationTool::None;
    resetAnnotationInteraction();
    viewport()->setCursor(Qt::ArrowCursor);

    layoutUpdating_ = true;
    horizontalScrollBar()->setRange(0, 0);
    verticalScrollBar()->setRange(0, 0);
    layoutUpdating_ = false;
    viewport()->update();
    updateRenderStatus(false);
}

bool PageView::hasDocument() const
{
    return currentPage_ >= 0 && currentPage_ < metadata_.pageCount;
}

int PageView::currentPage() const
{
    return currentPage_;
}

int PageView::pageCount() const
{
    return metadata_.pageCount;
}

int PageView::zoomPercent() const
{
    return qRound(zoomPercent_);
}

PageView::ZoomMode PageView::zoomMode() const
{
    return zoomMode_;
}

bool PageView::isRendering() const
{
    return rendering_;
}

bool PageView::canZoomIn() const
{
    return hasDocument() && zoomPercent_ < maximumZoomPercent() - 0.01;
}

bool PageView::canZoomOut() const
{
    return hasDocument() && zoomPercent_ > minimumZoomPercent() + 0.01;
}

QSize PageView::pagePixelSize() const
{
    return pagePixelSize_;
}

qsizetype PageView::cachedTileCount() const
{
    return cache_.count();
}

qsizetype PageView::cachedBytes() const
{
    return cache_.byteSize();
}

void PageView::setAnnotationTool(AnnotationTool tool)
{
    if (annotationTool_ == tool) {
        return;
    }
    annotationTool_ = tool;
    resetAnnotationInteraction();
    viewport()->setCursor(tool == AnnotationTool::None ? Qt::ArrowCursor : Qt::CrossCursor);
    viewport()->update();
}

PageView::AnnotationTool PageView::annotationTool() const
{
    return annotationTool_;
}

void PageView::invalidateCurrentPage()
{
    if (!hasDocument()) {
        return;
    }

    documentGeneration_ = nextDocumentGeneration_++;
    cache_.clear();
    failedKeys_.clear();
    discardInFlightTiles();
    pendingTiles_.clear();
    resetAnnotationInteraction();
    updateVisibleTiles();
    viewport()->update();
    requestNextTile();
}

void PageView::goToPage(int pageIndex)
{
    if (!hasDocument() || pageIndex < 0 || pageIndex >= metadata_.pageCount
        || pageIndex == currentPage_) {
        return;
    }

    currentPage_ = pageIndex;
    failedKeys_.clear();
    discardInFlightTiles();
    resetAnnotationInteraction();
    recomputeZoomForMode();
    updateLayout(true);
    emit pageChanged(currentPage_);
    requestNextTile();
}

void PageView::previousPage()
{
    if (hasDocument() && currentPage_ > 0) {
        goToPage(currentPage_ - 1);
    }
}

void PageView::nextPage()
{
    if (hasDocument() && currentPage_ + 1 < metadata_.pageCount) {
        goToPage(currentPage_ + 1);
    }
}

void PageView::zoomIn()
{
    if (!hasDocument() || !canZoomIn()) {
        return;
    }

    qreal target = zoomPercent_ * 1.25;
    for (const qreal step : kZoomSteps) {
        if (step > zoomPercent_ + 0.25) {
            target = step;
            break;
        }
    }
    setCustomZoom(target);
}

void PageView::zoomOut()
{
    if (!hasDocument() || !canZoomOut()) {
        return;
    }

    qreal target = zoomPercent_ / 1.25;
    for (auto it = kZoomSteps.rbegin(); it != kZoomSteps.rend(); ++it) {
        if (*it < zoomPercent_ - 0.25) {
            target = *it;
            break;
        }
    }
    setCustomZoom(target);
}

void PageView::resetZoom()
{
    if (!hasDocument()) {
        return;
    }
    setCustomZoom(100.0);
}

void PageView::fitWidth()
{
    if (!hasDocument()) {
        return;
    }
    zoomMode_ = ZoomMode::FitWidth;
    if (recomputeZoomForMode()) {
        layoutAfterViewChange(false);
    }
}

void PageView::fitPage()
{
    if (!hasDocument()) {
        return;
    }
    zoomMode_ = ZoomMode::FitPage;
    if (recomputeZoomForMode()) {
        layoutAfterViewChange(false);
    }
}

bool PageView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Paint) {
        paintViewport();
        return true;
    }
    if (event->type() == QEvent::Resize) {
        if (layoutUpdating_) {
            resizePending_ = true;
        } else if (hasDocument()) {
            handleViewportResize();
        }
    }
    if (event->type() == QEvent::MouseButtonPress && hasDocument()
        && annotationTool_ != AnnotationTool::None) {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton
            && handleAnnotationMousePress(mouseEvent->position())) {
            return true;
        }
    }
    if (event->type() == QEvent::MouseMove && annotationDragActive_) {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        handleAnnotationMouseMove(mouseEvent->position());
        return true;
    }
    if (event->type() == QEvent::MouseButtonRelease && annotationDragActive_) {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton) {
            handleAnnotationMouseRelease(mouseEvent->position());
            return true;
        }
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void PageView::handleTileRendered(quint64 requestId,
                                  offlinepdf::protocol::RenderedTile tile)
{
    TileKey key;
    if (!takeInFlightTile(requestId, key)) {
        return;
    }

    if (keyMatchesCurrentView(key)) {
        if (!responseMatchesKey(key, tile)) {
            failedKeys_.insert(key);
            emit renderFailed(key.pageIndex, QStringLiteral("render_failed"),
                              QStringLiteral("The worker returned an invalid page tile."));
        } else {
            auto *buffer = new QByteArray(std::move(tile.pixels));
            QImage image(reinterpret_cast<uchar *>(buffer->data()), tile.width, tile.height,
                         tile.stride, QImage::Format_ARGB32,
                         [](void *data) { delete static_cast<QByteArray *>(data); }, buffer);
            if (image.isNull()) {
                failedKeys_.insert(key);
                emit renderFailed(key.pageIndex, QStringLiteral("render_failed"),
                                  QStringLiteral("The rendered tile could not be decoded."));
            } else {
                cache_.insert(key, image);
            }
        }
    }

    updateVisibleTiles();
    viewport()->update();
    requestNextTile();
}

void PageView::handleTileError(quint64 requestId, const QString &code, const QString &message)
{
    TileKey key;
    if (!takeInFlightTile(requestId, key)) {
        return;
    }

    if (keyMatchesCurrentView(key)) {
        failedKeys_.insert(key);
        emit renderFailed(key.pageIndex, code, message);
    }

    updateVisibleTiles();
    requestNextTile();
}

void PageView::handleViewportResize()
{
    if (!hasDocument()) {
        return;
    }

    if (recomputeZoomForMode()) {
        failedKeys_.clear();
        discardInFlightTiles();
    }
    updateLayout(false);
    requestNextTile();
}

void PageView::paintViewport()
{
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), palette().color(QPalette::Window));

    if (!hasDocument() || pagePixelSize_.isEmpty()) {
        return;
    }

    const QRectF pageRect = pageRectInViewport();
    if (pageRect.isEmpty()) {
        return;
    }

    painter.fillRect(pageRect, Qt::white);
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawRect(pageRect);

    const QRectF visibleDevice = visiblePageDeviceRect();
    if (visibleDevice.isEmpty()) {
        return;
    }

    const int pageWidth = pagePixelSize_.width();
    const int pageHeight = pagePixelSize_.height();
    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const int left = std::clamp(static_cast<int>(std::floor(visibleDevice.left())), 0,
                                pageWidth - 1);
    const int top = std::clamp(static_cast<int>(std::floor(visibleDevice.top())), 0,
                               pageHeight - 1);
    const int right = std::clamp(static_cast<int>(std::ceil(visibleDevice.right())) - 1, 0,
                                 pageWidth - 1);
    const int bottom = std::clamp(static_cast<int>(std::ceil(visibleDevice.bottom())) - 1, 0,
                                  pageHeight - 1);

    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    const int lastTileX = (right / kTileSize) * kTileSize;
    const int lastTileY = (bottom / kTileSize) * kTileSize;
    for (int tileY = (top / kTileSize) * kTileSize; tileY <= lastTileY;
         tileY += kTileSize) {
        for (int tileX = (left / kTileSize) * kTileSize; tileX <= lastTileX;
             tileX += kTileSize) {
            const int width = std::min(kTileSize, pageWidth - tileX);
            const int height = std::min(kTileSize, pageHeight - tileY);
            const TileKey key = makeTileKey(tileX, tileY, width, height);
            const QImage *image = cache_.find(key);
            if (image == nullptr) {
                continue;
            }

            const QRectF target(pageRect.left() + tileX / dpr,
                                pageRect.top() + tileY / dpr, width / dpr, height / dpr);
            painter.drawImage(target, *image);
        }
    }

    paintAnnotationPreview(painter);
}

void PageView::paintAnnotationPreview(QPainter &painter) const
{
    if (!annotationDragActive_ || annotationTool_ == AnnotationTool::None
        || annotationTool_ == AnnotationTool::Text) {
        return;
    }

    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (!(page.width > 0.0) || !(page.height > 0.0)) {
        return;
    }

    if (annotationTool_ == AnnotationTool::Highlight
        || annotationTool_ == AnnotationTool::Underline) {
        const QPointF start = pagePointToViewport(annotationDragStartPage_);
        const QPointF current = pagePointToViewport(annotationDragCurrentPage_);
        const QRectF rect = QRectF(start, current).normalized();
        const QColor color = annotationColor(annotationTool_);
        if (annotationTool_ == AnnotationTool::Highlight) {
            QColor fill = color;
            fill.setAlpha(90);
            painter.fillRect(rect, fill);
            QColor outline = color;
            outline.setAlpha(180);
            painter.setPen(QPen(outline, 1.0));
            painter.drawRect(rect);
        } else {
            painter.setPen(QPen(color, 1.5));
            painter.drawLine(QPointF(rect.left(), rect.bottom()),
                             QPointF(rect.right(), rect.bottom()));
        }
        return;
    }

    if (annotationTool_ == AnnotationTool::Ink && inkPoints_.size() >= 2) {
        QPolygonF polyline;
        polyline.reserve(inkPoints_.size());
        for (const QPointF &point : inkPoints_) {
            polyline.append(pagePointToViewport(point));
        }
        const QRectF pageRect = pageRectInViewport();
        const qreal pixelsPerPoint = pageRect.width() / page.width;
        QPen pen(annotationColor(AnnotationTool::Ink),
                 std::max<qreal>(1.0, kInkBorderWidth * pixelsPerPoint));
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawPolyline(polyline);
    }
}

bool PageView::handleAnnotationMousePress(const QPointF &position)
{
    if (!hasDocument() || annotationTool_ == AnnotationTool::None) {
        return false;
    }

    QPointF pagePoint;
    if (!viewportToPagePoint(position, false, &pagePoint)) {
        return false;
    }

    if (annotationTool_ == AnnotationTool::Text) {
        const offlinepdf::protocol::PageSize page = currentPageSize();
        const qreal width = std::min(kTextNoteSizePoints, page.width);
        const qreal height = std::min(kTextNoteSizePoints, page.height);
        const qreal left = std::clamp(pagePoint.x() - width / 2.0, 0.0,
                                      std::max(0.0, page.width - width));
        const qreal bottom = std::clamp(pagePoint.y() - height / 2.0, 0.0,
                                        std::max(0.0, page.height - height));
        offlinepdf::protocol::AnnotationRect rect;
        rect.left = left;
        rect.bottom = bottom;
        rect.right = left + width;
        rect.top = bottom + height;
        if (rect.right > rect.left && rect.top > rect.bottom) {
            emit textAnnotationRequested(currentPage_, rect);
        }
        return true;
    }

    annotationDragActive_ = true;
    annotationDragStartViewport_ = position;
    annotationDragStartPage_ = pagePoint;
    annotationDragCurrentPage_ = pagePoint;
    inkPoints_.clear();
    if (annotationTool_ == AnnotationTool::Ink) {
        inkPoints_.append(pagePoint);
    }
    viewport()->update();
    return true;
}

void PageView::handleAnnotationMouseMove(const QPointF &position)
{
    if (!annotationDragActive_) {
        return;
    }

    QPointF pagePoint;
    if (!viewportToPagePoint(position, true, &pagePoint)) {
        return;
    }
    annotationDragCurrentPage_ = pagePoint;

    if (annotationTool_ == AnnotationTool::Ink && !inkPoints_.isEmpty()
        && inkPoints_.size()
            < offlinepdf::protocol::kMaxAnnotationPointsPerStroke) {
        const QPointF lastViewport = pagePointToViewport(inkPoints_.last());
        const qreal dx = position.x() - lastViewport.x();
        const qreal dy = position.y() - lastViewport.y();
        if (std::hypot(dx, dy) >= kInkMinimumPointDistancePixels) {
            inkPoints_.append(pagePoint);
        }
    }
    viewport()->update();
}

void PageView::handleAnnotationMouseRelease(const QPointF &position)
{
    if (!annotationDragActive_) {
        return;
    }

    QPointF pagePoint;
    if (viewportToPagePoint(position, true, &pagePoint)) {
        annotationDragCurrentPage_ = pagePoint;
    }

    if (annotationTool_ == AnnotationTool::Ink) {
        if (!inkPoints_.isEmpty()
            && inkPoints_.size()
                < offlinepdf::protocol::kMaxAnnotationPointsPerStroke) {
            const QPointF last = inkPoints_.last();
            if (std::hypot(annotationDragCurrentPage_.x() - last.x(),
                           annotationDragCurrentPage_.y() - last.y())
                > 1.0e-6) {
                inkPoints_.append(annotationDragCurrentPage_);
            }
        }
        if (inkPoints_.size() >= 2) {
            qreal left = inkPoints_.first().x();
            qreal right = left;
            qreal bottom = inkPoints_.first().y();
            qreal top = bottom;
            for (const QPointF &point : inkPoints_) {
                left = std::min(left, point.x());
                right = std::max(right, point.x());
                bottom = std::min(bottom, point.y());
                top = std::max(top, point.y());
            }
            const qreal padding = kInkBorderWidth / 2.0;
            offlinepdf::protocol::Annotation annotation;
            annotation.pageIndex = currentPage_;
            annotation.type = offlinepdf::protocol::AnnotationType::Ink;
            annotation.rect = {left - padding, bottom - padding, right + padding,
                               top + padding};
            annotation.color =
                protocolColor(annotationColor(AnnotationTool::Ink));
            annotation.borderWidth = kInkBorderWidth;
            QList<offlinepdf::protocol::AnnotationPoint> stroke;
            stroke.reserve(inkPoints_.size());
            for (const QPointF &point : inkPoints_) {
                stroke.append(offlinepdf::protocol::AnnotationPoint{point.x(), point.y()});
            }
            annotation.strokes.append(std::move(stroke));
            emit annotationRequested(annotation);
        }
    } else if (annotationTool_ == AnnotationTool::Highlight
               || annotationTool_ == AnnotationTool::Underline) {
        const qreal dx = position.x() - annotationDragStartViewport_.x();
        const qreal dy = position.y() - annotationDragStartViewport_.y();
        if (std::hypot(dx, dy) >= kMinimumAnnotationDragPixels) {
            offlinepdf::protocol::AnnotationRect rect;
            rect.left = std::min(annotationDragStartPage_.x(),
                                 annotationDragCurrentPage_.x());
            rect.right = std::max(annotationDragStartPage_.x(),
                                  annotationDragCurrentPage_.x());
            rect.bottom = std::min(annotationDragStartPage_.y(),
                                   annotationDragCurrentPage_.y());
            rect.top = std::max(annotationDragStartPage_.y(),
                                annotationDragCurrentPage_.y());
            if (rect.right - rect.left > 1.0e-4 && rect.top - rect.bottom > 1.0e-4) {
                offlinepdf::protocol::Annotation annotation;
                annotation.pageIndex = currentPage_;
                annotation.type =
                    annotationTool_ == AnnotationTool::Highlight
                    ? offlinepdf::protocol::AnnotationType::Highlight
                    : offlinepdf::protocol::AnnotationType::Underline;
                annotation.rect = rect;
                annotation.color = protocolColor(annotationColor(annotationTool_));
                annotation.borderWidth = 1.0;
                emit annotationRequested(annotation);
            }
        }
    }

    resetAnnotationInteraction();
    viewport()->update();
}

bool PageView::viewportToPagePoint(const QPointF &viewportPosition, bool clampToPage,
                                   QPointF *pagePoint) const
{
    if (pagePoint == nullptr) {
        return false;
    }
    const QRectF pageRect = pageRectInViewport();
    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (pageRect.isEmpty() || !(page.width > 0.0) || !(page.height > 0.0)) {
        return false;
    }

    qreal fx = (viewportPosition.x() - pageRect.left()) / pageRect.width();
    qreal fy = (viewportPosition.y() - pageRect.top()) / pageRect.height();
    if (!clampToPage) {
        if (fx < 0.0 || fx > 1.0 || fy < 0.0 || fy > 1.0) {
            return false;
        }
    }
    fx = std::clamp(fx, 0.0, 1.0);
    fy = std::clamp(fy, 0.0, 1.0);
    *pagePoint = QPointF(fx * page.width, (1.0 - fy) * page.height);
    return true;
}

QPointF PageView::pagePointToViewport(const QPointF &pagePoint) const
{
    const QRectF pageRect = pageRectInViewport();
    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (pageRect.isEmpty() || !(page.width > 0.0) || !(page.height > 0.0)) {
        return {};
    }
    const qreal fx = pagePoint.x() / page.width;
    const qreal fy = 1.0 - pagePoint.y() / page.height;
    return QPointF(pageRect.left() + fx * pageRect.width(),
                   pageRect.top() + fy * pageRect.height());
}

void PageView::resetAnnotationInteraction()
{
    annotationDragActive_ = false;
    annotationDragStartViewport_ = {};
    annotationDragStartPage_ = {};
    annotationDragCurrentPage_ = {};
    inkPoints_.clear();
}

void PageView::updateLayout(bool resetScroll)
{
    if (layoutUpdating_) {
        return;
    }

    layoutUpdating_ = true;
    resizePending_ = false;
    pagePixelSize_ = pagePixelSizeForZoom(zoomPercent_);
    if (resetScroll) {
        horizontalScrollBar()->setValue(0);
        verticalScrollBar()->setValue(0);
    }
    updateScrollBars();
    layoutUpdating_ = false;

    viewport()->update();
    updateVisibleTiles();

    if (resizePending_) {
        resizePending_ = false;
        QTimer::singleShot(0, this, [this]() {
            if (hasDocument()) {
                handleViewportResize();
            }
        });
    }
}

void PageView::updateScrollBars()
{
    if (!hasDocument() || pagePixelSize_.isEmpty()) {
        horizontalScrollBar()->setRange(0, 0);
        verticalScrollBar()->setRange(0, 0);
        return;
    }

    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const int contentWidth =
        static_cast<int>(std::ceil(pagePixelSize_.width() / dpr)) + 2 * kPageMargin;
    const int contentHeight =
        static_cast<int>(std::ceil(pagePixelSize_.height() / dpr)) + 2 * kPageMargin;

    horizontalScrollBar()->setRange(
        0, std::max(0, contentWidth - viewport()->width()));
    horizontalScrollBar()->setPageStep(std::max(1, viewport()->width()));
    horizontalScrollBar()->setSingleStep(32);
    verticalScrollBar()->setRange(0, std::max(0, contentHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(std::max(1, viewport()->height()));
    verticalScrollBar()->setSingleStep(32);
}

void PageView::updateVisibleTiles()
{
    QList<PendingTile> visibleTiles;
    QList<PendingTile> prefetchTiles;
    bool missingVisibleTile = false;

    if (hasDocument() && !pagePixelSize_.isEmpty()) {
        const QRectF visibleDevice = visiblePageDeviceRect();
        if (!visibleDevice.isEmpty()) {
            const int pageWidth = pagePixelSize_.width();
            const int pageHeight = pagePixelSize_.height();
            const int left = std::clamp(static_cast<int>(std::floor(visibleDevice.left())), 0,
                                        pageWidth - 1);
            const int top = std::clamp(static_cast<int>(std::floor(visibleDevice.top())), 0,
                                       pageHeight - 1);
            const int right =
                std::clamp(static_cast<int>(std::ceil(visibleDevice.right())) - 1, 0,
                           pageWidth - 1);
            const int bottom =
                std::clamp(static_cast<int>(std::ceil(visibleDevice.bottom())) - 1, 0,
                           pageHeight - 1);
            const QRect visibleRect(left, top, right - left + 1, bottom - top + 1);
            const QPointF center = visibleDevice.center();

            for (int y = 0; y < pageHeight; y += kTileSize) {
                for (int x = 0; x < pageWidth; x += kTileSize) {
                    const int width = std::min(kTileSize, pageWidth - x);
                    const int height = std::min(kTileSize, pageHeight - y);
                    const TileKey key = makeTileKey(x, y, width, height);
                    const QRect tileRect(x, y, width, height);
                    const bool visible = tileRect.intersects(visibleRect);
                    const bool cached = cache_.contains(key);
                    const bool failed = failedKeys_.contains(key);

                    if (visible && !cached && !failed) {
                        missingVisibleTile = true;
                    }
                    if (cached || failed || inFlightKeys_.contains(key)) {
                        continue;
                    }

                    const double dx = tileRect.center().x() - center.x();
                    const double dy = tileRect.center().y() - center.y();
                    const double distance = dx * dx + dy * dy;
                    if (visible) {
                        visibleTiles.append(PendingTile{key, distance});
                    } else if (tileRect.adjusted(-kTileSize, -kTileSize, kTileSize, kTileSize)
                                   .intersects(visibleRect)) {
                        prefetchTiles.append(
                            PendingTile{key, 1.0e12 + distance});
                    }
                }
            }
        }
    }

    const auto byPriority = [](const PendingTile &a, const PendingTile &b) {
        if (a.priority != b.priority) {
            return a.priority < b.priority;
        }
        if (a.key.y != b.key.y) {
            return a.key.y < b.key.y;
        }
        return a.key.x < b.key.x;
    };
    std::sort(visibleTiles.begin(), visibleTiles.end(), byPriority);
    std::sort(prefetchTiles.begin(), prefetchTiles.end(), byPriority);

    pendingTiles_ = std::move(visibleTiles);
    const qsizetype prefetchCount = std::min<qsizetype>(prefetchTiles.size(), kMaxPrefetchTiles);
    for (qsizetype index = 0; index < prefetchCount; ++index) {
        pendingTiles_.append(prefetchTiles.at(index));
    }
    updateRenderStatus(missingVisibleTile);
}

void PageView::requestNextTile()
{
    if (!inFlightTiles_.isEmpty() || !hasDocument() || !workerClient_) {
        return;
    }

    while (!pendingTiles_.isEmpty()) {
        PendingTile pending = pendingTiles_.takeFirst();
        const TileKey &key = pending.key;
        if (!keyMatchesCurrentView(key) || cache_.contains(key)
            || failedKeys_.contains(key) || inFlightKeys_.contains(key)) {
            continue;
        }

        const offlinepdf::protocol::RenderTileRequest request{
            key.pageIndex,     key.pagePixelWidth, key.pagePixelHeight,
            key.x,             key.y,              key.width,
            key.height,
        };
        const quint64 requestId = workerClient_->renderTile(request);
        if (requestId == 0) {
            failedKeys_.insert(key);
            emit renderFailed(key.pageIndex, QStringLiteral("worker_unavailable"),
                              QStringLiteral("Could not start rendering the page."));
            updateVisibleTiles();
            return;
        }

        inFlightTiles_.insert(requestId, key);
        inFlightKeys_.insert(key);
        return;
    }
}

void PageView::updateRenderStatus(bool missingVisibleTile)
{
    if (rendering_ == missingVisibleTile) {
        return;
    }
    rendering_ = missingVisibleTile;
    emit renderStateChanged(rendering_);
}

void PageView::handleScrollPositionChanged()
{
    if (layoutUpdating_) {
        return;
    }
    updateVisibleTiles();
    viewport()->update();
    requestNextTile();
}

offlinepdf::protocol::PageSize PageView::currentPageSize() const
{
    if (currentPage_ < 0 || currentPage_ >= metadata_.pages.size()) {
        return {};
    }
    return metadata_.pages.at(currentPage_);
}

QSize PageView::pagePixelSizeForZoom(qreal percent) const
{
    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (!(page.width > 0.0) || !(page.height > 0.0)) {
        return {};
    }

    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const double scale = (percent / 100.0) * kBasePixelsPerPoint * dpr;
    const double rawWidth = page.width * scale;
    const double rawHeight = page.height * scale;
    if (!std::isfinite(rawWidth) || !std::isfinite(rawHeight) || rawWidth <= 0.0
        || rawHeight <= 0.0) {
        return {};
    }

    const auto clampDimension = [](double raw) {
        if (raw >= static_cast<double>(offlinepdf::protocol::kMaxTileCanvasDimension)) {
            return offlinepdf::protocol::kMaxTileCanvasDimension;
        }
        return std::clamp(static_cast<int>(std::llround(raw)), 1,
                          offlinepdf::protocol::kMaxTileCanvasDimension);
    };
    int width = clampDimension(rawWidth);
    int height = clampDimension(rawHeight);
    while (static_cast<qint64>(width) * height
           > offlinepdf::protocol::kMaxTileCanvasPixels) {
        if (width >= height && width > 1) {
            --width;
        } else if (height > 1) {
            --height;
        } else {
            break;
        }
    }
    return QSize(width, height);
}

qreal PageView::maximumZoomPercent() const
{
    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (!(page.width > 0.0) || !(page.height > 0.0)) {
        return kMinZoomPercent;
    }

    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const double baseWidth = page.width * kBasePixelsPerPoint * dpr;
    const double baseHeight = page.height * kBasePixelsPerPoint * dpr;
    if (!std::isfinite(baseWidth) || !std::isfinite(baseHeight) || baseWidth <= 0.0
        || baseHeight <= 0.0) {
        return 0.001;
    }

    const double byDimension =
        std::min(static_cast<double>(offlinepdf::protocol::kMaxTileCanvasDimension) / baseWidth,
                 static_cast<double>(offlinepdf::protocol::kMaxTileCanvasDimension) / baseHeight)
        * 100.0;
    const double canvasPixels = baseWidth * baseHeight;
    const double byPixels = std::isfinite(canvasPixels) && canvasPixels > 0.0
        ? std::sqrt(static_cast<double>(offlinepdf::protocol::kMaxTileCanvasPixels)
                    / canvasPixels)
            * 100.0
        : 0.001;
    const double maximum =
        std::min({static_cast<double>(kMaxZoomPercent), byDimension, byPixels});
    return std::isfinite(maximum) && maximum > 0.0 ? maximum : 0.001;
}

qreal PageView::minimumZoomPercent() const
{
    return std::min(kMinZoomPercent, maximumZoomPercent());
}

qreal PageView::computedZoomForMode(ZoomMode mode) const
{
    if (mode == ZoomMode::Custom) {
        return clampedZoom(zoomPercent_);
    }

    const offlinepdf::protocol::PageSize page = currentPageSize();
    if (!(page.width > 0.0) || !(page.height > 0.0)) {
        return 100.0;
    }

    QSize available = viewport()->size();
    if (available.width() < 64 || available.height() < 64) {
        available = QSize(640, 480);
    }
    const double availableWidth = std::max(1, available.width() - 2 * kPageMargin);
    const double availableHeight = std::max(1, available.height() - 2 * kPageMargin);
    const double baseWidth = page.width * kBasePixelsPerPoint;
    const double baseHeight = page.height * kBasePixelsPerPoint;
    if (!(baseWidth > 0.0) || !(baseHeight > 0.0)) {
        return clampedZoom(100.0);
    }

    const double widthPercent = availableWidth / baseWidth * 100.0;
    const double heightPercent = availableHeight / baseHeight * 100.0;
    const double desired = mode == ZoomMode::FitWidth
        ? widthPercent
        : std::min(widthPercent, heightPercent);
    return clampedZoom(desired);
}

qreal PageView::clampedZoom(qreal percent) const
{
    const qreal maximum = maximumZoomPercent();
    const qreal minimum = std::min(kMinZoomPercent, maximum);
    if (!std::isfinite(percent)) {
        percent = 100.0;
    }
    return std::clamp(percent, minimum, maximum);
}

bool PageView::recomputeZoomForMode()
{
    const qreal updated = computedZoomForMode(zoomMode_);
    if (std::abs(updated - zoomPercent_) < 0.0001) {
        return false;
    }
    zoomPercent_ = updated;
    emit zoomChanged(qRound(zoomPercent_));
    return true;
}

void PageView::setCustomZoom(qreal percent)
{
    zoomMode_ = ZoomMode::Custom;
    const qreal updated = clampedZoom(percent);
    const bool changed = std::abs(updated - zoomPercent_) >= 0.0001;
    if (!changed) {
        return;
    }
    zoomPercent_ = updated;
    emit zoomChanged(qRound(zoomPercent_));
    layoutAfterViewChange(false);
}

void PageView::layoutAfterViewChange(bool resetScroll)
{
    failedKeys_.clear();
    discardInFlightTiles();
    updateLayout(resetScroll);
    requestNextTile();
}

TileKey PageView::makeTileKey(int x, int y, int width, int height) const
{
    TileKey key;
    key.documentGeneration = documentGeneration_;
    key.pageIndex = currentPage_;
    key.rotation = 0;
    key.pagePixelWidth = pagePixelSize_.width();
    key.pagePixelHeight = pagePixelSize_.height();
    key.x = x;
    key.y = y;
    key.width = width;
    key.height = height;
    return key;
}

QRectF PageView::pageRectInViewport() const
{
    if (!hasDocument() || pagePixelSize_.isEmpty()) {
        return {};
    }

    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const qreal logicalWidth = pagePixelSize_.width() / dpr;
    const qreal logicalHeight = pagePixelSize_.height() / dpr;
    const QRect viewportRect = viewport()->rect();
    const qreal contentWidth = std::ceil(logicalWidth) + 2 * kPageMargin;
    const qreal contentHeight = std::ceil(logicalHeight) + 2 * kPageMargin;

    const qreal x = contentWidth <= viewportRect.width()
        ? (viewportRect.width() - logicalWidth) / 2.0
        : kPageMargin - horizontalScrollBar()->value();
    const qreal y = contentHeight <= viewportRect.height()
        ? (viewportRect.height() - logicalHeight) / 2.0
        : kPageMargin - verticalScrollBar()->value();
    return QRectF(x, y, logicalWidth, logicalHeight);
}

QRectF PageView::visiblePageDeviceRect() const
{
    const QRectF pageRect = pageRectInViewport();
    if (pageRect.isEmpty()) {
        return {};
    }

    const QRectF visible = QRectF(viewport()->rect()).intersected(pageRect);
    if (visible.isEmpty()) {
        return {};
    }

    const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const QRectF local = visible.translated(-pageRect.topLeft());
    return QRectF(local.left() * dpr, local.top() * dpr, local.width() * dpr,
                  local.height() * dpr);
}

bool PageView::keyMatchesCurrentView(const TileKey &key) const
{
    return hasDocument() && key.documentGeneration == documentGeneration_
        && key.pageIndex == currentPage_ && key.pagePixelWidth == pagePixelSize_.width()
        && key.pagePixelHeight == pagePixelSize_.height();
}

bool PageView::responseMatchesKey(const TileKey &key,
                                  const offlinepdf::protocol::RenderedTile &tile) const
{
    if (tile.pageIndex != key.pageIndex || tile.pageWidth != key.pagePixelWidth
        || tile.pageHeight != key.pagePixelHeight || tile.x != key.x || tile.y != key.y
        || tile.width != key.width || tile.height != key.height
        || tile.format != offlinepdf::protocol::PixelFormat::Bgra8888 || tile.stride <= 0
        || tile.stride < tile.width * 4
        || tile.pixels.size() != static_cast<qsizetype>(tile.stride) * tile.height) {
        return false;
    }
    return true;
}

bool PageView::takeInFlightTile(quint64 requestId, TileKey &key)
{
    auto it = inFlightTiles_.find(requestId);
    if (it == inFlightTiles_.end()) {
        return false;
    }
    key = it.value();
    inFlightTiles_.erase(it);
    inFlightKeys_.remove(key);
    return true;
}

void PageView::discardInFlightTiles()
{
    inFlightTiles_.clear();
    inFlightKeys_.clear();
}
