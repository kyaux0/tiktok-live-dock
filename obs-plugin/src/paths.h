#pragma once

#include "version.h"
#include <QString>

namespace tld {

quint32 fnv1a32(const QByteArray &data);

// IPC endpoint name (without the \\.\pipe\ prefix) shared with the engine.
QString defaultPipeName();

// Engine data directory: TLD_DATA_DIR or %LOCALAPPDATA%\TikTokLIVEDock.
QString dataDir();
QString tokenFile(const QString &dataDir);
QString runtimeFile(const QString &dataDir);

// Directory containing the running plugin DLL (or test executable).
QString moduleDir();

// Installed plugin data root: %PROGRAMDATA%\obs-studio\plugins\tiktok-live-dock.
QString programDataDir();

struct LaunchContext {
    quint32 obsPid = 0;
    QString obsExe;
    QString obsRoot;
    QString obsVersion;
    QString pluginVersion = QStringLiteral(TLD_PLUGIN_VERSION);
    QString enginePath;
    QString pluginDataDir;
    QString dataDir;
    QString pipeName;

    bool valid() const { return !enginePath.isEmpty() && obsPid != 0; }
};

// Resolution order:
//   engine:  TLD_ENGINE_PATH -> <ProgramData>\...\engine\tld-engine.exe
//            -> <module-dir>\tiktok-live-dock\engine\tld-engine.exe
//   data:    TLD_PLUGIN_DATA_DIR -> ProgramData layout -> <module-dir>\tiktok-live-dock
QString resolveEnginePath(const QString &moduleDir);
QString resolvePluginDataDir(const QString &moduleDir, const QString &enginePath);
QString resolveSoundsDir(const QString &pluginDataDir);

} // namespace tld
