#pragma once
#include <QHash>
#include <QObject>
#include <QPointer>

class QLocalServer;
class QLocalSocket;
class TerminalPane;

// The door pluminate-ai knocks on to have its chat drawn over the pane it runs in. Each pane's shell
// gets the socket's name and a token of its own. The socket is the user's alone, and nothing printed
// into a terminal can open it.
class ChatHost : public QObject {
    Q_OBJECT
public:
    static ChatHost *instance();
    // Empty when the socket could not be opened.
    QString serverName() const;
    QString add(TerminalPane *pane); // the pane's token

private:
    explicit ChatHost(QObject *parent);
    void greet(QLocalSocket *socket);

    QLocalServer *m_server = nullptr;
    QHash<QString, QPointer<TerminalPane>> m_panes;
};
