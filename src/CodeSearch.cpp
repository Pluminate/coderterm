#include "CodeSearch.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>

namespace {
constexpr int kMaxHits = 400;

void git(const QString &repository, const QStringList &args, QObject *context, std::function<void(const QByteArray &)> done) {
    auto *process = new QProcess(context);
    process->setWorkingDirectory(repository);
    QObject::connect(process, &QProcess::finished, context, [process, done] {
        done(process->readAllStandardOutput());
        process->deleteLater();
    });
    QObject::connect(process, &QProcess::errorOccurred, context, [process, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return; // anything else still finishes
        done({});
        process->deleteLater();
    });
    QTimer::singleShot(15000, process, [process] { process->kill(); });
    process->start(QStringLiteral("git"), args);
}
}

QString CodeSearch::repositoryOf(const QString &dir) {
    if (dir.isEmpty()) return {};
    for (QDir d(dir);;) {
        if (QFileInfo::exists(d.filePath(QStringLiteral(".git")))) return d.absolutePath();
        if (!d.cdUp()) return {};
    }
}

bool CodeSearch::isName(const QString &word) {
    static const QRegularExpression name(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{1,127}$"));
    return name.match(word).hasMatch();
}

void CodeSearch::find(const QString &repository, const QString &name, QObject *context,
                      std::function<void(const QList<Hit> &)> done) {
    // -z: a path may hold colons.
    git(repository, {"grep", "-n", "-z", "-I", "-w", "-F", "--untracked", "--no-color", "-e", name}, context,
        [repository, name, done](const QByteArray &out) {
            const QString n = QRegularExpression::escape(name);
            const QRegularExpression definition(
                QStringLiteral("\\b(class|struct|interface|object|enum(\\s+class)?|trait|type|typealias|def|fun|func|fn|"
                               "protocol|record|namespace|function)\\s+(<[^>]*>\\s*)?([\\w<>?]+\\.)?%1\\b").arg(n));
            // "class Foo;" only says that one exists.
            const QRegularExpression forward(QStringLiteral("^\\s*(class|struct)\\s+%1\\s*;").arg(n));
            QList<Hit> hits;
            for (const QByteArray &row : out.split('\n')) {
                const QList<QByteArray> parts = row.split('\0');
                if (parts.size() < 3) continue;
                Hit hit;
                hit.path = QDir(repository).filePath(QString::fromUtf8(parts[0]));
                hit.line = parts[1].toInt();
                hit.text = QString::fromUtf8(parts[2].left(400)).trimmed();
                hit.definition = definition.match(hit.text).hasMatch() && !forward.match(hit.text).hasMatch();
                hits.append(hit);
            }
            std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.definition > b.definition; });
            done(hits.mid(0, kMaxHits));
        });
}

void CodeSearch::locate(const QString &repository, const QString &name, QObject *context,
                        std::function<void(const QStringList &)> done) {
    git(repository, {"ls-files", "-z", "--cached", "--others", "--exclude-standard"}, context,
        [repository, name, done](const QByteArray &out) {
            QStringList found;
            const QString tail = QLatin1Char('/') + name;
            for (const QByteArray &row : out.split('\0')) {
                const QString path = QString::fromUtf8(row);
                if (path != name && !path.endsWith(tail)) continue;
                found << QDir(repository).filePath(path);
                if (found.size() >= kMaxHits) break;
            }
            done(found);
        });
}
