#include "PluminateLink.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <memory>

namespace {
PluminateLink::Launcher g_launcher;

// One attempt; `done` says whether Pluminate took the request.
void deliver(const QByteArray &request, QObject *context, std::function<void(bool)> done) {
    auto *socket = new QLocalSocket(context);
    auto finished = std::make_shared<bool>(false);
    auto finish = [socket, finished, done](bool ok) {
        if (std::exchange(*finished, true)) return;
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        done(ok);
    };
    QObject::connect(socket, &QLocalSocket::connected, context, [socket, request] { socket->write(request); });
    QObject::connect(socket, &QLocalSocket::readyRead, context, [socket, finish] {
        if (socket->canReadLine()) finish(socket->readLine().trimmed() == "ok");
    });
    QObject::connect(socket, &QLocalSocket::errorOccurred, context, [finish] { finish(false); });
    QTimer::singleShot(3000, socket, [finish] { finish(false); });
    socket->connectToServer(PluminateLink::serverName());
}
}

void PluminateLink::setLauncher(const Launcher &launcher) { g_launcher = launcher; }
bool PluminateLink::installed() { return g_launcher.installed && g_launcher.installed(); }

QString PluminateLink::serverName() {
    QString user = qEnvironmentVariable("USER");
    if (user.isEmpty()) user = qEnvironmentVariable("USERNAME");
    return QStringLiteral("pluminate-open-") + user;
}

void PluminateLink::open(const QString &path, int line, int column, const QString &project, QWidget *context,
                         std::function<void(const QString &)> failed, int waitMs) {
    const QByteArray request = QJsonDocument(QJsonObject{{"path", path}, {"line", line}, {"column", column}, {"project", project}})
                                   .toJson(QJsonDocument::Compact) + '\n';
    deliver(request, context, [=](bool ok) {
        if (ok) {
#ifdef Q_OS_MACOS
            // Only the system can bring it forward. Elsewhere, running it again would open a second one.
            if (g_launcher.start) g_launcher.start();
#endif
            return;
        }
        if (!g_launcher.start || !g_launcher.start()) return failed(QStringLiteral("Couldn't start Pluminate."));
        auto since = std::make_shared<QElapsedTimer>();
        since->start();
        auto *retry = new QTimer(context);
        retry->setSingleShot(true);
        auto told = std::make_shared<bool>(false);
        QObject::connect(retry, &QTimer::timeout, context, [=] {
            deliver(request, context, [=](bool delivered) {
                if (delivered) {
                    if (*told) failed({}); // it was only slow to start
                    return retry->deleteLater();
                }
                if (since->elapsed() > 6000 && !std::exchange(*told, true))
                    failed(QStringLiteral("Waiting for Pluminate. If it is already open, it is too old to open files: update it."));
                if (since->elapsed() < waitMs) return retry->start(500);
                retry->deleteLater();
                failed(QStringLiteral("Pluminate opened but didn't take the file. Update Pluminate to jump to a line."));
            });
        });
        retry->start(500);
    });
}
