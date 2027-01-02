#include "ChatView.h"
#include "AutoscrollController.h"
#include "DiffCounts.h"
#include "LiveVoice.h"
#include "RepoSummary.h"
#include "Busy.h"
#include "ChatPane.h"
#include "ComboBox.h"
#include "Toast.h"

#include <QtMath>
#include <QRegularExpressionValidator>
#include <QGridLayout>
#include <QShortcut>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QDialog>
#include <QApplication>
#include <QCheckBox>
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
#include <QMessageBox>
#include <QSvgRenderer>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QImageReader>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QMenu>
#include <QThread>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QPixmap>
#include <QIcon>
#include <QStyledItemDelegate>
#include <QSignalBlocker>
#include <QTabBar>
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
#include "TextFont.h"
#include "CodeSearch.h"
#include "FileLinks.h"
#include "FilePreview.h"
#include <QAbstractTextDocumentLayout>
#include <QRegularExpression>
#include <QTextTable>

// "[Image #1]", which stands in the box for a pasted picture, as Claude Code writes it.
const QRegularExpression &imageTag() {
    static const QRegularExpression tag(QStringLiteral("\\[Image #(\\d{1,4})\\]"));
    return tag;
}

// "[Pasted text #1 +12 lines]" or "[Pasted text #1 (800 chars)]", as Claude Code writes it.
const QRegularExpression &pasteTag() {
    static const QRegularExpression tag(
        QStringLiteral("\\[Pasted text #(\\d{1,4})(?: \\+\\d+ lines| \\(\\d+ chars\\))\\]"));
    return tag;
}

// The lines after the first: what the tag and the compaction label both count.
qsizetype pastedExtraLines(const QString &text) { return text.count(QLatin1Char('\n')); }

// A paste this long is offered for compaction when it is sent.
bool isLengthy(const QString &text) { return text.size() >= 1000 || pastedExtraLines(text) >= 15; }

// The tags in text, renumbered by offset: the pastes and pictures of a draft follow the ones already there.
QString renumberTags(const QString &text, const QRegularExpression &tag, qsizetype offset) {
    if (offset == 0) return text;
    QString out;
    qsizetype done = 0;
    for (auto it = tag.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        out += text.mid(done, match.capturedStart(1) - done) + QString::number(match.captured(1).toInt() + offset);
        done = match.capturedEnd(1);
    }
    return out + text.mid(done);
}

QString formatPasteTag(int number, const QString &text) {
    const qsizetype extraLines = pastedExtraLines(text);
    if (extraLines >= 5)
        return QStringLiteral("[Pasted text #%1 +%2 lines]").arg(number).arg(extraLines);
    return QStringLiteral("[Pasted text #%1 (%2 chars)]").arg(number).arg(text.size());
}

// A sent message is kept with its pictures named by file, and their paths listed under it. This puts it back
// as it was in the box, with "[Image #1]", and gives the pictures' paths in that order.
QString asTyped(const QString &body, QStringList *pictures = nullptr) {
    static const QRegularExpression attached(QStringLiteral("(?:\\n\\n|^)Attached: ([^\\n]*)"));
    const auto list = attached.match(body);
    if (!list.hasMatch()) return body;
    QString text = body.left(list.capturedStart());
    QStringList others;
    int number = 0;
    for (const QString &path : list.captured(1).split(QStringLiteral(", "))) {
        const QString named = QStringLiteral("[Image: %1]").arg(QFileInfo(path).fileName());
        if (!text.contains(named)) {
            others << path;
            continue;
        }
        text.replace(named, QStringLiteral("[Image #%1]").arg(++number));
        if (pictures) *pictures << path;
    }
    if (!number) return body;
    if (!others.isEmpty()) text += QStringLiteral("\n\nAttached: ") + others.join(QStringLiteral(", "));
    return text + body.mid(list.capturedEnd());
}

// Where the backticks in what you type make code, read as Markdown reads them: ``` on a line of its own opens a
// block that runs to the next one, and a run of backticks closes with a run as long on the same line.
namespace Ticks {
struct Span { int from, ticks, length; }; // the backticks start at "from"; "length" is what is between them

bool opensBlock(const QString &line) {
    static const QRegularExpression re(QStringLiteral("^ {0,3}```[\\w+#.-]*\\s*$"));
    return re.match(line).hasMatch();
}
bool closesBlock(const QString &line) {
    static const QRegularExpression re(QStringLiteral("^ {0,3}```+\\s*$"));
    return re.match(line).hasMatch();
}
QList<Span> spans(const QString &line) {
    QList<Span> found;
    static const QRegularExpression run(QStringLiteral("`+"));
    for (qsizetype at = 0;;) {
        const auto open = run.match(line, at);
        if (!open.hasMatch()) return found;
        at = open.capturedEnd();
        for (auto it = run.globalMatch(line, at); it.hasNext();) {
            const auto close = it.next();
            if (close.capturedLength() != open.capturedLength()) continue;
            found.append({int(open.capturedStart()), int(open.capturedLength()), int(close.capturedStart() - open.capturedEnd())});
            at = close.capturedEnd();
            break;
        }
    }
}
QStringList codeFamilies() {
    QStringList families = TextFont::monospace();
#ifdef Q_OS_WIN
    if (TextFont::chosenFamily.isEmpty()) families.prepend(QStringLiteral("Cascadia Mono"));
#endif
    return families;
}
// Code is told apart by its fixed pitch, which the links and clicks go by too.
QTextCharFormat inlineCode() {
    QTextCharFormat format;
    format.setFontFixedPitch(true);
    format.setFontFamilies(codeFamilies());
    format.setBackground(QColor(128, 128, 128, 70));
    return format;
}
} // namespace Ticks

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
        connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
            if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")) QDesktopServices::openUrl(url);
            else if (openReference) openReference(url.toString()); // "Foo.kt:76" reads as a scheme to QUrl
        });
        viewport()->setMouseTracking(true);
    }
    std::function<QStringList()> directories;
    std::function<void(const QString &)> openReference, lookUp;
    QStringList pictures; // what "[Image #1]" and so on stand for in a message of yours
    std::function<void(const QString &)> openPicture;
    QColor pictureColor; // the box's blue, lighter or darker to read on the bubble
    void reshow() { show(QString(m_body), m_markdown); } // after the font has changed
    void show(const QString &body, bool markdown) {
        m_body = body;
        m_markdown = markdown;
        const QString shown = bounded(body);
        // What you typed is shown as typed, but for the code in it.
        m_ticks = !markdown && objectName() == QLatin1String("user") && shown.contains(QLatin1Char('`'));
        if (markdown) document()->setMarkdown(spacedFences(shown), QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                                                        | QTextDocument::MarkdownNoHTML);
        else if (m_ticks) setTyped(shown);
        else setPlainText(shown);
        if (m_ticks && toPlainText().trimmed().isEmpty()) { // nothing but fences: show them
            m_ticks = false;
            setPlainText(shown);
        }
        if (markdown) space();
        // Qt's own choice for code on Windows is Courier New.
#ifdef Q_OS_WIN
        if (markdown) setCodeFont();
#else
        if (markdown && !TextFont::chosenFamily.isEmpty()) setCodeFont();
#endif
        if (markdown || m_ticks) setBlockFont();
        markReferences();
        fit();
        if (m_copy) m_copy->hide(); // the blocks have moved
    }
    // How wide it would be on one line, for a bubble that hugs a short message.
    int naturalWidth() const {
        int widest = 0;
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            int line = int(b.blockFormat().leftMargin() + b.blockFormat().rightMargin());
            for (auto it = b.begin(); !it.atEnd(); ++it) { // code is in a wider font than the rest
                const QTextFragment f = it.fragment();
                line += QFontMetrics(f.charFormat().font().resolve(font())).horizontalAdvance(f.text());
            }
            if (isCode(b)) line = qMax(line, 220); // room for the Copy button
            widest = qMax(widest, line);
        }
        return widest + 6;
    }
    // Your own message's bubble is as wide as its text, measured in the font it is drawn in: only known once
    // the style sheet has reached it, and again when the font changes.
    void hug() {
        if (objectName() != QLatin1String("user") || !parentWidget()) return;
        int w = naturalWidth() + 30 + property("beside").toInt();
        if (auto *status = parentWidget()->findChild<QWidget *>(QStringLiteral("compactBubbleStatus")); status && !status->isHidden())
            w = qMax(w, status->sizeHint().width() + 36);
        parentWidget()->setMaximumWidth(qMin(620, w));
    }

protected:
    // Each block of code sits in a box of its own, as the diffs do.
    void paintEvent(QPaintEvent *e) override {
        if (m_markdown || m_ticks) {
            QPainter painter(viewport());
            painter.setRenderHint(QPainter::Antialiasing);
            const bool dark = palette().color(QPalette::Text).lightness() > 127;
            painter.setPen(dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 36));
            painter.setBrush(dark ? QColor(255, 255, 255, 12) : QColor(0, 0, 0, 8));
            painter.translate(0, -verticalScrollBar()->value());
            const auto rect = [this](const QTextBlock &b) { return document()->documentLayout()->blockBoundingRect(b); };
            for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
                if (!isCode(b) || isCode(b.previous())) continue;
                QTextBlock last = b;
                for (QTextBlock next = b.next(); isCode(next); next = next.next())
                    if (!next.text().isEmpty()) last = next;
                const qreal top = rect(b).top() - kCodePad, bottom = rect(last).bottom() + kCodePad;
                painter.drawRoundedRect(QRectF(0.5, top + 0.5, viewport()->width() - 1, bottom - top - 1), 10, 10);
            }
        }
        QTextBrowser::paintEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        QTextBrowser::mouseMoveEvent(e);
        if (e->buttons() == Qt::NoButton) offerCopy(e->position().toPoint());
        if (e->buttons() == Qt::NoButton && anchorAt(e->position().toPoint()).isEmpty())
            viewport()->setCursor(targetAt(e->position(), e->modifiers()).text.isEmpty() ? Qt::IBeamCursor : Qt::PointingHandCursor);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        const bool plain = e->button() == Qt::LeftButton && !textCursor().hasSelection()
                           && anchorAt(e->position().toPoint()).isEmpty();
        const Target target = plain ? targetAt(e->position(), e->modifiers()) : Target{};
        QTextBrowser::mouseReleaseEvent(e);
        if (target.text.isEmpty()) return;
        if (target.picture) {
            if (openPicture) openPicture(target.text);
            return;
        }
        if (target.web) {
            QDesktopServices::openUrl(QUrl(target.text));
            return;
        }
        const auto &open = target.name ? lookUp : openReference;
        if (open) open(target.text);
    }

private:
    static constexpr int kCodePad = 10; // between the code and its box
    // The text as typed, with the backticks gone and what they held set as code.
    void setTyped(const QString &body) {
        document()->clear();
        QTextCursor out(document());
        out.beginEditBlock();
        const QStringList lines = body.split(QLatin1Char('\n'));
        bool first = true, fenced = false, opened = false;
        const auto newLine = [&](const QTextBlockFormat &format) {
            if (first) out.setBlockFormat(format);
            else out.insertBlock(format, QTextCharFormat());
            first = false;
        };
        for (const QString &line : lines) {
            if (!fenced && Ticks::opensBlock(line)) {
                fenced = opened = true;
                continue;
            }
            if (fenced && Ticks::closesBlock(line)) {
                fenced = false;
                continue;
            }
            QTextBlockFormat format;
            if (fenced) {
                format.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
                format.setLeftMargin(kCodePad + 4);
                format.setRightMargin(kCodePad + 4);
                format.setTopMargin(opened ? kCodePad + (first ? 1 : 8) : 0);
            }
            newLine(format);
            opened = false;
            if (fenced) {
                QTextCharFormat code;
                code.setFontFixedPitch(true);
                out.insertText(line, code);
                continue;
            }
            int at = 0;
            for (const Ticks::Span &span : Ticks::spans(line)) {
                out.insertText(line.mid(at, span.from - at), QTextCharFormat());
                out.insertText(line.mid(span.from + span.ticks, span.length), Ticks::inlineCode());
                at = span.from + 2 * span.ticks + span.length;
            }
            out.insertText(line.mid(at), QTextCharFormat());
        }
        // The room under each block, known only now that what follows it is.
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            if (!isCode(b) || isCode(b.next())) continue;
            QTextBlockFormat format = b.blockFormat();
            format.setBottomMargin(kCodePad + (b.next().isValid() ? 8 : 1));
            QTextCursor(b).setBlockFormat(format);
        }
        out.endEditBlock();
    }
    // A size up from the text around it, so that code under discussion is easy to read.
    void setBlockFont() {
        QTextCharFormat font;
        font.setFontFamilies(Ticks::codeFamilies());
        font.setProperty(QTextFormat::FontPixelSize, TextFont::scaled(14));
        QTextCursor edit(document());
        edit.beginEditBlock();
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            if (!isCode(b)) continue;
            edit.setPosition(b.position());
            edit.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            edit.mergeCharFormat(font);
        }
        edit.endEditBlock();
    }
    static bool isCode(const QTextBlock &b) {
        return b.isValid() && (b.blockFormat().hasProperty(QTextFormat::BlockCodeFence)
                               || b.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage));
    }
    // A Copy button in the corner of the code block under the mouse. It takes the lines as they were
    // written: where the width broke them on screen is not part of them.
    void offerCopy(const QPoint &at) {
        QTextBlock block = m_markdown || m_ticks ? cursorForPosition(at).block() : QTextBlock();
        const auto rect = [this](const QTextBlock &b) { return document()->documentLayout()->blockBoundingRect(b); };
        if (!isCode(block) || at.y() > rect(block).bottom()) {
            if (m_copy) m_copy->hide();
            return;
        }
        while (isCode(block.previous())) block = block.previous();
        if (!m_copy) {
            m_copy = new QToolButton(viewport());
            m_copy->setObjectName(QStringLiteral("copyCode"));
            m_copy->setCursor(Qt::PointingHandCursor);
            m_copy->setFocusPolicy(Qt::NoFocus);
            connect(m_copy, &QToolButton::clicked, this, [this] {
                QStringList lines;
                for (QTextBlock b = document()->findBlockByNumber(m_copyFrom); isCode(b); b = b.next()) lines << b.text();
                while (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
                QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
                m_copy->setText(QStringLiteral("Copied"));
                placeCopy();
                Toast::show(this, QStringLiteral("Code copied"), palette().color(QPalette::Window).lightness() < 128);
            });
        }
        if (m_copy->isHidden() || m_copyFrom != block.blockNumber()) m_copy->setText(QStringLiteral("Copy"));
        m_copyFrom = block.blockNumber();
        placeCopy();
        m_copy->show();
    }
    void placeCopy() {
        m_copy->adjustSize();
        const QRectF first = document()->documentLayout()->blockBoundingRect(document()->findBlockByNumber(m_copyFrom));
        m_copy->move(viewport()->width() - m_copy->width() - 6, qRound(first.top()) - kCodePad + 4);
    }
    QToolButton *m_copy = nullptr;
    int m_copyFrom = 0; // the first line of the block it copies
    struct Target {
        QString text;
        bool name = false; // a class or function to look up, rather than a file
        bool web = false;  // an address for the browser
        bool picture = false;
    };
    void setCodeFont() {
        QList<std::pair<int, int>> code;
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
            for (auto it = b.begin(); !it.atEnd(); ++it)
                if (const QTextFragment f = it.fragment(); f.isValid() && f.charFormat().fontFixedPitch())
                    code.append({f.position(), f.length()});
        QTextCharFormat font;
        font.setFontFamilies(TextFont::chosenFamily.isEmpty()
                                 ? QStringList{QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas")}
                                 : TextFont::monospace());
        QTextCursor edit(document());
        edit.beginEditBlock();
        for (const auto &[position, length] : std::as_const(code)) {
            edit.setPosition(position);
            edit.setPosition(position + length, QTextCursor::KeepAnchor);
            edit.mergeCharFormat(font);
        }
        edit.endEditBlock();
    }
    QString m_body;
    bool m_markdown = false;
    bool m_ticks = false; // typed text with backticks in it
    // Qt 6.8, which the Windows build has, makes code of the rest of a numbered list when a block in one of its
    // items follows the item's text directly. With an empty line before the block it reads it right.
    static QString spacedFences(const QString &markdown) {
        static const QRegularExpression fence(QStringLiteral("^\\s*(```+|~~~+)"));
        QStringList out;
        QString open; // the fence of the block we are in
        for (const QString &line : markdown.split(QLatin1Char('\n'))) {
            const QString mark = fence.match(line).captured(1);
            if (open.isEmpty() && !mark.isEmpty()) {
                if (!out.isEmpty() && !out.last().trimmed().isEmpty()) out << QString();
                open = mark;
            } else if (!open.isEmpty() && mark.startsWith(open) && line.trimmed() == mark) {
                open.clear();
            }
            out << line;
        }
        return out.join(QLatin1Char('\n'));
    }
    // What is laid out of a message: enough to read, and never so much that it stalls the window.
    static QString bounded(const QString &text) {
        constexpr qsizetype kLine = 4000, kAll = 100000;
        QString out = text.left(kAll);
        QStringList lines = out.split(QLatin1Char('\n'));
        for (QString &line : lines)
            if (line.size() > kLine) line = line.left(kLine) + QStringLiteral(" … (%1 more characters)").arg(line.size() - kLine);
        out = lines.join(QLatin1Char('\n'));
        if (text.size() > kAll) out += QStringLiteral("\n\n… (%1 more characters not shown)").arg(text.size() - kAll);
        return out;
    }
    // Where the web addresses are. Markdown's own links are anchors; these are the ones it leaves as text, in code
    // or in what was typed.
    static QList<std::pair<qsizetype, qsizetype>> addresses(const QString &line) {
        static const QRegularExpression re(QStringLiteral("\\bhttps?://[^\\s<>\"'`]+"));
        QList<std::pair<qsizetype, qsizetype>> found;
        for (auto it = re.globalMatch(line); it.hasNext();) {
            const auto m = it.next();
            QString url = m.captured();
            // The stop or bracket that ends the sentence is not part of it.
            while (!url.isEmpty()
                   && (QStringLiteral(".,;:!?").contains(url.back())
                       || (url.back() == QLatin1Char(')') && url.count(QLatin1Char('(')) < url.count(QLatin1Char(')')))))
                url.chop(1);
            found.append({m.capturedStart(), url.size()});
        }
        return found;
    }
    static const QRegularExpression &named() {
        static const QRegularExpression re(QStringLiteral(
            "[\\w.~/…-]*[\\w-]\\.(c|h|cc|cpp|hpp|mm|m|kt|kts|java|swift|rs|go|py|rb|js|jsx|ts|tsx|json|yml|yaml|toml|xml|"
            "gradle|cmake|sh|md|txt|html|css|png|jpg|jpeg|gif|webp|bmp|svg)\\b((?::|#L)\\d+(?::\\d+|[-\u2013]L?\\d+)?)?"));
        return re;
    }
    // A type has two capitals or more with small letters between: InputFieldConfig, not Enter or README.
    static const QRegularExpression &type() {
        static const QRegularExpression re(QStringLiteral("^[A-Z][a-z0-9]+[A-Z][A-Za-z0-9]*$"));
        return re;
    }
    // Underlines what a plain click would open, so that it looks like it can be.
    void markReferences() {
        QTextCharFormat link;
        // On your own blue message the text's colour is the one that reads.
        if (objectName() != QLatin1String("user")) link.setForeground(QColor("#4c8dff"));
        link.setFontUnderline(true);
        QTextCursor edit(document()); // one layout for all of it
        edit.beginEditBlock();
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
            const QString line = b.text();
            const auto mark = [&](qsizetype from, qsizetype length) {
                QTextCursor cursor(document());
                cursor.setPosition(b.position() + int(from));
                cursor.setPosition(b.position() + int(from + length), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(link);
            };
            const auto isCode = [&](qsizetype at) {
                QTextCursor cursor(document());
                cursor.setPosition(b.position() + int(at) + 1);
                return cursor.charFormat().fontFixedPitch();
            };
            for (auto it = imageTag().globalMatch(line); it.hasNext();) {
                const auto m = it.next();
                if (pictureFor(m).isEmpty()) continue;
                QTextCharFormat tag;
                tag.setForeground(pictureColor);
                QTextCursor cursor(document());
                cursor.setPosition(b.position() + int(m.capturedStart()));
                cursor.setPosition(b.position() + int(m.capturedEnd()), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(tag);
            }
            const auto urls = addresses(line);
            for (const auto &[start, length] : urls) mark(start, length);
            const auto inAddress = [&urls](qsizetype at) {
                for (const auto &[start, length] : urls)
                    if (at >= start && at < start + length) return true;
                return false;
            };
            for (auto it = named().globalMatch(line); it.hasNext();) {
                const auto m = it.next();
                if (inAddress(m.capturedStart())) continue;
                const bool code = isCode(m.capturedStart());
                if (!m.captured(2).isEmpty() || code) mark(m.capturedStart(), m.capturedLength());
            }
            static const QRegularExpression words(QStringLiteral("\\b\\w+\\b"));
            for (auto it = words.globalMatch(line); it.hasNext();) {
                const auto m = it.next();
                if (!inAddress(m.capturedStart()) && type().match(m.captured()).hasMatch() && isCode(m.capturedStart())) mark(m.capturedStart(), m.capturedLength());
            }
        }
        edit.endEditBlock();
    }

    QString pictureFor(const QRegularExpressionMatch &tag) const { return pictures.value(tag.captured(1).toInt() - 1); }
    // What a click here would open: a file that is mentioned, a type written as code, or with Ctrl (Cmd) any name.
    Target targetAt(const QPointF &at, Qt::KeyboardModifiers modifiers) const {
        const QPointF scrolled(horizontalScrollBar()->value(), verticalScrollBar()->value());
        const int position = document()->documentLayout()->hitTest(at + scrolled, Qt::ExactHit);
        if (position < 0) return {};
        const QTextBlock block = document()->findBlock(position);
        const QString line = block.text();
        const int i = position - block.position();
        if (i < 0 || i >= line.size()) return {};
        const auto isWord = [&line](int k) { return line[k].isLetterOrNumber() || line[k] == QLatin1Char('_'); };
        int from = i, to = i;
        while (from > 0 && isWord(from - 1)) --from;
        while (to < line.size() && isWord(to)) ++to;
        const QString word = line.mid(from, to - from);
        for (auto it = imageTag().globalMatch(line); it.hasNext();) {
            const auto m = it.next();
            if (i >= m.capturedStart() && i < m.capturedEnd() && !pictureFor(m).isEmpty()) return {pictureFor(m), false, false, true};
        }
        for (const auto &[start, length] : addresses(line))
            if (i >= start && i < start + length) return {line.mid(start, length), false, true};
        if (modifiers & Qt::ControlModifier) return CodeSearch::isName(word) ? Target{word, true} : Target{};

        QTextCursor cursor(document());
        cursor.setPosition(position + 1);
        const bool code = cursor.charFormat().fontFixedPitch();
        if (const FileLink link = findFileLink(line, i, directories ? directories() : QStringList()); link.isValid())
            return {line.mid(link.startCol, link.endCol - link.startCol), false};
        // A file named without its folders: only when it has a line number or is written as code.
        for (auto it = named().globalMatch(line); it.hasNext();) {
            const auto m = it.next();
            if (i >= m.capturedStart() && i < m.capturedEnd() && (code || !m.captured(2).isEmpty())) return {m.captured(0), false};
        }
        // A type has two capitals or more with small letters between: InputFieldConfig, not Enter or README.
        if (code && type().match(word).hasMatch()) return {word, true};
        return {};
    }

    // Qt reads Markdown in with next to no space in it.
    void space() {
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
                format.clearBackground(); // the box behind it is painted
                format.setNonBreakableLines(false); // wrapped, or the end of a long command cannot be seen
                format.setLeftMargin(kCodePad + 4);
                format.setRightMargin(kCodePad + 4);
                format.setTopMargin(isCode(b.previous()) ? 0 : kCodePad + (b.previous().isValid() ? 8 : 1));
                format.setBottomMargin(isCode(b.next()) ? 0 : kCodePad + (b.next().isValid() ? 8 : 1));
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
    void leaveEvent(QEvent *e) override {
        QTextBrowser::leaveEvent(e);
        if (m_copy) m_copy->hide();
    }
    void resizeEvent(QResizeEvent *e) override {
        QTextBrowser::resizeEvent(e);
        fit();
        if (m_copy) m_copy->hide();
    }
    void changeEvent(QEvent *e) override {
        QTextBrowser::changeEvent(e);
        if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange) {
            hug();
            fit();
        }
    }
    void wheelEvent(QWheelEvent *e) override { e->ignore(); } // the transcript scrolls

private:
    void fit() {
        if (!parentWidget()) return; // no width of its own yet: laying out now would be done again
        document()->setTextWidth(viewport()->width());
        const int wanted = int(document()->size().height() + 0.999) + 2;
        if (wanted != height()) setFixedHeight(wanted);
    }
};

// Enter sends, Shift-Enter adds a line, and it grows with what is typed.
// The sessions column, whose right edge can be dragged to make it a little wider or narrower.
class Sidebar : public QWidget {
public:
    static constexpr int kMin = 200, kDefault = 220, kMax = 340;
    std::function<void(int width)> resize;
    std::function<void()> done;

    explicit Sidebar(QWidget *parent) : QWidget(parent), m_edge(new Edge(this)) {}

protected:
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        m_edge->setGeometry(width() - 5, 0, 5, height());
        m_edge->raise();
    }

private:
    struct Edge : QWidget {
        explicit Edge(Sidebar *s) : QWidget(s), side(s) {
            setObjectName(QStringLiteral("sidebarEdge"));
            setCursor(Qt::SplitHCursor);
        }
        void mouseMoveEvent(QMouseEvent *e) override {
            if (!(e->buttons() & Qt::LeftButton) || !side->resize) return;
            side->resize(qRound(e->globalPosition().x()) - side->mapToGlobal(QPoint(0, 0)).x());
        }
        void mousePressEvent(QMouseEvent *) override {} // or the drag would not be ours
        void mouseReleaseEvent(QMouseEvent *) override { if (side->done) side->done(); }
        Sidebar *side;
    };
    QWidget *m_edge;
};

// What stands out in the box as it is typed: code between backticks, and the pasted pictures.
class ComposerColors : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

protected:
    void highlightBlock(const QString &text) override {
        const bool inside = previousBlockState() == 1;
        const bool opens = !inside && Ticks::opensBlock(text), closes = inside && Ticks::closesBlock(text);
        setCurrentBlockState(opens || (inside && !closes) ? 1 : 0);
        // Once closed, the backticks are not shown: they stay in the text, and are sent with it.
        if (closes || (opens && closedBelow())) {
            QTextCharFormat hidden; // the line stays, as the air above and below the block
            hidden.setForeground(Qt::transparent);
            setFormat(0, int(text.size()), hidden);
        } else if (inside || opens) {
            setFormat(0, int(text.size()), Ticks::inlineCode());
        } else {
            QTextCharFormat gone; // next to no width
            gone.setForeground(Qt::transparent);
            gone.setProperty(QTextFormat::FontPixelSize, 1);
            for (const Ticks::Span &span : Ticks::spans(text)) {
                setFormat(span.from, span.ticks, gone);
                setFormat(span.from + span.ticks, span.length, Ticks::inlineCode());
                setFormat(span.from + span.ticks + span.length, span.ticks, gone);
            }
        }
        for (const QRegularExpression *re : {&imageTag(), &pasteTag()}) {
            for (auto it = re->globalMatch(text); it.hasNext();) {
                const auto match = it.next();
                QTextCharFormat tag = format(int(match.capturedStart()));
                tag.setForeground(QColor(0x4c, 0x8d, 0xff));
                setFormat(int(match.capturedStart()), int(match.capturedLength()), tag);
            }
        }
    }

private:
    bool closedBelow() const {
        for (QTextBlock b = currentBlock().next(); b.isValid(); b = b.next())
            if (Ticks::closesBlock(b.text())) return true;
        return false;
    }
};

class ChatInput : public QPlainTextEdit {
public:
    explicit ChatInput(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
        setFrameShape(QFrame::NoFrame);
        setTabChangesFocus(true);
        setAcceptDrops(true);
        document()->setDocumentMargin(2);
        // The text wraps, so there is nothing to the side: not even for a run of spaces, which Qt lets hang.
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { horizontalScrollBar()->setValue(0); });
        auto *colors = new ComposerColors(document());
        // Closing a block changes how the line that opened it looks, which is above what was typed.
        connect(this, &QPlainTextEdit::textChanged, this, [this, colors, busy = false]() mutable {
            if (busy || !toPlainText().contains(QLatin1String("```"))) return;
            busy = true;
            colors->rehighlight();
            busy = false;
        });
        viewport()->setMouseTracking(true);
        connect(this, &QPlainTextEdit::textChanged, this, [this] { fit(); });
        fit();
    }
    std::function<void()> onSubmit;
    std::function<bool(QKeyEvent *)> onKey;
    std::function<void(const QStringList &)> onFiles;
    std::function<void(int)> onImage;      // an image tag was clicked: its number
    std::function<void(int)> onPasteClick; // a pasted-text tag was clicked: its number
    std::function<QString(const QString &)> expandPasteTags; // what the pasted-text tags in a copied selection stand for
    // A long text paste: normalized text (for display/compaction) and raw clipboard text.
    std::function<void(const QString &pasted, const QString &raw)> onPaste;

    // As tall as what is in it, up to twelve lines, with a little air once there is more than one.
    void fit() {
        qreal text = 0;
        int lines = 0;
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
            text += blockBoundingRect(block).height(); // lays the block out
            lines += qMax(1, block.layout()->lineCount());
        }
        const int line = fontMetrics().lineSpacing();
        const int high = qMax(line, qCeil(text)) + 10 + (lines > 1 ? 8 : 0);
        setFixedHeight(qMin(high, 12 * line + 18));
    }

protected:
    void keyPressEvent(QKeyEvent *e) override {
        if (onKey && onKey(e)) return;
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            // A real new line: Qt's own for Shift-Enter only breaks the one it is on, where no fence is seen.
            if (e->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)) insertPlainText(QStringLiteral("\n"));
            else if (onSubmit) onSubmit();
            ensureCursorVisible();
            return;
        }
        if ((e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) && removeTag(e->key() == Qt::Key_Backspace)) return;
        if (surround(e->text())) return;
        QPlainTextEdit::keyPressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        QPlainTextEdit::mouseMoveEvent(e);
        viewport()->setCursor(tagAt(e->position().toPoint()) ? Qt::PointingHandCursor : Qt::IBeamCursor);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        QPlainTextEdit::mouseReleaseEvent(e);
        if (e->button() != Qt::LeftButton || textCursor().hasSelection()) return;
        if (const TagHit hit = tagAt(e->position().toPoint())) {
            if (hit.kind == TagHit::Image && onImage) onImage(hit.number);
            else if (hit.kind == TagHit::Paste && onPasteClick) onPasteClick(hit.number);
        }
    }
    void resizeEvent(QResizeEvent *e) override {
        QPlainTextEdit::resizeEvent(e);
        fit();
    }
    // Copy and cut give what the tags stand for: a paste is its text, not "[Pasted text #1 +124 lines]".
    QMimeData *createMimeDataFromSelection() const override {
        QString text = textCursor().selectedText(); // Qt uses U+2029 and U+2028 for the line breaks
        text.replace(QChar(0x2029), QLatin1Char('\n'));
        text.replace(QChar(0x2028), QLatin1Char('\n'));
        if (expandPasteTags) text = expandPasteTags(text);
        auto *data = new QMimeData;
        data->setText(text);
        return data;
    }

    bool canInsertFromMimeData(const QMimeData *source) const override {
        return source->hasImage() || source->hasUrls() || QPlainTextEdit::canInsertFromMimeData(source);
    }
    void insertFromMimeData(const QMimeData *source) override {
        QStringList files;
        for (const QUrl &url : source->urls())
            if (url.isLocalFile()) files << url.toLocalFile();
        // Office apps copy text along with a picture of it.
        if (files.isEmpty() && source->hasImage() && !source->hasText()) {
            QTemporaryFile file(QDir::tempPath() + QStringLiteral("/coderterm-image-XXXXXX.png"));
            file.setAutoRemove(false);
            if (file.open() && qvariant_cast<QImage>(source->imageData()).save(&file, "PNG")) files << file.fileName();
        }
        if (!files.isEmpty() && onFiles) return onFiles(files);
        if (files.isEmpty() && source->hasText()) {
            const QString raw = source->text();
            QString pasted = raw;
            pasted.replace(QLatin1String("\r\n"), QLatin1String("\n"));
            for (const char16_t breaker : {u'\r', u'\u2028', u'\u2029'}) pasted.replace(QChar(breaker), QLatin1Char('\n'));
            pasted.replace(QChar(QChar::Nbsp), QLatin1Char(' '));
            const bool collapsed = pasted.size() >= 500 || pasted.count(QLatin1Char('\n')) >= 5;
            if (collapsed && onPaste) {
                onPaste(pasted, raw);
                return;
            }
        }
        QPlainTextEdit::insertFromMimeData(source);
    }

private:
    // A quote or a backtick typed over a selection goes around it, which stays selected: so that three
    // backticks can follow one another, and on several lines the third makes a block of them.
    bool surround(const QString &mark) {
        QTextCursor cursor = textCursor();
        if (!cursor.hasSelection() || (mark != QLatin1String("`") && mark != QLatin1String("\"") && mark != QLatin1String("'"))) return false;
        int from = cursor.selectionStart(), to = cursor.selectionEnd();
        const QString all = toPlainText();
        const bool block = mark == QLatin1String("`") && all.mid(from, to - from).contains(QLatin1Char('\n'))
                           && all.mid(qMax(0, from - 2), qMin(2, from)) == QLatin1String("``")
                           && all.mid(to, 2) == QLatin1String("``");
        QString before = mark, after = mark;
        cursor.beginEditBlock(); // one undo
        if (block) { // the fences stand on lines of their own
            from -= 2;
            to += 2;
            before = QStringLiteral("```\n");
            after = QStringLiteral("\n```");
            if (from > 0 && all[from - 1] != QLatin1Char('\n')) before.prepend(QLatin1Char('\n'));
            if (to < all.size() && all[to] != QLatin1Char('\n')) after.append(QLatin1Char('\n'));
            cursor.setPosition(to - 2);
            cursor.setPosition(to, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            to -= 2;
            cursor.setPosition(from);
            cursor.setPosition(from + 2, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            to -= 2;
        }
        cursor.setPosition(to); // the end first, so that the start stays where it was
        cursor.insertText(after);
        cursor.setPosition(from);
        cursor.insertText(before);
        cursor.endEditBlock();
        cursor.setPosition(from + int(before.size()));
        cursor.setPosition(to + int(before.size()), QTextCursor::KeepAnchor);
        setTextCursor(cursor);
        return true;
    }
    struct TagHit {
        enum Kind { None, Image, Paste } kind = None;
        int number = 0;
        explicit operator bool() const { return kind != None; }
    };
    // The tag drawn under this point, or none.
    TagHit tagAt(const QPoint &point) const {
        const QTextBlock block = cursorForPosition(point).block();
        const auto find = [&](const QRegularExpression &re, TagHit::Kind kind) -> TagHit {
            for (auto it = re.globalMatch(block.text()); it.hasNext();) {
                const auto match = it.next();
                QTextCursor edge(document());
                edge.setPosition(block.position() + int(match.capturedStart()));
                const QRect from = cursorRect(edge);
                edge.setPosition(block.position() + int(match.capturedEnd()));
                const QRect to = cursorRect(edge);
                if (from.top() == to.top() && QRect(from.topLeft(), to.bottomRight()).contains(point))
                    return {kind, match.captured(1).toInt()};
            }
            return {};
        };
        if (const TagHit hit = find(imageTag(), TagHit::Image)) return hit;
        return find(pasteTag(), TagHit::Paste);
    }

    // A tag goes as one, and so does the space that came with it.
    bool removeTag(bool back) {
        QTextCursor cursor = textCursor();
        if (cursor.hasSelection()) return false;
        const int at = cursor.positionInBlock();
        const QString line = cursor.block().text();
        for (const QRegularExpression *re : {&imageTag(), &pasteTag()}) {
            for (auto it = re->globalMatch(line); it.hasNext();) {
                const auto match = it.next();
                const int start = int(match.capturedStart()), end = int(match.capturedEnd());
                const int after = line.mid(end, 1) == QLatin1String(" ") ? end + 1 : end;
                if (back ? at <= start || at > after : at < start || at >= end) continue;
                cursor.setPosition(cursor.block().position() + start);
                cursor.setPosition(cursor.position() + after - start, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
                setTextCursor(cursor);
                return true;
            }
        }
        return false;
    }
};

namespace {

bool isImage(const QString &path) {
    static const QStringList suffixes{"png", "jpg", "jpeg", "gif", "webp", "bmp"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool isMedia(const QString &path) {
    static const QStringList suffixes{"mp4", "mov", "webm", "mkv", "avi", "m4v", "mp3", "wav", "m4a", "ogg", "flac", "aac", "pdf"};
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

namespace {

enum SessionRole { RunningRole = Qt::UserRole + 1, HeaderRole, CrossRole, OpenRole, CountRole, ExpandedRole, SpinRole, MarkRole };

// The same stroke as the dropdowns' arrow: points right when folded, down when open.
void drawChevron(QPainter *painter, const QPointF &center, bool open, const QColor &color) {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->translate(center);
    if (!open) painter->rotate(-90);
    painter->drawPolyline(QList<QPointF>{{-4, -2}, {0, 2}, {4, -2}});
    painter->restore();
}

// For buttons. Mid grey reads on the light theme and the dark one alike.
QIcon chevronIcon(bool open) {
    const QByteArray svg = open
        ? QByteArrayLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='#8b919c' stroke-width='1.7' stroke-linecap='round' stroke-linejoin='round'><path d='M3.5 5.75L8 10.25l4.5-4.5'/></svg>")
        : QByteArrayLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='#8b919c' stroke-width='1.7' stroke-linecap='round' stroke-linejoin='round'><path d='M5.75 3.5L10.25 8l-4.5 4.5'/></svg>");
    QSvgRenderer renderer(svg);
    QPixmap pixmap(32, 32);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(0, 0, 16, 16));
    painter.end();
    return QIcon(pixmap);
}

// Beside a session: an open hand when it needs an answer, a dot when it has finished.
const char *kHand = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='@COLOR@' stroke-width='2.2' "
                    "stroke-linecap='round' stroke-linejoin='round'><path d='M18 11V6a2 2 0 0 0-4 0v5'/><path d='M14 10V4a2 2 0 0 0-4 0v2'/>"
                    "<path d='M10 10.5V6a2 2 0 0 0-4 0v8'/><path d='M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.9-6-2.3l-3.6-3.6"
                    "a2 2 0 0 1 2.8-2.8L7 15'/></svg>";
const char *kDot = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><circle cx='8' cy='8' r='4.5' fill='@COLOR@'/></svg>";

// What is left of a timer, as a pie that empties: it sits at the right of the button it is running out on.
class Countdown : public QWidget {
public:
    Countdown(const QTimer *timer, QWidget *parent) : QWidget(parent), m_timer(timer) {
        setFixedSize(14, 14);
        setAttribute(Qt::WA_TransparentForMouseEvents); // a click on it is one on the button
    }

protected:
    void showEvent(QShowEvent *) override { m_tick = startTimer(100); }
    void hideEvent(QHideEvent *) override { killTimer(m_tick); }
    void timerEvent(QTimerEvent *) override { update(); }
    void paintEvent(QPaintEvent *) override {
        const double left = std::max(0, m_timer->remainingTime()) / double(std::max(1, m_timer->interval()));
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(127, 127, 127, 70));
        painter.drawEllipse(rect());
        painter.setBrush(QColor(59, 130, 246));
        painter.drawPie(rect(), 90 * 16, qRound(left * 360 * 16));
    }

private:
    const QTimer *m_timer;
    int m_tick = 0;
};

// A session row with its ×.
class SessionDelegate : public QStyledItemDelegate {
public:
    static constexpr int kCross = 24;
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return index.data(HeaderRole).toBool() ? QSize(size.width(), 42) : size;
    }

    // A section title rather than a row: a rule above, small capitals, and the count at the far end.
    void paintHeader(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const {
        const bool hover = option.state & QStyle::State_MouseOver;
        QColor color = option.palette.color(QPalette::Text), rule = color;
        color.setAlpha(hover ? 230 : 140);
        rule.setAlpha(30);
        const QRect r = option.rect;
        painter->save();
        painter->fillRect(QRect(r.left() + 4, r.top() + 8, r.width() - 8, 1), rule);
        const QRect line = r.adjusted(0, 12, 0, 0);
        drawChevron(painter, QPointF(line.left() + 10, line.center().y() + 1), index.data(ExpandedRole).toBool(), color);
        QFont font = option.font;
        font.setPixelSize(TextFont::scaled(11));
        font.setWeight(QFont::DemiBold);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        painter->setFont(font);
        painter->setPen(color);
        painter->drawText(line.adjusted(22, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                          index.data(Qt::DisplayRole).toString().toUpper());
        painter->drawText(line.adjusted(22, 0, -8, 0), Qt::AlignVCenter | Qt::AlignRight,
                          QString::number(index.data(CountRole).toInt()));
        painter->restore();
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        if (index.data(HeaderRole).toBool()) return paintHeader(painter, option, index);
        QStyleOptionViewItem o = option;
        initStyleOption(&o, index);
        const bool cross = index.data(CrossRole).toBool();
        // A spinner while it works; otherwise what it wants you to know.
        const QPixmap spinner = index.data(index.data(RunningRole).toBool() ? SpinRole : MarkRole).value<QPixmap>();
        QStyle *style = o.widget->style();
        if (cross || !spinner.isNull()) { // cut the title short of them
            const int room = style->subElementRect(QStyle::SE_ItemViewItemText, &o, o.widget).width()
                             - kCross * (int(cross) + int(!spinner.isNull()));
            o.text = o.fontMetrics.elidedText(o.text, Qt::ElideRight, room);
        }
        style->drawControl(QStyle::CE_ItemViewItem, &o, painter, o.widget);
        // At the end of the row, where the × goes, and left of it when the row has both.
        if (!spinner.isNull()) {
            const QSizeF size = spinner.deviceIndependentSize();
            const qreal right = o.rect.right() - (cross ? kCross : 0);
            painter->drawPixmap(QPointF(right - (kCross + size.width()) / 2, o.rect.center().y() - size.height() / 2), spinner);
        }
        if (!cross) return;
        QColor color = o.palette.color(QPalette::Text);
        color.setAlpha(130);
        painter->save();
        painter->setPen(color);
        painter->drawText(QRect(o.rect.right() - kCross, o.rect.top(), kCross, o.rect.height()), Qt::AlignCenter, QStringLiteral("×"));
        painter->restore();
    }
};

constexpr int AgentEnabledRole = Qt::UserRole + 1;

// An agent row in the Agent dropdown, with an On/Off toggle button on the right.
class AgentDelegate : public QStyledItemDelegate {
public:
    static constexpr int kButtonW = 36;
    static constexpr int kButtonH = 20;
    static constexpr int kButtonMargin = 8;
    static constexpr int kButtonSpace = kButtonW + kButtonMargin * 2;
    using QStyledItemDelegate::QStyledItemDelegate;

    static QRect toggleRect(const QRect &row) {
        return QRect(row.right() - kButtonW - kButtonMargin, row.center().y() - kButtonH / 2, kButtonW, kButtonH);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        QStyleOptionViewItem o = option;
        initStyleOption(&o, index);
        const bool hasToggle = !index.data(Qt::UserRole).toString().isEmpty();
        const bool on = !hasToggle || index.data(AgentEnabledRole).toBool();
        if (!on) {
            QColor muted = o.palette.color(QPalette::Text);
            muted.setAlpha(120);
            o.palette.setColor(QPalette::Text, muted);
        }
        QStyle *style = o.widget ? o.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &o, painter, o.widget);
        if (!hasToggle) return;

        const QRect btn = toggleRect(o.rect);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QColor fill = on ? QColor(QStringLiteral("#16a34a")) : QColor(128, 128, 128, 70);
        const QColor border = on ? QColor(QStringLiteral("#22c55e")) : QColor(148, 163, 184, 120);
        painter->setBrush(fill);
        painter->setPen(QPen(border, 1));
        painter->drawRoundedRect(btn, kButtonH / 2.0, kButtonH / 2.0);
        QFont f = o.font;
        f.setPixelSize(11);
        f.setWeight(QFont::DemiBold);
        painter->setFont(f);
        painter->setPen(on ? QColor(Qt::white) : o.palette.color(QPalette::Text));
        painter->drawText(btn, Qt::AlignCenter, on ? QStringLiteral("On") : QStringLiteral("Off"));
        painter->restore();
    }
};

} // namespace

namespace {

// The pull request's two lines, each part in the colour of what it says. The button's own text, the same
// words cut to fit, is what a screen reader hears.
// A line icon on a 20 by 20 grid, sharp on any screen.
static QPixmap lineIcon(const QByteArray &shape, const QByteArray &color, int side) {
    QSvgRenderer renderer(QByteArray("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20' fill='none' stroke='")
                          + color + "' stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'>" + shape + "</svg>");
    QPixmap pixmap(side * 3, side * 3);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter);
    painter.end();
    pixmap.setDevicePixelRatio(3);
    return pixmap;
}

static QPixmap microphone(const QByteArray &color, int side) {
    const QByteArray shape = color.isEmpty()
        ? "<g stroke='none'><rect x='6' y='6' width='8' height='8' rx='1.5' fill='#ffffff'/></g>"
        : "<rect x='7.5' y='2.5' width='5' height='9' rx='2.5'/><path d='M4.5 9.5a5.5 5.5 0 0 0 11 0M10 15v2.5M7.5 17.5h5'/>";
    return lineIcon(shape, color.isEmpty() ? QByteArray("#ffffff") : color, side);
}

// A changed file's row: its name, then its counts in their colours.
class FileToggle : public QPushButton {
public:
    FileToggle(const QIcon &icon, const QString &path, int ins, int del, QWidget *parent)
        : QPushButton(icon, QStringLiteral("%1    +%2 −%3").arg(path).arg(ins).arg(del), parent), m_path(path), m_ins(ins), m_del(del) {}

protected:
    void paintEvent(QPaintEvent *) override {
        QStylePainter painter(this);
        QStyleOptionButton option;
        initStyleOption(&option);
        const QColor text = option.palette.color(QPalette::ButtonText);
        option.text.clear();
        option.icon = QIcon();
        painter.drawControl(QStyle::CE_PushButton, option);
        const int side = iconSize().width();
        icon().paint(&painter, QRect(6, (height() - side) / 2, side, side));
        DiffCounts::paint(painter, rect().adjusted(6 + side + 6, 0, -6, 0), m_path, m_ins, m_del, text);
    }

private:
    QString m_path;
    int m_ins, m_del;
};

class PullRequestCard : public QPushButton {
public:
    PullRequestCard(const bool &dark, QWidget *parent) : QPushButton(parent), m_dark(dark) {
        refresh = new QToolButton(this);
        refresh->setObjectName(QStringLiteral("prRefresh"));
        refresh->setFixedSize(22, 22);
        refresh->setIconSize(QSize(14, 14));
        refresh->setIcon(QIcon(lineIcon(QByteArrayLiteral("<path d='M16 10a6 6 0 1 1-1.8-4.3M16 3v4h-4'/>"), QByteArrayLiteral("#8b919c"), 14)));
        refresh->setCursor(Qt::PointingHandCursor);
        refresh->setFocusPolicy(Qt::NoFocus);
        refresh->setToolTip(QStringLiteral("Read the pull request again"));
    }
    QToolButton *refresh = nullptr; // at the end of the title's line

protected:
    void resizeEvent(QResizeEvent *e) override {
        QPushButton::resizeEvent(e);
        const int high = fontMetrics().height();
        refresh->move(width() - refresh->width() - 7, (height() - 2 * high) / 2 - 1 + (high - refresh->height()) / 2);
    }
    void paintEvent(QPaintEvent *) override {
        QStylePainter painter(this);
        QStyleOptionButton frame;
        initStyleOption(&frame);
        frame.text.clear();
        painter.drawControl(QStyle::CE_PushButton, frame);

        const QColor green(m_dark ? "#4ade80" : "#15803d"), red(m_dark ? "#f87171" : "#dc2626"),
            amber(m_dark ? "#fbbf24" : "#b45309"), purple(m_dark ? "#c084fc" : "#7e22ce"),
            blue(m_dark ? "#93c5fd" : "#1d4ed8"), plain(m_dark ? "#9aa1ad" : "#5f6773");
        const QVariantMap pr = property("pr").toMap();
        const int left = 12, high = fontMetrics().height();
        int right = width() - 36, x = left, y = (height() - 2 * high) / 2 - 1;
        // Draws what fits, and says whether anything is left to draw after it.
        // A badge is the same colour, faint, in a rounded box behind the words.
        const auto put = [&](const QString &text, const QColor &colour, bool bold = false, bool badge = false) {
            const int pad = badge ? 7 : 0;
            if (x + 2 * pad >= right) return;
            QFont font = this->font();
            font.setBold(bold);
            const QFontMetrics metrics(font);
            const QString cut = metrics.elidedText(text, Qt::ElideRight, right - x - 2 * pad);
            if (badge) {
                QColor fill = colour;
                fill.setAlpha(m_dark ? 48 : 30);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(fill);
                painter.drawRoundedRect(QRectF(x, y, metrics.horizontalAdvance(cut) + 2 * pad, high), high / 2.0, high / 2.0);
            }
            painter.setFont(font);
            painter.setPen(colour);
            painter.drawText(QRect(x + pad, y, right - x - pad, high), Qt::AlignLeft | Qt::AlignVCenter, cut);
            x = cut == text ? x + metrics.horizontalAdvance(text) + 2 * pad : right;
        };
        put(pr.value("number").toString() + QStringLiteral("  "), blue, true);
        put(pr.value("title").toString().simplified(), blue, true);

        x = left;
        y += high + 3;
        right = width() - 12;
        static const QRegularExpression size(QStringLiteral("^(\\+\\d+) (−\\d+)$"));
        const QStringList parts = pr.value("line").toString().split(QStringLiteral("  ·  "), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            if (x > left) put(QStringLiteral("  ·  "), plain);
            if (const auto changed = size.match(part); changed.hasMatch()) {
                put(changed.captured(1) + QLatin1Char(' '), green);
                put(changed.captured(2), red);
                continue;
            }
            const bool state = part == "Open" || part == "Draft" || part == "Merged" || part == "Closed";
            const bool wrong = part == "Changes requested" || part.contains(" failed: ");
            put(part, part == "Open" || part == "Approved" || part == "checks passed" ? green
                    : part == "Closed" || wrong ? red
                    : part == "checks running" || part == "Review required" ? amber
                    : part == "Merged" ? purple : plain,
                false, state || wrong);
        }
        // Comments: a bubble with how many, then (robot | person) with each one's share. All of it or none.
        const QFontMetrics metrics(this->font());
        const int bots = pr.value("bots").toInt(), humans = pr.value("humans").toInt(), icon = 14;
        const int pad = 10, gap = 3, line = 11; // inside the pill, icon to number, and around the divider
        const QString dot = QStringLiteral("  ·  "), total = QString::number(bots + humans);
        const auto text = [&](const QString &t) { return metrics.horizontalAdvance(t); };
        const auto wide = [&](int n) { return n ? icon + gap + text(QString::number(n)) : 0; };
        const int pill = 2 * pad + icon + gap + text(total) + 5 + text(QStringLiteral("()")) + wide(bots) + wide(humans)
                         + (bots && humans ? line : 0);
        if ((!bots && !humans) || x + text(dot) + pill > right) return;
        put(dot, plain);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(plain.red(), plain.green(), plain.blue(), 38));
        painter.drawRoundedRect(QRectF(x, y - 2, pill, high + 4), (high + 4) / 2.0, (high + 4) / 2.0);
        painter.setFont(this->font());
        x += pad;
        const auto say = [&](const QString &t, const QColor &colour) {
            painter.setPen(colour);
            painter.drawText(QRect(x, y, text(t), high), Qt::AlignLeft | Qt::AlignVCenter, t);
            x += text(t);
        };
        const auto mark = [&](const char *shape, const QColor &colour) {
            painter.drawPixmap(x, y + (high - icon) / 2, lineIcon(shape, colour.name().toLatin1(), icon));
            x += icon + gap;
        };
        mark("<path d='M3 5.5A2.5 2.5 0 0 1 5.5 3h9A2.5 2.5 0 0 1 17 5.5v6a2.5 2.5 0 0 1-2.5 2.5H9l-4 3.5V14A2.5 2.5 0 0 1 3 11.5z'/>", blue);
        say(total, plain);
        x += 5;
        say(QStringLiteral("("), plain);
        if (bots) {
            mark("<rect x='3.5' y='7' width='13' height='10' rx='2.5'/><path d='M10 7V4M7.5 11v1.5M12.5 11v1.5M1.5 11v2M18.5 11v2'/>"
                 "<circle cx='10' cy='3' r='1'/>", plain);
            say(QString::number(bots), plain);
        }
        if (bots && humans) {
            painter.setPen(QPen(QColor(plain.red(), plain.green(), plain.blue(), 130), 1));
            painter.drawLine(QPointF(x + line / 2 + 0.5, y + 3), QPointF(x + line / 2 + 0.5, y + high - 3));
            x += line;
        }
        if (humans) {
            mark("<circle cx='10' cy='6.5' r='3.5'/><path d='M3.5 17.5c0-3.6 2.9-5.8 6.5-5.8s6.5 2.2 6.5 5.8'/>", plain);
            say(QString::number(humans), plain);
        }
        say(QStringLiteral(")"), plain);
    }

private:
    const bool &m_dark;
};

// A middle click anywhere in the chat scrolls the list under it until the next click or Esc. The click may
// land on a message or a row inside that list, so this watches for it from above them all.
class MiddleScroll : public QObject {
public:
    explicit MiddleScroll(QWidget *chat) : QObject(chat), m_chat(chat) { qApp->installEventFilter(this); }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        const QEvent::Type type = event->type();
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick && type != QEvent::MouseButtonRelease) return false;
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::MiddleButton) return false;
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget || (m_active && m_active->isActive())) return false; // the controller takes the click that ends it
        const bool release = type == QEvent::MouseButtonRelease;
        if (release && !m_pressed) return false;
        // The nearest one with something to scroll: a code block that all fits hands it to the conversation.
        QAbstractScrollArea *area = nullptr;
        for (QWidget *w = widget; w && w != m_chat && !area; w = w->parentWidget()) {
            auto *candidate = qobject_cast<QAbstractScrollArea *>(w);
            if (candidate && candidate->verticalScrollBar()->maximum() > candidate->verticalScrollBar()->minimum()) area = candidate;
        }
        if (!area || !m_chat->isAncestorOf(area)) {
            m_pressed = false;
            return false;
        }
        m_pressed = !release;
        if (release) {
            auto *controller = area->findChild<AutoscrollController *>(QString(), Qt::FindDirectChildrenOnly);
            if (!controller) controller = AutoscrollController::attachScrollArea(area);
            m_active = controller;
            controller->start(area->viewport()->mapFromGlobal(mouse->globalPosition().toPoint()));
        }
        return true;
    }

private:
    QWidget *m_chat;
    QPointer<AutoscrollController> m_active;
    bool m_pressed = false;
};

} // namespace

ChatView::ChatView(QLocalSocket *socket, bool dark, QWidget *parent) : QWidget(parent), m_socket(socket), m_dark(dark) {
    setObjectName(QStringLiteral("chat"));
    setMinimumWidth(320); // or the side columns would hold it wide, and they could never fold away
    setAttribute(Qt::WA_StyledBackground);
    new MiddleScroll(this);

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Sessions
    auto *sessionsColumn = new Sidebar(this);
    sessionsColumn->resize = [this](int asked) {
        m_sidebarWidth = qBound(Sidebar::kMin, asked, Sidebar::kMax);
        layoutForWidth();
    };
    sessionsColumn->done = [this] { emit sidebarResized(m_sidebarWidth); };
    m_sidebar = sessionsColumn;
    m_sidebar->setObjectName(QStringLiteral("sidebar"));
    m_sidebar->setAttribute(Qt::WA_StyledBackground);
    m_sidebar->setFixedWidth(Sidebar::kDefault);
    auto *side = new QVBoxLayout(m_sidebar);
    side->setContentsMargins(10, 10, 10, 10);
    side->setSpacing(8);
    auto *newButton = new QPushButton(QStringLiteral("New chat"), m_sidebar);
    newButton->setObjectName(QStringLiteral("newChat"));
    newButton->setCursor(Qt::PointingHandCursor);
    connect(newButton, &QPushButton::clicked, this, [this] { newSession(); focusInput(); });
    side->addWidget(newButton);
    m_search = new QLineEdit(m_sidebar);
    m_search->setObjectName(QStringLiteral("search"));
    m_search->setPlaceholderText(QStringLiteral("Search sessions"));
    m_search->setClearButtonEnabled(true);
    m_search->installEventFilter(this);
    connect(m_search, &QLineEdit::textChanged, this, [this] { showSessions(); });
    side->addWidget(m_search);
    m_sessions = new QListWidget(m_sidebar);
    m_sessions->setObjectName(QStringLiteral("sessions"));
    m_sessions->setTextElideMode(Qt::ElideRight);
    m_sessions->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sessions->setWordWrap(false);
    m_sessions->setItemDelegate(new SessionDelegate(m_sessions));
    m_sessions->viewport()->installEventFilter(this); // for the ×
    connect(m_sessions, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) { renameRow(item); });
    m_hold.setSingleShot(true);
    m_hold.setInterval(QApplication::doubleClickInterval());
    connect(&m_hold, &QTimer::timeout, this, [this] { showSessions(); });
    m_sessions->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_sessions, &QListWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const QListWidgetItem *item = m_sessions->itemAt(at);
        if (!item || item->data(HeaderRole).toBool()) return;
        const QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty() && id == m_newSession) return; // not yet a session the host knows
        const bool open = item->data(OpenRole).toBool();
        QMenu menu(this);
        if (m_state.value("rename").toBool()) {
            connect(menu.addAction(QStringLiteral("Rename")), &QAction::triggered, this, [this, id] {
                for (int i = 0; i < m_sessions->count(); ++i)
                    if (m_sessions->item(i)->data(Qt::UserRole).toString() == id) return renameRow(m_sessions->item(i));
            });
        }
        if (m_state.value("fork").toBool()) {
            connect(menu.addAction(QStringLiteral("Fork")), &QAction::triggered, this, [this, id] {
                send({{"type", "forkSession"}, {"id", id}});
            });
        }
        if (item->data(CrossRole).toBool()) { // as the row's ×: not while it is working
            connect(menu.addAction(open ? QStringLiteral("Close") : QStringLiteral("Remove from history")), &QAction::triggered,
                    this, [this, id, open, title = item->text()] { dismiss(id, title, open); });
        }
        if (menu.isEmpty()) return;
        menu.exec(m_sessions->viewport()->mapToGlobal(at));
    });
    connect(m_sessions, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (item->data(HeaderRole).toBool()) {
            if (!m_search->text().trimmed().isEmpty()) return; // a search shows the history anyway
            m_historyOpen = !m_historyOpen;
            // Rebuilding here would delete the item being clicked.
            QTimer::singleShot(0, this, [this] { showSessions(); });
            return;
        }
        const QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty() && id == m_newSession) return; // already the one shown
        openSession(id);
        m_hold.start(); // the answer can move this row out of the history before the second click
        if (!m_rename) focusInput(); // the second release of a double-click must not end the edit
    });
    side->addWidget(m_sessions, 1);
    m_undo = new QPushButton(QStringLiteral("Undo remove"), m_sidebar);
    m_undo->setObjectName(QStringLiteral("undoRemove"));
    m_undo->setCursor(Qt::PointingHandCursor);
    m_undo->hide();
    auto *atRight = new QHBoxLayout(m_undo);
    atRight->setContentsMargins(0, 0, 12, 0);
    atRight->addStretch();
    atRight->addWidget(new Countdown(&m_undoFor, m_undo));
    side->addWidget(m_undo);
    m_undoFor.setSingleShot(true);
    m_undoFor.setInterval(30000);
    connect(&m_undoFor, &QTimer::timeout, this, [this] { m_removed.clear(); m_undo->hide(); });
    connect(m_undo, &QPushButton::clicked, this, [this] {
        openSession(m_removed); // opening a removed session brings it back
        m_removed.clear();
        m_undo->hide();
        focusInput();
    });
    root->addWidget(m_sidebar);

    auto *main = new QWidget(this);
    m_main = main;
    auto *column = new QVBoxLayout(main);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    root->addWidget(main, 1);

    m_pane = new ChatPane([this](const QString &diff) { return diffHtml(diff, m_dark); }, this, m_layoutOptions);
    m_pane->hide();
    root->addWidget(m_pane);
    m_pane->resize = [this](int asked) {
        m_paneWidth = qMax(qMax(280, m_pane->tabsWidth()), qMin(asked, width() - 420)); // the conversation keeps its room
        layoutForWidth();
    };
    m_pane->done = [this] {
        if (m_paneWidth) emit paneResized(m_paneWidth);
    };
    m_talkTimer.setSingleShot(true);
    m_talkTimer.setInterval(0);
    connect(&m_talkTimer, &QTimer::timeout, this, &ChatView::showConversation);
    m_pane->openFile = [this](const QString &reference) { preview()->openReference(reference, codeDirectories()); };
    m_pane->conversation()->chosen = [this](int i) {
        const QWidget *row = i < m_exchanges.size() ? m_exchanges[i].row.data() : nullptr;
        if (!row) return;
        m_follow = false;
        m_scroll->verticalScrollBar()->setValue(row->y());
    };

    // Compact top session tab strip (shown when narrower than sidebarThresholdPx or when sidebar is hidden)
    m_sessionTabsBar = new QWidget(main);
    m_sessionTabsBar->setObjectName(QStringLiteral("sessionTabsBar"));
    m_sessionTabsBar->setAttribute(Qt::WA_StyledBackground);
    auto *tabStrip = new QHBoxLayout(m_sessionTabsBar);
    tabStrip->setContentsMargins(6, 4, 6, 0);
    tabStrip->setSpacing(4);
    m_sessionTabs = new QTabBar(m_sessionTabsBar);
    m_sessionTabs->setObjectName(QStringLiteral("sessionTabs"));
    m_sessionTabs->setDocumentMode(true);
    m_sessionTabs->setDrawBase(false);
    m_sessionTabs->setExpanding(false);
    m_sessionTabs->setUsesScrollButtons(true);
    m_sessionTabs->setElideMode(Qt::ElideRight);
    m_sessionTabs->setIconSize(QSize(14, 14));
    m_sessionTabs->installEventFilter(this);
    m_sessionTabs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_sessionTabs, &QTabBar::tabBarClicked, this, [this](int index) {
        if (index < 0) return;
        const QString id = m_sessionTabs->tabData(index).toString();
        if (!id.isEmpty() && id != m_newSession) openSession(id);
        m_hold.start();
        if (!m_rename) focusInput();
    });
    connect(m_sessionTabs, &QTabBar::customContextMenuRequested, this, [this](const QPoint &at) {
        const int idx = m_sessionTabs->tabAt(at);
        if (idx < 0 || idx >= m_tabRows.size()) return;
        const QJsonObject row = m_tabRows[idx].toObject();
        const QString id = row.value("id").toString();
        if (!id.isEmpty() && id == m_newSession) return; // not yet a session the host knows
        const QString title = row.value("title").toString();
        QMenu menu(this);
        MenuStyle::apply(&menu, m_dark);
        if (m_state.value("rename").toBool()) {
            connect(menu.addAction(QStringLiteral("Rename")), &QAction::triggered, this, [this, idx] { renameTab(idx); });
        }
        if (m_state.value("fork").toBool()) {
            connect(menu.addAction(QStringLiteral("Fork")), &QAction::triggered, this, [this, id] {
                send({{"type", "forkSession"}, {"id", id}});
            });
        }
        if (row.value("cross").toBool()) {
            connect(menu.addAction(QStringLiteral("Close")), &QAction::triggered, this, [this, id, title] { dismiss(id, title, true); });
        }
        if (menu.isEmpty()) return;
        menu.exec(m_sessionTabs->mapToGlobal(at));
    });
    tabStrip->addWidget(m_sessionTabs, 1);
    m_newTabButton = new QToolButton(m_sessionTabsBar);
    m_newTabButton->setObjectName(QStringLiteral("newSessionTab"));
    m_newTabButton->setAccessibleName(QStringLiteral("newSession"));
    m_newTabButton->setIcon(MenuStyle::makeIcon(MenuIcons::kAdd, m_dark, "#8b919c"));
    m_newTabButton->setIconSize(QSize(14, 14));
    m_newTabButton->setToolTip(QStringLiteral("New chat"));
    m_newTabButton->setCursor(Qt::PointingHandCursor);
    m_newTabButton->setFocusPolicy(Qt::NoFocus);
    connect(m_newTabButton, &QToolButton::clicked, this, [this] { newSession(); focusInput(); });
    tabStrip->addWidget(m_newTabButton);
    m_historyButton = new QToolButton(m_sessionTabsBar);
    m_historyButton->setObjectName(QStringLiteral("historyButton"));
    m_historyButton->setAccessibleName(QStringLiteral("history"));
    m_historyButton->setText(QStringLiteral("History"));
    m_historyButton->setToolTip(QStringLiteral("Past sessions"));
    m_historyButton->setCursor(Qt::PointingHandCursor);
    m_historyButton->setFocusPolicy(Qt::NoFocus);
    connect(m_historyButton, &QToolButton::clicked, this, [this] { showHistoryMenu(); });
    tabStrip->addWidget(m_historyButton);
    m_sessionTabsBar->hide();
    column->addWidget(m_sessionTabsBar);

    // Header
    auto *header = new QWidget(main);
    header->setObjectName(QStringLiteral("header"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto *rows = new QVBoxLayout(header);
    rows->setContentsMargins(10, 8, 10, 8);
    rows->setSpacing(6);
    auto *top = new QHBoxLayout();
    top->setSpacing(8);
    rows->addLayout(top);
    m_header = header;
    m_headerTop = top;
    m_headerRows = rows;
    header->installEventFilter(this);
    m_sidebarButton = new QToolButton(header);
    m_sidebarButton->setIcon(QIcon(lineIcon(QByteArrayLiteral("<path d='M3.5 5.5h13M3.5 10h13M3.5 14.5h13'/>"),
                                            QByteArrayLiteral("#8b919c"), 20)));
    m_sidebarButton->setIconSize(QSize(20, 20));
    m_sidebarButton->setToolTip(QStringLiteral("Sessions"));
    connect(m_sidebarButton, &QToolButton::clicked, this, [this] {
        if (width() < m_layoutOptions.sidebarThresholdPx) {
            showHistoryMenu();
            return;
        }
        m_wantSidebar = m_sidebarAsked = m_sidebar->isHidden();
        layoutForWidth();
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
    m_pr = new PullRequestCard(m_dark, header);
    m_pr->setObjectName(QStringLiteral("prCard"));
    connect(static_cast<PullRequestCard *>(m_pr)->refresh, &QToolButton::clicked, this, [this] { send({{"type", "refreshPr"}}); });
    m_pr->setCursor(Qt::PointingHandCursor);
    m_pr->setFocusPolicy(Qt::NoFocus);
    m_pr->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_pr->installEventFilter(this);
    m_pr->hide();
    connect(m_pr, &QPushButton::clicked, this, [this] {
        const QUrl url(m_prData.value("url").toString(), QUrl::StrictMode);
        if (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http")) QDesktopServices::openUrl(url);
    });
    top->addWidget(m_pr, 2);
    // Above them: the branch, and what is not committed yet.
    auto *repoRow = new QHBoxLayout();
    repoRow->setSpacing(8);
    m_branch = new QLabel(m_sidebar);
    m_branch->setObjectName(QStringLiteral("branch"));
    m_branch->setTextFormat(Qt::PlainText);
    m_branch->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_branch->installEventFilter(this);
    m_changes = new QLabel(m_sidebar);
    m_changes->setObjectName(QStringLiteral("uncommitted"));
    m_changes->setCursor(Qt::PointingHandCursor);
    m_changes->installEventFilter(this);
    repoRow->addWidget(m_branch, 1);
    repoRow->addWidget(m_changes);
    side->addLayout(repoRow);
    m_branch->hide();
    m_changes->hide();
    m_repoSoon = new QTimer(this); // states come in bursts
    m_repoSoon->setSingleShot(true);
    connect(m_repoSoon, &QTimer::timeout, this, [this] { readRepo(); });
    auto *repoNow = new QTimer(this); // and files are changed by others too
    connect(repoNow, &QTimer::timeout, this, [this] { if (isVisible() && m_sidebar->isVisible()) readRepo(); });
    repoNow->start(10000);
    auto *gitRow = new QHBoxLayout(); // at the foot of the sessions, which leaves the header its room
    gitRow->setSpacing(6);
    side->addLayout(gitRow);
    const auto gitButton = [this, gitRow](const QString &label, const char *id) {
        auto *button = new QPushButton(label, m_sidebar);
        button->setProperty("git", true);
        button->setObjectName(QStringLiteral("plain"));
        button->setAccessibleName(QLatin1String(id));
        button->setCursor(Qt::PointingHandCursor);
        button->hide(); // until the program says this is a repository
        gitRow->addWidget(button);
        return button;
    };
    m_pull = gitButton(QStringLiteral("Pull"), "pull");
    m_commit = gitButton(QStringLiteral("Commit"), "commit");
    m_push = gitButton(QStringLiteral("Push"), "push");
    connect(m_pull, &QPushButton::clicked, this, [this] { send({{"type", "git"}, {"action", "pull"}}); });
    connect(m_push, &QPushButton::clicked, this, [this] { send({{"type", "git"}, {"action", "push"}}); });
    connect(m_commit, &QPushButton::clicked, this,
            [this] { emit commitRequested(m_state.value("git").toObject().value("folder").toString()); });
    m_gitMenu = new QToolButton(header);
    m_gitMenu->setText(QStringLiteral("Git"));
    m_gitMenu->setAccessibleName(QStringLiteral("gitMenu"));
    m_gitMenu->hide();
    connect(m_gitMenu, &QToolButton::clicked, this, [this] {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        MenuStyle::apply(menu, m_dark);
        for (QPushButton *button : {m_pull, m_commit, m_push}) {
            QAction *action = menu->addAction(button->text(), button, &QPushButton::click);
            action->setEnabled(button->isEnabled());
        }
        menu->popup(m_gitMenu->mapToGlobal(QPoint(0, m_gitMenu->height())));
    });
    top->addWidget(m_gitMenu);
    m_settingsButton = new QToolButton(header);
    m_settingsButton->setIcon(MenuStyle::makeIcon(MenuIcons::kSettings, m_dark, "#8b919c"));
    m_settingsButton->setIconSize(QSize(16, 16));
    m_settingsButton->setToolTip(QStringLiteral("Settings"));
    m_settingsButton->setAccessibleName(QStringLiteral("settings"));
    connect(m_settingsButton, &QToolButton::clicked, this, [this] { showSettings(); });
    top->addWidget(m_settingsButton);
    m_paneButton = new QToolButton(header);
    m_paneButton->setIcon(QIcon(lineIcon(QByteArrayLiteral("<rect x='2' y='3' width='16' height='14' rx='3'/><path d='M12.5 3v14'/>"),
                                         QByteArrayLiteral("#8b919c"), 20)));
    m_paneButton->setIconSize(QSize(20, 20));
    m_paneButton->setToolTip(QStringLiteral("Changes, media and activity"));
    m_paneButton->setAccessibleName(QStringLiteral("pane"));
    connect(m_paneButton, &QToolButton::clicked, this, [this] {
        m_paneAsked = m_pane->isHidden();
        m_paneBeforeFile = m_paneAsked;
        if (*m_paneAsked) m_sidebarAsked = false; // the last one asked for gets the room
        layoutForWidth();
    });
    top->addWidget(m_paneButton);
    auto *leave = new QToolButton(header);
    leave->setObjectName(QStringLiteral("closeChat"));
    leave->setIcon(MenuStyle::makeIcon(MenuIcons::kClose, m_dark, "#8b919c"));
    leave->setIconSize(QSize(14, 14));
    leave->setToolTip(QStringLiteral("Close the chat and return to the terminal"));
    leave->setCursor(Qt::PointingHandCursor);
    connect(leave, &QToolButton::clicked, this, [this] { confirmClose(); });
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
    connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) { m_follow = value >= bar->maximum() - 24; placeToBottom(); });
    connect(bar, &QScrollBar::rangeChanged, this, [this, bar](int, int max) { if (m_follow) bar->setValue(max); placeToBottom(); });
    // Over the corner of the conversation while it is not at its end: one click goes there.
    m_toBottom = new QToolButton(m_scroll);
    m_toBottom->setObjectName(QStringLiteral("scrollToBottom"));
    m_toBottom->setIcon(MenuStyle::makeIcon(MenuIcons::kArrowDown, m_dark, "#8b919c"));
    m_toBottom->setIconSize(QSize(15, 15));
    m_toBottom->setToolTip(QStringLiteral("Scroll to the latest message"));
    m_toBottom->setCursor(Qt::PointingHandCursor);
    m_toBottom->setFixedSize(30, 30);
    m_toBottom->hide();
    connect(m_toBottom, &QToolButton::clicked, this, [this] {
        m_follow = true;
        m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
    });
    m_scroll->viewport()->installEventFilter(this);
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

    m_queued = new QVBoxLayout();
    m_queued->setSpacing(4);
    stack->addLayout(m_queued);

    m_statusBar = new QWidget(below);
    auto *status = new QHBoxLayout(m_statusBar);
    status->setContentsMargins(2, 0, 0, 0);
    m_status = new QLabel(m_statusBar);
    m_status->setObjectName(QStringLiteral("muted"));
    status->addWidget(m_status, 1);
    m_stop = new QPushButton(QStringLiteral("Stop"), m_statusBar);
    m_stop->setIcon(MenuStyle::makeIcon(MenuIcons::kStop, m_dark, "#8b919c"));
    m_stop->setIconSize(QSize(11, 11));
    m_stop->setObjectName(QStringLiteral("plain"));
    connect(m_stop, &QPushButton::clicked, this, [this] { send({{"type", "stop"}}); });
    status->addWidget(m_stop);
    m_statusBar->hide();
    stack->addWidget(m_statusBar);

    m_ask = new QFrame(below);
    m_ask->setObjectName(QStringLiteral("card"));
    auto *asking = new QVBoxLayout(m_ask);
    m_question = new QLabel(m_ask);
    m_question->setWordWrap(true);
    m_question->setTextFormat(Qt::PlainText);
    asking->addWidget(m_question);
    m_askDetail = new QTextEdit(m_ask);
    m_askDetail->setObjectName(QStringLiteral("askDetail"));
    m_askDetail->setReadOnly(true);
    // As tall as the command, then it scrolls: all of it can be read before saying yes.
    connect(m_askDetail->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF &size) {
        m_askDetail->setFixedHeight(qMin(120, qCeil(size.height()) + m_askDetail->height() - m_askDetail->viewport()->height()));
    });
    asking->addWidget(m_askDetail);
    auto *ask = new QHBoxLayout();
    ask->addStretch(1);
    asking->addLayout(ask);
    for (const bool yes : {false, true}) {
        auto *button = new QPushButton(m_ask);
        (yes ? m_askYes : m_askNo) = button;
        button->setObjectName(yes ? QStringLiteral("primary") : QStringLiteral("plain"));
        button->setAutoDefault(false);
        connect(button, &QPushButton::clicked, this, [this, yes] {
            m_ask->hide();
            updateStatusBar();
            QJsonObject reply{{"type", "answer"}, {"yes", yes}};
            if (!m_askId.isEmpty()) reply.insert("id", m_askId); // that request and no other
            send(reply);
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
    m_shellBadge = new QLabel(QStringLiteral("Shell · Enter to run · Esc to exit"), m_composer);
    m_shellBadge->setObjectName(QStringLiteral("shellBadge"));
    m_shellBadge->hide();
    composer->addWidget(m_shellBadge);
    m_voiceBadge = new QLabel(m_composer);
    m_voiceBadge->setObjectName(QStringLiteral("voiceBadge"));
    m_voiceBadge->hide();
    composer->addWidget(m_voiceBadge);
    m_input = new ChatInput(m_composer);
    m_input->setPlaceholderText(QStringLiteral("Ask anything… (! to run a shell command)"));
    m_input->installEventFilter(this);
    m_input->onSubmit = [this] { submit(); };
    m_input->onFiles = [this](const QStringList &files) { attach(files); };
    m_input->onImage = [this](int number) { previewImage(m_files.value(number - 1)); };
    m_input->onPaste = [this](const QString &pasted, const QString &raw) { addPaste(pasted, raw); };
    m_input->onPasteClick = [this](int number) { previewPaste(number); };
    m_input->expandPasteTags = [this](const QString &text) { return expandPastes(text, true); };
    m_input->onKey = [this](QKeyEvent *e) {
        if (!m_shellMode && e->text() == QLatin1String("!") && m_input->toPlainText().isEmpty()) {
            setShellMode(true);
            return false; // let '!' be inserted so Backspace naturally exits shell mode
        }
        // Ctrl+R records, as in the terminal; on a Mac that is Control, not Command.
#ifdef Q_OS_MACOS
        const Qt::KeyboardModifier control = Qt::MetaModifier;
#else
        const Qt::KeyboardModifier control = Qt::ControlModifier;
#endif
        if (e->key() == Qt::Key_R && e->modifiers() == control && !m_mic->isHidden()) {
            toggleVoice();
            return true;
        }
        if (e->key() == Qt::Key_Escape && (m_voice == "recording" || m_voice == "transcribing")) { // not the run
            cancelVoice();
            return true;
        }
        if (e->key() == Qt::Key_Escape) {
            if (m_shellMode) {
                const QString cur = m_input->toPlainText();
                if (cur.startsWith(QLatin1Char('!'))) m_input->setPlainText(cur.mid(1));
                setShellMode(false);
                return true;
            }
            if (!m_commands->isHidden()) m_commands->hide();
            else if (m_running) send({{"type", "stop"}});
            return true;
        }
        if (m_commands->isHidden()) {
            const bool noMod = !(e->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
            if (noMod && (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Right)
                && m_input->toPlainText().isEmpty() && !m_suggestion.isEmpty()
                && !m_running && !m_shellMode && m_voice == "idle") {
                m_input->setPlainText(m_suggestion);
                m_input->moveCursor(QTextCursor::End);
                return true;
            }
            return recall(e);
        }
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
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] {
        if (m_shellMode && !m_input->toPlainText().startsWith(QLatin1Char('!'))) setShellMode(false);
        showCommands();
    });
    connect(m_commands, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        m_input->setPlainText(item->text() + QLatin1Char(' '));
        m_input->moveCursor(QTextCursor::End);
        m_commands->hide();
        focusInput();
    });
    composer->addWidget(m_input);

    m_compactWait.setSingleShot(true);
    m_compactWait.setInterval(120000); // askagents gives up on its own sooner
    connect(&m_compactWait, &QTimer::timeout, this, [this] {
        if (m_compacting) finishOne({}, QStringLiteral("no answer in time"));
    });
    m_compactClock.setInterval(1000);
    connect(&m_compactClock, &QTimer::timeout, this, [this] { updateCompactionLabel(); });

    auto *tools = new QHBoxLayout();
    tools->setSpacing(4);
    auto *clip = new QToolButton(m_composer);
    clip->setObjectName(QStringLiteral("attach"));
    clip->setFixedSize(30, 30);
    clip->setIconSize(QSize(16, 16));
    clip->setIcon(QIcon(lineIcon(QByteArrayLiteral("<path d='M10 4v12M4 10h12'/>"), QByteArrayLiteral("#8b919c"), 16)));
    clip->setCursor(Qt::PointingHandCursor);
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
    m_agent->setItemDelegate(new AgentDelegate(m_agent));
    m_agent->setExtraPopupWidth(AgentDelegate::kButtonSpace);
    m_agent->view()->viewport()->installEventFilter(this);
    m_model = combo(QStringLiteral("model"), QStringLiteral("Model"));
    m_effort = combo(QStringLiteral("effort"), QStringLiteral("Effort"));
    for (const char *level : {"auto", "low", "medium", "high", "xhigh", "max"})
        m_effort->addItem(QStringLiteral("Effort: %1").arg(QLatin1String(level)),
                          qstrcmp(level, "auto") == 0 ? QString() : QString::fromLatin1(level));
    m_optionsButton = new QToolButton(m_composer);
    m_optionsButton->setObjectName(QStringLiteral("options"));
    m_optionsButton->setText(QStringLiteral("Options"));
    connect(m_optionsButton, &QToolButton::clicked, this, [this] { showOptions(); });
    tools->addWidget(m_optionsButton);
    tools->addStretch();
    // Shown when the program takes voice; it does the recording, and writes down what was said.
    m_mic = new QToolButton(m_composer);
    m_mic->setObjectName(QStringLiteral("mic"));
    m_mic->setCursor(Qt::PointingHandCursor);
    m_mic->setFocusPolicy(Qt::NoFocus);
    m_mic->setFixedSize(30, 30);
    m_mic->setIconSize(QSize(17, 17));
    m_mic->hide();
    m_voiceClock = new QTimer(this);
    m_voiceClock->setInterval(500);
    connect(m_voiceClock, &QTimer::timeout, this, [this] { voiceButton(); });
    m_ownedLiveVoice = new LiveVoice(this);
    m_liveVoice = m_ownedLiveVoice;
    connectLiveVoice();
    connect(m_mic, &QToolButton::clicked, this, [this] { toggleVoice(); focusInput(); });
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] { // wiped: what was spoken or pasted is gone
        if (m_input->document()->isEmpty()) {
            m_dictated = false;
            m_pastes.clear();
        }
    });
    tools->addWidget(m_mic);
    voiceButton();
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

    m_spin.setInterval(60);
    connect(&m_spin, &QTimer::timeout, this, [this] { spin(); });

    m_newWait.setSingleShot(true);
    m_newWait.setInterval(8000);
    connect(&m_newWait, &QTimer::timeout, this, [this] { giveUpNewSession(); });

    if (m_socket) {
        const auto read = [this] {
            while (m_socket && m_socket->canReadLine()) receive(QJsonDocument::fromJson(m_socket->readLine()).object());
        };
        connect(m_socket, &QLocalSocket::readyRead, this, read);
        connect(m_socket, &QLocalSocket::disconnected, this, [this] {
            cancelCompaction();
            cancelPendingVoice(false, false);
            if (m_liveDictation.usingLiveVoice) cancelVoice();
            else m_liveDictation = {};
            m_newWait.stop();
            m_newSession.clear();
            m_newAcknowledged = false;
            m_heldSends.clear();
            emit closed();
        });
    }
    setFocusProxy(m_input);
    restyle();
}

// A microphone in the given color, or with none the square that stops a recording.

void ChatView::send(const QJsonObject &message) {
    if (m_socket && m_socket->state() == QLocalSocket::ConnectedState) {
        m_socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        m_socket->flush();
    }
    emit sent(message);
}

void ChatView::setLiveVoice(LiveVoice *voice) {
    if (m_liveVoice == voice) return;
    if (m_liveVoice) disconnect(m_liveVoice, nullptr, this, nullptr);
    m_liveVoice = voice;
    connectLiveVoice();
}

void ChatView::setLiveVoiceActions(std::function<void()> onStart,
                                   std::function<void()> onStop,
                                   std::function<void()> onCancel,
                                   std::optional<bool> available) {
    m_liveVoiceStart = std::move(onStart);
    m_liveVoiceStop = std::move(onStop);
    m_liveVoiceCancel = std::move(onCancel);
    m_liveVoiceAvailable = available;
}

bool ChatView::liveVoiceAvailable() const {
    if (m_liveVoiceAvailable.has_value()) return *m_liveVoiceAvailable && m_liveVoice != nullptr;
    return m_liveVoice != nullptr && LiveVoice::isAvailable();
}

void ChatView::connectLiveVoice() {
    if (!m_liveVoice) return;
    connect(m_liveVoice, &LiveVoice::started, this, &ChatView::onLiveVoiceStarted);
    connect(m_liveVoice, &LiveVoice::partialText, this, &ChatView::onLiveVoicePartial);
    connect(m_liveVoice, &LiveVoice::finalText, this, &ChatView::onLiveVoiceFinal);
    connect(m_liveVoice, &LiveVoice::failed, this, &ChatView::onLiveVoiceFailed);
    connect(m_liveVoice, &LiveVoice::cancelled, this, &ChatView::onLiveVoiceCancelled);
}

void ChatView::startLiveVoice() {
    if (m_liveVoiceStart) m_liveVoiceStart();
    else if (m_liveVoice) m_liveVoice->start();
}

void ChatView::stopLiveVoice() {
    if (m_liveVoiceStop) m_liveVoiceStop();
    else if (m_liveVoice) m_liveVoice->stop();
}

void ChatView::cancelLiveVoice() {
    if (m_liveVoiceCancel) m_liveVoiceCancel();
    else if (m_liveVoice) m_liveVoice->cancel();
}

void ChatView::beginLiveDictation(bool usingLiveVoice) {
    const QString before = m_input->toPlainText();
    const int pos = qBound(0, m_input->textCursor().position(), int(before.size()));
    m_liveDictation = {};
    m_liveDictation.active = true;
    m_liveDictation.anchor = pos;
    m_liveDictation.length = 0;
    m_liveDictation.leadingSpace = (pos > 0 && !before.at(pos - 1).isSpace());
    m_liveDictation.usingLiveVoice = usingLiveVoice;
    m_liveDictation.dictatedBefore = m_dictated;
}

void ChatView::updateLiveDictation(const QString &text) {
    if (!m_liveDictation.active) return;
    const int docLen = int(m_input->toPlainText().size());
    const int start = qBound(0, m_liveDictation.anchor, docLen);
    const int end = qBound(start, start + m_liveDictation.length, docLen);
    const QString replacement = text.isEmpty()
        ? QString()
        : (m_liveDictation.leadingSpace ? QStringLiteral(" ") + text : text);
    QTextCursor c = m_input->textCursor();
    c.beginEditBlock();
    c.setPosition(start);
    c.setPosition(end, QTextCursor::KeepAnchor);
    c.insertText(replacement);
    c.endEditBlock();
    m_liveDictation.anchor = start;
    m_liveDictation.length = int(replacement.size());
    m_input->setTextCursor(c);
    if (!text.isEmpty()) m_dictated = true;
    m_input->viewport()->update();
}

void ChatView::removeLiveDictationSpan() {
    if (!m_liveDictation.active) return;
    const int docLen = int(m_input->toPlainText().size());
    const int start = qBound(0, m_liveDictation.anchor, docLen);
    const int end = qBound(start, start + m_liveDictation.length, docLen);
    if (end > start) {
        QTextCursor c = m_input->textCursor();
        c.beginEditBlock();
        c.setPosition(start);
        c.setPosition(end, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.endEditBlock();
        m_input->setTextCursor(c);
    }
    m_dictated = m_liveDictation.dictatedBefore && !m_input->document()->isEmpty();
    m_liveDictation.length = 0;
    m_input->viewport()->update();
}

void ChatView::cancelVoice() {
    if (m_liveDictation.usingLiveVoice) {
        removeLiveDictationSpan();
        m_liveDictation = {};
        m_voice = QStringLiteral("idle");
        m_voiceClock->stop();
        voiceButton();
        cancelLiveVoice();
        return;
    }
    if (m_pendingVoice.active) {
        cancelPendingVoice(true);
    } else {
        if (m_liveDictation.active) {
            removeLiveDictationSpan();
            m_liveDictation = {};
        }
        send({{"type", "voice"}, {"action", "cancel"}});
    }
}

void ChatView::showVoiceProblem(const QString &problem) {
    if (problem.isEmpty()) return;
    auto *box = new QMessageBox(this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName(QStringLiteral("voiceProblem"));
    box->setWindowTitle(QStringLiteral("Voice input"));
    box->setText(problem);
    box->open();
}

void ChatView::onLiveVoiceStarted() {
    if (!m_liveDictation.active) beginLiveDictation(true);
    else m_liveDictation.usingLiveVoice = true;
    const bool wasRecording = (m_voice == QLatin1String("recording"));
    m_voice = QStringLiteral("recording");
    if (!wasRecording) {
        m_voiceStarted = QDateTime::currentMSecsSinceEpoch();
        m_voiceClock->start();
    }
    voiceButton();
}

void ChatView::onLiveVoicePartial(const QString &text) {
    if (!m_liveDictation.active) beginLiveDictation(true);
    else m_liveDictation.usingLiveVoice = true;
    if (m_voice != QLatin1String("recording")) {
        m_voice = QStringLiteral("recording");
        m_voiceStarted = QDateTime::currentMSecsSinceEpoch();
        m_voiceClock->start();
        voiceButton();
    }
    updateLiveDictation(text);
}

void ChatView::onLiveVoiceFinal(const QString &text) {
    const bool shouldSubmit = m_liveDictation.submitOnFinal;
    if (!m_liveDictation.active && !text.isEmpty()) beginLiveDictation(true);
    if (m_liveDictation.active) updateLiveDictation(text);
    m_liveDictation = {};
    m_voice = QStringLiteral("idle");
    m_voiceClock->stop();
    voiceButton();
    if (shouldSubmit) submit();
}

void ChatView::onLiveVoiceFailed(const QString &error) {
    m_liveDictation = {};
    m_voice = QStringLiteral("idle");
    m_voiceClock->stop();
    voiceButton();
    showVoiceProblem(error);
}

void ChatView::onLiveVoiceCancelled() {
    if (m_liveDictation.active) removeLiveDictationSpan();
    m_liveDictation = {};
    m_voice = QStringLiteral("idle");
    m_voiceClock->stop();
    voiceButton();
}

void ChatView::toggleVoice() {
    if (m_voice == "idle") {
        if (liveVoiceAvailable()) {
            beginLiveDictation(true);
            m_voice = QStringLiteral("recording");
            m_voiceStarted = QDateTime::currentMSecsSinceEpoch();
            m_voiceClock->start();
            voiceButton();
            startLiveVoice();
        } else {
            send({{"type", "voice"}, {"action", "start"}});
        }
    } else if (m_voice == "recording") {
        if (m_liveDictation.usingLiveVoice) {
            m_voice = QStringLiteral("transcribing");
            m_voiceClock->stop();
            voiceButton();
            stopLiveVoice();
        } else {
            send({{"type", "voice"}, {"action", "stop"}});
        }
    }
}

void ChatView::showVoice(const QJsonObject &voice) {
    const QString before = std::exchange(m_voice, voice.value("status").toString());
    m_voicePercent = voice.value("percent").toInt();
    if (m_voice == "recording") {
        if (before != QLatin1String("recording")) {
            m_voiceStarted = QDateTime::currentMSecsSinceEpoch();
            m_voiceClock->start();
        }
    } else if (!m_pendingVoice.active) {
        m_voiceClock->stop();
    }
    const QString heard = voice.value("text").toString();
    const bool hasPartial = (m_voice == "recording") && voice.contains(QStringLiteral("partial"));
    if (m_pendingVoice.active) {
        if (!heard.isEmpty()) {
            finishPendingVoice(heard);
        } else if (m_voice == "idle") {
            cancelPendingVoice(true, false);
        }
    } else if (hasPartial) {
        const QString partial = voice.value(QStringLiteral("partial")).toString();
        if (!m_liveDictation.active) beginLiveDictation(false);
        updateLiveDictation(partial);
    } else if (!heard.isEmpty()) {
        if (m_liveDictation.active) {
            updateLiveDictation(heard);
            m_liveDictation = {};
        } else {
            // Where the cursor is, with a space from what is already there.
            const QString typed = m_input->toPlainText().left(m_input->textCursor().position());
            m_input->insertPlainText((typed.isEmpty() || typed.back().isSpace() ? QString() : QStringLiteral(" ")) + heard);
            m_dictated = true;
            m_input->viewport()->update();
        }
    } else if (m_voice == "idle") {
        m_liveDictation = {};
    }
    voiceButton();
    const QString problem = voice.value("problem").toString();
    if (problem.isEmpty() && !(voice.value("downloaded").toBool() && before == "downloading")) return;
    if (!problem.isEmpty() && !voice.value("download").toBool()) {
        showVoiceProblem(problem);
        return;
    }
    auto *box = new QMessageBox(this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName(QStringLiteral("voiceProblem"));
    box->setWindowTitle(QStringLiteral("Voice input"));
    if (problem.isEmpty()) {
        box->setText(QStringLiteral("The speech model is downloaded. Click the microphone and speak."));
    } else {
        box->setText(QStringLiteral("Voice input needs a speech model, about 148 MB. It is fetched once, and what you say "
                                    "never leaves this computer."));
        QPushButton *get = box->addButton(QStringLiteral("Download"), QMessageBox::AcceptRole);
        box->addButton(QStringLiteral("Not now"), QMessageBox::RejectRole);
        connect(box, &QMessageBox::finished, this, [this, box, get] {
            if (box->clickedButton() == get) send({{"type", "voice"}, {"action", "download"}});
        });
    }
    box->open();
}

void ChatView::voiceButton() {
    const bool recording = m_voice == "recording";
    m_mic->setIcon(QIcon(recording ? microphone(QByteArray(), 17) : microphone(QByteArrayLiteral("#8b919c"), 17)));
    m_mic->setEnabled(m_voice == "idle" || recording);
    m_mic->setProperty("recording", recording);
    m_mic->style()->unpolish(m_mic); // the style sheet looks at the property
    m_mic->style()->polish(m_mic);
    m_mic->setToolTip(recording ? QStringLiteral("Finish: the words go into the box") : QStringLiteral("Speak (Ctrl+R)"));
    QString badge;
    if (!m_pendingVoice.active) {
        if (recording) {
            const qint64 seconds = (QDateTime::currentMSecsSinceEpoch() - m_voiceStarted) / 1000;
            badge = QStringLiteral("● Listening… %1:%2  ·  Enter sends  ·  Esc cancels")
                        .arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
        } else if (m_voice == "transcribing") {
            badge = QStringLiteral("Transcribing…  ·  Enter sends  ·  Esc cancels");
        } else if (m_voice == "downloading") {
            badge = QStringLiteral("Downloading the speech model… %1%").arg(m_voicePercent);
        }
    } else if (m_pendingVoice.statusLabel) {
        const qint64 secs = (QDateTime::currentMSecsSinceEpoch() - m_pendingVoice.startedMs) / 1000;
        m_pendingVoice.statusLabel->setText(QStringLiteral("Transcribing… %1 s").arg(secs));
    }
    if (m_voiceBadge) {
        m_voiceBadge->setText(badge);
        m_voiceBadge->setProperty("recording", recording && !m_pendingVoice.active);
        m_voiceBadge->style()->unpolish(m_voiceBadge);
        m_voiceBadge->style()->polish(m_voiceBadge);
        m_voiceBadge->setVisible(!badge.isEmpty());
    }
    updatePlaceholder();
}

void ChatView::updatePlaceholder() {
    if (!m_input) return;
    QString hint = QStringLiteral("Ask anything… (! to run a shell command)");
    if (!m_pendingVoice.active && m_voice == "recording") {
        const qint64 seconds = (QDateTime::currentMSecsSinceEpoch() - m_voiceStarted) / 1000;
        hint = QStringLiteral("Listening… %1:%2  ·  Esc cancels")
                   .arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
    } else if (!m_pendingVoice.active && m_voice == "transcribing") {
        hint = QStringLiteral("Transcribing…");
    } else if (!m_pendingVoice.active && m_voice == "downloading") {
        hint = QStringLiteral("Downloading the speech model… %1%").arg(m_voicePercent);
    } else if (!m_suggestion.isEmpty() && !m_running && !m_shellMode) {
        hint = m_suggestion + QStringLiteral("  (Tab to accept)");
    }
    m_input->setPlaceholderText(hint);
    m_input->viewport()->update();
}

// Send was pressed while recording or transcribing: move the pending voice message straight into
// the chat as a transcribing bubble and clear the composer so the next message can be typed safely.
void ChatView::startPendingVoice() {
    const QString raw = m_input->toPlainText();
    const int cursor = m_input->textCursor().position();
    m_pendingVoice = {};
    m_pendingVoice.active = true;
    if (m_liveDictation.active) {
        const int docLen = int(raw.size());
        const int start = qBound(0, m_liveDictation.anchor, docLen);
        const int end = qBound(start, start + m_liveDictation.length, docLen);
        m_pendingVoice.prefix = raw.left(start);
        m_pendingVoice.suffix = raw.mid(end);
        m_liveDictation = {};
    } else {
        m_pendingVoice.prefix = raw.left(cursor);
        m_pendingVoice.suffix = raw.mid(cursor);
    }
    m_pendingVoice.files = m_files;
    m_pendingVoice.pastes = m_pastes;
    m_pendingVoice.startedMs = QDateTime::currentMSecsSinceEpoch();

    m_recall = -1;
    m_dictated = false;
    m_input->clear();
    m_commands->hide();
    m_files.clear();
    m_pastes.clear();
    m_follow = true;

    const QString preview = raw.trimmed();
    flushDelta();
    m_live = nullptr;
    m_steps = nullptr;
    QFrame *bubble = addUserBubble(preview, {}, true);
    m_pendingVoice.row = bubble ? bubble->parentWidget() : nullptr;
    m_pendingVoice.view = bubble ? static_cast<ChatText *>(bubble->findChild<QTextBrowser *>(QStringLiteral("user"))) : nullptr;
    m_pendingVoice.copyBtn = bubble ? bubble->findChild<QToolButton *>(QStringLiteral("copyUserMessage")) : nullptr;
    if (preview.isEmpty() && !m_exchanges.isEmpty() && m_exchanges.last().row == m_pendingVoice.row) {
        m_exchanges.last().message = QStringLiteral("Transcribing…");
    }

    if (bubble) {
        if (m_pendingVoice.copyBtn) m_pendingVoice.copyBtn->hide();
        if (preview.isEmpty() && m_pendingVoice.view) m_pendingVoice.view->hide();

        auto *statusRow = new QWidget(bubble);
        statusRow->setObjectName(QStringLiteral("voiceBubbleStatus"));
        auto *statusLayout = new QHBoxLayout(statusRow);
        statusLayout->setContentsMargins(0, preview.isEmpty() ? 0 : 4, 0, 0);
        statusLayout->setSpacing(8);
        auto *statusLabel = new QLabel(QStringLiteral("Transcribing… 0 s"), statusRow);
        statusLabel->setObjectName(QStringLiteral("voiceBubbleLabel"));
        statusLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;")
                                       .arg(m_dark ? QStringLiteral("#bfd7ff") : QStringLiteral("#1e3a5f")));
        statusLayout->addWidget(statusLabel);
        statusLayout->addStretch();

        const QString btnStyle = m_dark
            ? QStringLiteral(
                "QPushButton { color: #e8f0ff; background: rgba(255,255,255,0.12); border: 1px solid rgba(255,255,255,0.22); "
                "border-radius: 4px; padding: 2px 8px; font-size: 11px; }"
                "QPushButton:hover { background: rgba(255,255,255,0.22); }")
            : QStringLiteral(
                "QPushButton { color: #1e3a5f; background: rgba(0,0,0,0.06); border: 1px solid rgba(0,0,0,0.16); "
                "border-radius: 4px; padding: 2px 8px; font-size: 11px; }"
                "QPushButton:hover { background: rgba(0,0,0,0.12); }");

        auto *cancelBtn = new QPushButton(QStringLiteral("Cancel"), statusRow);
        cancelBtn->setObjectName(QStringLiteral("cancelVoice"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
        cancelBtn->setStyleSheet(btnStyle);
        connect(cancelBtn, &QPushButton::clicked, this, [this] { cancelPendingVoice(true); });
        statusLayout->addWidget(cancelBtn);

        if (auto *outer = qobject_cast<QVBoxLayout *>(bubble->layout())) {
            if (preview.isEmpty() && outer->count() > 0) {
                if (auto *inner = qobject_cast<QHBoxLayout *>(outer->itemAt(0)->layout())) {
                    inner->addWidget(statusRow, 1, Qt::AlignVCenter);
                } else {
                    outer->addWidget(statusRow);
                }
            } else {
                outer->addWidget(statusRow);
            }
        }
        statusRow->show();
        m_pendingVoice.statusRow = statusRow;
        m_pendingVoice.statusLabel = statusLabel;
    }

    m_voiceClock->start();
    voiceButton();
    if (m_voice == "recording") send({{"type", "voice"}, {"action", "stop"}});
}

void ChatView::finishPendingVoice(const QString &heard) {
    if (!m_pendingVoice.active) return;
    PendingVoice done = std::exchange(m_pendingVoice, {});
    if (m_voice != "recording") m_voiceClock->stop();
    if (done.statusRow) {
        done.statusRow->hide();
        done.statusRow->deleteLater();
    }

    const QString sep = (done.prefix.isEmpty() || done.prefix.back().isSpace()) ? QString() : QStringLiteral(" ");
    const QString afterSep = (done.suffix.isEmpty() || done.suffix.front().isSpace()) ? QString() : QStringLiteral(" ");
    const QString combined = (done.prefix + sep + heard + afterSep + done.suffix).trimmed();

    QStringList images;
    QString text;
    qsizetype pos = 0;
    for (auto it = imageTag().globalMatch(combined); it.hasNext();) {
        const auto match = it.next();
        const QString file = done.files.value(match.captured(1).toInt() - 1);
        if (file.isEmpty()) continue;
        if (!images.contains(file)) images << file;
        text += combined.mid(pos, match.capturedStart() - pos) + QStringLiteral("[Image #%1]").arg(images.indexOf(file) + 1);
        pos = match.capturedEnd();
    }
    text += combined.mid(pos);

    QString finalText;
    qsizetype ppos = 0;
    for (auto it = pasteTag().globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        const int idx = match.captured(1).toInt() - 1;
        if (idx < 0 || idx >= done.pastes.size()) continue;
        finalText += text.mid(ppos, match.capturedStart() - ppos) + done.pastes.at(idx).sent;
        ppos = match.capturedEnd();
    }
    finalText += text.mid(ppos);

    if (finalText.startsWith(QLatin1Char('/'))) {
        if (done.row) {
            for (int i = m_exchanges.size() - 1; i >= 0; --i) {
                if (m_exchanges[i].row == done.row) {
                    m_exchanges.removeAt(i);
                    break;
                }
            }
            done.row->hide();
            done.row->deleteLater();
        }
    } else if (done.view) {
        done.view->pictures = images;
        done.view->show(finalText, false);
        done.view->setVisible(true);
        done.view->hug();
        if (done.copyBtn) {
            done.copyBtn->setProperty("copyText", finalText);
            done.copyBtn->show();
        }
        for (int i = m_exchanges.size() - 1; i >= 0; --i) {
            if (m_exchanges[i].row == done.row) {
                m_exchanges[i].message = finalText;
                break;
            }
        }
        m_talkTimer.start();
    } else {
        addUserBubble(finalText, images, true);
    }

    remember(finalText);
    QJsonObject message{{"type", "send"}, {"text", finalText}, {"images", QJsonArray::fromStringList(images)}};
    message.insert("voice", true);

    const bool connected = m_socket && m_socket->state() == QLocalSocket::ConnectedState;
    if (connected && !finalText.startsWith(QLatin1Char('/'))) {
        m_pendingUsers.append({finalText, images, true});
    }
    if (!connected) {
        auto *note = new QLabel(QStringLiteral("Not sent: the chat is not connected to the agent."));
        note->setObjectName(QStringLiteral("notSent"));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setAlignment(Qt::AlignRight);
        append(note);
        m_talkTimer.start();
    }
    if (connected && !m_newSession.isEmpty() && !m_newAcknowledged) m_heldSends << message;
    else send(message);
}

void ChatView::cancelPendingVoice(bool restoreDraft, bool notifyHost) {
    if (!m_pendingVoice.active) return;
    PendingVoice cancelled = std::exchange(m_pendingVoice, {});
    if (m_voice != "recording") m_voiceClock->stop();
    if (cancelled.row) {
        for (int i = m_exchanges.size() - 1; i >= 0; --i) {
            if (m_exchanges[i].row == cancelled.row) {
                m_exchanges.removeAt(i);
                break;
            }
        }
        cancelled.row->hide();
        cancelled.row->deleteLater();
        m_talkTimer.start();
    }
    if (notifyHost && (m_voice == "recording" || m_voice == "transcribing")) {
        send({{"type", "voice"}, {"action", "cancel"}});
    }
    const QString draftText = cancelled.prefix + cancelled.suffix;
    if (restoreDraft && !draftText.isEmpty() && m_input->toPlainText().trimmed().isEmpty()) {
        m_input->setPlainText(draftText);
        m_pastes = cancelled.pastes;
        m_files = cancelled.files;
        QTextCursor c = m_input->textCursor();
        c.setPosition(qMin<int>(cancelled.prefix.size(), draftText.size()));
        m_input->setTextCursor(c);
        focusInput();
    }
    voiceButton();
}

// Up and Down go through what you have sent, as in the terminal: from the first and last lines of the box, so
// that in a longer message they still move the cursor. What was being written comes back below the newest.
bool ChatView::recall(const QKeyEvent *e) {
    const bool up = e->key() == Qt::Key_Up;
    if ((!up && e->key() != Qt::Key_Down)
        || (e->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
        return false;
    QTextCursor cursor = m_input->textCursor();
    if (cursor.hasSelection() || cursor.movePosition(up ? QTextCursor::Up : QTextCursor::Down)) return false;
    // A recalled message that has been changed is a new one.
    if (m_input->toPlainText() != m_recalled) m_recall = -1;
    if (!up && m_recall < 0) return false;

    const int back = qMin(m_recall + (up ? 1 : -1), int(m_sent.size()) - 1); // 0 is the newest
    if (up && back <= m_recall) return false; // nothing older
    if (m_recall < 0) m_draft = m_input->toPlainText();
    m_recall = back;
    m_recalled = back < 0 ? m_draft : m_sent[m_sent.size() - 1 - back];
    m_dictated = false; // what was said before is no longer what is in the box
    m_input->setPlainText(m_recalled);
    m_input->moveCursor(QTextCursor::End);
    m_commands->hide(); // a recalled /command must not take the arrows
    return true;
}

void ChatView::remember(QString text) {
    text = text.remove(imageTag()).trimmed(); // its pictures do not come back with it
    // It is heard of twice, when sent and when the session shows it, and others may have been queued between.
    if (!text.isEmpty() && !m_sent.mid(qMax<qsizetype>(0, m_sent.size() - 10)).contains(text)) m_sent << text;
}

void ChatView::submit() {
    if ((m_voice == "recording" || m_voice == "transcribing") && !m_pendingVoice.active) {
        if (m_liveDictation.usingLiveVoice) {
            m_liveDictation.submitOnFinal = true;
            if (m_voice == "recording") {
                m_voice = QStringLiteral("transcribing");
                m_voiceClock->stop();
                voiceButton();
                stopLiveVoice();
            }
            return;
        }
        startPendingVoice();
        return;
    }
    if (m_compacting) return; // the send already waits for the compactor
    const QString typed = m_input->toPlainText().trimmed();
    if (typed.isEmpty()) return;
    if (m_shellMode && typed.startsWith(QLatin1Char('!'))) {
        const QString expanded = expandPastes(typed);
        const QString cmd = expanded.mid(1).trimmed();
        remember(expanded);
        m_recall = -1;
        m_input->clear();
        m_pastes.clear();
        setShellMode(false);
        if (!cmd.isEmpty()) runShell(cmd);
        return;
    }
    // Only the pictures still named go, so that "[Image #2]" is the second one sent.
    QStringList images;
    QString text;
    qsizetype done = 0;
    for (auto it = imageTag().globalMatch(typed); it.hasNext();) {
        const auto match = it.next();
        const QString file = m_files.value(match.captured(1).toInt() - 1);
        if (file.isEmpty()) continue; // typed by hand
        if (!images.contains(file)) images << file;
        text += typed.mid(done, match.capturedStart() - done) + QStringLiteral("[Image #%1]").arg(images.indexOf(file) + 1);
        done = match.capturedEnd();
    }
    text += typed.mid(done);
    const bool dictated = m_dictated;
    const bool connected = m_socket && m_socket->state() == QLocalSocket::ConnectedState;
    // A long paste that is to be compacted shows immediately on the blue sent bubble, compacts first, then sends.
    if (m_autoCompactPaste && connected && !m_state.value("compactModels").toArray().isEmpty() && !text.startsWith(QLatin1Char('/'))) {
        const QList<int> todo = pastesToCompact();
        if (!todo.isEmpty()) return startCompaction(text, images, dictated, todo);
    }
    text = expandPastes(text);
    QJsonObject message{{"type", "send"}, {"text", text}, {"images", QJsonArray::fromStringList(images)}};
    if (dictated) message.insert("voice", true); // the agent is told that words may be misheard
    remember(text);
    m_recall = -1;
    m_dictated = false;
    m_input->clear();
    m_commands->hide();
    m_files.clear();
    m_pastes.clear();
    m_follow = true;
    // Shown at once when idle; while running, the host queues it in the queue pill until dequeued.
    if (!text.startsWith(QLatin1Char('/')) && !m_running) {
        flushDelta(); // what the agent says next goes below this
        m_live = nullptr;
        m_steps = nullptr;
        addUserBubble(text, images, dictated);
        // Not queued when it cannot go: no echo will come for it, so it would only be a stale entry.
        if (connected) m_pendingUsers.append({text, images, dictated});
    }
    if (!connected) { // send() drops it without a word, so say so in the chat
        auto *note = new QLabel(QStringLiteral("Not sent: the chat is not connected to the agent."));
        note->setObjectName(QStringLiteral("notSent"));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setAlignment(Qt::AlignRight);
        append(note);
        m_talkTimer.start();
    }
    // Hold only while the host has not yet acknowledged the New chat request; once it switches to
    // the blank new session (session == "") or names a session, sends go out immediately.
    if (connected && !m_newSession.isEmpty() && !m_newAcknowledged) m_heldSends << message;
    else send(message);
}

void ChatView::setShellMode(bool on) {
    if (m_shellMode == on) return;
    m_shellMode = on;
    m_shellBadge->setVisible(on);
    m_composer->setProperty("shell", on);
    m_send->setProperty("shell", on);
    m_send->setText(on ? QStringLiteral("Run  ↵") : QStringLiteral("Send  ↵"));
    m_composer->style()->unpolish(m_composer);
    m_composer->style()->polish(m_composer);
    m_input->style()->unpolish(m_input);
    m_input->style()->polish(m_input);
    m_send->style()->unpolish(m_send);
    m_send->style()->polish(m_send);
}

void ChatView::runShell(const QString &command) {
    QString cwd = m_state.value("directory").toString();
    if (cwd.isEmpty()) cwd = m_directory;

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("shellCard"));
    auto *lay = new QVBoxLayout(card);
    lay->setContentsMargins(10, 8, 10, 8);
    lay->setSpacing(6);

    auto *header = new QHBoxLayout();
    header->setSpacing(6);
    auto *cmdLabel = new QLabel(QStringLiteral("$ ") + command, card);
    cmdLabel->setObjectName(QStringLiteral("shellCmd"));
    cmdLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cmdLabel->setWordWrap(true);
    if (!cwd.isEmpty()) cmdLabel->setToolTip(QStringLiteral("%1\n(in %2)").arg(command, cwd));
    header->addWidget(cmdLabel, 1);

    auto *status = new QLabel(QStringLiteral("Running…"), card);
    status->setObjectName(QStringLiteral("shellStatus"));
    header->addWidget(status);

    auto *stopBtn = new QToolButton(card);
    stopBtn->setObjectName(QStringLiteral("copyCode"));
    stopBtn->setText(QStringLiteral("Stop"));
    stopBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(stopBtn);

    auto *copyBtn = new QToolButton(card);
    copyBtn->setObjectName(QStringLiteral("copyCode"));
    copyBtn->setText(QStringLiteral("Copy"));
    copyBtn->setCursor(Qt::PointingHandCursor);
    copyBtn->hide();
    header->addWidget(copyBtn);

    auto *askBtn = new QToolButton(card);
    askBtn->setObjectName(QStringLiteral("copyCode"));
    askBtn->setText(QStringLiteral("Ask AI"));
    askBtn->setToolTip(QStringLiteral("Insert this command and its output into the chat box"));
    askBtn->setCursor(Qt::PointingHandCursor);
    askBtn->hide();
    header->addWidget(askBtn);

    lay->addLayout(header);

    auto *out = new QPlainTextEdit(card);
    out->setObjectName(QStringLiteral("shellOutput"));
    out->setReadOnly(true);
    out->setLineWrapMode(QPlainTextEdit::NoWrap);
    out->hide();
    lay->addWidget(out);

    append(card);
    m_follow = true;
    QTimer::singleShot(0, this, [this] {
        if (m_follow && m_scroll) m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
    });

    auto *proc = new QProcess(card);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    if (!cwd.isEmpty() && QDir(cwd).exists()) proc->setWorkingDirectory(cwd);

    auto started = std::make_shared<qint64>(QDateTime::currentMSecsSinceEpoch());
    auto exitCodeRef = std::make_shared<int>(0);

    auto fitOutput = [out] {
        const int lines = qBound(1, out->document()->blockCount(), 14);
        const int lineH = out->fontMetrics().lineSpacing();
        out->setFixedHeight(qMin(220, lines * lineH + 14));
    };

    connect(stopBtn, &QToolButton::clicked, proc, [proc] {
        if (proc->state() == QProcess::NotRunning) return;
        proc->terminate();
        QTimer::singleShot(1500, proc, [proc] {
            if (proc->state() != QProcess::NotRunning) proc->kill();
        });
    });

    connect(copyBtn, &QToolButton::clicked, card, [this, command, out] {
        if (auto *cb = QGuiApplication::clipboard()) {
            const QString text = out->toPlainText();
            cb->setText(text.isEmpty() ? command : text);
            Toast::show(this, text.isEmpty() ? QStringLiteral("Command copied") : QStringLiteral("Output copied"), m_dark);
        }
    });

    connect(askBtn, &QToolButton::clicked, this, [this, command, out, exitCodeRef] {
        setShellMode(false);
        const QString trimmed = out->toPlainText().trimmed();
        QString snippet = QStringLiteral("I ran `$ %1` (exit %2)").arg(command).arg(*exitCodeRef);
        if (!trimmed.isEmpty()) {
            const QString clipped = trimmed.size() > 6000
                ? (trimmed.left(6000) + QStringLiteral("\n… (truncated)"))
                : trimmed;
            snippet += QStringLiteral(":\n```\n%1\n```\n").arg(clipped);
        } else {
            snippet += QStringLiteral(" (no output).\n");
        }
        m_input->setPlainText(snippet);
        m_input->moveCursor(QTextCursor::End);
        focusInput();
    });

    connect(proc, &QProcess::readyReadStandardOutput, card, [this, proc, out, fitOutput] {
        const QString chunk = QString::fromUtf8(proc->readAllStandardOutput());
        if (chunk.isEmpty()) return;
        out->show();
        out->moveCursor(QTextCursor::End);
        out->insertPlainText(chunk);
        out->verticalScrollBar()->setValue(out->verticalScrollBar()->maximum());
        fitOutput();
        if (m_follow && m_scroll) m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
    });

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), card,
            [proc, out, status, stopBtn, copyBtn, askBtn, started, exitCodeRef, fitOutput](int code, QProcess::ExitStatus st) {
        const QString tail = QString::fromUtf8(proc->readAllStandardOutput());
        if (!tail.isEmpty()) {
            out->show();
            out->moveCursor(QTextCursor::End);
            out->insertPlainText(tail);
            fitOutput();
        }
        const int finalCode = (st == QProcess::NormalExit) ? code : -1;
        *exitCodeRef = finalCode;
        const qint64 ms = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - *started);
        const QString dur = ms < 1000 ? QStringLiteral("%1ms").arg(ms)
                                      : QStringLiteral("%1s").arg(QString::number(ms / 1000.0, 'f', 1));
        status->setText(QStringLiteral("exit %1 · %2").arg(finalCode).arg(dur));
        status->setProperty("ok", finalCode == 0);
        status->style()->unpolish(status);
        status->style()->polish(status);
        stopBtn->hide();
        copyBtn->show();
        askBtn->show();
        proc->deleteLater();
    });

    connect(proc, &QProcess::errorOccurred, card,
            [proc, out, status, stopBtn, copyBtn, askBtn, exitCodeRef, fitOutput](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        *exitCodeRef = -1;
        out->show();
        out->setPlainText(QStringLiteral("Failed to start shell: %1").arg(proc->errorString()));
        fitOutput();
        status->setText(QStringLiteral("failed"));
        status->setProperty("ok", false);
        status->style()->unpolish(status);
        status->style()->polish(status);
        stopBtn->hide();
        copyBtn->show();
        askBtn->show();
        proc->deleteLater();
    });

#ifdef Q_OS_WIN
    proc->start(QStringLiteral("cmd.exe"), {QStringLiteral("/C"), command});
#else
    QString shell = qEnvironmentVariable("SHELL");
    if (shell.isEmpty()) shell = QStringLiteral("/bin/sh");
    proc->start(shell, {QStringLiteral("-lc"), command});
#endif
}

void ChatView::receive(const QJsonObject &message) {
    const QString type = message.value("type").toString();
    if (type == QLatin1String("state")) {
        showState(message);
    } else if (type == QLatin1String("compacted")) {
        showCompacted(message);
    } else if (type == QLatin1String("side")) {
        m_pane->show(message);
        layoutForWidth();
    } else if (type == QLatin1String("reset")) {
        clearTranscript();
        // Drawing hundreds of messages takes about a second, so a long session opens on its newest.
        const QJsonArray items = message.value("items").toArray();
        for (const QJsonValue &v : items) // all of them, drawn or not
            if (v.toObject().value("kind").toString() == QLatin1String("user")) remember(asTyped(v.toObject().value("body").toString()));
        constexpr qsizetype kShown = 60;
        qsizetype from = qMax<qsizetype>(0, items.size() - kShown);
        // From something you asked, so that no reply starts halfway.
        for (qsizetype i = from; i > 0 && i > from - kShown; --i)
            if (items[i].toObject().value("kind").toString() == QLatin1String("user")) {
                from = i;
                break;
            }
        for (qsizetype i = 0; i < from; ++i) m_earlier << items[i].toObject();
        m_items->setEnabled(false); // one layout for all of them, not one each
        if (from) {
            m_earlierButton = new QPushButton(QStringLiteral("Show %1 earlier messages").arg(from));
            m_earlierButton->setObjectName(QStringLiteral("earlier"));
            m_earlierButton->setCursor(Qt::PointingHandCursor);
            m_earlierButton->setFocusPolicy(Qt::NoFocus);
            connect(m_earlierButton, &QPushButton::clicked, this, &ChatView::showEarlier);
            append(m_earlierButton);
        }
        for (qsizetype i = from; i < items.size(); ++i) addItem(items[i].toObject());
        m_items->setEnabled(true);
        m_items->activate();
        m_follow = true;
    } else if (type == QLatin1String("item")) {
        const QJsonObject item = message.value("item").toObject();
        const QString kind = item.value("kind").toString();
        if (kind == QLatin1String("user")) {
            QStringList pictures;
            const QString shown = asTyped(item.value("body").toString(), &pictures);
            remember(shown);
            // Already shown when it was sent, so its echo is dropped. Any queued entry will do, not only the first.
            for (qsizetype i = 0; i < m_pendingUsers.size(); ++i) {
                if (m_pendingUsers[i].text.trimmed() == shown.trimmed() && m_pendingUsers[i].pictures == pictures) {
                    m_pendingUsers.removeAt(i);
                    return;
                }
            }
        } else if ((kind == QLatin1String("assistant") || kind == QLatin1String("error")) && !item.value("aside").toBool()) {
            m_pendingUsers.clear();
        }
        addItem(item);
    } else if (type == QLatin1String("delta")) {
        m_pendingUsers.clear();
        addDelta(message.value("text").toString());
    } else if (type == QLatin1String("ask")) {
        const QString question = message.value("question").toString(), detail = message.value("detail").toString();
        if (question.isEmpty()) { // taken away
            m_ask->hide();
            updateStatusBar();
            return;
        }
        m_askId = message.value("id").toString();
        m_question->setText(question);
        m_askDetail->setPlainText(detail);
        m_askDetail->setVisible(!detail.isEmpty());
        m_askYes->setText(message.value("yes").toString(QStringLiteral("Run")));
        m_askNo->setText(message.value("no").toString(QStringLiteral("Cancel")));
        m_ask->show();
        m_statusBar->hide(); // nothing runs until it is answered
        updateRunning();
        emit attentionRequested();
    } else if (type == QLatin1String("voice")) {
        showVoice(message);
    } else if (type == QLatin1String("pick")) {
        pick(message.value("what").toString());
    } else if (type == QLatin1String("draft")) {
        const QString typed = m_input->toPlainText(), returned = message.value("text").toString();
        const QJsonArray images = message.value("images").toArray();
        const int before = int(m_files.size());
        for (const QJsonValue &v : images) m_files << v.toString();
        QString back;
        QSet<int> named;
        qsizetype done = 0;
        for (auto it = imageTag().globalMatch(returned); it.hasNext();) {
            const auto match = it.next();
            const int number = match.captured(1).toInt();
            if (number < 1 || number > images.size()) continue;
            named.insert(number);
            back += returned.mid(done, match.capturedStart() - done) + QStringLiteral("[Image #%1]").arg(before + number);
            done = match.capturedEnd();
        }
        back += returned.mid(done);
        for (int number = 1; number <= images.size(); ++number)
            if (!named.contains(number)) back.prepend(QStringLiteral("[Image #%1] ").arg(before + number));
        m_input->setPlainText(typed.isEmpty() ? back : typed + QLatin1Char('\n') + back);
        m_input->moveCursor(QTextCursor::End);
        if (message.value("voice").toBool()) m_dictated = true;
        focusInput();
    }
}

// New chat: the row and tab appear and are selected at once. The host names the real session when its state comes.
void ChatView::newSession() {
    const bool connected = m_socket && m_socket->state() == QLocalSocket::ConnectedState;
    if (!connected) { // nothing would name it, so no placeholder; send() drops the request as before
        send({{"type", "new"}});
        return;
    }
    if (!m_newSession.isEmpty()) return; // one at a time: a second press waits for the first
    cancelCompaction();
    cancelPendingVoice();
    const bool inBlank = m_draftKeyKnown && m_draftKey.isEmpty(); // the text typed in the chat not named yet
    m_newSession = QStringLiteral("pending-%1").arg(QDateTime::currentMSecsSinceEpoch());
    m_sessionBeforeNew = m_state.value("session").toString();
    m_newAcknowledged = m_sessionBeforeNew.isEmpty();
    if (inBlank) {
        m_draftKey = m_newSession; // that chat is the blank one: the box keeps its text
    } else {
        switchDraft(m_newSession);
        if (m_drafts.contains(QString())) applyDraft(m_drafts.take(QString())); // typed in the blank chat earlier
    }
    clearTranscript(); // what is shown is the old session's, not the new one's
    m_follow = true;
    m_titleText = QStringLiteral("New chat");
    elide(m_title, m_titleText);
    send({{"type", "new"}});
    if (!m_newAcknowledged) m_newWait.start();
    showSessions();
}

// The box shows the draft of one session. Leaving a session keeps what was typed in it, with its pastes and
// pictures; going back brings them back. A compaction still waiting is given up: its answer is for that session.
void ChatView::switchDraft(const QString &key) {
    if (!m_draftKeyKnown) { // the first session shown: what was typed before it stays in the box
        m_draftKeyKnown = true;
        m_draftKey = key;
        return;
    }
    if (key == m_draftKey) return;
    cancelCompaction();
    cancelPendingVoice();
    if (m_liveDictation.usingLiveVoice) cancelVoice();
    else m_liveDictation = {};
    const Draft leaving{m_input->toPlainText(), m_pastes, m_files};
    if (leaving.text.isEmpty() && leaving.pastes.isEmpty() && leaving.files.isEmpty()) m_drafts.remove(m_draftKey);
    else m_drafts[m_draftKey] = leaving;
    m_draftKey = key;
    applyDraft(m_drafts.value(key));
}

void ChatView::applyDraft(const Draft &draft) {
    m_input->setPlainText(draft.text); // the box may clear the pastes on the way: they are set after
    m_pastes = draft.pastes;
    m_files = draft.files;
    m_input->moveCursor(QTextCursor::End);
}

// Two drafts as one: the second follows the first, and its tags are numbered after the first's.
ChatView::Draft ChatView::mergeDrafts(const Draft &first, const Draft &second) const {
    Draft out = first;
    const QString later = renumberTags(renumberTags(second.text, pasteTag(), first.pastes.size()), imageTag(), first.files.size());
    out.text = first.text.isEmpty() ? later : later.isEmpty() ? first.text : first.text + QLatin1Char('\n') + later;
    out.pastes += second.pastes;
    out.files += second.files;
    return out;
}

void ChatView::openSession(const QString &id) {
    if (id.isEmpty() || id == m_newSession) return;
    cancelCompaction();
    cancelPendingVoice();
    switchDraft(id);
    m_newSession.clear();
    m_newAcknowledged = false;
    m_heldSends.clear();
    m_newWait.stop();
    send({{"type", "open"}, {"id", id}});
}

// askagents did not name the new chat in time (it may be an older one, or it refused): the placeholder goes. What was
// typed for it joins the draft of the chat that is current, and the held messages go there too.
void ChatView::giveUpNewSession() {
    if (m_newSession.isEmpty()) return;
    const QString pending = m_newSession;
    const QString current = m_sessionBeforeNew;
    cancelCompaction();
    cancelPendingVoice();
    m_newSession.clear();
    m_newAcknowledged = false;
    const Draft typed{m_input->toPlainText(), m_pastes, m_files};
    if (m_draftKey == pending) { // the box holds the new chat's draft
        const Draft merged = mergeDrafts(m_drafts.take(current), typed);
        m_drafts.remove(pending);
        m_draftKey = current;
        applyDraft(merged);
    } else if (m_draftKey == current) { // the box holds the current chat's draft
        applyDraft(mergeDrafts(typed, m_drafts.take(pending)));
    } else {
        m_drafts[current] = mergeDrafts(m_drafts.take(current), m_drafts.take(pending));
    }
    auto *note = new QLabel(QStringLiteral("askagents did not start a new chat. Messages go to the current one."));
    note->setObjectName(QStringLiteral("newChatFailed"));
    note->setTextFormat(Qt::PlainText);
    note->setWordWrap(true);
    note->setAlignment(Qt::AlignRight);
    append(note);
    showSessions();
    const QList<QJsonObject> held = std::exchange(m_heldSends, {});
    for (const QJsonObject &message : held) send(message);
}

// The open sessions, then the closed ones under a History heading. A search looks through both.
void ChatView::showSessions() {
    const QStringList words = m_search->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QJsonArray open, history;
    QJsonArray allOpen, allHistory;
    bool working = false;
    bool gone = !m_removed.isEmpty();
    for (const QJsonValue &v : m_state.value("sessions").toArray()) {
        const QJsonObject s = v.toObject();
        gone &= s.value("id").toString() != m_removed;
        const bool running = s.value("running").toBool();
        working |= running;
        const QString title = s.value("title").toString().simplified();
        // An older askagents does not say, and cannot close or remove either.
        const bool known = s.contains("open"), isOpen = !known || s.value("open").toBool();
        const QString when = QDateTime::fromMSecsSinceEpoch(qint64(s.value("updated").toDouble())).toString(QStringLiteral("d MMM, HH:mm"));
        const QString id = s.value("id").toString();
        const QString mark = s.value("waiting").toBool() ? QStringLiteral("waiting")
                             : s.value("done").toBool()  ? QStringLiteral("done")
                                                         : QString();
        const QString says = mark == QLatin1String("waiting") ? QStringLiteral("\nNeeds your reply")
                             : mark == QLatin1String("done")  ? QStringLiteral("\nFinished")
                                                              : QString();
        const QJsonObject entry{{"id", id}, {"title", title}, {"tip", title + QLatin1Char('\n') + when + says},
            {"running", running}, {"open", isOpen}, {"cross", known && !running}, {"mark", mark}};
        (isOpen ? allOpen : allHistory).append(entry);
        if (!std::all_of(words.begin(), words.end(), [&title](const QString &w) { return title.contains(w, Qt::CaseInsensitive); }))
            continue;
        (isOpen ? open : history).append(entry);
    }
    if (!m_newSession.isEmpty()) { // the chat just asked for is the first open one
        const QJsonObject pending{{"id", m_newSession}, {"title", QStringLiteral("New chat")}, {"tip", QStringLiteral("New chat")},
            {"running", false}, {"open", true}, {"cross", false}, {"mark", QString()}};
        open.prepend(pending);
        allOpen.prepend(pending);
    }
    m_undo->setVisible(gone);
    QJsonArray rows = open;
    if (!history.isEmpty()) {
        const bool expanded = m_historyOpen || !words.isEmpty();
        rows.append(QJsonObject{{"header", true}, {"title", QStringLiteral("History")},
                                {"count", history.size()}, {"expanded", expanded}});
        if (expanded)
            for (const QJsonValue &v : std::as_const(history)) rows.append(v);
    }

    // States come in bursts, and a rebuild between press and release would lose the click.
    // Nor do the rows move from under a name being edited.
    const bool changed = rows != m_rows && !m_hold.isActive() && !(m_rename && m_rename->parentWidget() == m_sessions->viewport());
    const int scrolled = m_sessions->verticalScrollBar()->value();
    if (changed) {
        m_rows = rows;
        m_sessions->clear();
        for (const QJsonValue &v : std::as_const(rows)) {
            const QJsonObject row = v.toObject();
            auto *item = new QListWidgetItem(row.value("title").toString(), m_sessions);
            item->setData(Qt::UserRole, row.value("id").toString());
            item->setData(RunningRole, row.value("running").toBool());
            item->setData(HeaderRole, row.value("header").toBool());
            item->setData(CrossRole, row.value("cross").toBool());
            if (const QString mark = row.value("mark").toString(); !mark.isEmpty()) {
                const bool waiting = mark == QLatin1String("waiting");
                item->setData(MarkRole, MenuStyle::makeIcon(waiting ? kHand : kDot, m_dark, waiting ? "#f59e0b" : "#22c55e")
                                            .pixmap(QSize(14, 14), devicePixelRatioF()));
            }
            item->setData(OpenRole, row.value("open").toBool());
            item->setData(CountRole, row.value("count").toInt());
            item->setData(ExpandedRole, row.value("expanded").toBool());
            item->setToolTip(row.value("tip").toString());
            if (row.value("header").toBool()) item->setFlags(Qt::ItemIsEnabled);
        }
    }
    // A click moves the highlight whether or not anything comes of it, so it is put back every time.
    const QString current = m_newSession.isEmpty() ? m_state.value("session").toString() : m_newSession;
    QListWidgetItem *shown = nullptr;
    for (int i = 0; i < m_sessions->count() && !current.isEmpty(); ++i)
        if (m_sessions->item(i)->data(Qt::UserRole).toString() == current) shown = m_sessions->item(i);
    if (!shown) {
        m_sessions->setCurrentItem(nullptr);
        m_sessions->clearSelection();
    } else if (m_sessions->currentItem() != shown || !shown->isSelected()) {
        m_sessions->setCurrentItem(shown);
    }
    if (changed) m_sessions->verticalScrollBar()->setValue(scrolled);

    // Keep the compact top session tab strip and History menu in sync with m_state["sessions"].
    m_historyRows = allHistory;
    if (m_historyButton) {
        m_historyButton->setText(allHistory.isEmpty() ? QStringLiteral("History")
                                                      : QStringLiteral("History (%1)").arg(allHistory.size()));
        m_historyButton->setToolTip(allHistory.isEmpty() ? QStringLiteral("No past sessions")
                                                         : QStringLiteral("Past sessions (%1)").arg(allHistory.size()));
    }
    const bool tabsChanged = m_sessionTabs && allOpen != m_tabRows && !m_hold.isActive()
                             && !(m_rename && m_rename->parentWidget() == m_sessionTabs);
    if (tabsChanged) {
        m_tabRows = allOpen;
        QSignalBlocker block(m_sessionTabs);
        while (m_sessionTabs->count() > 0) m_sessionTabs->removeTab(0);
        for (qsizetype i = 0; i < allOpen.size(); ++i) {
            const QJsonObject row = allOpen[i].toObject();
            const QString id = row.value("id").toString();
            const QString title = row.value("title").toString();
            QString label = title;
            label.replace(QLatin1Char('&'), QStringLiteral("&&"));
            const int idx = m_sessionTabs->addTab(label);
            m_sessionTabs->setTabData(idx, id);
            m_sessionTabs->setTabToolTip(idx, row.value("tip").toString());
            if (const QString mark = row.value("mark").toString(); !mark.isEmpty() && !row.value("running").toBool()) {
                const bool waiting = mark == QLatin1String("waiting");
                m_sessionTabs->setTabIcon(idx, MenuStyle::makeIcon(waiting ? kHand : kDot, m_dark, waiting ? "#f59e0b" : "#22c55e"));
            }
            if (row.value("cross").toBool()) {
                auto *closeBtn = new QToolButton(m_sessionTabs);
                closeBtn->setObjectName(QStringLiteral("sessionTabClose"));
                closeBtn->setAccessibleName(QStringLiteral("closeSessionTab"));
                closeBtn->setIcon(MenuStyle::makeIcon(MenuIcons::kClose, m_dark, "#8b919c"));
                closeBtn->setIconSize(QSize(10, 10));
                closeBtn->setToolTip(QStringLiteral("Close session"));
                closeBtn->setCursor(Qt::PointingHandCursor);
                closeBtn->setFocusPolicy(Qt::NoFocus);
                closeBtn->setFixedSize(16, 16);
                connect(closeBtn, &QToolButton::clicked, this, [this, id, title] { dismiss(id, title, true); });
                m_sessionTabs->setTabButton(idx, QTabBar::RightSide, closeBtn);
            }
        }
    }
    if (m_sessionTabs && !current.isEmpty()) {
        QSignalBlocker block(m_sessionTabs);
        for (int i = 0; i < m_sessionTabs->count(); ++i) {
            if (m_sessionTabs->tabData(i).toString() == current) {
                if (m_sessionTabs->currentIndex() != i) m_sessionTabs->setCurrentIndex(i);
                break;
            }
        }
    }

    if ((changed || tabsChanged) && working) spin(); // the new rows/tabs have no frame yet
    if (!working) m_spin.stop();
    else if (!m_spin.isActive()) m_spin.start();
    updateRunning();
}

void ChatView::renameRow(const QListWidgetItem *item) {
    if (!item || item->data(HeaderRole).toBool()) return;
    const QString id = item->data(Qt::UserRole).toString();
    if (!id.isEmpty() && id == m_newSession) return;
    for (const QJsonValue &v : std::as_const(m_rows)) {
        const QJsonObject row = v.toObject();
        if (row.value("id").toString() == id)
            return renameSession(id, row.value("title").toString(), m_sessions->viewport(), m_sessions->visualItemRect(item));
    }
}

void ChatView::renameTab(int index) {
    if (!m_sessionTabs || index < 0 || index >= m_tabRows.size()) return;
    const QJsonObject row = m_tabRows[index].toObject();
    if (!row.value("id").toString().isEmpty() && row.value("id").toString() == m_newSession) return;
    QRect at = m_sessionTabs->tabRect(index);
    at.setWidth(qMin(m_sessionTabs->width() - at.x(), qMax(at.width(), 120)));
    renameSession(row.value("id").toString(), row.value("title").toString(), m_sessionTabs, at);
}

void ChatView::showHistoryMenu() {
    if (!m_historyButton) return;
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("historyMenu"));
    MenuStyle::apply(menu, m_dark);
    if (!m_removed.isEmpty() && m_undo && !m_undo->isHidden()) {
        QAction *undoAct = menu->addAction(QStringLiteral("Undo remove"));
        connect(undoAct, &QAction::triggered, this, [this] {
            openSession(m_removed);
            m_removed.clear();
            m_undo->hide();
            focusInput();
        });
        menu->addSeparator();
    }
    if (m_historyRows.isEmpty()) {
        QAction *empty = menu->addAction(QStringLiteral("No past sessions"));
        empty->setEnabled(false);
    } else {
        for (const QJsonValue &v : std::as_const(m_historyRows)) {
            const QJsonObject row = v.toObject();
            const QString id = row.value("id").toString();
            const QString title = row.value("title").toString();
            QString label = title;
            label.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *action = menu->addAction(label);
            action->setData(id);
            action->setToolTip(row.value("tip").toString());
            if (const QString mark = row.value("mark").toString(); !mark.isEmpty() && !row.value("running").toBool()) {
                const bool waiting = mark == QLatin1String("waiting");
                action->setIcon(MenuStyle::makeIcon(waiting ? kHand : kDot, m_dark, waiting ? "#f59e0b" : "#22c55e"));
            }
            connect(action, &QAction::triggered, this, [this, id] {
                openSession(id);
                focusInput();
            });
        }
    }
    menu->popup(m_historyButton->mapToGlobal(QPoint(m_historyButton->width() - menu->sizeHint().width(), m_historyButton->height())));
}

void ChatView::renameShown() {
    renameSession(m_state.value("session").toString(), m_titleText, m_title->parentWidget(), m_title->geometry());
}

void ChatView::renameSession(const QString &id, const QString &title, QWidget *over, const QRect &at) {
    finishRename(false);
    if (id.isEmpty() || !m_state.value("rename").toBool()) return; // an older askagents cannot
    m_renameId = id;
    m_renameFrom = title;
    m_rename = new QLineEdit(title, over);
    m_rename->setObjectName(QStringLiteral("rename"));
    m_rename->setMaxLength(80);
    const int height = m_rename->sizeHint().height();
    m_rename->setGeometry(at.x(), at.center().y() - height / 2, at.width(), height);
    m_rename->installEventFilter(this); // Enter, Escape and leaving it
    m_rename->show();
    m_rename->setFocus();
    m_rename->selectAll();
}

void ChatView::finishRename(bool keep) {
    QLineEdit *edit = m_rename;
    if (!edit) return;
    m_rename.clear(); // first: hiding it takes the focus away, which ends the edit too
    const QString title = edit->text().simplified();
    edit->removeEventFilter(this);
    edit->hide();
    edit->deleteLater();
    if (keep && !title.isEmpty() && title != m_renameFrom)
        send({{"type", "renameSession"}, {"id", m_renameId}, {"title", title}});
    showSessions(); // catches up with what arrived meanwhile
}

// The × at the end of a row. True when the event was for it.
void ChatView::dismiss(const QString &id, const QString &title, bool open) {
    if (!open) {
        m_removed = id;
        m_undo->setToolTip(title);
        m_undo->hide(); // shown once the list comes back without it
        m_undoFor.start();
    }
    send({{"type", open ? "closeSession" : "removeSession"}, {"id", id}});
}

bool ChatView::clickCross(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton) return false;
    const bool press = e->type() != QEvent::MouseButtonRelease;
    const QListWidgetItem *item = m_sessions->itemAt(e->position().toPoint());
    const bool onCross = item && item->data(CrossRole).toBool()
        && e->position().x() > m_sessions->visualItemRect(item).right() - SessionDelegate::kCross;
    if (press) {
        m_crossed = onCross ? item->data(Qt::UserRole).toString() : QString();
        return onCross;
    }
    const QString pressed = std::exchange(m_crossed, QString());
    if (pressed.isEmpty()) return false;
    if (onCross && item->data(Qt::UserRole).toString() == pressed)
        dismiss(pressed, item->text(), item->data(OpenRole).toBool());
    return true;
}

void ChatView::showState(const QJsonObject &state) {
    const QJsonArray listedBefore = m_state.value("sessions").toArray();
    m_state = state;
    m_mic->setVisible(state.value("voice").toBool()); // an older askagents cannot
    m_titleText = state.value("title").toString();
    elide(m_title, m_titleText);
    m_title->setToolTip(state.value("rename").toBool() && !state.value("session").toString().isEmpty()
                            ? QStringLiteral("Double-click to rename") : QString());
    QString project = state.value("project").toString();
    if (project.startsWith(QDir::homePath())) project.replace(0, QDir::homePath().size(), QLatin1Char('~'));
    m_project->setProperty("full", project);
    elide(m_project, project);

    // askagents acknowledges New by switching to an unnamed blank session (session == ""), and only
    // assigns a real session id once the first message is sent; other hosts may name it immediately.
    // A chat that was not listed before has just been named: if the box holds the unnamed chat's draft, that is its text.
    const QString named = state.value("session").toString();
    bool wasListed = false;
    for (const QJsonValue &v : listedBefore) wasListed |= v.toObject().value("id").toString() == named;
    if (m_draftKeyKnown && !named.isEmpty() && !wasListed && (m_draftKey.isEmpty() || (!m_newSession.isEmpty() && m_draftKey == m_newSession)))
        m_draftKey = named;
    if (!m_newSession.isEmpty()) {
        const QString session = state.value("session").toString();
        if (session.isEmpty()) {
            m_newAcknowledged = true;
            m_newWait.stop();
        } else if (m_newAcknowledged || session != m_sessionBeforeNew) {
            const QString pending = m_newSession;
            if (m_draftKey == pending) m_draftKey = session; // the box keeps its text: it is this chat's now
            else if (m_drafts.contains(pending)) m_drafts[session] = m_drafts.take(pending);
            m_newSession.clear();
            m_newAcknowledged = false;
            m_newWait.stop();
        }
    }
    if (state.contains(QLatin1String("session"))) // the box follows the session shown, which is the new one while it waits
        switchDraft(m_newSession.isEmpty() ? state.value("session").toString() : m_newSession);

    showSessions();
    if ((m_newSession.isEmpty() || m_newAcknowledged) && !m_heldSends.isEmpty()) {
        const QList<QJsonObject> held = std::exchange(m_heldSends, {});
        for (const QJsonObject &message : held) send(message);
    }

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
    QHash<QString, bool> agentOn;
    for (const QJsonValue &v : state.value("agents").toArray()) {
        const QJsonObject a = v.toObject();
        const QString id = a.value("id").toString();
        agents << std::pair{a.value("label").toString(), id};
        agentOn.insert(id, a.value("on").toBool());
    }
    fill(m_agent, agents, state.value("cli").toString());
    for (int i = 0; i < m_agent->count(); ++i) {
        const QString id = m_agent->itemData(i).toString();
        if (!id.isEmpty() && agentOn.contains(id)) m_agent->setItemData(i, agentOn.value(id), AgentEnabledRole);
    }
    if (m_agent->view()->isVisible()) m_agent->view()->viewport()->update();
    QList<std::pair<QString, QString>> models{{QStringLiteral("Model: auto"), QString()}};
    for (const QJsonValue &v : state.value("models").toArray()) models << std::pair{v.toString(), v.toString()};
    fill(m_model, models, state.value("model").toString());
    if (!m_pastePicked) {
        m_compactModel = state.value("compactModel").toString();
        if (m_compactModel.isEmpty()) {
            const QJsonArray cheap = state.value("compactModels").toArray();
            if (!cheap.isEmpty()) m_compactModel = cheap.first().toObject().value("id").toString();
        }
    }
    m_effort->setCurrentIndex(qMax(0, m_effort->findData(state.value("effort").toString())));
    m_effort->setMinimumWidth(m_effort->fontMetrics().horizontalAdvance(m_effort->currentText()) + 50);

    showGit();
    showQueue();
    m_statusText = state.value("status").toString();
    setRunning(state.value("running").toBool());
    m_suggestion = state.value("suggestion").toString().simplified();
    updatePlaceholder();
    updateStatusBar();
    showPullRequest(state.value("pr").toObject()); // after the buttons it has to share the row with
    QToolButton *refresh = static_cast<PullRequestCard *>(m_pr)->refresh;
    const bool reading = state.value("prReading").toBool();
    Busy::set(refresh, reading);
    refresh->setEnabled(!reading);
    refresh->setIconSize(reading ? QSize(0, 0) : QSize(14, 14)); // the spinner takes its place
}

void ChatView::spin() {
    m_angle = (m_angle + 30) % 360;
    const qreal ratio = devicePixelRatioF();
    QPixmap frame(QSize(14, 14) * ratio);
    frame.setDevicePixelRatio(ratio);
    frame.fill(Qt::transparent);
    QPainter painter(&frame);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor color(m_dark ? QStringLiteral("#38bdf8") : QStringLiteral("#0284c7"));
    const QRectF ring(2, 2, 10, 10);
    color.setAlpha(60); // the track under the moving arc
    painter.setPen(QPen(color, 2));
    painter.drawEllipse(ring);
    color.setAlpha(255);
    painter.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(ring, -m_angle * 16, 100 * 16); // clockwise
    painter.end();
    for (int i = 0; i < m_sessions->count(); ++i)
        if (QListWidgetItem *item = m_sessions->item(i); item->data(RunningRole).toBool()) item->setData(SpinRole, frame);
    if (m_sessionTabs) {
        const QIcon spinIcon(frame);
        for (int i = 0; i < m_sessionTabs->count() && i < m_tabRows.size(); ++i)
            if (m_tabRows[i].toObject().value("running").toBool()) m_sessionTabs->setTabIcon(i, spinIcon);
    }
}

void ChatView::showGit() {
    const QJsonObject git = m_state.value("git").toObject();
    const QString action = git.value("action").toString();
    for (QPushButton *button : {m_pull, m_commit, m_push}) {
        button->setEnabled(action.isEmpty());
    }
    // In place, so nothing beside them moves.
    Busy::set(m_pull, action == QLatin1String("pull"));
    Busy::set(m_commit, action == QLatin1String("commit"));
    Busy::set(m_push, action == QLatin1String("push"));
    Busy::set(m_gitMenu, !action.isEmpty()); // stands for all three while the sessions are closed
    for (QPushButton *button : {m_pull, m_push}) button->setToolTip(git.value("text").toString());
    if (git.isEmpty()) {
        m_branch->hide();
        m_changes->hide();
    } else if (!m_repoSoon->isActive()) {
        m_repoSoon->start(300);
    }
    layoutForWidth();
}

void ChatView::readRepo() {
    const QString folder = m_state.value("git").toObject().value("folder").toString();
    if (folder.isEmpty()) return;
    if (m_readingRepo) return m_repoSoon->start(500);
    m_readingRepo = true;
    auto found = std::make_shared<RepoSummary>();
    QThread *reader = QThread::create([found, folder] { *found = RepoSummary::read(folder); });
    connect(reader, &QThread::finished, reader, &QObject::deleteLater);
    connect(reader, &QThread::finished, this, [this, found, folder] {
        m_readingRepo = false;
        if (folder != m_state.value("git").toObject().value("folder").toString()) return m_repoSoon->start(100);
        m_branchName = found->branch.isEmpty() ? QString() : QStringLiteral("⎇ ") + found->branch;
        m_branch->setVisible(!m_branchName.isEmpty());
        if (!m_branchName.isEmpty()) elide(m_branch, m_branchName);
        m_changes->setVisible(found->added || found->removed);
        m_changes->setText(DiffCounts::coloured(QStringLiteral("+%1 −%2").arg(found->added).arg(found->removed), m_dark));
        m_changes->setToolTip(QStringLiteral("Not committed: %1 %2").arg(found->files)
                                  .arg(found->files == 1 ? QStringLiteral("file") : QStringLiteral("files")));
    });
    reader->start();
}

// Gray, and apart from the transcript: these have not been sent yet.
void ChatView::showQueue() {
    const QJsonArray queue = m_state.value("queue").toArray();
    if (queue == m_shownQueue) return; // a state while a button is held must not replace it
    m_shownQueue = queue;
    while (QLayoutItem *old = m_queued->takeAt(0)) {
        old->widget()->hide();
        old->widget()->deleteLater();
        delete old;
    }
    for (const QJsonValue &v : queue) {
        const QJsonObject q = v.toObject();
        const int id = q.value("id").toInt();
        const QString full = q.value("text").toString();
        QString line = full.simplified();
        if (q.value("images").toInt() > 0) line.prepend(QStringLiteral("🖼 "));

        auto *row = new QWidget();
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bubble = new QFrame(row);
        bubble->setObjectName(QStringLiteral("queued"));
        auto *inner = new QHBoxLayout(bubble);
        inner->setContentsMargins(12, 3, 4, 3);
        auto *label = new QLabel(bubble);
        label->setObjectName(QStringLiteral("muted"));
        label->setTextFormat(Qt::PlainText);
        label->setText(label->fontMetrics().elidedText(line, Qt::ElideRight, 480));
        label->setToolTip(full);
        // A narrow pane cuts it rather than growing; a short one takes no more than it needs.
        label->setMinimumWidth(qMin(40, label->sizeHint().width()));
        inner->setSpacing(2);
        inner->addWidget(label);
        const auto button = [this, bubble, inner, id](const char *svgIcon, const char *name, const QString &tip, bool edit) {
            auto *b = new QToolButton(bubble);
            b->setIcon(MenuStyle::makeIcon(svgIcon, m_dark, "#8b919c"));
            b->setIconSize(QSize(12, 12));
            b->setAccessibleName(QLatin1String(name));
            b->setToolTip(tip);
            b->setCursor(Qt::PointingHandCursor);
            connect(b, &QToolButton::clicked, this, [this, id, edit] { send({{"type", "unqueue"}, {"id", id}, {"edit", edit}}); });
            inner->addWidget(b);
        };
        if (m_state.value("sendNow").toBool()) { // an older askagents cannot
            auto *now = new QToolButton(bubble);
            now->setText(QStringLiteral("Send now"));
            now->setAccessibleName(QStringLiteral("sendQueued"));
            now->setToolTip(QStringLiteral("Stop the current run and send this"));
            now->setCursor(Qt::PointingHandCursor);
            connect(now, &QToolButton::clicked, this, [this, id] { send({{"type", "sendNow"}, {"id", id}}); });
            inner->addWidget(now);
        }
        button(MenuIcons::kRename, "editQueued", QStringLiteral("Edit in the message box"), true);
        button(MenuIcons::kClose, "dropQueued", QStringLiteral("Remove from the queue"), false);
        layout->addStretch(1);
        layout->addWidget(bubble);
        m_queued->addWidget(row);
    }
}

void ChatView::confirmClose() {
    bool working = m_running;
    for (const QJsonValue &v : m_state.value("sessions").toArray()) working |= v.toObject().value("running").toBool();
    const bool git = !m_state.value("git").toObject().value("action").toString().isEmpty();

    // Drawn over the chat rather than in a window of its own: the conversation stays in sight and the
    // colors are the chat's.
    if (m_confirm) return;
    m_confirm = new QWidget(this);
    m_confirm->setObjectName(QStringLiteral("scrim"));
    m_confirm->setAttribute(Qt::WA_StyledBackground);
    auto *center = new QGridLayout(m_confirm);
    auto *card = new QFrame(m_confirm);
    card->setObjectName(QStringLiteral("confirm"));
    card->setMaximumWidth(360);
    center->addWidget(card, 0, 0, Qt::AlignCenter);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("Close this chat?"), card);
    title->setObjectName(QStringLiteral("title"));
    auto *detail = new QLabel(working ? QStringLiteral("An agent is still working. Closing stops it.")
                              : git   ? QStringLiteral("Git is still running. Closing cancels it.")
                                      : QStringLiteral("You go back to the terminal. The session is kept."), card);
    detail->setObjectName(QStringLiteral("detail"));
    detail->setWordWrap(true);
    detail->setMinimumWidth(240);
    layout->addWidget(title);
    layout->addWidget(detail);
    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    auto *stay = new QPushButton(QStringLiteral("Cancel"), card);
    stay->setObjectName(QStringLiteral("plain"));
    auto *close = new QPushButton(working ? QStringLiteral("Stop and close") : QStringLiteral("Close"), card);
    close->setObjectName(QStringLiteral("primary"));
    for (QPushButton *button : {stay, close}) {
        button->setAutoDefault(true); // Enter presses the one in focus
        button->setCursor(Qt::PointingHandCursor);
        buttons->addWidget(button);
    }
    layout->addLayout(buttons);
    const auto dismiss = [this] {
        if (!m_confirm) return;
        m_confirm->hide();
        m_confirm->deleteLater();
        m_confirm = nullptr;
        focusInput();
    };
    connect(stay, &QPushButton::clicked, this, dismiss);
    connect(close, &QPushButton::clicked, this, [this, dismiss] {
        dismiss();
        send({{"type", "close"}});
    });
    auto *escape = new QShortcut(Qt::Key_Escape, m_confirm);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, dismiss);
    m_confirm->setGeometry(rect());
    m_confirm->show();
    m_confirm->raise();
    (working || git ? stay : close)->setFocus(); // Enter must not throw work away
}

bool ChatView::isRunning() const {
    if (m_running && (!m_ask || !m_ask->isVisible())) return true;
    const QString current = m_state.value("session").toString();
    for (const QJsonValue &v : m_state.value("sessions").toArray()) {
        const QJsonObject s = v.toObject();
        if (!s.value("running").toBool()) continue;
        if (m_ask && m_ask->isVisible() && s.value("id").toString() == current) continue;
        return true;
    }
    return false;
}

void ChatView::updateRunning() {
    const bool now = isRunning();
    if (now == m_anyRunning) return;
    m_anyRunning = now;
    emit runningChanged(now);
}

void ChatView::setRunning(bool running) {
    if (running != m_running) m_talkTimer.start();
    if (running == m_running) return;
    m_running = running;
    m_send->setText(running ? QStringLiteral("Queue  ↵") : QStringLiteral("Send  ↵"));
    if (running) {
        m_startedMs = QDateTime::currentMSecsSinceEpoch();
        m_status->setText(QStringLiteral("● Working…"));
        m_clock.start();
    } else {
        m_clock.stop();
        flushDelta();
        m_live = nullptr;
        m_pendingUsers.clear();
        m_ask->hide();
        emit attentionRequested();
    }
    updateStatusBar();
}

void ChatView::updateStatusBar() {
    updateRunning();
    if (m_ask->isVisible()) {
        m_statusBar->hide();
        return;
    }
    if (m_running) {
        m_stop->show();
        m_statusBar->show();
    } else if (!m_statusText.isEmpty()) {
        m_status->setText(m_statusText);
        m_stop->hide();
        m_statusBar->show();
    } else {
        m_statusBar->hide();
    }
}

ChatText *ChatView::text(const QString &body, bool markdown, const char *name) {
    auto *view = new ChatText();
    view->setObjectName(QLatin1String(name));
    view->installEventFilter(this);
    view->show(body, markdown);
    view->directories = [this] { return codeDirectories(); };
    view->openReference = [this](const QString &reference) { preview()->openReference(reference, codeDirectories()); };
    view->lookUp = [this](const QString &name) { preview()->lookUp(name, codeDirectories()); };
    return view;
}

void ChatView::append(QWidget *widget) {
    m_empty->hide();
    m_items->insertWidget(m_insertAt >= 0 ? m_insertAt++ : m_items->count() - 1, widget);
}

void ChatView::showEarlier() {
    if (m_earlier.isEmpty() || !m_earlierButton) return;
    // Drawn above what is there, which stays as it is, with the reply being written and the view's place.
    const int at = m_items->indexOf(m_earlierButton), below = m_scroll->widget()->height() - m_scroll->verticalScrollBar()->value();
    delete m_earlierButton;
    const auto live = std::exchange(m_live, nullptr);
    const auto steps = std::exchange(m_steps, nullptr);
    const bool follow = m_follow;
    const QString liveText = m_liveText;
    auto later = std::exchange(m_exchanges, {});
    m_insertAt = at;
    for (const QJsonObject &item : std::exchange(m_earlier, {})) addItem(item);
    m_insertAt = -1;
    m_exchanges += later;
    m_live = live;
    m_steps = steps;
    m_liveText = liveText;
    m_follow = follow;
    m_talkTimer.start();
    QTimer::singleShot(0, this, [this, below] {
        m_scroll->verticalScrollBar()->setValue(m_scroll->widget()->height() - below);
    });
}

void ChatView::clearTranscript() {
    m_earlier.clear();
    m_exchanges.clear();
    m_pendingUsers.clear();
    m_sent.clear();
    m_recall = -1;
    m_talkTimer.start();
    m_flush.stop();
    m_live = nullptr;
    m_steps = nullptr;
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
        m_steps = nullptr;
    }
    m_liveText += delta;
    if (!m_exchanges.isEmpty()) m_exchanges.last().write(delta);
    if (!m_flush.isActive()) m_flush.start();
}

void ChatView::showConversation() {
    QList<ChatActivity::Turn> turns;
    for (const Exchange &e : std::as_const(m_exchanges)) turns.append({e.message, e.answer, e.reply, false});
    if (!turns.isEmpty()) turns.last().working = m_running;
    const bool had = m_pane->hasContent();
    m_pane->conversation()->show(turns);
    if (had != m_pane->hasContent()) layoutForWidth();
}

void ChatView::flushDelta() {
    if (m_live) {
        m_live->show(m_liveText, true);
        m_talkTimer.start();
    }
}

QFrame *ChatView::addUserBubble(const QString &typed, const QStringList &pictures, bool voice) {
    auto *row = new QWidget();
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 6, 0, 2);
    auto *bubble = new QFrame(row);
    bubble->setObjectName(QStringLiteral("bubble"));
    auto *outer = new QVBoxLayout(bubble);
    outer->setContentsMargins(12, 8, 12, 8);
    outer->setSpacing(6);
    auto *inner = new QHBoxLayout();
    inner->setContentsMargins(0, 0, 0, 0);
    outer->addLayout(inner);
    ChatText *view = text(typed, false, "user");
    view->pictures = pictures;
    view->pictureColor = QColor(m_dark ? "#8cc4ff" : "#1a56db");
    view->openPicture = [this](const QString &path) { previewImage(path); };
    if (!pictures.isEmpty()) view->reshow(); // now that it knows what the tags stand for
    int beside = 0;
    if (voice) { // you spoke it: its words may not be quite yours
        auto *spoken = new QLabel(bubble);
        spoken->setObjectName(QStringLiteral("spoken"));
        spoken->setPixmap(microphone(QByteArrayLiteral("#dbe4f5"), 16));
        spoken->setToolTip(QStringLiteral("Dictated"));
        inner->addWidget(spoken, 0, Qt::AlignTop);
        beside += 16 + inner->spacing();
    }
    inner->addWidget(view, 1);
    auto *copyBtn = new QToolButton(bubble);
    copyBtn->setObjectName(QStringLiteral("copyUserMessage"));
    copyBtn->setAccessibleName(QStringLiteral("copyUserMessage"));
    copyBtn->setToolTip(QStringLiteral("Copy message"));
    copyBtn->setCursor(Qt::PointingHandCursor);
    copyBtn->setFocusPolicy(Qt::NoFocus);
    copyBtn->setFixedSize(22, 22);
    copyBtn->setProperty("copyText", typed);
    const QByteArray iconColor = m_dark ? QByteArrayLiteral("#dbe4f5") : QByteArrayLiteral("#3b5280");
    const QIcon copyIcon(lineIcon(QByteArrayLiteral("<rect x='7' y='7' width='9' height='9' rx='1.5'/><path d='M13 7V5.5A1.5 1.5 0 0 0 11.5 4h-6A1.5 1.5 0 0 0 4 5.5v6A1.5 1.5 0 0 0 5.5 13H7'/>"), iconColor, 14));
    const QIcon copiedIcon(lineIcon(QByteArrayLiteral("<path d='M4.5 10.5l3.5 3.5 7.5-8'/>"), iconColor, 14));
    copyBtn->setIcon(copyIcon);
    copyBtn->setIconSize(QSize(14, 14));
    connect(copyBtn, &QToolButton::clicked, copyBtn, [this, copyBtn, copyIcon, copiedIcon] {
        QApplication::clipboard()->setText(copyBtn->property("copyText").toString());
        copyBtn->setIcon(copiedIcon);
        copyBtn->setToolTip(QStringLiteral("Copied"));
        Toast::show(this, QStringLiteral("Message copied"), m_dark);
        QTimer::singleShot(1500, copyBtn, [copyBtn, copyIcon] {
            copyBtn->setIcon(copyIcon);
            copyBtn->setToolTip(QStringLiteral("Copy message"));
        });
    });
    inner->addWidget(copyBtn, 0, Qt::AlignTop);
    beside += copyBtn->width() + inner->spacing();
    view->setProperty("beside", beside);
    bubble->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    layout->addStretch(1);
    layout->addWidget(bubble, 4);
    if (m_insertAt < 0) m_follow = true;
    append(row);
    view->ensurePolished(); // now that it is in the chat
    view->hug();
    if (m_insertAt < 0 && m_scroll) {
        QTimer::singleShot(0, this, [this] {
            if (m_follow && m_scroll) m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
        });
    }
    m_exchanges.append({typed, {}, {}, row});
    m_talkTimer.start();
    return bubble;
}

void ChatView::addItem(const QJsonObject &item) {
    const QString kind = item.value("kind").toString(), title = item.value("title").toString(), body = item.value("body").toString();
    flushDelta();
    if (!item.value("aside").toBool()) m_live = nullptr; // what the agent does next is a new block
    if (kind != QLatin1String("tool") && !item.value("aside").toBool()) m_steps = nullptr;
    const auto label = [this](const QString &value, const char *name) {
        auto *l = new QLabel(value);
        l->setObjectName(QLatin1String(name));
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return l;
    };
    if (kind == QLatin1String("user")) {
        QStringList pictures;
        const QString typed = asTyped(body, &pictures);
        addUserBubble(typed, pictures, item.value("voice").toBool());
    } else if (kind == QLatin1String("assistant")) {
        if (!title.isEmpty()) append(label(title, "muted"));
        append(text(body, true, "assistant"));
        if (!m_exchanges.isEmpty() && !item.value("aside").toBool()) {
            m_exchanges.last().write(body);
            m_exchanges.last().newBlock = true;
            m_talkTimer.start();
        }
    } else if (kind == QLatin1String("tool")) {
        addStep(title);
        if (!m_exchanges.isEmpty()) m_exchanges.last().newBlock = true;
    } else if (kind == QLatin1String("route")) {
        append(label(title, "muted"));
    } else if (kind == QLatin1String("note")) {
        append(label(body.isEmpty() ? title : title + QLatin1Char('\n') + body, "muted"));
    } else if (kind == QLatin1String("changes")) {
        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("card"));
        auto *layout = new QVBoxLayout(card);
        layout->setSpacing(4);
        auto *heading = label(title, "cardTitle");
        heading->setTextFormat(Qt::RichText);
        heading->setText(DiffCounts::coloured(title, m_dark));
        layout->addWidget(heading);
        for (const QJsonValue &v : item.value("files").toArray()) {
            const QJsonObject file = v.toObject();
            const QString path = file.value("path").toString(), diff = file.value("diff").toString();
            auto *toggle = new FileToggle(chevronIcon(false), path, file.value("ins").toInt(), file.value("del").toInt(), card);
            toggle->setObjectName(QStringLiteral("file"));
            toggle->setCursor(Qt::PointingHandCursor);
            toggle->setToolTip(path);
            toggle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            auto *view = text({}, false, "diff");
            view->setHtml(diffHtml(diff, m_dark));
            view->hide();
            connect(toggle, &QPushButton::clicked, view, [this, toggle, view] {
                const bool open = view->isHidden();
                m_follow = false;
                view->setVisible(open);
                toggle->setIcon(chevronIcon(open));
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
        // What the failure asks for, such as a command to run before pushing again.
        if (const QString command = item.value("command").toString(); command.startsWith(QLatin1Char('/'))) {
            auto *run = new QPushButton(QStringLiteral("Run %1").arg(command), card);
            run->setObjectName(QStringLiteral("primary"));
            run->setCursor(Qt::PointingHandCursor);
            connect(run, &QPushButton::clicked, this, [this, command] { send({{"type", "send"}, {"text", command}}); });
            layout->addWidget(run, 0, Qt::AlignLeft);
        }
        append(card);
        if (kind == QLatin1String("error") && !m_exchanges.isEmpty()) {
            m_exchanges.last().newBlock = true;
            m_exchanges.last().write(title);
            m_talkTimer.start();
        }
    }
}

void ChatView::addStep(const QString &title) {
    if (!m_steps) {
        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("card"));
        auto *layout = new QVBoxLayout(card);
        layout->setContentsMargins(6, 4, 6, 4);
        auto *toggle = new QPushButton(card);
        toggle->setObjectName(QStringLiteral("steps"));
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        toggle->setCheckable(true);
        toggle->setIcon(chevronIcon(false));
        auto *lines = new QWidget(card);
        auto *inner = new QVBoxLayout(lines);
        inner->setContentsMargins(20, 0, 4, 4);
        inner->setSpacing(6);
        lines->hide();
        connect(toggle, &QPushButton::toggled, lines, [this, toggle, lines](bool open) {
            m_follow = false;
            lines->setVisible(open);
            toggle->setIcon(chevronIcon(open));
        });
        layout->addWidget(toggle);
        layout->addWidget(lines);
        append(card);
        m_steps = toggle;
        m_stepLines = lines;
        m_stepCounts.clear();
        m_stepKinds.clear();
    }
    auto *line = new QLabel(title, m_stepLines);
    line->setObjectName(QStringLiteral("tool"));
    line->setTextFormat(Qt::PlainText);
    line->setWordWrap(true);
    line->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_stepLines->layout()->addWidget(line);

    const QString kind = title.section(QLatin1Char(' '), 0, 0, QString::SectionSkipEmpty);
    if (!m_stepCounts.contains(kind)) m_stepKinds << kind;
    ++m_stepCounts[kind];
    QStringList parts;
    int total = 0;
    for (const QString &name : std::as_const(m_stepKinds)) {
        const int count = m_stepCounts.value(name);
        total += count;
        if (parts.size() < 3) parts << (count > 1 ? QStringLiteral("%1 ×%2").arg(name).arg(count) : name);
    }
    if (m_stepKinds.size() > 3) parts << QStringLiteral("+%1 more").arg(m_stepKinds.size() - 3);
    m_steps->setText(QStringLiteral("%1 %2 · %3")
                         .arg(total).arg(total == 1 ? QStringLiteral("step") : QStringLiteral("steps"), parts.join(QStringLiteral(", ")))
                         .replace(QLatin1Char('&'), QStringLiteral("&&"))); // not a shortcut letter
}

void ChatView::addPaste(const QString &pasted, const QString &raw) {
    QString sent = pasted;
    // Qt takes seconds to lay out a few hundred thousand characters, so the agent is given a file instead.
    if (raw.size() > 20000) {
        QTemporaryFile file(QDir::tempPath() + QStringLiteral("/coderterm-paste-XXXXXX.txt"));
        file.setAutoRemove(false);
        const QByteArray bytes = raw.toUtf8();
        if (file.open() && file.write(bytes) == bytes.size()) sent = file.fileName();
    }
    m_pastes.append({pasted, sent});
    const QString tag = formatPasteTag(int(m_pastes.size()), pasted);
    m_input->insertPlainText(tag + QLatin1Char(' '));
}

QString ChatView::expandPastes(const QString &typed, bool full) const {
    if (m_pastes.isEmpty()) return typed;
    QString out;
    qsizetype done = 0;
    for (auto it = pasteTag().globalMatch(typed); it.hasNext();) {
        const auto match = it.next();
        const int idx = match.captured(1).toInt() - 1;
        if (idx < 0 || idx >= m_pastes.size()) continue; // typed by hand
        out += typed.mid(done, match.capturedStart() - done) + (full ? m_pastes.at(idx).text : (m_pastes.at(idx).compacted.isEmpty() ? m_pastes.at(idx).sent : m_pastes.at(idx).compacted));
        done = match.capturedEnd();
        if (full && typed.mid(done, 1) == QLatin1String(" ")) ++done; // the space addPaste put after the tag is not part of the paste
    }
    return out + typed.mid(done);
}

void ChatView::previewPaste(int number) {
    if (number < 1 || number > m_pastes.size()) return;
    const PastedText &item = m_pastes.at(number - 1);
    auto *view = new QDialog(this);
    view->setAttribute(Qt::WA_DeleteOnClose);
    view->setObjectName(QStringLiteral("pastePreview"));
    const qsizetype lines = item.text.count(QLatin1Char('\n')) + 1;
    view->setWindowTitle(QStringLiteral("Pasted text #%1 (%2 %3, %4 chars)")
                             .arg(number)
                             .arg(lines)
                             .arg(lines == 1 ? QStringLiteral("line") : QStringLiteral("lines"))
                             .arg(item.text.size()));
    view->resize(qMin(720, qMax(420, int(window()->width() * 0.7))),
                 qMin(540, qMax(260, int(window()->height() * 0.65))));
    auto *layout = new QVBoxLayout(view);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    auto *text = new QPlainTextEdit(view);
    text->setReadOnly(true);
    constexpr qsizetype kPreviewLimit = 50000;
    text->setPlainText(item.text.size() > kPreviewLimit
                           ? item.text.left(kPreviewLimit) + QStringLiteral("\n… (%1 chars total)").arg(item.text.size())
                           : item.text);
    layout->addWidget(text, 1);
    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    auto *close = new QPushButton(QStringLiteral("Close"), view);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, view, &QDialog::close);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    view->open();
}

// The long pastes whose tags are in the box, once each, in the order they are there.
QList<int> ChatView::lengthyPastesInBox() const {
    QList<int> out;
    for (auto it = pasteTag().globalMatch(m_input->toPlainText()); it.hasNext();) {
        const int idx = it.next().captured(1).toInt() - 1;
        if (idx < 0 || idx >= m_pastes.size() || out.contains(idx)) continue;
        if (isLengthy(m_pastes.at(idx).text)) out << idx;
    }
    return out;
}

// Those not yet asked about. One that failed is sent as it was, and is not asked again.
QList<int> ChatView::pastesToCompact() const {
    QList<int> out;
    for (const int idx : lengthyPastesInBox())
        if (!m_pastes.at(idx).compactTried) out << idx;
    return out;
}

void ChatView::updateCompactionLabel() {
    if (!m_compacting || !m_pendingCompact.statusLabel) return;
    const qint64 secs = (QDateTime::currentMSecsSinceEpoch() - m_pendingCompact.startedMs) / 1000;
    m_pendingCompact.statusLabel->setText(QStringLiteral("Compacting pasted text… %1 s").arg(secs));
}

// On send: show the blue user bubble immediately with a compacting status bar, compact each long paste
// one request at a time, then update the bubble and send the compacted message to the AI provider.
void ChatView::startCompaction(const QString &typed, const QStringList &images, bool dictated, const QList<int> &pastes) {
    m_compacting = true;
    m_pendingCompact = {};
    m_pendingCompact.typed = typed;
    m_pendingCompact.images = images;
    m_pendingCompact.dictated = dictated;
    m_pendingCompact.pastes = m_pastes;
    m_pendingCompact.queue = pastes;
    m_pendingCompact.startedMs = QDateTime::currentMSecsSinceEpoch();

    m_recall = -1;
    m_dictated = false;
    m_input->clear();
    m_commands->hide();
    m_files.clear();
    m_pastes.clear();
    m_follow = true;

    flushDelta();
    m_live = nullptr;
    m_steps = nullptr;
    QFrame *bubble = addUserBubble(typed, images, dictated);
    m_pendingCompact.row = bubble ? bubble->parentWidget() : nullptr;
    m_pendingCompact.view = bubble ? static_cast<ChatText *>(bubble->findChild<QTextBrowser *>(QStringLiteral("user"))) : nullptr;
    m_pendingCompact.copyBtn = bubble ? bubble->findChild<QToolButton *>(QStringLiteral("copyUserMessage")) : nullptr;

    if (bubble) {
        auto *statusRow = new QWidget(bubble);
        statusRow->setObjectName(QStringLiteral("compactBubbleStatus"));
        auto *statusLayout = new QHBoxLayout(statusRow);
        statusLayout->setContentsMargins(0, 4, 0, 0);
        statusLayout->setSpacing(8);
        auto *statusLabel = new QLabel(QStringLiteral("Compacting pasted text… 0 s"), statusRow);
        statusLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(m_dark ? QStringLiteral("#bfd7ff") : QStringLiteral("#dbe4f5")));
        statusLayout->addWidget(statusLabel);
        statusLayout->addStretch();

        const QString btnStyle = QStringLiteral(
            "QPushButton { color: %1; background: rgba(255,255,255,0.12); border: 1px solid rgba(255,255,255,0.22); "
            "border-radius: 4px; padding: 2px 8px; font-size: 11px; }"
            "QPushButton:hover { background: rgba(255,255,255,0.22); }")
            .arg(m_dark ? QStringLiteral("#e8f0ff") : QStringLiteral("#ffffff"));

        auto *skipBtn = new QPushButton(QStringLiteral("Send raw"), statusRow);
        skipBtn->setObjectName(QStringLiteral("skipCompact"));
        skipBtn->setCursor(Qt::PointingHandCursor);
        skipBtn->setStyleSheet(btnStyle);
        connect(skipBtn, &QPushButton::clicked, this, [this] { finishCompaction(true); });
        statusLayout->addWidget(skipBtn);

        auto *cancelBtn = new QPushButton(QStringLiteral("Cancel"), statusRow);
        cancelBtn->setObjectName(QStringLiteral("cancelCompact"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
        cancelBtn->setStyleSheet(btnStyle);
        connect(cancelBtn, &QPushButton::clicked, this, [this] { cancelCompaction(true); });
        statusLayout->addWidget(cancelBtn);

        if (auto *outer = qobject_cast<QVBoxLayout *>(bubble->layout())) outer->addWidget(statusRow);
        statusRow->show();
        statusLabel->ensurePolished();
        skipBtn->ensurePolished();
        cancelBtn->ensurePolished();
        statusRow->ensurePolished();
        if (m_pendingCompact.view) m_pendingCompact.view->hug();
        m_pendingCompact.statusRow = statusRow;
        m_pendingCompact.statusLabel = statusLabel;
    }

    m_compactClock.start();
    nextCompaction();
}

void ChatView::nextCompaction() {
    while (!m_pendingCompact.queue.isEmpty()) {
        m_pendingCompact.currentIndex = m_pendingCompact.queue.takeFirst();
        if (m_pendingCompact.currentIndex < 0 || m_pendingCompact.currentIndex >= m_pendingCompact.pastes.size()) continue;
        PastedText &paste = m_pendingCompact.pastes[m_pendingCompact.currentIndex];
        paste.compactTried = true;
        ++m_compactId; // an answer to an earlier request is not wanted
        m_compactWait.start();
        updateCompactionLabel();
        send({{"type", "compact"}, {"id", m_compactId}, {"text", paste.text}, {"model", m_compactModel}});
        return;
    }
    finishCompaction(false);
}

// The answer for the paste asked about: kept, or why not. The next one follows.
void ChatView::finishOne(const QString &kept, const QString &error) {
    m_compactWait.stop();
    if (m_pendingCompact.currentIndex < 0 || m_pendingCompact.currentIndex >= m_pendingCompact.pastes.size()) return nextCompaction();
    PastedText &paste = m_pendingCompact.pastes[m_pendingCompact.currentIndex];
    if (!kept.isEmpty()) paste.compacted = kept;
    else m_pendingCompact.failures << (error.isEmpty() ? QStringLiteral("the model gave no answer") : error);
    nextCompaction();
}

void ChatView::finishCompaction(bool skipRemaining) {
    if (!m_compacting) return;
    m_compacting = false;
    ++m_compactId; // ignore any in-flight compact answer if skipped
    m_compactWait.stop();
    m_compactClock.stop();

    PendingCompaction done = std::exchange(m_pendingCompact, {});
    if (done.statusRow) {
        done.statusRow->hide();
        done.statusRow->deleteLater();
    }

    // Expand pastes using compacted text (unless skipped)
    QString finalText;
    qsizetype pos = 0;
    for (auto it = pasteTag().globalMatch(done.typed); it.hasNext();) {
        const auto match = it.next();
        const int idx = match.captured(1).toInt() - 1;
        if (idx < 0 || idx >= done.pastes.size()) continue;
        const PastedText &p = done.pastes.at(idx);
        const QString replacement = (!skipRemaining && !p.compacted.isEmpty()) ? p.compacted : p.sent;
        finalText += done.typed.mid(pos, match.capturedStart() - pos) + replacement;
        pos = match.capturedEnd();
    }
    finalText += done.typed.mid(pos);

    if (done.view) {
        done.view->show(finalText, false);
        done.view->hug();
    }
    if (done.copyBtn) done.copyBtn->setProperty("copyText", finalText);
    for (int i = m_exchanges.size() - 1; i >= 0; --i) {
        if (m_exchanges[i].row == done.row) {
            m_exchanges[i].message = finalText;
            break;
        }
    }

    if (!skipRemaining && !done.failures.isEmpty()) {
        auto *note = new QLabel(QStringLiteral("Not compacted (%1). Sent the whole paste.").arg(done.failures.join(QStringLiteral("; "))));
        note->setObjectName(QStringLiteral("compactFailed"));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setAlignment(Qt::AlignRight);
        append(note);
    }

    remember(finalText);
    QJsonObject message{{"type", "send"}, {"text", finalText}, {"images", QJsonArray::fromStringList(done.images)}};
    if (done.dictated) message.insert("voice", true);

    const bool connected = m_socket && m_socket->state() == QLocalSocket::ConnectedState;
    if (connected) {
        m_pendingUsers.append({finalText, done.images, done.dictated});
        if (!m_newSession.isEmpty() && !m_newAcknowledged) m_heldSends << message;
        else send(message);
    } else {
        auto *note = new QLabel(QStringLiteral("Not sent: the chat is not connected to the agent."));
        note->setObjectName(QStringLiteral("notSent"));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setAlignment(Qt::AlignRight);
        append(note);
        m_talkTimer.start();
    }
}

// Cancel: nothing is sent; remove the pending blue bubble and optionally restore the draft to the composer.
void ChatView::cancelCompaction(bool restoreDraft) {
    if (!m_compacting) return;
    m_compacting = false;
    ++m_compactId; // a late answer is ignored
    m_compactWait.stop();
    m_compactClock.stop();

    PendingCompaction cancelled = std::exchange(m_pendingCompact, {});
    if (cancelled.row) {
        for (int i = m_exchanges.size() - 1; i >= 0; --i) {
            if (m_exchanges[i].row == cancelled.row) {
                m_exchanges.removeAt(i);
                break;
            }
        }
        cancelled.row->hide();
        cancelled.row->deleteLater();
    }
    if (restoreDraft && m_input->toPlainText().trimmed().isEmpty()) {
        for (PastedText &p : cancelled.pastes) {
            p.compacted.clear();
            p.compactTried = false;
        }
        m_pastes = cancelled.pastes;
        m_files = cancelled.images;
        m_dictated = cancelled.dictated;
        m_input->setPlainText(cancelled.typed);
        m_input->moveCursor(QTextCursor::End);
        focusInput();
    }
}

void ChatView::showCompacted(const QJsonObject &message) {
    if (!m_compacting || message.value("id").toInt() != m_compactId) return; // cancelled, or given up on
    finishOne(message.value("text").toString(), message.value("error").toString());
}

void ChatView::attach(const QStringList &files) {
    for (const QString &file : files) {
        if (isImage(file)) { // named where the cursor is, so the words around it are about it
            if (!m_files.contains(file)) m_files << file;
            m_input->insertPlainText(QStringLiteral("[Image #%1] ").arg(m_files.indexOf(file) + 1));
        } else { // any other file is named, for the agent to read
            m_input->insertPlainText(file + QLatin1Char(' '));
        }
    }
}

// The whole picture, over the window; a click or Esc puts it away.
bool ChatView::previewImage(const QString &path) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    const QSize room = window()->size() * 0.85;
    if (size.isValid() && (size.width() > room.width() || size.height() > room.height()))
        reader.setScaledSize(size.scaled(room, Qt::KeepAspectRatio));
    QImage image = reader.read();
    if (image.isNull()) return false;
    if (image.width() > room.width() || image.height() > room.height())
        image = image.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    auto *view = new QDialog(this);
    view->setAttribute(Qt::WA_DeleteOnClose);
    view->setObjectName(QStringLiteral("imagePreview"));
    view->setWindowTitle(QFileInfo(path).fileName());
    auto *layout = new QVBoxLayout(view);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *picture = new QPushButton(view); // a click on it closes
    picture->setFlat(true);
    picture->setAutoDefault(false);
    picture->setCursor(Qt::PointingHandCursor);
    picture->setIcon(QIcon(QPixmap::fromImage(image)));
    picture->setIconSize(image.size());
    picture->setFixedSize(image.size());
    picture->setStyleSheet(QStringLiteral("border: none; padding: 0;"));
    connect(picture, &QPushButton::clicked, view, &QDialog::close);
    layout->addWidget(picture);
    view->open();
    return true;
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
        if (width() >= m_layoutOptions.sidebarThresholdPx) {
            m_wantSidebar = m_sidebarAsked = true;
            layoutForWidth();
            m_historyOpen = true;
            showSessions();
            m_search->setFocus();
        } else {
            showHistoryMenu();
        }
    } else if (what == QLatin1String("cli")) {
        m_agent->showPopup();
    } else if (what == QLatin1String("model")) {
        m_model->showPopup();
    } else if (what == QLatin1String("effort")) {
        m_effort->showPopup();
    } else if (what == QLatin1String("options")) {
        showOptions();
    } else if (what == QLatin1String("settings")) {
        showSettings();
    }
}

void ChatView::showSettings() {
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("settingsMenu"));
    MenuStyle::apply(menu, m_dark);
    connect(menu->addAction(QStringLiteral("Font and appearance…")), &QAction::triggered, this, [this] { emit settingsRequested(); });
    // What askagents keeps; an older one sends none.
    const QJsonArray settings = m_state.value("settings").toArray();
    if (!settings.isEmpty()) menu->addSeparator();
    for (const QJsonValue &v : settings) {
        const QJsonObject setting = v.toObject();
        const QString id = setting.value("id").toString();
        const QString label = setting.value("label").toString().replace(QLatin1Char('&'), QStringLiteral("&&"));
        const auto change = [this, id](const QJsonValue &value) { send({{"type", "setting"}, {"id", id}, {"value", value}}); };
        if (!setting.contains("choices")) {
            QAction *action = menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(setting.value("on").toBool());
            connect(action, &QAction::toggled, this, change);
            continue;
        }
        QMenu *choices = menu->addMenu(label);
        MenuStyle::apply(choices, m_dark);
        for (const QJsonValue &c : setting.value("choices").toArray()) {
            const QString choice = c.toObject().value("id").toString();
            QAction *action = choices->addAction(c.toObject().value("label").toString());
            action->setCheckable(true);
            action->setChecked(choice == setting.value("value").toString());
            connect(action, &QAction::triggered, this, [change, choice] { change(choice); });
        }
    }
    menu->popup(m_settingsButton->mapToGlobal(QPoint(m_settingsButton->width() - menu->sizeHint().width(), m_settingsButton->height())));
}

namespace {

class StayOpenMenu : public QMenu {
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            if (QAction *action = actionAt(event->position().toPoint());
                action && action->isEnabled() && action->isCheckable() && !action->menu()) {
                action->trigger();
                event->accept();
                return;
            }
        }
        QMenu::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
            if (QAction *action = activeAction();
                action && action->isEnabled() && action->isCheckable() && !action->menu()) {
                action->trigger();
                event->accept();
                return;
            }
        }
        QMenu::keyPressEvent(event);
    }
};

} // namespace

void ChatView::showOptions() {
    auto *menu = new StayOpenMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("optionsMenu"));
    menu->setProperty("toggleSwitches", true);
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
    const QJsonArray cheap = m_state.value("compactModels").toArray();
    if (!cheap.isEmpty()) {
        menu->addSeparator();
        QAction *autoCompact = menu->addAction(QStringLiteral("Compact long text on send"));
        autoCompact->setCheckable(true);
        autoCompact->setChecked(m_autoCompactPaste);
        connect(autoCompact, &QAction::toggled, this, [this](bool on) { m_autoCompactPaste = on; });

        QMenu *models = menu->addMenu(QStringLiteral("Compact model"));
        MenuStyle::apply(models, m_dark);
        for (const QJsonValue &v : cheap) {
            const QJsonObject m = v.toObject();
            const QString id = m.value("id").toString();
            const QString label = m.value("label").toString().replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *act = models->addAction(label);
            act->setCheckable(true);
            act->setChecked(id == m_compactModel);
            connect(act, &QAction::triggered, this, [this, id] {
                m_compactModel = id;
                m_pastePicked = true;
            });
        }
    }
    menu->addSeparator();
    connect(menu->addAction(QStringLiteral("Add option…")), &QAction::triggered, this, [this] { askForOption(); });
    QMenu *remove = nullptr;
    for (const QJsonValue &v : m_state.value("options").toArray()) {
        const QJsonObject o = v.toObject();
        if (!o.value("own").toBool()) continue;
        if (!remove) {
            remove = menu->addMenu(QStringLiteral("Remove option"));
            MenuStyle::apply(remove, m_dark);
        }
        const QString id = o.value("id").toString();
        connect(remove->addAction(id), &QAction::triggered, this, [this, id] { send({{"type", "removeOption"}, {"id", id}}); });
    }
    menu->popup(m_optionsButton->mapToGlobal(QPoint(0, -menu->sizeHint().height() - 4)));
}

void ChatView::askForOption() {
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("addOption"));
    dialog->setWindowTitle(QStringLiteral("Add option"));
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(8);
    layout->addWidget(new QLabel(QStringLiteral("Name"), dialog));
    auto *name = new QLineEdit(dialog);
    name->setPlaceholderText(QStringLiteral("short-answers"));
    name->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[A-Za-z0-9_ -]+")), name));
    layout->addWidget(name);
    layout->addWidget(new QLabel(QStringLiteral("Instructions sent with each prompt while it is ticked"), dialog));
    auto *text = new QPlainTextEdit(dialog);
    text->setMinimumHeight(110);
    text->setTabChangesFocus(true);
    text->setPlaceholderText(QStringLiteral("Answer in a few sentences, with no preamble."));
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, dialog);
    layout->addWidget(buttons);
    QPushButton *save = buttons->button(QDialogButtonBox::Save);
    save->setEnabled(false);
    save->setObjectName(QStringLiteral("primary"));
    buttons->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("plain"));
    for (QAbstractButton *button : buttons->buttons()) button->setIcon({}); // some systems add their own
    const auto check = [name, text, save] {
        save->setEnabled(!name->text().trimmed().isEmpty() && !text->toPlainText().trimmed().isEmpty());
    };
    connect(name, &QLineEdit::textChanged, dialog, check);
    connect(text, &QPlainTextEdit::textChanged, dialog, check);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::accepted, this, [this, name, text] {
        send({{"type", "addOption"}, {"name", name->text().simplified().replace(QLatin1Char(' '), QLatin1Char('-'))},
              {"text", text->toPlainText().trimmed()}});
    });
    dialog->resize(480, 320);
    dialog->open();
}

void ChatView::focusInput() { m_input->setFocus(); }

void ChatView::copy() {
    QWidget *focus = QApplication::focusWidget();
    if (focus == m_pane->trace()) return m_pane->copyTrace();
    if (m_pane->copyFile(focus)) return;
    if (auto *edit = qobject_cast<QPlainTextEdit *>(focus)) edit->copy();
    else if (auto *line = qobject_cast<QLineEdit *>(focus)) line->copy(); // the search box, or a preview's title
    else if (auto *view = qobject_cast<QTextEdit *>(focus)) view->copy();
    else if (auto *label = qobject_cast<QLabel *>(focus)) QApplication::clipboard()->setText(label->selectedText());
}

void ChatView::paste() {
    if (QApplication::focusWidget() == m_search) return m_search->paste();
    focusInput();
    m_input->paste();
}

void ChatView::selectAll() {
    QWidget *focus = QApplication::focusWidget();
    if (focus == m_pane->trace()) return m_pane->selectTrace();
    if (auto *view = qobject_cast<QTextEdit *>(focus)) view->selectAll();
    else if (focus == m_search) m_search->selectAll();
    else if (auto *text = qobject_cast<QPlainTextEdit *>(focus)) text->selectAll(); // the composer, or an open trace line
    else m_input->selectAll();
}

void ChatView::showPullRequest(const QJsonObject &pr) {
    m_prData = pr;
    m_pr->setProperty("pr", pr.toVariantMap());
    m_pr->setVisible(!pr.isEmpty());
    // Its title and branches are other people's text: never read as markup.
    m_pr->setToolTip(QStringLiteral("<p style='white-space:pre-wrap'>%1</p>")
                         .arg(pr.value("detail").toString().toHtmlEscaped()));
    m_pr->update();
    placePullRequest();
    writePullRequest();
}

void ChatView::placePullRequest() {
    if (!m_pr || m_pr->isHidden()) return;
    int taken = 40; // margins and spacing
    for (QWidget *w : m_header->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
        if (w != m_pr && w != m_title && w != m_project && !w->isHidden()) taken += w->sizeHint().width() + 8;
    }
    const int title = std::min(320, std::max(m_title->fontMetrics().horizontalAdvance(m_title->text()),
                                             m_project->fontMetrics().horizontalAdvance(m_project->text())));
    const bool inMiddle = m_headerTop->indexOf(m_pr) >= 0;
    const QFontMetrics metrics = m_pr->fontMetrics();
    const int card = 76 + std::max(metrics.horizontalAdvance(m_prData.value("number").toString() + QLatin1Char(' ')
                                                             + m_prData.value("title").toString()),
                                   metrics.horizontalAdvance(m_prData.value("line").toString())
                                       + (m_prData.contains("bots") ? 130 : 0));
    // In the middle only if little of it would be cut there, with some slack so that dragging a pane's edge
    // does not make it jump to and fro.
    const bool fits = m_header->width() - taken - title >= std::clamp(card, 240, 520) + (inMiddle ? 0 : 40);
    // The two share the row by what each has to say.
    const auto shareRow = [this, title, card] {
        m_headerTop->setStretch(1, std::max(1, title));
        m_headerTop->setStretch(m_headerTop->indexOf(m_pr), card);
    };
    if (fits == inMiddle) {
        if (fits) shareRow();
        return;
    }
    if (fits) {
        m_headerRows->removeWidget(m_pr);
        m_headerTop->insertWidget(2, m_pr); // after the sidebar button and the titles
        shareRow();
    } else {
        m_headerTop->removeWidget(m_pr);
        m_headerRows->addWidget(m_pr);
    }
}

void ChatView::writePullRequest() {
    if (m_prData.isEmpty()) return;
    const int room = std::max(40, m_pr->width() - 24);
    const auto cut = [this, room](const QString &text) { // "&" would mark a shortcut
        return m_pr->fontMetrics().elidedText(text.simplified(), Qt::ElideRight, room).replace(QLatin1Char('&'), QLatin1String("&&"));
    };
    const QString first = cut(m_prData.value("number").toString() + QStringLiteral("  ") + m_prData.value("title").toString());
    const QString text = first + QLatin1Char('\n') + cut(m_prData.value("line").toString());
    if (text != m_pr->text()) m_pr->setText(text);
}

// Shown while the conversation is above its end, at the corner of the part that can be seen.
void ChatView::placeToBottom() {
    if (!m_toBottom || !m_scroll) return;
    const QScrollBar *bar = m_scroll->verticalScrollBar();
    const QRect view = m_scroll->viewport()->geometry();
    m_toBottom->move(view.right() - m_toBottom->width() - 14, view.bottom() - m_toBottom->height() - 12);
    m_toBottom->setVisible(bar->maximum() > 0 && bar->value() < bar->maximum() - 24);
    m_toBottom->raise();
}

bool ChatView::eventFilter(QObject *obj, QEvent *e) {
    if (m_scroll && obj == m_scroll->viewport() && e->type() == QEvent::Resize) placeToBottom();
    if (obj == m_branch && e->type() == QEvent::Resize && !m_branchName.isEmpty()) elide(m_branch, m_branchName);
    if (obj == m_changes && e->type() == QEvent::MouseButtonRelease
        && static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton) {
        const QString folder = m_state.value("git").toObject().value("folder").toString();
        if (!folder.isEmpty()) emit diffRequested(folder);
        return true;
    }
    if (obj == m_header && e->type() == QEvent::Resize) placePullRequest();
    if (m_pr && obj == m_pr && e->type() == QEvent::Resize) writePullRequest();
    if (obj == m_sessions->viewport()
        && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick || e->type() == QEvent::MouseButtonRelease)
        && clickCross(static_cast<QMouseEvent *>(e)))
        return true;
    if (m_agent && obj == m_agent->view()->viewport()
        && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick || e->type() == QEvent::MouseButtonRelease)) {
        const auto *me = static_cast<QMouseEvent *>(e);
        const QModelIndex idx = m_agent->view()->indexAt(me->pos());
        const QString id = idx.data(Qt::UserRole).toString();
        if (idx.isValid() && !id.isEmpty() && AgentDelegate::toggleRect(m_agent->view()->visualRect(idx)).contains(me->pos())) {
            if (e->type() == QEvent::MouseButtonRelease && me->button() == Qt::LeftButton) {
                const bool next = !idx.data(AgentEnabledRole).toBool();
                m_agent->setItemData(idx.row(), next, AgentEnabledRole);
                m_agent->view()->viewport()->update();
                send({{"type", "agentEnabled"}, {"id", id}, {"on", next}});
            }
            return true;
        }
    }
    if (obj == m_title && e->type() == QEvent::MouseButtonDblClick) {
        renameShown();
        return true;
    }
    if (m_sessionTabs && obj == m_sessionTabs && e->type() == QEvent::MouseButtonDblClick) {
        const auto *me = static_cast<QMouseEvent *>(e);
        if (me->button() == Qt::LeftButton) {
            if (const int idx = m_sessionTabs->tabAt(me->position().toPoint()); idx >= 0) {
                renameTab(idx);
                return true;
            }
        }
    }
    if (m_rename && obj == m_rename) {
        const int key = e->type() == QEvent::KeyPress ? static_cast<QKeyEvent *>(e)->key() : 0;
        if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter) { // Escape must not stop the run
            finishRename(key != Qt::Key_Escape);
            focusInput();
            return true;
        }
        // Its own right-click menu takes the focus for a moment.
        if (e->type() == QEvent::FocusOut && static_cast<QFocusEvent *>(e)->reason() != Qt::PopupFocusReason)
            finishRename(true);
    }
    if (obj == m_search && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(e)->key();
        if (key == Qt::Key_Escape) { // it must not get as far as stopping the run
            m_search->clear();
            focusInput();
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            for (int i = 0; i < m_sessions->count(); ++i) {
                const QListWidgetItem *item = m_sessions->item(i);
                if (item->data(HeaderRole).toBool()) continue;
                send({{"type", "open"}, {"id", item->data(Qt::UserRole).toString()}});
                m_search->clear();
                focusInput();
                break;
            }
            return true;
        }
    }
    if (e->type() == QEvent::FocusIn) emit activated();
    if (e->type() == QEvent::Resize) {
        if (obj == m_title) elide(m_title, m_titleText);
        if (obj == m_project) elide(m_project, m_project->property("full").toString());
    }
    return QWidget::eventFilter(obj, e);
}

void ChatView::keyPressEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Escape && (m_voice == "recording" || m_voice == "transcribing")) {
        cancelVoice();
        return;
    }
    if (e->key() == Qt::Key_Escape && m_running) return send({{"type", "stop"}});
    QWidget::keyPressEvent(e);
}

void ChatView::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    if (m_confirm) m_confirm->setGeometry(rect());
    layoutForWidth();
}

// A split pane can be narrow: the sessions fold away and the pickers give up room before anything is cut.
void ChatView::setShell(std::function<QWidget *(const QString &, QWidget *)> make) {
    m_pane->setShell([this, make](QWidget *parent) {
        const QString repository = m_state.value("git").toObject().value("folder").toString();
        return make(repository.isEmpty() ? m_directory : repository, parent);
    });
    connect(m_pane->tabs(), &QTabWidget::currentChanged, this, [this] { layoutForWidth(); });
}

QWidget *ChatView::shell() const { return m_pane->shell(); }

void ChatView::openFile(const QString &path, int line, int column) { preview()->openFile(path, line, column); }

void ChatView::lookUp(const QString &name) { preview()->lookUp(name, codeDirectories()); }

QStringList ChatView::codeDirectories() const {
    QStringList dirs{m_state.value("git").toObject().value("folder").toString(), m_directory};
    dirs << CodeSearch::repositoryOf(m_directory);
    dirs.removeAll(QString());
    dirs.removeDuplicates();
    return dirs;
}

void ChatView::setLayoutOptions(const ChatLayoutOptions &options) {
    if (m_layoutOptions == options) return;
    m_layoutOptions = options;
    if (m_pane) m_pane->setLayoutOptions(options);
    layoutForWidth();
}

FilePreview *ChatView::preview() {
    if (m_preview) return m_preview;
    m_preview = new FilePreview(m_dark, this);
    m_preview->projectDirectory = [this] {
        if (!m_directory.isEmpty()) return m_directory;
        const QString dir = m_state.value("directory").toString();
        return !dir.isEmpty() ? dir : m_state.value("project").toString();
    };
    m_preview->openMedia = [this](const QString &path) {
        if (!QImageReader::imageFormat(path).isEmpty()) return previewImage(path);
        if (isMedia(path)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            return true;
        }
        return false;
    };
    m_preview->hide();
    connect(m_preview, &FilePreview::opened, this, [this] {
        if (!m_layoutOptions.showRightPane || !m_layoutOptions.allowFilePreviewTab) return;
        if (!m_pane->fileShown()) {
            if (m_pane->tabs()->indexOf(m_preview) < 0) m_paneBeforeFile = m_paneAsked;
            m_pane->showFile(m_preview);
        }
        m_paneAsked = true;
        m_sidebarAsked = false; // the last one asked for gets the room
        layoutForWidth();
    });
    connect(m_preview, &FilePreview::closeRequested, this, [this] {
        m_pane->closeFile();
        m_paneAsked = m_paneBeforeFile;
        layoutForWidth();
        focusInput();
    });
    connect(m_pane->tabs(), &QTabWidget::currentChanged, this, [this] { layoutForWidth(); });
    return m_preview;
}

void ChatView::layoutForWidth() {
    const bool allowPane = m_layoutOptions.showRightPane;
    const bool file = allowPane && m_layoutOptions.allowFilePreviewTab && m_pane->fileShown();
    // Too narrow to sit side by side: the file covers the conversation until it is closed.
    const bool cover = file && width() < 640;
    m_main->setVisible(!cover);
    if (cover) {
        m_sidebar->hide();
        m_pane->setMinimumWidth(0);
        m_pane->setMaximumWidth(QWIDGETSIZE_MAX);
        m_pane->setVisible(true);
        return;
    }
    // One width whichever tab is shown, the reader's own once they have dragged it.
    // As dragged, though never at the cost of the conversation's room.
    const int sideWidth = qBound(Sidebar::kMin, width() - 420, m_sidebarWidth ? m_sidebarWidth : int(Sidebar::kDefault));
    m_sidebar->setFixedWidth(sideWidth);
    // Until it is dragged it takes what the tab names need; a file being read gets more.
    m_pane->ensurePolished();
    const int names = qMax(280, m_pane->tabsWidth());
    int paneWidth = m_paneWidth ? qMax(names, qMin(m_paneWidth, width() - 420))
                    : file      ? qBound(names, width() * 34 / 100, qMax(names, 460))
                                : names;
    bool pane = allowPane && m_pane->hasContent() && width() >= 640
                && m_paneAsked.value_or(width() >= m_layoutOptions.paneThresholdPx);
    const bool wideEnoughForSidebar = width() >= m_layoutOptions.sidebarThresholdPx;
    bool sidebar = m_wantSidebar && wideEnoughForSidebar;
    // A dragged pane gives way to the sessions before either is hidden.
    if (pane && sidebar && m_paneWidth && width() - sideWidth - 420 >= 280) paneWidth = qMax(names, qMin(paneWidth, width() - sideWidth - 420));
    // The conversation keeps 420px; of the two side columns, one opened by hand wins.
    if (pane && sidebar && width() - paneWidth - sideWidth < 420) // one opened by itself gives way to the sessions
        (m_sidebarAsked || !m_paneAsked.value_or(false) ? pane : sidebar) = false;
    m_paneButton->setVisible(allowPane);
    m_pane->setFixedWidth(paneWidth);
    m_pane->setVisible(pane);
    if (pane && m_layoutOptions.allowTerminalTab) m_pane->startTerminal(false); // its tab may have been chosen while the pane was closed
    m_sidebar->setVisible(sidebar);
    if (m_sessionTabsBar) m_sessionTabsBar->setVisible(!sidebar);

    const int room = width() - (pane ? paneWidth : 0) - (sidebar ? sideWidth : 0);
    const bool narrow = room < 640;
    m_effort->setVisible(!narrow);
    m_model->setVisible(room >= 500);
    // In a very narrow pane the agent's name is cut short rather than drawn under the buttons beside it.
    const int most = room < 380 ? qBound(70, room - 210, 240) : 240;
    m_agent->setMinimumWidth(qMin(70, most)); // the style sheet would hold it at its contents
    m_agent->setMaximumWidth(most);
    m_optionsButton->setVisible(room >= 420);
    const bool git = !m_state.value("git").toObject().isEmpty();
    for (QPushButton *button : {m_pull, m_commit, m_push}) button->setVisible(git);
    m_gitMenu->setVisible(git && !sidebar);
    m_hint->setText(narrow ? QStringLiteral("Agents run with no permission checks")
                           : QStringLiteral("Agents run with no permission checks  ·  Shift+Enter for a new line  ·  Esc stops"));
}

void ChatView::setDark(bool dark) {
    if (dark == m_dark) return;
    m_dark = dark;
    for (ComboBox *box : {m_agent, m_model, m_effort}) box->setDark(dark);
    restyle();
    m_pane->showDiff();
    if (m_preview) m_preview->setDark(dark);
}

void ChatView::restyle() {
    const bool d = m_dark;
    const QString back = d ? "#0b0c0e" : "#ffffff", panel = d ? "#131417" : "#f6f7f9", field = d ? "#17181b" : "#ffffff",
                  edge = d ? "#2a2d34" : "#e2e8f0", text = d ? "#e5e7eb" : "#111827", muted = d ? "#8b919c" : "#64748b",
                  hover = d ? "#22242a" : "#e9edf2", picked = d ? "#25324d" : "#dbeafe", bubble = d ? "#2c4a86" : "#cfe0ff",
                  accent = d ? "#38bdf8" : "#0284c7",
                  // The box you type in stands clear of the page behind it.
                  compose = d ? "#24262e" : "#f3f5f8", composeEdge = d ? "#4a5060" : "#c3ccd9";
    QString sheet = QStringLiteral(
        "#chat, #page { background: @back; }"
        "QLabel { color: @text; font-size: 13px; background: transparent; }"
        "QLabel#muted { color: @muted; font-size: 12px; }"
        "QLabel#tool { color: @muted; font-size: 12px; font-family: Menlo, Consolas, monospace; }"
        "QLabel#title { font-size: 14px; font-weight: 600; }"
        "QLabel#empty { color: @muted; font-size: 15px; padding: 60px 10px; }"
        "QLabel#cardTitle { font-weight: 600; }"
        "QLabel#branch, QLabel#uncommitted { color: @muted; font-size: 12px; padding: 0 2px; }"
        "#sidebar { background: @panel; border-right: 1px solid @edge; }"
        "#sessionTabsBar { background: @panel; border-bottom: 1px solid @edge; }"
        "QTabBar#sessionTabs { background: transparent; }"
        "QTabBar#sessionTabs::tab { background: transparent; color: @muted; padding: 5px 8px; margin-right: 2px; border: none; border-bottom: 2px solid transparent; font-size: 12px; max-width: 170px; }"
        "QTabBar#sessionTabs::tab:hover { background: @hover; color: @text; border-top-left-radius: 6px; border-top-right-radius: 6px; }"
        "QTabBar#sessionTabs::tab:selected { background: @back; color: @text; border-bottom-color: @accent; border-top-left-radius: 6px; border-top-right-radius: 6px; }"
        "QToolButton#sessionTabClose { background: transparent; border: none; border-radius: 4px; color: @muted; font-size: 12px; padding: 0; }"
        "QToolButton#sessionTabClose:hover { background: @hover; color: @text; }"
        "QToolButton#newSessionTab, QToolButton#historyButton { background: transparent; border: 1px solid transparent; border-radius: 6px; color: @muted; font-size: 12px; padding: 3px 7px; }"
        "QToolButton#newSessionTab:hover, QToolButton#historyButton:hover { background: @hover; color: @text; }"
        "QToolButton#scrollToBottom { background: @field; color: @text; border: 1px solid @edge; border-radius: 15px; font-size: 15px; padding: 0; }"
        "QToolButton#scrollToBottom:hover { background: @hover; }"
        "#header { background: @back; border-bottom: 1px solid @edge; }"
        "QTextBrowser { background: transparent; color: @text; font-size: 13px; selection-background-color: #2563eb; selection-color: #ffffff; }"
        "QTextBrowser#diff { font-family: Menlo, Consolas, monospace; font-size: 12px; }"
        "QLineEdit#search { background: @field; border: 1px solid @edge; border-radius: 7px; color: @text; font-size: 13px; padding: 5px 6px; }"
        "QLineEdit#search:focus { border-color: @accent; }"
        "QPushButton#earlier { background: transparent; border: 1px solid @edge; border-radius: 6px; color: @text; padding: 4px 12px; margin: 4px 0; }"
        "QPushButton#earlier:hover { border-color: @accent; color: @text; }"
        "QToolButton#copyCode { background: @field; border: 1px solid @edge; border-radius: 6px; color: @text; font-size: 11px; padding: 2px 8px; }"
        "QToolButton#copyCode:hover { border-color: @accent; }"
        "QTextEdit#askDetail { background: @field; border: 1px solid @edge; border-radius: 6px; color: @text; font-family: Menlo, Consolas, monospace; font-size: 12px; }"
        "QLineEdit#rename { background: @field; border: 1px solid @accent; border-radius: 6px; color: @text; font-size: 13px; padding: 3px 6px; }"
        "QListWidget { background: transparent; border: none; color: @text; font-size: 13px; outline: 0; }"
        "QListWidget::item { padding: 7px 8px; border-radius: 6px; }"
        "QListWidget::item:hover { background: @hover; }"
        "QListWidget::item:selected { background: @picked; color: @text; }"
        "QListWidget#commands { background: @field; border: 1px solid @edge; border-radius: 9px; padding: 4px; }"
        "#composer { background: @compose; border: 1px solid @composeEdge; border-radius: 12px; }"
        "#composer[shell=\"true\"] { border: 1.5px solid #d97706; }"
        "#composer[shell=\"true\"] QPlainTextEdit { font-family: Menlo, Consolas, monospace; font-size: 13px; }"
        "QLabel#shellBadge { color: #d97706; font-size: 11px; font-weight: 600; }"
        "QLabel#voiceBadge { color: @accent; font-size: 11px; font-weight: 600; }"
        "QLabel#voiceBadge[recording=\"true\"] { color: #ef4444; }"
        "#shellCard { background: @panel; border: 1px solid @edge; border-left: 3px solid #d97706; border-radius: 10px; }"
        "QLabel#shellCmd { color: @text; font-family: Menlo, Consolas, monospace; font-size: 12px; font-weight: 600; }"
        "QLabel#shellStatus { color: #d97706; font-size: 11px; font-weight: 600; }"
        "QLabel#shellStatus[ok=\"true\"] { color: #16a34a; }"
        "QLabel#shellStatus[ok=\"false\"] { color: #dc2626; }"
        "QPlainTextEdit#shellOutput { background: @field; border: 1px solid @edge; border-radius: 6px; padding: 4px 6px; color: @text; font-family: Menlo, Consolas, monospace; font-size: 11px; }"
        "QPushButton#primary[shell=\"true\"] { background: #d97706; }"
        "QPushButton#primary[shell=\"true\"]:hover { background: #b45309; }"
        "QPlainTextEdit { background: transparent; border: none; color: @text; font-size: 14px; selection-background-color: #2563eb; }"
        "#scrim { background: rgba(0, 0, 0, 110); }"
        "#confirm { background: @panel; border: 1px solid @edge; border-radius: 12px; }"
        "QLabel#detail { color: @muted; }"
        "#card { background: @panel; border: 1px solid @edge; border-radius: 10px; }"
        "#errorCard { background: @panel; border: 1px solid #dc2626; border-radius: 10px; }"
        "#bubble { background: @bubble; border-radius: 12px; }"
        "QToolButton#copyUserMessage { background: transparent; border: none; border-radius: 5px; padding: 0; }"
        "QToolButton#copyUserMessage:hover { background: @copyHover; }"
        "#queued { background: @hover; border: 1px solid @edge; border-radius: 12px; }"
        "#queued QToolButton { padding: 3px 4px; min-width: 14px; }"
        "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 7px; color: @muted; font-size: 13px; padding: 5px 8px; }"
        "QToolButton:hover { background: @hover; color: @text; }"
        "QPushButton#primary { background: #2563eb; color: #ffffff; border: none; border-radius: 7px; padding: 7px 16px; font-weight: 600; }"
        "QPushButton#primary:hover { background: #1d4ed8; }"
        "QDialog#addOption { background: @panel; }"
        "#addOption QLabel { color: @text; font-size: 13px; font-weight: 600; }"
        "#addOption QLineEdit, #addOption QPlainTextEdit { background: @compose; border: 1px solid @composeEdge; border-radius: 8px; color: @text; font-size: 13px; padding: 7px 9px; selection-background-color: #2563eb; }"
        "#addOption QLineEdit:focus, #addOption QPlainTextEdit:focus { border-color: @accent; }"
        "QPushButton#plain[git=\"true\"] { padding: 6px 2px; }"
        "#addOption QPushButton { min-width: 64px; }"
        "#addOption QPushButton#primary:disabled { background: @hover; color: @muted; }"
        "QPushButton#prCard { background: rgba(59, 130, 246, 0.08); border: 1px solid rgba(59, 130, 246, 0.45); "
        "border-radius: 8px; padding: 6px 10px; font-size: 12px; }"
        "QPushButton#prCard:hover { background: rgba(59, 130, 246, 0.16); border-color: #3b82f6; }"
        "QToolButton#mic { background: transparent; border: 1px solid @edge; border-radius: 15px; padding: 0; }"
        "QToolButton#attach { background: @edge; border: none; border-radius: 15px; padding: 0; }"
        "QToolButton#attach:hover { background: @hover; }"
        "QToolButton#options { padding: 5px 4px; }"
        "QToolButton#prRefresh { background: transparent; border: none; border-radius: 5px; padding: 0; }"
        "QToolButton#prRefresh:hover { background: @hover; }"
        "QToolButton#mic:hover { border-color: @accent; }"
        "QToolButton#mic[recording=\"true\"] { background: #dc2626; border-color: #dc2626; }"
        "QPushButton#plain, QPushButton#newChat, QPushButton#undoRemove { background: transparent; color: @text; border: 1px solid @edge; border-radius: 7px; padding: 6px 12px; }"
        "QPushButton#plain:hover, QPushButton#newChat:hover, QPushButton#undoRemove:hover { background: @hover; border-color: @accent; }"
        "QPushButton#file { background: @hover; border: none; border-radius: 6px; color: @text; text-align: left; padding: 4px 6px; font-family: Menlo, Consolas, monospace; font-size: 12px; }"
        "QPushButton#file:hover { background: @edge; }"
        "QPushButton#steps { background: transparent; border: none; border-radius: 6px; color: @muted; text-align: left; padding: 3px 4px; font-size: 12px; }"
        "QPushButton#steps:hover { background: @hover; color: @text; }"
        "#pane { background: @panel; border-left: 1px solid @edge; }"
        "#pane QTabWidget::pane { border: none; }"
        "#pane QTabBar::tab { background: transparent; color: @muted; padding: 5px 9px; border: none; border-bottom: 2px solid transparent; font-size: 12px; }"
        "#pane QTabBar::tab:selected { color: @text; border-bottom-color: @accent; }"
        "#pane QListWidget { font-size: 12px; }"
        "#pane QListWidget#paneTrace { font-family: Menlo, Consolas, monospace; font-size: 11px; }"
        "#pane QListWidget::item { padding: 4px 6px; }"
        "#pane QListWidget#paneMedia::item { padding: 4px; border-radius: 8px; }"
        "#turns { background: transparent; }"
        "#paneActivity { background: transparent; }"
        "#turn { background: @back; border: 1px solid @edge; border-radius: 9px; }"
        "#turn:hover { border-color: @accent; }"
        "QLabel#turnMessage { font-size: 12px; font-weight: 600; }"
        "QLabel#turnReply { font-size: 12px; color: @muted; }"
        "QToolButton#turnChevron, QToolButton#turnOpen { background: transparent; border: none; border-radius: 6px; padding: 0; }"
        "QToolButton#turnOpen { border: 1px solid @edge; }"
        "QToolButton#turnChevron:hover, QToolButton#turnOpen:hover { background: @hover; }"
        "#pane QListWidget#paneTrace::item { padding: 0; border-radius: 6px; }"
        "QLabel#traceCount { color: @muted; font-size: 11px; }"
        "QToolButton#traceOrder { background: transparent; border: 1px solid @edge; border-radius: 6px; color: @muted; font-size: 11px; padding: 2px 8px; }"
        "QToolButton#traceOrder:hover { border-color: @accent; color: @text; }"
        "#pane QSplitter::handle { background: @edge; height: 1px; }"
        "#paneTrace QPlainTextEdit { background: @field; color: @text; border: none; border-radius: 6px; padding: 0 0 0 7px; "
        "font-family: Menlo, Consolas, monospace; font-size: 11px; selection-background-color: #2563eb; selection-color: #ffffff; }"
        "QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }"
        "QScrollBar::handle:vertical { background: @edge; border-radius: 3px; min-height: 30px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { height: 0; background: none; }"
        "QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }"
        "QScrollBar::handle:horizontal { background: @edge; border-radius: 3px; min-width: 30px; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal, QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { width: 0; background: none; }");
    const std::pair<const char *, QString> colors[] = {{"@back", back}, {"@panel", panel}, {"@field", field}, {"@edge", edge},
        {"@text", text}, {"@composeEdge", composeEdge}, {"@compose", compose}, {"@muted", muted}, {"@hover", hover}, {"@picked", picked}, {"@bubble", bubble}, {"@copyHover", d ? "rgba(255, 255, 255, 0.14)" : "rgba(0, 0, 0, 0.08)"}, {"@accent", accent}};
    for (const auto &[name, color] : colors) sheet.replace(QLatin1String(name), color);
    setStyleSheet(TextFont::apply(sheet));
    m_fontApplied = TextFont::chosenFamily + QString::number(TextFont::chosenSize);
}

void ChatView::applyFont() {
    if (m_preview) m_preview->applyFont();
    if (m_fontApplied == TextFont::chosenFamily + QString::number(TextFont::chosenSize)) return;
    restyle();
    for (QTextBrowser *browser : findChildren<QTextBrowser *>())
        if (auto *message = dynamic_cast<ChatText *>(browser); message && message->objectName() != QLatin1String("diff"))
            message->reshow();
}
