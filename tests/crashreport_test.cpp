#include <QTest>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdlib>

#include "CrashReport.h"

// The test runs itself again as the program that goes wrong.
class CrashReportTest : public QObject {
    Q_OBJECT
    static QString after(const char *what, QStringList *archivedOut = nullptr) {
        QTemporaryDir folder;
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(what), folder.path()});
        if (!child.waitForFinished(20000)) return QStringLiteral("it never ended");
        const QString first = CrashReport::collect(folder.path());
        const QString second = CrashReport::collect(folder.path());
        if (archivedOut) *archivedOut = CrashReport::recentReports(folder.path());
        return first + (second.isEmpty() ? QString() : QStringLiteral("reported twice"));
    }
private slots:
    void aCrashIsNotedOnceAndArchived() {
        QStringList archived;
        const QString report = after("crash", &archived);
        QVERIFY2(report.contains("Crashed:") && !report.contains("reported twice"), qPrintable(report));
        QCOMPARE(archived.size(), 1);
    }
    void aFrozenWindowCapturesTimestampsAndRepeatedSamples() {
        QStringList archived;
        const QString report = after("freeze", &archived);
        QVERIFY2(report.contains("Stopped responding"), qPrintable(report));
        QVERIFY2(report.contains("Still not responding"), qPrintable(report));
        QVERIFY2(report.contains("Sample 2:"), qPrintable(report));
        QVERIFY2(report.contains("answered again"), qPrintable(report));
        QVERIFY2(report.contains(QRegularExpression(QStringLiteral("\\[\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}Z\\]"))),
                 qPrintable(report));
        QCOMPARE(archived.size(), 1);
    }
    void aQuietRunLeavesNothing() {
        QStringList archived;
        QCOMPARE(after("quit", &archived), QString());
        QVERIFY(archived.isEmpty());
    }
    void archivePrunesOldReports() {
        QTemporaryDir folder;
        for (int i = 1; i <= 25; ++i) {
            QFile f(QStringLiteral("%1/%2-100.txt").arg(folder.path()).arg(i, 4, 10, QLatin1Char('0')));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Stopped responding\n");
        }
        const QString collected = CrashReport::collect(folder.path());
        QVERIFY(!collected.isEmpty());
        QVERIFY(CrashReport::collect(folder.path()).isEmpty());
        const QStringList archived = CrashReport::recentReports(folder.path(), 50);
        QCOMPARE(archived.size(), 20);
        QVERIFY(archived.first().endsWith(QStringLiteral("/0025-100.txt")));
        QVERIFY(archived.last().endsWith(QStringLiteral("/0006-100.txt")));
    }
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
