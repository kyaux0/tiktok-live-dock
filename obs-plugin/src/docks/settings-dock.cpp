#include "settings-dock.h"

#include "../format.h"
#include "../paths.h"
#include "../theme.h"
#include "../widgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace tld {

namespace {

QFrame *makePanel(QWidget *parent) {
    auto *panel = new QFrame(parent);
    panel->setObjectName(QStringLiteral("Panel"));
    return panel;
}

QString cueTitle(const char *title) { return QString::fromUtf8(title); }

void addCueSoundItems(QComboBox *combo) {
    combo->addItem(QStringLiteral("Chime"), QStringLiteral("chime"));
    combo->addItem(QStringLiteral("Pop"), QStringLiteral("pop"));
    combo->addItem(QStringLiteral("Coin"), QStringLiteral("coin"));
    combo->addItem(QStringLiteral("Custom WAV"), QStringLiteral("custom"));
    combo->addItem(QStringLiteral("None"), QStringLiteral("none"));
}

} // namespace

SettingsDock::SettingsDock(AppState *state, QWidget *parent) : QWidget(parent), m_state(state) {
    setObjectName(QStringLiteral("TldRoot"));
    setStyleSheet(darkStyleSheet());
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(320);

    if (m_state) {
        m_sounds.setSoundsDir(resolveSoundsDir(m_state->launchContext().pluginDataDir));
    }

    buildUi();

    if (m_state) {
        connect(m_state, &AppState::configChanged, this, &SettingsDock::onConfigChanged);
        connect(m_state, &AppState::snapshotChanged, this, &SettingsDock::onSnapshotChanged);
        connect(m_state, &AppState::transportChanged, this, &SettingsDock::onTransportChanged);
        connect(m_state, &AppState::updateChanged, this, &SettingsDock::onUpdateChanged);
        connect(m_state, &AppState::apiKeySetChanged, this, &SettingsDock::onApiKeySetChanged);
    }
    loadFromState();
    updateApiKeyUi();
    updateUpdatesUi();
    updateButtons();
}

void SettingsDock::buildUi() {
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));

    auto *content = new QWidget(scroll);
    content->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *root = new QVBoxLayout(content);
    root->setContentsMargins(10, 10, 10, 8);
    root->setSpacing(8);

    auto *title = new QLabel(QStringLiteral("Settings"), content);
    title->setObjectName(QStringLiteral("Title"));
    root->addWidget(title);

    // ----- Stream & counting ------------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Stream & counting"), panel));

        auto *grid = new QGridLayout();
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(6);

        auto *userLabel = new QLabel(QStringLiteral("TikTok username"), panel);
        m_username = new QLineEdit(panel);
        m_username->setPlaceholderText(QStringLiteral("username, without @"));
        m_username->setMaxLength(32);
        m_username->setToolTip(QStringLiteral("The TikTok account whose LIVE you want to monitor. "
                                              "Passwords are never requested or stored."));
        grid->addWidget(userLabel, 0, 0);
        grid->addWidget(m_username, 0, 1);

        auto *modeLabel = new QLabel(QStringLiteral("Connector"), panel);
        m_mode = new QComboBox(panel);
        m_mode->addItem(QStringLiteral("Live connector"), QStringLiteral("live"));
        m_mode->addItem(QStringLiteral("Simulator (test events)"), QStringLiteral("simulator"));
        m_mode->setToolTip(QStringLiteral("Live connector reads real TikTok LIVE events. "
                                          "Simulator generates clearly-labelled test events and never contacts TikTok."));
        grid->addWidget(modeLabel, 1, 0);
        grid->addWidget(m_mode, 1, 1);

        auto *coinLabel = new QLabel(QStringLiteral("Coin value (USD)"), panel);
        m_coinUsd = new QDoubleSpinBox(panel);
        m_coinUsd->setLocale(QLocale::c());
        m_coinUsd->setDecimals(4);
        m_coinUsd->setRange(0.0, 1.0);
        m_coinUsd->setSingleStep(0.001);
        m_coinUsd->setToolTip(QStringLiteral("Rough creator payout per coin. The payout figure in the Statistics "
                                             "dock is an estimate only, not an official TikTok number."));
        grid->addWidget(coinLabel, 2, 0);
        grid->addWidget(m_coinUsd, 2, 1);
        grid->setColumnStretch(1, 1);
        v->addLayout(grid);

        m_autoReconnect = new QCheckBox(QStringLiteral("Reconnect automatically after network drops or rate limits"), panel);
        v->addWidget(m_autoReconnect);

        auto *modeNote = new QLabel(QStringLiteral("Simulator events are always tagged SIM and counted separately from real events."),
                                    panel);
        modeNote->setObjectName(QStringLiteral("Tiny"));
        modeNote->setWordWrap(true);
        v->addWidget(modeNote);
        root->addWidget(panel);
    }

    // ----- Alerts -----------------------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Alerts shown in OBS"), panel));

        auto *grid = new QGridLayout();
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(4);
        m_showComments = new QCheckBox(QStringLiteral("Chat messages"), panel);
        m_showGifts = new QCheckBox(QStringLiteral("Gifts"), panel);
        m_showFollows = new QCheckBox(QStringLiteral("Follows"), panel);
        m_showJoins = new QCheckBox(QStringLiteral("Joins"), panel);
        m_showShares = new QCheckBox(QStringLiteral("Shares"), panel);
        m_showFanClub = new QCheckBox(QStringLiteral("Fan Club"), panel);
        m_showLikeMilestones = new QCheckBox(QStringLiteral("Like milestones"), panel);
        grid->addWidget(m_showComments, 0, 0);
        grid->addWidget(m_showGifts, 0, 1);
        grid->addWidget(m_showFollows, 1, 0);
        grid->addWidget(m_showJoins, 1, 1);
        grid->addWidget(m_showShares, 2, 0);
        grid->addWidget(m_showFanClub, 2, 1);
        grid->addWidget(m_showLikeMilestones, 3, 0);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        v->addLayout(grid);

        auto *timing = new QHBoxLayout();
        timing->setSpacing(6);
        auto *joinLabel = new QLabel(QStringLiteral("Join alerts hide after"), panel);
        m_joinAlertSeconds = new QSpinBox(panel);
        m_joinAlertSeconds->setRange(1, 60);
        m_joinAlertSeconds->setSuffix(QStringLiteral(" s"));
        auto *milestoneLabel = new QLabel(QStringLiteral("Like milestone every"), panel);
        m_milestoneEvery = new QSpinBox(panel);
        m_milestoneEvery->setRange(10, 1000000);
        m_milestoneEvery->setSingleStep(100);
        m_milestoneEvery->setGroupSeparatorShown(true);
        m_milestoneEvery->setToolTip(QStringLiteral("Emit a derived like-milestone event each time total likes in the "
                                                    "session cross a multiple of this value."));
        timing->addWidget(joinLabel);
        timing->addWidget(m_joinAlertSeconds);
        timing->addSpacing(4);
        timing->addWidget(milestoneLabel);
        timing->addWidget(m_milestoneEvery);
        timing->addStretch(1);
        v->addLayout(timing);
        root->addWidget(panel);
    }

    // ----- Sounds -----------------------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Alert sounds"), panel));

        auto *toggles = new QHBoxLayout();
        toggles->setSpacing(14);
        m_soundEnabled = new QCheckBox(QStringLiteral("Enable sound alerts"), panel);
        m_joinSounds = new QCheckBox(QStringLiteral("Join chime"), panel);
        m_joinSounds->setToolTip(QStringLiteral("Play the built-in chime when a viewer joins (requires sound alerts on)"));
        toggles->addWidget(m_soundEnabled);
        toggles->addWidget(m_joinSounds);
        toggles->addStretch(1);
        v->addLayout(toggles);

        v->addWidget(buildCueEditor(QStringLiteral("Follow"), m_followCue));
        v->addWidget(buildCueEditor(QStringLiteral("Gift"), m_giftCue));
        v->addWidget(buildCueEditor(QStringLiteral("Like milestone"), m_milestoneCue));

        auto *note = new QLabel(QStringLiteral("Sounds play on your PC through OBS, so they can be captured by your stream "
                                               "audio if desktop audio is included. Custom files must be uncompressed PCM WAV."),
                                panel);
        note->setObjectName(QStringLiteral("Tiny"));
        note->setWordWrap(true);
        v->addWidget(note);
        root->addWidget(panel);
    }

    // ----- Connection & API key --------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Connection & API key"), panel));

        m_apiKeyStatus = new QLabel(panel);
        m_apiKeyStatus->setWordWrap(true);
        m_apiKeyStatus->setObjectName(QStringLiteral("Tiny"));
        v->addWidget(m_apiKeyStatus);

        auto *keyRow = new QHBoxLayout();
        keyRow->setSpacing(6);
        m_apiKeyInput = new QLineEdit(panel);
        m_apiKeyInput->setEchoMode(QLineEdit::Password);
        m_apiKeyInput->setPlaceholderText(QStringLiteral("Euler Stream API key (optional)"));
        m_apiKeyInput->setMaxLength(512);
        m_apiKeyInput->setToolTip(QStringLiteral("Optional signing key for tiktok-live-connector. Stored locally in "
                                                 "secrets.json and redacted from logs and error messages."));
        m_apiKeySave = new QPushButton(QStringLiteral("Save key"), panel);
        m_apiKeyClear = new QPushButton(QStringLiteral("Remove"), panel);
        m_apiKeyClear->setObjectName(QStringLiteral("DangerButton"));
        keyRow->addWidget(m_apiKeyInput, 1);
        keyRow->addWidget(m_apiKeySave);
        keyRow->addWidget(m_apiKeyClear);
        v->addLayout(keyRow);

        auto *note = new QLabel(QStringLiteral("An API key is optional and only raises signing limits. TikTok passwords, "
                                               "cookies and session tokens are never requested or stored."),
                                panel);
        note->setObjectName(QStringLiteral("Tiny"));
        note->setWordWrap(true);
        v->addWidget(note);

        connect(m_apiKeyInput, &QLineEdit::textChanged, this, [this](const QString &) { updateApiKeyUi(); });
        connect(m_apiKeySave, &QPushButton::clicked, this, &SettingsDock::saveApiKey);
        connect(m_apiKeyClear, &QPushButton::clicked, this, &SettingsDock::clearApiKey);
        root->addWidget(panel);
    }

    // ----- Updates ----------------------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("Updates"), panel));

        auto *row = new QHBoxLayout();
        row->setSpacing(12);
        m_autoCheck = new QCheckBox(QStringLiteral("Check automatically"), panel);
        m_notify = new QCheckBox(QStringLiteral("Notify me in OBS"), panel);
        row->addWidget(m_autoCheck);
        row->addWidget(m_notify);
        row->addStretch(1);
        v->addLayout(row);

        auto *channelRow = new QHBoxLayout();
        channelRow->setSpacing(8);
        auto *channelLabel = new QLabel(QStringLiteral("Channel"), panel);
        m_channel = new QComboBox(panel);
        m_channel->addItem(QStringLiteral("Stable"), QStringLiteral("stable"));
        m_channel->addItem(QStringLiteral("Beta"), QStringLiteral("beta"));
        m_checkNow = new QPushButton(QStringLiteral("Check now"), panel);
        channelRow->addWidget(channelLabel);
        channelRow->addWidget(m_channel);
        channelRow->addStretch(1);
        channelRow->addWidget(m_checkNow);
        v->addLayout(channelRow);

        m_updateStatus = new QLabel(panel);
        m_updateStatus->setWordWrap(true);
        m_updateStatus->setObjectName(QStringLiteral("Tiny"));
        v->addWidget(m_updateStatus);

        auto *note = new QLabel(QStringLiteral("Updates download in the background, are verified with SHA-256 and an Ed25519 "
                                               "signature before anything is installed, and never interrupt an active "
                                               "LIVE stream."),
                                panel);
        note->setObjectName(QStringLiteral("Tiny"));
        note->setWordWrap(true);
        v->addWidget(note);

        connect(m_checkNow, &QPushButton::clicked, this, &SettingsDock::checkNow);
        root->addWidget(panel);
    }

    // ----- History & diagnostics -------------------------------------------
    {
        QFrame *panel = makePanel(content);
        auto *v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 8, 10, 9);
        v->setSpacing(6);
        v->addWidget(makeSectionTitle(QStringLiteral("History & diagnostics"), panel));

        auto *grid = new QGridLayout();
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(6);

        auto *evLabel = new QLabel(QStringLiteral("Keep events for"), panel);
        m_eventRetentionDays = new QSpinBox(panel);
        m_eventRetentionDays->setRange(1, 365);
        m_eventRetentionDays->setSuffix(QStringLiteral(" days"));
        auto *maxLabel = new QLabel(QStringLiteral("Maximum stored events"), panel);
        m_maxStoredEvents = new QSpinBox(panel);
        m_maxStoredEvents->setRange(100, 1000000);
        m_maxStoredEvents->setSingleStep(1000);
        m_maxStoredEvents->setGroupSeparatorShown(true);
        auto *sessLabel = new QLabel(QStringLiteral("Keep sessions for"), panel);
        m_sessionRetentionDays = new QSpinBox(panel);
        m_sessionRetentionDays->setRange(1, 3650);
        m_sessionRetentionDays->setSuffix(QStringLiteral(" days"));
        auto *logLabel = new QLabel(QStringLiteral("Log level"), panel);
        m_logLevel = new QComboBox(panel);
        m_logLevel->addItem(QStringLiteral("Error"), QStringLiteral("error"));
        m_logLevel->addItem(QStringLiteral("Warn"), QStringLiteral("warn"));
        m_logLevel->addItem(QStringLiteral("Info"), QStringLiteral("info"));
        m_logLevel->addItem(QStringLiteral("Debug"), QStringLiteral("debug"));
        m_logLevel->addItem(QStringLiteral("Trace"), QStringLiteral("trace"));

        grid->addWidget(evLabel, 0, 0);
        grid->addWidget(m_eventRetentionDays, 0, 1);
        grid->addWidget(maxLabel, 1, 0);
        grid->addWidget(m_maxStoredEvents, 1, 1);
        grid->addWidget(sessLabel, 2, 0);
        grid->addWidget(m_sessionRetentionDays, 2, 1);
        grid->addWidget(logLabel, 3, 0);
        grid->addWidget(m_logLevel, 3, 1);
        grid->setColumnStretch(1, 1);
        v->addLayout(grid);

        auto *note = new QLabel(QStringLiteral("History is stored in a local SQLite database in your user profile. "
                                               "Tightened limits are applied when you save."),
                                panel);
        note->setObjectName(QStringLiteral("Tiny"));
        note->setWordWrap(true);
        v->addWidget(note);
        root->addWidget(panel);
    }

    root->addStretch(1);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    // ----- Footer -----------------------------------------------------------
    auto *footer = new QFrame(this);
    footer->setStyleSheet(QStringLiteral("QFrame { background-color:#12151d; border-top:1px solid #252c3b; }"));
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(10, 7, 10, 7);
    footerLayout->setSpacing(6);
    m_status = new QLabel(QStringLiteral("All settings saved."), footer);
    m_status->setObjectName(QStringLiteral("SettingsStatusLabel"));
    m_status->setWordWrap(true);
    m_revert = new QPushButton(QStringLiteral("Revert"), footer);
    m_save = new QPushButton(QStringLiteral("Save settings"), footer);
    m_save->setObjectName(QStringLiteral("PrimaryButton"));
    footerLayout->addWidget(m_status, 1);
    footerLayout->addWidget(m_revert);
    footerLayout->addWidget(m_save);
    outer->addWidget(footer);

    connect(m_save, &QPushButton::clicked, this, &SettingsDock::save);
    connect(m_revert, &QPushButton::clicked, this, &SettingsDock::revert);

    // Any edit marks the form dirty.
    connect(m_username, &QLineEdit::textEdited, this, &SettingsDock::markDirty);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsDock::markDirty);
    connect(m_autoReconnect, &QCheckBox::toggled, this, &SettingsDock::markDirty);
    connect(m_coinUsd, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &SettingsDock::markDirty);
    for (QCheckBox *c : {m_showComments, m_showGifts, m_showFollows, m_showJoins, m_showShares, m_showFanClub,
                         m_showLikeMilestones, m_soundEnabled, m_joinSounds, m_autoCheck, m_notify}) {
        connect(c, &QCheckBox::toggled, this, &SettingsDock::markDirty);
    }
    connect(m_joinAlertSeconds, QOverload<int>::of(&QSpinBox::valueChanged), this, &SettingsDock::markDirty);
    connect(m_milestoneEvery, QOverload<int>::of(&QSpinBox::valueChanged), this, &SettingsDock::markDirty);
    connect(m_channel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsDock::markDirty);
    connect(m_eventRetentionDays, QOverload<int>::of(&QSpinBox::valueChanged), this, &SettingsDock::markDirty);
    connect(m_maxStoredEvents, QOverload<int>::of(&QSpinBox::valueChanged), this, &SettingsDock::markDirty);
    connect(m_sessionRetentionDays, QOverload<int>::of(&QSpinBox::valueChanged), this, &SettingsDock::markDirty);
    connect(m_logLevel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsDock::markDirty);
}

QWidget *SettingsDock::buildCueEditor(const QString &title, CueEditor &ed) {
    auto *host = new QWidget(this);
    host->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *v = new QVBoxLayout(host);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(3);

    auto *top = new QHBoxLayout();
    top->setSpacing(6);
    ed.enabled = new QCheckBox(title, host);
    ed.enabled->setMinimumWidth(108);
    ed.sound = new QComboBox(host);
    addCueSoundItems(ed.sound);
    ed.sound->setMinimumWidth(104);
    ed.volume = new QSlider(Qt::Horizontal, host);
    ed.volume->setRange(0, 100);
    ed.volume->setMinimumWidth(56);
    ed.volume->setToolTip(QStringLiteral("Playback volume"));
    ed.volumeLabel = new QLabel(QStringLiteral("80%"), host);
    ed.volumeLabel->setObjectName(QStringLiteral("Tiny"));
    ed.volumeLabel->setFixedWidth(32);
    ed.volumeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ed.test = new QPushButton(QStringLiteral("Test"), host);
    ed.test->setToolTip(QStringLiteral("Play this sound now"));

    top->addWidget(ed.enabled);
    top->addWidget(ed.sound);
    top->addWidget(ed.volume, 1);
    top->addWidget(ed.volumeLabel);
    top->addWidget(ed.test);
    v->addLayout(top);

    ed.customRow = new QWidget(host);
    ed.customRow->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *custom = new QHBoxLayout(ed.customRow);
    custom->setContentsMargins(0, 0, 0, 0);
    custom->setSpacing(6);
    ed.customPath = new QLineEdit(ed.customRow);
    ed.customPath->setPlaceholderText(QStringLiteral("Path to a .wav file (PCM)"));
    ed.browse = new QPushButton(QStringLiteral("Browse\u2026"), ed.customRow);
    custom->addWidget(ed.customPath, 1);
    custom->addWidget(ed.browse);
    ed.customRow->setVisible(false);
    v->addWidget(ed.customRow);

    connect(ed.sound, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, &ed](int) {
        refreshCueCustomRow(ed);
        markDirty();
    });
    connect(ed.volume, &QSlider::valueChanged, this, [this, &ed](int value) {
        ed.volumeLabel->setText(QStringLiteral("%1%").arg(value));
        markDirty();
    });
    connect(ed.customPath, &QLineEdit::textEdited, this, &SettingsDock::markDirty);
    connect(ed.browse, &QPushButton::clicked, this, [this, &ed]() {
        const QString start = ed.customPath->text().trimmed();
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Choose an alert sound"), start, QStringLiteral("WAV audio (*.wav)"));
        if (!file.isEmpty()) {
            ed.customPath->setText(QDir::toNativeSeparators(file));
            markDirty();
        }
    });
    connect(ed.test, &QPushButton::clicked, this, [this, &ed]() { testCue(ed); });
    return host;
}

void SettingsDock::refreshCueCustomRow(CueEditor &ed) {
    if (!ed.customRow || !ed.sound) return;
    ed.customRow->setVisible(ed.sound->currentData().toString() == QLatin1String("custom"));
}

void SettingsDock::applyCue(const SoundCue &cue, CueEditor &ed) {
    const QSignalBlocker b1(ed.enabled), b2(ed.sound), b3(ed.volume), b4(ed.customPath);
    ed.enabled->setChecked(cue.enabled);
    const int idx = ed.sound->findData(cue.sound);
    ed.sound->setCurrentIndex(idx >= 0 ? idx : 0);
    const int vol = qBound(0, static_cast<int>(std::lround(cue.volume * 100.0)), 100);
    ed.volume->setValue(vol);
    ed.volumeLabel->setText(QStringLiteral("%1%").arg(vol));
    ed.customPath->setText(cue.customPath);
    refreshCueCustomRow(ed);
}

SoundCue SettingsDock::readCue(const CueEditor &ed) const {
    SoundCue cue;
    cue.enabled = ed.enabled->isChecked();
    cue.sound = ed.sound->currentData().toString();
    cue.volume = ed.volume->value() / 100.0;
    if (cue.sound == QLatin1String("custom")) cue.customPath = ed.customPath->text().trimmed();
    return cue;
}

bool SettingsDock::validateCue(const CueEditor &ed, const QString &title, QString *error) const {
    if (ed.sound->currentData().toString() != QLatin1String("custom")) return true;
    const QString path = ed.customPath->text().trimmed();
    if (path.isEmpty() || !path.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive)) {
        if (error) *error = QStringLiteral("Choose a .wav file for the custom %1 sound.").arg(title);
        return false;
    }
    if (!QFileInfo::exists(path)) {
        if (error) *error = QStringLiteral("The custom %1 sound file does not exist: %2").arg(title, path);
        return false;
    }
    return true;
}

void SettingsDock::testCue(CueEditor &ed) {
    SoundCue cue = readCue(ed);
    QString error;
    if (!validateCue(ed, QStringLiteral("preview"), &error)) {
        setStatus(error, QStringLiteral("#ff8b8b"));
        return;
    }
    cue.enabled = true;
    if (cue.sound == QLatin1String("none")) {
        setStatus(QStringLiteral("This cue is set to None, so there is nothing to play."), QStringLiteral("#f5b84d"));
        return;
    }
    if (m_sounds.soundsDir().isEmpty()) {
        // Fall back to the plugin data folder derived from the engine path.
        m_sounds.setSoundsDir(resolveSoundsDir(m_state ? m_state->launchContext().pluginDataDir : QString()));
    }
    if (!m_sounds.playCue(cue, &error)) {
        setStatus(QStringLiteral("Sound preview failed: %1").arg(error), QStringLiteral("#ff8b8b"));
        return;
    }
    setStatus(m_dirty ? QStringLiteral("Unsaved changes.") : QStringLiteral("All settings saved."),
              QStringLiteral("#8d95a8"));
}

void SettingsDock::loadFromState() {
    if (!m_state) return;
    const Config &cfg = m_state->config();
    m_loading = true;

    {
        const QSignalBlocker b1(m_username), b2(m_mode), b3(m_autoReconnect), b4(m_coinUsd);
        m_username->setText(cfg.username);
        const int modeIdx = m_mode->findData(cfg.connectorMode);
        m_mode->setCurrentIndex(modeIdx >= 0 ? modeIdx : 0);
        m_autoReconnect->setChecked(cfg.autoReconnect);
        m_coinUsd->setValue(cfg.coinUsdValue);
    }
    {
        const AlertConfig &a = cfg.alerts;
        const QSignalBlocker b1(m_showComments), b2(m_showGifts), b3(m_showFollows), b4(m_showJoins),
            b5(m_showShares), b6(m_showFanClub), b7(m_showLikeMilestones), b8(m_joinAlertSeconds);
        m_showComments->setChecked(a.showComments);
        m_showGifts->setChecked(a.showGifts);
        m_showFollows->setChecked(a.showFollows);
        m_showJoins->setChecked(a.showJoins);
        m_showShares->setChecked(a.showShares);
        m_showFanClub->setChecked(a.showFanClub);
        m_showLikeMilestones->setChecked(a.showLikeMilestones);
        m_joinAlertSeconds->setValue(a.joinAlertSeconds);
    }
    {
        const SoundConfig &s = cfg.sound;
        const QSignalBlocker b1(m_soundEnabled), b2(m_joinSounds), b3(m_milestoneEvery);
        m_soundEnabled->setChecked(s.globalEnabled);
        m_joinSounds->setChecked(s.joinAlertsEnabled);
        m_milestoneEvery->setValue(static_cast<int>(qBound<quint64>(10, s.likeMilestoneValue, 1000000)));
        applyCue(s.follow, m_followCue);
        applyCue(s.gift, m_giftCue);
        applyCue(s.likeMilestone, m_milestoneCue);
    }
    {
        const UpdateConfig &u = cfg.updates;
        const QSignalBlocker b1(m_autoCheck), b2(m_notify), b3(m_channel);
        m_autoCheck->setChecked(u.autoCheck);
        m_notify->setChecked(u.notify);
        const int ch = m_channel->findData(u.channel);
        m_channel->setCurrentIndex(ch >= 0 ? ch : 0);
    }
    {
        const RetentionConfig &r = cfg.retention;
        const QSignalBlocker b1(m_eventRetentionDays), b2(m_maxStoredEvents), b3(m_sessionRetentionDays),
            b4(m_logLevel);
        m_eventRetentionDays->setValue(r.eventRetentionDays);
        m_maxStoredEvents->setValue(r.maxStoredEvents);
        m_sessionRetentionDays->setValue(r.sessionRetentionDays);
        const int lvl = m_logLevel->findData(cfg.logLevel);
        m_logLevel->setCurrentIndex(lvl >= 0 ? lvl : 2);
    }

    m_loading = false;
    m_dirty = false;
    updateButtons();
    if (m_saving) {
        m_saving = false;
        setStatus(QStringLiteral("Settings saved."), QStringLiteral("#3ddc97"));
    } else {
        setStatus(QStringLiteral("All settings saved."), QStringLiteral("#8d95a8"));
    }
}

void SettingsDock::onConfigChanged() {
    if (!m_dirty) loadFromState();
    updateApiKeyUi();
}

void SettingsDock::onSnapshotChanged() {
    if (!m_dirty) loadFromState();
    updateApiKeyUi();
    updateUpdatesUi();
    updateButtons();
}

void SettingsDock::onTransportChanged() { updateButtons(); }

void SettingsDock::onUpdateChanged() { updateUpdatesUi(); }

void SettingsDock::onApiKeySetChanged(bool) {
    m_apiKeyError.clear();
    updateApiKeyUi();
}

void SettingsDock::markDirty() {
    if (m_loading) return;
    if (!m_dirty) {
        m_dirty = true;
        setStatus(QStringLiteral("Unsaved changes."), QStringLiteral("#f5b84d"));
    }
    updateButtons();
}

void SettingsDock::updateButtons() {
    const bool ready = m_state && m_state->engineReady();
    if (m_save) m_save->setEnabled(ready && m_dirty && !m_saving);
    if (m_revert) m_revert->setEnabled(m_dirty && !m_saving);
    if (m_checkNow) {
        const bool busy = m_state && (m_state->update().state == QLatin1String("checking") || m_state->update().isBusy());
        m_checkNow->setEnabled(ready && !m_dirty && !busy);
        m_checkNow->setToolTip(m_dirty ? QStringLiteral("Save settings first so the check uses the selected channel.")
                                       : QStringLiteral("Check for updates now"));
    }
    if (m_checkNow && m_dirty) m_checkNow->setToolTip(QStringLiteral("Save settings first so the check uses the selected channel."));
    if (m_revert) m_revert->setEnabled(m_dirty && !m_saving);
    updateApiKeyUi();
}

void SettingsDock::setStatus(const QString &text, const QString &color) {
    if (!m_status) return;
    m_status->setText(text);
    m_status->setStyleSheet(QStringLiteral("color:%1; font-size:8pt; background:transparent;").arg(color));
}

void SettingsDock::save() {
    if (!m_state || !m_state->engineReady() || !m_dirty || m_saving) return;

    QString user = m_username->text().trimmed();
    while (user.startsWith(QLatin1Char('@'))) user.remove(0, 1);
    user = user.toLower();
    if (!user.isEmpty()) {
        if (user.size() < 2 || user.size() > 24) {
            setStatus(QStringLiteral("Username must be between 2 and 24 characters."), QStringLiteral("#ff8b8b"));
            m_username->setFocus();
            return;
        }
        for (const QChar ch : user) {
            if (!((ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
                  ch == QLatin1Char('_') || ch == QLatin1Char('.'))) {
                setStatus(QStringLiteral("Username may only contain letters, digits, '_' and '.'."), QStringLiteral("#ff8b8b"));
                m_username->setFocus();
                return;
            }
        }
    }

    QString error;
    if (!validateCue(m_followCue, QStringLiteral("Follow"), &error) ||
        !validateCue(m_giftCue, QStringLiteral("Gift"), &error) ||
        !validateCue(m_milestoneCue, QStringLiteral("Like milestone"), &error)) {
        setStatus(error, QStringLiteral("#ff8b8b"));
        return;
    }

    Config cfg = m_state->config(); // preserves fields not exposed here
    cfg.username = user;
    cfg.connectorMode = m_mode->currentData().toString();
    cfg.autoReconnect = m_autoReconnect->isChecked();
    cfg.coinUsdValue = m_coinUsd->value();
    cfg.alerts.showComments = m_showComments->isChecked();
    cfg.alerts.showGifts = m_showGifts->isChecked();
    cfg.alerts.showFollows = m_showFollows->isChecked();
    cfg.alerts.showJoins = m_showJoins->isChecked();
    cfg.alerts.showShares = m_showShares->isChecked();
    cfg.alerts.showFanClub = m_showFanClub->isChecked();
    cfg.alerts.showLikeMilestones = m_showLikeMilestones->isChecked();
    cfg.alerts.joinAlertSeconds = m_joinAlertSeconds->value();
    cfg.sound.globalEnabled = m_soundEnabled->isChecked();
    cfg.sound.joinAlertsEnabled = m_joinSounds->isChecked();
    cfg.sound.likeMilestoneValue = static_cast<quint64>(m_milestoneEvery->value());
    cfg.sound.follow = readCue(m_followCue);
    cfg.sound.gift = readCue(m_giftCue);
    cfg.sound.likeMilestone = readCue(m_milestoneCue);
    cfg.updates.autoCheck = m_autoCheck->isChecked();
    cfg.updates.notify = m_notify->isChecked();
    cfg.updates.channel = m_channel->currentData().toString();
    cfg.retention.eventRetentionDays = m_eventRetentionDays->value();
    cfg.retention.maxStoredEvents = m_maxStoredEvents->value();
    cfg.retention.sessionRetentionDays = m_sessionRetentionDays->value();
    cfg.logLevel = m_logLevel->currentData().toString();

    m_saving = true;
    updateButtons();
    setStatus(QStringLiteral("Saving\u2026"), QStringLiteral("#8d95a8"));
    if (!m_state->saveConfig(cfg, [this](bool ok, const QString &err) {
            if (ok) {
                // configChanged normally arrives first and performs the reload.
                if (m_dirty) loadFromState();
                setStatus(QStringLiteral("Settings saved."), QStringLiteral("#3ddc97"));
            } else {
                m_saving = false;
                setStatus(QStringLiteral("Could not save: %1").arg(err), QStringLiteral("#ff8b8b"));
                updateButtons();
            }
        })) {
        m_saving = false;
        setStatus(QStringLiteral("Could not save: the engine is not connected."), QStringLiteral("#ff8b8b"));
        updateButtons();
    }
}

void SettingsDock::revert() {
    if (m_loading) return;
    m_saving = false;
    loadFromState();
}

void SettingsDock::saveApiKey() {
    if (!m_state || !m_state->engineReady()) return;
    const QString key = m_apiKeyInput->text().trimmed();
    if (key.isEmpty()) return;
    m_apiKeyError.clear();
    m_apiKeySave->setEnabled(false);
    if (!m_state->setApiKey(key, [this](bool ok, const QString &error) {
            if (ok) {
                m_apiKeyInput->clear();
                m_apiKeyError.clear();
            } else {
                m_apiKeyError = QStringLiteral("Could not save API key: %1").arg(error);
            }
            updateApiKeyUi();
        })) {
        m_apiKeyError = QStringLiteral("Could not save API key: the engine is not connected.");
        updateApiKeyUi();
    }
}

void SettingsDock::clearApiKey() {
    if (!m_state || !m_state->engineReady()) return;
    m_apiKeyError.clear();
    m_apiKeyClear->setEnabled(false);
    if (!m_state->setApiKey(QString(), [this](bool ok, const QString &error) {
            if (!ok) {
                m_apiKeyError = QStringLiteral("Could not remove API key: %1").arg(error);
            }
            updateApiKeyUi();
        })) {
        updateApiKeyUi();
    }
}

void SettingsDock::updateApiKeyUi() {
    if (!m_apiKeyStatus) return;
    const bool ready = m_state && m_state->engineReady();
    const bool keySet = m_state && m_state->apiKeySet();
    if (!m_apiKeyError.isEmpty()) {
        m_apiKeyStatus->setText(m_apiKeyError);
        m_apiKeyStatus->setStyleSheet(QStringLiteral("color:#ff8b8b; font-size:8pt;"));
    } else if (keySet) {
        m_apiKeyStatus->setText(QStringLiteral("Status: an API key is saved on this PC. It is never shown or logged."));
        m_apiKeyStatus->setStyleSheet(QStringLiteral("color:#3ddc97; font-size:8pt;"));
    } else {
        m_apiKeyStatus->setText(QStringLiteral("Status: no API key saved."));
        m_apiKeyStatus->setStyleSheet(QStringLiteral("color:#8d95a8; font-size:8pt;"));
    }
    if (m_apiKeyInput) m_apiKeyInput->setEnabled(ready);
    if (m_apiKeySave) {
        m_apiKeySave->setEnabled(ready && !m_apiKeyInput->text().trimmed().isEmpty());
        m_apiKeySave->setText(keySet ? QStringLiteral("Replace key") : QStringLiteral("Save key"));
    }
    if (m_apiKeyClear) m_apiKeyClear->setEnabled(ready && keySet);
}

void SettingsDock::updateUpdatesUi() {
    if (!m_updateStatus) return;
    if (!m_state) {
        m_updateStatus->setText(QString());
        return;
    }
    const UpdateStatus &u = m_state->update();
    QString text = updateStateText(u);
    if (u.hasCheckedAt && u.checkedAtMs != 0) {
        text += QStringLiteral(" Last checked %1.").arg(formatDateTime(u.checkedAtMs));
    }
    if (m_dirty) {
        text += QStringLiteral(" Save settings before checking so the selected channel is used.");
    }
    m_updateStatus->setText(text);
    if (u.state == QLatin1String("failed") && !u.mode.isEmpty()) {
        m_updateStatus->setStyleSheet(QStringLiteral("color:#ff8b8b; font-size:8pt;"));
    } else if (u.state == QLatin1String("available") || u.state == QLatin1String("downloading") ||
               u.state == QLatin1String("waiting_for_exit") || u.state == QLatin1String("ready_to_restart")) {
        m_updateStatus->setStyleSheet(QStringLiteral("color:#f5b84d; font-size:8pt;"));
    } else {
        m_updateStatus->setStyleSheet(QStringLiteral("color:#8d95a8; font-size:8pt;"));
    }
    updateButtons();
}

void SettingsDock::checkNow() {
    if (!m_state) return;
    if (!m_state->checkUpdate(true)) {
        setStatus(QStringLiteral("Could not check for updates: the engine is not connected."), QStringLiteral("#ff8b8b"));
    }
}

} // namespace tld
