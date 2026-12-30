#pragma once

#include "../app-state.h"
#include "../sound-player.h"

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;

namespace tld {

// Settings editor. Edits are buffered locally and sent to the engine as one
// validated `set_config` command when the user presses Save. The optional
// Euler Stream API key is handled separately and never displayed again.
class SettingsDock : public QWidget {
    Q_OBJECT
public:
    explicit SettingsDock(AppState *state, QWidget *parent = nullptr);

private slots:
    void onConfigChanged();
    void onSnapshotChanged();
    void onTransportChanged();
    void onUpdateChanged();
    void onApiKeySetChanged(bool set);
    void markDirty();
    void save();
    void revert();
    void saveApiKey();
    void clearApiKey();
    void checkNow();

private:
    struct CueEditor {
        QCheckBox *enabled = nullptr;
        QComboBox *sound = nullptr;
        QSlider *volume = nullptr;
        QLabel *volumeLabel = nullptr;
        QLineEdit *customPath = nullptr;
        QPushButton *browse = nullptr;
        QPushButton *test = nullptr;
        QWidget *customRow = nullptr;
    };

    void buildUi();
    QWidget *buildCueEditor(const QString &title, CueEditor &ed);
    void loadFromState();
    void applyCue(const SoundCue &cue, CueEditor &ed);
    SoundCue readCue(const CueEditor &ed) const;
    bool validateCue(const CueEditor &ed, const QString &title, QString *error) const;
    void refreshCueCustomRow(CueEditor &ed);
    void updateApiKeyUi();
    void updateUpdatesUi();
    void updateButtons();
    void setStatus(const QString &text, const QString &color);
    void testCue(CueEditor &ed);

    QPointer<AppState> m_state;
    SoundPlayer m_sounds;
    bool m_loading = false;
    bool m_dirty = false;
    bool m_saving = false;

    // Stream
    QLineEdit *m_username = nullptr;
    QComboBox *m_mode = nullptr;
    QCheckBox *m_autoReconnect = nullptr;
    QDoubleSpinBox *m_coinUsd = nullptr;

    // Alerts
    QCheckBox *m_showComments = nullptr;
    QCheckBox *m_showGifts = nullptr;
    QCheckBox *m_showFollows = nullptr;
    QCheckBox *m_showJoins = nullptr;
    QCheckBox *m_showShares = nullptr;
    QCheckBox *m_showFanClub = nullptr;
    QCheckBox *m_showLikeMilestones = nullptr;
    QSpinBox *m_joinAlertSeconds = nullptr;

    // Sounds
    QCheckBox *m_soundEnabled = nullptr;
    QCheckBox *m_joinSounds = nullptr;
    CueEditor m_followCue;
    CueEditor m_giftCue;
    CueEditor m_milestoneCue;
    QSpinBox *m_milestoneEvery = nullptr;

    // API key
    QLabel *m_apiKeyStatus = nullptr;
    QLineEdit *m_apiKeyInput = nullptr;
    QPushButton *m_apiKeySave = nullptr;
    QPushButton *m_apiKeyClear = nullptr;
    QString m_apiKeyError;

    // Updates
    QCheckBox *m_autoCheck = nullptr;
    QCheckBox *m_notify = nullptr;
    QComboBox *m_channel = nullptr;
    QPushButton *m_checkNow = nullptr;
    QLabel *m_updateStatus = nullptr;

    // History, storage & diagnostics
    QSpinBox *m_eventRetentionDays = nullptr;
    QSpinBox *m_maxStoredEvents = nullptr;
    QSpinBox *m_sessionRetentionDays = nullptr;
    QComboBox *m_logLevel = nullptr;

    // Footer
    QLabel *m_status = nullptr;
    QPushButton *m_revert = nullptr;
    QPushButton *m_save = nullptr;
};

} // namespace tld
