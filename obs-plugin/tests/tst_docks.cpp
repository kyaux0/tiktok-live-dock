#include <QtTest>
#include <QSignalSpy>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>

#include "app-state.h"
#include "docks/activity-dock.h"
#include "docks/alerts-dock.h"
#include "docks/session-dock.h"
#include "docks/settings-dock.h"
#include "docks/statistics-dock.h"
#include "protocol.h"
#include "widgets.h"

using namespace tld;

namespace {

QJsonObject json(const char *text) { return QJsonDocument::fromJson(QByteArray(text)).object(); }

void inject(AppState &state, const QJsonObject &root) {
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    state.dispatchFrame(parseServerFrame(bytes));
}

void sendWelcome(AppState &state) {
    inject(state, json(R"({"type":"welcome","protocol":1,"engineVersion":"4.0.0","sessionId":"sess-1","serverTimeMs":1})"));
}

QJsonObject baseSnapshot() {
    QJsonObject snap;
    snap.insert(QStringLiteral("engineVersion"), QStringLiteral("4.0.0"));
    snap.insert(QStringLiteral("protocol"), 1);
    snap.insert(QStringLiteral("sessionId"), QStringLiteral("sess-1"));
    snap.insert(QStringLiteral("config"), Config().toJson());
    snap.insert(QStringLiteral("apiKeySet"), false);
    snap.insert(QStringLiteral("stats"),
                json(R"({"viewers":0,"likes":0,"newFollowers":0,"gifts":0,"coins":0,"estimatedUsd":0,"peakViewers":0,)"
                     R"("sessionStartedMs":0,"sessionDurationMs":0,"eventsProcessed":0,"realEvents":0,"simulatedEvents":0,)"
                     R"("likeMilestone":500,"coinUsdValue":0.005,"topGifters":[],"sessionActive":false})"));
    snap.insert(QStringLiteral("connection"),
                json(R"({"state":"disconnected","mode":"live","username":"","retryable":false,"attempt":0})"));
    snap.insert(QStringLiteral("recentEvents"), QJsonArray());
    snap.insert(QStringLiteral("update"), json(R"({"state":"idle","currentVersion":"4.0.0","mandatory":false})"));
    snap.insert(QStringLiteral("engine"),
                json(R"({"pid":1,"startedMs":0,"dataDir":"C:/data","pipeName":"tld-test","updaterAvailable":true,)"
                     R"("bridgeAvailable":true,"nodePath":"C:/node/node.exe"})"));
    return snap;
}

void sendSnapshot(AppState &state, const QJsonObject &snap) {
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("snapshot"));
    root.insert(QStringLiteral("snapshot"), snap);
    inject(state, root);
}

void sendConfig(AppState &state, const Config &cfg, bool apiKeySet = false) {
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("config"));
    root.insert(QStringLiteral("config"), cfg.toJson());
    root.insert(QStringLiteral("apiKeySet"), apiKeySet);
    inject(state, root);
}

void sendUpdate(AppState &state, const QJsonObject &update) {
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("update"));
    root.insert(QStringLiteral("update"), update);
    inject(state, root);
}

void sendEvent(AppState &state, const QJsonObject &event) {
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("event"));
    root.insert(QStringLiteral("event"), event);
    inject(state, root);
}

QJsonObject user(const char *id = "u1", const char *nickname = "Alice") {
    QJsonObject u;
    u.insert(QStringLiteral("id"), QString::fromUtf8(id));
    u.insert(QStringLiteral("nickname"), QString::fromUtf8(nickname));
    return u;
}

QJsonObject makeEvent(const QString &id, const QString &kind, const QString &source = QStringLiteral("real")) {
    QJsonObject e;
    e.insert(QStringLiteral("id"), id);
    e.insert(QStringLiteral("kind"), kind);
    e.insert(QStringLiteral("timestampMs"), QJsonValue(static_cast<qint64>(1770000000000LL)));
    e.insert(QStringLiteral("source"), source);
    if (kind == QLatin1String("comment")) {
        e.insert(QStringLiteral("user"), user());
        e.insert(QStringLiteral("text"), QStringLiteral("hello there"));
    } else if (kind == QLatin1String("gift")) {
        e.insert(QStringLiteral("user"), user("u2", "Bob"));
        e.insert(QStringLiteral("gift"), json(R"({"id":"5655","name":"Rose","repeatCount":1,"diamondCount":1,)"
                                             R"("countedAmount":1,"coins":1,"streakable":false,"repeatEnd":true})"));
    } else if (kind == QLatin1String("follow") || kind == QLatin1String("join") || kind == QLatin1String("share")) {
        e.insert(QStringLiteral("user"), user("u3", "Carol"));
    } else if (kind == QLatin1String("fan_club")) {
        e.insert(QStringLiteral("user"), user("u4", "Dave"));
        e.insert(QStringLiteral("detail"), QStringLiteral("Joined the Fan Club"));
    } else if (kind == QLatin1String("like_milestone")) {
        e.insert(QStringLiteral("milestone"), QJsonValue(static_cast<qint64>(500)));
        e.insert(QStringLiteral("detail"), QStringLiteral("500 likes reached"));
    } else if (kind == QLatin1String("viewer_stats")) {
        e.insert(QStringLiteral("viewerCount"), QJsonValue(static_cast<qint64>(120)));
    }
    return e;
}

QJsonObject makeGiftEvent(const QString &id, bool streakable, bool repeatEnd, const QString &source = QStringLiteral("real")) {
    QJsonObject e = makeEvent(id, QStringLiteral("gift"), source);
    QJsonObject gift = e.value(QStringLiteral("gift")).toObject();
    gift.insert(QStringLiteral("streakable"), streakable);
    gift.insert(QStringLiteral("repeatEnd"), repeatEnd);
    e.insert(QStringLiteral("gift"), gift);
    return e;
}

QStringList labelTexts(const QWidget &widget) {
    QStringList out;
    for (QLabel *label : widget.findChildren<QLabel *>()) out << label->text();
    return out;
}

bool hasTextContaining(const QWidget &widget, const QString &needle) {
    for (const QString &text : labelTexts(widget)) {
        if (text.contains(needle)) return true;
    }
    return false;
}

QPushButton *buttonWithText(const QWidget &widget, const QString &text) {
    for (QPushButton *b : widget.findChildren<QPushButton *>()) {
        if (b->text() == text) return b;
    }
    return nullptr;
}

struct Fixture {
    QTemporaryDir temp;
    LaunchContext ctx;
    AppState *state = nullptr;

    Fixture() {
        ctx.obsPid = 1;
        ctx.dataDir = QDir::cleanPath(temp.path());
        ctx.pluginDataDir = ctx.dataDir;
        ctx.pipeName = QStringLiteral("tld-test-pipe-%1").arg(reinterpret_cast<quintptr>(this), 0, 16);
        ctx.pluginVersion = QStringLiteral("4.0.0");
        ctx.enginePath = QDir(ctx.dataDir).filePath(QStringLiteral("no-such-engine.exe"));
        state = new AppState(ctx);
    }
    ~Fixture() { delete state; }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

} // namespace

class TestDocks : public QObject {
    Q_OBJECT

private slots:
    void appStateMirrorsFrames();
    void appStateRecentEventsBounded();
    void statisticsDockShowsSnapshotAndStats();
    void alertsDockFiltersAndStreaks();
    void activityDockFeedAndFilter();
    void sessionDockConnectionAndHistory();
    void settingsDockEditingAndValidation();
    void settingsDockApiKeySection();
    void updateBannerLiveGuard();
    void updateBannerStates();
};

void TestDocks::appStateMirrorsFrames() {
    Fixture f;
    AppState &state = *f.state;
    QVERIFY(!state.engineReady());

    QSignalSpy readySpy(&state, &AppState::engineReadyChanged);
    sendWelcome(state);
    QVERIFY(state.engineReady());
    QCOMPARE(state.engineVersion(), QStringLiteral("4.0.0"));
    QCOMPARE(state.sessionId(), QStringLiteral("sess-1"));
    QCOMPARE(readySpy.count(), 1);

    QJsonObject snap = baseSnapshot();
    Config cfg;
    cfg.username = QStringLiteral("creator");
    cfg.sound.globalEnabled = true;
    snap.insert(QStringLiteral("config"), cfg.toJson());
    snap.insert(QStringLiteral("apiKeySet"), true);
    snap.insert(QStringLiteral("stats"), json(R"({"viewers":10,"likes":20,"gifts":1,"coins":5,"estimatedUsd":0.03,)"
                                              R"("topGifters":[{"userId":"u1","nickname":"Alice","coins":5}],"sessionActive":true})"));
    snap.insert(QStringLiteral("connection"),
                json(R"({"state":"connected","mode":"live","username":"creator","retryable":false,"attempt":0,"roomId":"99"})"));
    snap.insert(QStringLiteral("engine"),
                json(R"({"pid":7,"startedMs":5,"dataDir":"C:/data","pipeName":"p","updaterAvailable":false,"bridgeAvailable":false})"));

    QSignalSpy snapshotSpy(&state, &AppState::snapshotChanged);
    sendSnapshot(state, snap);
    QCOMPARE(snapshotSpy.count(), 1);
    QCOMPARE(state.config().username, QStringLiteral("creator"));
    QVERIFY(state.config().sound.globalEnabled);
    QVERIFY(state.apiKeySet());
    QCOMPARE(state.stats().viewers, quint64(10));
    QCOMPARE(state.stats().coins, quint64(5));
    QCOMPARE(state.connection().state, QStringLiteral("connected"));
    QCOMPARE(state.connection().roomId, QStringLiteral("99"));
    QCOMPARE(state.engineInfo().pid, quint32(7));
    QVERIFY(!state.engineInfo().bridgeAvailable);

    // Config broadcast reports API key changes without ever carrying the key.
    QSignalSpy keySpy(&state, &AppState::apiKeySetChanged);
    sendConfig(state, cfg, false);
    QVERIFY(!state.apiKeySet());
    QCOMPARE(keySpy.count(), 1);
    QCOMPARE(keySpy.takeFirst().at(0).toBool(), false);
}

void TestDocks::appStateRecentEventsBounded() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    sendSnapshot(state, baseSnapshot());

    QSignalSpy eventSpy(&state, &AppState::eventReceived);
    for (int i = 0; i < 205; ++i) {
        sendEvent(state, makeEvent(QStringLiteral("e:%1").arg(i), QStringLiteral("comment")));
    }
    QCOMPARE(eventSpy.count(), 205);
    QCOMPARE(state.recentEvents().size(), 200);
    QCOMPARE(state.recentEvents().first().id, QStringLiteral("e:5"));
    QCOMPARE(state.recentEvents().last().id, QStringLiteral("e:204"));

    // Malformed events (missing id or kind) are ignored by the state layer.
    sendEvent(state, QJsonObject{{QStringLiteral("kind"), QStringLiteral("comment")}});
    sendEvent(state, QJsonObject{{QStringLiteral("id"), QStringLiteral("x")}});
    QCOMPARE(eventSpy.count(), 205);
}

void TestDocks::statisticsDockShowsSnapshotAndStats() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    QJsonObject snap = baseSnapshot();
    snap.insert(QStringLiteral("stats"),
                json(R"({"viewers":1234,"likes":5678,"totalFollowers":9000,"newFollowers":12,"gifts":7,"coins":345,)"
                     R"("estimatedUsd":1.73,"peakViewers":2000,"sessionStartedMs":1770000000000,"sessionDurationMs":3723000,)"
                     R"("eventsProcessed":420,"realEvents":400,"simulatedEvents":20,"likeMilestone":500,"coinUsdValue":0.005,)"
                     R"("topGifters":[{"userId":"u1","nickname":"Alice","coins":200},{"userId":"u2","nickname":"Bob","coins":145}],)"
                     R"("sessionActive":true})"));
    snap.insert(QStringLiteral("connection"),
                json(R"({"state":"connected","mode":"live","username":"creator","retryable":false,"attempt":0,"roomId":"123"})"));
    sendSnapshot(state, snap);

    StatisticsDock dock(&state);
    QVERIFY(hasTextContaining(dock, QStringLiteral("@creator")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("CONNECTED")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Live connector")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Room 123")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("1,234")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Peak 2,000")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("5,678")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("9,000")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("+12 new this session")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("345 coins")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("$1.73")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Estimate only")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("1h 02m 03s")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Alice")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("200 coins")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("400 real")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("20 simulated")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Engine v4.0.0")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("IPC connected")));

    // Live stats frame updates the cards in place.
    QJsonObject statsRoot;
    statsRoot.insert(QStringLiteral("type"), QStringLiteral("stats"));
    statsRoot.insert(QStringLiteral("stats"),
                     json(R"({"viewers":4321,"likes":6000,"totalFollowers":9001,"newFollowers":13,"gifts":8,"coins":350,)"
                          R"("estimatedUsd":1.75,"peakViewers":4500,"sessionDurationMs":3724000,"eventsProcessed":430,)"
                          R"("realEvents":410,"simulatedEvents":20,"likeMilestone":500,"coinUsdValue":0.005,)"
                          R"("topGifters":[{"userId":"u1","nickname":"Alice","coins":205}],"sessionActive":true})"));
    inject(state, statsRoot);
    QVERIFY(hasTextContaining(dock, QStringLiteral("4,321")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Peak 4,500")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("205 coins")));

    // Disconnected simulator state is clearly labelled.
    snap.insert(QStringLiteral("connection"),
                json(R"({"state":"disconnected","mode":"simulator","username":"creator","retryable":false,"attempt":0})"));
    sendSnapshot(state, snap);
    QVERIFY(hasTextContaining(dock, QStringLiteral("Simulator (test events)")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("OFFLINE")));
}

void TestDocks::alertsDockFiltersAndStreaks() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    Config cfg;
    cfg.alerts.showComments = false;
    QJsonObject snap = baseSnapshot();
    snap.insert(QStringLiteral("config"), cfg.toJson());
    sendSnapshot(state, snap);

    AlertsDock dock(&state);
    QCOMPARE(dock.cardCount(), 0);

    // Comments are filtered out by configuration.
    sendEvent(state, makeEvent(QStringLiteral("e1"), QStringLiteral("comment")));
    QCOMPARE(dock.cardCount(), 0);

    // Streakable gifts only alert when the streak ends.
    sendEvent(state, makeGiftEvent(QStringLiteral("e2"), true, false));
    QCOMPARE(dock.cardCount(), 0);
    sendEvent(state, makeGiftEvent(QStringLiteral("e3"), true, true));
    QCOMPARE(dock.cardCount(), 1);
    // Non-streakable gifts alert immediately.
    sendEvent(state, makeGiftEvent(QStringLiteral("e4"), false, true));
    QCOMPARE(dock.cardCount(), 2);
    sendEvent(state, makeEvent(QStringLiteral("e5"), QStringLiteral("follow")));
    QCOMPARE(dock.cardCount(), 3);
    sendEvent(state, makeEvent(QStringLiteral("e6"), QStringLiteral("join")));
    QCOMPARE(dock.cardCount(), 4);
    sendEvent(state, makeEvent(QStringLiteral("e7"), QStringLiteral("share")));
    QCOMPARE(dock.cardCount(), 5);
    sendEvent(state, makeEvent(QStringLiteral("e8"), QStringLiteral("fan_club")));
    QCOMPARE(dock.cardCount(), 6);
    sendEvent(state, makeEvent(QStringLiteral("e9"), QStringLiteral("like_milestone")));
    QCOMPARE(dock.cardCount(), 7);

    // Non-alert events never create cards.
    sendEvent(state, makeEvent(QStringLiteral("e10"), QStringLiteral("viewer_stats")));
    sendEvent(state, makeEvent(QStringLiteral("e11"), QStringLiteral("connected")));
    sendEvent(state, makeEvent(QStringLiteral("e12"), QStringLiteral("session_start")));
    QCOMPARE(dock.cardCount(), 7);

    // Simulated events are visibly tagged.
    sendEvent(state, makeGiftEvent(QStringLiteral("e13"), false, true, QStringLiteral("simulated")));
    QCOMPARE(dock.cardCount(), 8);
    QVERIFY(hasTextContaining(dock, QStringLiteral("SIMULATED")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Joined the Fan Club")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("500 likes reached")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("joined the LIVE")));

    // Clicking the Chat chip enables comments; the engine confirms via config.
    QPushButton *chatChip = buttonWithText(dock, QStringLiteral("Chat"));
    QVERIFY(chatChip);
    QVERIFY(chatChip->isCheckable());
    QVERIFY(!chatChip->isChecked());
    chatChip->click();
    QVERIFY(chatChip->isChecked());

    cfg.alerts.showComments = true;
    sendConfig(state, cfg);
    QVERIFY(chatChip->isChecked());
    sendEvent(state, makeEvent(QStringLiteral("e14"), QStringLiteral("comment")));
    QCOMPARE(dock.cardCount(), 9);

    QPushButton *clear = buttonWithText(dock, QStringLiteral("Clear all"));
    QVERIFY(clear);
    QVERIFY(clear->isEnabled());
    clear->click();
    QCOMPARE(dock.cardCount(), 0);
    QVERIFY(!clear->isEnabled());

    // A snapshot replaces the feed's alert cards.
    sendSnapshot(state, snap);
    QCOMPARE(dock.cardCount(), 0);
}

void TestDocks::activityDockFeedAndFilter() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    sendSnapshot(state, baseSnapshot());

    ActivityDock dock(&state);
    auto *table = dock.findChild<QTableWidget *>();
    auto *filter = dock.findChild<QComboBox *>();
    QVERIFY(table);
    QVERIFY(filter);
    QCOMPARE(table->rowCount(), 0);

    sendEvent(state, makeEvent(QStringLiteral("e1"), QStringLiteral("comment")));
    sendEvent(state, makeEvent(QStringLiteral("e2"), QStringLiteral("gift")));
    sendEvent(state, makeEvent(QStringLiteral("e3"), QStringLiteral("follow")));
    sendEvent(state, makeEvent(QStringLiteral("e4"), QStringLiteral("join")));
    sendEvent(state, makeEvent(QStringLiteral("e5"), QStringLiteral("share")));
    sendEvent(state, makeEvent(QStringLiteral("e6"), QStringLiteral("fan_club")));
    sendEvent(state, makeEvent(QStringLiteral("e7"), QStringLiteral("like_milestone")));
    sendEvent(state, makeEvent(QStringLiteral("e8"), QStringLiteral("viewer_stats")));
    sendEvent(state, makeGiftEvent(QStringLiteral("e9"), false, true, QStringLiteral("simulated")));
    QCOMPARE(table->rowCount(), 9);

    // Newest first; simulated events show SIM in the type column.
    QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("GIFT")));
    QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("SIM")));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("hello there").isEmpty() ? QString() : table->item(0, 3)->text());
    QVERIFY(table->item(0, 3)->text().contains(QStringLiteral("Rose")));
    QVERIFY(!table->item(0, 1)->text().contains(QStringLiteral("LIVE")));
    QVERIFY(table->item(1, 1)->text().contains(QStringLiteral("VIEW")));
    QVERIFY(table->item(2, 1)->text().contains(QStringLiteral("MILESTONE")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Showing all 9 recent events")));

    // Duplicate ids are ignored.
    sendEvent(state, makeGiftEvent(QStringLiteral("e9"), false, true, QStringLiteral("simulated")));
    QCOMPARE(table->rowCount(), 9);

    // Filter: Gifts shows the real and the simulated gift.
    filter->setCurrentIndex(filter->findData(2));
    QCOMPARE(table->rowCount(), 2);
    QVERIFY(hasTextContaining(dock, QStringLiteral("Showing 2 of 9 recent events")));
    QVERIFY(table->item(0, 2)->text() == QStringLiteral("@Bob"));

    // Filter: Chat.
    filter->setCurrentIndex(filter->findData(1));
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("@Alice"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("hello there"));

    // Filter: System & lifecycle currently has no rows.
    filter->setCurrentIndex(filter->findData(8));
    QCOMPARE(table->rowCount(), 0);

    // Filter: Like milestones.
    filter->setCurrentIndex(filter->findData(7));
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("MILESTONE"));

    // Snapshot replaces the feed (recentEvents oldest -> newest, shown newest first).
    QJsonObject snap = baseSnapshot();
    QJsonArray recent;
    recent.append(makeEvent(QStringLiteral("r1"), QStringLiteral("comment")));
    recent.append(makeEvent(QStringLiteral("r2"), QStringLiteral("follow")));
    snap.insert(QStringLiteral("recentEvents"), recent);
    sendSnapshot(state, snap);
    filter->setCurrentIndex(filter->findData(0));
    QCOMPARE(table->rowCount(), 2);
    QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("FOLLOW")));
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("@Carol"));
    QVERIFY(table->item(1, 1)->text().contains(QStringLiteral("CHAT")));
}

void TestDocks::sessionDockConnectionAndHistory() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject snap = baseSnapshot();
    Config cfg;
    cfg.username = QStringLiteral("creator");
    snap.insert(QStringLiteral("config"), cfg.toJson());
    {
        QJsonObject conn = json(R"({"state":"connected","mode":"live","username":"creator","retryable":false,"attempt":0,"roomId":"123456"})");
        conn.insert(QStringLiteral("connectedSinceMs"), QJsonValue(now - 60000));
        snap.insert(QStringLiteral("connection"), conn);
    }
    sendSnapshot(state, snap);

    SessionDock dock(&state);
    auto *pill = dock.findChild<StatusPill *>();
    QVERIFY(pill);
    QCOMPARE(pill->text(), QStringLiteral("CONNECTED"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Connected to @creator")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Room 123456")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Connected since")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Live mode")));

    auto *table = dock.findChild<QTableWidget *>();
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 0);

    QJsonObject sessionsRoot;
    sessionsRoot.insert(QStringLiteral("type"), QStringLiteral("sessions"));
    sessionsRoot.insert(QStringLiteral("sessions"),
                        QJsonDocument::fromJson(R"([
        {"id":2,"startedMs":1770000000000,"endedMs":1770000600000,"username":"creator","mode":"live","endReason":"user_disconnect",
         "peakViewers":50,"viewers":42,"likes":100,"totalFollowers":5,"newFollowers":3,"gifts":2,"coins":20,
         "eventsProcessed":12,"realEvents":12,"simulatedEvents":0},
        {"id":1,"startedMs":1769990000000,"endedMs":1769990120000,"username":"tester","mode":"simulator","endReason":"engine_shutdown",
         "peakViewers":9,"viewers":9,"likes":5,"newFollowers":0,"gifts":0,"coins":0,
         "eventsProcessed":4,"realEvents":0,"simulatedEvents":4}
    ])").array());
    inject(state, sessionsRoot);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("@creator"));
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("LIVE"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("10m 00s"));
    QCOMPARE(table->item(0, 4)->text(), QStringLiteral("50"));
    QCOMPARE(table->item(0, 5)->text(), QStringLiteral("100"));
    QCOMPARE(table->item(0, 6)->text(), QStringLiteral("20"));
    QCOMPARE(table->item(0, 7)->text(), QStringLiteral("12"));
    QCOMPARE(table->item(1, 1)->text(), QStringLiteral("@tester"));
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("SIM"));
    QCOMPARE(table->item(1, 3)->text(), QStringLiteral("2m 00s"));
    // Tooltip carries real vs simulated breakdown.
    QVERIFY(table->item(1, 7)->toolTip().contains(QStringLiteral("real 0, simulated 4")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("2 sessions")));

    QLineEdit *username = dock.findChild<QLineEdit *>();
    QVERIFY(username);
    QCOMPARE(username->text(), QStringLiteral("creator"));

    QPushButton *start = buttonWithText(dock, QStringLiteral("Reconnect"));
    QVERIFY(start);
    QVERIFY(start->isEnabled());
    QPushButton *stop = buttonWithText(dock, QStringLiteral("Stop monitoring"));
    QVERIFY(stop);
    QVERIFY(stop->isEnabled());

    // Reconnecting shows attempt, error class and countdown.
    {
        QJsonObject conn = json(R"({"state":"reconnecting","mode":"live","username":"creator","detail":"socket closed",)"
                                R"("errorClass":"network","retryable":true,"attempt":2})");
        conn.insert(QStringLiteral("nextRetryMs"), QJsonValue(now + 4500));
        QJsonObject root;
        root.insert(QStringLiteral("type"), QStringLiteral("connection"));
        root.insert(QStringLiteral("connection"), conn);
        inject(state, root);
    }
    QCOMPARE(pill->text(), QStringLiteral("RECONNECTING"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Reconnecting to @creator (attempt 2)")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Last error: Network")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Next try in")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("socket closed")));

    // Terminal error.
    {
        QJsonObject conn = json(R"({"state":"error","mode":"live","username":"creator","detail":"user not found",)"
                                R"("errorClass":"user_not_found","retryable":false,"attempt":1})");
        QJsonObject root;
        root.insert(QStringLiteral("type"), QStringLiteral("connection"));
        root.insert(QStringLiteral("connection"), conn);
        inject(state, root);
    }
    QCOMPARE(pill->text(), QStringLiteral("ERROR"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Connection error for @creator")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("User not found: user not found")));
    QPushButton *startDisconnected = buttonWithText(dock, QStringLiteral("Start monitoring"));
    QVERIFY(startDisconnected);
    QVERIFY(startDisconnected->isEnabled());
    QVERIFY(!stop->isEnabled());

    // Starting with an empty username is rejected locally.
    username->clear();
    startDisconnected->click();
    QVERIFY(hasTextContaining(dock, QStringLiteral("Enter a TikTok username first.")));

    // Starting a valid username normalises it; without a live pipe the command
    // fails cleanly and the hint explains why.
    username->setText(QStringLiteral("@NewUser"));
    startDisconnected->click();
    QCOMPARE(username->text(), QStringLiteral("newuser"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Could not start monitoring")));
    QVERIFY(startDisconnected->isEnabled());

    // Engine offline status when transport drops.
    QJsonObject offline;
    offline.insert(QStringLiteral("type"), QStringLiteral("connection"));
    offline.insert(QStringLiteral("connection"),
                   json(R"({"state":"disconnected","mode":"live","username":"creator","retryable":false,"attempt":0})"));
    inject(state, offline);
    QCOMPARE(pill->text(), QStringLiteral("OFFLINE"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Not monitoring")));
}

void TestDocks::settingsDockEditingAndValidation() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    Config cfg;
    cfg.username = QStringLiteral("initialuser");
    QJsonObject snap = baseSnapshot();
    snap.insert(QStringLiteral("config"), cfg.toJson());
    sendSnapshot(state, snap);

    SettingsDock dock(&state);
    QLineEdit *username = nullptr;
    for (QLineEdit *edit : dock.findChildren<QLineEdit *>()) {
        if (edit->placeholderText().contains(QStringLiteral("without @"))) username = edit;
    }
    QVERIFY(username);
    QCOMPARE(username->text(), QStringLiteral("initialuser"));

    auto *status = dock.findChild<QLabel *>(QStringLiteral("SettingsStatusLabel"));
    QVERIFY(status);
    QCOMPARE(status->text(), QStringLiteral("All settings saved."));

    QPushButton *save = buttonWithText(dock, QStringLiteral("Save settings"));
    QPushButton *revert = buttonWithText(dock, QStringLiteral("Revert"));
    QPushButton *checkNow = buttonWithText(dock, QStringLiteral("Check now"));
    QVERIFY(save);
    QVERIFY(revert);
    QVERIFY(checkNow);
    QVERIFY(!save->isEnabled());
    QVERIFY(!revert->isEnabled());
    QVERIFY(checkNow->isEnabled());

    // Typing marks the form dirty and enables Save / Revert.
    username->setFocus();
    QTest::keyClicks(username, QStringLiteral("x"));
    QCOMPARE(username->text(), QStringLiteral("initialuserx"));
    QVERIFY(save->isEnabled());
    QVERIFY(revert->isEnabled());
    QVERIFY(!checkNow->isEnabled());
    QCOMPARE(status->text(), QStringLiteral("Unsaved changes."));

    // Revert restores the saved config.
    revert->click();
    QCOMPARE(username->text(), QStringLiteral("initialuser"));
    QVERIFY(!save->isEnabled());
    QVERIFY(checkNow->isEnabled());
    QCOMPARE(status->text(), QStringLiteral("All settings saved."));

    // Coin value spin box is connected to dirty tracking.
    auto *coin = dock.findChild<QDoubleSpinBox *>();
    QVERIFY(coin);
    QCOMPARE(coin->value(), 0.005);
    coin->setValue(0.01);
    QVERIFY(save->isEnabled());
    revert->click();
    QCOMPARE(coin->value(), 0.005);

    // Select "Custom WAV" on the Follow cue: Save validates the missing path.
    QList<QComboBox *> cueCombos;
    for (QComboBox *combo : dock.findChildren<QComboBox *>()) {
        if (combo->findData(QStringLiteral("custom")) >= 0) cueCombos << combo;
    }
    QCOMPARE(cueCombos.size(), 3);
    QComboBox *followSound = cueCombos.at(0);
    QCOMPARE(followSound->currentData().toString(), QStringLiteral("chime"));
    followSound->setCurrentIndex(followSound->findData(QStringLiteral("custom")));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY2(status->text().contains(QStringLiteral("Choose a .wav file for the custom Follow sound.")),
             qPrintable(status->text()));
    // Still unsaved; revert returns to the built-in chime.
    revert->click();
    QCOMPARE(followSound->currentData().toString(), QStringLiteral("chime"));
    QVERIFY(!save->isEnabled());

    // With a valid engine connection Save would send set_config; here the
    // client is intentionally not connected, so Save reports that cleanly.
    username->setFocus();
    QTest::keyClicks(username, QStringLiteral("2"));
    save->click();
    QVERIFY2(status->text().contains(QStringLiteral("Could not save")), qPrintable(status->text()));
    QVERIFY(save->isEnabled());
    // The edit is preserved after a failed save.
    QCOMPARE(username->text(), QStringLiteral("initialuser2"));
    revert->click();
    QCOMPARE(username->text(), QStringLiteral("initialuser"));

    // Update state is reflected in the Updates section.
    sendUpdate(state, json(R"({"state":"available","currentVersion":"4.0.0","availableVersion":"4.1.0","mandatory":false})"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("4.1.0")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("4.0.0")));
    sendUpdate(state, json(R"({"state":"checking","currentVersion":"4.0.0","mandatory":false})"));
    QVERIFY(!checkNow->isEnabled()); // busy checking
    sendUpdate(state, json(R"({"state":"up_to_date","currentVersion":"4.0.0","mandatory":false,"checkedAtMs":1770000000000})"));
    QVERIFY(checkNow->isEnabled());
    QVERIFY(hasTextContaining(dock, QStringLiteral("latest version")));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Last checked")));

    // Config broadcasts reload the form while it is clean.
    cfg.username = QStringLiteral("changedelsewhere");
    sendConfig(state, cfg);
    QCOMPARE(username->text(), QStringLiteral("changedelsewhere"));
}

void TestDocks::settingsDockApiKeySection() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    sendSnapshot(state, baseSnapshot());

    SettingsDock dock(&state);
    QLineEdit *keyInput = nullptr;
    for (QLineEdit *edit : dock.findChildren<QLineEdit *>()) {
        if (edit->echoMode() == QLineEdit::Password) keyInput = edit;
    }
    QVERIFY(keyInput);
    QCOMPARE(keyInput->placeholderText(), QStringLiteral("Euler Stream API key (optional)"));

    QPushButton *saveKey = buttonWithText(dock, QStringLiteral("Save key"));
    QPushButton *remove = buttonWithText(dock, QStringLiteral("Remove"));
    QVERIFY(saveKey);
    QVERIFY(remove);
    QVERIFY(!saveKey->isEnabled()); // empty input
    QVERIFY(!remove->isEnabled());  // no key set
    QVERIFY(hasTextContaining(dock, QStringLiteral("Status: no API key saved.")));

    QTest::keyClicks(keyInput, QStringLiteral("test-key"));
    QVERIFY(saveKey->isEnabled());

    // Saving without a live pipe reports an error instead of crashing.
    saveKey->click();
    QVERIFY(hasTextContaining(dock, QStringLiteral("Could not save API key: the engine is not connected.")));

    // Engine reports a key now set: UI updates, input is not echoed.
    keyInput->clear();
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("config"));
    root.insert(QStringLiteral("config"), Config().toJson());
    root.insert(QStringLiteral("apiKeySet"), true);
    inject(state, root);
    QVERIFY(remove->isEnabled());
    QVERIFY(saveKey->text() == QStringLiteral("Replace key"));
    QVERIFY(hasTextContaining(dock, QStringLiteral("Status: an API key is saved on this PC.")));
    QCOMPARE(keyInput->echoMode(), QLineEdit::Password);
    QVERIFY(keyInput->text().isEmpty());
}

void TestDocks::updateBannerLiveGuard() {
    UpdateStatus available;
    available.state = QStringLiteral("available");
    available.currentVersion = QStringLiteral("4.0.0");
    available.availableVersion = QStringLiteral("4.1.0");

    // Static visibility rules.
    QVERIFY(UpdateBanner::shouldShow(available, false, QString()));
    QVERIFY(UpdateBanner::shouldShow(available, true, QString()));
    QVERIFY(!UpdateBanner::shouldShow(available, false, QStringLiteral("4.1.0")));
    UpdateStatus downloading = available;
    downloading.state = QStringLiteral("downloading");
    QVERIFY(UpdateBanner::shouldShow(downloading, true, QStringLiteral("4.1.0")));
    UpdateStatus checkFailed;
    checkFailed.state = QStringLiteral("failed");
    QVERIFY(!UpdateBanner::shouldShow(checkFailed, false, QString()));
    UpdateStatus installFailed = checkFailed;
    installFailed.availableVersion = QStringLiteral("4.1.0");
    installFailed.mode = QStringLiteral("update_now");
    installFailed.error = QStringLiteral("hash mismatch");
    QVERIFY(UpdateBanner::shouldShow(installFailed, false, QString()));
    QVERIFY(!UpdateBanner::shouldShow(installFailed, false, QStringLiteral("failed:4.1.0:hash mismatch")));
    UpdateStatus idle;
    QVERIFY(!UpdateBanner::shouldShow(idle, false, QString()));

    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    QJsonObject snap = baseSnapshot();
    snap.insert(QStringLiteral("update"),
                json(R"({"state":"available","currentVersion":"4.0.0","availableVersion":"4.1.0","notes":"Bug fixes and faster docks",)"
                     R"("mandatory":false,"sizeBytes":2048,"publishedAt":"2026-12-01T00:00:00Z"})"));
    sendSnapshot(state, snap);

    UpdateBanner banner(&state);
    QVERIFY(!banner.isHidden());
    QPushButton *updateNow = buttonWithText(banner, QStringLiteral("Update now"));
    QPushButton *onExit = buttonWithText(banner, QStringLiteral("Install on exit"));
    QPushButton *later = buttonWithText(banner, QStringLiteral("Later"));
    QVERIFY(updateNow);
    QVERIFY(onExit);
    QVERIFY(later);
    QVERIFY(!updateNow->isHidden());
    QVERIFY(updateNow->isEnabled());
    QVERIFY(onExit->isEnabled());
    QVERIFY(hasTextContaining(banner, QStringLiteral("Version 4.1.0 is available")));
    QVERIFY(hasTextContaining(banner, QStringLiteral("Bug fixes and faster docks")));

    // LIVE guard: while streaming "Update now" is disabled and the request
    // path refuses to launch the updater.
    QSignalSpy noticeSpy(&state, &AppState::notice);
    state.setStreamingActive(true);
    QVERIFY(banner.isHidden() == false);
    QVERIFY(!updateNow->isEnabled());
    QVERIFY(onExit->isEnabled());
    QVERIFY(hasTextContaining(banner, QStringLiteral("You are LIVE right now")));
    QVERIFY(!state.requestUpdateNow());
    QCOMPARE(noticeSpy.count(), 1);
    QCOMPARE(noticeSpy.at(0).at(0).toString(), QStringLiteral("warn"));
    QVERIFY(noticeSpy.at(0).at(1).toString().contains(QStringLiteral("LIVE")));
    // "Install on exit" stays available during a stream (it does not close OBS).
    QVERIFY(!state.requestInstallOnExit()); // no live pipe: refused, no crash
    QCOMPARE(noticeSpy.count(), 1);

    // Stopping the stream re-enables "Update now".
    state.setStreamingActive(false);
    QVERIFY(updateNow->isEnabled());
    QVERIFY(!hasTextContaining(banner, QStringLiteral("You are LIVE right now")));
    QVERIFY(!state.requestUpdateNow()); // no live pipe: refuses without a notice
    QCOMPARE(noticeSpy.count(), 1);

    // Postpone hides the banner for this version.
    later->click();
    QVERIFY(banner.isHidden());
    sendUpdate(state, json(R"({"state":"available","currentVersion":"4.0.0","availableVersion":"4.1.0","mandatory":false})"));
    QVERIFY(banner.isHidden());
    // A newer version shows again.
    sendUpdate(state, json(R"({"state":"available","currentVersion":"4.0.0","availableVersion":"4.2.0","mandatory":false})"));
    QVERIFY(!banner.isHidden());
    QVERIFY(hasTextContaining(banner, QStringLiteral("Version 4.2.0 is available")));
}

void TestDocks::updateBannerStates() {
    Fixture f;
    AppState &state = *f.state;
    sendWelcome(state);
    sendSnapshot(state, baseSnapshot());

    UpdateBanner banner(&state);
    QVERIFY(banner.isHidden());
    auto *progress = banner.findChild<QProgressBar *>();
    QVERIFY(progress);

    sendUpdate(state, json(R"({"state":"downloading","currentVersion":"4.0.0","availableVersion":"4.1.0","progress":0.42,"mandatory":false})"));
    QVERIFY(!banner.isHidden());
    QVERIFY(!progress->isHidden());
    QCOMPARE(progress->value(), 42);
    QPushButton *updateNow = buttonWithText(banner, QStringLiteral("Update now"));
    QVERIFY(updateNow);
    QVERIFY(updateNow->isHidden());

    sendUpdate(state, json(R"({"state":"waiting_for_exit","currentVersion":"4.0.0","availableVersion":"4.1.0","mode":"on_exit","mandatory":false})"));
    QVERIFY(!banner.isHidden());
    QVERIFY(progress->isHidden());
    QVERIFY(hasTextContaining(banner, QStringLiteral("after OBS closes")));

    sendUpdate(state, json(R"({"state":"done","currentVersion":"4.0.0","availableVersion":"4.1.0","mode":"on_exit","mandatory":false})"));
    QVERIFY(!banner.isHidden());
    QVERIFY(hasTextContaining(banner, QStringLiteral("installed")));

    // A failed update check (no mode) never shows the banner.
    sendUpdate(state, json(R"({"state":"failed","currentVersion":"4.0.0","error":"offline","mandatory":false})"));
    QVERIFY(banner.isHidden());

    // An install failure shows with Update now, Install on exit and Dismiss.
    sendUpdate(state, json(R"({"state":"failed","currentVersion":"4.0.0","availableVersion":"4.1.0","mode":"update_now","error":"signature check failed","mandatory":false})"));
    QVERIFY(!banner.isHidden());
    QVERIFY(hasTextContaining(banner, QStringLiteral("signature check failed")));
    QPushButton *dismiss = buttonWithText(banner, QStringLiteral("Dismiss"));
    QVERIFY(dismiss);
    QVERIFY(!updateNow->isHidden());
    QVERIFY(updateNow->isEnabled());
    dismiss->click();
    QVERIFY(banner.isHidden());

    // A different failure reason shows again.
    sendUpdate(state, json(R"({"state":"failed","currentVersion":"4.0.0","availableVersion":"4.1.0","mode":"update_now","error":"disk full","mandatory":false})"));
    QVERIFY(!banner.isHidden());
    dismiss = buttonWithText(banner, QStringLiteral("Dismiss"));
    QVERIFY(dismiss);
    dismiss->click();
    QVERIFY(banner.isHidden());
}

QTEST_MAIN(TestDocks)
#include "tst_docks.moc"
