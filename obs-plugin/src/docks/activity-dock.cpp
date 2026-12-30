#include "activity-dock.h"

#include "../format.h"
#include "../theme.h"

#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace tld {

namespace {
constexpr int kMaxRows = 200;

QString eventDetail(const Event &e) {
    if (e.kind == QLatin1String("comment")) return e.text;
    if (e.kind == QLatin1String("gift") && e.hasGift) {
        QString s = QStringLiteral("%1 \u00d7%2").arg(e.gift.name).arg(e.gift.repeatCount);
        if (e.gift.streakable && !e.gift.repeatEnd) {
            s += QStringLiteral(" \u00b7 streak in progress");
        } else if (e.gift.countedAmount > 0) {
            s += QStringLiteral(" \u00b7 %1 coins").arg(formatNumber(e.gift.coins));
        }
        return s;
    }
    if (e.kind == QLatin1String("follow")) return QStringLiteral("followed");
    if (e.kind == QLatin1String("join")) return QStringLiteral("joined the LIVE");
    if (e.kind == QLatin1String("share")) return QStringLiteral("shared the LIVE");
    if (e.kind == QLatin1String("fan_club")) {
        return e.hasDetail && !e.detail.isEmpty() ? e.detail : QStringLiteral("Fan Club event");
    }
    if (e.kind == QLatin1String("like_milestone")) {
        if (e.hasDetail && !e.detail.isEmpty()) return e.detail;
        return QStringLiteral("%1 likes reached").arg(formatNumber(e.hasMilestone ? e.milestone : 0));
    }
    if (e.kind == QLatin1String("viewer_stats")) {
        QStringList bits;
        if (e.hasViewerCount) bits << QStringLiteral("viewers %1").arg(formatNumber(e.viewerCount));
        if (e.hasTotalFollowers) bits << QStringLiteral("followers %1").arg(formatNumber(e.totalFollowers));
        if (e.hasTotalLikes) bits << QStringLiteral("likes %1").arg(formatNumber(e.totalLikes));
        return bits.join(QStringLiteral(" \u00b7 "));
    }
    if (e.hasDetail && !e.detail.isEmpty()) return e.detail;
    if (e.hasText && !e.text.isEmpty()) return e.text;
    return QStringLiteral("\u2014");
}

QString eventUser(const Event &e) {
    if (!e.hasUser) return QStringLiteral("\u2014");
    const QString name = e.user.nickname.isEmpty() ? e.user.id : e.user.nickname;
    return QStringLiteral("@%1").arg(name);
}

QColor sourceRowTint(const QString &source) {
    if (source == QLatin1String("simulated")) return QColor(245, 184, 77, 26);
    if (source == QLatin1String("derived")) return QColor(37, 244, 238, 16);
    return QColor(0, 0, 0, 0);
}
} // namespace

ActivityDock::ActivityDock(AppState *state, QWidget *parent) : QWidget(parent), m_state(state) {
    setObjectName(QStringLiteral("TldRoot"));
    setStyleSheet(darkStyleSheet());
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(320);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout();
    header->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("Activity"), this);
    title->setObjectName(QStringLiteral("Title"));
    header->addWidget(title);
    header->addStretch(1);

    m_filter = new QComboBox(this);
    m_filter->addItem(QStringLiteral("All events"), 0);
    m_filter->addItem(QStringLiteral("Chat"), 1);
    m_filter->addItem(QStringLiteral("Gifts"), 2);
    m_filter->addItem(QStringLiteral("Follows"), 3);
    m_filter->addItem(QStringLiteral("Joins"), 4);
    m_filter->addItem(QStringLiteral("Shares"), 5);
    m_filter->addItem(QStringLiteral("Fan Club"), 6);
    m_filter->addItem(QStringLiteral("Like milestones"), 7);
    m_filter->addItem(QStringLiteral("System & lifecycle"), 8);
    m_filter->setToolTip(QStringLiteral("Filter the Activity feed"));
    header->addWidget(m_filter);
    root->addLayout(header);

    auto *subRow = new QHBoxLayout();
    subRow->setSpacing(6);
    m_count = new QLabel(QStringLiteral("No events yet"), this);
    m_count->setObjectName(QStringLiteral("Tiny"));
    subRow->addWidget(m_count, 1);
    auto *legend = new QLabel(QStringLiteral("SIM = simulated test event"), this);
    legend->setObjectName(QStringLiteral("Tiny"));
    legend->setToolTip(QStringLiteral("Events tagged SIM come from the built-in simulator, never from TikTok. "
                                      "DERIVED events are computed by the engine (for example like milestones)."));
    subRow->addWidget(legend, 0);
    root->addLayout(subRow);

    m_table = new QTableWidget(0, 4, this);
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("Time"), QStringLiteral("Type"), QStringLiteral("User"), QStringLiteral("Detail")});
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
    m_table->horizontalHeader()->setHighlightSections(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 64);
    m_table->setColumnWidth(1, 96);
    m_table->setColumnWidth(2, 112);
    QFont tableFont = m_table->font();
    tableFont.setPointSizeF(8.5);
    m_table->setFont(tableFont);
    root->addWidget(m_table, 1);

    connect(m_filter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ActivityDock::onFilterChanged);

    if (m_state) {
        connect(m_state, &AppState::snapshotChanged, this, &ActivityDock::applySnapshot);
        connect(m_state, &AppState::eventReceived, this, &ActivityDock::onEvent);
    }
    applySnapshot();
}

bool ActivityDock::matchesFilter(const Event &event, int filterIndex) {
    switch (filterIndex) {
    case 1: return event.kind == QLatin1String("comment");
    case 2: return event.kind == QLatin1String("gift");
    case 3: return event.kind == QLatin1String("follow");
    case 4: return event.kind == QLatin1String("join");
    case 5: return event.kind == QLatin1String("share");
    case 6: return event.kind == QLatin1String("fan_club");
    case 7: return event.kind == QLatin1String("like_milestone");
    case 8:
        return event.kind == QLatin1String("connected") || event.kind == QLatin1String("disconnected") ||
               event.kind == QLatin1String("stream_end") || event.kind == QLatin1String("session_start") ||
               event.kind == QLatin1String("session_end") || event.kind == QLatin1String("system");
    default: return true;
    }
}

void ActivityDock::applySnapshot() {
    m_events.clear();
    if (m_state) {
        const QVector<Event> &recent = m_state->recentEvents();
        // Snapshot order is oldest -> newest; show newest first.
        for (int i = recent.size() - 1; i >= 0 && m_events.size() < kMaxRows; --i) {
            m_events.push_back(recent[i]);
        }
    }
    rebuildTable();
}

void ActivityDock::onEvent(const Event &event) {
    for (const Event &existing : m_events) {
        if (!event.id.isEmpty() && existing.id == event.id) return;
    }
    m_events.prepend(event);
    while (m_events.size() > kMaxRows) m_events.removeLast();

    const int filter = m_filter->currentData().toInt();
    if (matchesFilter(event, filter)) {
        m_table->insertRow(0);
        insertRow(0, event);
        // Remove any stale extra rows (bounded by kMaxRows).
        while (m_table->rowCount() > kMaxRows) m_table->removeRow(m_table->rowCount() - 1);
    }
    updateCount();
}

void ActivityDock::onFilterChanged() { rebuildTable(); }

void ActivityDock::rebuildTable() {
    const int filter = m_filter->currentData().toInt();
    m_table->setUpdatesEnabled(false);
    m_table->setRowCount(0);
    int row = 0;
    for (const Event &e : m_events) {
        if (!matchesFilter(e, filter)) continue;
        m_table->insertRow(row);
        insertRow(row, e);
        ++row;
    }
    m_table->setUpdatesEnabled(true);
    updateCount();
}

void ActivityDock::insertRow(int row, const Event &event) {
    const QColor tint = sourceRowTint(event.source);
    auto make = [&](const QString &text) {
        auto *item = new QTableWidgetItem(text);
        item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        if (tint.alpha() != 0) item->setBackground(tint);
        return item;
    };

    QTableWidgetItem *timeItem = make(formatClock(event.timestampMs));
    timeItem->setForeground(QColor(QStringLiteral("#8d95a8")));

    QString typeText = kindBadge(event.kind);
    const QString src = sourceLabel(event.source);
    if (!src.isEmpty()) typeText += QStringLiteral(" \u00b7 %1").arg(src == QLatin1String("SIMULATED") ? QStringLiteral("SIM")
                                                                                                         : QStringLiteral("DER"));
    QTableWidgetItem *typeItem = make(typeText);
    typeItem->setForeground(QColor(kindColor(event.kind)));
    typeItem->setToolTip(src == QLatin1String("SIMULATED")
                             ? QStringLiteral("Simulated test event generated by the built-in simulator \u2014 not from TikTok.")
                         : src == QLatin1String("DERIVED")
                             ? QStringLiteral("Derived event computed by the engine from real data (e.g. like milestone).")
                             : QStringLiteral("Real event data from the live connector."));
    QFont boldFont = typeItem->font();
    boldFont.setBold(true);
    boldFont.setPointSizeF(8.0);
    typeItem->setFont(boldFont);

    QTableWidgetItem *userItem = make(eventUser(event));
    userItem->setToolTip(event.hasUser ? QStringLiteral("User id: %1").arg(event.user.id) : QString());

    QTableWidgetItem *detailItem = make(eventDetail(event));
    detailItem->setToolTip(eventDetail(event));

    m_table->setItem(row, 0, timeItem);
    m_table->setItem(row, 1, typeItem);
    m_table->setItem(row, 2, userItem);
    m_table->setItem(row, 3, detailItem);
}

void ActivityDock::updateCount() {
    int shown = 0;
    const int filter = m_filter->currentData().toInt();
    for (const Event &e : m_events) {
        if (matchesFilter(e, filter)) ++shown;
    }
    if (m_events.isEmpty()) {
        m_count->setText(QStringLiteral("No events yet. Start monitoring from the Session dock."));
    } else if (shown == m_events.size()) {
        m_count->setText(QStringLiteral("Showing all %1 recent events").arg(m_events.size()));
    } else {
        m_count->setText(QStringLiteral("Showing %1 of %2 recent events").arg(shown).arg(m_events.size()));
    }
}

} // namespace tld
