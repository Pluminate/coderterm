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
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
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
constexpr int kMaxSamplesPerHang = 5;
constexpr int kMaxArchivedReports = 20;

char g_header[256];
std::atomic<unsigned> g_beat{0};
std::atomic<bool> g_sampling{false};
static_assert(std::atomic<bool>::is_always_lock_free, "g_sampling must be lock-free for signal safety");

void formatUtcTimestamp(char *buf, size_t size) {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef Q_OS_WIN
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    if (std::strftime(buf, size, "%Y-%m-%dT%H:%M:%SZ", &utc) == 0 && size > 0) buf[0] = '\0';
}

#ifdef Q_OS_WIN
HANDLE g_file = INVALID_HANDLE_VALUE;
void put(const char *text) {
    if (g_file == INVALID_HANDLE_VALUE || !text) return;
    DWORD written = 0;
    WriteFile(g_file, text, DWORD(std::strlen(text)), &written, nullptr);
}
void flushFile() {
    if (g_file != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file);
}

LONG WINAPI crashed(EXCEPTION_POINTERS *what) {
    char line[MAX_PATH + 64];
    char ts[32];
    formatUtcTimestamp(ts, sizeof ts);
    put(g_header);
    std::snprintf(line, sizeof line, "[%s] Crashed: exception 0x%08lx\n", ts, what->ExceptionRecord->ExceptionCode);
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
    flushFile();
    return EXCEPTION_CONTINUE_SEARCH; // Windows' own reporting still happens
}
#else
int g_file = -1;
pthread_t g_window;
void put(const char *text) {
    if (g_file < 0 || !text) return;
    const char *p = text;
    size_t len = std::strlen(text);
    while (len > 0) {
        const ssize_t n = ::write(g_file, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        p += n;
        len -= size_t(n);
    }
}
void flushFile() {
    if (g_file >= 0) (void)::fsync(g_file);
}
void putEpochPrefix() {
    // Async-signal-safe decimal formatting of POSIX epoch seconds.
    long long secs = static_cast<long long>(::time(nullptr));
    char buf[32];
    int pos = int(sizeof buf) - 1;
    buf[pos] = '\0';
    if (secs <= 0) {
        buf[--pos] = '0';
    } else {
        while (secs > 0 && pos > 0) {
            buf[--pos] = char('0' + (secs % 10));
            secs /= 10;
        }
    }
    put("[epoch=");
    put(buf + pos);
    put("] ");
}
void stack() {
    void *frames[48];
    backtrace_symbols_fd(frames, backtrace(frames, 48), g_file);
}

// Only what is safe inside a signal handler: no allocation, no Qt.
void crashed(int signal) {
    put(g_header);
    putEpochPrefix();
    put("Crashed: ");
    put(signal == SIGSEGV ? "SIGSEGV" : signal == SIGABRT ? "SIGABRT" : signal == SIGBUS ? "SIGBUS" : signal == SIGFPE ? "SIGFPE" : "SIGILL");
    put("\n");
    stack();
    flushFile();
    ::signal(signal, SIG_DFL);
    ::raise(signal); // die as it would have
}
void whereStuck(int) {
    stack();
    flushFile();
    g_sampling.store(false, std::memory_order_release);
}
#endif

// Looks every beat for the sign of life the window's thread gives.
struct Watchdog {
    std::thread thread;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;

    void run(int beatMs, int misses) {
        unsigned seen = g_beat.load();
        int missed = 0;
        int samplesTaken = 0;
        auto lastBeatAt = std::chrono::steady_clock::now();
        auto hangStartedAt = lastBeatAt;
        std::unique_lock<std::mutex> lock(mutex);
        while (!wake.wait_for(lock, std::chrono::milliseconds(beatMs), [this] { return stop; })) {
            const auto now = std::chrono::steady_clock::now();
            const unsigned beat = g_beat.load();
            if (beat != seen) {
                if (missed >= misses) {
                    // Give an in-flight SIGUSR2 backtrace a brief moment to finish before logging recovery.
                    for (int i = 0; i < 10 && g_sampling.load(std::memory_order_acquire); ++i)
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    char ts[32];
                    formatUtcTimestamp(ts, sizeof ts);
                    const auto hungMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - hangStartedAt).count();
                    char line[160];
                    std::snprintf(line, sizeof line, "[%s] It answered again after %lld ms (%d missed beats).\n",
                                  ts, static_cast<long long>(hungMs), missed);
                    put(line);
                    flushFile();
                }
                seen = beat;
                missed = 0;
                samplesTaken = 0;
                lastBeatAt = now;
            } else {
                ++missed;
                if (missed == misses) {
                    hangStartedAt = lastBeatAt;
                    char ts[32];
                    formatUtcTimestamp(ts, sizeof ts);
                    const auto hungMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - hangStartedAt).count();
                    char line[192];
                    std::snprintf(line, sizeof line,
                                  "[%s] Stopped responding (missed %d beats, ~%lld ms). The window's thread was here:\n",
                                  ts, missed, static_cast<long long>(hungMs));
                    put(g_header);
                    put(line);
                    flushFile();
                    samplesTaken = 1;
#ifndef Q_OS_WIN
                    g_sampling.store(true, std::memory_order_release);
                    pthread_kill(g_window, SIGUSR2);
#endif
                } else if (missed > misses && (missed % misses) == 0 && samplesTaken < kMaxSamplesPerHang) {
                    char ts[32];
                    formatUtcTimestamp(ts, sizeof ts);
                    const auto hungMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - hangStartedAt).count();
                    ++samplesTaken;
                    char line[224];
#ifndef Q_OS_WIN
                    if (g_sampling.load(std::memory_order_acquire)) {
                        std::snprintf(line, sizeof line,
                                      "[%s] Still not responding (missed %d beats, ~%lld ms). Previous sample still pending.\n",
                                      ts, missed, static_cast<long long>(hungMs));
                        put(line);
                        flushFile();
                    } else {
                        std::snprintf(line, sizeof line,
                                      "[%s] Still not responding (missed %d beats, ~%lld ms). Sample %d:\n",
                                      ts, missed, static_cast<long long>(hungMs), samplesTaken);
                        put(line);
                        flushFile();
                        g_sampling.store(true, std::memory_order_release);
                        pthread_kill(g_window, SIGUSR2);
                    }
#else
                    std::snprintf(line, sizeof line,
                                  "[%s] Still not responding (missed %d beats, ~%lld ms). Sample %d:\n",
                                  ts, missed, static_cast<long long>(hungMs), samplesTaken);
                    put(line);
                    flushFile();
#endif
                }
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
    action.sa_flags = SA_RESTART | SA_ONSTACK;
    sigaction(SIGUSR2, &action, nullptr);
#endif

    auto *beat = new QTimer(qApp);
    QObject::connect(beat, &QTimer::timeout, beat, [] { ++g_beat; });
    beat->start(beatMs);
    static Watchdog watchdog;
    watchdog.thread = std::thread([beatMs, misses] { watchdog.run(beatMs, misses); });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [] { watchdog.end(); });
}

QString CrashReport::historyFolder(const QString &folder) {
    return folder + QStringLiteral("/history");
}

QStringList CrashReport::recentReports(const QString &folder, int limit) {
    const QString history = historyFolder(folder);
    const QStringList names = QDir(history).entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name | QDir::Reversed);
    QStringList paths;
    const int count = limit > 0 ? qMin(limit, int(names.size())) : int(names.size());
    paths.reserve(count);
    for (int i = 0; i < count; ++i)
        paths << history + QLatin1Char('/') + names.at(i);
    return paths;
}

QString CrashReport::collect(const QString &folder) {
    QStringList reports;
    const QString history = historyFolder(folder);
    const QStringList names = QDir(folder).entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (const QString &name : names) {
        const QString path = folder + QLatin1Char('/') + name;
        QLockFile lock(path + QStringLiteral(".lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) continue; // that one is still running
        QString text;
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            text = QString::fromUtf8(file.read(100000)).trimmed();
            file.close();
        }
        if (!text.isEmpty()) {
            reports << text;
            if (QDir().mkpath(history)) {
                const QString archived = history + QLatin1Char('/') + name;
                QFile::remove(archived);
                if (!QFile::rename(path, archived)) file.remove();
            } else {
                file.remove();
            }
        } else {
            file.remove();
        }
    }
    const QStringList archivedNames = QDir(history).entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (int i = kMaxArchivedReports; i < archivedNames.size(); ++i)
        QFile::remove(history + QLatin1Char('/') + archivedNames.at(i));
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
                                           "Nothing is sent unless you submit it there, and issues are public. "
                                           "A local copy is kept in the reports history folder."));
    box->setDetailedText(report);
    QPushButton *send = box->addButton(QStringLiteral("Report on GitHub…"), QMessageBox::AcceptRole);
    QPushButton *openLogs = box->addButton(QStringLiteral("Open Logs Folder"), QMessageBox::ActionRole);
    box->addButton(QStringLiteral("Don't report"), QMessageBox::RejectRole);
    const QString history = historyFolder(folder);
    QObject::connect(box, &QMessageBox::finished, box, [box, send, openLogs, report, history] {
        if (box->clickedButton() == send) QDesktopServices::openUrl(issueUrl(report));
        else if (box->clickedButton() == openLogs) QDesktopServices::openUrl(QUrl::fromLocalFile(history));
    });
    box->open();
}
