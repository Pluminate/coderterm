#include <QScrollBar>
#include <QToolButton>
#include <QMessageBox>
#include "ChatView.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTextBrowser>

class ChatViewTest : public QObject {
    Q_OBJECT

    static QString transcript(const ChatView &chat) {
        QString all;
        for (const QTextBrowser *text : chat.findChildren<QTextBrowser *>()) all += text->toPlainText() + QLatin1Char('\n');
        return all;
    }
    static QJsonObject item(const char *kind, const QString &body, bool aside = false) {
        return {{"type", "item"}, {"item", QJsonObject{{"kind", kind}, {"body", body}, {"title", body}, {"aside", aside}}}};
    }
    static QJsonObject delta(const QString &text) { return {{"type", "delta"}, {"text", text}}; }

private slots:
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
        chat.receive({{"type", "state"}, {"git", QJsonObject{{"folder", "/tmp/p"}, {"action", "push"}}}});
        QVERIFY(!button("commit")->isEnabled());
        QCOMPARE(button("push")->text(), QStringLiteral("Pushing…"));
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
        QVERIFY(sessions->item(1)->icon().isNull());
        const QImage first = sessions->item(0)->icon().pixmap(14, 14).toImage();
        QVERIFY(!first.isNull());
        QTRY_VERIFY(sessions->item(0)->icon().pixmap(14, 14).toImage() != first);
        chat.receive(state(false));
        QVERIFY(sessions->item(0)->icon().isNull());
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
};

QTEST_MAIN(ChatViewTest)
#include "chatview_test.moc"
