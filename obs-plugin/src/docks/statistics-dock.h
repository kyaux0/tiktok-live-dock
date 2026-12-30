#pragma once

#include "../app-state.h"
#include "../widgets.h"

#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

namespace tld {

class StatCard;

class StatisticsDock : public QWidget {
    Q_OBJECT
public:
    explicit StatisticsDock(AppState *state, QWidget *parent = nullptr);

private slots:
    void applySnapshot();
    void refreshStats();
    void refreshConnection();
    void refreshTransport();
    void tickDuration();

private:
    void rebuildGifters();

    QPointer<AppState> m_state;
    UpdateBanner *m_banner = nullptr;
    StatusPill *m_pill = nullptr;
    QLabel *m_username = nullptr;
    QLabel *m_subline = nullptr;
    StatCard *m_viewers = nullptr;
    StatCard *m_likes = nullptr;
    StatCard *m_followers = nullptr;
    StatCard *m_gifts = nullptr;
    StatCard *m_payout = nullptr;
    StatCard *m_duration = nullptr;
    StatCard *m_events = nullptr;
    QLabel *m_eventsSummary = nullptr;
    QWidget *m_giftersBody = nullptr;
    QVBoxLayout *m_giftersLayout = nullptr;
    QLabel *m_engineLabel = nullptr;
    QTimer m_durationTimer;
    qint64 m_statsReceivedAtMs = 0;
};

} // namespace tld
