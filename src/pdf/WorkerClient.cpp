#include "pdf/WorkerClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QProcess>

namespace protocol = offlinepdf::protocol;

namespace {

constexpr int kHandshakeTimeoutMs = 2000;
constexpr int kShutdownTimeoutMs = 2000;

QString exitDescription(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (exitStatus == QProcess::CrashExit) {
        return QStringLiteral("Worker process crashed");
    }
    return QStringLiteral("Worker process exited unexpectedly (exit code %1)").arg(exitCode);
}

} // namespace

WorkerClient::WorkerClient(QObject *parent)
    : WorkerClient(QString(), parent)
{
}

WorkerClient::WorkerClient(const QString &workerProgram, QObject *parent)
    : QObject(parent)
    , workerProgram_(workerProgram.isEmpty()
                         ? QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("offline-pdf-worker"))
                         : workerProgram)
{
    handshakeTimer_.setSingleShot(true);
    shutdownTimer_.setSingleShot(true);

    connect(&handshakeTimer_, &QTimer::timeout, this, [this]() {
        fail(QStringLiteral("Worker did not complete handshake in time"));
    });
    connect(&shutdownTimer_, &QTimer::timeout, this, [this]() {
        fail(QStringLiteral("Worker did not shut down in time"));
    });
}

WorkerClient::~WorkerClient()
{
    handshakeTimer_.stop();
    shutdownTimer_.stop();

    if (process_ == nullptr) {
        return;
    }

    process_->disconnect(this);
    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        process_->waitForFinished(1000);
    }
}

bool WorkerClient::start()
{
    if (state_ != State::NotRunning) {
        return false;
    }

    reader_.clear();
    pendingPings_.clear();
    nextRequestId_ = 1;
    handshakeRequestId_ = 0;
    shutdownRequestId_ = 0;
    shutdownAcknowledged_ = false;

    process_ = new QProcess(this);
    process_->setProgram(workerProgram_);
    process_->setProcessChannelMode(QProcess::SeparateChannels);

    connect(process_, &QProcess::started, this, [this]() { sendHandshake(); });
    connect(process_, &QProcess::readyReadStandardOutput, this, [this]() { handleReadyRead(); });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            handleFailedToStart();
        }
    });
    connect(process_, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                handleProcessFinished(exitCode, exitStatus);
            });

    state_ = State::Starting;
    process_->start();
    if (state_ == State::Starting) {
        handshakeTimer_.start(kHandshakeTimeoutMs);
    }
    return true;
}

quint64 WorkerClient::ping()
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingPings_.insert(requestId);
    if (!writeFrame(protocol::Frame{protocol::kVersion, protocol::MessageType::Ping, requestId, {}})) {
        pendingPings_.remove(requestId);
        return 0;
    }
    return requestId;
}

bool WorkerClient::shutdown()
{
    if (state_ != State::Ready || process_ == nullptr) {
        return false;
    }

    state_ = State::Stopping;
    shutdownAcknowledged_ = false;
    shutdownRequestId_ = nextRequestId_++;
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::Shutdown, shutdownRequestId_, {}})) {
        return false;
    }

    shutdownTimer_.start(kShutdownTimeoutMs);
    return true;
}

bool WorkerClient::isReady() const
{
    return state_ == State::Ready;
}

bool WorkerClient::isRunning() const
{
    return state_ != State::NotRunning;
}

QString WorkerClient::workerProgram() const
{
    return workerProgram_;
}

void WorkerClient::sendHandshake()
{
    if (state_ != State::Starting || process_ == nullptr) {
        return;
    }

    handshakeRequestId_ = nextRequestId_++;
    const QByteArray payload = protocol::encodeJsonObject(QJsonObject{
        {QStringLiteral("protocolVersion"), static_cast<int>(protocol::kVersion)},
        {QStringLiteral("clientVersion"), QStringLiteral(OFFLINE_PDF_VERSION)},
    });

    writeFrame(protocol::Frame{
        protocol::kVersion, protocol::MessageType::Handshake, handshakeRequestId_, payload});
}

void WorkerClient::handleReadyRead()
{
    if (process_ == nullptr) {
        return;
    }

    const QByteArray data = process_->readAllStandardOutput();
    if (data.isEmpty()) {
        return;
    }

    QString error;
    if (!reader_.append(data, &error)) {
        fail(QStringLiteral("Worker protocol error: %1").arg(error));
        return;
    }

    for (;;) {
        protocol::Frame frame;
        const protocol::FrameReader::Result result = reader_.read(frame, &error);
        if (result == protocol::FrameReader::Result::NeedMoreData) {
            return;
        }
        if (result == protocol::FrameReader::Result::Invalid) {
            fail(QStringLiteral("Worker protocol error: %1").arg(error));
            return;
        }

        handleFrame(frame);
        if (process_ == nullptr || state_ == State::Aborting) {
            return;
        }
    }
}

void WorkerClient::handleFrame(const protocol::Frame &frame)
{
    if (frame.version != protocol::kVersion) {
        fail(QStringLiteral("Incompatible worker protocol version"));
        return;
    }

    switch (frame.type) {
    case protocol::MessageType::HandshakeAck: {
        if (state_ != State::Starting || frame.requestId != handshakeRequestId_) {
            fail(QStringLiteral("Unexpected handshake response from worker"));
            return;
        }

        QJsonObject payload;
        QString error;
        if (!protocol::decodeJsonObject(frame.payload, payload, &error)) {
            fail(QStringLiteral("Invalid handshake response: %1").arg(error));
            return;
        }

        const QJsonValue protocolVersion = payload.value(QStringLiteral("protocolVersion"));
        const QJsonValue workerVersion = payload.value(QStringLiteral("workerVersion"));
        if (!protocolVersion.isDouble()
            || protocolVersion.toInt() != static_cast<int>(protocol::kVersion)
            || !workerVersion.isString()) {
            fail(QStringLiteral("Incompatible worker protocol version"));
            return;
        }

        handshakeTimer_.stop();
        state_ = State::Ready;
        emit ready();
        return;
    }
    case protocol::MessageType::Pong:
        if (state_ != State::Ready || !pendingPings_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected pong response from worker"));
            return;
        }
        emit pongReceived(frame.requestId);
        return;
    case protocol::MessageType::Error: {
        QString code = QStringLiteral("unknown");
        QString message = QStringLiteral("Worker reported an error");
        protocol::parseErrorPayload(frame.payload, code, message);
        fail(QStringLiteral("Worker error (%1): %2").arg(code, message));
        return;
    }
    case protocol::MessageType::ShutdownAck:
        if (state_ != State::Stopping || frame.requestId != shutdownRequestId_) {
            fail(QStringLiteral("Unexpected shutdown response from worker"));
            return;
        }
        shutdownAcknowledged_ = true;
        return;
    default:
        fail(QStringLiteral("Unexpected message from worker"));
        return;
    }
}

void WorkerClient::handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (process_ == nullptr) {
        return;
    }

    handshakeTimer_.stop();
    shutdownTimer_.stop();
    inFinishedHandler_ = true;
    handleReadyRead();
    inFinishedHandler_ = false;

    if (process_ == nullptr) {
        return;
    }

    bool reportError = false;
    QString errorMessage;
    if (state_ == State::Stopping) {
        if (!shutdownAcknowledged_) {
            reportError = true;
            errorMessage = QStringLiteral("Worker exited before acknowledging shutdown");
        } else if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            reportError = true;
            errorMessage = QStringLiteral("Worker exited with an error during shutdown");
        }
    } else if (state_ == State::Starting || state_ == State::Ready) {
        reportError = true;
        errorMessage = exitDescription(exitCode, exitStatus);
    }

    cleanupProcess();
    if (reportError) {
        emit errorOccurred(errorMessage);
    }
    emit stopped();
}

void WorkerClient::handleFailedToStart()
{
    handshakeTimer_.stop();
    shutdownTimer_.stop();

    const QString message = process_ != nullptr
        ? QStringLiteral("Failed to start worker: %1").arg(process_->errorString())
        : QStringLiteral("Failed to start worker");
    cleanupProcess();
    emit errorOccurred(message);
}

void WorkerClient::fail(const QString &message)
{
    if (state_ == State::NotRunning || state_ == State::Aborting) {
        return;
    }

    handshakeTimer_.stop();
    shutdownTimer_.stop();
    pendingPings_.clear();
    emit errorOccurred(message);
    state_ = State::Aborting;

    if (inFinishedHandler_ || process_ == nullptr) {
        return;
    }

    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        return;
    }

    cleanupProcess();
    emit stopped();
}

bool WorkerClient::writeFrame(const protocol::Frame &frame)
{
    if (process_ == nullptr) {
        return false;
    }

    const std::optional<QByteArray> encoded = protocol::encodeFrame(frame);
    if (!encoded.has_value()) {
        fail(QStringLiteral("Worker message exceeds the size limit"));
        return false;
    }

    if (process_->state() != QProcess::Running) {
        fail(QStringLiteral("Worker process is not running"));
        return false;
    }

    if (process_->write(*encoded) != encoded->size()) {
        fail(QStringLiteral("Failed to send a message to the worker"));
        return false;
    }
    return true;
}

void WorkerClient::cleanupProcess()
{
    handshakeTimer_.stop();
    shutdownTimer_.stop();
    pendingPings_.clear();

    if (process_ != nullptr) {
        process_->disconnect(this);
        process_->deleteLater();
        process_ = nullptr;
    }

    reader_.clear();
    state_ = State::NotRunning;
}
