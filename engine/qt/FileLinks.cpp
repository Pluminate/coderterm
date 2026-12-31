// Terminal engine, part of CoderTerm: change it only from the CoderTerm repository.
#include "FileLinks.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

FileLink findFileLink(const QString &lineText, int col, const QStringList &baseDirs) {
    FileLink result;
    if (col < 0 || col >= lineText.size()) return result;
    if (lineText[col].isSpace()) return result;

    auto isHardDelim = [](QChar ch) {
        return ch.isSpace() || ch == QLatin1Char('\'') || ch == QLatin1Char('"') ||
               ch == QLatin1Char('`') || ch == QLatin1Char('<') || ch == QLatin1Char('>') ||
               ch == QLatin1Char('[') || ch == QLatin1Char(']') || ch == QLatin1Char('{') ||
               ch == QLatin1Char('}');
    };
    if (isHardDelim(lineText[col])) return result;

    int left = col;
    while (left > 0 && !isHardDelim(lineText[left - 1])) --left;
    int right = col + 1;
    while (right < lineText.size() && !isHardDelim(lineText[right])) ++right;

    // Strip surrounding parentheses/punctuation that are not part of path(line[,col])
    while (left < right && (lineText[left] == QLatin1Char('(') || lineText[left] == QLatin1Char(',') ||
                            lineText[left] == QLatin1Char(';'))) {
        ++left;
    }
    while (right > left) {
        const QChar last = lineText[right - 1];
        if (last == QLatin1Char(',') || last == QLatin1Char(';') || last == QLatin1Char('!') ||
            last == QLatin1Char('?') || last == QLatin1Char(':') || last == QLatin1Char('.')) {
            --right;
            continue;
        }
        if (last == QLatin1Char(')')) {
            // Keep trailing ')' only if there is a matching '(' inside the token (e.g. foo.cpp(42,10))
            const QStringView sub = QStringView(lineText).mid(left, right - left);
            if (!sub.contains(QLatin1Char('('))) {
                --right;
                continue;
            }
        }
        break;
    }
    if (col < left || col >= right) return result;

    QString token = lineText.mid(left, right - left);
    if (token.isEmpty()) return result;

    QString rawPath = token;
    int lineNum = 0;
    int colNum = 1;

    // Handle file:// URLs
    if (rawPath.startsWith(QStringLiteral("file://"))) {
        const QUrl url(rawPath);
        if (url.isLocalFile()) {
            rawPath = url.toLocalFile();
            if (url.hasFragment()) {
                const QString frag = url.fragment();
                static const QRegularExpression fragRe(QStringLiteral("^L(\\d+)(?:C(\\d+))?(?:-L?\\d+)?$"));
                const QRegularExpressionMatch fm = fragRe.match(frag);
                if (fm.hasMatch()) {
                    lineNum = fm.captured(1).toInt();
                    if (!fm.captured(2).isEmpty()) colNum = fm.captured(2).toInt();
                }
            }
        }
    }

    // Parse #L<line> or #L<line>-L<end> suffix
    if (lineNum == 0) {
        static const QRegularExpression hashRe(QStringLiteral("^(.*)#L(\\d+)(?:C(\\d+))?(?:-L?\\d+)?$"));
        const QRegularExpressionMatch hm = hashRe.match(rawPath);
        if (hm.hasMatch()) {
            rawPath = hm.captured(1);
            lineNum = hm.captured(2).toInt();
            if (!hm.captured(3).isEmpty()) colNum = hm.captured(3).toInt();
        }
    }

    // Parse (line) or (line,col) suffix
    if (lineNum == 0) {
        static const QRegularExpression parenRe(QStringLiteral("^(.*)\\((\\d+)(?:,(\\d+))?\\)$"));
        const QRegularExpressionMatch pm = parenRe.match(rawPath);
        if (pm.hasMatch()) {
            rawPath = pm.captured(1);
            lineNum = pm.captured(2).toInt();
            if (!pm.captured(3).isEmpty()) colNum = pm.captured(3).toInt();
        }
    }

    // Parse :line:col or :line suffix
    if (lineNum == 0) {
        static const QRegularExpression colonColRe(QStringLiteral("^(.+):(\\d+):(\\d+)$"));
        static const QRegularExpression colonLineRe(QStringLiteral("^(.+):(\\d+)$"));
        if (const QRegularExpressionMatch cm = colonColRe.match(rawPath); cm.hasMatch()) {
            rawPath = cm.captured(1);
            lineNum = cm.captured(2).toInt();
            colNum = cm.captured(3).toInt();
        } else if (const QRegularExpressionMatch lm = colonLineRe.match(rawPath); lm.hasMatch()) {
            rawPath = lm.captured(1);
            lineNum = lm.captured(2).toInt();
        }
    }

    if (rawPath.isEmpty()) return result;

    auto resolveExistingFile = [&](const QString &candidate) -> QString {
        QString p = candidate;
        if (p.startsWith(QStringLiteral("~/"))) p = QDir::homePath() + p.mid(1);
        if (QDir::isAbsolutePath(p)) {
            const QFileInfo fi(p);
            return fi.isFile() ? fi.absoluteFilePath() : QString();
        }
        for (const QString &base : baseDirs) {
            if (base.isEmpty()) continue;
            const QFileInfo fi(QDir(base).filePath(p));
            if (fi.isFile()) return fi.absoluteFilePath();
        }
        return QString();
    };

    QString resolved = resolveExistingFile(rawPath);
    if (resolved.isEmpty() && (rawPath.startsWith(QStringLiteral("a/")) || rawPath.startsWith(QStringLiteral("b/")))) {
        resolved = resolveExistingFile(rawPath.mid(2));
    }
    if (resolved.isEmpty()) return result;

    result.startCol = left;
    result.endCol = right;
    result.filePath = resolved;
    result.line = lineNum;
    result.column = std::max(1, colNum);
    return result;
}
