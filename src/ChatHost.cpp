#include "ChatHost.h"
#include "TerminalPane.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QUuid>

ChatHost *ChatHost::instance() {
    static ChatHost *host = new ChatHost(qApp);
    return host;
}

ChatHost::ChatHost(QObject *parent) : QObject(parent), m_server(new QLocalServer(this)) {
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    const QString name = QStringLiteral("coderterm-chat-%1-%2")
                             .arg(QCoreApplication::applicationPid())
                             .arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
    QLocalServer::removeServer(name);
    if (!m_server->listen(name)) qWarning("ChatHost: %s", qPrintable(m_server->errorString()));
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] { greet(socket); });
        }
    });
}

QString ChatHost::serverName() const { return m_server->isListening() ? m_server->fullServerName() : QString(); }

QString ChatHost::add(TerminalPane *pane) {
    const QString token = QUuid::createUuid().toString(QUuid::Id128);
    m_panes.insert(token, pane);
    return token;
}

void ChatHost::greet(QLocalSocket *socket) {
    if (!socket->canReadLine()) {
        if (socket->bytesAvailable() > 4096) socket->abort();
        return;
    }
    disconnect(socket, &QLocalSocket::readyRead, this, nullptr); // the chat reads from here on
    const QJsonObject hello = QJsonDocument::fromJson(socket->readLine()).object();
    TerminalPane *pane = m_panes.value(hello.value(QLatin1String("token")).toString());
    if (hello.value(QLatin1String("type")).toString() != QLatin1String("hello") || hello.value(QLatin1String("v")).toInt() != 1
        || !pane || !pane->openChat(socket)) {
        socket->abort();
        return;
    }
    socket->write("{\"type\":\"welcome\",\"v\":1,\"queue\":true,\"ask\":true,\"settings\":true}\n");
}
