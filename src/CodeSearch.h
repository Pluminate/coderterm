#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

class QObject;

// Looking a name up in a project with git's own search: text matches, with no index and no parsing.
namespace CodeSearch {
struct Hit {
    QString path; // absolute
    int line = 0;
    QString text;
    bool definition = false;
};

QString repositoryOf(const QString &dir); // empty outside a Git repository
bool isName(const QString &word);
// Calls back with the whole-word matches, definitions first. Nothing is called once `context` has gone.
void find(const QString &repository, const QString &name, QObject *context, std::function<void(const QList<Hit> &)> done);
// The tracked and new files of the repository whose path ends in `name` (a bare "Foo.kt" in a message).
void locate(const QString &repository, const QString &name, QObject *context, std::function<void(const QStringList &)> done);
}
