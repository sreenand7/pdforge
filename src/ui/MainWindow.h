#pragma once

#include "pdf/Protocol.h"

#include <QMainWindow>
#include <QSet>
#include <QSize>

class PageView;
class QAction;
class QActionGroup;
class QLabel;
class QSpinBox;
class QStackedWidget;
class QWidget;
class WorkerClient;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    MainWindow(const QString &workerProgram, QWidget *parent = nullptr);

    void openDocument(const QString &path);
    void closeDocument();
    void saveDocumentAs(const QString &destination, bool overwrite = false);
    bool hasUnsavedChanges() const;

private:
    void createActions();
    void createMenus();
    void createToolBar();
    void createCentralWidget();
    void createStatusArea();
    void showAboutDialog();

    void chooseDocument();
    void continueOpening();
    void startOpenRequest(const QString &path);
    void handleDocumentOpened(quint64 requestId,
                              const offlinepdf::protocol::DocumentMetadata &metadata);
    void handleDocumentClosed(quint64 requestId);
    void handleDocumentError(quint64 requestId, const QString &code, const QString &message);
    void handleWorkerError(const QString &message);
    void handlePageRenderFailed(int pageIndex, const QString &code, const QString &message);
    void chooseSaveDestination();
    void handleDocumentSaved(quint64 requestId, const QString &path);
    void handleSaveError(quint64 requestId, const QString &code, const QString &message);
    void handleAnnotationRequested(const offlinepdf::protocol::Annotation &annotation);
    void handleTextAnnotationRequested(
        int pageIndex, const offlinepdf::protocol::AnnotationRect &rect);
    void handleAnnotationCreated(quint64 requestId,
                                 const offlinepdf::protocol::Annotation &annotation);
    void handleAnnotationError(quint64 requestId, const QString &code, const QString &message);
    bool submitAnnotation(const offlinepdf::protocol::Annotation &annotation);
    void clearPageView();
    void clearAnnotationTool();
    void focusPageNumber();
    void updateDocumentUi();
    void updateWindowTitle();
    void updateNavigationUi();
    void updateZoomUi();
    void updateAnnotationUi();
    void updateRenderStateUi();
    void setBusy(bool busy);
    void showError(const QString &message);
    void hideError();

    WorkerClient *workerClient_ = nullptr;
    PageView *pageView_ = nullptr;
    QAction *openAction_ = nullptr;
    QAction *saveAsAction_ = nullptr;
    QAction *closeAction_ = nullptr;
    QAction *quitAction_ = nullptr;
    QAction *previousPageAction_ = nullptr;
    QAction *nextPageAction_ = nullptr;
    QAction *goToPageAction_ = nullptr;
    QAction *zoomInAction_ = nullptr;
    QAction *zoomOutAction_ = nullptr;
    QAction *resetZoomAction_ = nullptr;
    QAction *fitPageAction_ = nullptr;
    QAction *fitWidthAction_ = nullptr;
    QAction *highlightAction_ = nullptr;
    QAction *underlineAction_ = nullptr;
    QAction *inkAction_ = nullptr;
    QAction *textAction_ = nullptr;
    QActionGroup *annotationActionGroup_ = nullptr;
    QAction *aboutAction_ = nullptr;
    QStackedWidget *contentStack_ = nullptr;
    QWidget *emptyState_ = nullptr;
    QWidget *pageDisplayArea_ = nullptr;
    QWidget *documentInfo_ = nullptr;
    QLabel *renderStatusLabel_ = nullptr;
    QLabel *documentNameLabel_ = nullptr;
    QLabel *documentMetadataLabel_ = nullptr;
    QLabel *errorLabel_ = nullptr;
    QLabel *documentStatusLabel_ = nullptr;
    QLabel *pageStatusLabel_ = nullptr;
    QLabel *zoomStatusLabel_ = nullptr;
    QSpinBox *pageNumberSpinBox_ = nullptr;

    QString currentDocumentPath_;
    QString pendingOpenPath_;
    QString lastSavedPath_;
    offlinepdf::protocol::DocumentMetadata documentMetadata_;
    quint64 openRequestId_ = 0;
    quint64 closeRequestId_ = 0;
    quint64 saveRequestId_ = 0;
    QSet<quint64> pendingAnnotationRequests_;
    bool documentOpen_ = false;
    bool busy_ = false;
    bool documentModified_ = false;
    bool pageRenderFailed_ = false;
    bool updatingPageSpinBox_ = false;
};
