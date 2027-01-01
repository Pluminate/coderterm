#pragma once
#include <QRegularExpression>
#include <QString>
#include <QStringList>

// The font chosen in Settings for what is read and typed: the terminal, the chat and the file preview.
// An empty family means each platform's own.
namespace TextFont {
constexpr int kBaseSize = 13, kSmallest = 9, kLargest = 28;
#ifdef Q_OS_MACOS
constexpr int kDefaultSize = 15;
#else
constexpr int kDefaultSize = 13;
#endif
inline QString chosenFamily;
inline int chosenSize = kDefaultSize;

inline void set(const QString &family, int size) {
    chosenFamily = family;
    chosenSize = size < kSmallest || size > kLargest ? kDefaultSize : size;
}
// A size picked for the 13px baseline, in proportion to the chosen one.
inline int scaled(int px) { return qMax(1, qRound(px * double(chosenSize) / kBaseSize)); }
inline QStringList monospace() {
    QStringList families{QStringLiteral("Menlo"), QStringLiteral("Consolas")};
    if (!chosenFamily.isEmpty()) families.prepend(chosenFamily);
    return families;
}
// The same for a style sheet written for the default.
inline QString apply(QString sheet) {
    static const QRegularExpression size(QStringLiteral("font-size: (\\d+)px"));
    qsizetype from = 0;
    for (QRegularExpressionMatch m; (m = size.match(sheet, from)).hasMatch();) {
        const QString next = QStringLiteral("font-size: %1px").arg(scaled(m.captured(1).toInt()));
        sheet.replace(m.capturedStart(), m.capturedLength(), next);
        from = m.capturedStart() + next.size();
    }
    if (!chosenFamily.isEmpty())
        sheet.replace(QStringLiteral("font-family: Menlo,"), QStringLiteral("font-family: \"%1\", Menlo,").arg(chosenFamily));
    return sheet;
}
}
