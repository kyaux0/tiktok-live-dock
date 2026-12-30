#pragma once

#include "../app-state.h"

#include <QList>
#include <QPointer>
#include <QVector>
#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace tld {

// Live alert cards for the streamer: chat, gifts, follows, joins, shares,
// Fan Club and like milestones, filtered by the saved alert configuration.
class AlertsDock : public QWidget {
    Q_OBJECT
public:
    explicit AlertsDock(AppState *state, QWidget *parent = nullptr);

    int cardCount() const { return m_cards.size(); }

private slots:
    void onEvent(const tld::Event &event);
    void applyConfig();
    void applySnapshot();
    void clearCards();
    void onChipToggled();

private:
    void addCard(const Event &event);
    void removeCard(QWidget *card);
    void updateEmptyState();
    void updateHint();
    QPushButton *makeChip(const QString &text, const QString &tip);

    QPointer<AppState> m_state;
    QPushButton *m_chipComments = nullptr;
    QPushButton *m_chipGifts = nullptr;
    QPushButton *m_chipFollows = nullptr;
    QPushButton *m_chipJoins = nullptr;
    QPushButton *m_chipShares = nullptr;
    QPushButton *m_chipFanClub = nullptr;
    QPushButton *m_chipMilestones = nullptr;
    QLabel *m_hint = nullptr;
    QLabel *m_empty = nullptr;
    QPushButton *m_clear = nullptr;
    QWidget *m_cardHost = nullptr;
    QVBoxLayout *m_cardLayout = nullptr;
    QList<QPointer<QWidget>> m_cards; // newest first
    bool m_syncingChips = false;
};

} // namespace tld
