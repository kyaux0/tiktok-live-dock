#pragma once

#include "app-state.h"

#include <QFrame>
#include <QLabel>
#include <QPointer>

class QProgressBar;
class QPushButton;

namespace tld {

// Small rounded status badge.
class StatusPill : public QLabel {
    Q_OBJECT
public:
    explicit StatusPill(QWidget *parent = nullptr);
    // `state` uses engine connection states plus "engine_offline".
    void setStatus(const QString &state, const QString &text = QString());
    void setPill(const QString &text, const QString &fg, const QString &bg, const QString &border);
};

// Stat tile: caption, big value, optional sub-caption.
class StatCard : public QFrame {
    Q_OBJECT
public:
    explicit StatCard(const QString &title, QWidget *parent = nullptr);
    void setValue(const QString &value, const QString &sub = QString());
    void setAccent(const QString &color);

private:
    QLabel *m_value = nullptr;
    QLabel *m_sub = nullptr;
};

// In-OBS update notification. Enforces the LIVE guard: "Update now" is
// disabled while OBS is streaming and re-checks the condition before sending
// the command to the engine.
class UpdateBanner : public QFrame {
    Q_OBJECT
public:
    explicit UpdateBanner(AppState *state, QWidget *parent = nullptr);
    void refresh();
    static bool shouldShow(const UpdateStatus &u, bool streaming, const QString &dismissedKey);

private:
    QPointer<AppState> m_state;
    QLabel *m_title = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_notes = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_updateNow = nullptr;
    QPushButton *m_onExit = nullptr;
    QPushButton *m_later = nullptr;
    QString m_dismissedKey;
};

QLabel *makeSectionTitle(const QString &text, QWidget *parent = nullptr);
QFrame *makeDivider(QWidget *parent = nullptr);
QString statusPillStyle(const QString &state);

} // namespace tld
