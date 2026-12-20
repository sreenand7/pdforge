#include "ui/MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QFont>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QVBoxLayout>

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

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setObjectName(QStringLiteral("mainWindow"));
    setWindowTitle(tr("Offline PDF"));
    resize(1100, 760);
    setMinimumSize(640, 480);

    createActions();
    createMenus();
    createToolBar();
    createCentralWidget();
    createStatusArea();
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
    openAction_->setEnabled(false);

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

    aboutAction_ = new QAction(tr("&About Offline PDF"), this);
    aboutAction_->setObjectName(QStringLiteral("actionAbout"));
    connect(aboutAction_, &QAction::triggered, this, &MainWindow::showAboutDialog);
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("fileMenu"));
    fileMenu->addAction(openAction_);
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
    areaLayout->setContentsMargins(24, 24, 24, 24);

    auto *emptyState = new QWidget(documentArea);
    emptyState->setObjectName(QStringLiteral("emptyState"));
    emptyState->setMaximumWidth(420);

    auto *emptyLayout = new QVBoxLayout(emptyState);
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    emptyLayout->setSpacing(10);
    emptyLayout->setAlignment(Qt::AlignCenter);

    auto *iconLabel = new QLabel(emptyState);
    iconLabel->setObjectName(QStringLiteral("emptyStateIcon"));
    iconLabel->setAlignment(Qt::AlignCenter);
    iconLabel->setPixmap(style()->standardIcon(QStyle::SP_FileIcon).pixmap(QSize(56, 56)));

    auto *titleLabel = new QLabel(tr("No document open"), emptyState);
    titleLabel->setObjectName(QStringLiteral("emptyStateTitle"));
    titleLabel->setAlignment(Qt::AlignCenter);
    QFont titleFont = titleLabel->font();
    if (titleFont.pointSizeF() > 0.0) {
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.5);
    }
    titleFont.setWeight(QFont::DemiBold);
    titleLabel->setFont(titleFont);

    auto *descriptionLabel = new QLabel(tr("Open a PDF file to begin reading."), emptyState);
    descriptionLabel->setObjectName(QStringLiteral("emptyStateDescription"));
    descriptionLabel->setAlignment(Qt::AlignCenter);
    descriptionLabel->setWordWrap(true);

    emptyLayout->addWidget(iconLabel);
    emptyLayout->addWidget(titleLabel);
    emptyLayout->addWidget(descriptionLabel);

    areaLayout->addStretch(1);
    areaLayout->addWidget(emptyState, 0, Qt::AlignHCenter);
    areaLayout->addStretch(1);

    setCentralWidget(documentArea);
}

void MainWindow::createStatusArea()
{
    documentStatusLabel_ = new QLabel(tr("No document open"), this);
    documentStatusLabel_->setObjectName(QStringLiteral("documentStatusLabel"));
    statusBar()->addWidget(documentStatusLabel_, 1);
}

void MainWindow::showAboutDialog()
{
    QMessageBox::about(
        this,
        tr("About Offline PDF"),
        tr("Offline PDF\nVersion %1\n\nA local PDF viewer and editor for Linux.\n\n"
           "Licensed under the Apache License, Version 2.0.")
            .arg(QCoreApplication::applicationVersion()));
}
