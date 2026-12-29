#include "ChatView.h"
#include "ComboBox.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocalSocket>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryFile>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <functional>

#include "MenuStyle.h"
#include <QTextTable>

// Text of a message: selectable, as tall as what is in it, never scrolling on its own.
class ChatText : public QTextBrowser {
public:
    explicit ChatText(QWidget *parent = nullptr) : QTextBrowser(parent) {
        setFrameShape(QFrame::NoFrame);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setOpenLinks(false);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document()->setDocumentMargin(0);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(this, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
            if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")) QDesktopServices::openUrl(url);
        });
    }
    void show(const QString &body, bool markdown) {
        if (markdown) document()->setMarkdown(body, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                                                        | QTextDocument::MarkdownNoHTML);
        else setPlainText(body);
        if (markdown) space();
        fit();
    }
    // How wide it would be on one line, for a bubble that hugs a short message.
    int naturalWidth() const {
        int widest = 0;
        for (const QString &line : toPlainText().split(QLatin1Char('\n'))) widest = qMax(widest, fontMetrics().horizontalAdvance(line));
        return widest + 6;
    }

private:
    // Qt reads Markdown in with next to no space in it.
    void space() {
        const QColor shade(128, 128, 128, 36); // reads on light and dark alike
        QTextCursor edit(document()); // one layout for all of it
        edit.beginEditBlock();
        // A table right after a code block gets an empty line in its first cell, pushing that heading down.
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            QTextCursor cursor(b);
            QTextTable *table = cursor.currentTable();
            if (!table || !b.text().isEmpty()) continue;
            const QTextTableCell cell = table->cellAt(cursor);
            if (cell.firstCursorPosition().position() == b.position() && cell.lastCursorPosition().position() > b.position()) {
                cursor.deleteChar();
                // It took the heading's bold with it.
                QTextCursor heading = table->cellAt(0, 0).firstCursorPosition();
                heading.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                QTextCharFormat bold;
                bold.setFontWeight(QFont::Bold);
                heading.mergeCharFormat(bold);
                b = heading.block(); // and on to the next table
            }
        }
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            QTextCursor cursor(b);
            QTextBlockFormat format = b.blockFormat();
            const auto isCode = [](const QTextBlock &x) {
                return x.isValid() && (x.blockFormat().hasProperty(QTextFormat::BlockCodeFence)
                                       || x.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage));
            };
            if (cursor.currentTable()) {
                QTextTableFormat table = cursor.currentTable()->format();
                table.setCellPadding(6);
                table.setBorderCollapse(true);
                table.setBorderBrush(QColor(128, 128, 128, 90));
                table.setTopMargin(8);
                table.setBottomMargin(8);
                cursor.currentTable()->setFormat(table);
                format.setTopMargin(0);
                format.setBottomMargin(0);
            } else if (isCode(b)) {
                format.setBackground(shade);
                format.setLeftMargin(0);
                format.setTopMargin(isCode(b.previous()) ? 0 : 8);
                format.setBottomMargin(isCode(b.next()) ? 0 : 8);
            } else {
                format.setTopMargin(format.headingLevel() && b.previous().isValid() ? 10 : 0);
                format.setBottomMargin(!b.next().isValid() ? 0 : b.textList() && b.next().textList() ? 3 : 9);
            }
            cursor.setBlockFormat(format);
        }
        edit.endEditBlock();
        document()->setIndentWidth(22);
    }

protected:
    // A reply must not make the terminal read files or pictures off the disk. It has to be something:
    // given nothing, Qt reads a local file itself.
    QVariant loadResource(int, const QUrl &) override {
        QImage blank(1, 1, QImage::Format_ARGB32_Premultiplied);
        blank.fill(Qt::transparent);
        return blank;
    }
    void resizeEvent(QResizeEvent *e) override {
        QTextBrowser::resizeEvent(e);
        fit();
    }
    void changeEvent(QEvent *e) override {
        QTextBrowser::changeEvent(e);
        if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange) fit();
    }
    void wheelEvent(QWheelEvent *e) override { e->ignore(); } // the transcript scrolls

private:
    void fit() {
        document()->setTextWidth(viewport()->width());
        const int wanted = int(document()->size().height() + 0.999) + 2;
        if (wanted != height()) setFixedHeight(wanted);
    }
};

// Enter sends, Shift-Enter adds a line, and it grows with what is typed.
class ChatInput : public QPlainTextEdit {
public:
    explicit ChatInput(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
        setFrameShape(QFrame::NoFrame);
        setTabChangesFocus(true);
        setAcceptDrops(true);
        document()->setDocumentMargin(2);
        connect(this, &QPlainTextEdit::textChanged, this, [this] { fit(); });
        fit();
    }
    std::function<void()> onSubmit;
    std::function<bool(QKeyEvent *)> onKey;
    std::function<void(const QStringList &)> onFiles;

    void fit() {
        int lines = 0;
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
            lines += qMax(1, block.layout()->lineCount());
        const int line = fontMetrics().lineSpacing();
        setFixedHeight(qBound(1, lines, 8) * line + 10);
    }

protected:
    void keyPressEvent(QKeyEvent *e) override {
        if (onKey && onKey(e)) return;
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !(e->modifiers() & (Qt::ShiftModifier | Qt::AltModifier))) {
            if (onSubmit) onSubmit();
            return;
        }
        QPlainTextEdit::keyPressEvent(e);
    }
    void resizeEvent(QResizeEvent *e) override {
        QPlainTextEdit::resizeEvent(e);
        fit();
    }
    bool canInsertFromMimeData(const QMimeData *source) const override {
        return source->hasImage() || source->hasUrls() || QPlainTextEdit::canInsertFromMimeData(source);
    }
    void insertFromMimeData(const QMimeData *source) override {
        QStringList files;
        for (const QUrl &url : source->urls())
            if (url.isLocalFile()) files << url.toLocalFile();
        if (files.isEmpty() && source->hasImage()) {
            QTemporaryFile file(QDir::tempPath() + QStringLiteral("/plumterm-image-XXXXXX.png"));
            file.setAutoRemove(false);
            if (file.open() && qvariant_cast<QImage>(source->imageData()).save(&file, "PNG")) files << file.fileName();
        }
        if (!files.isEmpty() && onFiles) return onFiles(files);
        QPlainTextEdit::insertFromMimeData(source);
    }
};

namespace {

bool isImage(const QString &path) {
    static const QStringList suffixes{"png", "jpg", "jpeg", "gif", "webp", "bmp"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

// A label that shortens what does not fit, and says all of it on hover.
void elide(QLabel *label, const QString &text) {
    label->setToolTip(text);
    label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, qMax(40, label->width())));
}

QString diffHtml(const QString &diff, bool dark) {
    QString html = QStringLiteral("<pre style=\"white-space:pre-wrap; margin:0\">");
    bool inside = false;
    int lines = 0;
    for (const QString &line : diff.split(QLatin1Char('\n'))) {
        inside = inside || line.startsWith(QLatin1String("@@"));
        if (!inside) continue;
        if (++lines > 400) {
            html += QStringLiteral("…\n");
            break;
        }
        const char *color = line.startsWith(QLatin1String("@@")) ? (dark ? "#38bdf8" : "#0369a1")
            : line.startsWith(QLatin1Char('+'))                 ? (dark ? "#4ade80" : "#15803d")
            : line.startsWith(QLatin1Char('-'))                 ? (dark ? "#f87171" : "#b91c1c")
                                                                : (dark ? "#94a3b8" : "#475569");
        html += QStringLiteral("<span style=\"color:%1\">%2</span>\n").arg(QLatin1String(color), line.toHtmlEscaped());
    }
    return html + QStringLiteral("</pre>");
}

} // namespace

ChatView::ChatView(QLocalSocket *socket, bool dark, QWidget *parent) : QWidget(parent), m_socket(socket), m_dark(dark) {
    setObjectName(QStringLiteral("chat"));
    setAttribute(Qt::WA_StyledBackground);

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Sessions
    m_sidebar = new QWidget(this);
    m_sidebar->setObjectName(QStringLiteral("sidebar"));
    m_sidebar->setAttribute(Qt::WA_StyledBackground);
    m_sidebar->setFixedWidth(220);
    auto *side = new QVBoxLayout(m_sidebar);
    side->setContentsMargins(10, 10, 10, 10);
    side->setSpacing(8);
    auto *newButton = new QPushButton(QStringLiteral("＋  New chat"), m_sidebar);
    newButton->setObjectName(QStringLiteral("newChat"));
    newButton->setCursor(Qt::PointingHandCursor);
    connect(newButton, &QPushButton::clicked, this, [this] { send({{"type", "new"}}); focusInput(); });
    side->addWidget(newButton);
    m_sessions = new QListWidget(m_sidebar);
    m_sessions->setObjectName(QStringLiteral("sessions"));
    m_sessions->setTextElideMode(Qt::ElideRight);
    m_sessions->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sessions->setWordWrap(false);
    connect(m_sessions, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        send({{"type", "open"}, {"id", item->data(Qt::UserRole).toString()}});
        focusInput();
    });
    side->addWidget(m_sessions, 1);
    root->addWidget(m_sidebar);

    auto *main = new QWidget(this);
    auto *column = new QVBoxLayout(main);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    root->addWidget(main, 1);

    // Header
    auto *header = new QWidget(main);
    header->setObjectName(QStringLiteral("header"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto *top = new QHBoxLayout(header);
    top->setContentsMargins(10, 8, 10, 8);
    top->setSpacing(8);
    m_sidebarButton = new QToolButton(header);
    m_sidebarButton->setText(QStringLiteral("☰"));
    m_sidebarButton->setToolTip(QStringLiteral("Sessions"));
    connect(m_sidebarButton, &QToolButton::clicked, this, [this] {
        m_wantSidebar = m_sidebar->isHidden();
        m_sidebar->setVisible(m_wantSidebar);
    });
    top->addWidget(m_sidebarButton);
    auto *titles = new QVBoxLayout();
    titles->setSpacing(0);
    m_title = new QLabel(header);
    m_title->setObjectName(QStringLiteral("title"));
    m_title->setTextFormat(Qt::PlainText);
    m_project = new QLabel(header);
    m_project->setObjectName(QStringLiteral("muted"));
    m_project->setTextFormat(Qt::PlainText);
    for (QLabel *label : {m_title, m_project}) {
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        label->installEventFilter(this);
        titles->addWidget(label);
    }
    top->addLayout(titles, 1);
    auto *leave = new QPushButton(QStringLiteral("Back to terminal"), header);
    leave->setObjectName(QStringLiteral("plain"));
    leave->setCursor(Qt::PointingHandCursor);
    connect(leave, &QPushButton::clicked, this, [this] { send({{"type", "close"}}); });
    top->addWidget(leave);
    column->addWidget(header);

    // Transcript
    m_scroll = new QScrollArea(main);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *page = new QWidget(m_scroll);
    page->setObjectName(QStringLiteral("page"));
    page->setAttribute(Qt::WA_StyledBackground);
    auto *center = new QHBoxLayout(page);
    center->setContentsMargins(18, 14, 18, 14);
    auto *sheet = new QWidget(page);
    sheet->setMaximumWidth(860);
    m_items = new QVBoxLayout(sheet);
    m_items->setContentsMargins(0, 0, 0, 0);
    m_items->setSpacing(10);
    m_empty = new QLabel(QStringLiteral("What should we work on?\nType below, or / for commands."), sheet);
    m_empty->setObjectName(QStringLiteral("empty"));
    static_cast<QLabel *>(m_empty)->setAlignment(Qt::AlignCenter);
    static_cast<QLabel *>(m_empty)->setWordWrap(true);
    m_items->addWidget(m_empty);
    m_items->addStretch(1);
    center->addWidget(sheet, 1);
    m_scroll->setWidget(page);
    QScrollBar *bar = m_scroll->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) { m_follow = value >= bar->maximum() - 24; });
    connect(bar, &QScrollBar::rangeChanged, this, [this, bar](int, int max) { if (m_follow) bar->setValue(max); });
    column->addWidget(m_scroll, 1);

    // Under the transcript
    auto *foot = new QWidget(main);
    auto *footCenter = new QHBoxLayout(foot);
    footCenter->setContentsMargins(18, 4, 18, 10);
    auto *below = new QWidget(foot);
    below->setMaximumWidth(860);
    auto *stack = new QVBoxLayout(below);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(6);
    footCenter->addWidget(below, 1);
    column->addWidget(foot);

    m_statusBar = new QWidget(below);
    auto *status = new QHBoxLayout(m_statusBar);
    status->setContentsMargins(2, 0, 0, 0);
    m_status = new QLabel(m_statusBar);
    m_status->setObjectName(QStringLiteral("muted"));
    status->addWidget(m_status, 1);
    auto *stop = new QPushButton(QStringLiteral("■  Stop"), m_statusBar);
    stop->setObjectName(QStringLiteral("plain"));
    connect(stop, &QPushButton::clicked, this, [this] { send({{"type", "stop"}}); });
    status->addWidget(stop);
    m_statusBar->hide();
    stack->addWidget(m_statusBar);

    m_ask = new QFrame(below);
    m_ask->setObjectName(QStringLiteral("card"));
    auto *ask = new QHBoxLayout(m_ask);
    m_question = new QLabel(m_ask);
    m_question->setWordWrap(true);
    m_question->setTextFormat(Qt::PlainText);
    ask->addWidget(m_question, 1);
    for (const bool yes : {false, true}) {
        auto *button = new QPushButton(yes ? QStringLiteral("Run") : QStringLiteral("Cancel"), m_ask);
        button->setObjectName(yes ? QStringLiteral("primary") : QStringLiteral("plain"));
        connect(button, &QPushButton::clicked, this, [this, yes] {
            m_ask->hide();
            m_statusBar->setVisible(m_running);
            send({{"type", "answer"}, {"yes", yes}});
        });
        ask->addWidget(button);
    }
    m_ask->hide();
    stack->addWidget(m_ask);

    m_commands = new QListWidget(below);
    m_commands->setObjectName(QStringLiteral("commands"));
    m_commands->setFocusPolicy(Qt::NoFocus);
    m_commands->hide();
    stack->addWidget(m_commands);

    m_composer = new QFrame(below);
    m_composer->setObjectName(QStringLiteral("composer"));
    auto *composer = new QVBoxLayout(m_composer);
    composer->setContentsMargins(10, 8, 8, 8);
    composer->setSpacing(6);
    m_attachments = new QLabel(m_composer);
    m_attachments->setObjectName(QStringLiteral("muted"));
    m_attachments->setWordWrap(true);
    connect(m_attachments, &QLabel::linkActivated, this, [this] {
        m_files.clear();
        showAttachments();
    });
    m_attachments->hide();
    composer->addWidget(m_attachments);
    m_input = new ChatInput(m_composer);
    m_input->setPlaceholderText(QStringLiteral("Ask anything…"));
    m_input->installEventFilter(this);
    m_input->onSubmit = [this] { submit(); };
    m_input->onFiles = [this](const QStringList &files) { attach(files); };
    m_input->onKey = [this](QKeyEvent *e) {
        if (e->key() == Qt::Key_Escape) {
            if (!m_commands->isHidden()) m_commands->hide();
            else if (m_running) send({{"type", "stop"}});
            return true;
        }
        if (m_commands->isHidden()) return false;
        const int row = m_commands->currentRow(), count = m_commands->count();
        if (e->key() == Qt::Key_Up || e->key() == Qt::Key_Down) {
            m_commands->setCurrentRow((row + (e->key() == Qt::Key_Up ? count - 1 : 1)) % count);
            return true;
        }
        const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
        if ((e->key() == Qt::Key_Tab || enter) && m_commands->currentItem()) {
            const QString chosen = m_commands->currentItem()->text();
            const bool complete = m_input->toPlainText() == chosen;
            m_input->setPlainText(complete ? chosen : chosen + QLatin1Char(' '));
            m_input->moveCursor(QTextCursor::End);
            m_commands->hide();
            if (enter) submit();
            return true;
        }
        return false;
    };
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] { showCommands(); });
    connect(m_commands, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        m_input->setPlainText(item->text() + QLatin1Char(' '));
        m_input->moveCursor(QTextCursor::End);
        m_commands->hide();
        focusInput();
    });
    composer->addWidget(m_input);

    auto *tools = new QHBoxLayout();
    tools->setSpacing(6);
    auto *clip = new QToolButton(m_composer);
    clip->setText(QStringLiteral("＋"));
    clip->setToolTip(QStringLiteral("Attach images"));
    connect(clip, &QToolButton::clicked, this, [this] {
        attach(QFileDialog::getOpenFileNames(this, QStringLiteral("Attach images"), m_state.value("project").toString(),
                                             QStringLiteral("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp)")));
    });
    tools->addWidget(clip);
    const auto combo = [this, tools](const QString &key, const QString &tip) {
        auto *box = new ComboBox(m_dark, m_composer);
        box->setToolTip(tip);
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        box->setMinimumWidth(70);
        box->setMaximumWidth(240);
        connect(box, &QComboBox::activated, this, [this, box, key] {
            send({{"type", "set"}, {"key", key}, {"value", box->currentData().toString()}});
            focusInput();
        });
        tools->addWidget(box);
        return box;
    };
    m_agent = combo(QStringLiteral("cli"), QStringLiteral("Agent"));
    m_model = combo(QStringLiteral("model"), QStringLiteral("Model"));
    m_effort = combo(QStringLiteral("effort"), QStringLiteral("Effort"));
    for (const char *level : {"auto", "low", "medium", "high", "xhigh", "max"})
        m_effort->addItem(QStringLiteral("Effort: %1").arg(QLatin1String(level)),
                          qstrcmp(level, "auto") == 0 ? QString() : QString::fromLatin1(level));
    m_optionsButton = new QToolButton(m_composer);
    m_optionsButton->setText(QStringLiteral("Options"));
    connect(m_optionsButton, &QToolButton::clicked, this, [this] { showOptions(); });
    tools->addWidget(m_optionsButton);
    tools->addStretch();
    m_send = new QPushButton(QStringLiteral("Send  ↵"), m_composer);
    m_send->setObjectName(QStringLiteral("primary"));
    m_send->setCursor(Qt::PointingHandCursor);
    connect(m_send, &QPushButton::clicked, this, [this] { submit(); focusInput(); });
    tools->addWidget(m_send);
    composer->addLayout(tools);
    stack->addWidget(m_composer);

    m_hint = new QLabel(QStringLiteral("Agents run with no permission checks  ·  Shift+Enter for a new line  ·  Esc stops"), below);
    m_hint->setObjectName(QStringLiteral("muted"));
    m_hint->setAlignment(Qt::AlignCenter);
    m_hint->setWordWrap(true);
    stack->addWidget(m_hint);

    m_flush.setSingleShot(true);
    m_flush.setInterval(60);
    connect(&m_flush, &QTimer::timeout, this, [this] { flushDelta(); });
    m_clock.setInterval(1000);
    connect(&m_clock, &QTimer::timeout, this, [this] {
        m_status->setText(QStringLiteral("● Working…  %1s").arg((QDateTime::currentMSecsSinceEpoch() - m_startedMs) / 1000));
    });

    if (m_socket) {
        const auto read = [this] {
            while (m_socket && m_socket->canReadLine()) receive(QJsonDocument::fromJson(m_socket->readLine()).object());
        };
        connect(m_socket, &QLocalSocket::readyRead, this, read);
        connect(m_socket, &QLocalSocket::disconnected, this, &ChatView::closed);
    }
    setFocusProxy(m_input);
    restyle();
}

void ChatView::send(const QJsonObject &message) {
    if (m_socket && m_socket->state() == QLocalSocket::ConnectedState)
        m_socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    emit sent(message);
}

void ChatView::submit() {
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty() && m_files.isEmpty()) return;
    send({{"type", "send"}, {"text", text}, {"images", QJsonArray::fromStringList(m_files)}});
    m_input->clear();
    m_commands->hide();
    m_files.clear();
    showAttachments();
    m_follow = true;
}

void ChatView::receive(const QJsonObject &message) {
    const QString type = message.value("type").toString();
    if (type == QLatin1String("state")) {
        showState(message);
    } else if (type == QLatin1String("reset")) {
        clearTranscript();
        for (const QJsonValue &item : message.value("items").toArray()) addItem(item.toObject());
        m_follow = true;
    } else if (type == QLatin1String("item")) {
        addItem(message.value("item").toObject());
    } else if (type == QLatin1String("delta")) {
        addDelta(message.value("text").toString());
    } else if (type == QLatin1String("ask")) {
        m_question->setText(message.value("question").toString());
        m_ask->show();
        m_statusBar->hide(); // nothing runs until it is answered
        emit attentionRequested();
    } else if (type == QLatin1String("pick")) {
        pick(message.value("what").toString());
    } else if (type == QLatin1String("draft")) {
        const QString typed = m_input->toPlainText(), back = message.value("text").toString();
        m_input->setPlainText(typed.isEmpty() ? back : typed + QLatin1Char('\n') + back);
        m_input->moveCursor(QTextCursor::End);
    }
}

void ChatView::showState(const QJsonObject &state) {
    m_state = state;
    m_titleText = state.value("title").toString();
    elide(m_title, m_titleText);
    QString project = state.value("project").toString();
    if (project.startsWith(QDir::homePath())) project.replace(0, QDir::homePath().size(), QLatin1Char('~'));
    m_project->setProperty("full", project);
    elide(m_project, project);

    const QString current = state.value("session").toString();
    const int scrolled = m_sessions->verticalScrollBar()->value();
    m_sessions->clear();
    for (const QJsonValue &v : state.value("sessions").toArray()) {
        const QJsonObject s = v.toObject();
        const QString title = s.value("title").toString().simplified();
        auto *item = new QListWidgetItem((s.value("running").toBool() ? QStringLiteral("● ") : QString()) + title, m_sessions);
        item->setData(Qt::UserRole, s.value("id").toString());
        item->setToolTip(title + QLatin1Char('\n')
                         + QDateTime::fromMSecsSinceEpoch(qint64(s.value("updated").toDouble())).toString(QStringLiteral("d MMM, HH:mm")));
        if (s.value("id").toString() == current) m_sessions->setCurrentItem(item);
    }
    m_sessions->verticalScrollBar()->setValue(scrolled);

    const auto fill = [](ComboBox *box, const QList<std::pair<QString, QString>> &choices, const QString &chosen) {
        if (box->view()->isVisible()) return; // not from under the user's pointer
        box->clear();
        for (const auto &[label, value] : choices) box->addItem(label, value);
        if (!chosen.isEmpty() && box->findData(chosen) < 0) box->addItem(chosen, chosen);
        box->setCurrentIndex(qMax(0, box->findData(chosen)));
        // As wide as what it shows, so a squeezed row never cuts it; a long model id is shortened by the list.
        box->setMinimumWidth(qMin(230, box->fontMetrics().horizontalAdvance(box->currentText()) + 50));
    };
    QList<std::pair<QString, QString>> agents{{QStringLiteral("Agent: auto"), QString()}};
    for (const QJsonValue &v : state.value("agents").toArray()) {
        const QJsonObject a = v.toObject();
        agents << std::pair{a.value("label").toString() + (a.value("on").toBool() ? QString() : QStringLiteral(" (off)")),
                            a.value("id").toString()};
    }
    fill(m_agent, agents, state.value("cli").toString());
    QList<std::pair<QString, QString>> models{{QStringLiteral("Model: auto"), QString()}};
    for (const QJsonValue &v : state.value("models").toArray()) models << std::pair{v.toString(), v.toString()};
    fill(m_model, models, state.value("model").toString());
    m_effort->setCurrentIndex(qMax(0, m_effort->findData(state.value("effort").toString())));
    m_effort->setMinimumWidth(m_effort->fontMetrics().horizontalAdvance(m_effort->currentText()) + 50);

    setRunning(state.value("running").toBool());
}

void ChatView::setRunning(bool running) {
    if (running == m_running) return;
    m_running = running;
    m_statusBar->setVisible(running);
    m_send->setText(running ? QStringLiteral("Queue  ↵") : QStringLiteral("Send  ↵"));
    if (running) {
        m_startedMs = QDateTime::currentMSecsSinceEpoch();
        m_status->setText(QStringLiteral("● Working…"));
        m_clock.start();
    } else {
        m_clock.stop();
        flushDelta();
        m_live = nullptr;
        m_ask->hide();
        emit attentionRequested();
    }
}

ChatText *ChatView::text(const QString &body, bool markdown, const char *name) {
    auto *view = new ChatText();
    view->setObjectName(QLatin1String(name));
    view->installEventFilter(this);
    view->show(body, markdown);
    return view;
}

void ChatView::append(QWidget *widget) {
    m_empty->hide();
    m_items->insertWidget(m_items->count() - 1, widget);
}

void ChatView::clearTranscript() {
    m_flush.stop();
    m_live = nullptr;
    m_liveText.clear();
    m_ask->hide();
    for (int i = m_items->count() - 1; i >= 0; --i) {
        QWidget *w = m_items->itemAt(i)->widget();
        if (w && w != m_empty) {
            w->hide();
            w->deleteLater();
            delete m_items->takeAt(i);
        }
    }
    m_empty->show();
}

void ChatView::addDelta(const QString &delta) {
    if (!m_live) {
        m_liveText.clear();
        m_live = text({}, false, "assistant");
        append(m_live);
    }
    m_liveText += delta;
    if (!m_flush.isActive()) m_flush.start();
}

void ChatView::flushDelta() {
    if (m_live) m_live->show(m_liveText, true);
}

void ChatView::addItem(const QJsonObject &item) {
    const QString kind = item.value("kind").toString(), title = item.value("title").toString(), body = item.value("body").toString();
    flushDelta();
    if (!item.value("aside").toBool()) m_live = nullptr; // what the agent does next is a new block
    const auto label = [this](const QString &value, const char *name) {
        auto *l = new QLabel(value);
        l->setObjectName(QLatin1String(name));
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return l;
    };
    if (kind == QLatin1String("user")) {
        auto *row = new QWidget();
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 6, 0, 2);
        auto *bubble = new QFrame(row);
        bubble->setObjectName(QStringLiteral("bubble"));
        auto *inner = new QVBoxLayout(bubble);
        inner->setContentsMargins(12, 8, 12, 8);
        ChatText *view = text(body, false, "user");
        inner->addWidget(view);
        bubble->setMaximumWidth(qMin(620, view->naturalWidth() + 30));
        bubble->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        layout->addStretch(1);
        layout->addWidget(bubble, 4);
        append(row);
        m_follow = true;
    } else if (kind == QLatin1String("assistant")) {
        if (!title.isEmpty()) append(label(title, "muted"));
        append(text(body, true, "assistant"));
    } else if (kind == QLatin1String("tool")) {
        append(label(QStringLiteral("›  ") + title, "tool"));
    } else if (kind == QLatin1String("route")) {
        append(label(title, "muted"));
    } else if (kind == QLatin1String("note")) {
        append(label(body.isEmpty() ? title : title + QLatin1Char('\n') + body, "muted"));
    } else if (kind == QLatin1String("changes")) {
        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("card"));
        auto *layout = new QVBoxLayout(card);
        layout->setSpacing(4);
        layout->addWidget(label(title, "cardTitle"));
        for (const QJsonValue &v : item.value("files").toArray()) {
            const QJsonObject file = v.toObject();
            const QString path = file.value("path").toString(), diff = file.value("diff").toString();
            const QString name = QStringLiteral("%1    +%2 −%3").arg(path).arg(file.value("ins").toInt()).arg(file.value("del").toInt());
            auto *toggle = new QPushButton(QStringLiteral("▸  ") + name, card);
            toggle->setObjectName(QStringLiteral("file"));
            toggle->setCursor(Qt::PointingHandCursor);
            toggle->setToolTip(path);
            toggle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            auto *view = text({}, false, "diff");
            view->setHtml(diffHtml(diff, m_dark));
            view->hide();
            connect(toggle, &QPushButton::clicked, view, [this, toggle, view, name] {
                const bool open = view->isHidden();
                m_follow = false;
                view->setVisible(open);
                toggle->setText((open ? QStringLiteral("▾  ") : QStringLiteral("▸  ")) + name);
            });
            layout->addWidget(toggle);
            layout->addWidget(view);
        }
        append(card);
    } else { // "card" and "error"
        auto *card = new QFrame();
        card->setObjectName(kind == QLatin1String("error") ? QStringLiteral("errorCard") : QStringLiteral("card"));
        auto *layout = new QVBoxLayout(card);
        layout->addWidget(label(title, "cardTitle"));
        if (!body.isEmpty()) layout->addWidget(text(body, false, "cardBody"));
        append(card);
    }
}

void ChatView::attach(const QStringList &files) {
    for (const QString &file : files) {
        if (isImage(file)) {
            if (!m_files.contains(file)) m_files << file;
        } else { // any other file is named, for the agent to read
            m_input->insertPlainText(file + QLatin1Char(' '));
        }
    }
    showAttachments();
}

void ChatView::showAttachments() {
    QStringList names;
    for (const QString &file : std::as_const(m_files)) names << QFileInfo(file).fileName().toHtmlEscaped();
    m_attachments->setText(QStringLiteral("🖼 %1 &nbsp; <a href=\"clear\">remove</a>").arg(names.join(QStringLiteral(", "))));
    m_attachments->setVisible(!m_files.isEmpty());
}

void ChatView::showCommands() {
    const QString typed = m_input->toPlainText();
    m_commands->clear();
    if (typed.startsWith(QLatin1Char('/')) && !typed.contains(QLatin1Char(' ')) && !typed.contains(QLatin1Char('\n'))) {
        for (const QJsonValue &v : m_state.value("commands").toArray()) {
            const QString command = QLatin1Char('/') + v.toString();
            if (command.startsWith(typed)) m_commands->addItem(command);
        }
    }
    if (m_commands->count() == 0 || (m_commands->count() == 1 && m_commands->item(0)->text() == typed)) return m_commands->hide();
    m_commands->setCurrentRow(0);
    m_commands->setFixedHeight(qMin(6, m_commands->count()) * qMax(24, m_commands->sizeHintForRow(0)) + 10);
    m_commands->show();
}

void ChatView::pick(const QString &what) {
    if (what == QLatin1String("sessions")) {
        m_wantSidebar = true;
        m_sidebar->show();
        m_sessions->setFocus();
    } else if (what == QLatin1String("cli")) {
        m_agent->showPopup();
    } else if (what == QLatin1String("model")) {
        m_model->showPopup();
    } else if (what == QLatin1String("effort")) {
        m_effort->showPopup();
    } else if (what == QLatin1String("options")) {
        showOptions();
    }
}

void ChatView::showOptions() {
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    MenuStyle::apply(menu, m_dark);
    for (const QJsonValue &v : m_state.value("options").toArray()) {
        const QJsonObject o = v.toObject();
        QAction *action = menu->addAction(o.value("label").toString().replace(QLatin1Char('&'), QStringLiteral("&&"))); // not a shortcut letter
        action->setCheckable(true);
        action->setChecked(o.value("on").toBool());
        connect(action, &QAction::toggled, this, [this, id = o.value("id").toString()](bool on) {
            send({{"type", "option"}, {"id", id}, {"on", on}});
        });
    }
    menu->popup(m_optionsButton->mapToGlobal(QPoint(0, -menu->sizeHint().height() - 4)));
}

void ChatView::focusInput() { m_input->setFocus(); }

void ChatView::copy() {
    QWidget *focus = QApplication::focusWidget();
    if (auto *edit = qobject_cast<QPlainTextEdit *>(focus)) edit->copy();
    else if (auto *view = qobject_cast<QTextEdit *>(focus)) view->copy();
    else if (auto *label = qobject_cast<QLabel *>(focus)) QApplication::clipboard()->setText(label->selectedText());
}

void ChatView::paste() {
    focusInput();
    m_input->paste();
}

void ChatView::selectAll() {
    QWidget *focus = QApplication::focusWidget();
    if (auto *view = qobject_cast<QTextEdit *>(focus)) view->selectAll();
    else m_input->selectAll();
}

bool ChatView::eventFilter(QObject *obj, QEvent *e) {
    if (e->type() == QEvent::FocusIn) emit activated();
    if (e->type() == QEvent::Resize) {
        if (obj == m_title) elide(m_title, m_titleText);
        if (obj == m_project) elide(m_project, m_project->property("full").toString());
    }
    return QWidget::eventFilter(obj, e);
}

void ChatView::keyPressEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Escape && m_running) return send({{"type", "stop"}});
    QWidget::keyPressEvent(e);
}

void ChatView::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    layoutForWidth();
}

// A split pane can be narrow: the sessions fold away and the pickers give up room before anything is cut.
void ChatView::layoutForWidth() {
    m_sidebar->setVisible(m_wantSidebar && width() >= 720);
    const bool narrow = width() < 640;
    m_effort->setVisible(!narrow);
    m_model->setVisible(width() >= 500);
    m_optionsButton->setVisible(width() >= 420);
    m_hint->setText(narrow ? QStringLiteral("Agents run with no permission checks")
                           : QStringLiteral("Agents run with no permission checks  ·  Shift+Enter for a new line  ·  Esc stops"));
}

void ChatView::setDark(bool dark) {
    if (dark == m_dark) return;
    m_dark = dark;
    for (ComboBox *box : {m_agent, m_model, m_effort}) box->setDark(dark);
    restyle();
}

void ChatView::restyle() {
    const bool d = m_dark;
    const QString back = d ? "#0b0c0e" : "#ffffff", panel = d ? "#131417" : "#f6f7f9", field = d ? "#17181b" : "#ffffff",
                  edge = d ? "#2a2d34" : "#e2e8f0", text = d ? "#e5e7eb" : "#111827", muted = d ? "#8b919c" : "#64748b",
                  hover = d ? "#22242a" : "#e9edf2", picked = d ? "#25324d" : "#dbeafe", bubble = d ? "#2c4a86" : "#cfe0ff",
                  accent = d ? "#38bdf8" : "#0284c7";
    QString sheet = QStringLiteral(
        "#chat, #page { background: @back; }"
        "QLabel { color: @text; font-size: 13px; background: transparent; }"
        "QLabel#muted { color: @muted; font-size: 12px; }"
        "QLabel#tool { color: @muted; font-size: 12px; font-family: Menlo, Consolas, monospace; }"
        "QLabel#title { font-size: 14px; font-weight: 600; }"
        "QLabel#empty { color: @muted; font-size: 15px; padding: 60px 10px; }"
        "QLabel#cardTitle { font-weight: 600; }"
        "#sidebar { background: @panel; border-right: 1px solid @edge; }"
        "#header { background: @back; border-bottom: 1px solid @edge; }"
        "QTextBrowser { background: transparent; color: @text; font-size: 13px; selection-background-color: #2563eb; selection-color: #ffffff; }"
        "QTextBrowser#diff { font-family: Menlo, Consolas, monospace; font-size: 12px; }"
        "QListWidget { background: transparent; border: none; color: @text; font-size: 13px; outline: 0; }"
        "QListWidget::item { padding: 7px 8px; border-radius: 6px; }"
        "QListWidget::item:hover { background: @hover; }"
        "QListWidget::item:selected { background: @picked; color: @text; }"
        "QListWidget#commands { background: @field; border: 1px solid @edge; border-radius: 9px; padding: 4px; }"
        "#composer { background: @field; border: 1px solid @edge; border-radius: 12px; }"
        "QPlainTextEdit { background: transparent; border: none; color: @text; font-size: 14px; selection-background-color: #2563eb; }"
        "#card { background: @panel; border: 1px solid @edge; border-radius: 10px; }"
        "#errorCard { background: @panel; border: 1px solid #dc2626; border-radius: 10px; }"
        "#bubble { background: @bubble; border-radius: 12px; }"
        "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 7px; color: @muted; font-size: 13px; padding: 5px 8px; }"
        "QToolButton:hover { background: @hover; color: @text; }"
        "QPushButton#primary { background: #2563eb; color: #ffffff; border: none; border-radius: 7px; padding: 7px 16px; font-weight: 600; }"
        "QPushButton#primary:hover { background: #1d4ed8; }"
        "QPushButton#plain, QPushButton#newChat { background: transparent; color: @text; border: 1px solid @edge; border-radius: 7px; padding: 6px 12px; }"
        "QPushButton#plain:hover, QPushButton#newChat:hover { background: @hover; border-color: @accent; }"
        "QPushButton#file { background: transparent; border: none; border-radius: 6px; color: @text; text-align: left; padding: 4px 6px; font-family: Menlo, Consolas, monospace; font-size: 12px; }"
        "QPushButton#file:hover { background: @hover; }"
        "QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }"
        "QScrollBar::handle:vertical { background: @edge; border-radius: 3px; min-height: 30px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { height: 0; background: none; }");
    const std::pair<const char *, QString> colors[] = {{"@back", back}, {"@panel", panel}, {"@field", field}, {"@edge", edge},
        {"@text", text}, {"@muted", muted}, {"@hover", hover}, {"@picked", picked}, {"@bubble", bubble}, {"@accent", accent}};
    for (const auto &[name, color] : colors) sheet.replace(QLatin1String(name), color);
    setStyleSheet(sheet);
}
