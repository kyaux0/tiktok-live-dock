#include "app-state.h"

#include <QJsonArray>
#include <utility>

namespace tld {

AppState::AppState(const LaunchContext &ctx, QObject *parent) : QObject(parent), m_ctx(ctx) {
    m_client = new EngineClient(ctx, this);
    connect(m_client, &EngineClient::ready, this, &AppState::onClientReady);
    connect(m_client, &EngineClient::frameReceived, this, &AppState::dispatchFrame);
    connect(m_client, &EngineClient::stateChanged, this, &AppState::onTransportState);
    connect(m_client, &EngineClient::logMessage, this, &AppState::logMessage);
}

AppState::~AppState() { shutdown(); }

void AppState::start() { m_client->start(); }

void AppState::shutdown() {
    if (!m_client) return;
    m_client->stop();
    failPendingCommands(QStringLiteral("Engine connection closed."));
}

EngineClient::State AppState::transportState() const { return m_client->state(); }

void AppState::setStreamingActive(bool active) {
    if (m_streamingActive == active) return;
    m_streamingActive = active;
    emit streamingActiveChanged(active);
}

bool AppState::sendCommand(const QString &name, const QJsonObject &args, CommandCallback cb) {
    if (!m_engineReady || !m_client->isReady()) return false;
    const QString id = QStringLiteral("c%1").arg(++m_nextCommandId);
    if (!m_pending.contains(id)) {
        m_pending.insert(id, PendingCommand{name, std::move(cb)});
    }
    if (!m_client->sendFrame(makeCommandFrame(id, name, args))) {
        m_pending.remove(id);
        return false;
    }
    return true;
}

bool AppState::saveConfig(const Config &config, CommandCallback cb) {
    QJsonObject args;
    args.insert(QStringLiteral("config"), config.toJson());
    return sendCommand(QStringLiteral("set_config"), args, std::move(cb));
}

bool AppState::setApiKey(const QString &key, CommandCallback cb) {
    QJsonObject args;
    if (key.trimmed().isEmpty()) {
        args.insert(QStringLiteral("apiKey"), QJsonValue::Null);
    } else {
        args.insert(QStringLiteral("apiKey"), key.trimmed());
    }
    return sendCommand(QStringLiteral("set_api_key"), args, std::move(cb));
}

bool AppState::connectMonitor(const QString &username, const QString &mode, CommandCallback cb) {
    QJsonObject args;
    args.insert(QStringLiteral("username"), username);
    args.insert(QStringLiteral("mode"), mode);
    return sendCommand(QStringLiteral("connect"), args, std::move(cb));
}

bool AppState::disconnectMonitor(CommandCallback cb) {
    return sendCommand(QStringLiteral("disconnect"), QJsonObject(), std::move(cb));
}

bool AppState::clearHistory(const QString &what, CommandCallback cb) {
    QJsonObject args;
    args.insert(QStringLiteral("what"), what);
    return sendCommand(QStringLiteral("clear_history"), args, std::move(cb));
}

bool AppState::requestSessions(int limit) {
    QJsonObject args;
    args.insert(QStringLiteral("limit"), limit);
    return sendCommand(QStringLiteral("get_sessions"), args);
}

bool AppState::checkUpdate(bool manual) {
    QJsonObject args;
    args.insert(QStringLiteral("manual"), manual);
    return sendCommand(QStringLiteral("check_update"), args);
}

bool AppState::requestUpdateNow() {
    if (m_streamingActive) {
        emit notice(QStringLiteral("warn"),
                    QStringLiteral("You are LIVE right now. Updating now would close OBS, so it was not "
                                   "started. Use \u201cInstall on exit\u201d or stop streaming first."));
        return false;
    }
    QJsonObject args;
    args.insert(QStringLiteral("action"), QStringLiteral("now"));
    return sendCommand(QStringLiteral("download_update"), args);
}

bool AppState::requestInstallOnExit() {
    QJsonObject args;
    args.insert(QStringLiteral("action"), QStringLiteral("on_exit"));
    return sendCommand(QStringLiteral("download_update"), args);
}

void AppState::onTransportState(EngineClient::State state) {
    emit transportChanged();
    if (state == EngineClient::State::Ready) return;
    // Any drop invalidates the snapshot-backed readiness until a fresh
    // welcome + snapshot arrive on the new connection.
    m_gotSnapshot = false;
    if (m_engineReady) {
        m_engineReady = false;
        emit engineReadyChanged(false);
    }
    failPendingCommands(QStringLiteral("Engine connection was interrupted."));
}

void AppState::onClientReady() { m_gotSnapshot = false; }

void AppState::dispatchFrame(const ServerFrame &frame) {
    switch (frame.type) {
    case ServerFrame::Welcome:
        handleWelcome(frame.root);
        break;
    case ServerFrame::Snapshot:
        handleSnapshot(frame.root);
        break;
    case ServerFrame::Stats: {
        const QJsonObject payload = frame.payload("stats");
        m_stats = StatsSnapshot::fromJson(payload);
        emit statsChanged();
        break;
    }
    case ServerFrame::EventMsg: {
        if (!frame.root.value(QStringLiteral("event")).isObject()) break;
        const Event ev = Event::fromJson(frame.payload("event"));
        if (ev.id.isEmpty() || ev.kind.isEmpty()) break;
        m_recent.push_back(ev);
        if (m_recent.size() > 200) m_recent.remove(0, m_recent.size() - 200);
        emit eventReceived(ev);
        break;
    }
    case ServerFrame::Connection:
        m_connection = ConnectionStatus::fromJson(frame.payload("connection"));
        emit connectionChanged();
        break;
    case ServerFrame::ConfigMsg: {
        m_config = Config::fromJson(frame.payload("config"));
        const bool keySet = jsonBool(frame.root, "apiKeySet");
        const bool keyChanged = keySet != m_apiKeySet;
        m_apiKeySet = keySet;
        emit configChanged();
        if (keyChanged) emit apiKeySetChanged(keySet);
        break;
    }
    case ServerFrame::Update:
        m_update = UpdateStatus::fromJson(frame.payload("update"));
        emit updateChanged();
        break;
    case ServerFrame::Sessions:
        m_sessions.clear();
        for (const QJsonValue &v : frame.root.value(QStringLiteral("sessions")).toArray()) {
            if (v.isObject()) m_sessions.push_back(SessionSummary::fromJson(v.toObject()));
        }
        emit sessionsChanged();
        break;
    case ServerFrame::CommandResultMsg:
        handleCommandResult(frame.root);
        break;
    case ServerFrame::Notice:
        emit notice(jsonString(frame.root, "level", QStringLiteral("info")),
                    jsonString(frame.root, "message"));
        break;
    case ServerFrame::Resync:
        emit resync(jsonString(frame.root, "reason"));
        sendCommand(QStringLiteral("get_snapshot"));
        requestSessions(50);
        break;
    case ServerFrame::ErrorMsg:
        emit notice(QStringLiteral("error"),
                    jsonString(frame.root, "message", QStringLiteral("Engine reported an error.")));
        break;
    case ServerFrame::Pong:
    case ServerFrame::Unknown:
    default:
        break;
    }
}

void AppState::handleWelcome(const QJsonObject &root) {
    m_engineVersion = jsonString(root, "engineVersion");
    m_sessionId = jsonString(root, "sessionId");
    m_engineReady = true;
    emit engineReadyChanged(true);
    emit transportChanged();
    requestSessions(50);
}

void AppState::handleSnapshot(const QJsonObject &root) {
    const QJsonObject snap = root.value(QStringLiteral("snapshot")).toObject();
    m_engineVersion = jsonString(snap, "engineVersion", m_engineVersion);
    m_sessionId = jsonString(snap, "sessionId", m_sessionId);
    m_config = Config::fromJson(snap.value(QStringLiteral("config")).toObject());
    m_apiKeySet = jsonBool(snap, "apiKeySet");
    m_stats = StatsSnapshot::fromJson(snap.value(QStringLiteral("stats")).toObject());
    m_connection = ConnectionStatus::fromJson(snap.value(QStringLiteral("connection")).toObject());
    m_update = UpdateStatus::fromJson(snap.value(QStringLiteral("update")).toObject());
    m_engineInfo = EngineInfo::fromJson(snap.value(QStringLiteral("engine")).toObject());
    m_recent.clear();
    for (const QJsonValue &v : snap.value(QStringLiteral("recentEvents")).toArray()) {
        if (v.isObject()) m_recent.push_back(Event::fromJson(v.toObject()));
    }
    if (!m_gotSnapshot) requestSessions(50);
    m_gotSnapshot = true;
    emit snapshotChanged();
}

void AppState::handleCommandResult(const QJsonObject &root) {
    const QString id = jsonString(root, "id");
    const bool ok = jsonBool(root, "ok");
    const QString error = jsonString(root, "error");
    const auto it = m_pending.find(id);
    if (it == m_pending.end()) return;
    PendingCommand pending = it.value();
    m_pending.erase(it);
    if (pending.callback) pending.callback(ok, error);
    emit commandFinished(pending.name, ok, error);
}

void AppState::failPendingCommands(const QString &reason) {
    if (m_pending.isEmpty()) return;
    const auto pending = m_pending;
    m_pending.clear();
    for (const PendingCommand &p : pending) {
        if (p.callback) p.callback(false, reason);
        emit commandFinished(p.name, false, reason);
    }
}

} // namespace tld
