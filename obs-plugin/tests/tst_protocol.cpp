#include <QtTest>
#include <QtEndian>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>

#include "format.h"
#include "paths.h"
#include "protocol.h"
#include "engine-launcher.h"
#include "sound-player.h"

using namespace tld;

namespace {

QByteArray makePcmWav(quint16 channels, quint32 sampleRate, quint16 bits, const QByteArray &pcm) {
    QByteArray out;
    auto putU32 = [&out](quint32 v) {
        uchar b[4];
        qToLittleEndian(v, b);
        out.append(reinterpret_cast<const char *>(b), 4);
    };
    auto putU16 = [&out](quint16 v) {
        uchar b[2];
        qToLittleEndian(v, b);
        out.append(reinterpret_cast<const char *>(b), 2);
    };
    out.append("RIFF");
    putU32(static_cast<quint32>(36 + pcm.size()));
    out.append("WAVE");
    out.append("fmt ");
    putU32(16);
    putU16(1);
    putU16(channels);
    putU32(sampleRate);
    putU32(sampleRate * channels * (bits / 8));
    putU16(static_cast<quint16>(channels * (bits / 8)));
    putU16(bits);
    out.append("data");
    putU32(static_cast<quint32>(pcm.size()));
    out.append(pcm);
    return out;
}

QByteArray pcm16(std::initializer_list<qint16> samples) {
    QByteArray out;
    for (qint16 s : samples) {
        uchar b[2];
        qToLittleEndian(s, b);
        out.append(reinterpret_cast<const char *>(b), 2);
    }
    return out;
}

qint16 readS16(const QByteArray &pcm, int index) {
    return qFromLittleEndian<qint16>(reinterpret_cast<const uchar *>(pcm.constData() + index * 2));
}

class ScopedEnv {
public:
    explicit ScopedEnv(const char *name) : m_name(name), m_old(qgetenv(name)), m_had(qEnvironmentVariableIsSet(name)) {}
    ~ScopedEnv() { restore(); }
    void set(const QByteArray &value) {
        qputenv(m_name, value);
        m_changed = true;
    }
    void unset() {
        qunsetenv(m_name);
        m_changed = true;
    }
    void restore() {
        if (!m_changed) return;
        if (m_had) qputenv(m_name, m_old);
        else qunsetenv(m_name);
        m_changed = false;
    }

private:
    const char *m_name;
    QByteArray m_old;
    bool m_had;
    bool m_changed = false;
};

} // namespace

class TestProtocol : public QObject {
    Q_OBJECT

private slots:
    // Config
    void configDefaultsAndRoundTrip();
    void configFromPartialJsonKeepsDefaults();
    void configChangedFieldsRoundTrip();

    // Frames
    void serverFrameTypes_data();
    void serverFrameTypes();
    void serverFrameMalformed();
    void clientFrameEncoding();

    // Snapshot / events
    void snapshotParsing();
    void statsOptionalFields();
    void eventParsing();
    void sessionSummaryParsing();
    void updateStatusParsing();

    // Formatting
    void formatHelpers();
    void formatLabels();
    void updateStateTexts();

    // Paths
    void fnvVectors();
    void pipeName();
    void engineAndDataDirResolution();

    // Launcher
    void launchArguments();
    void launchArgumentsOmitEmpty();
    void launchMissingEngine();

    // WAV / sounds
    void parseWavAndVolume();
    void parseWav8Bit();
    void parseWavRejectsInvalid();
    void soundCueResolution();
};

void TestProtocol::configDefaultsAndRoundTrip() {
    Config c;
    QCOMPARE(c.schema, 1);
    QCOMPARE(c.connectorMode, QStringLiteral("live"));
    QVERIFY(c.autoReconnect);
    QCOMPARE(c.coinUsdValue, 0.005);
    QVERIFY(!c.sound.globalEnabled);
    QVERIFY(c.sound.joinAlertsEnabled);
    QVERIFY(!c.sound.follow.enabled);
    QVERIFY(!c.sound.gift.enabled);
    QVERIFY(!c.sound.likeMilestone.enabled);
    QCOMPARE(c.sound.follow.sound, QStringLiteral("chime"));
    QCOMPARE(c.sound.gift.sound, QStringLiteral("coin"));
    QCOMPARE(c.sound.likeMilestone.sound, QStringLiteral("pop"));
    QCOMPARE(c.sound.likeMilestoneValue, quint64(500));
    QVERIFY(c.alerts.showComments);
    QCOMPARE(c.alerts.joinAlertSeconds, 5);
    QCOMPARE(c.retention.maxStoredEvents, 50000);
    QVERIFY(c.updates.autoCheck);
    QVERIFY(c.updates.notify);
    QCOMPARE(c.updates.channel, QStringLiteral("stable"));
    QCOMPARE(c.updates.manifestBaseUrl, QStringLiteral(TLD_DEFAULT_MANIFEST_BASE_URL));
    QCOMPARE(c.logLevel, QStringLiteral("info"));

    const QJsonObject o = c.toJson();
    for (const char *key : {"schema", "username", "connectorMode", "autoReconnect", "coinUsdValue", "sound",
                            "alerts", "retention", "updates", "logLevel"}) {
        QVERIFY2(o.contains(QLatin1String(key)), key);
    }
    const QJsonObject sound = o.value(QStringLiteral("sound")).toObject();
    QVERIFY(sound.contains(QStringLiteral("globalEnabled")));
    QVERIFY(sound.contains(QStringLiteral("joinAlertsEnabled")));
    QVERIFY(sound.contains(QStringLiteral("likeMilestoneValue")));
    QVERIFY(sound.value(QStringLiteral("follow")).toObject().contains(QStringLiteral("enabled")));
    QVERIFY(sound.value(QStringLiteral("follow")).toObject().contains(QStringLiteral("volume")));
    QVERIFY(!sound.value(QStringLiteral("follow")).toObject().contains(QStringLiteral("customPath")));

    const Config back = Config::fromJson(o);
    QVERIFY(back == c);
}

void TestProtocol::configFromPartialJsonKeepsDefaults() {
    const QJsonObject partial = QJsonDocument::fromJson(R"({"username":"someone","coinUsdValue":0.01})").object();
    const Config c = Config::fromJson(partial);
    QCOMPARE(c.username, QStringLiteral("someone"));
    QCOMPARE(c.coinUsdValue, 0.01);
    QCOMPARE(c.connectorMode, QStringLiteral("live")); // default preserved
    QVERIFY(c.alerts.showGifts);
    QCOMPARE(c.sound.gift.sound, QStringLiteral("coin"));
    QCOMPARE(c.updates.manifestBaseUrl, QStringLiteral(TLD_DEFAULT_MANIFEST_BASE_URL));

    // Values parsed from JSON numbers/strings defensively.
    const QJsonObject weird = QJsonDocument::fromJson(
                                  R"({"coinUsdValue":"0.02","sound":{"likeMilestoneValue":"1000","joinAlertsEnabled":false},)"
                                  R"("alerts":{"joinAlertSeconds":"9"},"schema":"1"})")
                                  .object();
    const Config w = Config::fromJson(weird);
    QCOMPARE(w.coinUsdValue, 0.02);
    QCOMPARE(w.sound.likeMilestoneValue, quint64(1000));
    QVERIFY(!w.sound.joinAlertsEnabled);
    QCOMPARE(w.alerts.joinAlertSeconds, 9);
    QCOMPARE(w.schema, 1);
}

void TestProtocol::configChangedFieldsRoundTrip() {
    Config c;
    c.username = QStringLiteral("creator");
    c.connectorMode = QStringLiteral("simulator");
    c.autoReconnect = false;
    c.coinUsdValue = 0.0123;
    c.sound.globalEnabled = true;
    c.sound.joinAlertsEnabled = false;
    c.sound.follow = SoundCue{true, 0.25, QStringLiteral("custom"), QStringLiteral("C:/sounds/follow.wav")};
    c.sound.gift = SoundCue{false, 0.0, QStringLiteral("none"), QString()};
    c.sound.likeMilestone = SoundCue{true, 1.0, QStringLiteral("pop"), QString()};
    c.sound.likeMilestoneValue = 1000;
    c.alerts.showComments = false;
    c.alerts.showGifts = false;
    c.alerts.showFollows = false;
    c.alerts.showJoins = false;
    c.alerts.showShares = false;
    c.alerts.showFanClub = false;
    c.alerts.showLikeMilestones = false;
    c.alerts.joinAlertSeconds = 12;
    c.retention.eventRetentionDays = 7;
    c.retention.maxStoredEvents = 1000;
    c.retention.sessionRetentionDays = 365;
    c.updates.autoCheck = false;
    c.updates.notify = false;
    c.updates.channel = QStringLiteral("beta");
    c.updates.manifestBaseUrl = QStringLiteral("http://127.0.0.1:8080/repo");
    c.logLevel = QStringLiteral("debug");

    const QJsonObject o = c.toJson();
    const Config back = Config::fromJson(o);
    QVERIFY(back == c);
    QCOMPARE(back.sound.follow.customPath, QStringLiteral("C:/sounds/follow.wav"));
    QCOMPARE(back.sound.gift.customPath, QString());
    QVERIFY(o.value(QStringLiteral("sound")).toObject().value(QStringLiteral("follow")).toObject().contains(
        QStringLiteral("customPath")));
}

void TestProtocol::serverFrameTypes_data() {
    QTest::addColumn<QByteArray>("line");
    QTest::addColumn<int>("type");
    QTest::addColumn<QString>("name");

    QTest::newRow("welcome") << QByteArray(R"({"type":"welcome","protocol":1})") << int(ServerFrame::Welcome)
                             << "welcome";
    QTest::newRow("snapshot") << QByteArray(R"({"type":"snapshot","snapshot":{}})") << int(ServerFrame::Snapshot)
                              << "snapshot";
    QTest::newRow("stats") << QByteArray(R"({"type":"stats","stats":{}})") << int(ServerFrame::Stats) << "stats";
    QTest::newRow("event") << QByteArray(R"({"type":"event","event":{}})") << int(ServerFrame::EventMsg) << "event";
    QTest::newRow("connection") << QByteArray(R"({"type":"connection","connection":{}})")
                                << int(ServerFrame::Connection) << "connection";
    QTest::newRow("config") << QByteArray(R"({"type":"config","config":{},"apiKeySet":true})")
                            << int(ServerFrame::ConfigMsg) << "config";
    QTest::newRow("update") << QByteArray(R"({"type":"update","update":{}})") << int(ServerFrame::Update)
                            << "update";
    QTest::newRow("sessions") << QByteArray(R"({"type":"sessions","sessions":[]})") << int(ServerFrame::Sessions)
                              << "sessions";
    QTest::newRow("command_result") << QByteArray(R"({"type":"command_result","id":"c1","ok":true})")
                                    << int(ServerFrame::CommandResultMsg) << "command_result";
    QTest::newRow("notice") << QByteArray(R"({"type":"notice","level":"info","message":"hi"})")
                            << int(ServerFrame::Notice) << "notice";
    QTest::newRow("resync") << QByteArray(R"({"type":"resync","reason":"x"})") << int(ServerFrame::Resync)
                            << "resync";
    QTest::newRow("pong") << QByteArray(R"({"type":"pong","t":1})") << int(ServerFrame::Pong) << "pong";
    QTest::newRow("error") << QByteArray(R"({"type":"error","code":"c","message":"m"})") << int(ServerFrame::ErrorMsg)
                           << "error";
    QTest::newRow("unknown") << QByteArray(R"({"type":"future_message","x":1})") << int(ServerFrame::Unknown)
                             << "future_message";
}

void TestProtocol::serverFrameTypes() {
    QFETCH(QByteArray, line);
    QFETCH(int, type);
    QFETCH(QString, name);
    const ServerFrame f = parseServerFrame(line + "\r\n");
    QCOMPARE(int(f.type), type);
    QCOMPARE(f.typeName, name);
}

void TestProtocol::serverFrameMalformed() {
    QCOMPARE(parseServerFrame("").typeName, QStringLiteral("<empty>"));
    QCOMPARE(parseServerFrame("   \n").typeName, QStringLiteral("<empty>"));
    QCOMPARE(parseServerFrame("{not json").typeName, QStringLiteral("<invalid>"));
    QCOMPARE(parseServerFrame("[1,2,3]").typeName, QStringLiteral("<invalid>"));
    QCOMPARE(parseServerFrame("42").typeName, QStringLiteral("<invalid>"));
    // Valid JSON object without a type is unknown, not invalid.
    const ServerFrame noType = parseServerFrame(R"({"hello":1})");
    QCOMPARE(noType.type, ServerFrame::Unknown);
    QVERIFY(noType.typeName.isEmpty());
}

void TestProtocol::clientFrameEncoding() {
    const QJsonObject hello = makeHelloFrame(QStringLiteral("tok123"), QStringLiteral("4.0.0"), QStringLiteral("32.2.2"));
    QCOMPARE(jsonString(hello, "type"), QStringLiteral("hello"));
    QCOMPARE(hello.value(QStringLiteral("protocol")).toInt(), 1);
    QCOMPARE(jsonString(hello, "token"), QStringLiteral("tok123"));
    QCOMPARE(jsonString(hello, "client"), QStringLiteral("obs-plugin"));
    QCOMPARE(jsonString(hello, "clientVersion"), QStringLiteral("4.0.0"));
    QCOMPARE(jsonString(hello, "obsVersion"), QStringLiteral("32.2.2"));

    const QJsonObject helloNoObs = makeHelloFrame(QStringLiteral("t"), QStringLiteral("4.0.0"), QString());
    QVERIFY(!helloNoObs.contains(QStringLiteral("obsVersion")));

    const QByteArray encoded = encodeClientFrame(hello);
    QVERIFY(encoded.endsWith('\n'));
    QCOMPARE(encoded.count('\n'), 1);
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(encoded.trimmed(), &err);
    QCOMPARE(err.error, QJsonParseError::NoError);
    QCOMPARE(doc.object().value(QStringLiteral("token")).toString(), QStringLiteral("tok123"));

    QJsonObject args;
    args.insert(QStringLiteral("manual"), true);
    const QJsonObject cmd = makeCommandFrame(QStringLiteral("c7"), QStringLiteral("check_update"), args);
    QCOMPARE(jsonString(cmd, "type"), QStringLiteral("command"));
    QCOMPARE(jsonString(cmd, "id"), QStringLiteral("c7"));
    QCOMPARE(jsonString(cmd, "name"), QStringLiteral("check_update"));
    QCOMPARE(cmd.value(QStringLiteral("args")).toObject().value(QStringLiteral("manual")).toBool(), true);
}

void TestProtocol::snapshotParsing() {
    const QByteArray json = R"JSON({
        "type":"snapshot",
        "snapshot":{
            "engineVersion":"4.0.0",
            "protocol":1,
            "sessionId":"abc-123",
            "config":{"schema":1,"username":"creator","connectorMode":"live","autoReconnect":true,"coinUsdValue":0.005},
            "apiKeySet":true,
            "stats":{"viewers":1234,"likes":5678,"totalFollowers":9000,"newFollowers":12,"gifts":7,"coins":345,
                     "estimatedUsd":1.73,"peakViewers":2000,"sessionStartedMs":1000,"sessionDurationMs":3723000,
                     "eventsProcessed":420,"realEvents":400,"simulatedEvents":20,"likeMilestone":500,"coinUsdValue":0.005,
                     "topGifters":[{"userId":"u1","nickname":"Alice","coins":200},{"userId":"u2","nickname":"Bob","coins":145}],
                     "sessionActive":true},
            "connection":{"state":"connected","mode":"live","username":"creator","retryable":false,"attempt":0,
                          "connectedSinceMs":1770000000000,"roomId":"7300000000000000000"},
            "recentEvents":[
                {"id":"m:1","kind":"comment","timestampMs":1770000000001,"source":"real","user":{"id":"u1","nickname":"Alice"},"text":"hello"},
                {"id":"m:2","kind":"gift","timestampMs":1770000000002,"source":"simulated","user":{"id":"u2","nickname":"Bob"},
                 "gift":{"id":"5655","name":"Rose","repeatCount":3,"diamondCount":1,"countedAmount":3,"coins":3,"streakable":true,"repeatEnd":true}}
            ],
            "update":{"state":"available","currentVersion":"4.0.0","availableVersion":"4.1.0","notes":"Fixes",
                      "mandatory":false,"publishedAt":"2026-12-01T00:00:00Z","sizeBytes":12345,"checkedAtMs":1770000000003,
                      "manifestUrl":"https://example.invalid/stable.json"},
            "engine":{"pid":4242,"startedMs":1770000000000,"dataDir":"C:/data","pipeName":"tiktok-live-dock-v4-00000000",
                      "obsVersion":"32.2.2","pluginVersion":"4.0.0","updaterAvailable":true,"bridgeAvailable":true,
                      "nodePath":"C:/node/node.exe"}
        }
    })JSON";
    const ServerFrame f = parseServerFrame(json);
    QCOMPARE(f.type, ServerFrame::Snapshot);
    const QJsonObject snap = f.payload("snapshot");

    QCOMPARE(jsonString(snap, "engineVersion"), QStringLiteral("4.0.0"));
    QCOMPARE(jsonString(snap, "sessionId"), QStringLiteral("abc-123"));
    QVERIFY(jsonBool(snap, "apiKeySet"));

    const Config cfg = Config::fromJson(snap.value(QStringLiteral("config")).toObject());
    QCOMPARE(cfg.username, QStringLiteral("creator"));

    const StatsSnapshot s = StatsSnapshot::fromJson(snap.value(QStringLiteral("stats")).toObject());
    QCOMPARE(s.viewers, quint64(1234));
    QCOMPARE(s.likes, quint64(5678));
    QVERIFY(s.hasTotalFollowers);
    QCOMPARE(s.totalFollowers, quint64(9000));
    QCOMPARE(s.newFollowers, quint64(12));
    QCOMPARE(s.gifts, quint64(7));
    QCOMPARE(s.coins, quint64(345));
    QCOMPARE(s.estimatedUsd, 1.73);
    QCOMPARE(s.peakViewers, quint64(2000));
    QCOMPARE(s.sessionStartedMs, quint64(1000));
    QCOMPARE(s.sessionDurationMs, quint64(3723000));
    QCOMPARE(s.eventsProcessed, quint64(420));
    QCOMPARE(s.realEvents, quint64(400));
    QCOMPARE(s.simulatedEvents, quint64(20));
    QCOMPARE(s.likeMilestone, quint64(500));
    QCOMPARE(s.topGifters.size(), 2);
    QCOMPARE(s.topGifters[0].nickname, QStringLiteral("Alice"));
    QCOMPARE(s.topGifters[0].coins, quint64(200));
    QCOMPARE(s.topGifters[1].userId, QStringLiteral("u2"));
    QVERIFY(s.sessionActive);

    const ConnectionStatus c = ConnectionStatus::fromJson(snap.value(QStringLiteral("connection")).toObject());
    QCOMPARE(c.state, QStringLiteral("connected"));
    QVERIFY(c.isActive());
    QVERIFY(c.hasConnectedSince);
    QCOMPARE(c.connectedSinceMs, quint64(1770000000000));
    QCOMPARE(c.roomId, QStringLiteral("7300000000000000000"));
    QVERIFY(!c.hasNextRetry);

    const QJsonArray events = snap.value(QStringLiteral("recentEvents")).toArray();
    QCOMPARE(events.size(), 2);
    const Event e0 = Event::fromJson(events.at(0).toObject());
    QCOMPARE(e0.kind, QStringLiteral("comment"));
    QVERIFY(e0.hasUser);
    QCOMPARE(e0.user.nickname, QStringLiteral("Alice"));
    QVERIFY(e0.hasText);
    QCOMPARE(e0.text, QStringLiteral("hello"));
    QVERIFY(!e0.hasGift);

    const Event e1 = Event::fromJson(events.at(1).toObject());
    QCOMPARE(e1.kind, QStringLiteral("gift"));
    QCOMPARE(e1.source, QStringLiteral("simulated"));
    QVERIFY(e1.hasGift);
    QCOMPARE(e1.gift.name, QStringLiteral("Rose"));
    QCOMPARE(e1.gift.repeatCount, quint32(3));
    QCOMPARE(e1.gift.diamondCount, quint64(1));
    QCOMPARE(e1.gift.countedAmount, quint32(3));
    QCOMPARE(e1.gift.coins, quint64(3));
    QVERIFY(e1.gift.streakable);
    QVERIFY(e1.gift.repeatEnd);

    const UpdateStatus u = UpdateStatus::fromJson(snap.value(QStringLiteral("update")).toObject());
    QCOMPARE(u.state, QStringLiteral("available"));
    QCOMPARE(u.availableVersion, QStringLiteral("4.1.0"));
    QCOMPARE(u.notes, QStringLiteral("Fixes"));
    QVERIFY(u.hasSizeBytes);
    QCOMPARE(u.sizeBytes, quint64(12345));
    QVERIFY(u.hasCheckedAt);
    QCOMPARE(u.checkedAtMs, quint64(1770000000003));
    QVERIFY(!u.isBusy());
    QVERIFY(!u.hasProgress);

    const EngineInfo info = EngineInfo::fromJson(snap.value(QStringLiteral("engine")).toObject());
    QCOMPARE(info.pid, quint32(4242));
    QCOMPARE(info.dataDir, QStringLiteral("C:/data"));
    QCOMPARE(info.obsVersion, QStringLiteral("32.2.2"));
    QVERIFY(info.updaterAvailable);
    QVERIFY(info.bridgeAvailable);
    QCOMPARE(info.nodePath, QStringLiteral("C:/node/node.exe"));
}

void TestProtocol::statsOptionalFields() {
    const StatsSnapshot empty = StatsSnapshot::fromJson(QJsonObject());
    QCOMPARE(empty.viewers, quint64(0));
    QVERIFY(!empty.hasTotalFollowers);
    QCOMPARE(empty.likeMilestone, quint64(500));
    QCOMPARE(empty.coinUsdValue, 0.005);
    QVERIFY(empty.topGifters.isEmpty());
    QVERIFY(!empty.sessionActive);

    const QJsonObject nullTotal = QJsonDocument::fromJson(R"({"totalFollowers":null,"viewers":5})").object();
    const StatsSnapshot s = StatsSnapshot::fromJson(nullTotal);
    QVERIFY(!s.hasTotalFollowers);
    QCOMPARE(s.viewers, quint64(5));

    // Numbers sent as strings are tolerated (unsigned 64-bit values may exceed
    // the exact range of a JSON double).
    const QJsonObject strings = QJsonDocument::fromJson(R"({"likes":"9007199254740993","coins":"12"})").object();
    const StatsSnapshot str = StatsSnapshot::fromJson(strings);
    QCOMPARE(str.likes, quint64(9007199254740993ULL));
    QCOMPARE(str.coins, quint64(12));
}

void TestProtocol::eventParsing() {
    const Event e = Event::fromJson(QJsonDocument::fromJson(R"({
        "id":"s:1","kind":"like_milestone","timestampMs":123,"source":"derived","milestone":500,
        "likeCount":25,"totalLikes":500,"viewerCount":10,"totalFollowers":77,"detail":"500 likes reached"
    })").object());
    QCOMPARE(e.id, QStringLiteral("s:1"));
    QCOMPARE(e.kind, QStringLiteral("like_milestone"));
    QCOMPARE(e.timestampMs, quint64(123));
    QCOMPARE(e.source, QStringLiteral("derived"));
    QVERIFY(e.hasMilestone);
    QCOMPARE(e.milestone, quint64(500));
    QVERIFY(e.hasLikeCount);
    QCOMPARE(e.likeCount, quint64(25));
    QVERIFY(e.hasTotalLikes);
    QCOMPARE(e.totalLikes, quint64(500));
    QVERIFY(e.hasViewerCount);
    QCOMPARE(e.viewerCount, quint64(10));
    QVERIFY(e.hasTotalFollowers);
    QCOMPARE(e.totalFollowers, quint64(77));
    QVERIFY(e.hasDetail);
    QCOMPARE(e.detail, QStringLiteral("500 likes reached"));
    QVERIFY(!e.hasUser);
    QVERIFY(!e.hasGift);
    QVERIFY(!e.hasText);

    const Event d = Event::fromJson(QJsonObject());
    QCOMPARE(d.source, QStringLiteral("real"));
    QVERIFY(!d.hasMilestone);
    QVERIFY(!d.hasUser);
}

void TestProtocol::sessionSummaryParsing() {
    const SessionSummary s = SessionSummary::fromJson(QJsonDocument::fromJson(R"({
        "id":7,"startedMs":1000,"endedMs":61000,"username":"creator","mode":"simulator","endReason":"user_disconnect",
        "peakViewers":50,"viewers":42,"likes":100,"totalFollowers":5,"newFollowers":3,"gifts":2,"coins":20,
        "eventsProcessed":12,"realEvents":0,"simulatedEvents":12
    })").object());
    QCOMPARE(s.id, qint64(7));
    QCOMPARE(s.startedMs, quint64(1000));
    QVERIFY(s.hasEndedMs);
    QCOMPARE(s.endedMs, quint64(61000));
    QCOMPARE(s.username, QStringLiteral("creator"));
    QCOMPARE(s.mode, QStringLiteral("simulator"));
    QCOMPARE(s.endReason, QStringLiteral("user_disconnect"));
    QCOMPARE(s.peakViewers, quint64(50));
    QCOMPARE(s.newFollowers, quint64(3));
    QCOMPARE(s.coins, quint64(20));
    QCOMPARE(s.simulatedEvents, quint64(12));
    QVERIFY(s.hasTotalFollowers);

    const SessionSummary live = SessionSummary::fromJson(QJsonDocument::fromJson(R"({"id":8,"startedMs":500})").object());
    QVERIFY(!live.hasEndedMs);
    QVERIFY(!live.hasTotalFollowers);
    QCOMPARE(live.endedMs, quint64(0));
}

void TestProtocol::updateStatusParsing() {
    const UpdateStatus u = UpdateStatus::fromJson(QJsonDocument::fromJson(R"({
        "state":"downloading","currentVersion":"4.0.0","availableVersion":"4.1.0","progress":0.5,
        "sizeBytes":2048,"mode":"update_now","availableVersion_note":"ignored"
    })").object());
    QCOMPARE(u.state, QStringLiteral("downloading"));
    QVERIFY(u.isBusy());
    QVERIFY(u.hasProgress);
    QCOMPARE(u.progress, 0.5);
    QCOMPARE(u.mode, QStringLiteral("update_now"));
    QVERIFY(!u.hasCheckedAt);
    QVERIFY(u.hasSizeBytes);
    QCOMPARE(u.sizeBytes, quint64(2048));

    const UpdateStatus u2 = UpdateStatus::fromJson(QJsonDocument::fromJson(R"({"state":"failed","error":"bad signature","mode":"on_exit"})").object());
    QCOMPARE(u2.state, QStringLiteral("failed"));
    QVERIFY(!u2.isBusy());
    QCOMPARE(u2.error, QStringLiteral("bad signature"));
    QCOMPARE(u2.mode, QStringLiteral("on_exit"));
}

void TestProtocol::formatHelpers() {
    QCOMPARE(formatNumber(0), QStringLiteral("0"));
    QCOMPARE(formatNumber(1234567), QStringLiteral("1,234,567"));
    QCOMPARE(formatUsd(0.0), QStringLiteral("$0.00"));
    QCOMPARE(formatUsd(1.5), QStringLiteral("$1.50"));
    QCOMPARE(formatUsd(-1.0), QStringLiteral("$0.00"));
    QCOMPARE(formatDuration(0), QStringLiteral("0s"));
    QCOMPARE(formatDuration(59999), QStringLiteral("59s"));
    QCOMPARE(formatDuration(61000), QStringLiteral("1m 01s"));
    QCOMPARE(formatDuration(3723000), QStringLiteral("1h 02m 03s"));
    QCOMPARE(formatClock(0), QStringLiteral("--:--:--"));
    QCOMPARE(formatDateTime(0), QStringLiteral("--"));
    QCOMPARE(formatBytes(512), QStringLiteral("512 B"));
    QCOMPARE(formatBytes(2048), QStringLiteral("2.0 KB"));
    QCOMPARE(formatBytes(3 * 1024 * 1024), QStringLiteral("3.00 MB"));
    QVERIFY(!formatClock(1770000000000).isEmpty());
    QVERIFY(formatClock(1770000000000) != QStringLiteral("--:--:--"));
}

void TestProtocol::formatLabels() {
    QCOMPARE(kindLabel(QStringLiteral("comment")), QStringLiteral("Chat"));
    QCOMPARE(kindLabel(QStringLiteral("fan_club")), QStringLiteral("Fan Club"));
    QCOMPARE(kindLabel(QStringLiteral("like_milestone")), QStringLiteral("Milestone"));
    QCOMPARE(kindLabel(QStringLiteral("custom_thing")), QStringLiteral("custom_thing"));
    QCOMPARE(kindBadge(QStringLiteral("comment")), QStringLiteral("CHAT"));
    QCOMPARE(kindBadge(QStringLiteral("gift")), QStringLiteral("GIFT"));
    QCOMPARE(kindBadge(QStringLiteral("viewer_stats")), QStringLiteral("VIEW"));
    QVERIFY(kindColor(QStringLiteral("gift")).startsWith(QLatin1Char('#')));

    QCOMPARE(sourceLabel(QStringLiteral("real")), QString());
    QCOMPARE(sourceLabel(QStringLiteral("simulated")), QStringLiteral("SIMULATED"));
    QCOMPARE(sourceLabel(QStringLiteral("derived")), QStringLiteral("DERIVED"));

    QCOMPARE(connectionStateLabel(QStringLiteral("connected")), QStringLiteral("Connected"));
    QCOMPARE(connectionStateLabel(QStringLiteral("reconnecting")), QStringLiteral("Reconnecting"));
    QCOMPARE(connectionStateLabel(QStringLiteral("weird")), QStringLiteral("weird"));
    QCOMPARE(errorClassLabel(QStringLiteral("rate_limited")), QStringLiteral("Rate limited"));
    QCOMPARE(errorClassLabel(QStringLiteral("offline")), QStringLiteral("Streamer offline"));
    QCOMPARE(errorClassLabel(QStringLiteral("configuration")), QStringLiteral("Setup"));
    QCOMPARE(errorClassLabel(QStringLiteral("mystery")), QStringLiteral("mystery"));

    QCOMPARE(soundFileName(QStringLiteral("chime")), QStringLiteral("chime.wav"));
    QCOMPARE(soundFileName(QStringLiteral("pop")), QStringLiteral("pop.wav"));
    QCOMPARE(soundFileName(QStringLiteral("coin")), QStringLiteral("coin.wav"));
    QVERIFY(soundFileName(QStringLiteral("custom")).isEmpty());
    QVERIFY(soundFileName(QStringLiteral("none")).isEmpty());
}

void TestProtocol::updateStateTexts() {
    UpdateStatus u;
    QVERIFY(updateStateText(u).contains(QStringLiteral("not been checked")));
    u.state = QStringLiteral("checking");
    QVERIFY(updateStateText(u).contains(QStringLiteral("Checking")));
    u.state = QStringLiteral("up_to_date");
    u.currentVersion = QStringLiteral("4.0.0");
    QVERIFY(updateStateText(u).contains(QStringLiteral("4.0.0")));
    u.state = QStringLiteral("available");
    u.availableVersion = QStringLiteral("4.1.0");
    QVERIFY(updateStateText(u).contains(QStringLiteral("4.1.0")));
    QVERIFY(updateStateText(u).contains(QStringLiteral("4.0.0")));
    u.state = QStringLiteral("downloading");
    QVERIFY(updateStateText(u).contains(QStringLiteral("Downloading")));
    u.state = QStringLiteral("waiting_for_exit");
    QVERIFY(updateStateText(u).contains(QStringLiteral("after OBS closes")));
    u.state = QStringLiteral("ready_to_restart");
    QVERIFY(updateStateText(u).contains(QStringLiteral("Restart OBS")));
    u.state = QStringLiteral("installing");
    QVERIFY(updateStateText(u).contains(QStringLiteral("Installing")));
    u.state = QStringLiteral("done");
    QVERIFY(updateStateText(u).contains(QStringLiteral("installed")));
    u.state = QStringLiteral("failed");
    u.error = QStringLiteral("signature invalid");
    QVERIFY(updateStateText(u).contains(QStringLiteral("signature invalid")));
    u.error.clear();
    QVERIFY(updateStateText(u).contains(QStringLiteral("failed")));
}

void TestProtocol::fnvVectors() {
    QCOMPARE(fnv1a32(QByteArray("")), 0x811c9dc5u);
    QCOMPARE(fnv1a32(QByteArray("a")), 0xe40c292cu);
    QCOMPARE(fnv1a32(QByteArray("foobar")), 0xbf9cf968u);
}

void TestProtocol::pipeName() {
    ScopedEnv env("TLD_PIPE_NAME");
    env.unset();
    const QString name = defaultPipeName();
    QVERIFY(QRegularExpression(QStringLiteral("^tiktok-live-dock-v4-[0-9a-f]{8}$")).match(name).hasMatch());

    env.set("my-custom-pipe");
    QCOMPARE(defaultPipeName(), QStringLiteral("my-custom-pipe"));
}

void TestProtocol::engineAndDataDirResolution() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());

    {
        ScopedEnv engineEnv("TLD_ENGINE_PATH");
        ScopedEnv pluginDataEnv("TLD_PLUGIN_DATA_DIR");
        ScopedEnv dataEnv("TLD_DATA_DIR");
        ScopedEnv soundsEnv("TLD_SOUNDS_DIR");
        engineEnv.unset();
        pluginDataEnv.unset();
        dataEnv.unset();
        soundsEnv.unset();

        const QString enginePath = QDir(root).filePath(QStringLiteral("engine/tld-engine.exe"));
        QCOMPARE(resolvePluginDataDir(QDir(root).filePath(QStringLiteral("unrelated-dll-dir")), enginePath), root);
        QCOMPARE(resolveSoundsDir(root), root + QStringLiteral("/sounds"));
        QVERIFY(resolveSoundsDir(QString()).isEmpty());

        engineEnv.set(QDir::cleanPath(root + "/custom/tld-engine.exe").toUtf8());
        QCOMPARE(resolveEnginePath(QDir(root).filePath(QStringLiteral("dll"))),
                 QDir::cleanPath(root + "/custom/tld-engine.exe"));

        pluginDataEnv.set(QDir::cleanPath(root + "/pd").toUtf8());
        QCOMPARE(resolvePluginDataDir(QDir(root).filePath(QStringLiteral("dll")), enginePath),
                 QDir::cleanPath(root + "/pd"));

        dataEnv.set(QDir::cleanPath(root + "/data").toUtf8());
        QCOMPARE(dataDir(), QDir::cleanPath(root + "/data"));
        QCOMPARE(tokenFile(dataDir()), QDir::cleanPath(root + "/data/engine.token"));
        QCOMPARE(runtimeFile(dataDir()), QDir::cleanPath(root + "/data/runtime.json"));

        soundsEnv.set(QDir::cleanPath(root + "/snd").toUtf8());
        QCOMPARE(resolveSoundsDir(root), QDir::cleanPath(root + "/snd"));
    }
    {
        ScopedEnv engineEnv("TLD_ENGINE_PATH");
        ScopedEnv dataEnv("TLD_DATA_DIR");
        engineEnv.unset();
        dataEnv.unset();
        QVERIFY(!dataDir().isEmpty());
        QVERIFY(QDir::isAbsolutePath(dataDir()));
        // With no TLD_ENGINE_PATH and no installed engine at the default
        // locations, resolution returns an empty string rather than guessing.
        const QString resolved = resolveEnginePath(QDir(root).filePath(QStringLiteral("dll")));
        QVERIFY(resolved.isEmpty() || resolved.endsWith(QStringLiteral("tld-engine.exe")));
    }
}

void TestProtocol::launchArguments() {
    LaunchContext ctx;
    QVERIFY(!ctx.valid());
    ctx.enginePath = QStringLiteral("C:/ProgramData/obs-studio/plugins/tiktok-live-dock/engine/tld-engine.exe");
    ctx.obsPid = 1234;
    QVERIFY(ctx.valid());
    ctx.dataDir = QStringLiteral("C:/Users/Test/AppData/Local/TikTokLIVEDock");
    ctx.pipeName = QStringLiteral("tiktok-live-dock-v4-00000000");
    ctx.pluginDataDir = QStringLiteral("C:/ProgramData/obs-studio/plugins/tiktok-live-dock");
    ctx.obsExe = QStringLiteral("C:/Program Files/obs-studio/bin/64bit/obs64.exe");
    ctx.obsRoot = QStringLiteral("C:/Program Files/obs-studio");
    ctx.obsVersion = QStringLiteral("32.2.2");
    ctx.pluginVersion = QStringLiteral("4.0.0");

    const QStringList expected = {
        QStringLiteral("--data-dir"),        QStringLiteral("C:/Users/Test/AppData/Local/TikTokLIVEDock"),
        QStringLiteral("--pipe"),            QStringLiteral("tiktok-live-dock-v4-00000000"),
        QStringLiteral("--plugin-data-dir"), QStringLiteral("C:/ProgramData/obs-studio/plugins/tiktok-live-dock"),
        QStringLiteral("--parent-pid"),      QStringLiteral("1234"),
        QStringLiteral("--obs-pid"),         QStringLiteral("1234"),
        QStringLiteral("--obs-exe"),         QStringLiteral("C:/Program Files/obs-studio/bin/64bit/obs64.exe"),
        QStringLiteral("--obs-root"),        QStringLiteral("C:/Program Files/obs-studio"),
        QStringLiteral("--obs-version"),     QStringLiteral("32.2.2"),
        QStringLiteral("--plugin-version"),  QStringLiteral("4.0.0"),
    };
    QCOMPARE(buildEngineArgs(ctx), expected);
}

void TestProtocol::launchArgumentsOmitEmpty() {
    LaunchContext ctx;
    ctx.enginePath = QStringLiteral("C:/engine/tld-engine.exe");
    ctx.obsPid = 99;
    ctx.dataDir = QStringLiteral("C:/data");
    const QStringList args = buildEngineArgs(ctx);
    QCOMPARE(args, QStringList({QStringLiteral("--data-dir"), QStringLiteral("C:/data"), QStringLiteral("--parent-pid"),
                                QStringLiteral("99"), QStringLiteral("--obs-pid"), QStringLiteral("99"),
                                QStringLiteral("--plugin-version"), QStringLiteral("4.0.0")}));
    for (const QString &flag : {QStringLiteral("--pipe"), QStringLiteral("--obs-exe"), QStringLiteral("--obs-root"),
                                QStringLiteral("--obs-version"), QStringLiteral("--plugin-data-dir")}) {
        QVERIFY2(!args.contains(flag), qPrintable(flag));
    }
}

void TestProtocol::launchMissingEngine() {
    LaunchContext ctx;
    QString error;
    ctx.enginePath = QStringLiteral("Z:/definitely/not/here/tld-engine.exe");
    ctx.obsPid = 1;
    QVERIFY(!launchEngine(ctx, &error));
    QVERIFY(error.contains(QStringLiteral("not found")));

    error.clear();
    ctx.enginePath.clear();
    QVERIFY(!launchEngine(ctx, &error));
    QVERIFY(error.contains(QStringLiteral("not resolved")));
}

void TestProtocol::parseWavAndVolume() {
    const QByteArray pcm = pcm16({1000, -2000, 3000, -4000});
    const QByteArray wavBytes = makePcmWav(1, 8000, 16, pcm);

    WavData wav;
    QString error;
    QVERIFY2(parseWav(wavBytes, &wav, &error), qPrintable(error));
    QVERIFY(wav.isValid());
    QCOMPARE(wav.formatTag, quint16(1));
    QCOMPARE(wav.channels, quint16(1));
    QCOMPARE(wav.sampleRate, quint32(8000));
    QCOMPARE(wav.bitsPerSample, quint16(16));
    QCOMPARE(wav.pcm, pcm);
    QCOMPARE(wav.durationMs(), 0.5);

    applyVolumeToPcm(wav, 0.5);
    QCOMPARE(readS16(wav.pcm, 0), qint16(500));
    QCOMPARE(readS16(wav.pcm, 1), qint16(-1000));
    QCOMPARE(readS16(wav.pcm, 2), qint16(1500));
    QCOMPARE(readS16(wav.pcm, 3), qint16(-2000));

    // Volume is clamped and unity is a no-op.
    WavData unity;
    QVERIFY(parseWav(wavBytes, &unity));
    applyVolumeToPcm(unity, 1.0);
    QCOMPARE(unity.pcm, pcm);
    applyVolumeToPcm(unity, 5.0);
    QCOMPARE(unity.pcm, pcm);
    applyVolumeToPcm(unity, -1.0);
    QCOMPARE(readS16(unity.pcm, 0), qint16(0));

    // Stereo 44.1 kHz duration.
    const QByteArray stereoPcm = pcm16({100, 200, 300, 400, 500, 600, 700, 800});
    WavData stereo;
    QVERIFY(parseWav(makePcmWav(2, 44100, 16, stereoPcm), &stereo));
    QCOMPARE(stereo.channels, quint16(2));
    QVERIFY(qAbs(stereo.durationMs() - (stereoPcm.size() * 1000.0 / (44100.0 * 2.0 * 2.0))) < 1e-9);
}

void TestProtocol::parseWav8Bit() {
    QByteArray pcm;
    pcm.append(char(255)); // +127
    pcm.append(char(128)); // 0
    pcm.append(char(0));   // -128
    const QByteArray bytes = makePcmWav(1, 11025, 8, pcm);
    WavData wav;
    QVERIFY(parseWav(bytes, &wav));
    QVERIFY(wav.isValid());
    QCOMPARE(wav.bitsPerSample, quint16(8));
    applyVolumeToPcm(wav, 0.5);
    const auto sample = [&wav](int i) { return static_cast<quint8>(wav.pcm.at(i)); };
    QCOMPARE(sample(0), quint8(192)); // 128 + 127*0.5 = 191.5 → 192
    QCOMPARE(sample(1), quint8(128)); // 128 + 0
    QCOMPARE(sample(2), quint8(64));  // 128 - 128*0.5 = 64
}

void TestProtocol::parseWavRejectsInvalid() {
    WavData wav;
    QString error;
    const QByteArray pcm = pcm16({1, 2, 3, 4});
    const QByteArray good = makePcmWav(1, 8000, 16, pcm);

    QVERIFY(!parseWav(QByteArray(), &wav, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!parseWav("not a wav file at all, definitely not 44 bytes long", &wav, &error));
    QVERIFY(!parseWav(good.left(good.size() - 2), &wav, &error)); // chunk overruns end

    QByteArray badTag = good;
    badTag[20] = 3; // WAVE_FORMAT_IEEE_FLOAT (unsupported here)
    QVERIFY(!parseWav(badTag, &wav, &error));
    QVERIFY(error.contains(QStringLiteral("PCM")));

    QByteArray badChannels = good;
    badChannels[22] = 3; // 3 channels unsupported
    QVERIFY(!parseWav(badChannels, &wav, &error));

    QByteArray badRate = good;
    badRate[24] = 0;
    badRate[25] = 0;
    badRate[26] = 0;
    badRate[27] = 0; // 0 Hz
    QVERIFY(!parseWav(badRate, &wav, &error));

    // Extra chunks (LIST before data) are skipped correctly.
    QByteArray withList;
    withList.append("RIFF");
    {
        uchar b[4];
        qToLittleEndian<quint32>(static_cast<quint32>(good.size() + 12), b);
        withList.append(reinterpret_cast<const char *>(b), 4);
    }
    withList.append("WAVE");
    withList.append("LIST");
    {
        uchar b[4];
        qToLittleEndian<quint32>(4, b);
        withList.append(reinterpret_cast<const char *>(b), 4);
    }
    withList.append("INFO");
    withList.append(good.mid(12));
    WavData parsed;
    QVERIFY2(parseWav(withList, &parsed, &error), qPrintable(error));
    QCOMPARE(parsed.pcm, pcm);
}

void TestProtocol::soundCueResolution() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dir = QDir::cleanPath(temp.path());
    const QString chimePath = QDir(dir).filePath(QStringLiteral("chime.wav"));
    {
        QFile f(chimePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(makePcmWav(1, 8000, 16, pcm16({100, 200})));
    }

    QString error;
    SoundCue chime;
    chime.enabled = true;
    chime.sound = QStringLiteral("chime");
    QCOMPARE(SoundPlayer::resolveCuePath(chime, dir, &error), chimePath);

    SoundCue missingBuiltin = chime;
    missingBuiltin.sound = QStringLiteral("pop");
    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(missingBuiltin, dir, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("missing")));

    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(chime, QString(), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("Sounds folder")));

    SoundCue none;
    none.sound = QStringLiteral("none");
    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(none, dir, &error).isEmpty());
    QVERIFY(!error.isEmpty());

    SoundCue unknown;
    unknown.sound = QStringLiteral("bogus");
    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(unknown, dir, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("Unknown")));

    // Custom path must exist; absolute paths to WAV files are accepted.
    SoundCue custom;
    custom.sound = QStringLiteral("custom");
    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(custom, dir, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("No custom WAV")));
    custom.customPath = QDir(dir).filePath(QStringLiteral("does-not-exist.wav"));
    error.clear();
    QVERIFY(SoundPlayer::resolveCuePath(custom, dir, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("not found")));
    custom.customPath = chimePath;
    error.clear();
    QCOMPARE(SoundPlayer::resolveCuePath(custom, dir, &error), chimePath);

    // Playing a missing file fails cleanly instead of crashing.
    SoundPlayer player;
    player.setSoundsDir(dir);
    error.clear();
    QVERIFY(!player.playFile(QDir(dir).filePath(QStringLiteral("nope.wav")), 0.5, &error));
    QVERIFY(!error.isEmpty());
}

QTEST_GUILESS_MAIN(TestProtocol)
#include "tst_protocol.moc"
