#include <QScrollBar>
#include <QToolButton>
#include <QMessageBox>
#include "AutoscrollController.h"
#include "ChatHost.h"
#include "ChatPane.h"
#include "ChatView.h"
#include "LiveVoice.h"
#include "CheckStyle.h"
#include "ShiftWheel.h"
#include "FilePreview.h"
#include "TextFont.h"
#include <QDesktopServices>
#include <QDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QTabWidget>
#include <QFile>
#include <QTemporaryDir>
#include <QTextCursor>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QProcess>
#include <QStyleOptionButton>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QUuid>
#include <QScrollArea>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTextBrowser>

class ChatViewTest : public QObject {
    Q_OBJECT
    QStringList m_urls;

public slots:
    void openedUrl(const QUrl &url) { m_urls << url.toString(); }

private:

    static QString transcript(const ChatView &chat) {
        QString all;
        for (const QTextBrowser *text : chat.findChildren<QTextBrowser *>()) all += text->toPlainText() + QLatin1Char('\n');
        return all;
    }
    static QJsonObject item(const char *kind, const QString &body, bool aside = false) {
        return {{"type", "item"}, {"item", QJsonObject{{"kind", kind}, {"body", body}, {"title", body}, {"aside", aside}}}};
    }
    static QJsonObject delta(const QString &text) { return {{"type", "delta"}, {"text", text}}; }
    // A connected pair: the chat reads and writes chatEnd, and the program end reads what the chat sent.
    static void connectPair(QLocalServer &server, QLocalSocket &program, QLocalSocket *&chatEnd) {
        const QString name = QStringLiteral("cvt-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        QVERIFY(server.listen(name));
        program.connectToServer(name);
        QVERIFY(server.waitForNewConnection(3000));
        chatEnd = server.nextPendingConnection();
        QVERIFY(chatEnd);
        chatEnd->setParent(&server);
        QVERIFY(program.waitForConnected(3000));
        QCOMPARE(chatEnd->state(), QLocalSocket::ConnectedState);
    }
    // Every message the chat has written to the program so far.
    static QList<QJsonObject> written(QLocalSocket &program) {
        QByteArray data = program.readAll();
        while (program.waitForReadyRead(50)) data += program.readAll();
        QList<QJsonObject> out;
        for (const QByteArray &line : data.split('\n'))
            if (!line.isEmpty()) out << QJsonDocument::fromJson(line).object();
        return out;
    }
    static int sendsIn(const QList<QJsonObject> &messages) {
        int n = 0;
        for (const QJsonObject &m : messages) n += m.value("type").toString() == QLatin1String("send");
        return n;
    }

private slots:
    void aMiddleClickScrollsUntilTheNextOne() {
        QLocalSocket socket;
        ChatView chat(&socket, true);
        chat.resize(900, 500);
        chat.show();
        for (int i = 0; i < 40; ++i)
            chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "assistant"}, {"body", QStringLiteral("Reply %1").arg(i)}}}});
        QScrollArea *area = nullptr; // the conversation, once it is laid out
        QTRY_VERIFY([&] {
            for (QScrollArea *one : chat.findChildren<QScrollArea *>())
                if (one->verticalScrollBar()->maximum() > 0) area = one;
            return area != nullptr;
        }());
        QScrollBar *bar = area->verticalScrollBar();
        bar->setValue(bar->maximum() / 2);
        // On a message, which is a widget of its own inside the conversation.
        QTextBrowser *message = nullptr;
        for (QTextBrowser *one : area->findChildren<QTextBrowser *>())
            if (!one->visibleRegion().isEmpty()) message = one;
        QVERIFY(message);
        const QPoint at = message->viewport()->visibleRegion().boundingRect().center();
        QTest::mouseClick(message->viewport(), Qt::MiddleButton, {}, at);
        auto *scrolling = area->findChild<AutoscrollController *>();
        QVERIFY(scrolling && scrolling->isActive());

        const int from = bar->value();
        const QPointF away = area->viewport()->mapFromGlobal(message->viewport()->mapToGlobal(at)) + QPointF(0, 120);
        QMouseEvent move(QEvent::MouseMove, away, area->viewport()->mapToGlobal(away), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(area->viewport(), &move);
        QTRY_VERIFY(bar->value() != from);

        QTest::mouseClick(message->viewport(), Qt::MiddleButton, {}, at);
        QVERIFY(!scrolling->isActive());
        const int stopped = bar->value();
        QTest::qWait(100);
        QCOMPARE(bar->value(), stopped);
    }

    // A connected chat with the compactor offered, and a long paste in its box.
    static QJsonObject compactState() {
        return {{"type", "state"}, {"compactModels", QJsonArray{QJsonObject{{"id", ""}, {"label", "Default cheap model"}}}}};
    }
    static QString longPaste() {
        QStringList lines;
        for (int i = 0; i < 40; ++i) lines << QStringLiteral("at frame %1").arg(i);
        return lines.join(QLatin1Char('\n'));
    }

    void aLongPasteCompactsOnSendAndSendsWhatIsKept() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(compactState());
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        const QString body = longPaste();
        QApplication::clipboard()->setText(body);
        input->paste();
        QVERIFY(written(program).isEmpty()); // nothing is asked for until it is sent

        QTest::keyClick(input, Qt::Key_Return);
        const auto asked = written(program);
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().value("type").toString(), QStringLiteral("compact"));
        QCOMPARE(asked.first().value("text").toString(), body);
        QVERIFY(input->toPlainText().isEmpty()); // composer cleared immediately; compaction lives on the blue bubble
        QVERIFY(chat.findChild<QWidget *>(QStringLiteral("compactBubbleStatus")));
        QCOMPARE(chat.findChildren<QTextBrowser *>(QStringLiteral("user")).size(), 1);

        chat.receive({{"type", "compacted"}, {"id", asked.first().value("id")}, {"text", "at frame 0"}});
        const auto sent = written(program);
        QCOMPARE(sendsIn(sent), 1);
        QCOMPARE(sent.last().value("text").toString(), QStringLiteral("at frame 0"));
        const auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1); // one bubble, updated in place
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("at frame 0"));
    }

    void aFailedCompactionSendsTheWholePasteWithANote() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(compactState());
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        const QString body = longPaste();
        QApplication::clipboard()->setText(body);
        input->paste();
        QTest::keyClick(input, Qt::Key_Return);
        const auto asked = written(program);
        QCOMPARE(asked.size(), 1);

        chat.receive({{"type", "compacted"}, {"id", asked.first().value("id")}, {"text", ""}, {"error", "No answer."}});
        const auto sent = written(program);
        QCOMPARE(sendsIn(sent), 1);
        QCOMPARE(sent.last().value("text").toString(), body); // as it was
        QVERIFY(chat.findChild<QLabel *>(QStringLiteral("compactFailed")));
    }

    void cancellingACompactionSendsNothingKeepsTheBoxAndIgnoresALateAnswer() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(compactState());
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        QApplication::clipboard()->setText(longPaste());
        input->paste();
        QTest::keyClick(input, Qt::Key_Return);
        const auto asked = written(program);
        QCOMPARE(asked.size(), 1);
        auto *cancel = chat.findChild<QPushButton *>(QStringLiteral("cancelCompact"));
        QVERIFY(cancel && !cancel->isHidden());

        cancel->click();
        QVERIFY(input->toPlainText().contains(QStringLiteral("[Pasted text #1")));
        QCOMPARE(sendsIn(written(program)), 0);

        chat.receive({{"type", "compacted"}, {"id", asked.first().value("id")}, {"text", "late"}});
        QVERIFY(written(program).isEmpty());
        QVERIFY(input->toPlainText().contains(QStringLiteral("[Pasted text #1")));

        // The paste is asked about again on the next send, since the last one did not finish.
        QTest::keyClick(input, Qt::Key_Return);
        const auto again = written(program);
        QCOMPARE(again.size(), 1);
        QCOMPARE(again.first().value("type").toString(), QStringLiteral("compact"));
    }

    void switchingSessionDuringACompactionSendsNothingAndTheTagStillExpands() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        const QJsonArray sessions{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                                  QJsonObject{{"id", "b"}, {"title", "second"}, {"open", true}}};
        chat.receive(compactState());
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(list && input);
        const QString body = longPaste();
        QApplication::clipboard()->setText(body);
        input->paste();
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(written(program).size(), 1); // the compaction is asked for

        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QCOMPARE(sendsIn(written(program)), 0);
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "second"}, {"sessions", sessions}});
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        QCOMPARE(sendsIn(written(program)), 0);
    }

    void textTypedInANewChatSurvivesTheHostNamingIt() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        const QJsonArray sessions{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}};
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        auto *newChat = chat.findChild<QPushButton *>(QStringLiteral("newChat"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(newChat && input);
        newChat->click();
        input->setPlainText(QStringLiteral("hello new"));
        const QJsonArray named{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                               QJsonObject{{"id", "b"}, {"title", "hello new"}, {"open", true}}};
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "hello new"}, {"sessions", named}});
        QCOMPARE(input->toPlainText(), QStringLiteral("hello new"));
    }

    void aLongPasteCollapsesIntoATagAndExpandsOnSend() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        QPlainTextEdit *input = nullptr;
        for (auto *one : chat.findChildren<QPlainTextEdit *>())
            if (!one->isReadOnly()) input = one;
        QVERIFY(input);

        // Short paste stays inline.
        QApplication::clipboard()->setText(QStringLiteral("line 1\nline 2\nline 3"));
        input->paste();
        QCOMPARE(input->toPlainText(), QStringLiteral("line 1\nline 2\nline 3"));
        input->clear();

        // Multi-line paste (>= 6 lines) collapses to a bracketed tag and expands on send.
        QStringList multi;
        for (int i = 1; i <= 8; ++i) multi << QStringLiteral("row %1").arg(i);
        const QString multiText = multi.join(QLatin1Char('\n'));
        input->setPlainText(QStringLiteral("check "));
        input->moveCursor(QTextCursor::End);
        QApplication::clipboard()->setText(multiText);
        input->paste();
        QCOMPARE(input->toPlainText(), QStringLiteral("check [Pasted text #1 +7 lines] "));

        // Second paste (long single line >= 500 chars) gets #2 with char count.
        const QString longLine = QString(600, QLatin1Char('x'));
        QApplication::clipboard()->setText(longLine);
        input->paste();
        QCOMPARE(input->toPlainText(), QStringLiteral("check [Pasted text #1 +7 lines] [Pasted text #2 (600 chars)] "));

        // Backspace removes the second tag as one unit.
        QTest::keyClick(input, Qt::Key_Backspace);
        QCOMPARE(input->toPlainText(), QStringLiteral("check [Pasted text #1 +7 lines] "));

        // Clicking the tag opens a preview dialog with the full text.
        QTextCursor c(input->document());
        c.setPosition(10); // inside "[Pasted text #1 +7 lines]"
        const QPoint inside = input->cursorRect(c).center();
        QTest::mouseClick(input->viewport(), Qt::LeftButton, Qt::NoModifier, inside);
        auto *preview = chat.findChild<QDialog *>(QStringLiteral("pastePreview"));
        QVERIFY(preview);
        auto *previewText = preview->findChild<QPlainTextEdit *>();
        QVERIFY(previewText);
        QCOMPARE(previewText->toPlainText(), multiText);
        preview->close();

        // Submitting expands the tag to the full pasted text.
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject msg = sent.takeLast().at(0).value<QJsonObject>();
        QCOMPARE(msg.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(msg.value("text").toString(), QStringLiteral("check ") + multiText);
        QVERIFY(input->toPlainText().isEmpty());
    }

    void backticksShowAsCodeInWhatYouSent() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(item("user", "`run` it\n# not *a* heading ` alone\n```\nmake  all\n\nmake test\n```"));
        auto *message = chat.findChild<QTextBrowser *>(QStringLiteral("user"));
        QVERIFY(message);
        const auto check = [message] {
            QTextDocument *doc = message->document();
            QCOMPARE(doc->toPlainText(), QStringLiteral("run it\n# not *a* heading ` alone\nmake  all\n\nmake test"));
            QCOMPARE(doc->documentMargin(), 0.0);
            const auto fixedAt = [doc](int at) {
                QTextCursor cursor(doc);
                cursor.setPosition(at + 1);
                return cursor.charFormat().fontFixedPitch();
            };
            QVERIFY(fixedAt(0));
            QVERIFY(!fixedAt(4));
            QVERIFY(!doc->findBlockByNumber(1).blockFormat().hasProperty(QTextFormat::BlockCodeFence));
            for (int i = 2; i < 5; ++i)
                QVERIFY(doc->findBlockByNumber(i).blockFormat().hasProperty(QTextFormat::BlockCodeFence));
        };
        check();
        TextFont::set({}, 18); // laid out again
        chat.applyFont();
        QTRY_COMPARE(message->fontInfo().pixelSize(), 18);
        check();
        TextFont::set({}, 0);

        chat.receive(item("user", "```npm run build -- --watch```"));
        const auto all = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(all.size(), 2);
        QTextBrowser *command = all.last();
        QCOMPARE(command->toPlainText(), QStringLiteral("npm run build -- --watch"));
        QTRY_VERIFY(command->viewport()->width() > 100);
        QTest::qWait(50);
        QCOMPARE(command->document()->begin().layout()->lineCount(), 1); // the bubble is measured in the code's font
    }

    void typedWordsAreNeverTakenForAFence() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.receive(item("user", "```npm run build\nnpm test```"));
        chat.receive(item("user", "```\n```"));
        const auto all = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(all.size(), 2);
        QCOMPARE(all[0]->toPlainText(), QStringLiteral("```npm run build\nnpm test```"));
        QCOMPARE(all[1]->toPlainText(), QStringLiteral("```\n```"));
    }

    void aQuoteTypedOverASelectionGoesAroundIt() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        auto *input = chat.findChild<QPlainTextEdit *>();
        const auto select = [input](int from, int to) {
            QTextCursor cursor = input->textCursor();
            cursor.setPosition(from);
            cursor.setPosition(to, QTextCursor::KeepAnchor);
            input->setTextCursor(cursor);
        };
        for (const char mark : {'`', '"', '\''}) {
            input->setPlainText("fix this word");
            select(4, 8);
            QTest::keyClick(input, mark);
            QCOMPARE(input->toPlainText(), QStringLiteral("fix %1this%1 word").arg(QLatin1Char(mark)));
            QCOMPARE(input->textCursor().selectedText(), QStringLiteral("this"));
            input->undo();
            QCOMPARE(input->toPlainText(), QStringLiteral("fix this word"));
        }
        input->setPlainText("run make\nmake test now");
        select(4, 18);
        for (int i = 0; i < 3; ++i) QTest::keyClick(input, '`');
        QCOMPARE(input->toPlainText(), QStringLiteral("run \n```\nmake\nmake test\n```\n now"));
        QCOMPARE(input->textCursor().selectedText(), QStringLiteral("make") + QChar(0x2029) + QStringLiteral("make test"));
    }

    void theBackticksAreHiddenOnceClosed() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        const auto hidden = [input](int line, int at) {
            for (const auto &range : input->document()->findBlockByNumber(line).layout()->formats())
                if (at >= range.start && at < range.start + range.length && range.format.foreground().color().alpha() == 0) return true;
            return false;
        };
        QTest::keyClicks(input, "a `b");
        QVERIFY(!hidden(0, 2));
        QTest::keyClicks(input, "` c");
        QVERIFY(hidden(0, 2));
        QVERIFY(!hidden(0, 3));
        QVERIFY(hidden(0, 4));
        QCOMPARE(input->toPlainText(), QStringLiteral("a `b` c"));
        input->setPlainText("```\nx");
        QVERIFY(!hidden(0, 0));
        input->moveCursor(QTextCursor::End);
        QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClicks(input, "```");
        QVERIFY(hidden(0, 0));
        QVERIFY(hidden(2, 0));
        QTest::keyClick(input, Qt::Key_Backspace);
        QVERIFY(!hidden(0, 0));
    }

    void theArrowsGoThroughWhatWasSent() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        chat.receive(item("user", "first"));
        chat.receive(item("user", "second\nline"));
        QTest::keyClicks(input, "draft");
        QTest::keyClick(input, Qt::Key_Up);
        QCOMPARE(input->toPlainText(), QStringLiteral("second\nline"));
        QTest::keyClick(input, Qt::Key_Up); // first to the line above
        QCOMPARE(input->toPlainText(), QStringLiteral("second\nline"));
        QTest::keyClick(input, Qt::Key_Up);
        QCOMPARE(input->toPlainText(), QStringLiteral("first"));
        QTest::keyClick(input, Qt::Key_Up);
        QCOMPARE(input->toPlainText(), QStringLiteral("first"));
        QTest::keyClick(input, Qt::Key_Down);
        QCOMPARE(input->toPlainText(), QStringLiteral("second\nline"));
        QTest::keyClick(input, Qt::Key_Down);
        QCOMPARE(input->toPlainText(), QStringLiteral("draft"));
        input->setPlainText("/compact"); // a command is not shown in the chat, and still comes back
        QTest::keyClick(input, Qt::Key_Escape);
        QTest::keyClick(input, Qt::Key_Return);
        QTest::keyClick(input, Qt::Key_Up);
        QCOMPARE(input->toPlainText(), QStringLiteral("/compact"));
    }

    void codeInAListItemLeavesTheRestOfTheList() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.receive(delta("1. Run:\n   ```\n   git push\n   ```\n2. Tell me:\n   ```\n   Good\n   ```\n3. Ask"));
        QTRY_VERIFY(transcript(chat).contains("Ask"));
        int code = 0;
        for (QTextBrowser *text : chat.findChildren<QTextBrowser *>())
            for (QTextBlock b = text->document()->begin(); b.isValid(); b = b.next())
                if (b.blockFormat().hasProperty(QTextFormat::BlockCodeFence)) {
                    ++code;
                    QVERIFY2(b.text() == QLatin1String("git push") || b.text() == QLatin1String("Good"), qPrintable(b.text()));
                }
        QCOMPARE(code, 2);
    }

    void aSentPictureKeepsItsTag() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(item("user", "look at [Image: shot.png] please\n\nAttached: /tmp/x/shot.png, /tmp/x/notes.txt"));
        auto *message = chat.findChild<QTextBrowser *>(QStringLiteral("user"));
        QVERIFY(message);
        QCOMPARE(message->toPlainText(), QStringLiteral("look at [Image #1] please\n\nAttached: /tmp/x/notes.txt"));
        QTextCursor tag = message->document()->find(QStringLiteral("[Image #1]"));
        QCOMPARE(tag.charFormat().foreground().color(), QColor("#8cc4ff"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        QTest::keyClick(input, Qt::Key_Up);
        QCOMPARE(input->toPlainText(), QStringLiteral("look at  please\n\nAttached: /tmp/x/notes.txt"));
    }

    void enterSendsAndShiftEnterDoesNot() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        QSignalSpy sent(&chat, &ChatView::sent);
        auto *input = chat.findChild<QPlainTextEdit *>();
        QTest::keyClicks(input, "one");
        QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClicks(input, "two");
        QCOMPARE(sent.count(), 0);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(message.value("text").toString(), QStringLiteral("one\ntwo"));
        QVERIFY(input->toPlainText().isEmpty());
    }

    void theReplyStaysInOnePieceAroundAnAside() {
        ChatView chat(nullptr, true);
        chat.receive(delta("The first "));
        chat.receive(item("card", "help", true)); // the answer to a command
        chat.receive(delta("half."));
        QTRY_VERIFY(transcript(chat).contains("The first half."));
        chat.receive(item("tool", "Edit file.txt")); // the agent's own: the next text is new
        chat.receive(delta("After."));
        QTRY_VERIFY(transcript(chat).contains("After."));
        QVERIFY(!transcript(chat).contains("half.After."));
        chat.receive({{"type", "reset"}, {"items", QJsonArray{}}});
        QTRY_VERIFY(!transcript(chat).contains("The first"));
    }

    void slashOffersCommandsAndEnterRunsOne() {
        ChatView chat(nullptr, false);
        chat.resize(900, 600);
        chat.receive({{"type", "state"}, {"commands", QJsonArray{"new", "review", "resume"}}});
        QSignalSpy sent(&chat, &ChatView::sent);
        auto *input = chat.findChild<QPlainTextEdit *>();
        auto *commands = chat.findChild<QListWidget *>(QStringLiteral("commands"));
        QTest::keyClicks(input, "/re");
        QCOMPARE(commands->count(), 2);
        QTest::keyClick(input, Qt::Key_Down);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.at(0).at(0).toJsonObject().value("text").toString(), QStringLiteral("/resume"));
    }

    void stopAndAnswer() {
        ChatView chat(nullptr, true);
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "state"}, {"running", true}});
        QTest::keyClick(chat.findChild<QPlainTextEdit *>(), Qt::Key_Escape);
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("type").toString(), QStringLiteral("stop"));
        chat.receive({{"type", "ask"}, {"question", "Run with AGY?"}});
        for (QPushButton *button : chat.findChildren<QPushButton *>()) {
            if (button->text() == "Run") button->click();
        }
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("yes").toBool(), true);
    }

    void aReplyCannotReadFiles() {
        ChatView chat(nullptr, true);
        chat.receive(item("assistant", "![x](file:///etc/hosts)"));
        auto *text = chat.findChild<QTextBrowser *>();
        QVERIFY(text);
        const QVariant got = text->document()->resource(QTextDocument::ImageResource, QUrl("file:///etc/hosts"));
        QCOMPARE(got.value<QImage>().size(), QSize(1, 1)); // the blank one, not the file
    }

    void gitButtonsFollowTheProgram() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        QSignalSpy sent(&chat, &ChatView::sent);
        QSignalSpy commit(&chat, &ChatView::commitRequested);
        const auto button = [&chat](const char *name) {
            for (QPushButton *b : chat.findChildren<QPushButton *>())
                if (b->accessibleName() == QLatin1String(name)) return b;
            return static_cast<QPushButton *>(nullptr);
        };
        chat.receive({{"type", "state"}});
        QVERIFY(button("pull")->isHidden()); // no repository, or a program that cannot
        chat.receive({{"type", "state"}, {"git", QJsonObject{{"folder", "/tmp/p"}, {"action", ""}}}});
        button("pull")->click();
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("action").toString(), QStringLiteral("pull"));
        button("commit")->click();
        QCOMPARE(commit.takeFirst().at(0).toString(), QStringLiteral("/tmp/p"));
        QSignalSpy diff(&chat, &ChatView::diffRequested);
        auto *changes = chat.findChild<QLabel *>(QStringLiteral("uncommitted"));
        QVERIFY(changes);
        QTest::mouseClick(changes, Qt::LeftButton);
        QCOMPARE(diff.count(), 1);
        QCOMPARE(diff.takeFirst().at(0).toString(), QStringLiteral("/tmp/p"));
        chat.receive({{"type", "state"}, {"git", QJsonObject{{"folder", "/tmp/p"}, {"action", "push"}}}});
        QVERIFY(!button("commit")->isEnabled());
        const int width = button("push")->sizeHint().width();
        QVERIFY(button("push")->findChild<QWidget *>("spinner")); // turning, at the size it had
        QVERIFY(!button("pull")->findChild<QWidget *>("spinner"));
        chat.receive({{"type", "state"}, {"git", QJsonObject{{"folder", "/tmp/p"}, {"action", ""}}}});
        QVERIFY(!button("push")->findChild<QWidget *>("spinner") && button("push")->isEnabled());
        QCOMPARE(button("push")->sizeHint().width(), width);
    }

    void workingSessionsSpin() {
        ChatView chat(nullptr, true);
        const auto state = [](bool running) {
            return QJsonObject{{"type", "state"}, {"sessions", QJsonArray{
                QJsonObject{{"id", "a"}, {"title", "busy"}, {"running", running}},
                QJsonObject{{"id", "b"}, {"title", "idle"}}}}};
        };
        chat.receive(state(true));
        auto *sessions = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        QCOMPARE(sessions->item(0)->text(), QStringLiteral("busy"));
        constexpr int frame = Qt::UserRole + 7; // drawn at the end of the row, where the × goes
        QVERIFY(!sessions->item(1)->data(frame).isValid());
        const QImage first = sessions->item(0)->data(frame).value<QPixmap>().toImage();
        QVERIFY(!first.isNull());
        QTRY_VERIFY(sessions->item(0)->data(frame).value<QPixmap>().toImage() != first);
        chat.receive(state(false));
        QVERIFY(!sessions->item(0)->data(frame).isValid());
    }

    void settingsAreChangedFromTheMenu() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        QSignalSpy sent(&chat, &ChatView::sent);
        QSignalSpy asked(&chat, &ChatView::settingsRequested);
        chat.receive({{"type", "state"},
                      {"settings", QJsonArray{QJsonObject{{"id", "steps"}, {"label", "Steps"}, {"on", true}},
                                              QJsonObject{{"id", "budget"}, {"label", "Budget"}, {"value", ""},
                                                          {"choices", QJsonArray{QJsonObject{{"id", "saver"}, {"label", "Saver"}}}}}}}});
        chat.receive({{"type", "pick"}, {"what", "settings"}});
        auto *menu = chat.findChild<QMenu *>(QStringLiteral("settingsMenu"));
        QVERIFY(menu);
        menu->actions().at(0)->trigger(); // font and appearance
        QCOMPARE(asked.count(), 1);
        QAction *steps = menu->actions().at(2);
        QVERIFY(steps->isChecked());
        steps->trigger();
        QJsonObject message = sent.takeLast().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("setting"));
        QCOMPARE(message.value("id").toString(), QStringLiteral("steps"));
        QCOMPARE(message.value("value").toBool(true), false);
        menu->actions().at(3)->menu()->actions().at(0)->trigger();
        QCOMPARE(sent.takeLast().at(0).toJsonObject().value("value").toString(), QStringLiteral("saver"));
    }

    void optionsMenuStaysOpenWhenTogglingOptions() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "state"},
                      {"options", QJsonArray{QJsonObject{{"id", "tests"}, {"label", "Always Add Unit Tests"}, {"on", false}},
                                             QJsonObject{{"id", "review"}, {"label", "Code Review"}, {"on", true}}}}});
        chat.receive({{"type", "pick"}, {"what", "options"}});
        auto *menu = chat.findChild<QMenu *>(QStringLiteral("optionsMenu"));
        QVERIFY(menu);
        QVERIFY(menu->isVisible());

        QAction *first = menu->actions().at(0);
        QAction *second = menu->actions().at(1);
        QAction *addOption = menu->actions().at(3);

        // Clicking a checkable option toggles it and keeps the menu open.
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(first).center());
        QVERIFY(menu->isVisible());
        QVERIFY(first->isChecked());
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.last().at(0).toJsonObject().value("id").toString(), QStringLiteral("tests"));
        QCOMPARE(sent.last().at(0).toJsonObject().value("on").toBool(), true);

        // Clicking another checkable option also toggles it while keeping the menu open.
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(second).center());
        QVERIFY(menu->isVisible());
        QVERIFY(!second->isChecked());
        QCOMPARE(sent.count(), 2);
        QCOMPARE(sent.last().at(0).toJsonObject().value("id").toString(), QStringLiteral("review"));
        QCOMPARE(sent.last().at(0).toJsonObject().value("on").toBool(), false);

        // Keyboard toggle (Space) also keeps the menu open.
        menu->setActiveAction(second);
        QTest::keyClick(menu, Qt::Key_Space);
        QVERIFY(menu->isVisible());
        QVERIFY(second->isChecked());
        QCOMPARE(sent.count(), 3);

        // Non-checkable action ("Add option…") still dismisses the menu.
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(addOption).center());
        QVERIFY(!menu->isVisible());
    }

    void queuedPromptsCanBeEditedAndDropped() {
        ChatView chat(nullptr, true);
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "state"}, {"queue", QJsonArray{QJsonObject{{"id", 7}, {"text", "later"}}}}});
        const auto button = [&chat](const char *name) {
            for (QToolButton *b : chat.findChildren<QToolButton *>())
                if (b->accessibleName() == QLatin1String(name)) return b;
            return static_cast<QToolButton *>(nullptr);
        };
        QToolButton *first = button("editQueued");
        chat.receive({{"type", "state"}, {"queue", QJsonArray{QJsonObject{{"id", 7}, {"text", "later"}}}}});
        QCOMPARE(button("editQueued"), first);
        const int narrow = chat.minimumSizeHint().width();
        chat.receive({{"type", "state"}, {"queue", QJsonArray{QJsonObject{{"id", 7}, {"text", QString(300, QLatin1Char('w'))}}}}});
        QVERIFY(chat.minimumSizeHint().width() <= qMax(narrow, 420));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        button("editQueued")->click();
        QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("unqueue"));
        QCOMPARE(message.value("id").toInt(), 7);
        QVERIFY(message.value("edit").toBool());
        button("dropQueued")->click();
        QVERIFY(!sent.takeFirst().at(0).toJsonObject().value("edit").toBool());
        chat.receive({{"type", "draft"}, {"text", "later"}});
        QCOMPARE(chat.findChild<QPlainTextEdit *>()->toPlainText(), QStringLiteral("later"));
        chat.receive({{"type", "state"}});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!button("editQueued"));
    }

    void renameFromTheListAndTheTitle() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        QJsonObject state{{"type", "state"}, {"session", "a"}, {"title", "first"}, {"rename", true},
                          {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}}}};
        chat.receive(state);
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *title = chat.findChild<QLabel *>(QStringLiteral("title"));
        const auto editor = [&chat] { return chat.findChild<QLineEdit *>(QStringLiteral("rename")); };
        const auto gone = [&editor] {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return !editor();
        };

        const QPoint row = list->visualItemRect(list->item(0)).center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, row);
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, row);
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, {}, row);
        QVERIFY(editor());
        QCOMPARE(editor()->text(), QStringLiteral("first"));
        state.insert("running", true);
        chat.receive(state); // a new state leaves the editor alone
        QVERIFY(editor());
        sent.clear();
        editor()->setText(QStringLiteral("  second  name "));
        QTest::keyClick(editor(), Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("renameSession"));
        QCOMPARE(message.value("id").toString(), QStringLiteral("a"));
        QCOMPARE(message.value("title").toString(), QStringLiteral("second name"));
        QVERIFY(gone());

        QTest::mouseDClick(title, Qt::LeftButton);
        QVERIFY(editor());
        editor()->setText(QStringLiteral("dropped"));
        QTest::keyClick(editor(), Qt::Key_Escape);
        QVERIFY(gone());
        QCOMPARE(sent.count(), 0); // nothing renamed, and the run was not stopped

        state.remove("rename"); // an older askagents
        chat.receive(state);
        QTest::mouseDClick(title, Qt::LeftButton);
        QVERIFY(!editor());
    }

    void codeBlocksWrapAndCopyAsWritten() {
        ChatView chat(nullptr, true);
        chat.resize(700, 600);
        chat.show();
        const QString command = QStringLiteral("git clone -c core.sshCommand=\"ssh -i ~/.ssh/id -o IdentitiesOnly=yes\" ")
                                + QStringLiteral("git@github.com:owner/a-very-long-repository-name-that-cannot-fit.git target-folder");
        const QString code = command + QStringLiteral("\n\n    echo done");
        chat.receive(item("assistant", QStringLiteral("Clone it:\n\n```sh\n") + code + QStringLiteral("\n```\n\nThen go on.")));
        QTextBrowser *reply = nullptr;
        QTRY_VERIFY([&] {
            for (QTextBrowser *b : chat.findChildren<QTextBrowser *>())
                if (b->toPlainText().contains("git clone") && b->isVisible()) reply = b;
            return reply && reply->viewport()->width() > 100;
        }());
        QTextBlock block = reply->document()->begin();
        while (block.isValid() && !block.text().startsWith("git clone")) block = block.next();
        QVERIFY(block.isValid());
        QTRY_VERIFY(block.layout()->lineCount() > 1); // wrapped rather than cut off
        QCOMPARE(block.text(), command);

        QTextCursor selection(block); // copied by hand, a wrapped line is still one line
        selection.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        reply->setTextCursor(selection);
        reply->copy();
        QCOMPARE(QApplication::clipboard()->text(), command);
        const QRectF r = reply->document()->documentLayout()->blockBoundingRect(block);
        const auto hover = [reply](qreal y) { // QTest::mouseMove moves the real pointer, which need not arrive
            const QPointF at(20, y);
            QMouseEvent move(QEvent::MouseMove, at, reply->viewport()->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(reply->viewport(), &move);
        };
        hover(r.center().y());
        auto *copy = reply->findChild<QToolButton *>(QStringLiteral("copyCode"));
        QVERIFY(copy && copy->isVisible());
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), code);
        QCOMPARE(copy->text(), QStringLiteral("Copied"));
        hover(3); // over the sentence above
        QVERIFY(!copy->isVisible());
    }

    void doubleClickRenamesARowInTheHistory() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const auto session = [](const char *id, bool open) {
            return QJsonObject{{"id", id}, {"title", id}, {"open", open}, {"running", false}};
        };
        QJsonObject state{{"type", "state"}, {"session", "a"}, {"rename", true},
                          {"sessions", QJsonArray{session("a", true), session("b", false), session("c", false)}}};
        chat.receive(state);
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QTRY_COMPARE(list->count(), 4);
        const QPoint at = list->visualItemRect(list->item(2)).center(); // "b"
        sent.clear();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, at);
        // The answer to that click makes it an open session, which lives above the history.
        state.insert("session", "b");
        state.insert("sessions", QJsonArray{session("a", true), session("b", true), session("c", false)});
        chat.receive(state);
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, at);
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, {}, at);
        auto *editor = chat.findChild<QLineEdit *>(QStringLiteral("rename"));
        QVERIFY(editor);
        QCOMPARE(editor->text(), QStringLiteral("b"));
        QCOMPARE(sent.count(), 1); // opened once, and nothing else was
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("id").toString(), QStringLiteral("b"));
    }

    void rightClickClosesASessionOrRemovesItFromHistory() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const auto session = [](const char *id, bool open) {
            return QJsonObject{{"id", id}, {"title", id}, {"open", open}, {"running", false}};
        };
        chat.receive({{"type", "state"}, {"session", "a"}, {"rename", true},
                      {"sessions", QJsonArray{session("a", true), session("b", false)}}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center()); // History
        QTRY_COMPARE(list->count(), 3);
        const std::pair<int, const char *> rows[] = {{0, "closeSession"}, {2, "removeSession"}};
        for (const auto &[row, type] : rows) {
            QStringList offered;
            QTimer::singleShot(100, &chat, [&offered] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                for (QAction *action : menu->actions()) offered << action->text();
                menu->actions().last()->trigger();
                menu->close();
            });
            sent.clear();
            emit list->customContextMenuRequested(list->visualItemRect(list->item(row)).center());
            QCOMPARE(offered, (QStringList{"Rename", row ? "Remove from history" : "Close"}));
            QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("type").toString(), QLatin1String(type));
        }
    }

    void aRemovedSessionCanBeUndoneAtTheFootOfTheList() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const auto session = [](const char *id, bool open) {
            return QJsonObject{{"id", id}, {"title", id}, {"open", open}, {"running", false}};
        };
        QJsonObject state{{"type", "state"}, {"session", "a"}, {"sessions", QJsonArray{session("a", true), session("b", false)}}};
        chat.receive(state);
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *undo = chat.findChild<QPushButton *>(QStringLiteral("undoRemove"));
        QVERIFY(undo && undo->isHidden());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center()); // History
        QTRY_COMPARE(list->count(), 3);
        const QRect row = list->visualItemRect(list->item(2));
        sent.clear();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(row.right() - 8, row.center().y())); // its ×
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("type").toString(), QStringLiteral("removeSession"));
        QVERIFY(undo->isHidden()); // not until it is gone
        state.insert("sessions", QJsonArray{session("a", true)});
        chat.receive(state);
        QVERIFY(!undo->isHidden());
        undo->click();
        const QJsonObject back = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(back.value("type").toString(), QStringLiteral("open"));
        QCOMPARE(back.value("id").toString(), QStringLiteral("b"));
        QVERIFY(undo->isHidden());
    }

    void aQueuedMessageCanBeSentAtOnce() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        QJsonObject state{{"type", "state"}, {"sendNow", true}, {"queue", QJsonArray{QJsonObject{{"id", 7}, {"text", "Hi"}}}}};
        chat.receive(state);
        const auto button = [&chat](const char *name) -> QToolButton * {
            for (QToolButton *b : chat.findChildren<QToolButton *>())
                if (b->accessibleName() == QLatin1String(name)) return b;
            return nullptr;
        };
        QVERIFY(button("sendQueued"));
        auto *bubble = chat.findChild<QFrame *>(QStringLiteral("queued"));
        QTRY_VERIFY(bubble->width() > 0 && bubble->width() <= bubble->sizeHint().width()); // as wide as what is in it
        button("sendQueued")->click();
        const QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("sendNow"));
        QCOMPARE(message.value("id").toInt(), 7);
    }

    void sessionsSayWhatTheyNeed() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        const auto session = [](const char *id, const char *key) {
            return QJsonObject{{"id", id}, {"title", id}, {"open", true}, {"running", false}, {key, true}};
        };
        chat.receive({{"type", "state"}, {"sessions", QJsonArray{session("asks", "waiting"), session("ready", "done"), session("quiet", "open")}}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        QCOMPARE(list->count(), 3);
        QVERIFY(list->item(0)->toolTip().contains("Needs your reply"));
        QVERIFY(list->item(1)->toolTip().contains("Finished"));
        const auto marked = [list](int row) { // whatever role holds it, a picture or nothing
            for (int role = Qt::UserRole + 1; role < Qt::UserRole + 20; ++role)
                if (list->item(row)->data(role).canConvert<QPixmap>() && !list->item(row)->data(role).value<QPixmap>().isNull()) return true;
            return false;
        };
        QVERIFY(marked(0) && marked(1) && !marked(2));
        if (const QString shot = qEnvironmentVariable("CHAT_SHOT"); !shot.isEmpty()) {
            QTest::qWait(200);
            chat.grab().copy(0, 0, 230, 200).save(shot);
        }
    }

    void aFailureOffersTheCommandItAsksFor() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "error"}, {"title", "Git"}, {"body", "Push blocked."},
                                                             {"command", "/check-push"}}}});
        QPushButton *run = nullptr;
        for (QPushButton *b : chat.findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Run /check-push")) run = b;
        QVERIFY(run);
        run->click();
        const QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(message.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(message.value("text").toString(), QStringLiteral("/check-push"));
    }

    void aShortMessageStaysOnOneLine() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        TextFont::set({}, 20); // larger than the system's, which the bubble must not be measured with
        chat.applyFont();
        chat.receive(item("user", "then update the PR description"));
        auto *message = chat.findChild<QTextBrowser *>(QStringLiteral("user"));
        QVERIFY(message);
        QTRY_VERIFY(message->viewport()->width() > 100);
        QTest::qWait(50);
        const auto lines = [message] { return message->document()->begin().layout()->lineCount(); };
        QCOMPARE(lines(), 1);
        TextFont::set({}, 24); // and it follows a change made afterwards
        chat.applyFont();
        QTRY_COMPARE(message->fontInfo().pixelSize(), 24);
        QTRY_COMPARE(lines(), 1);
        TextFont::set({}, 0);
    }

    void anApprovalShowsTheCommandAndAnswersThatRequest() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "ask"}, {"id", "r1"}, {"question", "Claude asks to use Bash"}, {"detail", "git push"},
                      {"yes", "Allow"}, {"no", "Deny"}});
        auto *detail = chat.findChild<QTextEdit *>(QStringLiteral("askDetail"));
        QVERIFY(detail && detail->isVisible());
        QCOMPARE(detail->toPlainText(), QStringLiteral("git push"));
        QTRY_VERIFY(detail->height() < 60); // one line, no empty box under it
        QPushButton *allow = nullptr;
        for (QPushButton *b : chat.findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Allow")) allow = b;
        QVERIFY(allow);
        allow->click();
        const QJsonObject message = sent.takeFirst().at(0).toJsonObject();
        QVERIFY(message.value("yes").toBool());
        QCOMPARE(message.value("id").toString(), QStringLiteral("r1"));
        chat.receive({{"type", "ask"}, {"id", "r2"}, {"question", "Again"}});
        chat.receive({{"type", "ask"}, {"question", ""}});
        QVERIFY(!allow->isVisible());
    }

    void aDictatedMessageCarriesAMicrophone() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "user"}, {"body", "typed"}}}});
        QVERIFY(!chat.findChild<QLabel *>(QStringLiteral("spoken")));
        chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "user"}, {"body", "explain the build"}, {"voice", true}}}});
        auto *spoken = chat.findChild<QLabel *>(QStringLiteral("spoken"));
        QVERIFY(spoken);
        QTRY_VERIFY(spoken->isVisible());
    }

    void historySearchAndCross() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const auto session = [](const char *id, const char *title, bool open, bool running = false) {
            return QJsonObject{{"id", id}, {"title", title}, {"open", open}, {"running", running}};
        };
        const QJsonObject state{{"type", "state"}, {"session", "a"}, {"running", true}, {"sessions", QJsonArray{
            session("a", "current work", true), session("b", "old parser fix", false), session("c", "old docs", false)}}};
        chat.receive(state);
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *search = chat.findChild<QLineEdit *>(QStringLiteral("search"));
        const auto click = [list](int row, bool cross) {
            const QRect r = list->visualItemRect(list->item(row));
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, cross ? QPoint(r.right() - 8, r.center().y()) : r.center());
        };
        const auto take = [&sent] { return sent.takeFirst().at(0).toJsonObject(); };

        QCOMPARE(list->count(), 2); // the open one and the heading
        QCOMPARE(list->item(1)->text(), QStringLiteral("History"));
        click(1, false);
        QTRY_COMPARE(list->count(), 4);
        QCOMPARE(list->currentRow(), 0); // the highlight stays on the session shown
        QCOMPARE(sent.count(), 0);

        click(0, true);
        QCOMPARE(sent.count(), 1);
        QJsonObject message = take();
        QCOMPARE(message.value("type").toString(), QStringLiteral("closeSession"));
        QCOMPARE(message.value("id").toString(), QStringLiteral("a"));
        click(2, true);
        QCOMPARE(sent.count(), 1);
        QCOMPARE(take().value("type").toString(), QStringLiteral("removeSession"));
        click(1, true); // the heading has no ×
        QTRY_COMPARE(list->count(), 2);
        QCOMPARE(sent.count(), 0);

        search->setText(QStringLiteral("fix PARSER"));
        chat.receive(state); // a new state keeps the search
        click(0, false);     // the heading does nothing while searching
        QVERIFY(list->selectedItems().isEmpty());
        QCOMPARE(list->count(), 2); // the heading and its match
        QCOMPARE(list->item(1)->text(), QStringLiteral("old parser fix"));
        QTest::keyClick(search, Qt::Key_Escape);
        QVERIFY(search->text().isEmpty());
        QCOMPARE(sent.count(), 0); // the run was not stopped

        QApplication::clipboard()->setText(QStringLiteral("docs"));
        search->setFocus();
        QTRY_VERIFY(search->hasFocus());
        chat.paste();
        QCOMPARE(search->text(), QStringLiteral("docs"));
        QTest::keyClick(search, Qt::Key_Return);
        QCOMPARE(take().value("id").toString(), QStringLiteral("c"));
        click(1, false); // History closed again: open it and pick one that cannot be shown
        QTRY_COMPARE(list->count(), 4);
        click(2, false);
        QCOMPARE(take().value("id").toString(), QStringLiteral("b"));
        chat.receive(state); // nothing changed, so the highlight goes back
        QCOMPARE(list->currentRow(), 0);
        QCOMPARE(list->selectedItems(), QList<QListWidgetItem *>{list->item(0)});
    }

    void closingAsksFirst() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        chat.receive({{"type", "state"}, {"running", true}});
        chat.findChild<QToolButton *>(QStringLiteral("closeChat"))->click();
        auto *scrim = chat.findChild<QWidget *>(QStringLiteral("scrim"));
        QVERIFY(scrim && !scrim->isWindow()); // over the chat, not a window of its own
        QCOMPARE(scrim->size(), chat.size());
        QVERIFY(scrim->findChild<QLabel *>(QStringLiteral("detail"))->text().contains(QStringLiteral("still working")));
        QCOMPARE(sent.count(), 0);
        for (QPushButton *b : scrim->findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Stop and close")) b->click();
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("type").toString(), QStringLiteral("close"));
    }

    void toolCallsFoldIntoOneLine() {
        ChatView chat(nullptr, true);
        const auto tool = [](const char *title) {
            return QJsonObject{{"type", "item"}, {"item", QJsonObject{{"kind", "tool"}, {"title", title}}}};
        };
        chat.receive(tool("Run ls"));
        chat.receive(tool("Run pwd"));
        chat.receive(tool("Read a.txt"));
        QList<QPushButton *> groups = chat.findChildren<QPushButton *>(QStringLiteral("steps"));
        QCOMPARE(groups.size(), 1);
        QVERIFY(groups[0]->text().contains(QStringLiteral("3 steps · Run ×2, Read")));
        chat.receive({{"type", "delta"}, {"text", "Done."}}); // words end the run
        chat.receive(tool("Run ls"));
        QCOMPARE(chat.findChildren<QPushButton *>(QStringLiteral("steps")).size(), 2);
    }

    void theSidePaneShowsWhatIsSent() {
        ChatView chat(nullptr, true);
        chat.resize(1200, 700);
        chat.show();
        auto *pane = chat.findChild<QWidget *>(QStringLiteral("pane"));
        QVERIFY(pane->isHidden());
        chat.receive({{"type", "side"}, {"changes", QJsonArray{QJsonObject{{"path", "a.txt"}, {"ins", 1}, {"diff", "@@\n+hi"}}}},
                      {"activity", QJsonArray{"Run ls"}}});
        QVERIFY(!pane->isHidden());
        QVERIFY(pane->findChild<QTextBrowser *>()->toPlainText().contains(QStringLiteral("+hi")));
        auto *diff = pane->findChild<QTextBrowser *>();
        QString lines = QStringLiteral("@@");
        for (int i = 0; i < 200; ++i) lines += QStringLiteral("\n+line");
        const QJsonArray files{QJsonObject{{"path", "a.txt"}, {"diff", lines}}};
        chat.receive({{"type", "side"}, {"changes", files}});
        diff->verticalScrollBar()->setValue(50);
        chat.receive({{"type", "side"}, {"changes", files}, {"activity", QJsonArray{"Run pwd"}}});
        QCOMPARE(diff->verticalScrollBar()->value(), 50); // the reader is left where they were
        chat.resize(360, 600);
        QCOMPARE(chat.width(), 360);
        QVERIFY(pane->isHidden());
    }

    void webAddressesOpenInTheBrowser() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(item("user", "see https://example.com/pull/28."));
        chat.receive(delta("Or `https://example.com/a.md` and [PR #7](https://example.com/pull/7)."));
        QTRY_VERIFY(transcript(chat).contains("PR #7"));
        m_urls.clear();
        QDesktopServices::setUrlHandler("https", this, "openedUrl");
        for (const char *word : {"pull/28", "a.md", "PR #7"}) {
            for (QTextBrowser *text : chat.findChildren<QTextBrowser *>()) {
                QTextCursor cursor = text->document()->find(QLatin1String(word));
                if (cursor.isNull()) continue;
                cursor.setPosition(cursor.selectionStart());
                QTest::mouseClick(text->viewport(), Qt::LeftButton, Qt::NoModifier, text->cursorRect(cursor).center() + QPoint(3, 0));
                break;
            }
        }
        QDesktopServices::unsetUrlHandler("https");
        QCOMPARE(m_urls, (QStringList{"https://example.com/pull/28", "https://example.com/a.md", "https://example.com/pull/7"}));
        QVERIFY(!chat.findChild<FilePreview *>());
    }

    void activityListsWhatWasAskedAndAnswered() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        const QString question = QStringLiteral("Please explain ") + QString("why ").repeated(40);
        chat.receive(item("user", question));
        chat.receive(delta("Let me look."));
        chat.receive(item("tool", "Read a.txt"));
        chat.receive(delta("It is the **cache**."));
        auto *activity = chat.findChild<QWidget *>(QStringLiteral("paneActivity"));
        QVERIFY(activity);
        QTRY_VERIFY(activity->findChild<QLabel *>("turnReply"));
        auto *reply = activity->findChild<QLabel *>("turnReply");
        QTRY_COMPARE(reply->text(), QStringLiteral("It is the cache.")); // what followed the work
        auto *message = activity->findChild<QLabel *>("turnMessage");
        QVERIFY(message->text().size() < 100);
        auto *chevron = activity->findChild<QToolButton *>("turnChevron");
        chevron->click();
        QCOMPARE(message->text(), question.trimmed());
        QVERIFY(reply->text().contains("Let me look."));
        QWidget *card = message->parentWidget(); // a click on the card folds it, and another opens it
        QTest::mouseClick(card, Qt::LeftButton, Qt::NoModifier, QPoint(3, 3));
        QVERIFY(message->text() != question.trimmed());
        QTest::mouseClick(card, Qt::LeftButton, Qt::NoModifier, QPoint(3, 3));
        QCOMPARE(message->text(), question.trimmed());
        QVERIFY(activity->findChild<QToolButton *>("turnOpen"));
        QContextMenuEvent ask(QContextMenuEvent::Mouse, QPoint(3, 3), card->mapToGlobal(QPoint(3, 3)));
        QApplication::sendEvent(card, &ask);
        auto *menu = card->findChild<QMenu *>();
        QVERIFY(menu && menu->actions().size() == 2 && menu->actions().first()->text() == "Open");
        menu->actions().last()->trigger();
        QVERIFY(QApplication::clipboard()->text().startsWith("Please explain"));
        menu->close();
        chat.receive({{"type", "reset"}, {"items", QJsonArray{}}});
        QTRY_VERIFY(!activity->findChild<QLabel *>("turnReply"));
    }

    void theChosenFontSizeReachesTheChat() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(delta("Some words."));
        QTRY_VERIFY(transcript(chat).contains("Some words."));
        auto *reply = chat.findChild<QTextBrowser *>(QStringLiteral("assistant"));
        const int before = reply->height();
        TextFont::set({}, 20);
        chat.applyFont();
        QTRY_COMPARE(reply->fontInfo().pixelSize(), 20);
        QTRY_VERIFY(reply->height() > before);
        TextFont::set({}, TextFont::kDefaultSize);
    }

    void traceLinesCanBeSelectedAndCopied() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.receive({{"type", "side"}, {"activity", QJsonArray{"Run ls", "Read a.txt"}}});
        auto *trace = chat.findChild<QListWidget *>(QStringLiteral("paneTrace"));
        QVERIFY(trace);
        QCOMPARE(trace->item(0)->text(), QStringLiteral("Read a.txt")); // the newest on top
        trace->item(1)->setSelected(true);
        chat.receive({{"type", "side"}, {"activity", QJsonArray{"Run ls", "Read a.txt", "Run pwd"}}});
        QCOMPARE(trace->item(0)->text(), QStringLiteral("Run pwd"));
        QVERIFY(trace->item(2)->isSelected()); // still selected
        trace->item(0)->setSelected(true);
        trace->actions().last()->trigger(); // Open, then Copy
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Run pwd\nRun ls")); // as shown
        auto *order = chat.findChild<QToolButton *>("traceOrder");
        order->click();
        QCOMPARE(trace->item(0)->text(), QStringLiteral("Run ls"));
        QCOMPARE(trace->item(2)->text(), QStringLiteral("Run pwd"));
        order->click();
        QCOMPARE(trace->item(0)->text(), QStringLiteral("Run pwd"));
    }

    void aClickOpensATraceLineInFull() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        const QString line = QStringLiteral("Run git log ") + QStringLiteral("--oneline ").repeated(20);
        chat.receive({{"type", "side"}, {"activity", QJsonArray{"Read a.txt", line}}});
        for (QToolButton *button : chat.findChildren<QToolButton *>())
            if (button->accessibleName() == "pane" && chat.findChild<QWidget *>(QStringLiteral("pane"))->isHidden()) button->click();
        auto *trace = chat.findChild<QListWidget *>(QStringLiteral("paneTrace"));
        chat.findChild<QTabWidget *>()->setCurrentIndex(3);
        QTRY_VERIFY(trace->isVisible());
        const int closed = trace->visualItemRect(trace->item(0)).height();
        QTest::mouseClick(trace->viewport(), Qt::LeftButton, Qt::NoModifier, trace->visualItemRect(trace->item(0)).center());
        auto *text = trace->findChild<QPlainTextEdit *>();
        QVERIFY(text && text->isReadOnly());
        QTRY_VERIFY(trace->visualItemRect(trace->item(0)).height() > closed * 2);
        QTRY_COMPARE(text->height(), trace->visualItemRect(trace->item(0)).height());
        QVERIFY(text->width() <= trace->viewport()->width()); // wrapped, not running off the side
        QTRY_VERIFY(text->document()->firstBlock().layout()->lineCount() > 1);
        QTextCursor cursor = text->textCursor();
        cursor.setPosition(4);
        cursor.setPosition(7, QTextCursor::KeepAnchor);
        text->setTextCursor(cursor);
        text->copy();
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("git"));
        cursor.clearSelection();
        text->setTextCursor(cursor);
        QTest::mouseClick(text->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(5, 5));
        QTRY_COMPARE(trace->visualItemRect(trace->item(0)).height(), closed);
    }

    void thePaneKeepsOneWidthAndCanBeDragged() {
        ChatView chat(nullptr, true);
        chat.setShell([](const QString &, QWidget *parent) { return new QWidget(parent); });
        chat.resize(1300, 700);
        chat.show();
        chat.receive({{"type", "side"}, {"activity", QJsonArray{"Run ls"}}});
        for (QToolButton *button : chat.findChildren<QToolButton *>())
            if (button->accessibleName() == "pane" && chat.findChild<QWidget *>(QStringLiteral("pane"))->isHidden()) button->click();
        auto *pane = chat.findChild<QWidget *>(QStringLiteral("pane"));
        auto *tabs = chat.findChild<QTabWidget *>();
        QTRY_VERIFY(pane->isVisible() && pane->width() >= 280);
        const int before = pane->width();
        tabs->setCurrentWidget(chat.findChild<QWidget *>(QStringLiteral("paneTerminal")));
        QTest::qWait(50);
        QCOMPARE(pane->width(), before);
        QSignalSpy resized(&chat, &ChatView::paneResized);
        QWidget *edge = nullptr;
        for (QWidget *child : pane->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
            if (child->cursor().shape() == Qt::SplitHCursor) edge = child;
        QVERIFY(edge);
        const QPointF to(-100, 20); // 100px to the left of the edge
        QMouseEvent move(QEvent::MouseMove, to, edge->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(edge, &move);
        QTRY_VERIFY(pane->width() > before + 80);
        QTest::mouseRelease(edge, Qt::LeftButton);
        QCOMPARE(resized.count(), 1);
    }

    void theTerminalTabStartsItsShellWhenFirstOpened() {
        ChatView chat(nullptr, true);
        chat.setDirectory(QStringLiteral("/tmp/project"));
        QStringList started;
        chat.setShell([&](const QString &directory, QWidget *parent) {
            started << directory;
            return new QWidget(parent);
        });
        chat.resize(1100, 700);
        chat.show();
        auto *tabs = chat.findChild<QTabWidget *>();
        for (QToolButton *button : chat.findChildren<QToolButton *>())
            if (button->accessibleName() == "pane" && chat.findChild<QWidget *>(QStringLiteral("pane"))->isHidden()) button->click(); // there even with nothing else to show
        QVERIFY(started.isEmpty() && !chat.shell());
        tabs->setCurrentWidget(chat.findChild<QWidget *>(QStringLiteral("paneTerminal")));
        QCOMPARE(started, QStringList{"/tmp/project"});
        delete chat.shell(); // as when its program ends
        QVERIFY(!chat.shell());
        tabs->setCurrentIndex(0);
        tabs->setCurrentWidget(chat.findChild<QWidget *>(QStringLiteral("paneTerminal")));
        QCOMPARE(started.size(), 2);
    }

    void aVeryLargePasteBecomesAFile() {
        ChatView chat(nullptr, true);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const QString text = QString(30000, QLatin1Char('a'));
        QApplication::clipboard()->setText(text);
        chat.paste();
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("[Pasted text #1 (30000 chars)]"));
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QString path = sent.takeLast().at(0).value<QJsonObject>().value("text").toString().trimmed();
        QVERIFY2(path.endsWith(".txt") && path.size() < 300, qPrintable(path.left(300)));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()), text);
        file.remove();
    }

    void aLongSessionOpensOnItsNewestMessages() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QJsonArray items;
        for (int i = 0; i < 100; ++i) {
            items << QJsonObject{{"kind", "user"}, {"body", QStringLiteral("question %1").arg(i)}};
            items << QJsonObject{{"kind", "assistant"}, {"body", QStringLiteral("answer %1").arg(i)}};
        }
        chat.receive({{"type", "reset"}, {"items", items}});
        const auto asked = [&] {
            QStringList all;
            for (QTextBrowser *view : chat.findChildren<QTextBrowser *>("user"))
                if (view->isVisibleTo(&chat)) all << view->toPlainText();
            return all;
        };
        QTRY_COMPARE(asked().size(), 30);
        QCOMPARE(asked().first(), QStringLiteral("question 70"));
        auto *earlier = chat.findChild<QPushButton *>("earlier");
        QVERIFY(earlier);
        QCOMPARE(earlier->text(), QStringLiteral("Show 140 earlier messages"));
        earlier->click();
        QTRY_COMPARE(asked().size(), 100);
        QVERIFY(!chat.findChild<QPushButton *>("earlier"));
        chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "user"}, {"body", "one more"}}}});
        QTRY_COMPARE(asked().size(), 101);
    }

    void aChangedFilesPathCanBeCopied() {
        ChatView chat(nullptr, true);
        chat.resize(1200, 700);
        chat.show();
        chat.receive({{"type", "side"}, {"changes", QJsonArray{QJsonObject{{"path", "src/a.txt"}, {"ins", 1}, {"diff", "@@\n+hi"}}}}});
        auto *files = chat.findChild<QListWidget *>(QStringLiteral("paneFiles"));
        QVERIFY(files && files->currentItem());
        QApplication::clipboard()->clear();
        files->actions().first()->trigger();
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("src/a.txt")); // the path alone, without the counts
    }

    void theSessionsColumnCanBeDraggedALittle() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        auto *column = chat.findChild<QWidget *>(QStringLiteral("sidebar"));
        QTRY_COMPARE(column->width(), 220);
        QWidget *edge = column->findChild<QWidget *>(QStringLiteral("sidebarEdge"));
        QSignalSpy resized(&chat, &ChatView::sidebarResized);
        const auto drag = [&](int to) {
            const QPointF global = column->mapToGlobal(QPoint(to, 20));
            QMouseEvent move(QEvent::MouseMove, edge->mapFromGlobal(global), global, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(edge, &move);
        };
        drag(280);
        QTRY_COMPARE(column->width(), 280);
        drag(900);
        QTRY_COMPARE(column->width(), 340); // no further
        drag(10);
        QTRY_COMPARE(column->width(), 200);
        QTest::mouseRelease(edge, Qt::LeftButton);
        QCOMPARE(resized.count(), 1);
    }

    void theRightPaneStartsOpenAndShowsEveryTabName() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "user"}, {"body", "hello"}}}});
        chat.receive({{"type", "state"}});
        auto *pane = chat.findChild<QWidget *>(QStringLiteral("pane"));
        QTRY_VERIFY(pane && pane->isVisible());
        QTabBar *bar = pane->findChild<QTabBar *>();
        QTRY_VERIFY(bar->width() >= bar->sizeHint().width());
        QVERIFY(pane->width() < 460);
    }

    void mediaIsAGridThatFillsThePane() {
        MediaGrid grid;
        grid.resize(360, 400);
        grid.show();
        QTest::qWait(50);
        QVERIFY(grid.gridSize().width() * 2 <= 360 && grid.gridSize().width() > 150); // two columns
        QTemporaryDir from, to;
        const QString path = from.filePath(QStringLiteral("shot.png"));
        QImage picture(200, 400, QImage::Format_RGB32);
        picture.fill(Qt::white);
        QVERIFY(picture.save(path));
        grid.saveTo = to.path();
        grid.add(path, QStringLiteral("shot.png"), QStringLiteral("Claude Code"));
        QSignalSpy opened(&grid, &QListWidget::itemClicked);
        const QPoint button = grid.downloadButton(grid.item(0)).center();
        QTest::mouseClick(grid.viewport(), Qt::LeftButton, {}, button);
        QTest::mouseClick(grid.viewport(), Qt::LeftButton, {}, button);
        QVERIFY(QFile::exists(to.filePath(QStringLiteral("shot.png"))));
        QVERIFY(QFile::exists(to.filePath(QStringLiteral("shot (2).png")))); // the first one is kept
        QCOMPARE(opened.count(), 0); // downloading does not open it
        const QString out = qEnvironmentVariable("PL_SHOT");
        if (!out.isEmpty()) {
            grid.add(path, QStringLiteral("mine.png"), QStringLiteral("you"));
            QTest::qWait(100);
            grid.grab().save(out);
        }
    }

    void aPullRequestSitsInTheHeaderWhereThereIsRoom() {
        ChatView chat(nullptr, true);
        chat.resize(1300, 700);
        chat.show();
        auto *card = chat.findChild<QPushButton *>(QStringLiteral("prCard"));
        chat.receive({{"type", "state"}, {"title", "PR 7"}});
        QVERIFY(card && card->isHidden());
        const QJsonObject pr{{"number", "#7"}, {"title", "Read & write <b>"}, {"line", "Open"}, {"bad", true}};
        chat.receive({{"type", "state"}, {"title", "PR 7"}, {"pr", pr}});
        QTest::qWait(100);
        QVERIFY(!card->isHidden() && card->text().startsWith("#7 Read && write <b>"));
        const int titleTop = card->parentWidget()->findChild<QLabel *>("title")->y();
        QVERIFY(card->y() < titleTop + 20); // beside the title
        chat.receive({{"type", "state"}, {"title", "PR 7"}, {"pr", pr},
                      {"git", QJsonObject{{"folder", "/x"}, {"action", ""}, {"text", ""}}}});
        chat.resize(520, 700);
        QTest::qWait(100);
        QVERIFY(card->y() > titleTop + 20); // no room beside the buttons: under it
        chat.receive({{"type", "state"}, {"title", "New"}});
        QVERIFY(card->isHidden());
    }

    void aRangeOfLinesIsOneLinkAndCodeIsBiggerThanItsText() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        const QString body = QStringLiteral("See `Main.kt:37-39`.\n\n```\nval a = 1\n```");
        chat.receive({{"type", "reset"}, {"items", QJsonArray{QJsonObject{{"kind", "assistant"}, {"body", body}}}}});
        QCoreApplication::processEvents();
        QTextBrowser *reply = nullptr;
        for (QTextBrowser *browser : chat.findChildren<QTextBrowser *>())
            if (browser->toPlainText().contains("Main.kt")) reply = browser;
        QVERIFY(reply);
        const QTextCursor end = reply->document()->find("-39");
        QVERIFY(end.charFormat().fontUnderline());
        const QTextCursor code = reply->document()->find("val a = 1");
        QCOMPARE(code.charFormat().intProperty(QTextFormat::FontPixelSize), TextFont::scaled(14));
        QVERIFY(!code.blockFormat().hasProperty(QTextFormat::BackgroundBrush));
    }

    void theGitButtonsSitUnderTheSessions() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        const QJsonObject state{{"type", "state"}, {"git", QJsonObject{{"folder", "/x"}, {"action", ""}, {"text", ""}}}};
        chat.receive(state);
        auto *sidebar = chat.findChild<QWidget *>(QStringLiteral("sidebar"));
        auto *menu = chat.findChild<QToolButton *>(QString(), Qt::FindChildrenRecursively);
        for (QToolButton *button : chat.findChildren<QToolButton *>())
            if (button->accessibleName() == "gitMenu") menu = button;
        QPushButton *push = nullptr;
        for (QPushButton *button : chat.findChildren<QPushButton *>())
            if (button->accessibleName() == "push") push = button;
        QVERIFY(sidebar && push && push->parentWidget() == sidebar);
        QTRY_VERIFY(push->isVisible() && menu->isHidden());
        QVERIFY(push->width() >= push->fontMetrics().horizontalAdvance(push->text()));
        chat.resize(600, 700); // no room for the sessions: the header's menu stands in
        QTRY_VERIFY(!push->isVisible() && menu->isVisible());
    }

    void theSidebarShowsTheBranchAndWhatIsNotCommitted() {
        QTemporaryDir dir;
        const auto git = [&dir](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(dir.path());
            p.start("git", args);
            return p.waitForFinished() && p.exitCode() == 0;
        };
        const auto write = [&dir](const QString &name, const QByteArray &text) {
            QFile file(dir.filePath(name));
            if (file.open(QIODevice::WriteOnly)) file.write(text);
        };
        QVERIFY(git({"init", "-q", "-b", "topic"}));
        write("a.txt", "one\ntwo\n");
        QVERIFY(git({"add", "a.txt"}));
        QVERIFY(git({"-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-qm", "first"}));
        write("a.txt", "one\nTWO\n");
        write("new.txt", "x\ny\nz"); // never added, and counted all the same
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive({{"type", "state"}, {"git", QJsonObject{{"folder", dir.path()}, {"action", ""}}}});
        auto *branch = chat.findChild<QLabel *>("branch");
        auto *changes = chat.findChild<QLabel *>("uncommitted");
        QTRY_VERIFY(changes->isVisible());
        QVERIFY(branch->text().endsWith("topic"));
        QVERIFY(changes->text().contains(">+4<") && changes->text().contains(">−1<"));
        QCOMPARE(changes->toolTip(), QStringLiteral("Not committed: 2 files"));
    }

    void aPastedPictureIsNamedInTheText() {
        QTemporaryDir dir;
        const auto picture = [&dir](const QString &name) {
            QImage image(30, 20, QImage::Format_RGB32);
            image.fill(Qt::red);
            const QString path = dir.filePath(name);
            image.save(path);
            return path;
        };
        const QString one = picture("one.png"), two = picture("two.png");
        ChatView chat(nullptr, true);
        chat.resize(900, 700);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        const auto draft = [&chat](const QString &text, const QString &path) {
            chat.receive({{"type", "draft"}, {"text", text}, {"images", QJsonArray{path}}});
        };
        draft("[Image #1] first", one);
        draft("then [Image #1]", two); // handed back after the other: numbered past it
        QCOMPARE(input->toPlainText(), QStringLiteral("[Image #1] first\nthen [Image #2]"));

        QTextCursor at(input->document());
        at.setPosition(3);
        const QPoint onTag = input->cursorRect(at).center();
        QTest::mouseClick(input->viewport(), Qt::LeftButton, {}, onTag);
        auto *view = chat.findChild<QDialog *>("imagePreview");
        QVERIFY(view && view->windowTitle() == "one.png");
        view->close();

        at.setPosition(int(QStringLiteral("[Image #1] ").size()));
        input->setTextCursor(at);
        QTest::keyClick(input, Qt::Key_Backspace);
        QCOMPARE(input->toPlainText(), QStringLiteral("first\nthen [Image #2]"));
        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject message = sent.at(0).at(0).toJsonObject();
        QCOMPARE(message.value("text").toString(), QStringLiteral("first\nthen [Image #1]"));
        QCOMPARE(message.value("images").toArray(), QJsonArray{two});
    }

    void theRowUnderTheBoxDoesNotOverlap() {
        ChatView chat(nullptr, true);
        chat.resize(290, 420);
        chat.show();
        chat.receive({{"type", "state"}, {"voice", true},
                      {"agents", QJsonArray{QJsonObject{{"id", "claude"}, {"name", "Claude Code"}}}}});
        QCoreApplication::processEvents();
        auto *mic = chat.findChild<QToolButton *>("mic");
        QVERIFY(mic && mic->isVisible());
        for (QWidget *other : mic->parentWidget()->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
            if (other == mic || !other->isVisible() || qobject_cast<QPlainTextEdit *>(other)) continue;
            QVERIFY2(!other->geometry().intersects(mic->geometry()), other->metaObject()->className());
        }
    }

    void thePullRequestCanBeReadAgain() {
        ChatView chat(nullptr, true);
        chat.resize(900, 500);
        chat.show();
        const QJsonObject pr{{"number", "#1"}, {"title", "Wait"}, {"line", "Open"}, {"url", "https://example.invalid/1"}};
        chat.receive({{"type", "state"}, {"pr", pr}});
        auto *refresh = chat.findChild<QToolButton *>("prRefresh");
        QVERIFY(refresh && refresh->isVisible());
        QSignalSpy sent(&chat, &ChatView::sent);
        refresh->click();
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.at(0).at(0).toJsonObject().value("type").toString(), QStringLiteral("refreshPr"));
        chat.receive({{"type", "state"}, {"pr", pr}, {"prReading", true}});
        QVERIFY(!refresh->isEnabled());
        chat.receive({{"type", "state"}, {"pr", pr}});
        QVERIFY(refresh->isEnabled());
    }

    void theChatBoxGrowsAndNeverScrollsSideways() {
        ChatView chat(nullptr, true);
        chat.resize(400, 700);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        const int one = input->height();
        input->setPlainText(QString(300, QLatin1Char('x')) + QString(200, QLatin1Char(' ')));
        QCoreApplication::processEvents();
        QVERIFY(input->height() > 4 * one);
        QVERIFY(!input->horizontalScrollBar()->isVisible());
        QCOMPARE(input->horizontalScrollBar()->value(), 0);
    }

    void shiftAndTheWheelScrollSideways() {
        QPlainTextEdit edit;
        edit.setLineWrapMode(QPlainTextEdit::NoWrap);
        edit.setPlainText(QString(500, QLatin1Char('x')));
        edit.resize(200, 100);
        edit.show();
        QCoreApplication::processEvents();
        ShiftWheel filter;
        edit.viewport()->installEventFilter(&filter);
        QWheelEvent wheel({10, 10}, {10, 10}, {}, {0, -120}, Qt::NoButton, Qt::ShiftModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(edit.viewport(), &wheel);
        QVERIFY(edit.horizontalScrollBar()->value() > 0);
    }

    void anUncheckedBoxIsEmpty() {
        QCheckBox box(QStringLiteral("Never ask again"));
        auto *style = new CheckStyle(QStringLiteral("Fusion"));
        style->setParent(&box);
        box.setStyle(style);
        box.resize(box.sizeHint());
        const auto middle = [&box] {
            QStyleOptionButton option;
            option.initFrom(&box);
            const QRect indicator = box.style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, &box);
            const QImage shot = box.grab().toImage();
            const qreal ratio = shot.devicePixelRatio();
            int blue = 0;
            for (int x = indicator.left() + 3; x < indicator.right() - 2; ++x)
                for (int y = indicator.top() + 3; y < indicator.bottom() - 2; ++y)
                    blue += shot.pixelColor(int(x * ratio), int(y * ratio)) == QColor(0x25, 0x63, 0xeb);
            return blue;
        };
        QCOMPARE(middle(), 0);
        box.setChecked(true);
        QVERIFY(middle() > 10);
    }

    void whatIsSaidGoesIntoTheBox() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        auto *mic = chat.findChild<QToolButton *>(QStringLiteral("mic"));
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        chat.receive({{"type", "state"}});
        QVERIFY(mic && mic->isHidden()); // a askagents without voice
        chat.receive({{"type", "state"}, {"voice", true}});
        QVERIFY(!mic->isHidden());
        chat.receive({{"type", "voice"}, {"status", "recording"}});
        QVERIFY(mic->property("recording").toBool());
        QVERIFY(input->placeholderText().startsWith("Listening"));
        input->setPlainText("Please");
        input->moveCursor(QTextCursor::End);
        chat.receive({{"type", "voice"}, {"status", "transcribing"}});
        QVERIFY(!mic->isEnabled());
        chat.receive({{"type", "voice"}, {"status", "idle"}, {"text", "explain this"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("Please explain this")); // to check, not yet sent
        QVERIFY(mic->isEnabled() && !mic->property("recording").toBool());
        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(sent.takeFirst().at(0).toJsonObject().value("voice").toBool());
        input->setPlainText("typed");
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!sent.takeFirst().at(0).toJsonObject().contains("voice"));
        chat.receive({{"type", "voice"}, {"status", "idle"}, {"problem", "No speech heard."}});
        auto *box = chat.findChild<QMessageBox *>("voiceProblem");
        QVERIFY(box && box->text() == "No speech heard.");
        box->close();
    }

    void sendingVoiceShowsTranscribingBubbleAndNeverMixesWithNextInput() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        auto *badge = chat.findChild<QLabel *>(QStringLiteral("voiceBadge"));
        QVERIFY(badge && badge->isHidden());

        chat.receive({{"type", "state"}, {"voice", true}});
        chat.receive({{"type", "voice"}, {"status", "recording"}});
        QVERIFY(!badge->isHidden());
        QVERIFY(badge->text().contains(QStringLiteral("Listening")));

        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("action").toString(), QStringLiteral("stop"));

        // Immediately shown in the chat as a transcribing bubble, and the composer badge is hidden so the user can type next.
        auto *statusLabel = chat.findChild<QLabel *>(QStringLiteral("voiceBubbleLabel"));
        QVERIFY(statusLabel && !statusLabel->isHidden());
        QVERIFY(statusLabel->text().startsWith(QStringLiteral("Transcribing")));
        QVERIFY(badge->isHidden());
        QCOMPARE(input->toPlainText(), QString());

        // Backend transitions to transcribing; user starts typing their next message in the input box.
        chat.receive({{"type", "voice"}, {"status", "transcribing"}});
        input->setPlainText(QStringLiteral("my next message"));
        QVERIFY(badge->isHidden());

        // Transcription finishes: bubble gets the transcribed text, composer keeps "my next message" untouched!
        chat.receive({{"type", "voice"}, {"status", "idle"}, {"text", "fix the login bug"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("my next message"));
        QCOMPARE(sent.count(), 1);
        const QJsonObject payload = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(payload.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(payload.value("text").toString(), QStringLiteral("fix the login bug"));
        QVERIFY(payload.value("voice").toBool());
        QVERIFY(transcript(chat).contains(QStringLiteral("fix the login bug")));
        QVERIFY(!transcript(chat).contains(QStringLiteral("my next message")));
    }

    void cancellingTranscribingVoiceBubbleRestoresDraftAndRemovesBubble() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        chat.receive({{"type", "state"}, {"voice", true}});

        // User typed a prefix, started recording, then hit Enter to send.
        input->setPlainText(QStringLiteral("Context:"));
        input->moveCursor(QTextCursor::End);
        chat.receive({{"type", "voice"}, {"status", "recording"}});
        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        sent.clear();
        QCOMPARE(input->toPlainText(), QString());

        chat.receive({{"type", "voice"}, {"status", "transcribing"}});
        auto *cancelBtn = chat.findChild<QPushButton *>(QStringLiteral("cancelVoice"));
        QVERIFY(cancelBtn && !cancelBtn->isHidden());
        QTest::mouseClick(cancelBtn, Qt::LeftButton);
        QCoreApplication::processEvents();

        // Cancel sent to host, bubble removed, pre-typed draft restored.
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("action").toString(), QStringLiteral("cancel"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Context:"));
        QTRY_VERIFY(!chat.findChild<QLabel *>(QStringLiteral("voiceBubbleLabel")));
    }

    void liveTranscriptionStreamsPartialsInPlaceAndFinalizesOnStop() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"voice", true}});

        auto *mic = chat.findChild<QToolButton *>(QStringLiteral("mic"));
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        QVERIFY(mic && !mic->isHidden());
        QVERIFY(chat.liveVoice() != nullptr);

        int starts = 0, stops = 0, cancels = 0;
        chat.setLiveVoiceActions([&] { ++starts; }, [&] { ++stops; }, [&] { ++cancels; }, true);

        // Place cursor in the middle of existing text so surrounding text must be preserved.
        input->setPlainText(QStringLiteral("Prefix suffix"));
        QTextCursor cursor = input->textCursor();
        cursor.setPosition(6); // right after "Prefix", before " suffix"
        input->setTextCursor(cursor);

        QSignalSpy sent(&chat, &ChatView::sent);
        mic->click();
        QCOMPARE(starts, 1);
        QCOMPARE(stops, 0);
        QCOMPARE(cancels, 0);
        QVERIFY(mic->property("recording").toBool());
        QVERIFY(sent.isEmpty());

        emit chat.liveVoice()->started();
        emit chat.liveVoice()->partialText(QStringLiteral("the"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Prefix the suffix"));

        emit chat.liveVoice()->partialText(QStringLiteral("the flaky"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Prefix the flaky suffix"));

        emit chat.liveVoice()->partialText(QStringLiteral("build"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Prefix build suffix"));

        // Stopping transitions to transcribing and finalizes the span in place without auto-submitting.
        mic->click();
        QCOMPARE(stops, 1);
        QVERIFY(!mic->isEnabled());

        emit chat.liveVoice()->finalText(QStringLiteral("the build script"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Prefix the build script suffix"));
        QVERIFY(mic->isEnabled() && !mic->property("recording").toBool());
        QVERIFY(sent.isEmpty());

        // Sending afterwards marks the message as voice-dictated.
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject payload = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(payload.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(payload.value("text").toString(), QStringLiteral("Prefix the build script suffix"));
        QVERIFY(payload.value("voice").toBool());
    }

    void liveTranscriptionEscCancelsAndRemovesUncommittedSpan() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"voice", true}});

        auto *mic = chat.findChild<QToolButton *>(QStringLiteral("mic"));
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        QVERIFY(mic && chat.liveVoice());

        int starts = 0, stops = 0, cancels = 0;
        chat.setLiveVoiceActions([&] { ++starts; }, [&] { ++stops; }, [&] { ++cancels; }, true);

        input->setPlainText(QStringLiteral("Keep this"));
        input->moveCursor(QTextCursor::End);

        mic->click();
        QCOMPARE(starts, 1);
        emit chat.liveVoice()->partialText(QStringLiteral("temporary words"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Keep this temporary words"));

        // Esc cancels live dictation and strips only the uncommitted span.
        QTest::keyClick(input, Qt::Key_Escape);
        QCOMPARE(cancels, 1);
        QCOMPARE(input->toPlainText(), QStringLiteral("Keep this"));
        QVERIFY(mic->isEnabled() && !mic->property("recording").toBool());

        // A subsequent cancelled() signal from the backend is a safe no-op.
        emit chat.liveVoice()->cancelled();
        QCOMPARE(input->toPlainText(), QStringLiteral("Keep this"));

        // Since dictation was cancelled, sending the typed text does not carry the voice flag.
        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject payload = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(payload.value("text").toString(), QStringLiteral("Keep this"));
        QVERIFY(!payload.contains("voice"));
    }

    void liveTranscriptionEnterWhileRecordingAutoSubmitsOnFinal() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"voice", true}});

        auto *mic = chat.findChild<QToolButton *>(QStringLiteral("mic"));
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        QVERIFY(mic && chat.liveVoice());

        int starts = 0, stops = 0, cancels = 0;
        chat.setLiveVoiceActions([&] { ++starts; }, [&] { ++stops; }, [&] { ++cancels; }, true);

        input->setPlainText(QStringLiteral("Context:"));
        input->moveCursor(QTextCursor::End);

        mic->click();
        QCOMPARE(starts, 1);
        emit chat.liveVoice()->partialText(QStringLiteral("check the logs"));
        QCOMPARE(input->toPlainText(), QStringLiteral("Context: check the logs"));

        // Pressing Enter while recording stops LiveVoice and waits for finalText before sending.
        QSignalSpy sent(&chat, &ChatView::sent);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(stops, 1);
        QVERIFY(!mic->isEnabled());
        QVERIFY(sent.isEmpty());

        emit chat.liveVoice()->finalText(QStringLiteral("check the build logs"));
        QCOMPARE(sent.count(), 1);
        const QJsonObject payload = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(payload.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(payload.value("text").toString(), QStringLiteral("Context: check the build logs"));
        QVERIFY(payload.value("voice").toBool());
        QVERIFY(input->toPlainText().isEmpty());
        QVERIFY(mic->isEnabled() && !mic->property("recording").toBool());
    }

    void liveTranscriptPreservesTextAcrossSilenceResets() {
        LiveVoiceTranscript buf;

        // Normal streaming revisions stay in the same utterance.
        QCOMPARE(buf.update(QStringLiteral("check why"), false, 0), QStringLiteral("check why"));
        QCOMPARE(buf.update(QStringLiteral("Check why transcription"), false, 300),
                 QStringLiteral("Check why transcription"));

        // Empty partial during silence commits the prior utterance without wiping it or adding a trailing comma.
        QCOMPARE(buf.update(QString(), false, 1800), QStringLiteral("Check why transcription"));
        QCOMPARE(buf.update(QStringLiteral("loses my text"), false, 400),
                 QStringLiteral("Check why transcription, loses my text"));

        // Utterance reset without an empty partial in between (recognizer drops earlier words).
        QCOMPARE(buf.update(QStringLiteral("when I pause"), false, 600),
                 QStringLiteral("Check why transcription, loses my text, when I pause"));

        // Short single-word revision right away is NOT treated as a reset.
        LiveVoiceTranscript rev;
        QCOMPARE(rev.update(QStringLiteral("um"), false, 0), QStringLiteral("um"));
        QCOMPARE(rev.update(QStringLiteral("I'm"), false, 200), QStringLiteral("I'm"));

        // Single-word utterance followed by a long pause and a different word IS a reset.
        QCOMPARE(rev.update(QStringLiteral("ready"), false, 2000), QStringLiteral("I'm, ready"));

        // Empty final result still returns the accumulated transcript without a trailing comma.
        QCOMPARE(rev.update(QString(), true, 500), QStringLiteral("I'm, ready"));

        // Prior utterance already ending with punctuation joins with a single space, not a duplicate comma.
        for (const QChar punct : {QLatin1Char(','), QLatin1Char('.'), QLatin1Char('!'),
                                  QLatin1Char('?'), QLatin1Char(';'), QLatin1Char(':')}) {
            LiveVoiceTranscript punctuated;
            const QString first = QStringLiteral("First part") + punct;
            QCOMPARE(punctuated.update(first, false, 0), first);
            QCOMPARE(punctuated.update(QString(), false, 1500), first);
            QCOMPARE(punctuated.update(QStringLiteral("second part"), false, 400),
                     first + QStringLiteral(" second part"));
        }

        // Stopping on silence leaves no trailing comma.
        LiveVoiceTranscript stopOnSilence;
        QCOMPARE(stopOnSilence.update(QStringLiteral("hello there"), false, 0),
                 QStringLiteral("hello there"));
        QCOMPARE(stopOnSilence.update(QString(), false, 1800),
                 QStringLiteral("hello there"));
        QCOMPARE(stopOnSilence.update(QString(), true, 500),
                 QStringLiteral("hello there"));
        QCOMPARE(stopOnSilence.combined(), QStringLiteral("hello there"));

        // Silence pause without utterance reset (recognizer keeps extending the same partial)
        // inserts a comma at the pause boundary and preserves it across subsequent partials.
        LiveVoiceTranscript pauseExtend;
        QCOMPARE(pauseExtend.update(QStringLiteral("I went to the store"), false, 0),
                 QStringLiteral("I went to the store"));
        QCOMPARE(pauseExtend.update(QStringLiteral("I went to the store and bought milk"), false, 1600),
                 QStringLiteral("I went to the store, and bought milk"));
        QCOMPARE(pauseExtend.update(QStringLiteral("I went to the store and bought milk and eggs"), false, 200),
                 QStringLiteral("I went to the store, and bought milk and eggs"));
        QCOMPARE(pauseExtend.update(QStringLiteral("I went to the store and bought milk and eggs then came home"), false, 1800),
                 QStringLiteral("I went to the store, and bought milk and eggs, then came home"));
        QCOMPARE(pauseExtend.update(QStringLiteral("I went to the store and bought milk and eggs then came home"), true, 300),
                 QStringLiteral("I went to the store, and bought milk and eggs, then came home"));

        // Silence pause without reset does not duplicate existing punctuation.
        LiveVoiceTranscript pausePunct;
        QCOMPARE(pausePunct.update(QStringLiteral("Hello there."), false, 0),
                 QStringLiteral("Hello there."));
        QCOMPARE(pausePunct.update(QStringLiteral("Hello there. How are you"), false, 1700),
                 QStringLiteral("Hello there. How are you"));
    }

    void batchAskagentsVoiceFlowRemainsCompatibleWhenLiveVoiceUnavailable() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        chat.setLiveVoice(nullptr); // force fallback to the askagents socket voice protocol
        chat.receive({{"type", "state"}, {"voice", true}});

        auto *mic = chat.findChild<QToolButton *>(QStringLiteral("mic"));
        auto *input = chat.findChildren<QPlainTextEdit *>().first();
        QVERIFY(mic && !mic->isHidden());

        // Batch flow: mic click -> socket start -> recording -> mic click -> socket stop -> transcribing -> idle + text.
        QSignalSpy sent(&chat, &ChatView::sent);
        mic->click();
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.last().at(0).toJsonObject().value("type").toString(), QStringLiteral("voice"));
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("action").toString(), QStringLiteral("start"));

        chat.receive({{"type", "voice"}, {"status", "recording"}});
        QVERIFY(mic->property("recording").toBool());
        QVERIFY(input->placeholderText().startsWith(QStringLiteral("Listening")));

        input->setPlainText(QStringLiteral("Note:"));
        input->moveCursor(QTextCursor::End);

        mic->click();
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("action").toString(), QStringLiteral("stop"));

        chat.receive({{"type", "voice"}, {"status", "transcribing"}});
        QVERIFY(!mic->isEnabled());

        chat.receive({{"type", "voice"}, {"status", "idle"}, {"text", "run the tests"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("Note: run the tests"));
        QVERIFY(mic->isEnabled() && !mic->property("recording").toBool());

        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        const QJsonObject payload = sent.takeFirst().at(0).toJsonObject();
        QCOMPARE(payload.value("type").toString(), QStringLiteral("send"));
        QCOMPARE(payload.value("text").toString(), QStringLiteral("Note: run the tests"));
        QVERIFY(payload.value("voice").toBool());

        // Socket-based streaming partials also update in-place and finalize cleanly.
        input->setPlainText(QStringLiteral("Start  end"));
        QTextCursor cursor = input->textCursor();
        cursor.setPosition(6); // after "Start ", before " end"
        input->setTextCursor(cursor);

        chat.receive({{"type", "voice"}, {"status", "recording"}, {"partial", "middle"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("Start middle end"));
        chat.receive({{"type", "voice"}, {"status", "recording"}, {"partial", "middle part"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("Start middle part end"));
        chat.receive({{"type", "voice"}, {"status", "idle"}, {"text", "final part"}});
        QCOMPARE(input->toPlainText(), QStringLiteral("Start final part end"));
    }

    void aFileInAReplyOpensBesideIt() {
        QTemporaryDir tmp;
        QDir(tmp.path()).mkpath(QStringLiteral("src"));
        QFile file(tmp.filePath(QStringLiteral("src/Input.kt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        for (int i = 1; i <= 100; ++i) file.write("val line = 1\n");
        file.close();

        ChatView chat(nullptr, true);
        chat.setDirectory(tmp.path());
        chat.resize(1100, 700);
        chat.show();
        chat.receive(delta("It is defined in `src/Input.kt:76` here."));
        QTRY_VERIFY(transcript(chat).contains("defined"));
        QTextBrowser *reply = nullptr;
        for (QTextBrowser *text : chat.findChildren<QTextBrowser *>())
            if (text->toPlainText().contains("defined")) reply = text;
        QVERIFY(reply);
        QTextCursor cursor = reply->document()->find(QStringLiteral("Input"));
        cursor.setPosition(cursor.selectionStart());
        const QPoint at = reply->cursorRect(cursor).center() + QPoint(3, 0);
        QTest::mouseClick(reply->viewport(), Qt::LeftButton, Qt::NoModifier, at);
        auto *preview = chat.findChild<FilePreview *>();
        QVERIFY(preview);
        QCOMPARE(preview->line(), 76);
        QVERIFY(preview->isVisible());

        // What the session sends afterwards leaves it where it is.
        chat.receive({{"type", "side"}, {"changes", QJsonArray{QJsonObject{{"path", "a.txt"}, {"diff", "@@\n+hi"}}}}});
        QVERIFY(preview->isVisible());
        // Too narrow to sit beside the conversation, it covers it rather than vanishing.
        chat.resize(420, 600);
        QVERIFY(preview->isVisible());
        QVERIFY(!reply->isVisible());
        QTest::mouseClick(preview->findChild<QToolButton *>(QStringLiteral("previewClose")), Qt::LeftButton);
        QVERIFY(!preview->isVisible());
        QVERIFY(reply->isVisible());
    }

    void idleStatusNoteShowsWithoutStopButton() {
        ChatView chat(nullptr, true);
        chat.resize(900, 500);
        chat.show();
        QLabel *status = nullptr;
        QPushButton *stop = nullptr;
        for (QPushButton *b : chat.findChildren<QPushButton *>())
            if (b->text().contains(QStringLiteral("Stop"))) stop = b;
        QVERIFY(stop);
        for (QLabel *l : stop->parentWidget()->findChildren<QLabel *>()) status = l;
        QVERIFY(status);

        chat.receive({{"type", "state"}, {"running", true}});
        QVERIFY(stop->parentWidget()->isVisible());
        QVERIFY(stop->isVisible());

        const QString note = QStringLiteral("Turn ended — background tasks won't auto-resume; send a message to check");
        chat.receive({{"type", "state"}, {"running", false}, {"status", note}});
        QVERIFY(stop->parentWidget()->isVisible());
        QVERIFY(!stop->isVisible());
        QCOMPARE(status->text(), note);

        chat.receive({{"type", "state"}, {"running", false}});
        QVERIFY(!stop->parentWidget()->isVisible());
    }

    void responsiveSessionsSwitchBetweenSidebarAndTabs() {
        ChatView chat(nullptr, true);
        chat.resize(1100, 700);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        const auto session = [](const char *id, const char *title, bool open) {
            return QJsonObject{{"id", id}, {"title", title}, {"open", open}, {"running", false}};
        };
        const QJsonObject state{
            {"type", "state"},
            {"session", "a"},
            {"sessions", QJsonArray{session("a", "Alpha", true), session("b", "Beta", true), session("c", "Past work", false)}}};
        chat.receive(state);

        auto *sidebar = chat.findChild<QWidget *>(QStringLiteral("sidebar"));
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *tabsBar = chat.findChild<QWidget *>(QStringLiteral("sessionTabsBar"));
        auto *tabs = chat.findChild<QTabBar *>(QStringLiteral("sessionTabs"));
        auto *historyBtn = chat.findChild<QToolButton *>(QStringLiteral("historyButton"));
        QVERIFY(sidebar && list && tabsBar && tabs && historyBtn);

        // Wide: left sidebar is shown, top session tabs are hidden.
        QVERIFY(!sidebar->isHidden());
        QVERIFY(tabsBar->isHidden());
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(historyBtn->text(), QStringLiteral("History (1)"));

        // Selecting and closing a session works in sidebar mode.
        const QRect betaRow = list->visualItemRect(list->item(1));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, betaRow.center());
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.takeFirst().at(0).toJsonObject().value("type").toString(), QStringLiteral("open"));

        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(betaRow.right() - 8, betaRow.center().y()));
        QCOMPARE(sent.count(), 1);
        {
            const QJsonObject msg = sent.takeFirst().at(0).toJsonObject();
            QCOMPARE(msg.value("type").toString(), QStringLiteral("closeSession"));
            QCOMPARE(msg.value("id").toString(), QStringLiteral("b"));
        }

        // Narrow (below sidebarThresholdPx): switches to top session tabs and hides the sidebar.
        chat.resize(620, 700);
        QCoreApplication::processEvents();
        QVERIFY(sidebar->isHidden());
        QVERIFY(!tabsBar->isHidden());
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Alpha"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Beta"));

        // Selecting a session via the top tab strip sends "open".
        QTest::mouseClick(tabs, Qt::LeftButton, {}, tabs->tabRect(1).center());
        QCOMPARE(sent.count(), 1);
        {
            const QJsonObject msg = sent.takeFirst().at(0).toJsonObject();
            QCOMPARE(msg.value("type").toString(), QStringLiteral("open"));
            QCOMPARE(msg.value("id").toString(), QStringLiteral("b"));
        }

        // Closing a session via its tab close button sends "closeSession".
        auto *closeBtn = qobject_cast<QToolButton *>(tabs->tabButton(1, QTabBar::RightSide));
        QVERIFY(closeBtn);
        closeBtn->click();
        QCOMPARE(sent.count(), 1);
        {
            const QJsonObject msg = sent.takeFirst().at(0).toJsonObject();
            QCOMPARE(msg.value("type").toString(), QStringLiteral("closeSession"));
            QCOMPARE(msg.value("id").toString(), QStringLiteral("b"));
        }

        // Widening back above the threshold restores the left sidebar and hides the tab strip.
        chat.resize(1100, 700);
        QCoreApplication::processEvents();
        QVERIFY(!sidebar->isHidden());
        QVERIFY(tabsBar->isHidden());
    }

    void layoutOptionsHideTerminalAndFileTabs() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QDir(tmp.path()).mkpath(QStringLiteral("src"));
        const QString filePath = tmp.filePath(QStringLiteral("src/sample.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("int main() { return 0; }\n");
        file.close();

        ChatView chat(nullptr, true);
        chat.setDirectory(tmp.path());
        chat.setShell([](const QString &, QWidget *parent) { return new QWidget(parent); });
        chat.resize(1200, 700);
        chat.show();
        chat.receive({{"type", "side"}, {"activity", QJsonArray{"Read src/sample.cpp"}}});

        auto *pane = chat.findChild<QWidget *>(QStringLiteral("pane"));
        QVERIFY(pane && !pane->isHidden());
        auto *paneTabs = pane->findChild<QTabWidget *>();
        QVERIFY(paneTabs);

        const auto hasTab = [paneTabs](const QString &name) {
            for (int i = 0; i < paneTabs->count(); ++i)
                if (paneTabs->tabText(i) == name) return true;
            return false;
        };

        // Defaults match CoderTerm: Terminal and File preview tabs are enabled.
        QVERIFY(hasTab(QStringLiteral("Terminal")));
        chat.openFile(filePath, 1, 1);
        QTRY_VERIFY(hasTab(QStringLiteral("File")));

        // Disabling Terminal and File preview tabs via ChatLayoutOptions removes both and blocks reopening File.
        ChatLayoutOptions ideOpts = chat.layoutOptions();
        ideOpts.allowTerminalTab = false;
        ideOpts.allowFilePreviewTab = false;
        chat.setLayoutOptions(ideOpts);
        QCoreApplication::processEvents();

        QVERIFY(!hasTab(QStringLiteral("Terminal")));
        QVERIFY(!hasTab(QStringLiteral("File")));
        QVERIFY(hasTab(QStringLiteral("Changes")));
        QVERIFY(hasTab(QStringLiteral("Media")));
        QVERIFY(hasTab(QStringLiteral("Activity")));
        QVERIFY(hasTab(QStringLiteral("Trace")));

        chat.openFile(filePath, 1, 1);
        QCoreApplication::processEvents();
        QVERIFY(!hasTab(QStringLiteral("File")));

        // Disabling the right pane hides both the pane and its toggle button.
        ideOpts.showRightPane = false;
        chat.setLayoutOptions(ideOpts);
        QCoreApplication::processEvents();
        QVERIFY(pane->isHidden());
        QToolButton *paneBtn = nullptr;
        for (QToolButton *b : chat.findChildren<QToolButton *>())
            if (b->accessibleName() == QLatin1String("pane")) paneBtn = b;
        QVERIFY(paneBtn && paneBtn->isHidden());
    }

    void runningChangedTracksActiveAndBackgroundSessions() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();

        QSignalSpy runningSpy(&chat, &ChatView::runningChanged);
        QVERIFY(!chat.isRunning());

        // Active session starts running.
        chat.receive({{"type", "state"}, {"session", "a"}, {"running", true},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "Alpha"}, {"running", true}, {"open", true}}}}});
        QVERIFY(chat.isRunning());
        QCOMPARE(runningSpy.count(), 1);
        QCOMPARE(runningSpy.takeFirst().at(0).toBool(), true);

        // Waiting for user answer pauses running state.
        chat.receive({{"type", "ask"}, {"id", "q1"}, {"question", "Allow?"}});
        QVERIFY(!chat.isRunning());
        QCOMPARE(runningSpy.count(), 1);
        QCOMPARE(runningSpy.takeFirst().at(0).toBool(), false);

        // Clearing the prompt resumes running state.
        chat.receive({{"type", "ask"}, {"question", ""}});
        QVERIFY(chat.isRunning());
        QCOMPARE(runningSpy.count(), 1);
        QCOMPARE(runningSpy.takeFirst().at(0).toBool(), true);

        // Active session finishes, but another session is still running.
        chat.receive({{"type", "state"}, {"session", "a"}, {"running", false},
                      {"sessions", QJsonArray{
                          QJsonObject{{"id", "a"}, {"title", "Alpha"}, {"running", false}, {"open", true}},
                          QJsonObject{{"id", "b"}, {"title", "Beta"}, {"running", true}, {"open", true}}
                      }}});
        QVERIFY(chat.isRunning());
        QCOMPARE(runningSpy.count(), 0);

        // All sessions finish.
        chat.receive({{"type", "state"}, {"session", "a"}, {"running", false},
                      {"sessions", QJsonArray{
                          QJsonObject{{"id", "a"}, {"title", "Alpha"}, {"running", false}, {"open", true}},
                          QJsonObject{{"id", "b"}, {"title", "Beta"}, {"running", false}, {"open", true}}
                      }}});
        QVERIFY(!chat.isRunning());
        QCOMPARE(runningSpy.count(), 1);
        QCOMPARE(runningSpy.takeFirst().at(0).toBool(), false);
    }

    void sentMessageShowsImmediatelyAndDeduplicatesEcho() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        QSignalSpy sent(&chat, &ChatView::sent);
        auto *input = chat.findChild<QPlainTextEdit *>();
        auto *empty = chat.findChild<QLabel *>(QStringLiteral("empty"));
        QVERIFY(input && empty);
        QVERIFY(!empty->isHidden());

        // Idle submit renders the user bubble immediately before any backend echo.
        QTest::keyClicks(input, "hello world");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        QVERIFY(empty->isHidden());
        auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("hello world"));

        // Matching backend echo is deduplicated rather than adding a second bubble.
        chat.receive(item("user", "hello world"));
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);

        // A second identical message after the first echo renders a second bubble and deduplicates its echo.
        QTest::keyClicks(input, "hello world");
        QTest::keyClick(input, Qt::Key_Return);
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 2);
        chat.receive(item("user", "hello world"));
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 2);

        // Image attachment optimistic bubble deduplicates against backend's "[Image: name]\n\nAttached: path" format.
        chat.receive({{"type", "draft"}, {"text", "check [Image #1]"}, {"images", QJsonArray{"/tmp/x/shot.png"}}});
        QTest::keyClick(input, Qt::Key_Return);
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 3);
        QCOMPARE(users.last()->toPlainText(), QStringLiteral("check [Image #1]"));
        chat.receive(item("user", "check [Image: shot.png]\n\nAttached: /tmp/x/shot.png"));
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 3);

        // Slash commands are not rendered as optimistic user bubbles.
        input->setPlainText(QStringLiteral("/compact"));
        QTest::keyClick(input, Qt::Key_Escape);
        QTest::keyClick(input, Qt::Key_Return);
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 3);
    }

    void queuedMessagesAndResetHandleOptimisticState() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);

        // While running, submitting queues the message and does not insert an optimistic user bubble.
        chat.receive({{"type", "state"}, {"running", true}});
        QTest::keyClicks(input, "queued prompt");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(chat.findChildren<QTextBrowser *>(QStringLiteral("user")).size(), 0);

        // When the backend dequeues and emits the user item, it renders once.
        chat.receive(item("user", "queued prompt"));
        auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("queued prompt"));

        // Return to idle, submit optimistically, then receive a reset before the echo arrives.
        chat.receive({{"type", "state"}, {"running", false}});
        QTest::keyClicks(input, "fresh message");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(chat.findChildren<QTextBrowser *>(QStringLiteral("user")).size(), 2);

        chat.receive({{"type", "reset"}, {"items", QJsonArray{QJsonObject{{"kind", "user"}, {"body", "fresh message"}}}}});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("fresh message"));

        // Because reset cleared pending optimistic state, a subsequent matching user item is not swallowed.
        chat.receive(item("user", "fresh message"));
        users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 2);
    }

    void aSubmitWhileReplyingShowsAtOnceAndQueuesOnce() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        chat.receive({{"type", "state"}, {"running", true}});

        // While running, the message goes out once to be queued and no optimistic bubble is inserted.
        QTest::keyClicks(input, "queued once");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(chat.findChildren<QTextBrowser *>(QStringLiteral("user")).size(), 0);
        QCOMPARE(sendsIn(written(program)), 1);

        // When the host dequeues and echoes the user item, it renders once.
        chat.receive(item("user", "queued once"));
        auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("queued once"));
    }

    void hostEchoOfASentMessageDoesNotRepeatTheBubble() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        chat.receive({{"type", "state"}, {"running", false}});

        QTest::keyClicks(input, "hello echo");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(chat.findChildren<QTextBrowser *>(QStringLiteral("user")).size(), 1);

        chat.receive(item("user", "hello echo"));
        auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("hello echo"));
        QCOMPARE(sendsIn(written(program)), 1);
    }

    void newChatShowsAPlaceholderAtOnceThenTakesTheHostsName() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}}}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *newChat = chat.findChild<QPushButton *>(QStringLiteral("newChat"));
        QVERIFY(list && newChat);
        QCOMPARE(list->count(), 1);

        // Pressing New shows a placeholder row at once, without waiting for the host.
        newChat->click();
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->item(0)->text(), QStringLiteral("New chat")); // first, above the open ones
        QVERIFY(list->item(0)->data(Qt::UserRole).toString().startsWith(QStringLiteral("pending-")));
        const auto sent = written(program);
        bool asked = false;
        for (const QJsonObject &m : sent) asked |= m.value("type").toString() == QLatin1String("new");
        QVERIFY(asked);

        // The host names the new session: the placeholder gives way to that id.
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "New chat"},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                                              QJsonObject{{"id", "b"}, {"title", "New chat"}, {"open", true}}}}});
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->item(1)->data(Qt::UserRole).toString(), QStringLiteral("b"));
        for (int i = 0; i < list->count(); ++i)
            QVERIFY(!list->item(i)->data(Qt::UserRole).toString().startsWith(QStringLiteral("pending-")));
    }

    void newChatWithEmptyHostSessionSendsAndClearsPlaceholder() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}}}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *newChat = chat.findChild<QPushButton *>(QStringLiteral("newChat"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(list && newChat && input);

        // Press New, then host replies like askagents: empty session id until the first message is sent.
        newChat->click();
        (void)written(program);
        chat.receive({{"type", "state"}, {"session", ""}, {"title", "New session"},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}}}});
        chat.receive({{"type", "reset"}, {"items", QJsonArray{}}});
        QCOMPARE(list->count(), 2);
        QVERIFY(list->item(0)->data(Qt::UserRole).toString().startsWith(QStringLiteral("pending-")));

        // Submitting on the unnamed new session must send immediately instead of trapping in m_heldSends.
        QTest::keyClicks(input, "hello new");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sendsIn(written(program)), 1);

        // Once the host creates and names the session, the placeholder is replaced by the real id.
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "hello new"}, {"running", true},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                                              QJsonObject{{"id", "b"}, {"title", "hello new"}, {"open", true}, {"running", true}}}}});
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->item(1)->data(Qt::UserRole).toString(), QStringLiteral("b"));

        // Pressing New then switching back to the previous session clears the placeholder too.
        newChat->click();
        (void)written(program);
        QCOMPARE(list->count(), 3);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "hello new"},
                      {"sessions", QJsonArray{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                                              QJsonObject{{"id", "b"}, {"title", "hello new"}, {"open", true}}}}});
        QTRY_COMPARE(list->count(), 2);
        for (int i = 0; i < list->count(); ++i)
            QVERIFY(!list->item(i)->data(Qt::UserRole).toString().startsWith(QStringLiteral("pending-")));
    }

    void draftStaysWithItsSession() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        const QJsonArray sessions{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}},
                                  QJsonObject{{"id", "b"}, {"title", "second"}, {"open", true}}};
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(list && input);

        // Typed in a, then a click opens b: the box must not show a's text in b.
        input->setPlainText(QStringLiteral("draft for a"));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QCOMPARE(input->toPlainText(), QString());

        // b's own draft, then back to a: a's text comes back, and b's is kept for b.
        input->setPlainText(QStringLiteral("draft for b"));
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        QCOMPARE(input->toPlainText(), QStringLiteral("draft for a"));
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "second"}, {"sessions", sessions}});
        QCOMPARE(input->toPlainText(), QStringLiteral("draft for b"));
    }

    void copyingAPasteCopiesItsText() {
        QLocalSocket socket; // never connected: only the box matters here
        ChatView chat(&socket, true);
        chat.resize(1200, 700);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);

        const QString body = QStringLiteral("line of pasted text\n").repeated(60); // long enough to be collapsed into a tag
        QApplication::clipboard()->setText(body);
        input->paste();
        QVERIFY(input->toPlainText().contains(QStringLiteral("[Pasted text #1")));

        input->selectAll();
        input->copy();
        QCOMPARE(QApplication::clipboard()->text(), body);
    }

    void typedInABlankChatStaysWithIt() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        const QJsonArray sessions{QJsonObject{{"id", "a"}, {"title", "first"}, {"open", true}}};
        chat.receive({{"type", "state"}, {"session", ""}, {"title", "New session"}, {"sessions", sessions}});
        auto *list = chat.findChild<QListWidget *>(QStringLiteral("sessions"));
        auto *input = chat.findChild<QPlainTextEdit *>();
        auto *newChat = chat.findChild<QPushButton *>(QStringLiteral("newChat"));
        QVERIFY(list && input && newChat);

        input->setPlainText(QStringLiteral("typed in blank"));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(0)).center());
        QCOMPARE(input->toPlainText(), QString()); // a's box is a's, not the blank chat's
        chat.receive({{"type", "state"}, {"session", "a"}, {"title", "first"}, {"sessions", sessions}});
        QCOMPARE(input->toPlainText(), QString());

        // New from a: the text typed in the blank chat is the new chat's.
        newChat->click();
        QCOMPARE(input->toPlainText(), QStringLiteral("typed in blank"));
    }

    void cancellingAfterTheFirstOfTwoPastesSendsBothInFull() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(compactState());
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        const QString first = longPaste();
        const QString second = QStringLiteral("second paste line\n").repeated(40);
        QApplication::clipboard()->setText(first);
        input->paste();
        QApplication::clipboard()->setText(second);
        input->paste();
        QTest::keyClick(input, Qt::Key_Return);
        const auto asked = written(program);
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().value("text").toString(), first);
        chat.receive({{"type", "compacted"}, {"id", asked.first().value("id")}, {"text", "kept one"}});
        const auto second_ask = written(program);
        QCOMPARE(second_ask.size(), 1);
        QCOMPARE(second_ask.first().value("text").toString(), second);

        auto *skip = chat.findChild<QPushButton *>(QStringLiteral("skipCompact"));
        QVERIFY(skip && !skip->isHidden());
        skip->click();
        const auto sent = written(program);
        QCOMPARE(sendsIn(sent), 1);
        QCOMPARE(sent.last().value("text").toString(), first + QStringLiteral(" ") + second);
    }

    void changingTheBoxDuringACompactionCancelsIt() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(900, 600);
        chat.show();
        chat.receive(compactState());
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        QApplication::clipboard()->setText(longPaste());
        input->paste();
        QTest::keyClick(input, Qt::Key_Return);
        const auto asked = written(program);
        QCOMPARE(asked.size(), 1);

        // Composer is free while the blue bubble compacts
        input->setPlainText(QStringLiteral("next message"));
        chat.receive({{"type", "compacted"}, {"id", asked.first().value("id")}, {"text", "kept"}});
        const auto sent = written(program);
        QCOMPARE(sendsIn(sent), 1);
        QCOMPARE(sent.last().value("text").toString(), QStringLiteral("kept"));
        QCOMPARE(input->toPlainText(), QStringLiteral("next message"));
    }

    void chatNamedFromTheBlankOneKeepsWhatWasTyped() {
        QLocalServer server;
        QLocalSocket program;
        QLocalSocket *chatEnd = nullptr;
        connectPair(server, program, chatEnd);
        ChatView chat(chatEnd, true);
        chat.resize(1200, 700);
        chat.show();
        chat.receive({{"type", "state"}, {"session", ""}, {"title", "New session"}, {"sessions", QJsonArray{}}});
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        input->setPlainText(QStringLiteral("still typing"));
        const QJsonArray named{QJsonObject{{"id", "b"}, {"title", "hello"}, {"open", true}}};
        chat.receive({{"type", "state"}, {"session", "b"}, {"title", "hello"}, {"sessions", named}});
        QCOMPARE(input->toPlainText(), QStringLiteral("still typing"));
    }

    void scrollToBottomAppearsAboveTheEndAndGoesThere() {
        QLocalSocket socket;
        ChatView chat(&socket, true);
        chat.resize(900, 500);
        chat.show();
        for (int i = 0; i < 40; ++i)
            chat.receive({{"type", "item"}, {"item", QJsonObject{{"kind", "assistant"}, {"body", QStringLiteral("Reply %1").arg(i)}}}});
        QScrollArea *area = nullptr; // the conversation, once it is laid out
        QTRY_VERIFY([&] {
            for (QScrollArea *one : chat.findChildren<QScrollArea *>())
                if (one->verticalScrollBar()->maximum() > 0) area = one;
            return area != nullptr;
        }());
        auto *button = chat.findChild<QToolButton *>(QStringLiteral("scrollToBottom"));
        QVERIFY(button);
        QScrollBar *bar = area->verticalScrollBar();
        QTRY_COMPARE(bar->value(), bar->maximum()); // at the end to begin with
        QVERIFY(!button->isVisible());

        bar->setValue(0);
        QTRY_VERIFY(button->isVisible());
        button->click();
        QTRY_COMPARE(bar->value(), bar->maximum());
        QTRY_VERIFY(!button->isVisible());
    }

    void submitWithNoConnectionStaysVisibleAsPending() {
        QLocalSocket socket; // never connected
        ChatView chat(&socket, true);
        chat.resize(900, 600);
        chat.show();
        auto *input = chat.findChild<QPlainTextEdit *>();
        QVERIFY(input);
        QSignalSpy sent(&chat, &ChatView::sent);

        QTest::keyClicks(input, "offline");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
        auto users = chat.findChildren<QTextBrowser *>(QStringLiteral("user"));
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.first()->toPlainText(), QStringLiteral("offline"));
        QVERIFY(!users.first()->isHidden());

        // The user is told it was not sent, and the text stays in the chat rather than vanishing.
        auto *note = chat.findChild<QLabel *>(QStringLiteral("notSent"));
        QVERIFY(note && !note->isHidden());
    }

    void clickingImageLinkInReplyOpensPopupDialog() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir(dir.path()).mkpath(QStringLiteral("my shots"));
        QImage img(40, 30, QImage::Format_RGB32);
        img.fill(Qt::blue);
        const QString imgPath = dir.filePath(QStringLiteral("my shots/long_paste_composer.png"));
        QVERIFY(img.save(imgPath));

        ChatView chat(nullptr, true);
        chat.resize(900, 700);
        chat.show();
        const QString url = QUrl::fromLocalFile(imgPath).toString(QUrl::FullyEncoded);
        chat.receive(delta(QStringLiteral("Here is a screenshot: [long_paste_composer.png](%1)").arg(url)));
        QTRY_VERIFY(transcript(chat).contains(QStringLiteral("long_paste_composer.png")));

        QTextBrowser *reply = nullptr;
        for (QTextBrowser *text : chat.findChildren<QTextBrowser *>())
            if (text->toPlainText().contains(QStringLiteral("long_paste_composer.png"))) reply = text;
        QVERIFY(reply);

        QTextCursor cursor = reply->document()->find(QStringLiteral("long_paste_composer.png"));
        cursor.setPosition(cursor.selectionStart());
        const QPoint at = reply->cursorRect(cursor).center() + QPoint(3, 0);
        QTest::mouseClick(reply->viewport(), Qt::LeftButton, Qt::NoModifier, at);
        QCoreApplication::processEvents();

        auto *view = chat.findChild<QDialog *>(QStringLiteral("imagePreview"));
        QVERIFY(view);
        QCOMPARE(view->windowTitle(), QStringLiteral("long_paste_composer.png"));
        // FilePreview should not have opened for an image.
        auto *preview = chat.findChild<FilePreview *>();
        QVERIFY(!preview || !preview->isVisible());
        view->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Direct openFile on an image also opens the popup dialog.
        chat.openFile(imgPath, 0, 1);
        QCoreApplication::processEvents();
        view = chat.findChild<QDialog *>(QStringLiteral("imagePreview"));
        QVERIFY(view);
        QCOMPARE(view->windowTitle(), QStringLiteral("long_paste_composer.png"));
        view->close();
    }

    // Quitting destroys the host with the application; a pane told of it then would call into widgets.
    // Last: the host is a singleton, and this deletes it.
    void hostGoesQuietly() {
        ChatHost *host = ChatHost::instance();
        QObject owner;
        int told = 0;
        bool opened = false;
        const QString token = host->add(&owner, [&](QLocalSocket *socket) {
            connect(socket, &QLocalSocket::disconnected, &owner, [&told] { ++told; });
            return opened = true;
        });
        QLocalSocket program;
        program.connectToServer(host->serverName());
        QVERIFY(program.waitForConnected());
        program.write(QJsonDocument(QJsonObject{{"type", "hello"}, {"v", 1}, {"token", token}}).toJson(QJsonDocument::Compact) + '\n');
        QTRY_VERIFY(opened);
        delete host;
        QCOMPARE(told, 0);
        QTRY_COMPARE(program.state(), QLocalSocket::UnconnectedState); // and the program still hears of it
    }

    void sentMessageHasCopyButton() {
        ChatView chat(nullptr, true);
        chat.resize(900, 600);
        chat.show();
        const QString msg = QStringLiteral("Please fix the build\nand run tests");
        chat.receive(item("user", msg));
        auto *copyBtn = chat.findChild<QToolButton *>(QStringLiteral("copyUserMessage"));
        QVERIFY(copyBtn);
        QTRY_VERIFY(copyBtn->isVisible());
        QApplication::clipboard()->clear();
        copyBtn->click();
        QCOMPARE(QApplication::clipboard()->text(), msg);
        QCOMPARE(copyBtn->toolTip(), QStringLiteral("Copied"));
    }
};

QTEST_MAIN(ChatViewTest)
#include "chatview_test.moc"
