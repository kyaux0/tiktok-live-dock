#pragma once

#include "paths.h"
#include <QString>
#include <QStringList>

namespace tld {

// Arguments passed to tld-engine.exe when the plugin launches it.
QStringList buildEngineArgs(const LaunchContext &ctx);

// Start the engine detached, without a console window. Returns false and
// fills `error` when the process could not be created.
bool launchEngine(const LaunchContext &ctx, QString *error);

} // namespace tld
