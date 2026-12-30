#pragma once

#include "protocol.h"
#include <QString>

namespace tld {

QString formatNumber(quint64 value);
QString formatUsd(double value);
QString formatDuration(quint64 ms);
QString formatClock(quint64 timestampMs);              // local HH:mm:ss
QString formatDateTime(quint64 timestampMs);           // local "MMM d, HH:mm"
QString formatBytes(quint64 bytes);

QString kindLabel(const QString &kind);
QString kindBadge(const QString &kind);
QString kindColor(const QString &kind);
QString sourceLabel(const QString &source);            // empty for real data
QString connectionStateLabel(const QString &state);
QString errorClassLabel(const QString &errorClass);
QString updateStateText(const UpdateStatus &u);
QString soundFileName(const QString &sound);           // maps cue name -> assets file

} // namespace tld
