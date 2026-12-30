#pragma once
#include <QString>
#include <functional>

class QWidget;

// Asking the Pluminate IDE to show a place in a file. All that passes between the two programs is one line of
// JSON on a local socket that Pluminate listens on: {"path", "line", "column", "project"}, answered "ok".
namespace PluminateLink {
// How the app finds and starts Pluminate; unset (in tests) there is no Pluminate.
struct Launcher {
    std::function<bool()> installed;
    std::function<bool()> start; // start it, or bring it forward
};
void setLauncher(const Launcher &launcher);
bool installed();
QString serverName(); // one per user

// Delivers the request, starting Pluminate when it is not listening. `failed` gets a message to show.
void open(const QString &path, int line, int column, const QString &project, QWidget *context,
          std::function<void(const QString &)> failed, int waitMs = 30000);
}
