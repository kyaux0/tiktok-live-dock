#pragma once

#include "../app-state.h"

#include <QPointer>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

namespace tld {

class StatusPill;

// Monitor control + connection status + persisted session history.
class SessionDock : public QWidget {
    Q_OBJECT
public:
    explicit SessionDock(AppState *state, QWidget *parent = nullptr);

private slots:
    void onConnectionChanged();
    void onSnapshotChanged();
    void onTransportChanged();
    void onSessionsChanged();
    void onEvent(const tld::Event &event);
    void onConfigChanged();
    void startMonitoring();
    void stopMonitoring();
    void refreshSessions();
    void clearEvents();
    void clearSessions();
    void tickRetry();

private:
    void refreshControls();
    void rebuildTable();
    void setHint(const QString &text, const QString &color);

    QPointer<AppState> m_state;
    QLineEdit *m_username = nullptr;
    QComboBox *m_mode = nullptr;
    QLabel *m_modeNote = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QLabel *m_hint = nullptr;

    StatusPill *m_pill = nullptr;
    QLabel *m_connTitle = nullptr;
    QLabel *m_connDetail = nullptr;
    QLabel *m_connMeta = nullptr;

    QLabel *m_historyCount = nullptr;
    QLabel *m_historyEmpty = nullptr;
    QPushButton *m_refresh = nullptr;
    QTableWidget *m_table = nullptr;
    QPushButton *m_clearEvents = nullptr;
    QPushButton *m_clearSessions = nullptr;
    QLabel *m_dataDir = nullptr;

    QTimer *m_retryTimer = nullptr;
    bool m_syncing = false;
    bool m_connectPending = false;
};

} // namespace tld
