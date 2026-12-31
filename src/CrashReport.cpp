#include "CrashReport.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#endif

namespace {
char g_header[256];
std::atomic<unsigned> g_beat{0};

#ifdef Q_OS_WIN
HANDLE g_file = INVALID_HANDLE_VALUE;
void put(const char *text) {
    DWORD written = 0;
    WriteFile(g_file, text, DWORD(std::strlen(text)), &written, nullptr);
}

LONG WINAPI crashed(EXCEPTION_POINTERS *what) {
    char line[MAX_PATH + 64];
    put(g_header);
    std::snprintf(line, sizeof line, "Crashed: exception 0x%08lx\n", what->ExceptionRecord->ExceptionCode);
    put(line);
    void *frames[48];
    const USHORT count = CaptureStackBackTrace(0, 48, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) { // the module and the place in it: enough to find the line with its symbols
        HMODULE module = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(frames[i]), &module))
            GetModuleFileNameA(module, name, MAX_PATH);
        const char *slash = std::strrchr(name, '\\');
        std::snprintf(line, sizeof line, "  %s+0x%llx\n", slash ? slash + 1 : name,
                      static_cast<unsigned long long>(static_cast<char *>(frames[i]) - reinterpret_cast<char *>(module)));
        put(line);
    }
    return EXCEPTION_CONTINUE_SEARCH; // Windows' own reporting still happens
}
#else
int g_file = -1;
pthread_t g_window;
void put(const char *text) { (void)!::write(g_file, text, std::strlen(text)); }
void stack() {
    void *frames[48];
    backtrace_symbols_fd(frames, backtrace(frames, 48), g_file);
}

// Only what is safe inside a signal handler: no allocation, no Qt.
void crashed(int signal) {
    put(g_header);
    put("Crashed: ");
    put(signal == SIGSEGV ? "SIGSEGV" : signal == SIGABRT ? "SIGABRT" : signal == SIGBUS ? "SIGBUS" : signal == SIGFPE ? "SIGFPE" : "SIGILL");
    put("\n");
    stack();
    ::signal(signal, SIG_DFL);
    ::raise(signal); // die as it would have
}
void whereStuck(int) { stack(); }
#endif

// Looks every beat for the sign of life the window's thread gives.
struct Watchdog {
    std::thread thread;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;

    void run(int beatMs, int misses) {
        unsigned seen = 0;
        int missed = 0;
        std::unique_lock<std::mutex> lock(mutex);
        while (!wake.wait_for(lock, std::chrono::milliseconds(beatMs), [this] { return stop; })) {
            const unsigned beat = g_beat.load();
            if (beat != seen) {
                if (missed >= misses) put("It answered again.\n");
                seen = beat;
                missed = 0;
            } else if (++missed == misses) {
                put(g_header);
                put("Stopped responding. The window's thread was here:\n");
#ifndef Q_OS_WIN
                pthread_kill(g_window, SIGUSR2);
#endif
            }
        }
    }
    void end() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        wake.notify_all();
        if (thread.joinable()) thread.join();
    }
    ~Watchdog() { end(); }
};
}

void CrashReport::install(const QString &folder, int beatMs, int misses) {
    static std::unique_ptr<QLockFile> lock; // held while we live: a file without its lock is from a run that ended
    if (lock || !QDir().mkpath(folder)) return;
    const QString path = QStringLiteral("%1/%2-%3.txt").arg(folder).arg(QDateTime::currentMSecsSinceEpoch()).arg(QCoreApplication::applicationPid());
    lock = std::make_unique<QLockFile>(path + QStringLiteral(".lock"));
    lock->setStaleLockTime(0);
    if (!lock->tryLock()) return;
    const QByteArray header = QStringLiteral("CoderTerm %1, %2 (%3), Qt %4\n")
                                  .arg(QCoreApplication::applicationVersion(), QSysInfo::prettyProductName(),
                                       QSysInfo::currentCpuArchitecture(), QLatin1String(qVersion())).toUtf8();
    qstrncpy(g_header, header.constData(), sizeof g_header);

#ifdef Q_OS_WIN
    g_file = CreateFileW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()), FILE_APPEND_DATA,
                         FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_file == INVALID_HANDLE_VALUE) return;
    SetUnhandledExceptionFilter(crashed);
#else
    g_file = ::open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (g_file < 0) return;
    g_window = pthread_self();
    void *first[1];
    backtrace(first, 1); // loads what it needs now, not inside a handler
    static char spare[64 * 1024]; // a stack overflow leaves none of its own
    stack_t other{};
    other.ss_sp = spare;
    other.ss_size = sizeof spare;
    sigaltstack(&other, nullptr);
    struct sigaction action {};
    sigemptyset(&action.sa_mask);
    action.sa_handler = crashed;
    action.sa_flags = SA_ONSTACK;
    for (int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(signal, &action, nullptr);
    action.sa_handler = whereStuck;
    action.sa_flags = SA_RESTART;
    sigaction(SIGUSR2, &action, nullptr);
#endif

    auto *beat = new QTimer(qApp);
    QObject::connect(beat, &QTimer::timeout, beat, [] { ++g_beat; });
    beat->start(beatMs);
    static Watchdog watchdog;
    watchdog.thread = std::thread([beatMs, misses] { watchdog.run(beatMs, misses); });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [] { watchdog.end(); });
}

QString CrashReport::collect(const QString &folder) {
    QStringList reports;
    const QStringList names = QDir(folder).entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (const QString &name : names) {
        const QString path = folder + QLatin1Char('/') + name;
        QLockFile lock(path + QStringLiteral(".lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) continue; // that one is still running
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const QString text = QString::fromUtf8(file.read(100000)).trimmed();
            if (!text.isEmpty()) reports << text;
            file.close();
        }
        file.remove();
    }
    return reports.join(QStringLiteral("\n\n"));
}

QString CrashReport::scrubbed(QString report) {
    const QString home = QDir::homePath();
    if (home.size() > 1) report.replace(home, QStringLiteral("~")).replace(QDir::toNativeSeparators(home), QStringLiteral("~"));
    static const QRegularExpression someone(QStringLiteral("([/\\\\](?:Users|home)[/\\\\])[^/\\\\\\s]+"));
    return report.replace(someone, QStringLiteral("\\1user"));
}

QUrl CrashReport::issueUrl(const QString &report) {
    const QString title = report.contains(QStringLiteral("Crashed:")) ? QStringLiteral("CoderTerm crashed")
                                                                     : QStringLiteral("CoderTerm stopped responding");
    // A browser takes only so long an address.
    const QString body = QStringLiteral("What I was doing:\n\n\n```\n%1\n```\n").arg(report.left(4000));
    return QUrl::fromEncoded("https://github.com/Pluminate/coderterm/issues/new?title=" + QUrl::toPercentEncoding(title)
                             + "&body=" + QUrl::toPercentEncoding(body));
}

void CrashReport::offer(const QString &folder, QWidget *parent) {
    const QString report = scrubbed(collect(folder));
    if (report.isEmpty()) return;
    auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("CoderTerm"),
                                report.contains(QStringLiteral("Crashed:")) ? QStringLiteral("CoderTerm closed unexpectedly last time.")
                                                                            : QStringLiteral("CoderTerm stopped responding last time."),
                                QMessageBox::NoButton, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(QStringLiteral("Report it on GitHub? The page opens in your browser with the details below. "
                                           "Nothing is sent unless you submit it there, and issues are public."));
    box->setDetailedText(report);
    QPushButton *send = box->addButton(QStringLiteral("Report on GitHub…"), QMessageBox::AcceptRole);
    box->addButton(QStringLiteral("Don't report"), QMessageBox::RejectRole);
    QObject::connect(box, &QMessageBox::finished, box, [box, send, report] {
        if (box->clickedButton() == send) QDesktopServices::openUrl(issueUrl(report));
    });
    box->open();
}
