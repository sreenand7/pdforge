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
    ~WorkerClient() override;

    bool start();
    quint64 ping();
    bool shutdown();

    bool isReady() const;
    bool isRunning() const;
    QString workerProgram() const;

signals:
    void ready();
    void pongReceived(quint64 requestId);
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
    void handleFrame(const offlinepdf::protocol::Frame &frame);
    void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void handleFailedToStart();
    void fail(const QString &message);
    bool writeFrame(const offlinepdf::protocol::Frame &frame);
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
    QTimer handshakeTimer_;
    QTimer shutdownTimer_;
};
