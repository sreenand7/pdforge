#pragma once

#include "pdf/Protocol.h"

#include <QObject>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QTimer>

class WorkerClient final : public QObject
{
    Q_OBJECT

public:
    explicit WorkerClient(QObject *parent = nullptr);
    explicit WorkerClient(const QString &workerProgram, QObject *parent = nullptr);
    WorkerClient(const QString &workerProgram, int requestTimeoutMs, QObject *parent = nullptr);
    ~WorkerClient() override;

    bool start();
    quint64 ping();
    quint64 openDocument(const QString &path);
    quint64 closeDocument();
    quint64 renderPage(int pageIndex, int maxWidth, int maxHeight);
    quint64 renderTile(const offlinepdf::protocol::RenderTileRequest &request);
    quint64 createAnnotation(const offlinepdf::protocol::Annotation &annotation);
    quint64 listAnnotations();
    quint64 saveDocument(const offlinepdf::protocol::SaveDocumentRequest &request);
    bool shutdown();

    bool isReady() const;
    bool isRunning() const;
    QString workerProgram() const;

signals:
    void ready();
    void pongReceived(quint64 requestId);
    void documentOpened(quint64 requestId,
                        const offlinepdf::protocol::DocumentMetadata &metadata);
    void documentClosed(quint64 requestId);
    void documentError(quint64 requestId, const QString &code, const QString &message);
    void pageRendered(quint64 requestId, offlinepdf::protocol::RenderedImage image);
    void tileRendered(quint64 requestId, offlinepdf::protocol::RenderedTile tile);
    void renderError(quint64 requestId, const QString &code, const QString &message);
    void tileError(quint64 requestId, const QString &code, const QString &message);
    void annotationCreated(quint64 requestId,
                           const offlinepdf::protocol::Annotation &annotation);
    void annotationsListed(
        quint64 requestId, const QList<offlinepdf::protocol::Annotation> &annotations);
    void annotationError(quint64 requestId, const QString &code, const QString &message);
    void documentSaved(quint64 requestId, const QString &path);
    void saveError(quint64 requestId, const QString &code, const QString &message);
    void errorOccurred(const QString &message);
    void stopped();

private:
    enum class State {
        NotRunning,
        Starting,
        Ready,
        Stopping,
        Aborting,
    };

    void sendHandshake();
    void handleReadyRead();
    void handleFrame(offlinepdf::protocol::Frame frame);
    void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void handleFailedToStart();
    void fail(const QString &message);
    bool writeFrame(const offlinepdf::protocol::Frame &frame);
    void armRequestTimer();
    void requestCompleted();
    bool hasPendingRequests() const;
    void cleanupProcess();

    QString workerProgram_;
    QProcess *process_ = nullptr;
    offlinepdf::protocol::FrameReader reader_;
    State state_ = State::NotRunning;
    quint64 nextRequestId_ = 1;
    quint64 handshakeRequestId_ = 0;
    quint64 shutdownRequestId_ = 0;
    bool shutdownAcknowledged_ = false;
    bool inFinishedHandler_ = false;
    QSet<quint64> pendingPings_;
    QSet<quint64> pendingOpenRequests_;
    QSet<quint64> pendingCloseRequests_;
    QSet<quint64> pendingRenderRequests_;
    QSet<quint64> pendingTileRequests_;
    QSet<quint64> pendingCreateAnnotationRequests_;
    QSet<quint64> pendingListAnnotationRequests_;
    QSet<quint64> pendingSaveRequests_;
    int requestTimeoutMs_ = 0;
    QTimer requestTimer_;
    QTimer handshakeTimer_;
    QTimer shutdownTimer_;
};
