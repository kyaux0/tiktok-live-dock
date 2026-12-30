#pragma once

#include <QColor>
#include <QString>

namespace tld {

// Dark, compact stylesheet applied to each dock's root widget only, so it
// never leaks into the rest of the OBS user interface.
QString darkStyleSheet();

namespace colors {
inline QColor accent() { return QColor(QStringLiteral("#fe2c55")); }
inline QColor accent2() { return QColor(QStringLiteral("#25f4ee")); }
inline QColor ok() { return QColor(QStringLiteral("#3ddc97")); }
inline QColor warn() { return QColor(QStringLiteral("#f5b84d")); }
inline QColor error() { return QColor(QStringLiteral("#ff6b6b")); }
inline QColor muted() { return QColor(QStringLiteral("#8d95a8")); }
inline QColor text() { return QColor(QStringLiteral("#e6e9f0")); }
} // namespace colors

} // namespace tld
