#pragma once
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QWidget>

class AskAiBar;
class FilePreview;
class QSplitter;
#include "ChatView.h"
class QLocalSocket;
class PaneHeader;
class SearchBar;
class TaskBar;
class TaskOutputDialog;
class TerminalView;

class TerminalPane : public QWidget {
    Q_OBJECT
public:
    explicit TerminalPane(const QString &cwd = {}, QWidget *parent = nullptr);

    TerminalView *view() const { return m_view; }
    PaneHeader *header() const { return m_header; }
    SearchBar *searchBar() const { return m_searchBar; }
    AskAiBar *aiBar() const { return m_aiBar; }
    TaskBar *taskBar() const { return m_taskBar; }
    QString currentDirectory() const;

    void setActive(bool active);
    void setDark(bool dark);
    void applyFont(); // the one chosen in Settings
    bool isActive() const { return m_isActive; }
    // Set when the program asks for the user; cleared when the pane is activated.
    void setAttention(bool on);
    bool needsAttention() const { return m_attention; }
    bool isRunning() const { return m_running; }

    void runLastCommand();
    void rerunLastTypedCommand();  // Cmd+R: last command typed in this terminal, else the project run command
    QString getProjectRunCommand(const QString &cwd = QString()) const;
    QString projectRunCommand() const;
    void showRunContextMenu(const QPoint &globalPos);
    // Draws the chat of a program running in this pane over its terminal; false when one is showing.
    bool openChat(QLocalSocket *socket);
    ChatView *chat() const { return m_chat; }
    FilePreview *preview(); // beside the terminal, made when first asked for
    void closePreview();
    bool copyPreview();     // true when the preview has the focus and took the copy
    // The chat's own shell, when it has the focus: editing commands go to it, not to the chat.
    TerminalView *focusedShell() const;
    void toggleSearch();
    void toggleAi();
    void toggleTask();
    void runBackgroundTask(const QString &cmd);
    void showTaskOutput();
    void stopBackgroundTask();
    void openCommitDialog(const QString &folder = {}); // empty: the shell's folder

signals:
    void activated(TerminalPane *pane);
    void splitRequested(TerminalPane *pane, bool right);
    void closeRequested(TerminalPane *pane);
    void moveRequested(TerminalPane *pane, Qt::Edge side);
    void moveDragged(TerminalPane *pane, const QPoint &globalPos);
    void moveDropped(TerminalPane *pane, const QPoint &globalPos);
    void newTabRequested();
    void settingsRequested();
    void attentionRequested(TerminalPane *pane);
    void attentionChanged(TerminalPane *pane);
    void runningChanged(TerminalPane *pane);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    void layoutPreview();
    void updateRunning();
    QWidget *makeShell(const QString &directory, QWidget *parent);
    void runCommandInTerminal(const QString &cmd);

    PaneHeader *m_header = nullptr;
    SearchBar *m_searchBar = nullptr;
    AskAiBar *m_aiBar = nullptr;
    TaskBar *m_taskBar = nullptr;
    TerminalView *m_view = nullptr;
    QFont m_platformFont;
    QSplitter *m_split = nullptr; // the terminal and the preview
    QPointer<FilePreview> m_preview;
    QPointer<ChatView> m_chat;
    bool m_dark = true;
    bool m_isActive = false;
    bool m_attention = false;
    bool m_running = false;

    QProcess *m_bgProcess = nullptr;
    QString m_bgCommand;
    QString m_bgOutput;
    int m_bgExitCode = 0;
    bool m_bgRunning = false;
    QPointer<TaskOutputDialog> m_taskDialog;
    QPointer<QTimer> m_rerunTimer;
};
