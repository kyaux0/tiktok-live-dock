#include "alerts-dock.h"

#include "../format.h"
#include "../theme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace tld {

namespace {
constexpr int kMaxCards = 30;

QString alertText(const Event &e) {
    if (e.kind == QLatin1String("comment")) return e.text;
    if (e.kind == QLatin1String("gift") && e.hasGift) {
        QString s = QStringLiteral("sent %1 \u00d7%2").arg(e.gift.name).arg(e.gift.repeatCount);
        if (e.gift.countedAmount > 0 && e.gift.coins > 0) s += QStringLiteral(" \u00b7 %1 coins").arg(formatNumber(e.gift.coins));
        return s;
    }
    if (e.kind == QLatin1String("follow")) return QStringLiteral("followed you");
    if (e.kind == QLatin1String("join")) return QStringLiteral("joined the LIVE");
    if (e.kind == QLatin1String("share")) return QStringLiteral("shared your LIVE");
    if (e.kind == QLatin1String("fan_club")) {
        return e.hasDetail && !e.detail.isEmpty() ? e.detail : QStringLiteral("Fan Club event");
    }
    if (e.kind == QLatin1String("like_milestone")) {
        return e.hasDetail && !e.detail.isEmpty() ? e.detail : QStringLiteral("Likes milestone reached");
    }
    return e.hasDetail ? e.detail : QString();
}

QString alertActor(const Event &e) {
    if (e.kind == QLatin1String("like_milestone")) return QStringLiteral("Milestone");
    if (!e.hasUser) return QStringLiteral("Viewer");
    return e.user.nickname.isEmpty() ? QStringLiteral("@%1").arg(e.user.id) : e.user.nickname;
}
} // namespace

AlertsDock::AlertsDock(AppState *state, QWidget *parent) : QWidget(parent), m_state(state) {
    setObjectName(QStringLiteral("TldRoot"));
    setStyleSheet(darkStyleSheet());
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(290);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout();
    header->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("Alerts"), this);
    title->setObjectName(QStringLiteral("Title"));
    header->addWidget(title);
    header->addStretch(1);
    m_clear = new QPushButton(QStringLiteral("Clear all"), this);
    m_clear->setObjectName(QStringLiteral("LinkButton"));
    m_clear->setCursor(Qt::PointingHandCursor);
    m_clear->setToolTip(QStringLiteral("Dismiss the alert cards shown here (does not change history)"));
    header->addWidget(m_clear);
    root->addLayout(header);

    // Filter chips, bound to saved alert settings.
    auto *chips1 = new QHBoxLayout();
    chips1->setSpacing(5);
    auto *chips2 = new QHBoxLayout();
    chips2->setSpacing(5);
    m_chipComments = makeChip(QStringLiteral("Chat"), QStringLiteral("Show chat alerts"));
    m_chipGifts = makeChip(QStringLiteral("Gifts"), QStringLiteral("Show gift alerts"));
    m_chipFollows = makeChip(QStringLiteral("Follows"), QStringLiteral("Show follow alerts"));
    m_chipJoins = makeChip(QStringLiteral("Joins"), QStringLiteral("Show join alerts"));
    m_chipShares = makeChip(QStringLiteral("Shares"), QStringLiteral("Show share alerts"));
    m_chipFanClub = makeChip(QStringLiteral("Fan Club"), QStringLiteral("Show Fan Club alerts"));
    m_chipMilestones = makeChip(QStringLiteral("Milestones"), QStringLiteral("Show like milestone alerts"));
    chips1->addWidget(m_chipComments);
    chips1->addWidget(m_chipGifts);
    chips1->addWidget(m_chipFollows);
    chips1->addWidget(m_chipJoins);
    chips1->addStretch(1);
    chips2->addWidget(m_chipShares);
    chips2->addWidget(m_chipFanClub);
    chips2->addWidget(m_chipMilestones);
    chips2->addStretch(1);
    root->addLayout(chips1);
    root->addLayout(chips2);

    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("Tiny"));
    root->addWidget(m_hint);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
    m_cardHost = new QWidget(scroll);
    m_cardHost->setStyleSheet(QStringLiteral("background: transparent;"));
    m_cardLayout = new QVBoxLayout(m_cardHost);
    m_cardLayout->setContentsMargins(0, 0, 2, 0);
    m_cardLayout->setSpacing(6);
    m_empty = new QLabel(QStringLiteral("Alerts will appear here when viewers chat, send gifts, follow, join, share, "
                                        "join your Fan Club, or reach a like milestone."),
                         m_cardHost);
    m_empty->setObjectName(QStringLiteral("Tiny"));
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_empty->setContentsMargins(6, 24, 6, 6);
    m_cardLayout->addWidget(m_empty);
    m_cardLayout->addStretch(1);
    scroll->setWidget(m_cardHost);
    root->addWidget(scroll, 1);

    connect(m_clear, &QPushButton::clicked, this, &AlertsDock::clearCards);
    for (QPushButton *chip : {m_chipComments, m_chipGifts, m_chipFollows, m_chipJoins, m_chipShares,
                              m_chipFanClub, m_chipMilestones}) {
        connect(chip, &QPushButton::toggled, this, [this](bool) { onChipToggled(); });
    }

    if (m_state) {
        connect(m_state, &AppState::eventReceived, this, &AlertsDock::onEvent);
        connect(m_state, &AppState::configChanged, this, &AlertsDock::applyConfig);
        connect(m_state, &AppState::snapshotChanged, this, &AlertsDock::applySnapshot);
    }
    applyConfig();
}

QPushButton *AlertsDock::makeChip(const QString &text, const QString &tip) {
    auto *chip = new QPushButton(text, this);
    chip->setObjectName(QStringLiteral("Chip"));
    chip->setCheckable(true);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setToolTip(tip + QStringLiteral(" (saved to Settings)"));
    return chip;
}

void AlertsDock::applySnapshot() {
    applyConfig();
    clearCards();
}

void AlertsDock::onChipToggled() {
    if (m_syncingChips || !m_state) return;
    if (!m_state->engineReady()) {
        applyConfig();
        return;
    }
    Config cfg = m_state->config();
    cfg.alerts.showComments = m_chipComments->isChecked();
    cfg.alerts.showGifts = m_chipGifts->isChecked();
    cfg.alerts.showFollows = m_chipFollows->isChecked();
    cfg.alerts.showJoins = m_chipJoins->isChecked();
    cfg.alerts.showShares = m_chipShares->isChecked();
    cfg.alerts.showFanClub = m_chipFanClub->isChecked();
    cfg.alerts.showLikeMilestones = m_chipMilestones->isChecked();
    m_state->saveConfig(cfg, [this](bool ok, const QString &error) {
        if (!ok) {
            m_hint->setText(QStringLiteral("Could not save alert filters: %1").arg(error));
        }
    });
}

void AlertsDock::applyConfig() {
    if (!m_state) return;
    const AlertConfig &a = m_state->config().alerts;
    m_syncingChips = true;
    {
        const QSignalBlocker b1(m_chipComments), b2(m_chipGifts), b3(m_chipFollows), b4(m_chipJoins),
            b5(m_chipShares), b6(m_chipFanClub), b7(m_chipMilestones);
        m_chipComments->setChecked(a.showComments);
        m_chipGifts->setChecked(a.showGifts);
        m_chipFollows->setChecked(a.showFollows);
        m_chipJoins->setChecked(a.showJoins);
        m_chipShares->setChecked(a.showShares);
        m_chipFanClub->setChecked(a.showFanClub);
        m_chipMilestones->setChecked(a.showLikeMilestones);
    }
    m_syncingChips = false;
    updateHint();
}

void AlertsDock::updateHint() {
    if (!m_state) return;
    const Config &cfg = m_state->config();
    const QString joinText = QStringLiteral("Join alerts hide after %1s").arg(cfg.alerts.joinAlertSeconds);
    const QString soundText = cfg.sound.globalEnabled ? QStringLiteral("Alert sounds on") : QStringLiteral("Alert sounds off");
    m_hint->setText(joinText + QStringLiteral(" \u00b7 ") + soundText + QStringLiteral(" \u00b7 click a filter to toggle it"));
}

void AlertsDock::onEvent(const Event &e) {
    if (!m_state) return;
    const AlertConfig &a = m_state->config().alerts;
    bool show = false;
    if (e.kind == QLatin1String("comment")) show = a.showComments;
    else if (e.kind == QLatin1String("gift")) {
        // Do not spam alerts for intermediate streak updates.
        const bool counted = !e.hasGift || !e.gift.streakable || e.gift.repeatEnd;
        show = a.showGifts && counted;
    } else if (e.kind == QLatin1String("follow")) show = a.showFollows;
    else if (e.kind == QLatin1String("join")) show = a.showJoins;
    else if (e.kind == QLatin1String("share")) show = a.showShares;
    else if (e.kind == QLatin1String("fan_club")) show = a.showFanClub;
    else if (e.kind == QLatin1String("like_milestone")) show = a.showLikeMilestones;
    if (!show) return;
    addCard(e);
}

void AlertsDock::addCard(const Event &e) {
    auto *card = new QFrame(m_cardHost);
    card->setObjectName(QStringLiteral("AlertCard"));
    card->setStyleSheet(QStringLiteral("QFrame#AlertCard { background-color:#171b24; border-top:1px solid #252c3b; "
                                       "border-right:1px solid #252c3b; border-bottom:1px solid #252c3b; "
                                       "border-left:3px solid %1; border-radius:6px; }")
                            .arg(kindColor(e.kind)));
    auto *layout = new QHBoxLayout(card);
    layout->setContentsMargins(8, 6, 6, 6);
    layout->setSpacing(7);

    auto *textCol = new QVBoxLayout();
    textCol->setSpacing(1);
    auto *head = new QLabel(card);
    const QString actor = alertActor(e);
    const QString src = sourceLabel(e.source);
    QString headHtml = QStringLiteral("<span style='color:%1; font-weight:700;'>%2</span>")
                           .arg(kindColor(e.kind), actor.toHtmlEscaped());
    if (!src.isEmpty()) {
        headHtml += QStringLiteral(" <span style='color:#0f1117; background-color:%1; font-size:7pt; font-weight:700;'> %2 </span>")
                        .arg(e.source == QLatin1String("simulated") ? QStringLiteral("#f5b84d") : QStringLiteral("#25f4ee"), src);
    }
    head->setText(headHtml);
    auto *body = new QLabel(alertText(e).toHtmlEscaped(), card);
    body->setWordWrap(true);
    body->setStyleSheet(QStringLiteral("color:#c8cfdd;"));
    textCol->addWidget(head);
    textCol->addWidget(body);
    layout->addLayout(textCol, 1);

    auto *metaCol = new QVBoxLayout();
    metaCol->setSpacing(1);
    auto *badge = new QLabel(kindBadge(e.kind), card);
    badge->setStyleSheet(QStringLiteral("color:%1; font-size:7pt; font-weight:700;").arg(kindColor(e.kind)));
    badge->setAlignment(Qt::AlignRight);
    auto *time = new QLabel(formatClock(e.timestampMs), card);
    time->setObjectName(QStringLiteral("Tiny"));
    time->setAlignment(Qt::AlignRight);
    auto *close = new QPushButton(QStringLiteral("\u00d7"), card);
    close->setObjectName(QStringLiteral("LinkButton"));
    close->setFixedSize(18, 18);
    close->setCursor(Qt::PointingHandCursor);
    close->setToolTip(QStringLiteral("Dismiss this alert"));
    close->setStyleSheet(QStringLiteral("QPushButton { background:transparent; border:none; color:#8d95a8; "
                                        "padding:0; font-size:11pt; } QPushButton:hover { color:#ffffff; }"));
    metaCol->addWidget(badge);
    metaCol->addWidget(time);
    metaCol->addWidget(close, 0, Qt::AlignRight);
    layout->addLayout(metaCol);

    connect(close, &QPushButton::clicked, this, [this, card]() { removeCard(card); });

    // Newest first, right below the (hidden) empty label and before the stretch.
    const int insertAt = 1;
    m_cardLayout->insertWidget(insertAt, card);
    m_cards.prepend(card);

    if (e.kind == QLatin1String("join") && m_state) {
        const int seconds = qBound(1, m_state->config().alerts.joinAlertSeconds, 60);
        QPointer<QWidget> guard(card);
        QTimer::singleShot(seconds * 1000, this, [this, guard]() {
            if (guard) removeCard(guard);
        });
    }

    while (m_cards.size() > kMaxCards) {
        QWidget *oldest = m_cards.takeLast();
        if (oldest) {
            m_cardLayout->removeWidget(oldest);
            oldest->deleteLater();
        }
    }
    updateEmptyState();
}

void AlertsDock::removeCard(QWidget *card) {
    if (!card) return;
    m_cards.removeAll(card);
    m_cardLayout->removeWidget(card);
    card->deleteLater();
    updateEmptyState();
}

void AlertsDock::clearCards() {
    for (QWidget *card : m_cards) {
        if (card) {
            m_cardLayout->removeWidget(card);
            card->deleteLater();
        }
    }
    m_cards.clear();
    updateEmptyState();
}

void AlertsDock::updateEmptyState() {
    const bool empty = m_cards.isEmpty();
    if (m_empty) m_empty->setVisible(empty);
    if (m_clear) m_clear->setEnabled(!empty);
}

} // namespace tld
