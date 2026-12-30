#include "protocol.h"
#include "version.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <cmath>

namespace tld {

// ---------------------------------------------------------------------------
// JSON helpers
// ---------------------------------------------------------------------------

bool jsonHas(const QJsonObject &o, const char *key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return !v.isUndefined() && !v.isNull();
}

quint64 jsonU64(const QJsonObject &o, const char *key, quint64 fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::isfinite(d) && d >= 0.0) return static_cast<quint64>(d);
    }
    if (v.isString()) {
        bool ok = false;
        const quint64 n = v.toString().trimmed().toULongLong(&ok);
        if (ok) return n;
    }
    return fallback;
}

qint64 jsonI64(const QJsonObject &o, const char *key, qint64 fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble()) return static_cast<qint64>(v.toDouble());
    if (v.isString()) {
        bool ok = false;
        const qint64 n = v.toString().trimmed().toLongLong(&ok);
        if (ok) return n;
    }
    return fallback;
}

double jsonDouble(const QJsonObject &o, const char *key, double fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::isfinite(d)) return d;
    }
    if (v.isString()) {
        bool ok = false;
        const double d = v.toString().trimmed().toDouble(&ok);
        if (ok && std::isfinite(d)) return d;
    }
    return fallback;
}

bool jsonBool(const QJsonObject &o, const char *key, bool fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isBool() ? v.toBool() : fallback;
}

QString jsonString(const QJsonObject &o, const char *key, const QString &fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isString()) return v.toString();
    if (v.isDouble()) return QString::number(v.toDouble());
    return fallback;
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

QJsonObject SoundCue::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("enabled"), enabled);
    o.insert(QStringLiteral("volume"), volume);
    o.insert(QStringLiteral("sound"), sound.isEmpty() ? QStringLiteral("none") : sound);
    if (!customPath.isEmpty()) o.insert(QStringLiteral("customPath"), customPath);
    return o;
}

SoundCue SoundCue::fromJson(const QJsonObject &o) {
    SoundCue c;
    c.enabled = jsonBool(o, "enabled", false);
    c.volume = jsonDouble(o, "volume", 0.8);
    c.sound = jsonString(o, "sound", QStringLiteral("chime"));
    if (jsonHas(o, "customPath")) c.customPath = jsonString(o, "customPath");
    return c;
}

bool SoundCue::operator==(const SoundCue &o) const {
    return enabled == o.enabled && std::fabs(volume - o.volume) < 1e-6 && sound == o.sound &&
           customPath == o.customPath;
}

SoundConfig::SoundConfig() {
    // Matches the engine defaults: cues are pre-assigned but disabled until
    // the user enables sound alerts.
    follow.enabled = false;
    follow.sound = QStringLiteral("chime");
    gift.enabled = false;
    gift.sound = QStringLiteral("coin");
    likeMilestone.enabled = false;
    likeMilestone.sound = QStringLiteral("pop");
}

QJsonObject SoundConfig::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("globalEnabled"), globalEnabled);
    o.insert(QStringLiteral("joinAlertsEnabled"), joinAlertsEnabled);
    o.insert(QStringLiteral("follow"), follow.toJson());
    o.insert(QStringLiteral("gift"), gift.toJson());
    o.insert(QStringLiteral("likeMilestone"), likeMilestone.toJson());
    o.insert(QStringLiteral("likeMilestoneValue"), static_cast<double>(likeMilestoneValue));
    return o;
}

SoundConfig SoundConfig::fromJson(const QJsonObject &o) {
    SoundConfig c;
    c.globalEnabled = jsonBool(o, "globalEnabled", c.globalEnabled);
    c.joinAlertsEnabled = jsonBool(o, "joinAlertsEnabled", c.joinAlertsEnabled);
    if (o.value(QStringLiteral("follow")).isObject())
        c.follow = SoundCue::fromJson(o.value(QStringLiteral("follow")).toObject());
    if (o.value(QStringLiteral("gift")).isObject())
        c.gift = SoundCue::fromJson(o.value(QStringLiteral("gift")).toObject());
    if (o.value(QStringLiteral("likeMilestone")).isObject())
        c.likeMilestone = SoundCue::fromJson(o.value(QStringLiteral("likeMilestone")).toObject());
    c.likeMilestoneValue = jsonU64(o, "likeMilestoneValue", c.likeMilestoneValue);
    return c;
}

bool SoundConfig::operator==(const SoundConfig &o) const {
    return globalEnabled == o.globalEnabled && joinAlertsEnabled == o.joinAlertsEnabled &&
           follow == o.follow && gift == o.gift && likeMilestone == o.likeMilestone &&
           likeMilestoneValue == o.likeMilestoneValue;
}

QJsonObject AlertConfig::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("showComments"), showComments);
    o.insert(QStringLiteral("showGifts"), showGifts);
    o.insert(QStringLiteral("showFollows"), showFollows);
    o.insert(QStringLiteral("showJoins"), showJoins);
    o.insert(QStringLiteral("showShares"), showShares);
    o.insert(QStringLiteral("showFanClub"), showFanClub);
    o.insert(QStringLiteral("showLikeMilestones"), showLikeMilestones);
    o.insert(QStringLiteral("joinAlertSeconds"), joinAlertSeconds);
    return o;
}

AlertConfig AlertConfig::fromJson(const QJsonObject &o) {
    AlertConfig c;
    c.showComments = jsonBool(o, "showComments", c.showComments);
    c.showGifts = jsonBool(o, "showGifts", c.showGifts);
    c.showFollows = jsonBool(o, "showFollows", c.showFollows);
    c.showJoins = jsonBool(o, "showJoins", c.showJoins);
    c.showShares = jsonBool(o, "showShares", c.showShares);
    c.showFanClub = jsonBool(o, "showFanClub", c.showFanClub);
    c.showLikeMilestones = jsonBool(o, "showLikeMilestones", c.showLikeMilestones);
    c.joinAlertSeconds = static_cast<int>(jsonI64(o, "joinAlertSeconds", c.joinAlertSeconds));
    return c;
}

bool AlertConfig::operator==(const AlertConfig &o) const {
    return showComments == o.showComments && showGifts == o.showGifts && showFollows == o.showFollows &&
           showJoins == o.showJoins && showShares == o.showShares && showFanClub == o.showFanClub &&
           showLikeMilestones == o.showLikeMilestones && joinAlertSeconds == o.joinAlertSeconds;
}

QJsonObject RetentionConfig::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("eventRetentionDays"), eventRetentionDays);
    o.insert(QStringLiteral("maxStoredEvents"), maxStoredEvents);
    o.insert(QStringLiteral("sessionRetentionDays"), sessionRetentionDays);
    return o;
}

RetentionConfig RetentionConfig::fromJson(const QJsonObject &o) {
    RetentionConfig c;
    c.eventRetentionDays = static_cast<int>(jsonI64(o, "eventRetentionDays", c.eventRetentionDays));
    c.maxStoredEvents = static_cast<int>(jsonI64(o, "maxStoredEvents", c.maxStoredEvents));
    c.sessionRetentionDays = static_cast<int>(jsonI64(o, "sessionRetentionDays", c.sessionRetentionDays));
    return c;
}

bool RetentionConfig::operator==(const RetentionConfig &o) const {
    return eventRetentionDays == o.eventRetentionDays && maxStoredEvents == o.maxStoredEvents &&
           sessionRetentionDays == o.sessionRetentionDays;
}

UpdateConfig::UpdateConfig() : manifestBaseUrl(QStringLiteral(TLD_DEFAULT_MANIFEST_BASE_URL)) {}

QJsonObject UpdateConfig::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("autoCheck"), autoCheck);
    o.insert(QStringLiteral("notify"), notify);
    o.insert(QStringLiteral("channel"), channel);
    o.insert(QStringLiteral("manifestBaseUrl"), manifestBaseUrl);
    return o;
}

UpdateConfig UpdateConfig::fromJson(const QJsonObject &o) {
    UpdateConfig c;
    c.autoCheck = jsonBool(o, "autoCheck", c.autoCheck);
    c.notify = jsonBool(o, "notify", c.notify);
    c.channel = jsonString(o, "channel", c.channel);
    c.manifestBaseUrl = jsonString(o, "manifestBaseUrl", c.manifestBaseUrl);
    return c;
}

bool UpdateConfig::operator==(const UpdateConfig &o) const {
    return autoCheck == o.autoCheck && notify == o.notify && channel == o.channel &&
           manifestBaseUrl == o.manifestBaseUrl;
}

QJsonObject Config::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("schema"), schema);
    o.insert(QStringLiteral("username"), username);
    o.insert(QStringLiteral("connectorMode"), connectorMode);
    o.insert(QStringLiteral("autoReconnect"), autoReconnect);
    o.insert(QStringLiteral("coinUsdValue"), coinUsdValue);
    o.insert(QStringLiteral("sound"), sound.toJson());
    o.insert(QStringLiteral("alerts"), alerts.toJson());
    o.insert(QStringLiteral("retention"), retention.toJson());
    o.insert(QStringLiteral("updates"), updates.toJson());
    o.insert(QStringLiteral("logLevel"), logLevel);
    return o;
}

Config Config::fromJson(const QJsonObject &o) {
    Config c;
    c.schema = static_cast<int>(jsonI64(o, "schema", c.schema));
    c.username = jsonString(o, "username", c.username);
    c.connectorMode = jsonString(o, "connectorMode", c.connectorMode);
    c.autoReconnect = jsonBool(o, "autoReconnect", c.autoReconnect);
    c.coinUsdValue = jsonDouble(o, "coinUsdValue", c.coinUsdValue);
    if (o.value(QStringLiteral("sound")).isObject())
        c.sound = SoundConfig::fromJson(o.value(QStringLiteral("sound")).toObject());
    if (o.value(QStringLiteral("alerts")).isObject())
        c.alerts = AlertConfig::fromJson(o.value(QStringLiteral("alerts")).toObject());
    if (o.value(QStringLiteral("retention")).isObject())
        c.retention = RetentionConfig::fromJson(o.value(QStringLiteral("retention")).toObject());
    if (o.value(QStringLiteral("updates")).isObject())
        c.updates = UpdateConfig::fromJson(o.value(QStringLiteral("updates")).toObject());
    c.logLevel = jsonString(o, "logLevel", c.logLevel);
    return c;
}

bool Config::operator==(const Config &o) const {
    return schema == o.schema && username == o.username && connectorMode == o.connectorMode &&
           autoReconnect == o.autoReconnect && std::fabs(coinUsdValue - o.coinUsdValue) < 1e-9 &&
           sound == o.sound && alerts == o.alerts && retention == o.retention && updates == o.updates &&
           logLevel == o.logLevel;
}

// ---------------------------------------------------------------------------
// Runtime types
// ---------------------------------------------------------------------------

StatsSnapshot StatsSnapshot::fromJson(const QJsonObject &o) {
    StatsSnapshot s;
    s.viewers = jsonU64(o, "viewers");
    s.likes = jsonU64(o, "likes");
    s.hasTotalFollowers = jsonHas(o, "totalFollowers");
    s.totalFollowers = jsonU64(o, "totalFollowers");
    s.newFollowers = jsonU64(o, "newFollowers");
    s.gifts = jsonU64(o, "gifts");
    s.coins = jsonU64(o, "coins");
    s.estimatedUsd = jsonDouble(o, "estimatedUsd");
    s.peakViewers = jsonU64(o, "peakViewers");
    s.sessionStartedMs = jsonU64(o, "sessionStartedMs");
    s.sessionDurationMs = jsonU64(o, "sessionDurationMs");
    s.eventsProcessed = jsonU64(o, "eventsProcessed");
    s.realEvents = jsonU64(o, "realEvents");
    s.simulatedEvents = jsonU64(o, "simulatedEvents");
    s.likeMilestone = jsonU64(o, "likeMilestone", 500);
    s.coinUsdValue = jsonDouble(o, "coinUsdValue", 0.005);
    s.sessionActive = jsonBool(o, "sessionActive");
    for (const QJsonValue &v : o.value(QStringLiteral("topGifters")).toArray()) {
        const QJsonObject g = v.toObject();
        GifterTotal t;
        t.userId = jsonString(g, "userId");
        t.nickname = jsonString(g, "nickname");
        t.coins = jsonU64(g, "coins");
        s.topGifters.push_back(t);
    }
    return s;
}

bool ConnectionStatus::isActive() const {
    return state == QLatin1String("connecting") || state == QLatin1String("connected") ||
           state == QLatin1String("reconnecting");
}

ConnectionStatus ConnectionStatus::fromJson(const QJsonObject &o) {
    ConnectionStatus c;
    c.state = jsonString(o, "state", c.state);
    c.mode = jsonString(o, "mode", c.mode);
    c.username = jsonString(o, "username");
    if (jsonHas(o, "detail")) c.detail = jsonString(o, "detail");
    if (jsonHas(o, "errorClass")) c.errorClass = jsonString(o, "errorClass");
    c.retryable = jsonBool(o, "retryable");
    c.attempt = static_cast<quint32>(jsonU64(o, "attempt"));
    c.hasNextRetry = jsonHas(o, "nextRetryMs");
    c.nextRetryMs = jsonU64(o, "nextRetryMs");
    c.hasConnectedSince = jsonHas(o, "connectedSinceMs");
    c.connectedSinceMs = jsonU64(o, "connectedSinceMs");
    if (jsonHas(o, "roomId")) c.roomId = jsonString(o, "roomId");
    return c;
}

Event Event::fromJson(const QJsonObject &o) {
    Event e;
    e.id = jsonString(o, "id");
    e.kind = jsonString(o, "kind");
    e.timestampMs = jsonU64(o, "timestampMs");
    e.source = jsonString(o, "source", QStringLiteral("real"));
    if (o.value(QStringLiteral("user")).isObject()) {
        const QJsonObject u = o.value(QStringLiteral("user")).toObject();
        e.hasUser = true;
        e.user.id = jsonString(u, "id");
        e.user.nickname = jsonString(u, "nickname");
    }
    if (jsonHas(o, "text")) {
        e.hasText = true;
        e.text = jsonString(o, "text");
    }
    if (o.value(QStringLiteral("gift")).isObject()) {
        const QJsonObject g = o.value(QStringLiteral("gift")).toObject();
        e.hasGift = true;
        e.gift.id = jsonString(g, "id");
        e.gift.name = jsonString(g, "name");
        e.gift.repeatCount = static_cast<quint32>(jsonU64(g, "repeatCount", 1));
        e.gift.diamondCount = jsonU64(g, "diamondCount");
        e.gift.countedAmount = static_cast<quint32>(jsonU64(g, "countedAmount"));
        e.gift.coins = jsonU64(g, "coins");
        e.gift.streakable = jsonBool(g, "streakable");
        e.gift.repeatEnd = jsonBool(g, "repeatEnd");
    }
    e.hasLikeCount = jsonHas(o, "likeCount");
    e.likeCount = jsonU64(o, "likeCount");
    e.hasTotalLikes = jsonHas(o, "totalLikes");
    e.totalLikes = jsonU64(o, "totalLikes");
    e.hasViewerCount = jsonHas(o, "viewerCount");
    e.viewerCount = jsonU64(o, "viewerCount");
    e.hasTotalFollowers = jsonHas(o, "totalFollowers");
    e.totalFollowers = jsonU64(o, "totalFollowers");
    e.hasMilestone = jsonHas(o, "milestone");
    e.milestone = jsonU64(o, "milestone");
    if (jsonHas(o, "detail")) {
        e.hasDetail = true;
        e.detail = jsonString(o, "detail");
    }
    return e;
}

bool UpdateStatus::isBusy() const {
    return state == QLatin1String("downloading") || state == QLatin1String("waiting_for_exit") ||
           state == QLatin1String("ready_to_restart") || state == QLatin1String("installing");
}

UpdateStatus UpdateStatus::fromJson(const QJsonObject &o) {
    UpdateStatus u;
    u.state = jsonString(o, "state", u.state);
    u.currentVersion = jsonString(o, "currentVersion");
    if (jsonHas(o, "availableVersion")) u.availableVersion = jsonString(o, "availableVersion");
    if (jsonHas(o, "notes")) u.notes = jsonString(o, "notes");
    u.mandatory = jsonBool(o, "mandatory");
    if (jsonHas(o, "publishedAt")) u.publishedAt = jsonString(o, "publishedAt");
    u.hasSizeBytes = jsonHas(o, "sizeBytes");
    u.sizeBytes = jsonU64(o, "sizeBytes");
    u.hasProgress = jsonHas(o, "progress");
    u.progress = jsonDouble(o, "progress");
    if (jsonHas(o, "error")) u.error = jsonString(o, "error");
    if (jsonHas(o, "mode")) u.mode = jsonString(o, "mode");
    u.hasCheckedAt = jsonHas(o, "checkedAtMs");
    u.checkedAtMs = jsonU64(o, "checkedAtMs");
    if (jsonHas(o, "manifestUrl")) u.manifestUrl = jsonString(o, "manifestUrl");
    return u;
}

EngineInfo EngineInfo::fromJson(const QJsonObject &o) {
    EngineInfo e;
    e.pid = static_cast<quint32>(jsonU64(o, "pid"));
    e.startedMs = jsonU64(o, "startedMs");
    e.dataDir = jsonString(o, "dataDir");
    e.pipeName = jsonString(o, "pipeName");
    if (jsonHas(o, "obsVersion")) e.obsVersion = jsonString(o, "obsVersion");
    if (jsonHas(o, "pluginVersion")) e.pluginVersion = jsonString(o, "pluginVersion");
    e.updaterAvailable = jsonBool(o, "updaterAvailable");
    e.bridgeAvailable = jsonBool(o, "bridgeAvailable");
    if (jsonHas(o, "nodePath")) e.nodePath = jsonString(o, "nodePath");
    return e;
}

SessionSummary SessionSummary::fromJson(const QJsonObject &o) {
    SessionSummary s;
    s.id = jsonI64(o, "id");
    s.startedMs = jsonU64(o, "startedMs");
    s.hasEndedMs = jsonHas(o, "endedMs");
    s.endedMs = jsonU64(o, "endedMs");
    s.username = jsonString(o, "username");
    s.mode = jsonString(o, "mode");
    if (jsonHas(o, "endReason")) s.endReason = jsonString(o, "endReason");
    s.peakViewers = jsonU64(o, "peakViewers");
    s.viewers = jsonU64(o, "viewers");
    s.likes = jsonU64(o, "likes");
    s.hasTotalFollowers = jsonHas(o, "totalFollowers");
    s.totalFollowers = jsonU64(o, "totalFollowers");
    s.newFollowers = jsonU64(o, "newFollowers");
    s.gifts = jsonU64(o, "gifts");
    s.coins = jsonU64(o, "coins");
    s.eventsProcessed = jsonU64(o, "eventsProcessed");
    s.realEvents = jsonU64(o, "realEvents");
    s.simulatedEvents = jsonU64(o, "simulatedEvents");
    return s;
}

// ---------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------

ServerFrame parseServerFrame(const QByteArray &line) {
    ServerFrame frame;
    QByteArray trimmed = line;
    while (trimmed.endsWith('\n') || trimmed.endsWith('\r')) trimmed.chop(1);
    if (trimmed.trimmed().isEmpty()) {
        frame.typeName = QStringLiteral("<empty>");
        return frame;
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        frame.typeName = QStringLiteral("<invalid>");
        return frame;
    }
    frame.root = doc.object();
    frame.typeName = jsonString(frame.root, "type");
    if (frame.typeName == QLatin1String("welcome")) frame.type = ServerFrame::Welcome;
    else if (frame.typeName == QLatin1String("snapshot")) frame.type = ServerFrame::Snapshot;
    else if (frame.typeName == QLatin1String("stats")) frame.type = ServerFrame::Stats;
    else if (frame.typeName == QLatin1String("event")) frame.type = ServerFrame::EventMsg;
    else if (frame.typeName == QLatin1String("connection")) frame.type = ServerFrame::Connection;
    else if (frame.typeName == QLatin1String("config")) frame.type = ServerFrame::ConfigMsg;
    else if (frame.typeName == QLatin1String("update")) frame.type = ServerFrame::Update;
    else if (frame.typeName == QLatin1String("sessions")) frame.type = ServerFrame::Sessions;
    else if (frame.typeName == QLatin1String("command_result")) frame.type = ServerFrame::CommandResultMsg;
    else if (frame.typeName == QLatin1String("notice")) frame.type = ServerFrame::Notice;
    else if (frame.typeName == QLatin1String("resync")) frame.type = ServerFrame::Resync;
    else if (frame.typeName == QLatin1String("pong")) frame.type = ServerFrame::Pong;
    else if (frame.typeName == QLatin1String("error")) frame.type = ServerFrame::ErrorMsg;
    return frame;
}

QByteArray encodeClientFrame(const QJsonObject &obj) {
    QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    bytes.append('\n');
    return bytes;
}

QJsonObject makeHelloFrame(const QString &token, const QString &clientVersion, const QString &obsVersion) {
    QJsonObject o;
    o.insert(QStringLiteral("type"), QStringLiteral("hello"));
    o.insert(QStringLiteral("protocol"), kProtocolVersion);
    o.insert(QStringLiteral("token"), token);
    o.insert(QStringLiteral("client"), QStringLiteral("obs-plugin"));
    o.insert(QStringLiteral("clientVersion"), clientVersion);
    if (!obsVersion.isEmpty()) o.insert(QStringLiteral("obsVersion"), obsVersion);
    return o;
}

QJsonObject makeCommandFrame(const QString &id, const QString &name, const QJsonObject &args) {
    QJsonObject o;
    o.insert(QStringLiteral("type"), QStringLiteral("command"));
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("args"), args);
    return o;
}

} // namespace tld
