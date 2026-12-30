// "+2 −2" after a file's name, or in a heading: what was added in green, what was taken out in red.
#pragma once

#include <QPainter>
#include <QRegularExpression>
#include <QString>

namespace DiffCounts {

inline QColor added(bool dark) { return QColor(dark ? "#4ade80" : "#15803d"); }
inline QColor removed(bool dark) { return QColor(dark ? "#f87171" : "#dc2626"); }

// A heading as rich text: every "+5 −5" in it coloured, the rest as it was.
inline QString coloured(const QString &plain, bool dark) {
    static const QRegularExpression counts(QStringLiteral("\\+(\\d+) −(\\d+)"));
    QString html = plain.toHtmlEscaped();
    html.replace(counts, QStringLiteral("<span style=\"color:%1\">+\\1</span> <span style=\"color:%2\">−\\2</span>")
                             .arg(added(dark).name(), removed(dark).name()));
    return html;
}

// A file's name and its counts, in the painter's font; a long path loses its middle, never the counts.
inline void paint(QPainter &painter, const QRect &room, const QString &path, int ins, int del, const QColor &text) {
    const bool dark = text.lightness() > 127;
    const QFontMetrics metrics = painter.fontMetrics();
    const QString plus = QStringLiteral("+%1").arg(ins), minus = QStringLiteral("−%1").arg(del);
    const int gap = metrics.horizontalAdvance(QStringLiteral("   ")), space = metrics.horizontalAdvance(QLatin1Char(' '));
    const int counts = metrics.horizontalAdvance(plus) + space + metrics.horizontalAdvance(minus);
    const QString shown = metrics.elidedText(path, Qt::ElideMiddle, qMax(0, room.width() - gap - counts));
    int x = room.left();
    const auto put = [&](const QString &words, const QColor &colour, int after) {
        painter.setPen(colour);
        painter.drawText(QRect(x, room.top(), qMax(0, room.right() - x + 1), room.height()), Qt::AlignLeft | Qt::AlignVCenter, words);
        x += metrics.horizontalAdvance(words) + after;
    };
    put(shown, text, gap);
    put(plus, added(dark), space);
    put(minus, removed(dark), 0);
}

} // namespace DiffCounts
