#pragma once
#include <QHash>
#include <QObject>
#include <QPointer>
#include <functional>

class QLocalServer;
class QLocalSocket;

// The door askagents knocks on to have its chat drawn over the pane it runs in. Each pane's shell
// gets the socket's name and a token of its own. The socket is the user's alone, and nothing printed
// into a terminal can open it.
class ChatHost : public QObject {
    Q_OBJECT
public:
    static ChatHost *instance();
    ~ChatHost() override;
    // Empty when the socket could not be opened.
    QString serverName() const;
    // Registers a pane/host callback and returns its unique token.
    // The entry is ignored automatically if `owner` is destroyed before askagents connects.
    QString add(QObject *owner, std::function<bool(QLocalSocket *)> onOpen);

private:
    struct Entry {
        QPointer<QObject> owner;
        std::function<bool(QLocalSocket *)> onOpen;
    };

    explicit ChatHost(QObject *parent);
    void greet(QLocalSocket *socket);

    QLocalServer *m_server = nullptr;
    QHash<QString, Entry> m_panes;
};
