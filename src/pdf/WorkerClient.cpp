#include "pdf/WorkerClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QProcess>

#include <algorithm>
#include <utility>

namespace protocol = offlinepdf::protocol;

namespace {

constexpr int kHandshakeTimeoutMs = 2000;
constexpr int kShutdownTimeoutMs = 2000;
constexpr int kDefaultRequestTimeoutMs = 15000;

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
    : WorkerClient(workerProgram, kDefaultRequestTimeoutMs, parent)
{
}

WorkerClient::WorkerClient(const QString &workerProgram, int requestTimeoutMs, QObject *parent)
    : QObject(parent)
    , workerProgram_(workerProgram.isEmpty()
                         ? QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("pdforge-worker"))
                         : workerProgram)
    , requestTimeoutMs_(std::max(1, requestTimeoutMs))
{
    qRegisterMetaType<protocol::DocumentMetadata>("offlinepdf::protocol::DocumentMetadata");
    qRegisterMetaType<protocol::RenderedImage>("offlinepdf::protocol::RenderedImage");
    qRegisterMetaType<protocol::RenderedTile>("offlinepdf::protocol::RenderedTile");
    qRegisterMetaType<protocol::Annotation>("offlinepdf::protocol::Annotation");
    qRegisterMetaType<QList<protocol::Annotation>>(
        "QList<offlinepdf::protocol::Annotation>");
    handshakeTimer_.setSingleShot(true);
    shutdownTimer_.setSingleShot(true);
    requestTimer_.setSingleShot(true);

    connect(&handshakeTimer_, &QTimer::timeout, this, [this]() {
        fail(QStringLiteral("Worker did not complete handshake in time"));
    });
    connect(&shutdownTimer_, &QTimer::timeout, this, [this]() {
        fail(QStringLiteral("Worker did not shut down in time"));
    });
    connect(&requestTimer_, &QTimer::timeout, this, [this]() {
        fail(QStringLiteral("Worker did not respond in time"));
    });
}

WorkerClient::~WorkerClient()
{
    handshakeTimer_.stop();
    shutdownTimer_.stop();
    requestTimer_.stop();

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
    pendingOpenRequests_.clear();
    pendingCloseRequests_.clear();
    pendingRenderRequests_.clear();
    pendingTileRequests_.clear();
    pendingCreateAnnotationRequests_.clear();
    pendingListAnnotationRequests_.clear();
    pendingSaveRequests_.clear();
    requestTimer_.stop();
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
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::openDocument(const QString &path)
{
    if (state_ != State::Ready || process_ == nullptr || path.isEmpty()) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingOpenRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::OpenDocument, requestId,
            protocol::openDocumentPayload(path)})) {
        pendingOpenRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::closeDocument()
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingCloseRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::CloseDocument, requestId, {}})) {
        pendingCloseRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::renderPage(int pageIndex, int maxWidth, int maxHeight)
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const protocol::RenderPageRequest request{pageIndex, maxWidth, maxHeight};
    const quint64 requestId = nextRequestId_++;
    pendingRenderRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::RenderPage, requestId,
            protocol::renderPagePayload(request)})) {
        pendingRenderRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::renderTile(const protocol::RenderTileRequest &request)
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingTileRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::RenderTile, requestId,
            protocol::renderTilePayload(request)})) {
        pendingTileRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::createAnnotation(const protocol::Annotation &annotation)
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingCreateAnnotationRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::CreateAnnotation, requestId,
            protocol::createAnnotationPayload(annotation)})) {
        pendingCreateAnnotationRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::listAnnotations()
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingListAnnotationRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::ListAnnotations, requestId, {}})) {
        pendingListAnnotationRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

quint64 WorkerClient::saveDocument(const protocol::SaveDocumentRequest &request)
{
    if (state_ != State::Ready || process_ == nullptr) {
        return 0;
    }

    const quint64 requestId = nextRequestId_++;
    pendingSaveRequests_.insert(requestId);
    if (!writeFrame(protocol::Frame{
            protocol::kVersion, protocol::MessageType::SaveDocument, requestId,
            protocol::saveDocumentPayload(request)})) {
        pendingSaveRequests_.remove(requestId);
        return 0;
    }
    armRequestTimer();
    return requestId;
}

bool WorkerClient::shutdown()
{
    if (state_ != State::Ready || process_ == nullptr) {
        return false;
    }

    state_ = State::Stopping;
    requestTimer_.stop();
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

        handleFrame(std::move(frame));
        if (process_ == nullptr || state_ == State::Aborting) {
            return;
        }
    }
}

void WorkerClient::handleFrame(protocol::Frame frame)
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
        requestCompleted();
        emit pongReceived(frame.requestId);
        return;
    case protocol::MessageType::DocumentMetadata: {
        if (state_ != State::Ready || !pendingOpenRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected document metadata response from worker"));
            return;
        }
        requestCompleted();

        protocol::DocumentMetadata metadata;
        QString error;
        if (!protocol::parseDocumentMetadataPayload(frame.payload, metadata, &error)) {
            fail(QStringLiteral("Invalid document metadata: %1").arg(error));
            return;
        }

        emit documentOpened(frame.requestId, metadata);
        return;
    }
    case protocol::MessageType::DocumentClosed:
        if (state_ != State::Ready || !pendingCloseRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected document close response from worker"));
            return;
        }
        requestCompleted();
        emit documentClosed(frame.requestId);
        return;
    case protocol::MessageType::RenderedPage: {
        if (state_ != State::Ready) {
            if (state_ == State::Stopping && pendingRenderRequests_.remove(frame.requestId)) {
                return;
            }
            fail(QStringLiteral("Unexpected rendered page response from worker"));
            return;
        }
        if (!pendingRenderRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected rendered page response from worker"));
            return;
        }
        requestCompleted();

        protocol::RenderedImage image;
        QString error;
        if (!protocol::parseRenderedPagePayload(std::move(frame.payload), image, &error)) {
            fail(QStringLiteral("Invalid rendered page: %1").arg(error));
            return;
        }

        emit pageRendered(frame.requestId, std::move(image));
        return;
    }
    case protocol::MessageType::RenderedTile: {
        if (state_ != State::Ready) {
            if (state_ == State::Stopping && pendingTileRequests_.remove(frame.requestId)) {
                return;
            }
            fail(QStringLiteral("Unexpected rendered tile response from worker"));
            return;
        }
        if (!pendingTileRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected rendered tile response from worker"));
            return;
        }
        requestCompleted();

        protocol::RenderedTile tile;
        QString error;
        if (!protocol::parseRenderedTilePayload(std::move(frame.payload), tile, &error)) {
            fail(QStringLiteral("Invalid rendered tile: %1").arg(error));
            return;
        }

        emit tileRendered(frame.requestId, std::move(tile));
        return;
    }
    case protocol::MessageType::AnnotationCreated: {
        if (state_ != State::Ready
            || !pendingCreateAnnotationRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected annotation response from worker"));
            return;
        }
        requestCompleted();

        protocol::Annotation annotation;
        QString error;
        if (!protocol::parseAnnotationPayload(frame.payload, annotation, &error)) {
            fail(QStringLiteral("Invalid annotation response: %1").arg(error));
            return;
        }
        emit annotationCreated(frame.requestId, annotation);
        return;
    }
    case protocol::MessageType::AnnotationList: {
        if (state_ != State::Ready
            || !pendingListAnnotationRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected annotation list response from worker"));
            return;
        }
        requestCompleted();

        QList<protocol::Annotation> annotations;
        QString error;
        if (!protocol::parseAnnotationListPayload(frame.payload, annotations, &error)) {
            fail(QStringLiteral("Invalid annotation list: %1").arg(error));
            return;
        }
        emit annotationsListed(frame.requestId, annotations);
        return;
    }
    case protocol::MessageType::DocumentSaved: {
        if (state_ != State::Ready || !pendingSaveRequests_.remove(frame.requestId)) {
            fail(QStringLiteral("Unexpected document save response from worker"));
            return;
        }
        requestCompleted();

        QString path;
        QString error;
        if (!protocol::parseDocumentSavedPayload(frame.payload, path, &error)) {
            fail(QStringLiteral("Invalid document save response: %1").arg(error));
            return;
        }
        emit documentSaved(frame.requestId, path);
        return;
    }
    case protocol::MessageType::Error: {
        QString code = QStringLiteral("unknown");
        QString message = QStringLiteral("Worker reported an error");
        protocol::parseErrorPayload(frame.payload, code, message);
        if (state_ == State::Ready) {
            const bool wasOpen = pendingOpenRequests_.remove(frame.requestId);
            const bool wasClose = pendingCloseRequests_.remove(frame.requestId);
            const bool wasRender = pendingRenderRequests_.remove(frame.requestId);
            const bool wasTile = pendingTileRequests_.remove(frame.requestId);
            const bool wasCreateAnnotation =
                pendingCreateAnnotationRequests_.remove(frame.requestId);
            const bool wasListAnnotations =
                pendingListAnnotationRequests_.remove(frame.requestId);
            const bool wasSave = pendingSaveRequests_.remove(frame.requestId);
            if (wasOpen || wasClose || wasRender || wasTile || wasCreateAnnotation
                || wasListAnnotations || wasSave) {
                requestCompleted();
            }
            if (wasOpen || wasClose) {
                emit documentError(frame.requestId, code, message);
                return;
            }
            if (wasRender) {
                emit renderError(frame.requestId, code, message);
                return;
            }
            if (wasTile) {
                emit tileError(frame.requestId, code, message);
                return;
            }
            if (wasCreateAnnotation || wasListAnnotations) {
                emit annotationError(frame.requestId, code, message);
                return;
            }
            if (wasSave) {
                emit saveError(frame.requestId, code, message);
                return;
            }
        }
        if (state_ == State::Stopping
            && (pendingRenderRequests_.remove(frame.requestId)
                || pendingTileRequests_.remove(frame.requestId)
                || pendingCreateAnnotationRequests_.remove(frame.requestId)
                || pendingListAnnotationRequests_.remove(frame.requestId)
                || pendingSaveRequests_.remove(frame.requestId))) {
            return;
        }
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
    requestTimer_.stop();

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
    requestTimer_.stop();
    pendingPings_.clear();
    pendingOpenRequests_.clear();
    pendingCloseRequests_.clear();
    pendingRenderRequests_.clear();
    pendingTileRequests_.clear();
    pendingCreateAnnotationRequests_.clear();
    pendingListAnnotationRequests_.clear();
    pendingSaveRequests_.clear();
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

void WorkerClient::armRequestTimer()
{
    if (state_ == State::Ready && !requestTimer_.isActive()) {
        requestTimer_.start(requestTimeoutMs_);
    }
}

void WorkerClient::requestCompleted()
{
    if (state_ != State::Ready) {
        return;
    }
    if (hasPendingRequests()) {
        requestTimer_.start(requestTimeoutMs_);
    } else {
        requestTimer_.stop();
    }
}

bool WorkerClient::hasPendingRequests() const
{
    return !pendingPings_.isEmpty() || !pendingOpenRequests_.isEmpty()
        || !pendingCloseRequests_.isEmpty() || !pendingRenderRequests_.isEmpty()
        || !pendingTileRequests_.isEmpty()
        || !pendingCreateAnnotationRequests_.isEmpty()
        || !pendingListAnnotationRequests_.isEmpty() || !pendingSaveRequests_.isEmpty();
}

void WorkerClient::cleanupProcess()
{
    handshakeTimer_.stop();
    shutdownTimer_.stop();
    requestTimer_.stop();
    pendingPings_.clear();
    pendingOpenRequests_.clear();
    pendingCloseRequests_.clear();
    pendingRenderRequests_.clear();
    pendingTileRequests_.clear();
    pendingCreateAnnotationRequests_.clear();
    pendingListAnnotationRequests_.clear();
    pendingSaveRequests_.clear();

    if (process_ != nullptr) {
        process_->disconnect(this);
        process_->deleteLater();
        process_ = nullptr;
    }

    reader_.clear();
    state_ = State::NotRunning;
}
