#include "ui/MainWindow.h"

#include "pdf/WorkerClient.h"
#include "ui/PageView.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>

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

QString annotationErrorMessage(const QString &code, const QString &fallback)
{
    if (code == QStringLiteral("no_document_open")) {
        return MainWindow::tr("No document is open.");
    }
    if (code == QStringLiteral("invalid_page")) {
        return MainWindow::tr("The requested page is not available.");
    }
    if (code == QStringLiteral("resource_limit")) {
        return MainWindow::tr("The annotation limit was reached.");
    }
    if (code == QStringLiteral("invalid_payload")) {
        return MainWindow::tr("The annotation is not valid.");
    }
    if (code == QStringLiteral("annotation_failed")) {
        return MainWindow::tr("PDFium could not add the annotation.");
    }
    return fallback.isEmpty() ? MainWindow::tr("The annotation could not be added.") : fallback;
}

QString saveErrorMessage(const QString &code, const QString &fallback)
{
    if (code == QStringLiteral("no_document_open")) {
        return MainWindow::tr("No document is open.");
    }
    if (code == QStringLiteral("destination_exists")) {
        return MainWindow::tr("The destination file already exists.");
    }
    if (code == QStringLiteral("same_as_source")) {
        return MainWindow::tr("Choose a different file to preserve the original PDF.");
    }
    if (code == QStringLiteral("source_changed")) {
        return MainWindow::tr("The open PDF changed on disk. Reopen it before saving.");
    }
    if (code == QStringLiteral("destination_changed")) {
        return MainWindow::tr("The destination file changed after it was selected.");
    }
    if (code == QStringLiteral("symlink_not_allowed")) {
        return MainWindow::tr("Symbolic links cannot be replaced.");
    }
    if (code == QStringLiteral("hard_link_not_allowed")) {
        return MainWindow::tr("The destination has multiple hard links and cannot be replaced.");
    }
    if (code == QStringLiteral("permission_denied")) {
        return MainWindow::tr("Permission was denied while saving.");
    }
    if (code == QStringLiteral("validation_failed")) {
        return MainWindow::tr("The saved PDF could not be validated.");
    }
    if (code == QStringLiteral("save_failed")) {
        return MainWindow::tr("The PDF could not be written.");
    }
    return fallback.isEmpty() ? MainWindow::tr("The document could not be saved.") : fallback;
}

offlinepdf::protocol::AnnotationColor textAnnotationColor()
{
    offlinepdf::protocol::AnnotationColor color;
    color.red = 255;
    color.green = 220;
    color.blue = 0;
    color.alpha = 255;
    return color;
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
    connect(workerClient_, &WorkerClient::errorOccurred, this, &MainWindow::handleWorkerError);
    connect(workerClient_, &WorkerClient::stopped, this, [this]() {
        if (documentOpen_ || openRequestId_ != 0 || closeRequestId_ != 0
            || !pendingOpenPath_.isEmpty() || (pageView_ && pageView_->isRendering())) {
            handleWorkerError(tr("The document worker stopped unexpectedly."));
        }
    });

    connect(pageView_, &PageView::pageChanged, this, [this](int) {
        if (!documentOpen_) {
            return;
        }
        pageRenderFailed_ = false;
        hideError();
        updateNavigationUi();
        updateRenderStateUi();
    });
    connect(pageView_, &PageView::zoomChanged, this, [this](int) {
        if (!documentOpen_) {
            return;
        }
        pageRenderFailed_ = false;
        hideError();
        updateZoomUi();
        updateRenderStateUi();
    });
    connect(pageView_, &PageView::renderStateChanged, this, [this](bool rendering) {
        if (rendering && documentOpen_) {
            pageRenderFailed_ = false;
            hideError();
        }
        updateRenderStateUi();
    });
    connect(pageView_, &PageView::renderFailed, this, &MainWindow::handlePageRenderFailed);
    connect(pageView_, &PageView::annotationRequested, this,
            &MainWindow::handleAnnotationRequested);
    connect(pageView_, &PageView::textAnnotationRequested, this,
            &MainWindow::handleTextAnnotationRequested);

    connect(workerClient_, &WorkerClient::documentSaved, this, &MainWindow::handleDocumentSaved);
    connect(workerClient_, &WorkerClient::saveError, this, &MainWindow::handleSaveError);
    connect(workerClient_, &WorkerClient::annotationCreated, this,
            &MainWindow::handleAnnotationCreated);
    connect(workerClient_, &WorkerClient::annotationError, this,
            &MainWindow::handleAnnotationError);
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

    saveAsAction_ = new QAction(
        themedIcon(QStringLiteral("document-save-as"), QStyle::SP_DialogSaveButton, this),
        tr("Save &As..."),
        this);
    saveAsAction_->setObjectName(QStringLiteral("actionSaveAs"));
    saveAsAction_->setShortcut(QKeySequence::SaveAs);
    saveAsAction_->setStatusTip(tr("Save the annotated PDF to a new file"));
    saveAsAction_->setEnabled(false);
    connect(saveAsAction_, &QAction::triggered, this, &MainWindow::chooseSaveDestination);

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
    previousPageAction_->setStatusTip(tr("Show the previous page"));
    previousPageAction_->setEnabled(false);
    connect(previousPageAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->previousPage();
        }
    });

    nextPageAction_ = new QAction(
        themedIcon(QStringLiteral("go-next"), QStyle::SP_ArrowRight, this),
        tr("Next Page"),
        this);
    nextPageAction_->setObjectName(QStringLiteral("actionNextPage"));
    nextPageAction_->setShortcut(QKeySequence(Qt::Key_PageDown));
    nextPageAction_->setStatusTip(tr("Show the next page"));
    nextPageAction_->setEnabled(false);
    connect(nextPageAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->nextPage();
        }
    });

    goToPageAction_ = new QAction(tr("Go to Page..."), this);
    goToPageAction_->setObjectName(QStringLiteral("actionGoToPage"));
    goToPageAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    goToPageAction_->setStatusTip(tr("Jump to a page number"));
    goToPageAction_->setEnabled(false);
    connect(goToPageAction_, &QAction::triggered, this, &MainWindow::focusPageNumber);

    zoomInAction_ = new QAction(themedIcon(QStringLiteral("zoom-in")), tr("Zoom In"), this);
    zoomInAction_->setObjectName(QStringLiteral("actionZoomIn"));
    zoomInAction_->setShortcuts(
        {QKeySequence::ZoomIn, QKeySequence(Qt::CTRL | Qt::Key_Equal)});
    zoomInAction_->setStatusTip(tr("Zoom in"));
    zoomInAction_->setEnabled(false);
    connect(zoomInAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->zoomIn();
        }
    });

    zoomOutAction_ = new QAction(themedIcon(QStringLiteral("zoom-out")), tr("Zoom Out"), this);
    zoomOutAction_->setObjectName(QStringLiteral("actionZoomOut"));
    zoomOutAction_->setShortcut(QKeySequence::ZoomOut);
    zoomOutAction_->setStatusTip(tr("Zoom out"));
    zoomOutAction_->setEnabled(false);
    connect(zoomOutAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->zoomOut();
        }
    });

    resetZoomAction_ = new QAction(tr("Reset Zoom"), this);
    resetZoomAction_->setObjectName(QStringLiteral("actionResetZoom"));
    resetZoomAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
    resetZoomAction_->setStatusTip(tr("Show the page at 100% zoom"));
    resetZoomAction_->setEnabled(false);
    connect(resetZoomAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->resetZoom();
        }
    });

    fitPageAction_ = new QAction(tr("Fit Page"), this);
    fitPageAction_->setObjectName(QStringLiteral("actionFitPage"));
    fitPageAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    fitPageAction_->setStatusTip(tr("Fit the page in the view"));
    fitPageAction_->setEnabled(false);
    connect(fitPageAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->fitPage();
        }
    });

    fitWidthAction_ = new QAction(tr("Fit Width"), this);
    fitWidthAction_->setObjectName(QStringLiteral("actionFitWidth"));
    fitWidthAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    fitWidthAction_->setStatusTip(tr("Fit the page width in the view"));
    fitWidthAction_->setEnabled(false);
    connect(fitWidthAction_, &QAction::triggered, this, [this]() {
        if (pageView_ != nullptr) {
            pageView_->fitWidth();
        }
    });

    annotationActionGroup_ = new QActionGroup(this);
    annotationActionGroup_->setExclusive(true);
    annotationActionGroup_->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);

    const auto makeAnnotationAction = [this](const QString &objectName, const QString &text,
                                             const QString &tip) {
        auto *action = new QAction(text, this);
        action->setObjectName(objectName);
        action->setStatusTip(tip);
        action->setCheckable(true);
        action->setEnabled(false);
        annotationActionGroup_->addAction(action);
        return action;
    };

    highlightAction_ = makeAnnotationAction(
        QStringLiteral("actionHighlight"), tr("&Highlight"),
        tr("Drag on the page to add a translucent highlight"));
    underlineAction_ = makeAnnotationAction(
        QStringLiteral("actionUnderline"), tr("&Underline"),
        tr("Drag on the page to underline an area"));
    inkAction_ = makeAnnotationAction(
        QStringLiteral("actionInk"), tr("&Freehand Drawing"),
        tr("Drag on the page to draw freehand ink"));
    textAction_ = makeAnnotationAction(
        QStringLiteral("actionText"), tr("&Text Note"),
        tr("Click on the page to place a text note"));

    connect(annotationActionGroup_, &QActionGroup::triggered, this, [this](QAction *action) {
        if (!documentOpen_ || busy_ || pageView_ == nullptr) {
            return;
        }
        PageView::AnnotationTool tool = PageView::AnnotationTool::None;
        if (action != nullptr && action->isChecked()) {
            if (action == highlightAction_) {
                tool = PageView::AnnotationTool::Highlight;
            } else if (action == underlineAction_) {
                tool = PageView::AnnotationTool::Underline;
            } else if (action == inkAction_) {
                tool = PageView::AnnotationTool::Ink;
            } else if (action == textAction_) {
                tool = PageView::AnnotationTool::Text;
            }
        }
        pageView_->setAnnotationTool(tool);
    });

    aboutAction_ = new QAction(tr("&About PDForge"), this);
    aboutAction_->setObjectName(QStringLiteral("actionAbout"));
    connect(aboutAction_, &QAction::triggered, this, &MainWindow::showAboutDialog);
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("fileMenu"));
    fileMenu->addAction(openAction_);
    fileMenu->addAction(saveAsAction_);
    fileMenu->addAction(closeAction_);
    fileMenu->addSeparator();
    fileMenu->addAction(quitAction_);

    QMenu *viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setObjectName(QStringLiteral("viewMenu"));
    viewMenu->addAction(previousPageAction_);
    viewMenu->addAction(nextPageAction_);
    viewMenu->addAction(goToPageAction_);
    viewMenu->addSeparator();
    viewMenu->addAction(zoomInAction_);
    viewMenu->addAction(zoomOutAction_);
    viewMenu->addAction(resetZoomAction_);
    viewMenu->addSeparator();
    viewMenu->addAction(fitPageAction_);
    viewMenu->addAction(fitWidthAction_);

    QMenu *annotationMenu = menuBar()->addMenu(tr("&Annotate"));
    annotationMenu->setObjectName(QStringLiteral("annotationMenu"));
    annotationMenu->addAction(highlightAction_);
    annotationMenu->addAction(underlineAction_);
    annotationMenu->addAction(inkAction_);
    annotationMenu->addAction(textAction_);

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

    pageNumberSpinBox_ = new QSpinBox(toolBar);
    pageNumberSpinBox_->setObjectName(QStringLiteral("pageNumberSpinBox"));
    pageNumberSpinBox_->setAccessibleName(tr("Page number"));
    pageNumberSpinBox_->setToolTip(tr("Page number"));
    pageNumberSpinBox_->setAlignment(Qt::AlignCenter);
    pageNumberSpinBox_->setKeyboardTracking(false);
    pageNumberSpinBox_->setRange(1, 1);
    pageNumberSpinBox_->setValue(1);
    pageNumberSpinBox_->setEnabled(false);
    pageNumberSpinBox_->setMinimumWidth(84);
    connect(pageNumberSpinBox_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
        if (updatingPageSpinBox_ || pageView_ == nullptr) {
            return;
        }
        pageView_->goToPage(value - 1);
    });
    toolBar->addWidget(pageNumberSpinBox_);
    toolBar->addSeparator();

    toolBar->addAction(zoomOutAction_);
    toolBar->addAction(zoomInAction_);
    toolBar->addAction(resetZoomAction_);
    toolBar->addAction(fitWidthAction_);
    toolBar->addAction(fitPageAction_);
    toolBar->addSeparator();
    toolBar->addAction(highlightAction_);
    toolBar->addAction(underlineAction_);
    toolBar->addAction(inkAction_);
    toolBar->addAction(textAction_);
}

void MainWindow::createCentralWidget()
{
    auto *documentArea = new QWidget(this);
    documentArea->setObjectName(QStringLiteral("documentArea"));

    auto *areaLayout = new QVBoxLayout(documentArea);
    areaLayout->setContentsMargins(16, 12, 16, 16);
    areaLayout->setSpacing(8);

    auto *errorArea = new QWidget(documentArea);
    errorArea->setObjectName(QStringLiteral("documentErrorArea"));
    errorArea->setFixedHeight(48);
    auto *errorAreaLayout = new QVBoxLayout(errorArea);
    errorAreaLayout->setContentsMargins(0, 0, 0, 0);

    errorLabel_ = new QLabel(errorArea);
    errorLabel_->setObjectName(QStringLiteral("documentErrorLabel"));
    errorLabel_->setAlignment(Qt::AlignCenter);
    errorLabel_->setWordWrap(true);
    errorLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    errorLabel_->hide();
    errorAreaLayout->addWidget(errorLabel_);
    areaLayout->addWidget(errorArea);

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

    auto *renderStatusArea = new QWidget(pageDisplayArea_);
    renderStatusArea->setObjectName(QStringLiteral("renderStatusArea"));
    renderStatusArea->setFixedHeight(24);
    auto *renderStatusLayout = new QVBoxLayout(renderStatusArea);
    renderStatusLayout->setContentsMargins(0, 0, 0, 0);

    renderStatusLabel_ = new QLabel(renderStatusArea);
    renderStatusLabel_->setObjectName(QStringLiteral("renderStatusLabel"));
    renderStatusLabel_->setAlignment(Qt::AlignCenter);
    renderStatusLabel_->hide();
    renderStatusLayout->addWidget(renderStatusLabel_);
    pageLayout->addWidget(renderStatusArea);

    pageView_ = new PageView(workerClient_, pageDisplayArea_);
    pageLayout->addWidget(pageView_, 1);

    contentStack_->addWidget(pageDisplayArea_);
    contentStack_->setCurrentIndex(0);

    setCentralWidget(documentArea);
}

void MainWindow::createStatusArea()
{
    documentStatusLabel_ = new QLabel(tr("No document open"), this);
    documentStatusLabel_->setObjectName(QStringLiteral("documentStatusLabel"));
    statusBar()->addWidget(documentStatusLabel_, 1);

    pageStatusLabel_ = new QLabel(tr("Page - / -"), this);
    pageStatusLabel_->setObjectName(QStringLiteral("pageStatusLabel"));
    statusBar()->addPermanentWidget(pageStatusLabel_);

    zoomStatusLabel_ = new QLabel(tr("Zoom: -"), this);
    zoomStatusLabel_->setObjectName(QStringLiteral("zoomStatusLabel"));
    statusBar()->addPermanentWidget(zoomStatusLabel_);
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
        clearPageView();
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
    documentModified_ = false;
    saveRequestId_ = 0;
    lastSavedPath_.clear();
    pendingAnnotationRequests_.clear();
    clearAnnotationTool();
    pageRenderFailed_ = false;
    setBusy(false);
    hideError();
    updateDocumentUi();
    pageView_->setDocument(metadata);
    updateNavigationUi();
    updateZoomUi();
    updateAnnotationUi();
    updateRenderStateUi();
}

void MainWindow::handleDocumentClosed(quint64 requestId)
{
    if (requestId != closeRequestId_) {
        return;
    }

    closeRequestId_ = 0;
    documentOpen_ = false;
    documentModified_ = false;
    saveRequestId_ = 0;
    lastSavedPath_.clear();
    pendingAnnotationRequests_.clear();
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    clearPageView();
    clearAnnotationTool();
    pageRenderFailed_ = false;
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
    documentModified_ = false;
    saveRequestId_ = 0;
    lastSavedPath_.clear();
    pendingAnnotationRequests_.clear();
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    clearPageView();
    clearAnnotationTool();
    pageRenderFailed_ = false;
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

void MainWindow::handlePageRenderFailed(int pageIndex, const QString &code,
                                        const QString &message)
{
    if (!documentOpen_) {
        return;
    }

    pageRenderFailed_ = true;
    updateRenderStateUi();
    showError(tr("Could not render page %1: %2")
                  .arg(pageIndex + 1)
                  .arg(renderErrorMessage(code, message)));
}

void MainWindow::handleWorkerError(const QString &message)
{
    openRequestId_ = 0;
    closeRequestId_ = 0;
    saveRequestId_ = 0;
    pendingOpenPath_.clear();
    pendingAnnotationRequests_.clear();
    documentOpen_ = false;
    documentModified_ = false;
    lastSavedPath_.clear();
    documentMetadata_ = {};
    currentDocumentPath_.clear();
    clearPageView();
    clearAnnotationTool();
    pageRenderFailed_ = false;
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
    clearAnnotationTool();
    clearPageView();
    pageRenderFailed_ = false;
    setBusy(true);
    documentStatusLabel_->setText(tr("Closing document..."));
    closeRequestId_ = workerClient_->closeDocument();
    if (closeRequestId_ == 0) {
        setBusy(false);
    }
}

bool MainWindow::hasUnsavedChanges() const
{
    return documentModified_;
}

void MainWindow::chooseSaveDestination()
{
    if (!documentOpen_ || busy_) {
        return;
    }

    QString suggestedPath = lastSavedPath_.isEmpty() ? currentDocumentPath_ : lastSavedPath_;
    if (suggestedPath.isEmpty()) {
        suggestedPath = QDir::home().filePath(QStringLiteral("untitled.pdf"));
    }
    QString destination = QFileDialog::getSaveFileName(
        this, tr("Save PDF As"), suggestedPath,
        tr("PDF documents (*.pdf);;All files (*)"));
    if (destination.isEmpty()) {
        return;
    }
    if (QFileInfo(destination).suffix().isEmpty()) {
        destination += QStringLiteral(".pdf");
    }

    // The save dialog has already asked for confirmation when an existing
    // file was selected. The worker still rechecks the destination snapshot
    // and rejects symbolic links, hard links, and the open source file.
    const bool overwrite = QFileInfo::exists(destination);
    saveDocumentAs(destination, overwrite);
}

void MainWindow::saveDocumentAs(const QString &destination, bool overwrite)
{
    if (!documentOpen_ || busy_ || destination.trimmed().isEmpty()) {
        return;
    }
    if (destination.contains(QChar('\0')) || destination.size() > offlinepdf::protocol::kMaxSavePathLength) {
        showError(tr("Could not save the document: the destination path is invalid."));
        return;
    }

    const QString absoluteDestination =
        QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
    if (absoluteDestination.isEmpty() || !QDir::isAbsolutePath(absoluteDestination)) {
        showError(tr("Could not save the document: the destination path is invalid."));
        return;
    }

    offlinepdf::protocol::SaveDocumentRequest request;
    request.destination = absoluteDestination;
    request.overwrite = overwrite;

    offlinepdf::protocol::DestinationSnapshot snapshot;
    const QFileInfo destinationInfo(absoluteDestination);
    if (destinationInfo.exists()) {
        snapshot.exists = true;
        snapshot.size = destinationInfo.size();
        snapshot.lastModifiedMs = destinationInfo.lastModified().toMSecsSinceEpoch();
    }
    request.expectedDestination = snapshot;

    hideError();
    saveRequestId_ = workerClient_->saveDocument(request);
    if (saveRequestId_ == 0) {
        showError(tr("Could not save the document: the worker is not available."));
        return;
    }
    setBusy(true);
    documentStatusLabel_->setText(
        tr("Saving %1...").arg(QFileInfo(absoluteDestination).fileName()));
}

void MainWindow::handleDocumentSaved(quint64 requestId, const QString &path)
{
    if (requestId != saveRequestId_) {
        return;
    }

    saveRequestId_ = 0;
    documentModified_ = false;
    lastSavedPath_ = path;
    setBusy(false);
    updateDocumentUi();
    hideError();
    const QFileInfo savedInfo(path);
    const QString savedName = savedInfo.fileName().isEmpty() ? path : savedInfo.fileName();
    statusBar()->showMessage(tr("Saved to %1").arg(savedName), 4000);
}

void MainWindow::handleSaveError(quint64 requestId, const QString &code, const QString &message)
{
    if (requestId != saveRequestId_) {
        return;
    }

    saveRequestId_ = 0;
    setBusy(false);
    updateDocumentUi();
    showError(tr("Could not save the document: %1").arg(saveErrorMessage(code, message)));
}

void MainWindow::handleAnnotationRequested(
    const offlinepdf::protocol::Annotation &annotation)
{
    if (!documentOpen_ || busy_) {
        return;
    }
    submitAnnotation(annotation);
}

void MainWindow::handleTextAnnotationRequested(
    int pageIndex, const offlinepdf::protocol::AnnotationRect &rect)
{
    if (!documentOpen_ || busy_) {
        return;
    }

    bool accepted = false;
    const QString text = QInputDialog::getMultiLineText(
        this, tr("Add Text Note"), tr("Annotation text:"), QString(), &accepted);
    if (!accepted) {
        return;
    }
    if (text.trimmed().isEmpty()) {
        return;
    }
    if (text.size() > offlinepdf::protocol::kMaxAnnotationTextLength) {
        showError(tr("Text note is too long (maximum %1 characters).")
                      .arg(offlinepdf::protocol::kMaxAnnotationTextLength));
        return;
    }

    offlinepdf::protocol::Annotation annotation;
    annotation.pageIndex = pageIndex;
    annotation.type = offlinepdf::protocol::AnnotationType::Text;
    annotation.rect = rect;
    annotation.color = textAnnotationColor();
    annotation.borderWidth = 1.0;
    annotation.text = text;
    submitAnnotation(annotation);
}

bool MainWindow::submitAnnotation(const offlinepdf::protocol::Annotation &annotation)
{
    if (!documentOpen_ || busy_ || workerClient_ == nullptr) {
        return false;
    }

    const quint64 requestId = workerClient_->createAnnotation(annotation);
    if (requestId == 0) {
        showError(tr("Could not add the annotation: the worker is not available."));
        return false;
    }
    pendingAnnotationRequests_.insert(requestId);
    hideError();
    return true;
}

void MainWindow::handleAnnotationCreated(
    quint64 requestId, const offlinepdf::protocol::Annotation &annotation)
{
    Q_UNUSED(annotation);
    if (!pendingAnnotationRequests_.remove(requestId)) {
        return;
    }
    if (!documentOpen_) {
        return;
    }

    documentModified_ = true;
    if (pageView_ != nullptr) {
        pageView_->invalidateCurrentPage();
    }
    updateWindowTitle();
    updateAnnotationUi();
}

void MainWindow::handleAnnotationError(quint64 requestId, const QString &code,
                                       const QString &message)
{
    if (!pendingAnnotationRequests_.remove(requestId)) {
        return;
    }
    if (!documentOpen_) {
        return;
    }

    showError(tr("Could not add the annotation: %1")
                  .arg(annotationErrorMessage(code, message)));
}

void MainWindow::clearPageView()
{
    pendingAnnotationRequests_.clear();
    if (pageView_ != nullptr) {
        pageView_->clearDocument();
    }
}

void MainWindow::clearAnnotationTool()
{
    if (annotationActionGroup_ != nullptr) {
        const QSignalBlocker blocker(annotationActionGroup_);
        for (QAction *action : annotationActionGroup_->actions()) {
            action->setChecked(false);
        }
    }
    if (pageView_ != nullptr) {
        pageView_->setAnnotationTool(PageView::AnnotationTool::None);
    }
}

void MainWindow::focusPageNumber()
{
    if (pageNumberSpinBox_ == nullptr || !pageNumberSpinBox_->isEnabled()) {
        return;
    }
    pageNumberSpinBox_->setFocus(Qt::ShortcutFocusReason);
    pageNumberSpinBox_->selectAll();
}

void MainWindow::updateNavigationUi()
{
    const bool hasDocument = documentOpen_ && documentMetadata_.pageCount > 0;
    const int currentPage = pageView_ != nullptr ? pageView_->currentPage() : -1;
    const int pageCount = documentMetadata_.pageCount;

    previousPageAction_->setEnabled(hasDocument && !busy_ && currentPage > 0);
    nextPageAction_->setEnabled(hasDocument && !busy_ && currentPage + 1 < pageCount);
    goToPageAction_->setEnabled(hasDocument && !busy_);

    updatingPageSpinBox_ = true;
    pageNumberSpinBox_->setRange(1, std::max(1, pageCount));
    if (hasDocument) {
        const int shownPage =
            std::clamp(currentPage >= 0 ? currentPage + 1 : 1, 1, std::max(1, pageCount));
        pageNumberSpinBox_->setValue(shownPage);
    } else {
        pageNumberSpinBox_->setValue(1);
    }
    pageNumberSpinBox_->setEnabled(hasDocument);
    updatingPageSpinBox_ = false;

    if (hasDocument) {
        const int shownPage = currentPage >= 0 ? currentPage + 1 : 1;
        pageStatusLabel_->setText(tr("Page %1 / %2").arg(shownPage).arg(pageCount));
    } else {
        pageStatusLabel_->setText(tr("Page - / -"));
    }
}

void MainWindow::updateZoomUi()
{
    const bool hasDocument = documentOpen_ && documentMetadata_.pageCount > 0;
    const bool canZoomIn = hasDocument && pageView_ != nullptr && pageView_->canZoomIn();
    const bool canZoomOut = hasDocument && pageView_ != nullptr && pageView_->canZoomOut();

    zoomInAction_->setEnabled(canZoomIn && !busy_);
    zoomOutAction_->setEnabled(canZoomOut && !busy_);
    resetZoomAction_->setEnabled(hasDocument && !busy_);
    fitPageAction_->setEnabled(hasDocument && !busy_);
    fitWidthAction_->setEnabled(hasDocument && !busy_);

    if (hasDocument && pageView_ != nullptr) {
        zoomStatusLabel_->setText(tr("Zoom: %1%").arg(pageView_->zoomPercent()));
    } else {
        zoomStatusLabel_->setText(tr("Zoom: -"));
    }
}

void MainWindow::updateRenderStateUi()
{
    if (renderStatusLabel_ == nullptr) {
        return;
    }
    if (!documentOpen_ || pageView_ == nullptr) {
        renderStatusLabel_->clear();
        renderStatusLabel_->hide();
        return;
    }

    if (pageRenderFailed_) {
        const int page = pageView_->currentPage() >= 0 ? pageView_->currentPage() + 1 : 1;
        renderStatusLabel_->setText(tr("Page %1 could not be rendered.").arg(page));
        renderStatusLabel_->show();
    } else if (pageView_->isRendering()) {
        const int page = pageView_->currentPage() >= 0 ? pageView_->currentPage() + 1 : 1;
        renderStatusLabel_->setText(tr("Rendering page %1...").arg(page));
        renderStatusLabel_->show();
    } else {
        renderStatusLabel_->clear();
        renderStatusLabel_->hide();
    }
}

void MainWindow::updateDocumentUi()
{
    if (!documentOpen_) {
        clearPageView();
        clearAnnotationTool();
        contentStack_->setCurrentIndex(0);
        emptyState_->show();
        documentInfo_->hide();
        closeAction_->setEnabled(false);
        saveAsAction_->setEnabled(false);
        setWindowTitle(tr("PDForge"));
        documentStatusLabel_->setText(tr("No document open"));
        documentModified_ = false;
        lastSavedPath_.clear();
        pageRenderFailed_ = false;
        updateNavigationUi();
        updateZoomUi();
        updateAnnotationUi();
        updateRenderStateUi();
        return;
    }

    const QFileInfo fileInfo(currentDocumentPath_);
    const QString displayName =
        fileInfo.fileName().isEmpty() ? currentDocumentPath_ : fileInfo.fileName();
    updateWindowTitle();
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
    saveAsAction_->setEnabled(!busy_);
    updateNavigationUi();
    updateZoomUi();
    updateAnnotationUi();
    updateRenderStateUi();
}

void MainWindow::updateWindowTitle()
{
    if (!documentOpen_) {
        setWindowTitle(tr("PDForge"));
        return;
    }

    const QFileInfo fileInfo(currentDocumentPath_);
    const QString displayName =
        fileInfo.fileName().isEmpty() ? currentDocumentPath_ : fileInfo.fileName();
    setWindowTitle(documentModified_ ? tr("%1* - PDForge").arg(displayName)
                                     : tr("%1 - PDForge").arg(displayName));
}

void MainWindow::updateAnnotationUi()
{
    const bool enabled = documentOpen_ && !busy_ && pageView_ != nullptr;
    if (saveAsAction_ != nullptr) {
        saveAsAction_->setEnabled(documentOpen_ && !busy_);
    }
    if (highlightAction_ != nullptr) {
        highlightAction_->setEnabled(enabled);
    }
    if (underlineAction_ != nullptr) {
        underlineAction_->setEnabled(enabled);
    }
    if (inkAction_ != nullptr) {
        inkAction_->setEnabled(enabled);
    }
    if (textAction_ != nullptr) {
        textAction_->setEnabled(enabled);
    }

    if (!enabled && annotationActionGroup_ != nullptr
        && annotationActionGroup_->checkedAction() != nullptr) {
        clearAnnotationTool();
    } else if (pageView_ != nullptr && annotationActionGroup_ != nullptr) {
        QAction *checked = annotationActionGroup_->checkedAction();
        PageView::AnnotationTool tool = PageView::AnnotationTool::None;
        if (checked == highlightAction_) {
            tool = PageView::AnnotationTool::Highlight;
        } else if (checked == underlineAction_) {
            tool = PageView::AnnotationTool::Underline;
        } else if (checked == inkAction_) {
            tool = PageView::AnnotationTool::Ink;
        } else if (checked == textAction_) {
            tool = PageView::AnnotationTool::Text;
        }
        if (pageView_->annotationTool() != tool) {
            pageView_->setAnnotationTool(tool);
        }
    }
}

void MainWindow::setBusy(bool busy)
{
    busy_ = busy;
    openAction_->setEnabled(!busy_);
    closeAction_->setEnabled(documentOpen_ && !busy_);
    if (saveAsAction_ != nullptr) {
        saveAsAction_->setEnabled(documentOpen_ && !busy_);
    }
    if (busy_) {
        clearAnnotationTool();
    }
    updateNavigationUi();
    updateZoomUi();
    updateAnnotationUi();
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
