#include <QTest>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdlib>

#include "CrashReport.h"

// The test runs itself again as the program that goes wrong.
class CrashReportTest : public QObject {
    Q_OBJECT
    static QString after(const char *what) {
        QTemporaryDir folder;
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(what), folder.path()});
        if (!child.waitForFinished(20000)) return QStringLiteral("it never ended");
        return CrashReport::collect(folder.path()) + (CrashReport::collect(folder.path()).isEmpty() ? QString() : "reported twice");
    }
private slots:
    void aCrashIsNotedOnce() {
        const QString report = after("crash");
        QVERIFY2(report.contains("Crashed:") && !report.contains("reported twice"), qPrintable(report));
    }
    void aFrozenWindowIsNoted() {
        const QString report = after("freeze");
        QVERIFY2(report.contains("Stopped responding") && report.contains("answered again"), qPrintable(report));
    }
    void aQuietRunLeavesNothing() { QCOMPARE(after("quit"), QString()); }
    void theReportNamesNoOne() {
        QCOMPARE(CrashReport::scrubbed("at /Users/someone/x and C:\\Users\\Some.One\\y"), QString("at /Users/user/x and C:\\Users\\user\\y"));
        const QUrl url = CrashReport::issueUrl("Crashed: SIGSEGV\n#1 a&b");
        QCOMPARE(url.host(), QString("github.com"));
        QVERIFY(url.toString(QUrl::FullyEncoded).contains("%231%20a%26b"));
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc == 3) {
        CrashReport::install(QString::fromLocal8Bit(argv[2]), 20, 5);
        const QByteArray what = argv[1];
        QTimer::singleShot(60, &app, [what] {
            if (what == "crash") std::abort();
            if (what == "freeze") QThread::msleep(600);
            QTimer::singleShot(100, qApp, &QCoreApplication::quit);
        });
        return app.exec();
    }
    CrashReportTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "crashreport_test.moc"
