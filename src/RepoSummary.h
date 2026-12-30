// The branch a folder is on and how much is uncommitted there, new files included: a new file's lines are
// as much a change as an edited one's, and `git diff` leaves them out.
#pragma once

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QString>

struct RepoSummary {
    QString branch;
    int files = 0, added = 0, removed = 0;

    // Waits for git: not for the window's thread.
    static RepoSummary read(const QString &folder) {
        const auto git = [&folder](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(folder);
            p.start(QStringLiteral("git"), QStringList{QStringLiteral("--no-optional-locks")} + args);
            if (!p.waitForFinished(5000) || p.exitCode() != 0) return QByteArray();
            return p.readAllStandardOutput();
        };
        RepoSummary out;
        const QString top = QString::fromUtf8(git({"rev-parse", "--show-toplevel"})).trimmed();
        if (top.isEmpty()) return out;
        out.branch = QString::fromUtf8(git({"branch", "--show-current"})).trimmed();
        if (out.branch.isEmpty()) out.branch = QString::fromUtf8(git({"rev-parse", "--short", "HEAD"})).trimmed();
        for (const QByteArray &line : git({"diff", "HEAD", "--numstat"}).split('\n')) {
            const QList<QByteArray> parts = line.split('\t');
            if (parts.size() < 3) continue;
            ++out.files;
            out.added += parts[0].toInt(); // "-" for a binary file
            out.removed += parts[1].toInt();
        }
        const QList<QByteArray> fresh = git({"-C", top, "ls-files", "--others", "--exclude-standard", "-z"}).split('\0');
        int counted = 0;
        for (const QByteArray &name : fresh) {
            if (name.isEmpty()) continue;
            ++out.files;
            QFile file(QDir(top).filePath(QString::fromUtf8(name)));
            if (++counted > 500 || file.size() > 1000000 || !file.open(QIODevice::ReadOnly)) continue;
            const QByteArray text = file.readAll();
            if (text.left(8000).contains('\0')) continue; // binary
            out.added += int(text.count('\n')) + (!text.isEmpty() && !text.endsWith('\n'));
        }
        return out;
    }
};
