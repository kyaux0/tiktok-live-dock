#pragma once

#include "paths.h"
#include "protocol.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>

namespace tld {

// Connects to the Rust engine over the per-user Windows named pipe, performs
// the token handshake and streams newline-delimited JSON frames. Launches the
// engine when it is not running and reconnects with bounded backoff.
class EngineClient : public QObject {
    Q_OBJECT
public:
    enum class State {
        Stopped,
        Connecting,
        Handshaking,
        Ready,
        Reconnecting,
    };
    Q_ENUM(State)

    explicit EngineClient(const LaunchContext &ctx, QObject *parent = nullptr);
    ~EngineClient() override;

    void start();
    void stop();

    State state() const { return m_state; }
    bool isReady() const { return m_state == State::Ready; }
    bool sendFrame(const QJsonObject &frame);
    int launchCount() const { return m_launchCount; }

signals:
    void ready();
    void frameReceived(const tld::ServerFrame &frame);
    void stateChanged(tld::EngineClient::State state);
    void logMessage(const QString &message);

private slots:
    void onConnected();
    void onDisconnected();
    void onReadyRead();
    void onSocketError(QLocalSocket::LocalSocketError error);
    void onConnectTimeout();
    void onHandshakeTimeout();
    void onRetryTimer();

private:
    void setState(State state);
    void connectNow();
    void failConnection(const QString &reason, int retryMs = -1);
    void cleanupSocket();
    void ensureEngineLaunched(bool force = false);
    int retryDelayMs() const;

    LaunchContext m_ctx;
    QLocalSocket *m_socket = nullptr;
    QTimer m_connectTimer;
    QTimer m_handshakeTimer;
    QTimer m_retryTimer;
    QElapsedTimer m_clock;
    qint64 m_lastLaunchMs = -100000;
    QByteArray m_buffer;
    State m_state = State::Stopped;
    bool m_running = false;
    bool m_cleaningUp = false;
    bool m_warnedMissingEngine = false;
    int m_failures = 0;
    int m_launchCount = 0;
};

} // namespace tld

Q_DECLARE_METATYPE(tld::EngineClient::State)
