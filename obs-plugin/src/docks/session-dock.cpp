#include "session-dock.h"

#include "../format.h"
#include "../paths.h"
#include "../theme.h"
#include "../widgets.h"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

namespace tld {

namespace {

QFrame *makePanel(QWidget *parent) {
    auto *panel = new QFrame(parent);
    panel->setObjectName(QStringLiteral("Panel"));
    return panel;
}

bool normalizeUserInput(const QString &raw, QString *out, QString *error) {
    QString user = raw.trimmed();
    while (user.startsWith(QLatin1Char('@'))) user.remove(0, 1);
    user = user.toLower();
    if (user.isEmpty()) {
        if (error) *error = QStringLiteral("Enter a TikTok username first.");
        return false;
    }
    if (user.size() < 2 || user.size() > 24) {
        if (error) *error = QStringLiteral("Username must be between 2 and 24 characters.");
        return false;
    }
    for (const QChar ch : user) {
        const bool ok = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
                        (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) || ch == QLatin1Char('_') ||
                        ch == QLatin1Char('.');
        if (!ok) {
            if (error) *error = QStringLiteral("Username may only contain letters, digits, '_' and '.'.");
            return false;
        }
    }
    if (out) *out = user;
    return true;
}

QTableWidgetItem *cell(const QString &text, const QString &tip = QString()) {
    auto *item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    if (!tip.isEmpty()) item->setToolTip(tip);
    return item;
}

} // namespace

SessionDock::SessionDock(AppState *state, QWidget *parent) : QWidget(parent), m_state(state) {
    setObjectName(QStringLiteral("TldRoot"));
    setStyleSheet(darkStyleSheet());
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(320);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("Session"), this);
    title->setObjectName(QStringLiteral("Title"));
    titleRow->addWidget(title);
    titleRow->addStretch(1);
    m_pill = new StatusPill(this);
    titleRow->addWidget(m_pill);
    root->addLayout(titleRow);

    // ----- Monitor control --------------------------------------------------
    {
        QFrame *panel = makePanel(this);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Monitor a LIVE"), panel));

        auto *row = new QHBoxLayout();
        row->setSpacing(6);
        m_username = new QLineEdit(panel);
        m_username->setPlaceholderText(QStringLiteral("TikTok username, without @"));
        m_username->setMaxLength(32);
        m_username->setClearButtonEnabled(true);
        m_mode = new QComboBox(panel);
        m_mode->addItem(QStringLiteral("Live connector"), QStringLiteral("live"));
        m_mode->addItem(QStringLiteral("Simulator (test events)"), QStringLiteral("simulator"));
        m_mode->setToolTip(QStringLiteral("Live reads real TikTok LIVE events. Simulator generates clearly-labelled "
                                          "test events and never contacts TikTok."));
        row->addWidget(m_username, 1);
        row->addWidget(m_mode, 0);
        v->addLayout(row);

        m_modeNote = new QLabel(panel);
        m_modeNote->setWordWrap(true);
        m_modeNote->setObjectName(QStringLiteral("Tiny"));
        m_modeNote->setText(QStringLiteral("Real mode: reads public TikTok LIVE events through the local connector. "
                                           "No TikTok password or login is needed."));
        v->addWidget(m_modeNote);

        auto *buttons = new QHBoxLayout();
        buttons->setSpacing(6);
        m_start = new QPushButton(QStringLiteral("Start monitoring"), panel);
        m_start->setObjectName(QStringLiteral("PrimaryButton"));
        m_stop = new QPushButton(QStringLiteral("Stop monitoring"), panel);
        m_stop->setObjectName(QStringLiteral("DangerButton"));
        buttons->addWidget(m_start, 1);
        buttons->addWidget(m_stop);
        v->addLayout(buttons);

        m_hint = new QLabel(panel);
        m_hint->setWordWrap(true);
        m_hint->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_hint->setStyleSheet(QStringLiteral("font-size:8pt; color:#8d95a8;"));
        m_hint->setVisible(false);
        v->addWidget(m_hint);
        root->addWidget(panel);

        connect(m_start, &QPushButton::clicked, this, &SessionDock::startMonitoring);
        connect(m_stop, &QPushButton::clicked, this, &SessionDock::stopMonitoring);
        connect(m_username, &QLineEdit::returnPressed, this, &SessionDock::startMonitoring);
        connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            const bool sim = m_mode->currentData().toString() == QLatin1String("simulator");
            m_modeNote->setText(sim ? QStringLiteral("Simulator mode: generates test events marked SIM for checking "
                                                     "your alerts and sounds. It never contacts TikTok.")
                                    : QStringLiteral("Real mode: reads public TikTok LIVE events through the local "
                                                     "connector. No TikTok password or login is needed."));
            m_modeNote->setStyleSheet(sim ? QStringLiteral("color:#f5b84d; font-size:8pt;")
                                          : QStringLiteral("color:#778096; font-size:8pt;"));
        });
    }

    // ----- Connection status ------------------------------------------------
    {
        QFrame *panel = makePanel(this);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(4);
        v->addWidget(makeSectionTitle(QStringLiteral("Connection"), panel));
        m_connTitle = new QLabel(QStringLiteral("Not monitoring"), panel);
        m_connTitle->setObjectName(QStringLiteral("ValueSmall"));
        m_connTitle->setWordWrap(true);
        m_connDetail = new QLabel(panel);
        m_connDetail->setWordWrap(true);
        m_connDetail->setStyleSheet(QStringLiteral("color:#c8cfdd;"));
        m_connDetail->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_connMeta = new QLabel(panel);
        m_connMeta->setWordWrap(true);
        m_connMeta->setObjectName(QStringLiteral("Tiny"));
        v->addWidget(m_connTitle);
        v->addWidget(m_connDetail);
        v->addWidget(m_connMeta);
        root->addWidget(panel);
    }

    // ----- Session history --------------------------------------------------
    {
        QFrame *panel = makePanel(this);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        auto *head = new QHBoxLayout();
        head->setSpacing(6);
        head->addWidget(makeSectionTitle(QStringLiteral("Session history"), panel));
        head->addStretch(1);
        m_historyCount = new QLabel(panel);
        m_historyCount->setObjectName(QStringLiteral("Tiny"));
        head->addWidget(m_historyCount);
        m_refresh = new QPushButton(QStringLiteral("Refresh"), panel);
        m_refresh->setObjectName(QStringLiteral("LinkButton"));
        m_refresh->setCursor(Qt::PointingHandCursor);
        head->addWidget(m_refresh);
        v->addLayout(head);

        m_table = new QTableWidget(0, 8, panel);
        m_table->setHorizontalHeaderLabels({QStringLiteral("Started"), QStringLiteral("Account"), QStringLiteral("Mode"),
                                            QStringLiteral("Duration"), QStringLiteral("Peak"), QStringLiteral("Likes"),
                                            QStringLiteral("Coins"), QStringLiteral("Events")});
        m_table->verticalHeader()->setVisible(false);
        m_table->verticalHeader()->setDefaultSectionSize(22);
        m_table->verticalHeader()->setMinimumSectionSize(20);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setSelectionMode(QAbstractItemView::SingleSelection);
        m_table->setShowGrid(false);
        m_table->setAlternatingRowColors(true);
        m_table->setWordWrap(false);
        m_table->setTextElideMode(Qt::ElideRight);
        m_table->setFocusPolicy(Qt::NoFocus);
        m_table->setMinimumHeight(150);
        m_table->horizontalHeader()->setHighlightSections(false);
        m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        for (int col = 2; col < 8; ++col) {
            m_table->horizontalHeader()->setSectionResizeMode(col, QHeaderView::ResizeToContents);
        }
        QFont tableFont = m_table->font();
        tableFont.setPointSizeF(8.5);
        m_table->setFont(tableFont);
        v->addWidget(m_table, 1);
        root->addWidget(panel, 1);

        connect(m_refresh, &QPushButton::clicked, this, &SessionDock::refreshSessions);
    }

    // ----- Stored data ------------------------------------------------------
    {
        QFrame *panel = makePanel(this);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Stored data"), panel));
        auto *row = new QHBoxLayout();
        row->setSpacing(6);
        m_clearEvents = new QPushButton(QStringLiteral("Clear event history"), panel);
        m_clearSessions = new QPushButton(QStringLiteral("Clear session history"), panel);
        m_clearEvents->setToolTip(QStringLiteral("Delete stored events (Activity feed and database). Settings and sessions are kept."));
        m_clearSessions->setToolTip(QStringLiteral("Delete stored session history. Events and settings are kept."));
        row->addWidget(m_clearEvents);
        row->addWidget(m_clearSessions);
        row->addStretch(1);
        v->addLayout(row);
        m_dataDir = new QLabel(panel);
        m_dataDir->setObjectName(QStringLiteral("Tiny"));
        m_dataDir->setWordWrap(true);
        m_dataDir->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_dataDir->setText(QStringLiteral("Data folder: %1").arg(QDir::toNativeSeparators(tld::dataDir())));
        v->addWidget(m_dataDir);
        root->addWidget(panel);

        connect(m_clearEvents, &QPushButton::clicked, this, &SessionDock::clearEvents);
        connect(m_clearSessions, &QPushButton::clicked, this, &SessionDock::clearSessions);
    }

    m_retryTimer = new QTimer(this);
    m_retryTimer->setInterval(500);
    connect(m_retryTimer, &QTimer::timeout, this, &SessionDock::tickRetry);

    if (m_state) {
        connect(m_state, &AppState::connectionChanged, this, &SessionDock::onConnectionChanged);
        connect(m_state, &AppState::snapshotChanged, this, &SessionDock::onSnapshotChanged);
        connect(m_state, &AppState::transportChanged, this, &SessionDock::onTransportChanged);
        connect(m_state, &AppState::sessionsChanged, this, &SessionDock::onSessionsChanged);
        connect(m_state, &AppState::eventReceived, this, &SessionDock::onEvent);
        connect(m_state, &AppState::configChanged, this, &SessionDock::onConfigChanged);
    }

    onConfigChanged();
    onConnectionChanged();
    refreshControls();
    rebuildTable();
    onTransportChanged();
}

void SessionDock::setHint(const QString &text, const QString &color) {
    m_hint->setText(text);
    m_hint->setStyleSheet(QStringLiteral("font-size:8pt; color:%1;").arg(color));
    m_hint->setVisible(!text.isEmpty());
}

void SessionDock::onConfigChanged() {
    if (!m_state) return;
    const Config &cfg = m_state->config();
    m_syncing = true;
    if (!m_username->hasFocus() && m_username->text().trimmed() != cfg.username) {
        m_username->setText(cfg.username);
    }
    const int idx = m_mode->findData(cfg.connectorMode);
    if (idx >= 0 && !m_mode->hasFocus()) m_mode->setCurrentIndex(idx);
    m_syncing = false;
    refreshControls();
}

void SessionDock::onSnapshotChanged() {
    if (m_state) {
        const QString dir = m_state->engineInfo().dataDir;
        m_dataDir->setText(QStringLiteral("Data folder: %1").arg(QDir::toNativeSeparators(dir.isEmpty() ? tld::dataDir() : dir)));
    }
    onConfigChanged();
    onConnectionChanged();
    rebuildTable();
}

void SessionDock::onTransportChanged() {
    refreshControls();
    onConnectionChanged();
}

void SessionDock::onSessionsChanged() { rebuildTable(); }

void SessionDock::onEvent(const Event &event) {
    if (event.kind == QLatin1String("session_end") || event.kind == QLatin1String("session_start")) {
        QTimer::singleShot(450, this, &SessionDock::refreshSessions);
    }
}

void SessionDock::refreshControls() {
    if (!m_state) return;
    const bool ready = m_state->engineReady();
    const bool active = m_state->connection().isActive();
    m_start->setEnabled(ready && !m_connectPending);
    m_start->setText(active ? QStringLiteral("Reconnect") : QStringLiteral("Start monitoring"));
    m_stop->setEnabled(ready && active && !m_connectPending);
    m_refresh->setEnabled(ready);
    m_clearEvents->setEnabled(ready);
    m_clearSessions->setEnabled(ready);
    m_username->setEnabled(ready);
    m_mode->setEnabled(ready);
}

void SessionDock::startMonitoring() {
    if (!m_state || !m_state->engineReady() || m_connectPending) return;
    QString user, error;
    if (!normalizeUserInput(m_username->text(), &user, &error)) {
        setHint(error, QStringLiteral("#ff8b8b"));
        m_username->setFocus();
        return;
    }
    m_username->setText(user);
    const QString mode = m_mode->currentData().toString();
    m_connectPending = true;
    refreshControls();
    setHint(QStringLiteral("Starting\u2026"), QStringLiteral("#8d95a8"));

    Config cfg = m_state->config();
    cfg.username = user;
    cfg.connectorMode = mode;
    auto finish = [this](bool ok, const QString &err) {
        m_connectPending = false;
        refreshControls();
        if (!ok) {
            setHint(QStringLiteral("Could not start monitoring: %1").arg(err), QStringLiteral("#ff8b8b"));
        } else {
            setHint(QString(), QStringLiteral("#8d95a8"));
        }
    };
    if (!m_state->saveConfig(cfg, [this, user, mode, finish](bool ok, const QString &err) {
            if (!ok) {
                finish(false, err);
                return;
            }
            if (!m_state || !m_state->connectMonitor(user, mode, finish)) {
                finish(false, QStringLiteral("the engine is not connected."));
            }
        })) {
        finish(false, QStringLiteral("the engine is not connected."));
    }
}

void SessionDock::stopMonitoring() {
    if (!m_state || !m_state->engineReady()) return;
    m_connectPending = true;
    refreshControls();
    if (!m_state->disconnectMonitor([this](bool ok, const QString &err) {
            m_connectPending = false;
            refreshControls();
            if (!ok) setHint(QStringLiteral("Could not stop monitoring: %1").arg(err), QStringLiteral("#ff8b8b"));
        })) {
        m_connectPending = false;
        refreshControls();
        setHint(QStringLiteral("Could not stop monitoring: the engine is not connected."), QStringLiteral("#ff8b8b"));
    }
}

void SessionDock::onConnectionChanged() {
    if (!m_state) return;
    const ConnectionStatus &c = m_state->connection();
    const bool ready = m_state->engineReady();

    if (!ready) {
        m_pill->setStatus(QStringLiteral("engine_offline"), QStringLiteral("ENGINE OFFLINE"));
        m_pill->setStatus(QStringLiteral("engine_offline"));
        m_connTitle->setText(QStringLiteral("Engine offline"));
        m_connDetail->setText(QStringLiteral("Waiting for the local engine process. Docks stay open and reconnect automatically."));
        m_connMeta->setText(QString());
        m_retryTimer->stop();
        refreshControls();
        return;
    }

    m_pill->setStatus(c.state);
    const QString mode = c.mode.isEmpty() ? m_state->config().connectorMode : c.mode;
    const bool sim = mode == QLatin1String("simulator");
    const QString user = c.username.isEmpty() ? m_state->config().username : c.username;

    QString title;
    QString detail;
    if (c.state == QLatin1String("connected")) {
        title = QStringLiteral("Connected to @%1").arg(user);
        QStringList bits;
        if (c.hasConnectedSince && c.connectedSinceMs != 0) {
            bits << QStringLiteral("Connected since %1").arg(formatClock(c.connectedSinceMs));
        }
        if (!c.roomId.isEmpty()) bits << QStringLiteral("Room %1").arg(c.roomId);
        detail = bits.join(QStringLiteral(" \u00b7 "));
    } else if (c.state == QLatin1String("connecting")) {
        title = QStringLiteral("Connecting to @%1\u2026").arg(user);
        detail = c.detail;
    } else if (c.state == QLatin1String("reconnecting")) {
        title = QStringLiteral("Reconnecting to @%1 (attempt %2)\u2026").arg(user).arg(qMax<quint32>(1, c.attempt));
        QStringList bits;
        if (!c.errorClass.isEmpty()) {
            bits << QStringLiteral("Last error: %1").arg(errorClassLabel(c.errorClass));
        }
        if (c.hasNextRetry) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 left = static_cast<qint64>(c.nextRetryMs) - now;
            if (left > 500) {
                bits << QStringLiteral("Next try in %1 s").arg((left + 999) / 1000);
            } else {
                bits << QStringLiteral("Retrying now\u2026");
            }
        }
        detail = bits.join(QStringLiteral(" \u00b7 "));
        if (!c.detail.isEmpty()) detail += QStringLiteral("\n") + c.detail;
    } else if (c.state == QLatin1String("error")) {
        title = QStringLiteral("Connection error for @%1").arg(user);
        QString err = c.errorClass.isEmpty() ? QStringLiteral("Unknown error") : errorClassLabel(c.errorClass);
        detail = c.detail.isEmpty() ? err : QStringLiteral("%1: %2").arg(err, c.detail);
        if (c.retryable) {
            detail += m_state->config().autoReconnect ? QStringLiteral("\nAutomatic reconnect is enabled.")
                                                      : QStringLiteral("\nAutomatic reconnect is disabled in Settings.");
        }
    } else if (c.state == QLatin1String("ended")) {
        title = QStringLiteral("LIVE stream ended");
        detail = c.detail.isEmpty() ? QStringLiteral("@%1 is no longer LIVE.").arg(user) : c.detail;
    } else {
        title = QStringLiteral("Not monitoring");
        detail = c.detail;
    }
    m_connTitle->setText(title);
    m_connDetail->setText(detail);
    m_connDetail->setVisible(!detail.isEmpty());

    QString meta;
    if (c.isActive() || c.state == QLatin1String("ended")) {
        meta = sim ? QStringLiteral("Simulator mode: events are generated locally and tagged SIM. Not from TikTok.")
                   : QStringLiteral("Live mode: real TikTok LIVE events via the local connector sidecar.");
        if (!sim && !m_state->engineInfo().bridgeAvailable && c.state != QLatin1String("connected")) {
            meta += QStringLiteral(" The connector runtime was not found by the engine.");
        }
    }
    m_connMeta->setText(meta);
    m_connMeta->setVisible(!meta.isEmpty());

    if (c.hasNextRetry && c.state == QLatin1String("reconnecting")) {
        if (!m_retryTimer->isActive()) m_retryTimer->start();
    } else {
        m_retryTimer->stop();
    }
    refreshControls();
}

void SessionDock::tickRetry() {
    if (!m_state || !m_state->engineReady() || !m_state->connection().hasNextRetry) {
        m_retryTimer->stop();
        return;
    }
    onConnectionChanged();
}

void SessionDock::refreshSessions() {
    if (m_state && m_state->engineReady()) m_state->requestSessions(50);
}

void SessionDock::rebuildTable() {
    const QVector<SessionSummary> sessions = m_state ? m_state->sessions() : QVector<SessionSummary>();
    m_table->setUpdatesEnabled(false);
    m_table->setRowCount(0);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    int row = 0;
    for (const SessionSummary &s : sessions) {
        m_table->insertRow(row);
        const quint64 end = s.hasEndedMs ? s.endedMs : static_cast<quint64>(qMax<qint64>(now, 0));
        const quint64 dur = end > s.startedMs ? end - s.startedMs : 0;
        const bool sim = s.mode == QLatin1String("simulator");

        auto *when = cell(formatDateTime(s.startedMs));
        auto *account = cell(s.username.isEmpty() ? QStringLiteral("\u2014") : QStringLiteral("@%1").arg(s.username));
        auto *mode = cell(sim ? QStringLiteral("SIM") : QStringLiteral("LIVE"),
                          sim ? QStringLiteral("Simulated session (test events)") : QStringLiteral("Real TikTok LIVE session"));
        mode->setForeground(sim ? QColor(QStringLiteral("#f5b84d")) : QColor(QStringLiteral("#3ddc97")));
        QFont bold = mode->font();
        bold.setBold(true);
        mode->setFont(bold);
        auto *duration = cell(s.hasEndedMs ? formatDuration(dur) : QStringLiteral("active"));
        auto *peak = cell(formatNumber(s.peakViewers));
        auto *likes = cell(formatNumber(s.likes));
        auto *coins = cell(formatNumber(s.coins), QStringLiteral("%1 gift(s)").arg(formatNumber(s.gifts)));
        auto *events = cell(formatNumber(s.eventsProcessed),
                            QStringLiteral("Real: %1 \u00b7 Simulated: %2")
                                .arg(formatNumber(s.realEvents), formatNumber(s.simulatedEvents)));

        const QString tip = QStringLiteral("Ended: %1\nReason: %2\nViewers: %3 \u00b7 Peak: %4\nNew followers: %5\nGifts: %6 (%7 coins)\nEvents: %8 (real %9, simulated %10)")
                                .arg(s.hasEndedMs ? formatDateTime(s.endedMs) : QStringLiteral("still active"),
                                     s.endReason.isEmpty() ? QStringLiteral("\u2014") : s.endReason,
                                     formatNumber(s.viewers), formatNumber(s.peakViewers), formatNumber(s.newFollowers),
                                     formatNumber(s.gifts), formatNumber(s.coins), formatNumber(s.eventsProcessed),
                                     formatNumber(s.realEvents), formatNumber(s.simulatedEvents));
        for (QTableWidgetItem *item : {when, account, mode, duration, peak, likes, coins, events}) {
            item->setToolTip(tip);
        }
        const int cols[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        QTableWidgetItem *items[8] = {when, account, mode, duration, peak, likes, coins, events};
        for (int i = 0; i < 8; ++i) m_table->setItem(row, cols[i], items[i]);
        ++row;
    }
    m_table->setUpdatesEnabled(true);
    m_historyCount->setText(sessions.isEmpty() ? QStringLiteral("none yet")
                                               : (sessions.size() == 1 ? QStringLiteral("1 session")
                                                                       : QStringLiteral("%1 sessions").arg(sessions.size())));
    m_refresh->setEnabled(m_state && m_state->engineReady());
}

void SessionDock::clearEvents() {
    if (!m_state || !m_state->engineReady()) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Clear event history"),
        QStringLiteral("Delete all stored events and the Activity feed?\n\nSession summaries and settings are kept."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    if (!m_state->clearHistory(QStringLiteral("events"), [this](bool ok, const QString &err) {
            setHint(ok ? QStringLiteral("Event history cleared.") : QStringLiteral("Could not clear events: %1").arg(err),
                    ok ? QStringLiteral("#8d95a8") : QStringLiteral("#ff8b8b"));
        })) {
        setHint(QStringLiteral("Could not clear events: the engine is not connected."), QStringLiteral("#ff8b8b"));
    }
}

void SessionDock::clearSessions() {
    if (!m_state || !m_state->engineReady()) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Clear session history"),
        QStringLiteral("Delete all stored session summaries?\n\nEvents and settings are kept."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    if (!m_state->clearHistory(QStringLiteral("sessions"), [this](bool ok, const QString &err) {
            setHint(ok ? QStringLiteral("Session history cleared.") : QStringLiteral("Could not clear sessions: %1").arg(err),
                    ok ? QStringLiteral("#8d95a8") : QStringLiteral("#ff8b8b"));
        })) {
        setHint(QStringLiteral("Could not clear sessions: the engine is not connected."), QStringLiteral("#ff8b8b"));
    }
}

} // namespace tld
