#include "format.h"

#include <QDateTime>
#include <QLocale>

namespace tld {

QString formatNumber(quint64 value) {
    static const QLocale locale(QLocale::English, QLocale::UnitedStates);
    return locale.toString(static_cast<qulonglong>(value));
}

QString formatUsd(double value) {
    if (!(value >= 0.0)) return QStringLiteral("$0.00");
    return QStringLiteral("$") + QString::number(value, 'f', 2);
}

QString formatDuration(quint64 ms) {
    const quint64 totalSec = ms / 1000;
    const quint64 h = totalSec / 3600;
    const quint64 m = (totalSec % 3600) / 60;
    const quint64 s = totalSec % 60;
    if (h > 0) {
        return QStringLiteral("%1h %2m %3s")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    if (m > 0) {
        return QStringLiteral("%1m %2s").arg(m).arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1s").arg(s);
}

QString formatClock(quint64 timestampMs) {
    if (timestampMs == 0) return QStringLiteral("--:--:--");
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(timestampMs));
    return dt.toLocalTime().toString(QStringLiteral("HH:mm:ss"));
}

QString formatDateTime(quint64 timestampMs) {
    if (timestampMs == 0) return QStringLiteral("--");
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(timestampMs));
    return dt.toLocalTime().toString(QStringLiteral("MMM d, HH:mm"));
}

QString formatBytes(quint64 bytes) {
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024ull * 1024) return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
}

QString kindLabel(const QString &kind) {
    if (kind == QLatin1String("comment")) return QStringLiteral("Chat");
    if (kind == QLatin1String("gift")) return QStringLiteral("Gift");
    if (kind == QLatin1String("like")) return QStringLiteral("Like");
    if (kind == QLatin1String("follow")) return QStringLiteral("Follow");
    if (kind == QLatin1String("join")) return QStringLiteral("Join");
    if (kind == QLatin1String("fan_club")) return QStringLiteral("Fan Club");
    if (kind == QLatin1String("share")) return QStringLiteral("Share");
    if (kind == QLatin1String("viewer_stats")) return QStringLiteral("Viewers");
    if (kind == QLatin1String("like_milestone")) return QStringLiteral("Milestone");
    if (kind == QLatin1String("connected")) return QStringLiteral("Connected");
    if (kind == QLatin1String("disconnected")) return QStringLiteral("Disconnected");
    if (kind == QLatin1String("stream_end")) return QStringLiteral("Stream ended");
    if (kind == QLatin1String("session_start")) return QStringLiteral("Session start");
    if (kind == QLatin1String("session_end")) return QStringLiteral("Session end");
    if (kind == QLatin1String("system")) return QStringLiteral("System");
    return kind.isEmpty() ? QStringLiteral("Event") : kind;
}

QString kindBadge(const QString &kind) {
    if (kind == QLatin1String("comment")) return QStringLiteral("CHAT");
    if (kind == QLatin1String("gift")) return QStringLiteral("GIFT");
    if (kind == QLatin1String("like")) return QStringLiteral("LIKE");
    if (kind == QLatin1String("follow")) return QStringLiteral("FOLLOW");
    if (kind == QLatin1String("join")) return QStringLiteral("JOIN");
    if (kind == QLatin1String("fan_club")) return QStringLiteral("FAN");
    if (kind == QLatin1String("share")) return QStringLiteral("SHARE");
    if (kind == QLatin1String("viewer_stats")) return QStringLiteral("VIEW");
    if (kind == QLatin1String("like_milestone")) return QStringLiteral("MILESTONE");
    return kindLabel(kind).toUpper();
}

QString kindColor(const QString &kind) {
    if (kind == QLatin1String("comment")) return QStringLiteral("#7cc4ff");
    if (kind == QLatin1String("gift")) return QStringLiteral("#ffc857");
    if (kind == QLatin1String("follow")) return QStringLiteral("#3ddc97");
    if (kind == QLatin1String("join")) return QStringLiteral("#8fa3bf");
    if (kind == QLatin1String("share")) return QStringLiteral("#b99cff");
    if (kind == QLatin1String("fan_club")) return QStringLiteral("#25f4ee");
    if (kind == QLatin1String("like_milestone")) return QStringLiteral("#fe2c55");
    if (kind == QLatin1String("connected")) return QStringLiteral("#3ddc97");
    if (kind == QLatin1String("disconnected") || kind == QLatin1String("stream_end"))
        return QStringLiteral("#f5b84d");
    return QStringLiteral("#8d95a8");
}

QString sourceLabel(const QString &source) {
    if (source == QLatin1String("simulated")) return QStringLiteral("SIMULATED");
    if (source == QLatin1String("derived")) return QStringLiteral("DERIVED");
    return QString();
}

QString connectionStateLabel(const QString &state) {
    if (state == QLatin1String("disconnected")) return QStringLiteral("Not monitoring");
    if (state == QLatin1String("connecting")) return QStringLiteral("Connecting");
    if (state == QLatin1String("connected")) return QStringLiteral("Connected");
    if (state == QLatin1String("reconnecting")) return QStringLiteral("Reconnecting");
    if (state == QLatin1String("ended")) return QStringLiteral("Stream ended");
    if (state == QLatin1String("error")) return QStringLiteral("Error");
    return state;
}

QString errorClassLabel(const QString &errorClass) {
    if (errorClass == QLatin1String("auth")) return QStringLiteral("Signing / API key");
    if (errorClass == QLatin1String("rate_limited")) return QStringLiteral("Rate limited");
    if (errorClass == QLatin1String("offline")) return QStringLiteral("Streamer offline");
    if (errorClass == QLatin1String("user_not_found")) return QStringLiteral("User not found");
    if (errorClass == QLatin1String("network")) return QStringLiteral("Network");
    if (errorClass == QLatin1String("protocol")) return QStringLiteral("Protocol");
    if (errorClass == QLatin1String("configuration")) return QStringLiteral("Setup");
    if (errorClass == QLatin1String("unknown")) return QStringLiteral("Unknown error");
    return errorClass;
}

QString updateStateText(const UpdateStatus &u) {
    const QString v = u.availableVersion.isEmpty() ? QStringLiteral("new version") : u.availableVersion;
    if (u.state == QLatin1String("idle")) return QStringLiteral("Updates have not been checked yet.");
    if (u.state == QLatin1String("checking")) return QStringLiteral("Checking for updates\u2026");
    if (u.state == QLatin1String("up_to_date")) {
        return QStringLiteral("You are on the latest version (%1).").arg(u.currentVersion);
    }
    if (u.state == QLatin1String("available")) {
        return QStringLiteral("Version %1 is available (you have %2).").arg(v, u.currentVersion);
    }
    if (u.state == QLatin1String("downloading")) {
        return QStringLiteral("Downloading and verifying %1\u2026").arg(v);
    }
    if (u.state == QLatin1String("waiting_for_exit")) {
        return QStringLiteral("Update %1 is ready. It will install after OBS closes.").arg(v);
    }
    if (u.state == QLatin1String("ready_to_restart")) {
        return QStringLiteral("Update %1 is ready. Restart OBS to finish.").arg(v);
    }
    if (u.state == QLatin1String("installing")) return QStringLiteral("Installing update\u2026");
    if (u.state == QLatin1String("done")) {
        return QStringLiteral("Update %1 installed. Restart OBS to finish.").arg(v);
    }
    if (u.state == QLatin1String("failed")) {
        return u.error.isEmpty() ? QStringLiteral("Update failed.") : QStringLiteral("Update failed: %1").arg(u.error);
    }
    return u.state;
}

QString soundFileName(const QString &sound) {
    if (sound == QLatin1String("chime")) return QStringLiteral("chime.wav");
    if (sound == QLatin1String("pop")) return QStringLiteral("pop.wav");
    if (sound == QLatin1String("coin")) return QStringLiteral("coin.wav");
    return QString();
}

} // namespace tld
