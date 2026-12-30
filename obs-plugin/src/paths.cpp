#include "paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tld {

quint32 fnv1a32(const QByteArray &data) {
    quint32 hash = 0x811c9dc5u;
    for (const char c : data) {
        hash ^= static_cast<quint8>(c);
        hash *= 0x01000193u;
    }
    return hash;
}

QString defaultPipeName() {
    const QString override = qEnvironmentVariable("TLD_PIPE_NAME").trimmed();
    if (!override.isEmpty()) return override;
    QString user = qEnvironmentVariable("USERNAME");
    if (user.isEmpty()) user = qEnvironmentVariable("USER");
    const QByteArray bytes = user.toLower().toUtf8();
    return QStringLiteral("tiktok-live-dock-v4-%1").arg(fnv1a32(bytes), 8, 16, QLatin1Char('0'));
}

QString dataDir() {
    const QString override = qEnvironmentVariable("TLD_DATA_DIR").trimmed();
    if (!override.isEmpty()) return QDir::cleanPath(override);
#ifdef Q_OS_WIN
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    if (!local.isEmpty()) return QDir::cleanPath(local + QStringLiteral("/TikTokLIVEDock"));
#endif
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
                           QStringLiteral("/TikTokLIVEDock"));
}

QString tokenFile(const QString &dir) { return QDir(dir).filePath(QStringLiteral("engine.token")); }
QString runtimeFile(const QString &dir) { return QDir(dir).filePath(QStringLiteral("runtime.json")); }

QString moduleDir() {
#ifdef Q_OS_WIN
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&moduleDir), &mod) &&
        mod) {
        wchar_t buffer[4096];
        const DWORD len = GetModuleFileNameW(mod, buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
        if (len > 0 && len < sizeof(buffer) / sizeof(buffer[0])) {
            return QFileInfo(QString::fromWCharArray(buffer, static_cast<int>(len))).absolutePath();
        }
    }
#endif
    return QDir::currentPath();
}

QString programDataDir() {
    QString base = qEnvironmentVariable("ProgramData");
    if (base.isEmpty()) base = QStringLiteral("C:/ProgramData");
    return QDir::cleanPath(base + QStringLiteral("/obs-studio/plugins/tiktok-live-dock"));
}

QString resolveEnginePath(const QString &moduleDirPath) {
    const QString override = qEnvironmentVariable("TLD_ENGINE_PATH").trimmed();
    if (!override.isEmpty()) return QDir::cleanPath(override);

    const QString installed = QDir(programDataDir()).filePath(QStringLiteral("engine/tld-engine.exe"));
    if (QFileInfo::exists(installed)) return installed;

    const QString relative =
        QDir(moduleDirPath).filePath(QStringLiteral("tiktok-live-dock/engine/tld-engine.exe"));
    if (QFileInfo::exists(relative)) return relative;

    return QString();
}

QString resolvePluginDataDir(const QString &moduleDirPath, const QString &enginePath) {
    const QString override = qEnvironmentVariable("TLD_PLUGIN_DATA_DIR").trimmed();
    if (!override.isEmpty()) return QDir::cleanPath(override);

    const QString programData = programDataDir();
    const QString cleanEngine = QDir::cleanPath(enginePath);
    if (cleanEngine.startsWith(programData + QLatin1Char('/'), Qt::CaseInsensitive)) return programData;

    const QString relativeRoot = QDir(moduleDirPath).filePath(QStringLiteral("tiktok-live-dock"));
    if (cleanEngine.startsWith(relativeRoot + QLatin1Char('/'), Qt::CaseInsensitive)) return relativeRoot;

    if (!cleanEngine.isEmpty()) {
        const QFileInfo fi(cleanEngine);
        const QDir engineDir = fi.absoluteDir();
        if (engineDir.dirName().compare(QStringLiteral("engine"), Qt::CaseInsensitive) == 0) {
            const QString parent = engineDir.absolutePath() + QStringLiteral("/..");
            return QDir::cleanPath(parent);
        }
    }
    return QString();
}

QString resolveSoundsDir(const QString &pluginDataDirPath) {
    const QString override = qEnvironmentVariable("TLD_SOUNDS_DIR").trimmed();
    if (!override.isEmpty()) return QDir::cleanPath(override);
    if (pluginDataDirPath.isEmpty()) return QString();
    return QDir(pluginDataDirPath).filePath(QStringLiteral("sounds"));
}

} // namespace tld
