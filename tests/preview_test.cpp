#include <QLineEdit>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include "CodeSearch.h"
#include "FilePreview.h"
#include "PluminateLink.h"

class PreviewTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;

    void write(const QString &name, const QByteArray &text) {
        QFile f(m_tmp.filePath(name));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(text);
    }

private slots:
    void initTestCase() {
        QDir(m_tmp.path()).mkpath(QStringLiteral("app"));
        write("app/Config.kt", "package app\n\ndata class InputConfig(\n    val enabled: Boolean = true,\n)\n");
        write("app/Use.kt", "fun show(config: InputConfig) = config\nval other = InputConfigs()\n");
        QProcess git;
        git.setWorkingDirectory(m_tmp.path());
        git.start("git", {"init", "-q"}); // nothing added: new files must be found too
        QVERIFY(git.waitForFinished() && git.exitCode() == 0);
    }

    void aNameOpensItsDefinitionAndListsItsUses() {
        FilePreview preview(true);
        preview.resize(600, 500);
        preview.show();
        preview.lookUp("InputConfig", {m_tmp.filePath("app")});
        QTRY_VERIFY(preview.path().endsWith("app/Config.kt"));
        QCOMPARE(preview.line(), 3);
        auto *title = preview.findChild<QLineEdit *>("previewTitle"); // text to select and copy
        QVERIFY(title && title->isReadOnly());
        title->selectAll();
        title->copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("app/Config.kt"));
        preview.showUsages();
        auto *hits = preview.findChild<QListWidget *>("previewHits");
        QTRY_COMPARE(hits->count(), 2); // whole words only: InputConfigs is another name
        auto *code = preview.findChild<QPlainTextEdit *>("previewCode");
        auto *button = preview.findChild<QPushButton *>("previewUsages");
        QVERIFY(hits->isVisible() && !code->isVisible()); // the list has the whole preview
        button->click();
        QVERIFY(!hits->isVisible() && code->isVisible());
        button->click();
        QTRY_VERIFY(hits->isVisible());
        QTest::keyClick(&preview, Qt::Key_Escape);
        QVERIFY(!hits->isVisible() && code->isVisible());
    }

    void theFirstLookIsAtTheLine() {
        QByteArray text;
        for (int i = 1; i <= 300; ++i) text += "line " + QByteArray::number(i) + "\n";
        write("app/long.txt", text);
        FilePreview preview(true);
        preview.resize(500, 400);
        preview.openFile(m_tmp.filePath("app/long.txt"), 200); // before it has ever been laid out
        preview.show();
        auto *code = preview.findChild<QPlainTextEdit *>("previewCode");
        const auto where = [code] { return code->cursorRect().center().y() * 100 / qMax(1, code->viewport()->height()); };
        QTRY_VERIFY(code->textCursor().blockNumber() == 199 && where() > 25 && where() < 75);
    }

    void aBareFileNameIsFoundInTheProject() {
        FilePreview preview(false);
        preview.openReference("Use.kt:2-3", {m_tmp.path()}); // a range opens at its first line
        QTRY_VERIFY(preview.path().endsWith("app/Use.kt"));
        QCOMPARE(preview.line(), 2);
    }

    void pluminateIsAskedForTheLine() {
        int started = 0;
        PluminateLink::setLauncher({[] { return true; }, [&] { ++started; return true; }});
        QString failed;
        QWidget context;
        QByteArray request;
        QLocalServer server;
        connect(&server, &QLocalServer::newConnection, this, [&] {
            QLocalSocket *socket = server.nextPendingConnection();
            connect(socket, &QLocalSocket::readyRead, socket, [&, socket] {
                if (!socket->canReadLine()) return;
                request = socket->readLine();
                socket->write("ok\n");
            });
        });
        // Not listening yet, as when it has just been started.
        qputenv("USER", "preview-test");
        QLocalServer::removeServer(PluminateLink::serverName());
        PluminateLink::open("/p/app/Config.kt", 3, 1, "/p", &context, [&](const QString &why) { failed = why; });
        QTest::qWait(700);
        QVERIFY(server.listen(PluminateLink::serverName()));
        QTRY_VERIFY_WITH_TIMEOUT(!request.isEmpty(), 5000);
        const QJsonObject sent = QJsonDocument::fromJson(request).object();
        QCOMPARE(sent.value("path").toString(), QStringLiteral("/p/app/Config.kt"));
        QCOMPARE(sent.value("line").toInt(), 3);
        QCOMPARE(started, 1);
        QVERIFY(failed.isEmpty());

        // Already running: it is not started a second time (on a Mac it is only brought forward).
        started = 0;
        request.clear();
        PluminateLink::open("/p/app/Config.kt", 4, 1, "/p", &context, [&](const QString &why) { failed = why; });
        QTRY_VERIFY_WITH_TIMEOUT(!request.isEmpty(), 5000);
        QTest::qWait(200);
#ifdef Q_OS_MACOS
        QCOMPARE(started, 1);
#else
        QCOMPARE(started, 0);
#endif
        server.close();

        // One that never listens is reported.
        PluminateLink::open("/p/app/Config.kt", 3, 1, "/p", &context, [&](const QString &why) { failed = why; }, 800);
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 5000);
        PluminateLink::setLauncher({});
    }

    void openInPluminateUsesCurrentProjectFolder() {
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        QDir(workspace.path()).mkpath(QStringLiteral("sub/deep"));
        const QString file = workspace.filePath(QStringLiteral("sub/deep/notes.txt"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello\nworld\n");
        f.close();

        PluminateLink::setLauncher({[] { return true; }, [] { return true; }});
        QByteArray request;
        QLocalServer server;
        connect(&server, &QLocalServer::newConnection, this, [&] {
            QLocalSocket *socket = server.nextPendingConnection();
            connect(socket, &QLocalSocket::readyRead, socket, [&, socket] {
                if (!socket->canReadLine()) return;
                request = socket->readLine();
                socket->write("ok\n");
            });
        });
        qputenv("USER", "preview-project-test");
        QLocalServer::removeServer(PluminateLink::serverName());
        QVERIFY(server.listen(PluminateLink::serverName()));

        FilePreview preview(true);
        preview.projectDirectory = [&] { return workspace.path(); };
        preview.openFile(file, 2);
        auto *ide = preview.findChild<QPushButton *>("previewIde");
        QVERIFY(ide);
        ide->click();

        QTRY_VERIFY_WITH_TIMEOUT(!request.isEmpty(), 5000);
        const QJsonObject sent = QJsonDocument::fromJson(request).object();
        QCOMPARE(sent.value("path").toString(), QFileInfo(file).absoluteFilePath());
        QCOMPARE(sent.value("line").toInt(), 2);
        QCOMPARE(sent.value("project").toString(), QDir::cleanPath(QFileInfo(workspace.path()).absoluteFilePath()));

        // A file outside the current folder falls back to its own Git repository.
        request.clear();
        preview.openFile(m_tmp.filePath(QStringLiteral("app/Config.kt")), 3);
        ide->click();
        QTRY_VERIFY_WITH_TIMEOUT(!request.isEmpty(), 5000);
        const QJsonObject outside = QJsonDocument::fromJson(request).object();
        QCOMPARE(outside.value("project").toString(), QDir::cleanPath(QFileInfo(m_tmp.path()).absoluteFilePath()));

        server.close();
        PluminateLink::setLauncher({});
    }
};

QTEST_MAIN(PreviewTest)
#include "preview_test.moc"
