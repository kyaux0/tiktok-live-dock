// TikTok LIVE Dock - native OBS Studio plugin entry point.
//
// Wires the OBS frontend API (docks, events, LIVE state) to the Rust engine
// over the per-user local IPC pipe. All network, persistence and update work
// lives in tld-engine.exe; this DLL only renders Qt docks and relays commands.

#include <obs-module.h>
#include <obs-frontend-api.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMainWindow>
#include <QDockWidget>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "app-state.h"
#include "docks/activity-dock.h"
#include "docks/alerts-dock.h"
#include "docks/session-dock.h"
#include "docks/settings-dock.h"
#include "docks/statistics-dock.h"
#include "paths.h"
#include "sound-player.h"
#include "version.h"

OBS_DECLARE_MODULE()

namespace {

constexpr const char *kLogPrefix = "[tiktok-live-dock]";
constexpr const char *kDockStatsId = "tiktok-live-dock-statistics";
constexpr const char *kDockActivityId = "tiktok-live-dock-activity";
constexpr const char *kDockAlertsId = "tiktok-live-dock-alerts";
constexpr const char *kDockSettingsId = "tiktok-live-dock-settings";
constexpr const char *kDockSessionId = "tiktok-live-dock-session";

struct PluginContext {
    tld::LaunchContext launch;
    tld::AppState *state = nullptr;
    tld::SoundPlayer *sounds = nullptr;

    tld::StatisticsDock *statisticsDock = nullptr;
    tld::ActivityDock *activityDock = nullptr;
    tld::AlertsDock *alertsDock = nullptr;
    tld::SettingsDock *settingsDock = nullptr;
    tld::SessionDock *sessionDock = nullptr;
    QStringList registeredDockIds;

    bool callbacksRegistered = false;
    bool uiAttempted = false;
    bool uiRegistered = false;
    bool frontendReadyHandled = false;
    bool shuttingDown = false;
    bool stopRequested = false;
    QSet<QString> loggedSoundErrors;
};

PluginContext *g_ctx = nullptr;

void logInfo(const QString &message) { blog(LOG_INFO, "%s %s", kLogPrefix, qUtf8Printable(message)); }
void logWarning(const QString &message) { blog(LOG_WARNING, "%s %s", kLogPrefix, qUtf8Printable(message)); }

#ifdef Q_OS_WIN
QString currentProcessExe() {
    wchar_t buffer[4096];
    const DWORD len = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
    if (len > 0 && len < sizeof(buffer) / sizeof(buffer[0])) {
        return QDir::toNativeSeparators(QString::fromWCharArray(buffer, static_cast<int>(len)));
    }
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}
#else
QString currentProcessExe() { return QCoreApplication::applicationFilePath(); }
#endif

QString deriveObsRoot(const QString &obsExe) {
    QDir dir = QFileInfo(obsExe).absoluteDir(); // <root>/bin/64bit
    if (!dir.cdUp()) return QString();
    if (!dir.cdUp()) return QString();
    const QString root = QDir::cleanPath(dir.absolutePath());
    if (QFileInfo::exists(root + QStringLiteral("/obs-plugins/64bit"))) return root;
    return QString();
}

tld::LaunchContext buildLaunchContext() {
    tld::LaunchContext ctx;
    const QString modDir = tld::moduleDir();
    ctx.enginePath = tld::resolveEnginePath(modDir);
    ctx.pluginDataDir = tld::resolvePluginDataDir(modDir, ctx.enginePath);
    ctx.dataDir = tld::dataDir();
    ctx.pipeName = tld::defaultPipeName();
    ctx.pluginVersion = QStringLiteral(TLD_PLUGIN_VERSION);
#ifdef Q_OS_WIN
    ctx.obsPid = static_cast<quint32>(GetCurrentProcessId());
#endif
    ctx.obsExe = currentProcessExe();
    ctx.obsRoot = deriveObsRoot(ctx.obsExe);
    const char *ver = obs_get_version_string();
    ctx.obsVersion = ver ? QString::fromUtf8(ver) : QString();
    return ctx;
}

void refreshStreamingState(PluginContext &ctx) {
    if (!ctx.state) return;
    bool live = false;
    if (obs_frontend_get_main_window() != nullptr) {
        live = obs_frontend_streaming_active();
    }
    ctx.state->setStreamingActive(live);
}

// ---------------------------------------------------------------------------
// Alert sounds (played in the OBS process; the engine never touches audio)
// ---------------------------------------------------------------------------

void playEventSound(PluginContext &ctx, const tld::Event &event) {
    if (!ctx.sounds || !ctx.state || ctx.shuttingDown) return;
    const tld::SoundConfig &sound = ctx.state->config().sound;
    if (!sound.globalEnabled) return;

    auto play = [&ctx](const tld::SoundCue &cue, const QString &label) {
        if (!cue.enabled || cue.sound == QLatin1String("none")) return;
        QString error;
        if (!ctx.sounds->playCue(cue, &error)) {
            if (!ctx.loggedSoundErrors.contains(label)) {
                ctx.loggedSoundErrors.insert(label);
                logWarning(QStringLiteral("Alert sound '%1' could not be played: %2").arg(label, error));
            }
        }
    };

    if (event.kind == QLatin1String("follow")) {
        play(sound.follow, QStringLiteral("follow"));
    } else if (event.kind == QLatin1String("gift")) {
        // Streakable gifts only chime when the streak finishes, so long
        // combo gifts do not spam the alert queue.
        if (event.hasGift && event.gift.streakable && !event.gift.repeatEnd) return;
        play(sound.gift, QStringLiteral("gift"));
    } else if (event.kind == QLatin1String("like_milestone")) {
        play(sound.likeMilestone, QStringLiteral("like_milestone"));
    } else if (event.kind == QLatin1String("join") && sound.joinAlertsEnabled) {
        tld::SoundCue chime;
        chime.enabled = true;
        chime.sound = QStringLiteral("chime");
        chime.volume = 0.8;
        play(chime, QStringLiteral("join"));
    }
}

// ---------------------------------------------------------------------------
// Dock registration
// ---------------------------------------------------------------------------

bool addDock(PluginContext &ctx, const char *id, const char *title, QWidget *widget) {
    if (!obs_frontend_add_dock_by_id(id, title, widget)) {
        logWarning(QStringLiteral("OBS refused to register dock '%1' (id already in use?)").arg(QString::fromUtf8(id)));
        delete widget;
        return false;
    }
    ctx.registeredDockIds << QString::fromUtf8(id);
    return true;
}

void introduceDocksOnFirstRun(PluginContext &ctx) {
    // OBS adds docks hidden (users normally open them from View > Docks).
    // On the very first run, reveal the Statistics dock so the plugin is
    // discoverable; afterwards OBS remembers the user's dock layout.
    QDir().mkpath(ctx.launch.dataDir);
    const QString flagPath = QDir(ctx.launch.dataDir).filePath(QStringLiteral("docks-introduced.flag"));
    if (QFileInfo::exists(flagPath)) return;
    auto *mw = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    if (!mw) return;
    auto *dock = mw->findChild<QDockWidget *>(QString::fromLatin1(kDockStatsId));
    if (!dock) return;
    dock->setFloating(false);
    dock->show();
    dock->raise();
    QFile flag(flagPath);
    if (flag.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        flag.write("1\n");
        flag.close();
        logInfo(QStringLiteral("First run: revealed the Statistics dock (View > Docks lists all TikTok LIVE docks)."));
    }
}

// Log which TikTok docks are shown after OBS applied the saved dock layout
// (DockState in user.ini). Helps support confirm that layout persistence works.
void logDockLayout() {
    auto *mw = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    if (!mw) return;
    struct Entry {
        const char *id;
        const char *label;
    };
    static constexpr Entry entries[] = {
        {kDockStatsId, "Statistics"},
        {kDockActivityId, "Activity"},
        {kDockAlertsId, "Alerts"},
        {kDockSettingsId, "Settings"},
        {kDockSessionId, "Session"},
    };
    QStringList parts;
    for (const auto &entry : entries) {
        auto *dock = mw->findChild<QDockWidget *>(QString::fromLatin1(entry.id));
        const bool shown = dock && !dock->isHidden();
        parts << QStringLiteral("%1=%2").arg(QString::fromLatin1(entry.label),
                                             shown ? QStringLiteral("shown") : QStringLiteral("hidden"));
    }
    logInfo(QStringLiteral("Dock layout after OBS restore: %1").arg(parts.join(QStringLiteral(", "))));
}

void registerUi(PluginContext &ctx) {
    if (ctx.uiAttempted || ctx.shuttingDown) return;
    if (!QCoreApplication::instance()) {
        logWarning(QStringLiteral("Qt application instance is not available; docks were not registered yet."));
        return;
    }
    if (obs_frontend_get_main_window() == nullptr) {
        logWarning(QStringLiteral("OBS frontend is not available; docks were not registered yet."));
        return;
    }
    if (!ctx.state) return;
    ctx.uiAttempted = true;

    ctx.statisticsDock = new tld::StatisticsDock(ctx.state);
    ctx.activityDock = new tld::ActivityDock(ctx.state);
    ctx.alertsDock = new tld::AlertsDock(ctx.state);
    ctx.settingsDock = new tld::SettingsDock(ctx.state);
    ctx.sessionDock = new tld::SessionDock(ctx.state);

    if (!addDock(ctx, kDockStatsId, "TikTok LIVE: Statistics", ctx.statisticsDock)) ctx.statisticsDock = nullptr;
    if (!addDock(ctx, kDockActivityId, "TikTok LIVE: Activity", ctx.activityDock)) ctx.activityDock = nullptr;
    if (!addDock(ctx, kDockAlertsId, "TikTok LIVE: Alerts", ctx.alertsDock)) ctx.alertsDock = nullptr;
    if (!addDock(ctx, kDockSettingsId, "TikTok LIVE: Settings", ctx.settingsDock)) ctx.settingsDock = nullptr;
    if (!addDock(ctx, kDockSessionId, "TikTok LIVE: Session", ctx.sessionDock)) ctx.sessionDock = nullptr;

    ctx.uiRegistered = !ctx.registeredDockIds.isEmpty();
    logInfo(QStringLiteral("Registered %1 docks (View > Docks > TikTok LIVE).").arg(ctx.registeredDockIds.size()));
}

void handleStartupEvent(PluginContext &ctx, int event);

void onFrontendEvent(obs_frontend_event event, void *data) {
    auto *ctx = static_cast<PluginContext *>(data);
    if (!ctx) return;
    // Frontend events are delivered on the OBS (Qt GUI) thread. If that ever
    // changes, marshal back to the GUI thread via the state object.
    QCoreApplication *app = QCoreApplication::instance();
    if (app && QThread::currentThread() != app->thread() && ctx->state) {
        QMetaObject::invokeMethod(
            ctx->state, [ctx, event]() { handleStartupEvent(*ctx, static_cast<int>(event)); }, Qt::QueuedConnection);
        return;
    }
    handleStartupEvent(*ctx, static_cast<int>(event));
}

void handleStartupEvent(PluginContext &ctx, int eventInt) {
    if (ctx.shuttingDown) return;
    const auto event = static_cast<obs_frontend_event>(eventInt);
    switch (event) {
    case OBS_FRONTEND_EVENT_FINISHED_LOADING:
        // Docks were registered during module post-load, before OBS restored
        // the saved dock layout. This event runs after that restore, so it is
        // the right place for first-run onboarding and a layout log line.
        registerUi(ctx);
        refreshStreamingState(ctx);
        ctx.frontendReadyHandled = true;
        introduceDocksOnFirstRun(ctx);
        logDockLayout();
        break;
    case OBS_FRONTEND_EVENT_STREAMING_STARTING:
    case OBS_FRONTEND_EVENT_STREAMING_STARTED:
    case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
    case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
        refreshStreamingState(ctx);
        break;
    case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
        refreshStreamingState(ctx);
        break;
    case OBS_FRONTEND_EVENT_EXIT:
        ctx.stopRequested = true;
        if (ctx.state) ctx.state->shutdown();
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void startPlugin() {
    if (g_ctx) return;
    auto *ctx = new PluginContext();
    g_ctx = ctx;
    ctx->launch = buildLaunchContext();

    logInfo(QStringLiteral("TikTok LIVE Dock plugin %1 (IPC protocol %2) starting. OBS %3, engine: %4")
                .arg(QStringLiteral(TLD_PLUGIN_VERSION))
                .arg(TLD_PROTOCOL_VERSION)
                .arg(ctx->launch.obsVersion.isEmpty() ? QStringLiteral("unknown") : ctx->launch.obsVersion,
                     ctx->launch.enginePath.isEmpty() ? QStringLiteral("<not found>") : ctx->launch.enginePath));
    if (ctx->launch.enginePath.isEmpty()) {
        logWarning(QStringLiteral("tld-engine.exe was not found. Install TikTok LIVE Dock or set TLD_ENGINE_PATH."));
    }

    ctx->state = new tld::AppState(ctx->launch);
    ctx->sounds = new tld::SoundPlayer();
    ctx->sounds->setSoundsDir(tld::resolveSoundsDir(ctx->launch.pluginDataDir));

    tld::AppState *state = ctx->state;
    QObject::connect(state, &tld::AppState::logMessage, state,
                     [](const QString &message) { logInfo(message); });
    QObject::connect(state, &tld::AppState::notice, state, [](const QString &level, const QString &message) {
        if (level == QLatin1String("error") || level == QLatin1String("warn")) logWarning(message);
        else logInfo(message);
    });
    QObject::connect(state, &tld::AppState::resync, state,
                     [](const QString &reason) { logInfo(QStringLiteral("Engine requested resync (%1).").arg(reason)); });
    QObject::connect(state, &tld::AppState::eventReceived, state,
                     [ctx](const tld::Event &event) { playEventSound(*ctx, event); });

    // OBS frontend events (docks are registered on FINISHED_LOADING).
    obs_frontend_add_event_callback(&onFrontendEvent, ctx);
    ctx->callbacksRegistered = true;

    // Start the engine connection immediately so it is ready before the UI
    // finishes loading. The sockets and timers live on the Qt GUI thread.
    state->start();

    // Register docks during module post-load. OBS loads modules before it
    // restores the saved dock layout (DockState in user.ini), so the docks
    // exist when that layout is applied. Docks added later (for example only
    // on FINISHED_LOADING) are not covered by OBS's restore, and the user's
    // visible docks and positions would not persist across OBS restarts.
    registerUi(*ctx);

    // Fallback: if FINISHED_LOADING was already delivered (plugin loaded
    // late) or never arrives, finish startup on the next event-loop turn.
    QTimer::singleShot(1500, state, [ctx]() {
        if (g_ctx != ctx || ctx->shuttingDown) return;
        if (ctx->frontendReadyHandled) return;
        if (obs_frontend_get_main_window() == nullptr) return;
        if (!ctx->uiAttempted) {
            logWarning(QStringLiteral("FINISHED_LOADING was not observed; registering docks via fallback timer."));
            registerUi(*ctx);
            refreshStreamingState(*ctx);
        }
        ctx->frontendReadyHandled = true;
        introduceDocksOnFirstRun(*ctx);
        logDockLayout();
    });
}

void stopPlugin() {
    PluginContext *ctx = g_ctx;
    if (!ctx) return;
    g_ctx = nullptr;
    ctx->shuttingDown = true;

    if (ctx->callbacksRegistered) {
        obs_frontend_remove_event_callback(&onFrontendEvent, ctx);
        ctx->callbacksRegistered = false;
    }
    if (ctx->state) ctx->state->shutdown();

    const bool frontendAlive = obs_frontend_get_main_window() != nullptr;
    if (frontendAlive) {
        for (const QString &id : ctx->registeredDockIds) {
            obs_frontend_remove_dock(id.toUtf8().constData());
        }
    }
    ctx->registeredDockIds.clear();
    ctx->statisticsDock = nullptr;
    ctx->activityDock = nullptr;
    ctx->alertsDock = nullptr;
    ctx->settingsDock = nullptr;
    ctx->sessionDock = nullptr;

    delete ctx->state;
    ctx->state = nullptr;
    delete ctx->sounds;
    ctx->sounds = nullptr;
    delete ctx;
}

} // namespace

bool obs_module_load(void) {
    blog(LOG_INFO, "%s module loaded (built " __DATE__ " " __TIME__ ").", kLogPrefix);
    return true;
}

void obs_module_post_load(void) {
    // OBS calls this after the main window exists but before it restores the
    // saved dock layout, so this is the correct time to add the docks.
    startPlugin();
}

void obs_module_unload(void) {
    stopPlugin();
    blog(LOG_INFO, "%s module unloaded.", kLogPrefix);
}
