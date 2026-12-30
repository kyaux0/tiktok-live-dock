#include "statistics-dock.h"

#include "../format.h"
#include "../theme.h"

#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>

namespace tld {

StatisticsDock::StatisticsDock(AppState *state, QWidget *parent) : QWidget(parent), m_state(state) {
    setObjectName(QStringLiteral("TldRoot"));
    setStyleSheet(darkStyleSheet());
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(290);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    if (m_state) m_banner = new UpdateBanner(m_state, this);
    root->addWidget(m_banner);

    // Header
    auto *header = new QHBoxLayout();
    header->setSpacing(8);
    auto *titleCol = new QVBoxLayout();
    titleCol->setSpacing(1);
    auto *title = new QLabel(QStringLiteral("TikTok LIVE"), this);
    title->setObjectName(QStringLiteral("Title"));
    m_username = new QLabel(QStringLiteral("@\u2014"), this);
    m_username->setObjectName(QStringLiteral("LinkText"));
    titleCol->addWidget(title);
    titleCol->addWidget(m_username);
    m_pill = new StatusPill(this);
    header->addLayout(titleCol, 1);
    header->addWidget(m_pill, 0, Qt::AlignTop);
    root->addLayout(header);

    m_subline = new QLabel(this);
    m_subline->setObjectName(QStringLiteral("Tiny"));
    m_subline->setWordWrap(true);
    root->addWidget(m_subline);

    // Stat cards
    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(6);
    m_viewers = new StatCard(QStringLiteral("Viewers"), this);
    m_likes = new StatCard(QStringLiteral("Likes"), this);
    m_followers = new StatCard(QStringLiteral("Followers"), this);
    m_gifts = new StatCard(QStringLiteral("Gifts"), this);
    m_payout = new StatCard(QStringLiteral("Est. payout"), this);
    m_duration = new StatCard(QStringLiteral("Duration"), this);
    m_gifts->setAccent(QStringLiteral("#ffc857"));
    m_payout->setAccent(QStringLiteral("#3ddc97"));
    m_likes->setAccent(QStringLiteral("#fe2c55"));
    m_payout->setToolTip(QStringLiteral("Rough creator payout estimate based on the configured coin value. "
                                        "Not an official TikTok figure."));
    grid->addWidget(m_viewers, 0, 0);
    grid->addWidget(m_likes, 0, 1);
    grid->addWidget(m_followers, 1, 0);
    grid->addWidget(m_gifts, 1, 1);
    grid->addWidget(m_payout, 2, 0);
    grid->addWidget(m_duration, 2, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    root->addLayout(grid);

    // Top gifters panel
    auto *gifters = new QFrame(this);
    gifters->setObjectName(QStringLiteral("Panel"));
    auto *giftersOuter = new QVBoxLayout(gifters);
    giftersOuter->setContentsMargins(10, 8, 10, 8);
    giftersOuter->setSpacing(4);
    giftersOuter->addWidget(makeSectionTitle(QStringLiteral("Top gifters"), gifters));
    m_giftersBody = new QWidget(gifters);
    m_giftersLayout = new QVBoxLayout(m_giftersBody);
    m_giftersLayout->setContentsMargins(0, 0, 0, 0);
    m_giftersLayout->setSpacing(3);
    giftersOuter->addWidget(m_giftersBody);
    root->addWidget(gifters);

    // Events summary
    auto *eventsRow = new QHBoxLayout();
    eventsRow->setSpacing(6);
    m_events = new StatCard(QStringLiteral("Events"), this);
    m_events->setToolTip(QStringLiteral("Processed events this session. Real and simulated counts are tracked separately."));
    eventsRow->addWidget(m_events, 1);
    root->addLayout(eventsRow);
    m_eventsSummary = new QLabel(this);
    m_eventsSummary->setObjectName(QStringLiteral("Tiny"));
    m_eventsSummary->setWordWrap(true);
    root->addWidget(m_eventsSummary);

    root->addStretch(1);

    m_engineLabel = new QLabel(this);
    m_engineLabel->setObjectName(QStringLiteral("Tiny"));
    m_engineLabel->setWordWrap(true);
    root->addWidget(m_engineLabel);

    m_durationTimer.setInterval(1000);
    connect(&m_durationTimer, &QTimer::timeout, this, &StatisticsDock::tickDuration);

    if (m_state) {
        connect(m_state, &AppState::snapshotChanged, this, &StatisticsDock::applySnapshot);
        connect(m_state, &AppState::statsChanged, this, &StatisticsDock::refreshStats);
        connect(m_state, &AppState::connectionChanged, this, &StatisticsDock::refreshConnection);
        connect(m_state, &AppState::engineReadyChanged, this, [this](bool) { refreshTransport(); });
        connect(m_state, &AppState::transportChanged, this, &StatisticsDock::refreshTransport);
    }
    refreshTransport();
    refreshConnection();
    refreshStats();
}

void StatisticsDock::applySnapshot() {
    refreshStats();
    refreshConnection();
    refreshTransport();
}

void StatisticsDock::refreshTransport() {
    if (!m_state) {
        m_engineLabel->setText(QStringLiteral("Engine unavailable"));
        return;
    }
    QString text;
    if (m_state->engineReady()) {
        const EngineInfo &info = m_state->engineInfo();
        text = QStringLiteral("Engine v%1 \u00b7 IPC connected").arg(m_state->engineVersion());
        if (!info.bridgeAvailable) {
            text += QStringLiteral(" \u00b7 live connector runtime not found (Simulator still works)");
        }
    } else {
        switch (m_state->transportState()) {
        case EngineClient::State::Connecting:
            text = QStringLiteral("Starting engine\u2026");
            break;
        case EngineClient::State::Handshaking:
            text = QStringLiteral("Authenticating with engine\u2026");
            break;
        case EngineClient::State::Reconnecting:
            text = QStringLiteral("Engine offline \u2014 reconnecting\u2026");
            break;
        default:
            text = QStringLiteral("Engine stopped");
            break;
        }
    }
    m_engineLabel->setText(text);
}

void StatisticsDock::refreshConnection() {
    if (!m_state) return;
    const ConnectionStatus &c = m_state->connection();
    const Config &cfg = m_state->config();
    const bool engineReady = m_state->engineReady();

    const QString user = c.username.isEmpty() ? cfg.username : c.username;
    m_username->setText(user.isEmpty() ? QStringLiteral("@not configured") : QStringLiteral("@%1").arg(user));

    const QString mode = c.mode.isEmpty() ? cfg.connectorMode : c.mode;
    const bool simulator = mode == QLatin1String("simulator");
    QStringList parts;
    if (!engineReady) {
        m_pill->setStatus(QStringLiteral("engine_offline"), QStringLiteral("ENGINE OFFLINE"));
    } else {
        m_pill->setStatus(c.state);
    }
    parts << (simulator ? QStringLiteral("Simulator (test events)") : QStringLiteral("Live connector"));
    if (!c.roomId.isEmpty()) parts << QStringLiteral("Room %1").arg(c.roomId);
    m_subline->setText(parts.join(QStringLiteral(" \u00b7 ")));
    m_subline->setStyleSheet(simulator ? QStringLiteral("color:#f5b84d; font-size:8pt;")
                                       : QStringLiteral("color:#778096; font-size:8pt;"));
}

void StatisticsDock::refreshStats() {
    if (!m_state) return;
    m_statsReceivedAtMs = QDateTime::currentMSecsSinceEpoch();
    const StatsSnapshot &s = m_state->stats();

    m_viewers->setValue(formatNumber(s.viewers), QStringLiteral("Peak %1").arg(formatNumber(s.peakViewers)));
    m_likes->setValue(formatNumber(s.likes),
                      QStringLiteral("Milestone every %1").arg(formatNumber(s.likeMilestone)));
    if (s.hasTotalFollowers) {
        m_followers->setValue(formatNumber(s.totalFollowers),
                              QStringLiteral("+%1 new this session").arg(formatNumber(s.newFollowers)));
    } else {
        m_followers->setValue(QStringLiteral("\u2014"),
                              QStringLiteral("+%1 new this session").arg(formatNumber(s.newFollowers)));
    }
    m_gifts->setValue(formatNumber(s.gifts), QStringLiteral("%1 coins").arg(formatNumber(s.coins)));
    m_payout->setValue(formatUsd(s.estimatedUsd),
                       QStringLiteral("Estimate only \u00b7 %1 USD/coin").arg(QString::number(s.coinUsdValue, 'f', 4)));
    m_duration->setValue(formatDuration(s.sessionDurationMs),
                         s.sessionActive ? QStringLiteral("Session in progress") : QStringLiteral("Last session"));
    m_events->setValue(formatNumber(s.eventsProcessed),
                       QStringLiteral("%1 real \u00b7 %2 simulated")
                           .arg(formatNumber(s.realEvents), formatNumber(s.simulatedEvents)));

    if (s.sessionActive) {
        m_eventsSummary->setText(QStringLiteral("Monitoring since %1 \u00b7 source shown per event")
                                     .arg(formatClock(s.sessionStartedMs)));
        if (!m_durationTimer.isActive()) m_durationTimer.start();
    } else {
        m_eventsSummary->setText(QStringLiteral("No monitoring session is running. Start one from the Session dock."));
        m_durationTimer.stop();
    }
    rebuildGifters();
}

void StatisticsDock::tickDuration() {
    if (!m_state) return;
    const StatsSnapshot &s = m_state->stats();
    if (!s.sessionActive) {
        m_durationTimer.stop();
        return;
    }
    const qint64 elapsed = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - m_statsReceivedAtMs);
    m_duration->setValue(formatDuration(s.sessionDurationMs + static_cast<quint64>(elapsed)),
                         QStringLiteral("Session in progress"));
}

void StatisticsDock::rebuildGifters() {
    while (QLayoutItem *item = m_giftersLayout->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    const auto &gifters = m_state ? m_state->stats().topGifters : QVector<GifterTotal>();
    if (gifters.isEmpty()) {
        auto *empty = new QLabel(QStringLiteral("No gifts counted yet."), m_giftersBody);
        empty->setObjectName(QStringLiteral("Tiny"));
        m_giftersLayout->addWidget(empty);
        return;
    }
    int rank = 1;
    for (const GifterTotal &g : gifters) {
        auto *row = new QWidget(m_giftersBody);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        auto *rankLabel = new QLabel(QStringLiteral("#%1").arg(rank), row);
        rankLabel->setObjectName(QStringLiteral("Tiny"));
        rankLabel->setFixedWidth(20);
        auto *name = new QLabel(g.nickname.isEmpty() ? QStringLiteral("unknown") : g.nickname, row);
        name->setStyleSheet(QStringLiteral("color:#e6e9f0;"));
        auto *coins = new QLabel(QStringLiteral("%1 coins").arg(formatNumber(g.coins)), row);
        coins->setStyleSheet(QStringLiteral("color:#ffc857; font-weight:600;"));
        coins->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        layout->addWidget(rankLabel);
        layout->addWidget(name, 1);
        layout->addWidget(coins);
        m_giftersLayout->addWidget(row);
        ++rank;
    }
}

} // namespace tld
