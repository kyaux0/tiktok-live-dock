#pragma once

#include "engine-client.h"
#include "paths.h"
#include "protocol.h"

#include <QHash>
#include <QObject>
#include <QVector>
#include <functional>

namespace tld {

// Single source of truth for the dock widgets. Mirrors the engine snapshot
// and relays commands. Docks only read from here and call its methods.
class AppState : public QObject {
    Q_OBJECT
public:
    using CommandCallback = std::function<void(bool ok, const QString &error)>;

    explicit AppState(const LaunchContext &ctx, QObject *parent = nullptr);
    ~AppState() override;

    void start();
    void shutdown();

    EngineClient::State transportState() const;
    const LaunchContext &launchContext() const { return m_ctx; }
    bool engineReady() const { return m_engineReady; }
    QString engineVersion() const { return m_engineVersion; }
    QString sessionId() const { return m_sessionId; }

    const Config &config() const { return m_config; }
    bool apiKeySet() const { return m_apiKeySet; }
    const StatsSnapshot &stats() const { return m_stats; }
    const ConnectionStatus &connection() const { return m_connection; }
    const UpdateStatus &update() const { return m_update; }
    const EngineInfo &engineInfo() const { return m_engineInfo; }
    const QVector<Event> &recentEvents() const { return m_recent; }
    const QVector<SessionSummary> &sessions() const { return m_sessions; }
    bool streamingActive() const { return m_streamingActive; }
    void setStreamingActive(bool active);

    bool sendCommand(const QString &name, const QJsonObject &args = QJsonObject(),
                     CommandCallback cb = CommandCallback());

    // Applies one decoded engine frame to the mirrored state. Public so the
    // integration tests can replay recorded engine output without a pipe.
    void dispatchFrame(const tld::ServerFrame &frame);

    // Convenience wrappers used by docks.
    bool saveConfig(const Config &config, CommandCallback cb = CommandCallback());
    bool setApiKey(const QString &key, CommandCallback cb = CommandCallback());
    bool connectMonitor(const QString &username, const QString &mode, CommandCallback cb = CommandCallback());
    bool disconnectMonitor(CommandCallback cb = CommandCallback());
    bool clearHistory(const QString &what, CommandCallback cb = CommandCallback());
    bool requestSessions(int limit = 50);
    bool checkUpdate(bool manual = true);
    bool requestUpdateNow();
    bool requestInstallOnExit();

signals:
    void transportChanged();
    void engineReadyChanged(bool ready);
    void snapshotChanged();
    void configChanged();
    void apiKeySetChanged(bool set);
    void statsChanged();
    void connectionChanged();
    void updateChanged();
    void eventReceived(const tld::Event &event);
    void sessionsChanged();
    void notice(const QString &level, const QString &message);
    void resync(const QString &reason);
    void commandFinished(const QString &name, bool ok, const QString &error);
    void logMessage(const QString &message);
    void streamingActiveChanged(bool active);

private slots:
    void onTransportState(tld::EngineClient::State state);
    void onClientReady();

private:
    struct PendingCommand {
        QString name;
        CommandCallback callback;
    };

    void handleWelcome(const QJsonObject &root);
    void handleSnapshot(const QJsonObject &root);
    void handleCommandResult(const QJsonObject &root);
    void failPendingCommands(const QString &reason);

    LaunchContext m_ctx;
    EngineClient *m_client = nullptr;
    QHash<QString, PendingCommand> m_pending;
    quint64 m_nextCommandId = 0;

    bool m_engineReady = false;
    bool m_gotSnapshot = false;
    QString m_engineVersion;
    QString m_sessionId;
    Config m_config;
    bool m_apiKeySet = false;
    StatsSnapshot m_stats;
    ConnectionStatus m_connection;
    UpdateStatus m_update;
    EngineInfo m_engineInfo;
    QVector<Event> m_recent;
    QVector<SessionSummary> m_sessions;
    bool m_streamingActive = false;
};

} // namespace tld
