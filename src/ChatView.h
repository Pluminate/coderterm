#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <QList>
#include <optional>
#include <utility>

#include "ChatLayoutOptions.h"
#include "LiveVoice.h"

class ComboBox;
class QFrame;
class QCheckBox;
class QLabel;
class QHBoxLayout;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QLocalSocket;
class QMouseEvent;
class QPlainTextEdit;
class QTabBar;
class QTextEdit;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;
class ChatInput;
class QKeyEvent;
class ChatText;
class ChatPane;
class FilePreview;
class LiveVoice;

// askagents's chat drawn with widgets: its sessions, the transcript, and a box to type in. The
// program stays in the pane's terminal underneath and says what to show (see its cli/NativeChat.h).
class ChatView : public QWidget {
    Q_OBJECT
public:
    ChatView(QLocalSocket *socket, bool dark, QWidget *parent = nullptr);

    void setDark(bool dark);
    void applyFont(); // the one chosen in Settings
    void focusInput();
    // The pane's working folder, for file names in messages when the chat has no repository of its own.
    void setDirectory(const QString &directory) { m_directory = directory; }
    // Gives the side pane a Terminal tab: `make` returns a shell started in `directory`.
    void setShell(std::function<QWidget *(const QString &directory, QWidget *parent)> make);
    QWidget *shell() const; // null until its tab has been opened
    void setPaneWidth(int width) { m_paneWidth = width; } // as dragged last time; 0: by the chat's width
    void setSidebarWidth(int width) { m_sidebarWidth = width; } // likewise for the sessions column
    void setLayoutOptions(const ChatLayoutOptions &options);
    const ChatLayoutOptions &layoutOptions() const { return m_layoutOptions; }
    // Shows a file in the preview, as a click in a message does.
    void openFile(const QString &path, int line, int column);
    void lookUp(const QString &name);
    void copy();
    void paste();
    void selectAll();

    // What the program sends, one message at a time. Public for tests.
    void receive(const QJsonObject &message);
    bool isRunning() const;

    // Public for tests: inspect or replace the live-voice backend and optionally override
    // its availability/actions so tests can drive live dictation without system audio.
    LiveVoice *liveVoice() const { return m_liveVoice; }
    void setLiveVoice(LiveVoice *voice);
    void setLiveVoiceActions(std::function<void()> onStart,
                             std::function<void()> onStop,
                             std::function<void()> onCancel,
                             std::optional<bool> available = std::nullopt);

signals:
    void activated(); // the user is working in here
    void closed();    // the program has gone
    void commitRequested(const QString &folder);
    void diffRequested(const QString &folder);
    void settingsRequested(); // the terminal's own: font and appearance
    void paneResized(int width); // the side pane's edge was dragged
    void sidebarResized(int width); // and the sessions column's
    void attentionRequested();
    void runningChanged(bool running);
    void sent(const QJsonObject &message);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void send(const QJsonObject &message);
    // An editor laid over a session's name: in its row, or over the title at the top.
    void renameSession(const QString &id, const QString &title, QWidget *over, const QRect &at);
    void renameRow(const QListWidgetItem *item);
    void renameTab(int index);
    void renameShown();
    void finishRename(bool keep);
    void showHistoryMenu();
    void submit();
    void setShellMode(bool on);
    void runShell(const QString &command);
    bool recall(const QKeyEvent *e); // an arrow in the message box, through what was sent
    void remember(QString text);
    void toggleVoice();                      // the microphone button: record, or finish recording
    void showVoice(const QJsonObject &voice); // what the program says of it
    void voiceButton();                      // the button and the box's hint, for where voice has got to
    void startPendingVoice();                // Send while recording/transcribing: put a transcribing bubble in chat now
    void finishPendingVoice(const QString &heard); // transcription arrived: fill the bubble and send it
    void cancelPendingVoice(bool restoreDraft = false, bool notifyHost = true);
    bool liveVoiceAvailable() const;
    void connectLiveVoice();
    void startLiveVoice();
    void stopLiveVoice();
    void cancelLiveVoice();
    void beginLiveDictation(bool usingLiveVoice);
    void updateLiveDictation(const QString &text);
    void removeLiveDictationSpan();
    void cancelVoice();
    void showVoiceProblem(const QString &problem);
    void onLiveVoiceStarted();
    void onLiveVoicePartial(const QString &text);
    void onLiveVoiceFinal(const QString &text);
    void onLiveVoiceFailed(const QString &error);
    void onLiveVoiceCancelled();
    void showPullRequest(const QJsonObject &pr); // the one the session is about, or none
    void placePullRequest(); // in the header's middle when there is room, else on a row of its own
    void writePullRequest(); // its two lines, cut to the width it has
    void showState(const QJsonObject &state);
    void showSessions();
    void placeToBottom(); // the button that goes to the end of the conversation
    void newSession(); // New chat: a placeholder row and tab until the host names the real session
    void openSession(const QString &id); // switch to an existing session, dropping any pending new-chat placeholder
    void giveUpNewSession(); // the host never named it: drop the placeholder, send what was held to the current chat
    void dismiss(const QString &id, const QString &title, bool open); // closed, or removed from history
    bool clickCross(QMouseEvent *e);
    void addItem(const QJsonObject &item);
    QFrame *addUserBubble(const QString &typed, const QStringList &pictures, bool voice);
    void addDelta(const QString &text);
    void flushDelta();
    void showConversation();
    void clearTranscript();
    void append(QWidget *widget);
    void showEarlier(); // the messages a long session was opened without
    ChatText *text(const QString &body, bool markdown, const char *name);
    void attach(const QStringList &files);
    void addPaste(const QString &pasted, const QString &raw);
    QString expandPastes(const QString &typed, bool full = false) const; // full: the pasted text itself, not the file it was saved as
    void previewPaste(int number);
    QList<int> lengthyPastesInBox() const;          // the long pastes whose tags are in the box
    QList<int> pastesToCompact() const;             // those not yet asked about
    void updateCompactionLabel();
    void startCompaction(const QString &typed, const QStringList &images, bool dictated, const QList<int> &pastes);
    void nextCompaction();
    void finishOne(const QString &kept, const QString &error);
    void finishCompaction(bool skipRemaining = false);
    void cancelCompaction(bool restoreDraft = false);
    void showCompacted(const QJsonObject &message);
    bool previewImage(const QString &path);
    void readRepo();
    void showCommands();
    void pick(const QString &what);
    void showOptions();
    void showSettings();
    void askForOption();
    void confirmClose();
    void showGit();
    void addStep(const QString &title);
    void layoutPane();
    QStringList codeDirectories() const;
    FilePreview *preview();
    void showQueue();
    void setRunning(bool running);
    void updateRunning();
    void updateStatusBar();
    void spin(); // one frame of the spinner on the sessions that are working
    void layoutForWidth();
    void restyle();

    QPointer<QLocalSocket> m_socket;
    QWidget *m_main = nullptr; // the conversation's column
    FilePreview *m_preview = nullptr;
    std::optional<bool> m_paneBeforeFile;
    QString m_directory;
    struct Exchange {
        QString message, answer, reply;
        QPointer<QWidget> row; // your message in the transcript
        bool newBlock = false; // the agent used a tool since it last wrote
        void write(const QString &text) {
            if (std::exchange(newBlock, false)) {
                answer.clear();
                if (!reply.isEmpty()) reply += QStringLiteral("\n\n");
            }
            answer += text;
            reply += text;
        }
    };
    QList<Exchange> m_exchanges;
    struct PendingUser {
        QString text;
        QStringList pictures;
        bool voice = false;
    };
    QList<PendingUser> m_pendingUsers;
    QTimer m_talkTimer; // one rebuild for a burst of changes
    ChatPane *m_pane = nullptr;
    QToolButton *m_paneButton = nullptr;
    QToolButton *m_settingsButton = nullptr;
    std::optional<bool> m_paneAsked; // unset: open by itself in a wide view
    QPointer<QWidget> m_confirm;      // "Close this chat?", while it is asked
    bool m_sidebarAsked = false;      // opened by hand, so it stays while there is any room
    QToolButton *m_gitMenu = nullptr; // stands in for the three git buttons while the sessions are closed
    // The run of tool calls still being added to, shown as one line until opened.
    QPointer<QPushButton> m_steps;
    QPointer<QWidget> m_stepLines;
    QHash<QString, int> m_stepCounts;
    QStringList m_stepKinds;
    bool m_dark;
    int m_paneWidth = 0;
    QToolButton *m_mic = nullptr;
    QLabel *m_voiceBadge = nullptr;
    QPushButton *m_pr = nullptr;
    QWidget *m_header = nullptr;
    QHBoxLayout *m_headerTop = nullptr;
    QVBoxLayout *m_headerRows = nullptr;
    QJsonObject m_prData;
    QString m_voice = QStringLiteral("idle"); // recording, transcribing or downloading, as the program says
    int m_voicePercent = 0;
    QTimer *m_voiceClock = nullptr;
    qint64 m_voiceStarted = 0;
    QPointer<LiveVoice> m_liveVoice;
    QPointer<LiveVoice> m_ownedLiveVoice;
    std::optional<bool> m_liveVoiceAvailable;
    std::function<void()> m_liveVoiceStart;
    std::function<void()> m_liveVoiceStop;
    std::function<void()> m_liveVoiceCancel;
    struct LiveDictation {
        bool active = false;
        int anchor = 0;
        int length = 0;
        bool leadingSpace = false;
        bool usingLiveVoice = false;
        bool submitOnFinal = false;
        bool dictatedBefore = false;
    };
    LiveDictation m_liveDictation;
    int m_sidebarWidth = 0;
    QString m_fontApplied; // family and size

    QToolButton *m_sidebarButton = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_project = nullptr;
    QPushButton *m_pull = nullptr;
    QPushButton *m_commit = nullptr;
    QPushButton *m_push = nullptr;
    QLabel *m_branch = nullptr, *m_changes = nullptr; // above them
    QString m_branchName;
    QTimer *m_repoSoon = nullptr;
    bool m_readingRepo = false;
    QWidget *m_sidebar = nullptr;
    QLineEdit *m_search = nullptr;
    QListWidget *m_sessions = nullptr;
    QJsonArray m_rows;    // what m_sessions shows
    ChatLayoutOptions m_layoutOptions;
    QWidget *m_sessionTabsBar = nullptr;
    QTabBar *m_sessionTabs = nullptr;
    QToolButton *m_newTabButton = nullptr;
    QToolButton *m_historyButton = nullptr;
    QJsonArray m_tabRows;     // open sessions shown in m_sessionTabs
    QJsonArray m_historyRows; // closed sessions shown in m_historyButton's menu
    QString m_crossed;    // the session whose × is pressed
    bool m_historyOpen = false;
    QPointer<QLineEdit> m_rename; // the name being edited
    QString m_renameId, m_renameFrom;
    QTimer m_hold; // the rows stay put after a click, in case it is the first of two
    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_items = nullptr;
    QList<QJsonObject> m_earlier; // not drawn yet, oldest first
    QPointer<QPushButton> m_earlierButton;
    int m_insertAt = -1; // where append() puts things while drawing those
    QWidget *m_empty = nullptr;
    QWidget *m_statusBar = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_stop = nullptr;
    QString m_statusText;
    QVBoxLayout *m_queued = nullptr; // prompts waiting their turn
    QFrame *m_ask = nullptr;
    QLabel *m_question = nullptr;
    QTextEdit *m_askDetail = nullptr;   // the whole command being asked about
    QPushButton *m_askYes = nullptr, *m_askNo = nullptr;
    QString m_askId;
    bool m_dictated = false; // the box holds words that were spoken
    QListWidget *m_commands = nullptr;
    QFrame *m_composer = nullptr;
    QLabel *m_shellBadge = nullptr;
    bool m_shellMode = false;
    ChatInput *m_input = nullptr;
    bool m_autoCompactPaste = true; // compact long pasted text on send, shown on the sent bubble
    QString m_compactModel;         // chosen compactor model id
    bool m_pastePicked = false;     // a compactor model was explicitly chosen in Options
    bool m_compacting = false;      // a sent bubble is waiting for the compactor before sending to the provider
    int m_compactId = 0;            // current compact request id; an answer with another id is ignored
    QTimer m_compactWait;           // how long one request may take before it is given up
    QTimer m_compactClock;          // redraws the elapsed time on the bubble
    QStringList m_sent;           // what the arrows go through, oldest first
    int m_recall = -1;            // how far back in what was sent; -1 when not looking
    QString m_recalled, m_draft;  // what was put in the box, and what it replaced
    ComboBox *m_agent = nullptr;
    ComboBox *m_model = nullptr;
    ComboBox *m_effort = nullptr;
    QToolButton *m_optionsButton = nullptr;
    QPushButton *m_send = nullptr;
    QLabel *m_hint = nullptr;

    QJsonObject m_state;
    QJsonArray m_shownQueue;
    QStringList m_files;
    struct PastedText {
        QString text; // full normalized text, shown on click
        QString sent; // what replaces the tag on submit (text, or a temp file path when huge)
        QString compacted; // what the compactor kept, when it was asked on send and answered
        bool compactTried = false; // asked once; when that failed, it goes as it was
    };
    QList<PastedText> m_pastes;
    // What the box held for one session: its text and the pastes and pictures that text names.
    struct Draft {
        QString text;
        QList<PastedText> pastes;
        QStringList files;
    };
    QPointer<ChatText> m_live; // the reply being written
    QString m_liveText;
    QTimer m_flush;
    QTimer m_clock;
    QTimer m_spin;
    int m_angle = 0;
    qint64 m_startedMs = 0;
    bool m_running = false;
    bool m_anyRunning = false;
    bool m_follow = true;
    QToolButton *m_toBottom = nullptr;
    bool m_wantSidebar = true;
    QPushButton *m_undo = nullptr; // under the sessions, for a while after one is removed
    QTimer m_undoFor;
    QString m_removed;
    QString m_titleText;
    QString m_suggestion;            // next-message ghost text suggested by askagents
    void updatePlaceholder();
    QString m_newSession;            // temporary id of the chat asked for with New; empty once the host has named it
    QString m_sessionBeforeNew;      // the session that was current when New was pressed
    bool m_newAcknowledged = false;  // true once the host switched to an unnamed blank session (session == "")
    QList<QJsonObject> m_heldSends;  // messages written while m_newSession waits for host ack, sent once acknowledged
    QTimer m_newWait;                // how long askagents has to acknowledge the new chat before it is given up
    QHash<QString, Draft> m_drafts;   // what the box held per session: it stays with the session it was typed in
    QString m_draftKey;               // the session whose draft is in the box; "" is the chat not named yet
    bool m_draftKeyKnown = false;     // false until the first session is shown
    struct PendingCompaction {
        QString typed;            // text with [Image #N] resolved, [Pasted text #N] intact
        QStringList images;
        bool dictated = false;
        QList<PastedText> pastes;
        QList<int> queue;
        int currentIndex = -1;
        QStringList failures;
        qint64 startedMs = 0;
        QPointer<QWidget> row;
        QPointer<ChatText> view;
        QPointer<QToolButton> copyBtn;
        QPointer<QWidget> statusRow;
        QPointer<QLabel> statusLabel;
    };
    PendingCompaction m_pendingCompact;
    struct PendingVoice {
        bool active = false;
        QString prefix;           // text before the cursor when Send was pressed
        QString suffix;           // text after the cursor when Send was pressed
        QStringList files;
        QList<PastedText> pastes;
        qint64 startedMs = 0;
        QPointer<QWidget> row;
        QPointer<ChatText> view;
        QPointer<QToolButton> copyBtn;
        QPointer<QWidget> statusRow;
        QPointer<QLabel> statusLabel;
    };
    PendingVoice m_pendingVoice;
    void switchDraft(const QString &key);
    void applyDraft(const Draft &draft);
    Draft mergeDrafts(const Draft &first, const Draft &second) const;
};
