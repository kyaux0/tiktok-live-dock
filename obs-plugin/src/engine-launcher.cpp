#include "engine-launcher.h"

#include <QDir>
#include <QFileInfo>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vector>
#else
#include <QProcess>
#endif

namespace tld {

QStringList buildEngineArgs(const LaunchContext &ctx) {
    QStringList args;
    auto add = [&args](const QString &flag, const QString &value) {
        if (!value.isEmpty()) {
            args << flag << value;
        }
    };
    if (!ctx.dataDir.isEmpty()) add(QStringLiteral("--data-dir"), ctx.dataDir);
    if (!ctx.pipeName.isEmpty()) add(QStringLiteral("--pipe"), ctx.pipeName);
    if (!ctx.pluginDataDir.isEmpty()) add(QStringLiteral("--plugin-data-dir"), ctx.pluginDataDir);
    if (ctx.obsPid != 0) {
        const QString pid = QString::number(ctx.obsPid);
        args << QStringLiteral("--parent-pid") << pid << QStringLiteral("--obs-pid") << pid;
    }
    add(QStringLiteral("--obs-exe"), ctx.obsExe);
    add(QStringLiteral("--obs-root"), ctx.obsRoot);
    add(QStringLiteral("--obs-version"), ctx.obsVersion);
    add(QStringLiteral("--plugin-version"), ctx.pluginVersion);
    return args;
}

bool launchEngine(const LaunchContext &ctx, QString *error) {
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (ctx.enginePath.isEmpty()) return fail(QStringLiteral("Engine executable path is not resolved."));
    if (!QFileInfo::exists(ctx.enginePath)) {
        return fail(QStringLiteral("Engine executable not found at %1").arg(ctx.enginePath));
    }
    const QStringList args = buildEngineArgs(ctx);

#ifdef Q_OS_WIN
    auto quote = [](const QString &a) -> QString {
        if (!a.isEmpty() && !a.contains(QLatin1Char(' ')) && !a.contains(QLatin1Char('\t')) &&
            !a.contains(QLatin1Char('"'))) {
            return a;
        }
        QString out = QStringLiteral("\"");
        int backslashes = 0;
        for (const QChar ch : a) {
            if (ch == QLatin1Char('\\')) {
                ++backslashes;
            } else if (ch == QLatin1Char('"')) {
                out += QString(backslashes * 2 + 1, QLatin1Char('\\'));
                out += ch;
                backslashes = 0;
            } else {
                out += QString(backslashes, QLatin1Char('\\'));
                backslashes = 0;
                out += ch;
            }
        }
        out += QString(backslashes * 2, QLatin1Char('\\'));
        out += QLatin1Char('"');
        return out;
    };

    const QString engine = QDir::toNativeSeparators(ctx.enginePath);
    QString commandLine = quote(engine);
    for (const QString &a : args) {
        commandLine += QLatin1Char(' ');
        commandLine += quote(a);
    }
    std::vector<wchar_t> mutableCmd(commandLine.size() + 1);
    commandLine.toWCharArray(mutableCmd.data());
    mutableCmd[commandLine.size()] = L'\0';

    const QString workDir = QFileInfo(ctx.enginePath).absolutePath();
    std::vector<wchar_t> workDirW(workDir.size() + 1);
    workDir.toWCharArray(workDirW.data());
    workDirW[workDir.size()] = L'\0';

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                   nullptr, workDirW.data(), &si, &pi);
    if (!ok) {
        const DWORD code = GetLastError();
        return fail(QStringLiteral("Could not start engine at %1 (Win32 error %2)").arg(engine).arg(code));
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    return QProcess::startDetached(ctx.enginePath, args) ||
           fail(QStringLiteral("Could not start engine at %1").arg(ctx.enginePath));
#endif
}

} // namespace tld
