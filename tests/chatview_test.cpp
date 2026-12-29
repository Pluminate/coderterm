#include "ChatView.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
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
};

QTEST_MAIN(ChatViewTest)
#include "chatview_test.moc"
