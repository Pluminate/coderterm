#pragma once
// Terminal engine, part of CoderTerm: change it only from the CoderTerm repository.
#include <cstdint>
#include <functional>
#include <QIcon>
#include <QElapsedTimer>
#include <QFont>
#include <QPoint>
#include <QTimer>
#include <QStringList>
#include <QWidget>

class QMenu;

#include "FileLinks.h"
#include "InputUndo.h"
#include "TerminalScreen.h"

// One terminal: a TerminalScreen painted by QPainter, wired to a Rust PTY session through CoreBridge.
// PTY callbacks arrive on a reader thread and are re-posted to the GUI thread.
class TerminalView : public QWidget {
    Q_OBJECT
public:
    // What the application supplies to every view. The defaults do nothing.
    struct Host {
        std::function<void(QMenu *, bool dark)> styleMenu = [](QMenu *, bool) {};
        // name: copy, paste, selectAll, clear, splitRight, splitDown
        std::function<QIcon(const char *name, bool dark)> menuIcon = [](const char *, bool) { return QIcon(); };
        std::function<QString(uint64_t pty)> aiRestoreCommand = [](uint64_t) { return QString(); };
        std::function<QString()> lastShellCommand = [] { return QString(); };
        // Past commands, oldest first, for the gray suggestion as you type.
        std::function<QStringList()> shellHistory = [] { return QStringList(); };
    };
    static void setHost(Host h);

    explicit TerminalView(bool dark = true, QWidget *parent = nullptr);
    ~TerminalView() override;

    // Spawn the shell in `cwd` (empty = home). The PTY is created as soon as the widget has a usable size.
    void start(const QString &cwd = {});
    // Text typed into the shell right after it starts (used for `coderterm -e cmd`).
    void setStartupInput(const QByteArray &b);  // sent now if the shell has already spawned
    // Re-open an AI CLI session saved by aiRestoreCommand(). Call before the PTY has spawned.
    void restoreAiSession(const QString &command);
    // Variables for this terminal's shell alone. Call before the PTY has spawned.
    void setSpawnEnvironment(const QList<std::pair<QByteArray, QByteArray>> &vars) { m_spawnEnv = vars; }
    // Command that would bring back the AI session open in this terminal (empty if none).
    // `refresh` false returns the last answer without looking at the process (it may be dying at logout).
    QString aiRestoreCommand(bool refresh = true);
    bool isRunning() const { return m_pty != 0; }
    bool hasForegroundProcess() const;

    TerminalScreen &screen() { return m_screen; }
    const TerminalScreen &screen() const { return m_screen; }
    int cols() const { return m_screen.cols(); }
    int rows() const { return m_screen.rows(); }

    void feedOutput(const QByteArray &bytes);  // PTY output (also usable without a PTY, e.g. tests)
    void sendInput(const QByteArray &bytes);   // bytes typed/pasted by the user -> PTY
    QByteArray encodeKey(QKeyEvent *e) const;

    void setDark(bool dark);
    bool isDark() const { return m_dark; }
    // Make file references clickable (fileLinkActivated). Off until called.
    void setFileLinkDirs(const QStringList &dirs) { m_fileLinks = true; m_linkDirs = dirs; }
    // For a host with its own file preview. Web addresses open with a plain click, file references are found relative to the shell's folder and its
    // repository, also across a wrapped row and in file: hyperlinks; Ctrl (Cmd) + click on a name emits
    // nameActivated, even in an app that tracks the mouse. Off until called.
    void enableCodeNavigation() { m_fileLinks = m_codeNavigation = true; }
    // Names the temporary files that pasted or dropped images are saved to: <tag>-paste-*.png.
    void setTempFileTag(const QString &tag) { m_tempTag = tag; }
    // Send arrow keys for the wheel in full-screen apps that did not ask for it (DECSET 1007).
    void setAlwaysAlternateScroll(bool on) { m_alwaysAlternateScroll = on; }
    // Whether a program in the foreground should be left to read an image from the clipboard itself.
    virtual bool isBusy() const { return hasForegroundProcess(); }
    // The right-click menu; the caller owns it.
    virtual QMenu *buildContextMenu();
    void setTermFont(const QFont &font);
    QFont termFont() const { return m_font; }
    void setBeepOnBell(bool on) { m_beepOnBell = on; }
    void setBackground(const QColor &bg) { m_bgOverride = bg; update(); }  // invalid = theme default
    QString currentDirectory() const;  // shell's cwd from the OS process, empty if unknown
    void copySelection();
    void pasteClipboard();
    // Gray text offering the rest of an earlier command; the right arrow or End takes it.
    void setSuggestions(bool on);
    QString suggestion() const { return m_suggestion; }
    void undoInput();  // erase the last typed run or paste
    void redoInput();
    void selectAllText();
    void clearTerminal();
    bool hasSelection() const { return m_hasSelection; }
    QString selectedText() const;
    int scrollOffset() const { return m_scrollOffset; }
    // Last command line the user submitted with Enter in this terminal (empty if none yet).
    QString lastTypedCommand() const { return m_lastTypedCommand; }

    // Search scrollback + screen; selects and scrolls to the match. Wraps around once.
    bool find(const QString &needle, bool backward = false, Qt::CaseSensitivity cs = Qt::CaseInsensitive);

    // Plain text of one line (history + grid index). colOfUnit (optional) maps each UTF-16 unit to its column.
    QString lineText(int lineIdx, QList<int> *colOfUnit = nullptr) const;
    // URL covering `col` in `line`, or empty.
    static QString urlAt(const QString &line, int col, int *startUnit = nullptr, int *endUnit = nullptr);

signals:
    void mouseReported(const QByteArray &sequence);  // a click, drag or wheel step went to the app
    void titleChanged(const QString &title);
    void cwdChanged(const QString &cwd);
    void bell();
    void attentionRequested();  // bell or notification escape from the program
    void exited();
    void output(const QByteArray &bytes);  // raw PTY output, for mirroring
    void activated();
    void splitRequested(bool right);
    void input(const QByteArray &bytes);  // everything sent to the shell
    void finished();                      // the shell process ended
    void spawnFailed();                   // the shell never started
    void fileLinkActivated(const QString &filePath, int line, int column);
    void nameActivated(const QString &name); // see enableCodeNavigation

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;
    void leaveEvent(QEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    bool focusNextPrevChild(bool next) override;
    void focusInEvent(QFocusEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    static Host &host();

    FileLink fileLinkAt(const QPointF &pos) const;
    QStringList linkDirs() const;
    QString nameAt(const QPointF &pos) const;
    void updateLinkCursor(const QPointF &pos, bool linkModifier);
    void refreshLinkCursor(bool linkModifier);

    static void onData(void *user, uint64_t id, const uint8_t *data, size_t len);
    static void onExit(void *user, uint64_t id);

    void updateMetrics();
    void recalculateGridSize();
    void spawnIfReady();
    QPoint pixelToCell(const QPointF &pos) const;
    // Whether the app in the terminal gets this click. Shift keeps it for selecting text here.
    bool appOwnsSelection() const;
    bool appWantsMouse(Qt::KeyboardModifiers mods) const;
    void reportMouse(int button, const QPointF &pos, Qt::KeyboardModifiers mods, bool release = false);
    bool isCellSelected(int lineIdx, int col) const;
    QString urlUnder(const QPointF &pos) const;
    void scrollToLine(int lineIdx);

    TerminalScreen m_screen;
    QFont m_font;
    qreal m_cellW = 8.0, m_cellH = 16.0, m_ascent = 12.0;

    bool m_dark = true;
    bool m_beepOnBell = true;
    QColor m_bgOverride;
    bool m_cursorBlinkOn = true;
    QTimer m_blinkTimer;

    QString m_pendingCwd;
    QByteArray m_startupInput;
    QList<std::pair<QByteArray, QByteArray>> m_spawnEnv;
    QString m_aiCommand;
    bool m_aiRestorePending = false;  // restored command not yet seen running
    QElapsedTimer m_aiRestoreSince;   // started when that command is sent to the shell
    QString m_oscCwd;
    bool m_startRequested = false;
    uint64_t m_pty = 0;
    uintptr_t m_token = 0;      // identifies this view to the PTY reader thread
    bool m_exited = false;      // the shell ended or never started: Enter restarts it
    bool m_fileLinks = false;
    bool m_codeNavigation = false;
    bool m_alwaysAlternateScroll = false;
    QStringList m_linkDirs;
    FileLink m_hoveredLink;
    QString m_tempTag = QStringLiteral("coderterm");

    int m_scrollOffset = 0;  // 0 = live; >0 = lines scrolled back
    qreal m_wheelCarry = 0.0;

    void trackTypedInput(const QByteArray &bytes);
    // What is on the cursor's row after the prompt, or nothing when the cursor isn't at the end of it.
    QString typedAtPrompt() const;
    void updateSuggestion();
    QString m_suggestion;    // the rest of an earlier command, drawn after the cursor
    QStringList m_history;   // read when a line is started
    QTimer m_suggestTimer;   // waits for the shell's echo to settle
    bool m_suggestions = false;
    void sendTyped(const QByteArray &bytes);  // keyboard/IME input, recorded for undo
    void sendPaste(const QString &text);      // pasted/dropped text ('\r' newlines), recorded for undo
    void writePty(const QByteArray &bytes);
    void applyUndoStep(const InputUndo::Step &step);
    InputUndo m_inputUndo;
    QString m_lineBuf;
    bool m_lineDirty = false;  // line was edited with keys we don't model (history recall, tab completion...)
    QString m_lastTypedCommand;
    QString m_promptText;  // cursor-row text when the current line started (the prompt)
    bool m_promptValid = false;

    bool m_selecting = false;
    Qt::MouseButton m_appButton = Qt::NoButton;  // held down, and reported to the app
    QPoint m_appCell;                            // last position reported to it
    bool m_hasSelection = false;
    qint64 m_lastDoubleClickMs = 0;   // for triple-click (select whole line)
    QPoint m_selAnchor, m_selActive;  // x = col, y = line index in [0, totalLines)
};
