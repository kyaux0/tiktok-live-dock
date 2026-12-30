#pragma once

// Typed mirror of the engine IPC protocol (engine/crates/tld-engine/src/protocol.rs)
// and the persistent configuration schema (config.rs). All JSON keys are
// camelCase except the `type` discriminator tags which are snake_case.

#include "version.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

namespace tld {

constexpr int kProtocolVersion = TLD_PROTOCOL_VERSION;
constexpr int kMaxFrameBytes = 256 * 1024;

// ---------------------------------------------------------------------------
// JSON helpers
// ---------------------------------------------------------------------------

quint64 jsonU64(const QJsonObject &o, const char *key, quint64 fallback = 0);
qint64 jsonI64(const QJsonObject &o, const char *key, qint64 fallback = 0);
double jsonDouble(const QJsonObject &o, const char *key, double fallback = 0.0);
bool jsonBool(const QJsonObject &o, const char *key, bool fallback = false);
QString jsonString(const QJsonObject &o, const char *key, const QString &fallback = QString());
bool jsonHas(const QJsonObject &o, const char *key);

// ---------------------------------------------------------------------------
// Configuration (config.rs)
// ---------------------------------------------------------------------------

struct SoundCue {
    bool enabled = false;
    double volume = 0.8;
    QString sound = QStringLiteral("chime");
    QString customPath;

    QJsonObject toJson() const;
    static SoundCue fromJson(const QJsonObject &o);
    bool operator==(const SoundCue &o) const;
    bool operator!=(const SoundCue &o) const { return !(*this == o); }
};

struct SoundConfig {
    bool globalEnabled = false;
    bool joinAlertsEnabled = true;
    SoundCue follow;
    SoundCue gift;
    SoundCue likeMilestone;
    quint64 likeMilestoneValue = 500;

    SoundConfig();
    QJsonObject toJson() const;
    static SoundConfig fromJson(const QJsonObject &o);
    bool operator==(const SoundConfig &o) const;
    bool operator!=(const SoundConfig &o) const { return !(*this == o); }
};

struct AlertConfig {
    bool showComments = true;
    bool showGifts = true;
    bool showFollows = true;
    bool showJoins = true;
    bool showShares = true;
    bool showFanClub = true;
    bool showLikeMilestones = true;
    int joinAlertSeconds = 5;

    QJsonObject toJson() const;
    static AlertConfig fromJson(const QJsonObject &o);
    bool operator==(const AlertConfig &o) const;
    bool operator!=(const AlertConfig &o) const { return !(*this == o); }
};

struct RetentionConfig {
    int eventRetentionDays = 30;
    int maxStoredEvents = 50000;
    int sessionRetentionDays = 180;

    QJsonObject toJson() const;
    static RetentionConfig fromJson(const QJsonObject &o);
    bool operator==(const RetentionConfig &o) const;
    bool operator!=(const RetentionConfig &o) const { return !(*this == o); }
};

struct UpdateConfig {
    bool autoCheck = true;
    bool notify = true;
    QString channel = QStringLiteral("stable");
    QString manifestBaseUrl;

    UpdateConfig();
    QJsonObject toJson() const;
    static UpdateConfig fromJson(const QJsonObject &o);
    bool operator==(const UpdateConfig &o) const;
    bool operator!=(const UpdateConfig &o) const { return !(*this == o); }
};

struct Config {
    int schema = 1;
    QString username;
    QString connectorMode = QStringLiteral("live");
    bool autoReconnect = true;
    double coinUsdValue = 0.005;
    SoundConfig sound;
    AlertConfig alerts;
    RetentionConfig retention;
    UpdateConfig updates;
    QString logLevel = QStringLiteral("info");

    QJsonObject toJson() const;
    static Config fromJson(const QJsonObject &o);
    bool operator==(const Config &o) const;
    bool operator!=(const Config &o) const { return !(*this == o); }
};

// ---------------------------------------------------------------------------
// Runtime snapshot types
// ---------------------------------------------------------------------------

struct GifterTotal {
    QString userId;
    QString nickname;
    quint64 coins = 0;
};

struct StatsSnapshot {
    quint64 viewers = 0;
    quint64 likes = 0;
    bool hasTotalFollowers = false;
    quint64 totalFollowers = 0;
    quint64 newFollowers = 0;
    quint64 gifts = 0;
    quint64 coins = 0;
    double estimatedUsd = 0.0;
    quint64 peakViewers = 0;
    quint64 sessionStartedMs = 0;
    quint64 sessionDurationMs = 0;
    quint64 eventsProcessed = 0;
    quint64 realEvents = 0;
    quint64 simulatedEvents = 0;
    quint64 likeMilestone = 500;
    double coinUsdValue = 0.005;
    QVector<GifterTotal> topGifters;
    bool sessionActive = false;

    static StatsSnapshot fromJson(const QJsonObject &o);
};

struct ConnectionStatus {
    QString state = QStringLiteral("disconnected");
    QString mode = QStringLiteral("live");
    QString username;
    QString detail;
    QString errorClass;
    bool retryable = false;
    quint32 attempt = 0;
    bool hasNextRetry = false;
    quint64 nextRetryMs = 0;
    bool hasConnectedSince = false;
    quint64 connectedSinceMs = 0;
    QString roomId;

    bool isActive() const;
    static ConnectionStatus fromJson(const QJsonObject &o);
};

struct EventUser {
    QString id;
    QString nickname;
};

struct GiftInfo {
    QString id;
    QString name;
    quint32 repeatCount = 1;
    quint64 diamondCount = 0;
    quint32 countedAmount = 0;
    quint64 coins = 0;
    bool streakable = false;
    bool repeatEnd = false;
};

struct Event {
    QString id;
    QString kind;
    quint64 timestampMs = 0;
    QString source = QStringLiteral("real");
    bool hasUser = false;
    EventUser user;
    bool hasText = false;
    QString text;
    bool hasGift = false;
    GiftInfo gift;
    bool hasLikeCount = false;
    quint64 likeCount = 0;
    bool hasTotalLikes = false;
    quint64 totalLikes = 0;
    bool hasViewerCount = false;
    quint64 viewerCount = 0;
    bool hasTotalFollowers = false;
    quint64 totalFollowers = 0;
    bool hasMilestone = false;
    quint64 milestone = 0;
    bool hasDetail = false;
    QString detail;

    static Event fromJson(const QJsonObject &o);
};

struct UpdateStatus {
    QString state = QStringLiteral("idle");
    QString currentVersion;
    QString availableVersion;
    QString notes;
    bool mandatory = false;
    QString publishedAt;
    bool hasSizeBytes = false;
    quint64 sizeBytes = 0;
    bool hasProgress = false;
    double progress = 0.0;
    QString error;
    QString mode;
    bool hasCheckedAt = false;
    quint64 checkedAtMs = 0;
    QString manifestUrl;

    bool isBusy() const;
    static UpdateStatus fromJson(const QJsonObject &o);
};

struct EngineInfo {
    quint32 pid = 0;
    quint64 startedMs = 0;
    QString dataDir;
    QString pipeName;
    QString obsVersion;
    QString pluginVersion;
    bool updaterAvailable = false;
    bool bridgeAvailable = false;
    QString nodePath;

    static EngineInfo fromJson(const QJsonObject &o);
};

struct SessionSummary {
    qint64 id = 0;
    quint64 startedMs = 0;
    bool hasEndedMs = false;
    quint64 endedMs = 0;
    QString username;
    QString mode;
    QString endReason;
    quint64 peakViewers = 0;
    quint64 viewers = 0;
    quint64 likes = 0;
    bool hasTotalFollowers = false;
    quint64 totalFollowers = 0;
    quint64 newFollowers = 0;
    quint64 gifts = 0;
    quint64 coins = 0;
    quint64 eventsProcessed = 0;
    quint64 realEvents = 0;
    quint64 simulatedEvents = 0;

    static SessionSummary fromJson(const QJsonObject &o);
};

struct Snapshot {
    QString engineVersion;
    int protocol = kProtocolVersion;
    QString sessionId;
    Config config;
    bool apiKeySet = false;
    StatsSnapshot stats;
    ConnectionStatus connection;
    QVector<Event> recentEvents;
    UpdateStatus update;
    EngineInfo engine;
};

struct CommandResult {
    QString id;
    bool ok = false;
    QString error;
};

// ---------------------------------------------------------------------------
// Server frames
// ---------------------------------------------------------------------------

struct ServerFrame {
    enum Type {
        Unknown,
        Welcome,
        Snapshot,
        Stats,
        EventMsg,
        Connection,
        ConfigMsg,
        Update,
        Sessions,
        CommandResultMsg,
        Notice,
        Resync,
        Pong,
        ErrorMsg,
    };

    Type type = Unknown;
    QString typeName;
    QJsonObject root;

    QJsonObject payload(const char *key) const { return root.value(QLatin1String(key)).toObject(); }
};

// Parse one newline-delimited JSON frame from the engine. Unknown message
// types are returned as Unknown so additive protocol changes stay compatible.
ServerFrame parseServerFrame(const QByteArray &line);

QByteArray encodeClientFrame(const QJsonObject &obj);

QJsonObject makeHelloFrame(const QString &token, const QString &clientVersion, const QString &obsVersion);
QJsonObject makeCommandFrame(const QString &id, const QString &name, const QJsonObject &args);

} // namespace tld
