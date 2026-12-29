#pragma once
#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class ComboBox;
class QFrame;
class QLabel;
class QListWidget;
class QLocalSocket;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;
class ChatInput;
class ChatText;

// pluminate-ai's chat drawn with widgets: its sessions, the transcript, and a box to type in. The
// program stays in the pane's terminal underneath and says what to show (see its cli/NativeChat.h).
class ChatView : public QWidget {
    Q_OBJECT
public:
    ChatView(QLocalSocket *socket, bool dark, QWidget *parent = nullptr);

    void setDark(bool dark);
    void focusInput();
    void copy();
    void paste();
    void selectAll();

    // What the program sends, one message at a time. Public for tests.
    void receive(const QJsonObject &message);

signals:
    void activated(); // the user is working in here
    void closed();    // the program has gone
    void attentionRequested();
    void sent(const QJsonObject &message);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void send(const QJsonObject &message);
    void submit();
    void showState(const QJsonObject &state);
    void addItem(const QJsonObject &item);
    void addDelta(const QString &text);
    void flushDelta();
    void clearTranscript();
    void append(QWidget *widget);
    ChatText *text(const QString &body, bool markdown, const char *name);
    void attach(const QStringList &files);
    void showAttachments();
    void showCommands();
    void pick(const QString &what);
    void showOptions();
    void setRunning(bool running);
    void layoutForWidth();
    void restyle();

    QPointer<QLocalSocket> m_socket;
    bool m_dark;

    QToolButton *m_sidebarButton = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_project = nullptr;
    QWidget *m_sidebar = nullptr;
    QListWidget *m_sessions = nullptr;
    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_items = nullptr;
    QWidget *m_empty = nullptr;
    QWidget *m_statusBar = nullptr;
    QLabel *m_status = nullptr;
    QFrame *m_ask = nullptr;
    QLabel *m_question = nullptr;
    QListWidget *m_commands = nullptr;
    QFrame *m_composer = nullptr;
    QLabel *m_attachments = nullptr;
    ChatInput *m_input = nullptr;
    ComboBox *m_agent = nullptr;
    ComboBox *m_model = nullptr;
    ComboBox *m_effort = nullptr;
    QToolButton *m_optionsButton = nullptr;
    QPushButton *m_send = nullptr;
    QLabel *m_hint = nullptr;

    QJsonObject m_state;
    QStringList m_files;
    QPointer<ChatText> m_live; // the reply being written
    QString m_liveText;
    QTimer m_flush;
    QTimer m_clock;
    qint64 m_startedMs = 0;
    bool m_running = false;
    bool m_follow = true;
    bool m_wantSidebar = true;
    QString m_titleText;
};
