#include "ui/MainWindow.h"

#include "pdf/WorkerClient.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

QIcon themedIcon(const QString &name)
{
    return QIcon::fromTheme(name);
}

QIcon themedIcon(const QString &name, QStyle::StandardPixmap fallback, const QWidget *widget)
{
    const QIcon icon = QIcon::fromTheme(name);
    return icon.isNull() ? widget->style()->standardIcon(fallback) : icon;
}

QString pageCountText(int pageCount)
{
    return pageCount == 1 ? MainWindow::tr("1 page") : MainWindow::tr("%1 pages").arg(pageCount);
}

QString formatDimension(double value)
{
    return QString::number(value, 'g', 6);
}

QString documentErrorMessage(const QString &code, const QString &fallback)
{
    if (code == QStringLiteral("file_not_found")) {
        return MainWindow::tr("The file does not exist.");
    }
    if (code == QStringLiteral("file_unreadable")) {
        return MainWindow::tr("The file could not be opened. Check its permissions.");
    }
    if (code == QStringLiteral("invalid_file")) {
        return MainWindow::tr("The file is not a valid PDF document or is damaged.");
    }
    if (code == QStringLiteral("corrupted_document")) {
        return MainWindow::tr("The PDF document is damaged or contains invalid page data.");
    }
    if (code == QStringLiteral("password_required")) {
        return MainWindow::tr("This PDF is password-protected and requires a password.");
    }
    if (code == QStringLiteral("unsupported_security")) {
        return MainWindow::tr("This PDF uses an unsupported security scheme.");
    }
    return fallback.isEmpty() ? MainWindow::tr("The document could not be opened.") : fallback;
}

QString renderErrorMessage(const QString &code, const QString &fallback)
{
    if (code == QStringLiteral("no_document_open")) {
        return MainWindow::tr("No document is open.");
    }
    if (code == QStringLiteral("invalid_page")) {
        return MainWindow::tr("The requested page is not available.");
    }
    if (code == QStringLiteral("resource_limit")) {
        return MainWindow::tr("The page is too large to render safely.");
    }
    if (code == QStringLiteral("render_failed")) {
        return MainWindow::tr("The page could not be rendered.");
    }
    return fallback.isEmpty() ? MainWindow::tr("The page could not be rendered.") : fallback;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : MainWindow(QString(), parent)
{
}

MainWindow::MainWindow(const QString &workerProgram, QWidget *parent)
    : QMainWindow(parent)
{
    setObjectName(QStringLiteral("mainWindow"));
    setWindowTitle(tr("PDForge"));
    resize(1100, 760);
    setMinimumSize(640, 480);

    workerClient_ = new WorkerClient(workerProgram, this);

    createActions();
    createMenus();
    createToolBar();
    createCentralWidget();
    createStatusArea();

    connect(workerClient_, &WorkerClient::ready, this, [this]() {
        if (!pendingOpenPath_.isEmpty()) {
            continueOpening();
        }
    });
    connect(workerClient_, &WorkerClient::documentOpened, this, &MainWindow::handleDocumentOpened);
    connect(workerClient_, &WorkerClient::documentClosed, this, &MainWindow::handleDocumentClosed);
    connect(workerClient_, &WorkerClient::documentError, this, &MainWindow::handleDocumentError);
    connect(workerClient_, &WorkerClient::pageRendered, this, &MainWindow::handlePageRendered);
    connect(workerClient_, &WorkerClient::renderError, this, &MainWindow::handleRenderError);
    connect(workerClient_, &WorkerClient::errorOccurred, this, &MainWindow::handleWorkerError);
    connect(workerClient_, &WorkerClient::stopped, this, [this]() {
        if (documentOpen_ || openRequestId_ != 0 || closeRequestId_ != 0
            || renderRequestId_ != 0 || !pendingOpenPath_.isEmpty()) {
            handleWorkerError(tr("The document worker stopped unexpectedly."));
        }
    });
}

void MainWindow::createActions()
{
    openAction_ = new QAction(
        themedIcon(QStringLiteral("document-open"), QStyle::SP_DialogOpenButton, this),
        tr("&Open..."),
        this);
    openAction_->setObjectName(QStringLiteral("actionOpen"));
    openAction_->setShortcut(QKeySequence::Open);
    openAction_->setStatusTip(tr("Open a PDF document"));
    connect(openAction_, &QAction::triggered, this, &MainWindow::chooseDocument);

    closeAction_ = new QAction(tr("&Close Document"), this);
    closeAction_->setObjectName(QStringLiteral("actionClose"));
    closeAction_->setShortcut(QKeySequence::Close);
    closeAction_->setStatusTip(tr("Close the current PDF document"));
    closeAction_->setEnabled(false);
    connect(closeAction_, &QAction::triggered, this, &MainWindow::closeDocument);

    quitAction_ = new QAction(tr("&Quit"), this);
    quitAction_->setObjectName(QStringLiteral("actionQuit"));
    quitAction_->setShortcut(QKeySequence::Quit);
    quitAction_->setStatusTip(tr("Close the application"));
    connect(quitAction_, &QAction::triggered, qApp, &QApplication::quit);

    previousPageAction_ = new QAction(
        themedIcon(QStringLiteral("go-previous"), QStyle::SP_ArrowLeft, this),
        tr("Previous Page"),
        this);
    previousPageAction_->setObjectName(QStringLiteral("actionPreviousPage"));
    previousPageAction_->setShortcut(QKeySequence(Qt::Key_PageUp));
    previousPageAction_->setEnabled(false);

    nextPageAction_ = new QAction(
        themedIcon(QStringLiteral("go-next"), QStyle::SP_ArrowRight, this),
        tr("Next Page"),
        this);
    nextPageAction_->setObjectName(QStringLiteral("actionNextPage"));
    nextPageAction_->setShortcut(QKeySequence(Qt::Key_PageDown));
    nextPageAction_->setEnabled(false);

    zoomInAction_ = new QAction(themedIcon(QStringLiteral("zoom-in")), tr("Zoom In"), this);
    zoomInAction_->setObjectName(QStringLiteral("actionZoomIn"));
    zoomInAction_->setShortcut(QKeySequence::ZoomIn);
    zoomInAction_->setEnabled(false);

    zoomOutAction_ = new QAction(themedIcon(QStringLiteral("zoom-out")), tr("Zoom Out"), this);
    zoomOutAction_->setObjectName(QStringLiteral("actionZoomOut"));
    zoomOutAction_->setShortcut(QKeySequence::ZoomOut);
    zoomOutAction_->setEnabled(false);

    fitPageAction_ = new QAction(tr("Fit Page"), this);
    fitPageAction_->setObjectName(QStringLiteral("actionFitPage"));
    fitPageAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    fitPageAction_->setEnabled(false);

    fitWidthAction_ = new QAction(tr("Fit Width"), this);
    fitWidthAction_->setObjectName(QStringLiteral("actionFitWidth"));
    fitWidthAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    fitWidthAction_->setEnabled(false);

    aboutAction_ = new QAction(tr("&About PDForge"), this);
    aboutAction_->setObjectName(QStringLiteral("actionAbout"));
    connect(aboutAction_, &QAction::triggered, this, &MainWindow::showAboutDialog);
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("fileMenu"));
    fileMenu->addAction(openAction_);
    fileMenu->addAction(closeAction_);
    fileMenu->addSeparator();
    fileMenu->addAction(quitAction_);

    QMenu *viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setObjectName(QStringLiteral("viewMenu"));
    viewMenu->addAction(previousPageAction_);
    viewMenu->addAction(nextPageAction_);
    viewMenu->addSeparator();
    viewMenu->addAction(zoomInAction_);
    viewMenu->addAction(zoomOutAction_);
    viewMenu->addSeparator();
    viewMenu->addAction(fitPageAction_);
    viewMenu->addAction(fitWidthAction_);

    QMenu *helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->setObjectName(QStringLiteral("helpMenu"));
    helpMenu->addAction(aboutAction_);
}

void MainWindow::createToolBar()
{
    QToolBar *toolBar = addToolBar(tr("Main Toolbar"));
    toolBar->setObjectName(QStringLiteral("mainToolBar"));
    toolBar->setMovable(false);
    toolBar->setFloatable(false);
    toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    toolBar->addAction(openAction_);
    toolBar->addSeparator();
    toolBar->addAction(previousPageAction_);
    toolBar->addAction(nextPageAction_);
    toolBar->addSeparator();
    toolBar->addAction(zoomOutAction_);
    toolBar->addAction(zoomInAction_);
    toolBar->addAction(fitWidthAction_);
}

void MainWindow::createCentralWidget()
{
    auto *documentArea = new QWidget(this);
    documentArea->setObjectName(QStringLiteral("documentArea"));

    auto *areaLayout = new QVBoxLayout(documentArea);
    areaLayout->setContentsMargins(16, 12, 16, 16);
    areaLayout->setSpacing(8);

    errorLabel_ = new QLabel(documentArea);
    errorLabel_->setObjectName(QStringLiteral("documentErrorLabel"));
    errorLabel_->setAlignment(Qt::AlignCenter);
    errorLabel_->setWordWrap(true);
    errorLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    errorLabel_->hide();
    areaLayout->addWidget(errorLabel_);

    contentStack_ = new QStackedWidget(documentArea);
    contentStack_->setObjectName(QStringLiteral("documentStack"));
    areaLayout->addWidget(contentStack_, 1);

    auto *emptyPage = new QWidget(contentStack_);
    emptyPage->setObjectName(QStringLiteral("emptyStatePage"));
    auto *emptyPageLayout = new QVBoxLayout(emptyPage);
    emptyPageLayout->setContentsMargins(0, 0, 0, 0);

    emptyState_ = new QWidget(emptyPage);
    emptyState_->setObjectName(QStringLiteral("emptyState"));
    emptyState_->setMaximumWidth(420);

    auto *emptyLayout = new QVBoxLayout(emptyState_);
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    emptyLayout->setSpacing(10);
    emptyLayout->setAlignment(Qt::AlignCenter);

    auto *iconLabel = new QLabel(emptyState_);
    iconLabel->setObjectName(QStringLiteral("emptyStateIcon"));
    iconLabel->setAlignment(Qt::AlignCenter);
    iconLabel->setPixmap(style()->standardIcon(QStyle::SP_FileIcon).pixmap(QSize(56, 56)));

    auto *titleLabel = new QLabel(tr("No document open"), emptyState_);
    titleLabel->setObjectName(QStringLiteral("emptyStateTitle"));
    titleLabel->setAlignment(Qt::AlignCenter);
    QFont titleFont = titleLabel->font();
    if (titleFont.pointSizeF() > 0.0) {
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.5);
    }
    titleFont.setWeight(QFont::DemiBold);
    titleLabel->setFont(titleFont);

    auto *descriptionLabel =
        new QLabel(tr("Open a PDF file to begin reading."), emptyState_);
    descriptionLabel->setObjectName(QStringLiteral("emptyStateDescription"));
    descriptionLabel->setAlignment(Qt::AlignCenter);
    descriptionLabel->setWordWrap(true);

    emptyLayout->addWidget(iconLabel);
    emptyLayout->addWidget(titleLabel);
    emptyLayout->addWidget(descriptionLabel);

    emptyPageLayout->addStretch(1);
    emptyPageLayout->addWidget(emptyState_, 0, Qt::AlignHCenter);
    emptyPageLayout->addStretch(1);
    contentStack_->addWidget(emptyPage);

    pageDisplayArea_ = new QWidget(contentStack_);
    pageDisplayArea_->setObjectName(QStringLiteral("pageDisplayArea"));
    auto *pageLayout = new QVBoxLayout(pageDisplayArea_);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(8);

    documentInfo_ = new QWidget(pageDisplayArea_);
    documentInfo_->setObjectName(QStringLiteral("documentInfo"));
    auto *infoLayout = new QVBoxLayout(documentInfo_);
    infoLayout->setContentsMargins(4, 0, 4, 0);
    infoLayout->setSpacing(2);
    infoLayout->setAlignment(Qt::AlignCenter);

    documentNameLabel_ = new QLabel(documentInfo_);
    documentNameLabel_->setObjectName(QStringLiteral("documentNameLabel"));
    documentNameLabel_->setAlignment(Qt::AlignCenter);
    documentNameLabel_->setWordWrap(true);
    QFont nameFont = documentNameLabel_->font();
    if (nameFont.pointSizeF() > 0.0) {
        nameFont.setPointSizeF(nameFont.pointSizeF() * 1.35);
    }
    nameFont.setWeight(QFont::DemiBold);
    documentNameLabel_->setFont(nameFont);

    documentMetadataLabel_ = new QLabel(documentInfo_);
    documentMetadataLabel_->setObjectName(QStringLiteral("documentMetadataLabel"));
    documentMetadataLabel_->setAlignment(Qt::AlignCenter);
    documentMetadataLabel_->setWordWrap(true);

    infoLayout->addWidget(documentNameLabel_);
    infoLayout->addWidget(documentMetadataLabel_);
    pageLayout->addWidget(documentInfo_);

    renderStatusLabel_ = new QLabel(pageDisplayArea_);
    renderStatusLabel_->setObjectName(QStringLiteral("renderStatusLabel"));
    renderStatusLabel_->setAlignment(Qt::AlignCenter);
    renderStatusLabel_->hide();
    pageLayout->addWidget(renderStatusLabel_);

    pageScrollArea_ = new QScrollArea(pageDisplayArea_);
    pageScrollArea_->setObjectName(QStringLiteral("pageScrollArea"));
    pageScrollArea_->setFrameShape(QFrame::NoFrame);
    pageScrollArea_->setWidgetResizable(true);
    pageScrollArea_->setAlignment(Qt::AlignCenter);

    pageImageLabel_ = new QLabel(pageScrollArea_);
    pageImageLabel_->setObjectName(QStringLiteral("pageImageLabel"));
    pageImageLabel_->setAlignment(Qt::AlignCenter);
    pageImageLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    pageImageLabel_->hide();
    pageScrollArea_->setWidget(pageImageLabel_);
    pageLayout->addWidget(pageScrollArea_, 1);

    contentStack_->addWidget(pageDisplayArea_);
    contentStack_->setCurrentIndex(0);

    setCentralWidget(documentArea);
}

void MainWindow::createStatusArea()
{
    documentStatusLabel_ = new QLabel(tr("No document open"), this);
    documentStatusLabel_->setObjectName(QStringLiteral("documentStatusLabel"));
    statusBar()->addWidget(documentStatusLabel_, 1);
}

void MainWindow::chooseDocument()
{
    if (busy_) {
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Open PDF"),
        QString(),
        tr("PDF documents (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        openDocument(path);
    }
}

void MainWindow::openDocument(const QString &path)
{
    if (path.isEmpty() || busy_) {
        return;
    }

    hideError();
    pendingOpenPath_ = path;

    if (!workerClient_->isReady()) {
        setBusy(true);
        documentStatusLabel_->setText(tr("Starting worker..."));
        if (!workerClient_->start()) {
            pendingOpenPath_.clear();
            setBusy(false);
            updateDocumentUi();
            showError(tr("Could not start the document worker."));
        }
        return;
    }

    continueOpening();
}

void MainWindow::continueOpening()
{
    if (pendingOpenPath_.isEmpty()) {
        return;
    }

    if (documentOpen_) {
        clearRenderedPage();
        setBusy(true);
        documentStatusLabel_->setText(tr("Closing current document..."));
        closeRequestId_ = workerClient_->closeDocument();
        if (closeRequestId_ == 0) {
            pendingOpenPath_.clear();
            setBusy(false);
        }
        return;
    }

    startOpenRequest(pendingOpenPath_);
}

void MainWindow::startOpenRequest(const QString &path)
{
    setBusy(true);
    openRequestId_ = workerClient_->openDocument(path);
    if (openRequestId_ == 0) {
        pendingOpenPath_.clear();
        setBusy(false);
        updateDocumentUi();
        return;
    }

    documentStatusLabel_->setText(
        tr("Opening %1...").arg(QFileInfo(path).fileName()));
}

void MainWindow::handleDocumentOpened(
    quint64 requestId, const offlinepdf::protocol::DocumentMetadata &metadata)
{
    if (requestId != openRequestId_) {
        return;
    }

    openRequestId_ = 0;
    currentDocumentPath_ = pendingOpenPath_;
    pendingOpenPath_.clear();
    documentMetadata_ = metadata;
    documentOpen_ = true;
    clearRenderedPage();
    setBusy(false);
    hideError();
    updateDocumentUi();
    startPageRender();
}

void MainWindow::handleDocumentClosed(quint64 requestId)
{
    if (requestId != closeRequestId_) {
        return;
    }

    closeRequestId_ = 0;
    documentOpen_ = false;
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    updateDocumentUi();

    if (!pendingOpenPath_.isEmpty()) {
        continueOpening();
    } else {
        setBusy(false);
    }
}

void MainWindow::handleDocumentError(quint64 requestId, const QString &code,
                                     const QString &message)
{
    const bool openFailed = requestId == openRequestId_;
    const bool closeFailed = requestId == closeRequestId_;
    if (!openFailed && !closeFailed) {
        return;
    }

    QString failedPath;
    if (openFailed) {
        failedPath = pendingOpenPath_;
        openRequestId_ = 0;
    } else {
        closeRequestId_ = 0;
    }
    pendingOpenPath_.clear();
    documentOpen_ = false;
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    setBusy(false);
    updateDocumentUi();

    const QString reason = documentErrorMessage(code, message);
    if (openFailed) {
        const QFileInfo info(failedPath);
        const QString name = info.fileName().isEmpty() ? failedPath : info.fileName();
        showError(tr("Could not open \"%1\": %2").arg(name, reason));
    } else {
        showError(tr("Could not close the document: %1").arg(reason));
    }
}

void MainWindow::handlePageRendered(
    quint64 requestId, const offlinepdf::protocol::RenderedImage &image)
{
    if (requestId != renderRequestId_) {
        return;
    }
    renderRequestId_ = 0;
    if (!documentOpen_) {
        return;
    }

    const qint64 expectedBytes = static_cast<qint64>(image.stride) * image.height;
    if (image.pageIndex != 0 || image.width <= 0 || image.height <= 0 || image.stride <= 0
        || expectedBytes <= 0 || image.pixels.size() != expectedBytes) {
        showRenderFailure(tr("The worker returned an invalid page image."));
        return;
    }

    auto *buffer = new QByteArray(image.pixels);
    QImage rendered(
        reinterpret_cast<uchar *>(const_cast<char *>(buffer->constData())),
        image.width,
        image.height,
        image.stride,
        QImage::Format_ARGB32,
        [](void *data) { delete static_cast<QByteArray *>(data); },
        buffer);
    if (rendered.isNull()) {
        showRenderFailure(tr("The rendered page image could not be decoded."));
        return;
    }

    rendered.setDevicePixelRatio(renderScale_);
    renderStatusLabel_->hide();
    pageImageLabel_->setPixmap(QPixmap::fromImage(rendered));
    pageImageLabel_->show();
    hideError();
}

void MainWindow::handleRenderError(quint64 requestId, const QString &code, const QString &message)
{
    if (requestId != renderRequestId_) {
        return;
    }
    renderRequestId_ = 0;
    if (!documentOpen_) {
        return;
    }

    showRenderFailure(
        tr("Could not render page 1: %1").arg(renderErrorMessage(code, message)));
}

void MainWindow::handleWorkerError(const QString &message)
{
    openRequestId_ = 0;
    closeRequestId_ = 0;
    pendingOpenPath_.clear();
    documentOpen_ = false;
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    setBusy(false);
    updateDocumentUi();
    showError(message.isEmpty() ? tr("The document worker stopped unexpectedly.") : message);
}

void MainWindow::closeDocument()
{
    if (busy_ || !documentOpen_) {
        return;
    }

    hideError();
    clearRenderedPage();
    setBusy(true);
    documentStatusLabel_->setText(tr("Closing document..."));
    closeRequestId_ = workerClient_->closeDocument();
    if (closeRequestId_ == 0) {
        setBusy(false);
    }
}

void MainWindow::startPageRender()
{
    clearRenderedPage();
    if (!documentOpen_ || documentMetadata_.pageCount <= 0) {
        return;
    }

    renderStatusLabel_->setText(tr("Rendering page 1..."));
    renderStatusLabel_->show();
    renderScale_ = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const QSize bounds = renderBounds();
    renderRequestId_ = workerClient_->renderPage(0, bounds.width(), bounds.height());
    if (renderRequestId_ == 0) {
        renderRequestId_ = 0;
        showRenderFailure(tr("Could not start rendering page 1."));
    }
}

void MainWindow::clearRenderedPage()
{
    renderRequestId_ = 0;
    if (pageImageLabel_ != nullptr) {
        pageImageLabel_->clear();
        pageImageLabel_->hide();
    }
    if (renderStatusLabel_ != nullptr) {
        renderStatusLabel_->clear();
        renderStatusLabel_->hide();
    }
}

void MainWindow::showRenderFailure(const QString &message)
{
    if (pageImageLabel_ != nullptr) {
        pageImageLabel_->clear();
        pageImageLabel_->hide();
    }
    if (renderStatusLabel_ != nullptr) {
        renderStatusLabel_->setText(tr("Page 1 could not be rendered."));
        renderStatusLabel_->show();
    }
    showError(message);
}

QSize MainWindow::renderBounds() const
{
    QSize viewportSize = pageScrollArea_->viewport()->size();
    if (viewportSize.width() < 128 || viewportSize.height() < 128) {
        viewportSize = QSize(std::max(640, width() - 96), std::max(480, height() - 180));
    }

    const qreal scale = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
    const int deviceWidth =
        std::max(1, static_cast<int>(std::lround(viewportSize.width() * scale)));
    const int deviceHeight =
        std::max(1, static_cast<int>(std::lround(viewportSize.height() * scale)));
    int maxWidth = std::clamp(deviceWidth, 1,
                              offlinepdf::protocol::kMaxRenderDimension);
    int maxHeight = std::clamp(deviceHeight, 1,
                               offlinepdf::protocol::kMaxRenderDimension);
    const qint64 pixels = static_cast<qint64>(maxWidth) * maxHeight;
    if (pixels > offlinepdf::protocol::kMaxRenderPixels) {
        const double factor = std::sqrt(static_cast<double>(offlinepdf::protocol::kMaxRenderPixels)
                                        / static_cast<double>(pixels));
        maxWidth = std::max(1, static_cast<int>(std::floor(maxWidth * factor)));
        maxHeight = std::max(1, static_cast<int>(std::floor(maxHeight * factor)));
        while (static_cast<qint64>(maxWidth) * maxHeight
               > offlinepdf::protocol::kMaxRenderPixels) {
            if (maxWidth > 1) {
                --maxWidth;
            } else if (maxHeight > 1) {
                --maxHeight;
            } else {
                break;
            }
        }
    }
    return QSize(maxWidth, maxHeight);
}

void MainWindow::updateDocumentUi()
{
    if (!documentOpen_) {
        clearRenderedPage();
        contentStack_->setCurrentIndex(0);
        emptyState_->show();
        documentInfo_->hide();
        closeAction_->setEnabled(false);
        setWindowTitle(tr("PDForge"));
        documentStatusLabel_->setText(tr("No document open"));
        return;
    }

    const QFileInfo fileInfo(currentDocumentPath_);
    const QString displayName =
        fileInfo.fileName().isEmpty() ? currentDocumentPath_ : fileInfo.fileName();
    setWindowTitle(tr("%1 - PDForge").arg(displayName));
    documentNameLabel_->setText(displayName);

    QString metadataText = pageCountText(documentMetadata_.pageCount);
    if (!documentMetadata_.pages.isEmpty()) {
        const offlinepdf::protocol::PageSize &firstPage = documentMetadata_.pages.first();
        metadataText += tr(" - first page %1 x %2 pt")
                            .arg(formatDimension(firstPage.width),
                                 formatDimension(firstPage.height));
    }
    documentMetadataLabel_->setText(metadataText);
    documentStatusLabel_->setText(pageCountText(documentMetadata_.pageCount));
    contentStack_->setCurrentIndex(1);
    emptyState_->hide();
    documentInfo_->show();
    closeAction_->setEnabled(!busy_);
}

void MainWindow::setBusy(bool busy)
{
    busy_ = busy;
    openAction_->setEnabled(!busy_);
    closeAction_->setEnabled(documentOpen_ && !busy_);
}

void MainWindow::showError(const QString &message)
{
    errorLabel_->setText(message);
    errorLabel_->show();
}

void MainWindow::hideError()
{
    errorLabel_->clear();
    errorLabel_->hide();
}

void MainWindow::showAboutDialog()
{
    QMessageBox::about(
        this,
        tr("About PDForge"),
        tr("PDForge\nVersion %1\n\nA local PDF viewer and editor for Linux.\n\n"
           "Licensed under the Apache License, Version 2.0.")
            .arg(QCoreApplication::applicationVersion()));
}
