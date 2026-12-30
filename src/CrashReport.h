#pragma once
#include <QString>
#include <QUrl>

class QWidget;

// Notes a crash or a frozen window in a local file and, at the next start, offers to report it.
// Nothing is sent by the program: the report opens as a new GitHub issue in the reader's browser,
// theirs to read, change and submit. Issues are public, so the home folder's name is left out, and
// nothing typed, copied or printed is ever noted.
namespace CrashReport {
// Watches this process, writing into `folder`. The window counts as frozen after `misses` beats of
// `beatMs` with no answer; counted rather than timed, so that sleep doesn't look like a freeze.
void install(const QString &folder, int beatMs = 1000, int misses = 5);
// What earlier runs noted, newest first, removing it. Empty when nothing went wrong.
QString collect(const QString &folder);
QString scrubbed(QString report);
QUrl issueUrl(const QString &report);
void offer(const QString &folder, QWidget *parent); // asks, if there is something to report
}
