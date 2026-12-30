#include "widgets.h"

#include "format.h"
#include "theme.h"

#include <QHBoxLayout>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace tld {

// ---------------------------------------------------------------------------
// StatusPill
// ---------------------------------------------------------------------------

StatusPill::StatusPill(QWidget *parent) : QLabel(parent) {
    setObjectName(QStringLiteral("Pill"));
    setAlignment(Qt::AlignCenter);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    setStatus(QStringLiteral("disconnected"));
}

QString statusPillStyle(const QString &state) {
    if (state == QLatin1String("connected"))
        return QStringLiteral("color:#3ddc97;background-color:#14342a;border:1px solid #1f5a45;");
    if (state == QLatin1String("connecting") || state == QLatin1String("reconnecting"))
        return QStringLiteral("color:#f5b84d;background-color:#3a2e17;border:1px solid #6b5322;");
    if (state == QLatin1String("error"))
        return QStringLiteral("color:#ff8b8b;background-color:#3a1c23;border:1px solid #6b2c38;");
    if (state == QLatin1String("ended"))
        return QStringLiteral("color:#7cc4ff;background-color:#16283d;border:1px solid #27476b;");
    if (state == QLatin1String("engine_offline"))
        return QStringLiteral("color:#ff8b8b;background-color:#2b1a20;border:1px solid #5a2a33;");
    return QStringLiteral("color:#a7afc2;background-color:#1f2430;border:1px solid #343b4d;");
}

void StatusPill::setPill(const QString &text, const QString &fg, const QString &bg, const QString &border) {
    setText(text);
    setStyleSheet(QStringLiteral("QLabel { color:%1; background-color:%2; border:1px solid %3; border-radius:9px; "
                                 "padding:2px 8px; font-size:8pt; font-weight:700; }")
                      .arg(fg, bg, border));
}

void StatusPill::setStatus(const QString &state, const QString &text) {
    setStyleSheet(statusPillStyle(state));
    if (!text.isEmpty()) {
        setText(text);
        return;
    }
    if (state == QLatin1String("connected")) setText(QStringLiteral("CONNECTED"));
    else if (state == QLatin1String("connecting")) setText(QStringLiteral("CONNECTING"));
    else if (state == QLatin1String("reconnecting")) setText(QStringLiteral("RECONNECTING"));
    else if (state == QLatin1String("ended")) setText(QStringLiteral("ENDED"));
    else if (state == QLatin1String("error")) setText(QStringLiteral("ERROR"));
    else if (state == QLatin1String("engine_offline")) setText(QStringLiteral("ENGINE OFFLINE"));
    else setText(QStringLiteral("OFFLINE"));
}

// ---------------------------------------------------------------------------
// StatCard
// ---------------------------------------------------------------------------

StatCard::StatCard(const QString &title, QWidget *parent) : QFrame(parent) {
    setObjectName(QStringLiteral("PanelFlat"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(9, 7, 9, 7);
    layout->setSpacing(1);

    auto *caption = new QLabel(title.toUpper(), this);
    caption->setObjectName(QStringLiteral("SectionTitle"));
    m_value = new QLabel(QStringLiteral("0"), this);
    m_value->setObjectName(QStringLiteral("Value"));
    m_sub = new QLabel(QString(), this);
    m_sub->setObjectName(QStringLiteral("Tiny"));
    m_sub->setVisible(false);

    layout->addWidget(caption);
    layout->addWidget(m_value);
    layout->addWidget(m_sub);
}

void StatCard::setValue(const QString &value, const QString &sub) {
    m_value->setText(value);
    m_sub->setText(sub);
    m_sub->setVisible(!sub.isEmpty());
}

void StatCard::setAccent(const QString &color) {
    m_value->setStyleSheet(QStringLiteral("color:%1; font-size:17pt; font-weight:700;").arg(color));
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

QLabel *makeSectionTitle(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text.toUpper(), parent);
    label->setObjectName(QStringLiteral("SectionTitle"));
    return label;
}

QFrame *makeDivider(QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFrameShape(QFrame::NoFrame);
    return line;
}

// ---------------------------------------------------------------------------
// UpdateBanner
// ---------------------------------------------------------------------------

UpdateBanner::UpdateBanner(AppState *state, QWidget *parent) : QFrame(parent), m_state(state) {
    setObjectName(QStringLiteral("Panel"));
    setStyleSheet(QStringLiteral("QFrame#Panel { background-color:#141c2b; border:1px solid #2b4470; border-radius:8px; }"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(5);

    auto *header = new QHBoxLayout();
    header->setSpacing(6);
    m_title = new QLabel(QStringLiteral("Update"), this);
    m_title->setObjectName(QStringLiteral("ValueSmall"));
    m_later = new QPushButton(QStringLiteral("Later"), this);
    m_later->setObjectName(QStringLiteral("LinkButton"));
    m_later->setCursor(Qt::PointingHandCursor);
    m_later->setToolTip(QStringLiteral("Postpone this update notification"));
    header->addWidget(m_title, 1);
    header->addWidget(m_later, 0);
    layout->addLayout(header);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setObjectName(QStringLiteral("Muted"));
    layout->addWidget(m_status);

    m_notes = new QLabel(this);
    m_notes->setWordWrap(true);
    m_notes->setTextFormat(Qt::PlainText);
    m_notes->setStyleSheet(QStringLiteral("color:#aab3c7; font-size:8pt;"));
    m_notes->setVisible(false);
    layout->addWidget(m_notes);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(true);
    m_progress->setVisible(false);
    layout->addWidget(m_progress);

    auto *buttons = new QHBoxLayout();
    buttons->setSpacing(6);
    m_updateNow = new QPushButton(QStringLiteral("Update now"), this);
    m_updateNow->setObjectName(QStringLiteral("PrimaryButton"));
    m_onExit = new QPushButton(QStringLiteral("Install on exit"), this);
    buttons->addWidget(m_updateNow);
    buttons->addWidget(m_onExit);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    connect(m_updateNow, &QPushButton::clicked, this, [this]() {
        if (!m_state) return;
        // Re-check the LIVE guard at click time; requestUpdateNow() checks
        // again against the freshest streaming state.
        m_state->requestUpdateNow();
    });
    connect(m_onExit, &QPushButton::clicked, this, [this]() {
        if (m_state) m_state->requestInstallOnExit();
    });
    connect(m_later, &QPushButton::clicked, this, [this]() {
        if (!m_state) return;
        const UpdateStatus &u = m_state->update();
        if (u.state == QLatin1String("failed")) {
            m_dismissedKey = QStringLiteral("failed:%1:%2").arg(u.availableVersion, u.error);
        } else {
            m_dismissedKey = u.availableVersion.isEmpty() ? u.state : u.availableVersion;
        }
        refresh();
    });

    if (m_state) {
        connect(m_state, &AppState::updateChanged, this, &UpdateBanner::refresh);
        connect(m_state, &AppState::streamingActiveChanged, this, [this](bool) { refresh(); });
        connect(m_state, &AppState::snapshotChanged, this, &UpdateBanner::refresh);
        connect(m_state, &AppState::engineReadyChanged, this, [this](bool) { refresh(); });
    }
    refresh();
}

bool UpdateBanner::shouldShow(const UpdateStatus &u, bool streaming, const QString &dismissedKey) {
    Q_UNUSED(streaming);
    if (u.state == QLatin1String("available")) {
        const QString key = u.availableVersion.isEmpty() ? u.state : u.availableVersion;
        return key != dismissedKey;
    }
    if (u.state == QLatin1String("downloading") || u.state == QLatin1String("waiting_for_exit") ||
        u.state == QLatin1String("ready_to_restart") || u.state == QLatin1String("installing") ||
        u.state == QLatin1String("done")) {
        return true;
    }
    // Show install failures (the updater was running), but not routine update
    // check failures such as an offline network.
    if (u.state == QLatin1String("failed")) {
        if (u.mode.isEmpty()) return false;
        const QString key = QStringLiteral("failed:%1:%2").arg(u.availableVersion, u.error);
        return key != dismissedKey;
    }
    return false;
}

void UpdateBanner::refresh() {
    if (!m_state) {
        setVisible(false);
        return;
    }
    const UpdateStatus &u = m_state->update();
    const bool streaming = m_state->streamingActive();
    if (!shouldShow(u, streaming, m_dismissedKey)) {
        setVisible(false);
        return;
    }
    setVisible(true);

    const QString version = u.availableVersion.isEmpty() ? QString() : u.availableVersion;
    m_title->setText(version.isEmpty() ? QStringLiteral("Update") : QStringLiteral("Update %1 available").arg(version));

    QString status = updateStateText(u);
    if (streaming && (u.state == QLatin1String("available") || u.state == QLatin1String("failed"))) {
        status += QStringLiteral("\nYou are LIVE right now. \u201cUpdate now\u201d is disabled so your stream is "
                                 "not interrupted \u2014 install on exit or stop streaming first.");
    }
    m_status->setText(status);

    const bool available = u.state == QLatin1String("available");
    const bool downloading = u.state == QLatin1String("downloading");
    const bool installable = available || (u.state == QLatin1String("failed") && !u.mode.isEmpty() && !version.isEmpty());

    m_updateNow->setVisible(installable);
    m_onExit->setVisible(installable);
    m_updateNow->setEnabled(installable && !streaming && m_state->engineReady());
    m_updateNow->setToolTip(streaming ? QStringLiteral("Stop streaming first: updating now closes OBS.")
                                      : QStringLiteral("Download, verify and install now. OBS will close and relaunch."));
    m_onExit->setEnabled(installable && m_state->engineReady());
    m_onExit->setToolTip(QStringLiteral("Download and verify now; install automatically when OBS closes."));

    m_progress->setVisible(downloading);
    if (downloading) {
        const int pct = u.hasProgress ? qBound(0, static_cast<int>(u.progress * 100.0 + 0.5), 100) : 0;
        m_progress->setValue(pct);
        m_progress->setFormat(QStringLiteral("Downloading and verifying\u2026 %1%").arg(pct));
    }

    const bool hasNotes = available && !u.notes.trimmed().isEmpty();
    m_notes->setVisible(hasNotes);
    if (hasNotes) {
        QString notes = u.notes.trimmed();
        if (notes.size() > 320) notes = notes.left(317) + QStringLiteral("\u2026");
        m_notes->setText(notes);
    }

    m_later->setVisible(u.state == QLatin1String("available") ||
                        (u.state == QLatin1String("failed") && !u.mode.isEmpty()));
    m_later->setText(u.state == QLatin1String("failed") ? QStringLiteral("Dismiss") : QStringLiteral("Later"));
    if (u.state == QLatin1String("failed")) {
        m_later->setToolTip(QStringLiteral("Dismiss this update error"));
    }
}

} // namespace tld
