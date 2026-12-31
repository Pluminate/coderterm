#pragma once
// Terminal engine, part of CoderTerm: change it only from the CoderTerm repository.
#include <QString>
#include <QStringList>

// A "path:line:column" reference found in terminal output, for hosts that can open files.
struct FileLink {
    int lineIdx = -1;
    int startCol = 0;
    int endCol = 0;   // exclusive
    QString filePath;
    int line = 0;     // 1-based, 0 if unspecified
    int column = 1;   // 1-based

    bool isValid() const { return !filePath.isEmpty() && endCol > startCol; }
    bool operator==(const FileLink &) const = default;
};

// The link covering index `col` of `lineText`; relative paths are resolved against `baseDirs`. Only existing files match.
FileLink findFileLink(const QString &lineText, int col, const QStringList &baseDirs);
