#include "engine-client.h"

#include "engine-launcher.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>

namespace tld {

namespace {
constexpr int kConnectTimeoutMs = 800;
constexpr int kHandshakeTimeoutMs = 6000;
constexpr int kLaunchThrottleMs = 2500;
constexpr int kMaxBackoffMs = 4000;
} // namespace

EngineClient::EngineClient(const LaunchContext &ctx, QObject *parent)
    : QObject(parent), m_ctx(ctx), m_socket(new QLocalSocket(this)) {
    qRegisterMetaType<tld::EngineClient::State>("tld::EngineClient::State");
    m_clock.start();

    m_connectTimer.setSingleShot(true);
    m_handshakeTimer.setSingleShot(true);
    m_retryTimer.setSingleShot(true);
    connect(&m_connectTimer, &QTimer::timeout, this, &EngineClient::onConnectTimeout);
    connect(&m_handshakeTimer, &QTimer::timeout, this, &EngineClient::onHandshakeTimeout);
    connect(&m_retryTimer, &QTimer::timeout, this, &EngineClient::onRetryTimer);

    connect(m_socket, &QLocalSocket::connected, this, &EngineClient::onConnected);
    connect(m_socket, &QLocalSocket::disconnected, this, &EngineClient::onDisconnected);
    connect(m_socket, &QLocalSocket::readyRead, this, &EngineClient::onReadyRead);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    connect(m_socket, &QLocalSocket::errorOccurred, this, &EngineClient::onSocketError);
#else
    connect(m_socket, QOverload<QLocalSocket::LocalSocketError>::of(&QLocalSocket::error),
            this, &EngineClient::onSocketError);
#endif
}

EngineClient::~EngineClient() { stop(); }

void EngineClient::setState(State state) {
    if (m_state == state) return;
    m_state = state;
    emit stateChanged(state);
}

void EngineClient::start() {
    if (m_running) return;
    m_running = true;
    m_failures = 0;
    m_warnedMissingEngine = false;
    m_buffer.clear();
    ensureEngineLaunched(true);
    connectNow();
}

void EngineClient::stop() {
    m_running = false;
    m_connectTimer.stop();
    m_handshakeTimer.stop();
    m_retryTimer.stop();
    cleanupSocket();
    setState(State::Stopped);
}

void EngineClient::cleanupSocket() {
    m_cleaningUp = true;
    if (m_socket->state() != QLocalSocket::UnconnectedState) {
        m_socket->abort();
    }
    m_buffer.clear();
    m_cleaningUp = false;
}

void EngineClient::connectNow() {
    if (!m_running) return;
    cleanupSocket();
    setState(State::Connecting);
    m_connectTimer.start(kConnectTimeoutMs);
    m_socket->connectToServer(m_ctx.pipeName);
}

void EngineClient::onConnected() {
    if (!m_running) return;
    m_connectTimer.stop();

    QFile token(tld::tokenFile(m_ctx.dataDir));
    if (!token.open(QIODevice::ReadOnly)) {
        // The engine writes the token right after opening the pipe; retry.
        failConnection(QStringLiteral("Engine token is not available yet."), 150);
        return;
    }
    const QString value = QString::fromUtf8(token.readAll()).trimmed();
    if (value.isEmpty() || value.size() > 512) {
        failConnection(QStringLiteral("Engine token file is empty or invalid."), 300);
        return;
    }

    const QByteArray hello =
        encodeClientFrame(makeHelloFrame(value, m_ctx.pluginVersion, m_ctx.obsVersion));
    if (m_socket->write(hello) != hello.size()) {
        failConnection(QStringLiteral("Could not send the authentication frame to the engine."), 500);
        return;
    }
    m_socket->flush();
    setState(State::Handshaking);
    m_handshakeTimer.start(kHandshakeTimeoutMs);
}

void EngineClient::onReadyRead() {
    if (!m_running) return;
    m_buffer.append(m_socket->readAll());
    while (true) {
        const int newline = m_buffer.indexOf('\n');
        if (newline < 0) {
            if (m_buffer.size() > kMaxFrameBytes) {
                failConnection(QStringLiteral("The engine sent an oversized frame."), 1000);
            }
            break;
        }
        if (newline + 1 > kMaxFrameBytes) {
            failConnection(QStringLiteral("The engine sent an oversized frame."), 1000);
            return;
        }
        const QByteArray line = m_buffer.left(newline);
        m_buffer.remove(0, newline + 1);
        if (line.trimmed().isEmpty()) continue;

        const ServerFrame frame = parseServerFrame(line);
        if (frame.type == ServerFrame::Unknown && frame.typeName != QLatin1String("<invalid>")) {
            continue; // additive protocol change: ignore unknown message types
        }
        if (frame.typeName == QLatin1String("<invalid>")) {
            emit logMessage(QStringLiteral("Ignoring a malformed frame from the engine."));
            continue;
        }

        if (m_state == State::Handshaking) {
            if (frame.type == ServerFrame::Welcome) {
                m_handshakeTimer.stop();
                m_failures = 0;
                setState(State::Ready);
                emit ready();
            } else if (frame.type == ServerFrame::ErrorMsg) {
                failConnection(QStringLiteral("Engine rejected the connection: %1")
                                   .arg(jsonString(frame.root, "message", QStringLiteral("unknown error"))),
                               1200);
                return;
            } else {
                // Nothing else is expected before welcome.
                continue;
            }
        }
        emit frameReceived(frame);
    }
}

void EngineClient::onDisconnected() {
    if (!m_running || m_cleaningUp) return;
    failConnection(QStringLiteral("Engine connection closed."));
}

void EngineClient::onSocketError(QLocalSocket::LocalSocketError error) {
    if (!m_running || m_cleaningUp) return;
    if (m_socket->state() == QLocalSocket::UnconnectedState) return; // also reported via onDisconnected
    Q_UNUSED(error);
    failConnection(QStringLiteral("Engine connection error (is the engine running?)"));
}

void EngineClient::onConnectTimeout() {
    if (!m_running || m_state != State::Connecting) return;
    failConnection(QStringLiteral("Timed out connecting to the engine."));
}

void EngineClient::onHandshakeTimeout() {
    if (!m_running || m_state != State::Handshaking) return;
    failConnection(QStringLiteral("The engine did not complete the handshake in time."), 500);
}

int EngineClient::retryDelayMs() const {
    if (m_failures <= 1) return 200;
    if (m_failures == 2) return 350;
    if (m_failures == 3) return 600;
    const int delay = 600 + (m_failures - 3) * 350;
    return qMin(delay, kMaxBackoffMs);
}

void EngineClient::failConnection(const QString &reason, int retryMs) {
    if (!m_running) return;
    m_connectTimer.stop();
    m_handshakeTimer.stop();
    cleanupSocket();
    ++m_failures;
    if (m_failures == 1 || m_failures % 10 == 0) {
        emit logMessage(reason);
    }
    // If we still cannot reach the engine after a few attempts, the previous
    // engine process probably crashed or was never started: launch a new one
    // (throttled so a broken installation cannot spawn processes in a loop).
    if (m_failures == 2 || (m_failures > 4 && m_failures % 5 == 0)) {
        ensureEngineLaunched(false);
    }
    setState(State::Reconnecting);
    m_retryTimer.start(retryMs >= 0 ? retryMs : retryDelayMs());
}

void EngineClient::onRetryTimer() {
    if (!m_running) return;
    connectNow();
}

void EngineClient::ensureEngineLaunched(bool force) {
    if (!m_ctx.valid()) {
        if (!m_warnedMissingEngine) {
            m_warnedMissingEngine = true;
            emit logMessage(QStringLiteral(
                "Engine executable could not be located. Reinstall TikTok LIVE Dock or set TLD_ENGINE_PATH."));
        }
        return;
    }
    const qint64 elapsed = m_clock.elapsed() - m_lastLaunchMs;
    if (!force && elapsed < kLaunchThrottleMs) return;
    m_lastLaunchMs = m_clock.elapsed();
    QString error;
    if (launchEngine(m_ctx, &error)) {
        ++m_launchCount;
        emit logMessage(QStringLiteral("Started engine process (%1)").arg(m_ctx.enginePath));
    } else {
        emit logMessage(error);
    }
}

bool EngineClient::sendFrame(const QJsonObject &frame) {
    if (m_state != State::Ready || m_socket->state() != QLocalSocket::ConnectedState) return false;
    const QByteArray bytes = encodeClientFrame(frame);
    const qint64 written = m_socket->write(bytes);
    if (written != bytes.size()) {
        emit logMessage(QStringLiteral("Could not write to the engine pipe."));
        return false;
    }
    m_socket->flush();
    return true;
}

} // namespace tld
