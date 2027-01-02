#include "FilePreview.h"

#include "FileLinks.h"
#include "MenuStyle.h"
#include "PluminateLink.h"
#include "TextFont.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QStyledItemDelegate>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {
constexpr qint64 kMaxBytes = 2 * 1024 * 1024;

// Comments, strings, numbers and common keywords: enough to read by, in any of the usual languages.
class Highlighter : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;
    bool dark = true;
    bool hashComments = false;

protected:
    void highlightBlock(const QString &text) override {
        static const QRegularExpression words(QStringLiteral(
            "\\b(abstract|as|async|await|bool|boolean|break|case|catch|char|class|const|constexpr|continue|data|def|default|do|"
            "double|elif|else|enum|export|extends|false|final|float|fn|for|from|fun|func|function|guard|if|impl|implements|import|"
            "in|init|int|interface|internal|is|let|match|mut|namespace|new|nil|null|nullptr|object|override|package|private|"
            "protected|protocol|pub|public|return|sealed|self|static|struct|super|suspend|switch|this|throw|trait|true|try|type|"
            "typealias|use|val|var|virtual|void|when|where|while|yield)\\b"));
        static const QRegularExpression types(QStringLiteral("\\b[A-Z][A-Za-z0-9_]*\\b"));
        static const QRegularExpression numbers(QStringLiteral("\\b\\d[\\d_.xXa-fA-F]*\\b"));
        const auto paint = [this, &text](const QRegularExpression &what, const QColor &color) {
            for (auto it = what.globalMatch(text); it.hasNext();) {
                const auto m = it.next();
                setFormat(int(m.capturedStart()), int(m.capturedLength()), color);
            }
        };
        paint(types, dark ? QColor("#7fd1c4") : QColor("#0b7261"));
        paint(words, dark ? QColor("#c99df2") : QColor("#8a2fb8"));
        paint(numbers, dark ? QColor("#e0a36a") : QColor("#9a4d00"));

        // Strings and comments win over the above; one pass, so that "//" in a string is not a comment.
        const QColor string = dark ? QColor("#a5d478") : QColor("#3d7a12"), comment = dark ? QColor("#7d8590") : QColor("#6a737d");
        int i = 0;
        bool inComment = previousBlockState() == 1;
        while (i < text.size()) {
            if (inComment) {
                const int end = int(text.indexOf(QLatin1String("*/"), i));
                const int stop = end < 0 ? int(text.size()) : end + 2;
                setFormat(i, stop - i, comment);
                i = stop;
                inComment = end < 0;
                continue;
            }
            const QChar c = text[i], next = i + 1 < text.size() ? text[i + 1] : QChar();
            if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
                setFormat(i, 2, comment);
                i += 2;
                inComment = true;
            } else if ((c == QLatin1Char('/') && next == QLatin1Char('/')) || (hashComments && c == QLatin1Char('#'))) {
                setFormat(i, int(text.size()) - i, comment);
                break;
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
                int end = i + 1;
                while (end < text.size() && text[end] != c) end += text[end] == QLatin1Char('\\') ? 2 : 1;
                if (end >= text.size()) { ++i; continue; } // an apostrophe, or a Rust lifetime
                setFormat(i, end + 1 - i, string);
                i = end + 1;
            } else {
                ++i;
            }
        }
        setCurrentBlockState(inComment ? 1 : 0);
    }
};
}

// A match: where it is, small and dim, over the line of code. Both end in "…" rather than lose their middle.
class HitRow : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QColor dim, text, hover;
    QFont code;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const int lines = index.data().toString().contains(QLatin1Char('\n')) ? 2 : 1;
        return {0, lines * QFontMetrics(code).lineSpacing() + 12};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const QStringList parts = index.data().toString().split(QLatin1Char('\n'));
        p->save();
        if (option.state & (QStyle::State_MouseOver | QStyle::State_Selected)) p->fillRect(option.rect, hover);
        QRect row = option.rect.adjusted(10, 6, -10, -6);
        QFont small = option.font;
        small.setPixelSize(qMax(9, code.pixelSize() - 2));
        const auto draw = [&](const QString &what, const QFont &font, const QColor &color, Qt::TextElideMode elide) {
            const QFontMetrics metrics(font);
            p->setFont(font);
            p->setPen(color);
            p->drawText(QRect(row.left(), row.top(), row.width(), metrics.lineSpacing()), Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(what, elide, row.width()));
            row.setTop(row.top() + QFontMetrics(code).lineSpacing());
        };
        draw(parts.first(), small, dim, Qt::ElideLeft); // the end names the file
        if (parts.size() > 1) draw(parts.at(1).trimmed(), code, text, Qt::ElideRight);
        p->restore();
    }
};

// The bar's title, as text to select from. A path too long for it shows its end: that says which file it is.
class Title : public QLineEdit {
public:
    explicit Title(QWidget *parent) : QLineEdit(parent) {
        setReadOnly(true);
        setFrame(false);
        setFocusPolicy(Qt::ClickFocus);
    }
    void show(const QString &text) {
        setText(text);
        setCursorPosition(int(text.size()));
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QLineEdit::resizeEvent(e);
        if (!hasSelectedText()) setCursorPosition(int(text().size()));
    }
};

// The file's text with its line numbers. A Ctrl-click (Cmd on a Mac) on a name looks it up.
class CodeView : public QPlainTextEdit {
public:
    explicit CodeView(FilePreview *owner) : QPlainTextEdit(owner), m_gutter(new Gutter(this)), highlighter(new Highlighter(document())) {
        setReadOnly(true);
        setLineWrapMode(QPlainTextEdit::NoWrap);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        setFrameShape(QFrame::NoFrame);
        applyFont();
        connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { setViewportMargins(gutterWidth(), 0, 0, 0); });
        connect(this, &QPlainTextEdit::updateRequest, this, [this] { m_gutter->update(); });
    }
    std::function<void(const QString &)> lookUp;
    // A style sheet on the widget would win over setFont, so the preview's own names the font.
    void applyFont() {
        QFont font;
        font.setFamilies(TextFont::monospace());
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(TextFont::chosenSize);
        setFont(font);
        document()->setDefaultFont(font);
        setTabStopDistance(QFontMetricsF(font).horizontalAdvance(QLatin1Char(' ')) * 4);
        setViewportMargins(gutterWidth(), 0, 0, 0);
    }
    QColor numberColor, gutterColor;

    void mark(int line, const QColor &color) {
        QList<QTextEdit::ExtraSelection> marks;
        const QTextBlock block = document()->findBlockByNumber(line - 1);
        if (line > 0 && block.isValid()) {
            QTextEdit::ExtraSelection mark;
            mark.format.setBackground(color);
            mark.format.setProperty(QTextFormat::FullWidthSelection, true);
            mark.cursor = QTextCursor(block);
            marks << mark;
        }
        setExtraSelections(marks);
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QPlainTextEdit::resizeEvent(e);
        const QRect r = contentsRect();
        m_gutter->setGeometry(r.left(), r.top(), gutterWidth(), viewport()->height()); // not behind the scroll bar
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier) && !textCursor().hasSelection()) {
            QTextCursor word = cursorForPosition(e->position().toPoint());
            word.select(QTextCursor::WordUnderCursor);
            if (CodeSearch::isName(word.selectedText()) && lookUp) return lookUp(word.selectedText());
        }
        QPlainTextEdit::mouseReleaseEvent(e);
    }

private:
    struct Gutter : QWidget {
        explicit Gutter(CodeView *v) : QWidget(v), view(v) {}
        void paintEvent(QPaintEvent *) override { view->paintGutter(this); }
        CodeView *view;
    };
    int gutterWidth() const { return fontMetrics().horizontalAdvance(QString::number(qMax(100, blockCount()))) + 20; }
    void paintGutter(QWidget *gutter) {
        QPainter p(gutter);
        p.fillRect(gutter->rect(), gutterColor);
        p.setPen(numberColor);
        p.setFont(font());
        for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
            const int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
            if (top > gutter->height()) break;
            p.drawText(0, top, gutter->width() - 8, fontMetrics().height(), Qt::AlignRight, QString::number(block.blockNumber() + 1));
        }
    }
    Gutter *m_gutter;

public:
    Highlighter *highlighter;
};

FilePreview::FilePreview(bool dark, QWidget *parent) : QWidget(parent), m_dark(dark) {
    setObjectName(QStringLiteral("filePreview"));
    setAttribute(Qt::WA_StyledBackground);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *bar = new QHBoxLayout();
    bar->setContentsMargins(10, 6, 6, 6);
    bar->setSpacing(6);
    m_title = new Title(this);
    m_title->setObjectName(QStringLiteral("previewTitle"));
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bar->addWidget(m_title, 1);
    m_usages = new QPushButton(QStringLiteral("Usages"), this);
    m_usages->setObjectName(QStringLiteral("previewUsages"));
    m_ide = new QPushButton(QStringLiteral("Open in Pluminate"), this);
    m_ide->setObjectName(QStringLiteral("previewIde"));
    m_close = new QToolButton(this);
    m_close->setObjectName(QStringLiteral("previewClose"));
    m_close->setIcon(MenuStyle::makeIcon(MenuIcons::kClose, m_dark, "#8b919c"));
    m_close->setIconSize(QSize(12, 12));
    m_close->setToolTip(QStringLiteral("Close the preview"));
    for (QAbstractButton *b : {static_cast<QAbstractButton *>(m_usages), static_cast<QAbstractButton *>(m_ide),
                               static_cast<QAbstractButton *>(m_close)}) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(b);
    }
    layout->addLayout(bar);

    m_note = new QLabel(this);
    m_note->setObjectName(QStringLiteral("previewNote"));
    m_note->setWordWrap(true);
    layout->addWidget(m_note);
    m_hits = new QListWidget(this);
    m_hits->setObjectName(QStringLiteral("previewHits"));
    m_hits->setFrameShape(QFrame::NoFrame);
    m_hits->setItemDelegate(new HitRow(m_hits));
    m_hits->setMouseTracking(true);
    m_hits->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_hits, 1);
    m_code = new CodeView(this);
    m_code->setObjectName(QStringLiteral("previewCode"));
    layout->addWidget(m_code, 1);
    m_note->hide();
    m_hits->hide();

    m_code->lookUp = [this](const QString &name) { lookUp(name, {QFileInfo(m_path).absolutePath()}); };
    connect(m_close, &QToolButton::clicked, this, &FilePreview::closeRequested);
    connect(m_usages, &QPushButton::clicked, this, [this] {
        if (m_hits->isHidden() || m_path.isEmpty()) return showUsages();
        ++m_request; // or a search still running would open it again
        listOpen(false);
    });
    connect(m_ide, &QPushButton::clicked, this, [this] {
        message({});
        QString project;
        if (projectDirectory) {
            const QString dir = projectDirectory();
            if (!dir.isEmpty()) {
                const QString cleanDir = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
                const QString cleanFile = QDir::cleanPath(QFileInfo(m_path).absoluteFilePath());
                const QString canonDir = QFileInfo(cleanDir).canonicalFilePath();
                const QString canonFile = QFileInfo(cleanFile).canonicalFilePath();
                const bool inside = (cleanDir == QLatin1String("/") && cleanFile.startsWith(QLatin1Char('/')))
                    || cleanFile.startsWith(cleanDir + QLatin1Char('/'))
                    || (!canonDir.isEmpty() && !canonFile.isEmpty() && canonFile.startsWith(canonDir + QLatin1Char('/')));
                if (inside) project = cleanDir;
            }
        }
        if (project.isEmpty()) project = CodeSearch::repositoryOf(QFileInfo(m_path).absolutePath());
        PluminateLink::open(m_path, m_line, m_column, project, this, [this](const QString &why) { message(why); });
    });
    connect(m_hits, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const QString path = item->data(Qt::UserRole).toString();
        const int line = item->data(Qt::UserRole + 1).toInt();
        ++m_request;
        listOpen(false);
        load(path, line, 1);
    });
    applyFont();
    updateButtons();
}

void FilePreview::applyFont() {
    restyle();
}

void FilePreview::setDark(bool dark) {
    if (dark == m_dark) return;
    m_dark = dark;
    restyle();
    if (!m_path.isEmpty()) m_code->mark(m_line, m_dark ? QColor("#3a3320") : QColor("#fff0c2"));
}

void FilePreview::restyle() {
    const QString bg = m_dark ? "#141517" : "#ffffff", bar = m_dark ? "#1c1d20" : "#f4f4f5", text = m_dark ? "#e6e6e8" : "#1d1d1f",
                  dim = m_dark ? "#8b8f97" : "#6e6e73", line = m_dark ? "#2c2e33" : "#e3e3e6", hover = m_dark ? "#2a2c31" : "#e9e9ec";
    setStyleSheet(QStringLiteral(
        "#filePreview { background: %2; }"
        "#previewTitle { color: %3; font-weight: 600; background: transparent; border: none; padding: 0; "
        "selection-background-color: #2563eb; selection-color: #ffffff; }"
        "#previewNote { color: %4; background: %1; padding: 8px 10px; }"
        "#previewUsages, #previewIde { color: %3; background: transparent; border: 1px solid %5; border-radius: 6px; padding: 3px 10px; }"
        "#previewClose { color: %4; background: transparent; border: none; border-radius: 6px; padding: 3px 8px; }"
        "#previewUsages:hover, #previewIde:hover, #previewClose:hover { background: %6; color: %3; }"
        "#previewHits { background: %1; color: %3; border: none; border-bottom: 1px solid %5; outline: none; }"
        "#previewHits::item { padding: 4px 10px; }"
        "#previewHits::item:hover { background: %6; }"
        "#previewHits::item:selected { background: %6; color: %3; }"
        "#previewCode { background: %1; color: %3; border: none; }")
                      .arg(bg, bar, text, dim, line, hover)
                  + TextFont::apply(QStringLiteral("#previewCode { font-family: Menlo, Consolas; font-size: 13px; }")));
    m_code->applyFont();
    auto *row = static_cast<HitRow *>(m_hits->itemDelegate());
    row->dim = QColor(dim);
    row->text = QColor(text);
    row->hover = QColor(hover);
    row->code = m_code->font();
    m_code->numberColor = QColor(dim);
    m_code->gutterColor = QColor(bg);
    m_code->highlighter->dark = m_dark;
    m_code->highlighter->rehighlight();
}

void FilePreview::listOpen(bool open) {
    message({});
    m_hits->setVisible(open);
    m_code->setVisible(!open && !m_path.isEmpty());
    m_title->show(open ? m_listTitle : m_fileTitle);
    updateButtons();
    if (!open) m_code->centerCursor();
}

void FilePreview::keyPressEvent(QKeyEvent *e) {
    if (e->key() != Qt::Key_Escape) return QWidget::keyPressEvent(e);
    if (m_hits->isHidden() || m_path.isEmpty()) return emit closeRequested();
    ++m_request;
    listOpen(false);
}

void FilePreview::updateButtons() {
    m_usages->setText(!m_hits->isHidden() && !m_path.isEmpty() ? QStringLiteral("Hide usages") : QStringLiteral("Usages"));
    m_usages->setVisible(!m_name.isEmpty());
    m_ide->setVisible(!m_path.isEmpty() && PluminateLink::installed());
}

void FilePreview::message(const QString &text) {
    m_note->setText(text);
    m_note->setVisible(!text.isEmpty());
}

void FilePreview::load(const QString &path, int line, int column) {
    message({});
    QFile file(path);
    QByteArray bytes;
    const bool readable = QFileInfo(path).isFile() && file.open(QIODevice::ReadOnly);
    if (readable) bytes = file.read(kMaxBytes + 1);
    m_path = readable ? QFileInfo(path).absoluteFilePath() : QString();
    m_line = line;
    m_column = column;
    const QString repository = CodeSearch::repositoryOf(QFileInfo(path).absolutePath());
    m_fileTitle = !repository.isEmpty() ? QDir(repository).relativeFilePath(path) : path;
    m_title->show(m_fileTitle);
    m_title->setToolTip(path);
    if (!readable) message(QStringLiteral("That file can't be read."));
    else if (bytes.size() > kMaxBytes) message(QStringLiteral("Too big to preview. Open it in an editor."));
    else if (bytes.left(8000).contains('\0')) message(QStringLiteral("This is not a text file."));
    const bool text = readable && bytes.size() <= kMaxBytes && !bytes.left(8000).contains('\0');
    const QString suffix = QFileInfo(path).suffix().toLower();
    m_code->highlighter->hashComments =
        QStringList{"py", "sh", "bash", "zsh", "rb", "yml", "yaml", "toml", "cmake", "ps1"}.contains(suffix);
    m_code->setPlainText(text ? QString::fromUtf8(bytes) : QString());
    m_code->setVisible(text);
    m_hits->hide();
    m_code->mark(line, m_dark ? QColor("#3a3320") : QColor("#fff0c2"));
    if (const QTextBlock block = m_code->document()->findBlockByNumber(qMax(0, line - 1)); block.isValid()) {
        m_code->setTextCursor(QTextCursor(block));
        m_code->centerCursor();
    }
    updateButtons();
    emit opened();
    QTimer::singleShot(0, m_code, [code = m_code] { code->centerCursor(); }); // again, once it has its size
}

void FilePreview::openFile(const QString &path, int line, int column) {
    ++m_request;
    if (openMedia && QFileInfo(path).isFile() && openMedia(QFileInfo(path).absoluteFilePath())) return;
    m_name.clear();
    m_hits->hide();
    load(path, line, column);
}

void FilePreview::openReference(const QString &reference, const QStringList &dirs) {
    // "file.kt:37-39" opens at the first of those lines.
    static const QRegularExpression lastLine(QStringLiteral("(?<=\\d)[-\u2013]L?\\d+$"));
    const QString at = QString(reference).remove(lastLine);
    if (at.startsWith(QLatin1String("file://"))) {
        const QUrl url(at);
        if (url.isLocalFile()) {
            const QString local = url.toLocalFile();
            if (QFileInfo(local).isFile()) {
                int line = 0, column = 1;
                if (url.hasFragment()) {
                    static const QRegularExpression fragRe(QStringLiteral("^L(\\d+)(?:C(\\d+))?(?:-L?\\d+)?$"));
                    if (const auto fm = fragRe.match(url.fragment()); fm.hasMatch()) {
                        line = fm.captured(1).toInt();
                        if (!fm.captured(2).isEmpty()) column = fm.captured(2).toInt();
                    }
                }
                return openFile(local, line, column);
            }
        }
    }
    if (const FileLink link = findFileLink(at, 0, dirs); link.isValid()) return openFile(link.filePath, link.line, link.column);
    // Not where it says: a bare name, or a path cut short. Look for it in the project.
    static const QRegularExpression tail(QStringLiteral("^(?:\\./|…/|\\.\\.\\./)?(.*?)(?:(?::|#L)(\\d+).*)?$"));
    const auto match = tail.match(reference);
    const QString name = match.captured(1);
    const int line = match.captured(2).toInt(), request = ++m_request;
    for (const QString &dir : dirs) {
        const QString repository = CodeSearch::repositoryOf(dir);
        if (repository.isEmpty() || name.isEmpty()) continue;
        CodeSearch::locate(repository, name, this, [this, line, request, name](const QStringList &found) {
            if (request != m_request) return;
            if (found.size() == 1) return openFile(found.first(), line);
            QList<CodeSearch::Hit> hits;
            for (const QString &path : found) hits << CodeSearch::Hit{path, line, {}, false};
            m_name.clear();
            showHits(hits);
            if (hits.isEmpty()) message(QStringLiteral("No file named %1 in this project.").arg(name));
        });
        return;
    }
    m_name.clear();
    showHits({});
    message(QStringLiteral("No file at %1.").arg(reference));
}

void FilePreview::lookUp(const QString &name, const QStringList &dirs) {
    QString repository;
    for (const QString &dir : dirs)
        if (repository.isEmpty()) repository = CodeSearch::repositoryOf(dir);
    const int request = ++m_request;
    m_name = name;
    m_repository = repository;
    if (repository.isEmpty()) {
        showHits({});
        message(QStringLiteral("Looking up names needs a Git repository."));
        return;
    }
    CodeSearch::find(repository, name, this, [this, request, name](const QList<CodeSearch::Hit> &hits) {
        if (request != m_request) return;
        const int definitions = int(std::count_if(hits.begin(), hits.end(), [](const auto &h) { return h.definition; }));
        if (definitions == 1) {
            m_hits->hide();
            return load(hits.first().path, hits.first().line, 1);
        }
        showHits(definitions ? hits.mid(0, definitions) : hits);
        if (hits.isEmpty()) message(QStringLiteral("No match for %1 in this project.").arg(name));
    });
}

void FilePreview::showUsages() {
    if (m_name.isEmpty() || m_repository.isEmpty()) return;
    const int request = ++m_request;
    CodeSearch::find(m_repository, m_name, this, [this, request](const QList<CodeSearch::Hit> &hits) {
        if (request == m_request) showHits(hits);
    });
}

void FilePreview::showHits(const QList<CodeSearch::Hit> &hits) {
    message({});
    m_hits->clear();
    for (const CodeSearch::Hit &hit : hits) {
        const QString repository = CodeSearch::repositoryOf(QFileInfo(hit.path).absolutePath());
        const QString where = QStringLiteral("%1%2").arg(repository.isEmpty() ? hit.path : QDir(repository).relativeFilePath(hit.path),
                                                         hit.line ? QStringLiteral(":%1").arg(hit.line) : QString());
        auto *item = new QListWidgetItem(hit.text.isEmpty() ? where : where + QStringLiteral("\n    ") + hit.text.simplified(), m_hits);
        item->setData(Qt::UserRole, hit.path);
        item->setData(Qt::UserRole + 1, hit.line);
        item->setToolTip(where);
    }
    m_listTitle = m_name.isEmpty() ? m_fileTitle
        : QStringLiteral("%1  ·  %2 %3").arg(m_name).arg(hits.size()).arg(hits.size() == 1 ? "match" : "matches");
    m_hits->setVisible(!hits.isEmpty());
    m_code->setVisible(hits.isEmpty() && !m_path.isEmpty());
    if (!m_name.isEmpty()) m_title->show(m_listTitle);
    updateButtons();
    emit opened();
}
