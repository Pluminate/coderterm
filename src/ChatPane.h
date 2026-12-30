#pragma once
#include <QDesktopServices>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>
#include <QScrollBar>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>
#include <utility>

#include "ChatActivity.h"

// What the session has to browse beside its conversation: the files it changed, the media it shared
// and what its agents did. The program sends it all as one "side" message.
class ChatPane : public QWidget {
public:
    using DiffHtml = std::function<QString(const QString &)>;

    ChatPane(DiffHtml render, QWidget *parent = nullptr) : QWidget(parent), m_render(std::move(render)) {
        setObjectName(QStringLiteral("pane"));
        setAttribute(Qt::WA_StyledBackground);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 6);
        m_tabs = new QTabWidget(this);
        m_tabs->setDocumentMode(true);
        layout->addWidget(m_tabs);
        m_tabs->tabBar()->setElideMode(Qt::ElideNone);
        m_tabs->tabBar()->setExpanding(false);
        m_tabs->tabBar()->setDrawBase(false);

        auto *changes = new QSplitter(Qt::Vertical);
        changes->setChildrenCollapsible(false);
        m_files = new QListWidget(changes);
        m_files->setObjectName(QStringLiteral("paneFiles"));
        m_files->setTextElideMode(Qt::ElideMiddle);
        m_diff = new QTextBrowser(changes);
        m_diff->setObjectName(QStringLiteral("diff"));
        m_diff->setLineWrapMode(QTextEdit::NoWrap);
        changes->setStretchFactor(1, 3);
        QObject::connect(m_files, &QListWidget::currentItemChanged, this, [this] { showDiff(); });

        m_media = new QListWidget();
        m_media->setObjectName(QStringLiteral("paneMedia"));
        m_media->setIconSize(QSize(96, 72));
        QObject::connect(m_media, &QListWidget::itemClicked, this, [](QListWidgetItem *item) {
            const QString path = item->data(Qt::UserRole).toString();
            // Only what looks like a picture or a film: opening anything else could run it.
            static const QStringList kinds{"png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff", "heic", "avif", "mp4", "mov", "webm"};
            if (kinds.contains(QFileInfo(path).suffix().toLower())) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });

        m_talk = new ChatActivity();

        // Text rather than a list, so that any part of it can be selected and copied.
        m_activity = new QTextEdit();
        m_activity->setObjectName(QStringLiteral("paneTrace"));
        m_activity->setReadOnly(true);
        m_activity->setAcceptRichText(false);
        m_activity->setFrameShape(QFrame::NoFrame);
        m_activity->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);

        m_tabs->addTab(changes, QStringLiteral("Changes"));
        m_tabs->addTab(m_media, QStringLiteral("Media"));
        m_tabs->addTab(m_talk, QStringLiteral("Activity"));
        m_tabs->addTab(m_activity, QStringLiteral("Trace"));
        QObject::connect(m_tabs, &QTabWidget::currentChanged, this, [this] { startTerminal(); });
    }

    bool hasFiles() const { return m_files->count() + m_media->count() > 0; }
    bool hasContent() const { return m_preview || m_shellHost || hasSide() || m_talk->count() > 0; }

    // A shell of the reader's own, in a tab that starts it when first looked at.
    using MakeShell = std::function<QWidget *(QWidget *parent)>;
    void setShell(MakeShell make) {
        m_makeShell = std::move(make);
        m_shellHost = new QWidget();
        m_shellHost->setObjectName(QStringLiteral("paneTerminal"));
        (new QVBoxLayout(m_shellHost))->setContentsMargins(0, 4, 0, 0);
        m_tabs->insertTab(4, m_shellHost, QStringLiteral("Terminal")); // after Trace
    }
    QWidget *shell() const { return m_shell; }
    bool shellShown() const { return m_shellHost && m_tabs->currentWidget() == m_shellHost; }
    void startTerminal() {
        if (!shellShown() || isHidden()) return;
        if (!m_shell && (m_shell = m_makeShell(m_shellHost))) {
            m_shellHost->layout()->addWidget(m_shell);
            // "exit" ends it; the next visit starts another.
            QObject::connect(m_shell, &QObject::destroyed, this, [this] { m_shell = nullptr; });
        }
        if (m_shell) m_shell->setFocus();
    }
    ChatActivity *conversation() const { return m_talk; }

    // A file looked at from the conversation gets a tab of its own, after the three the session fills.
    void showFile(QWidget *preview) {
        if (m_tabs->indexOf(preview) < 0) m_tabs->addTab(preview, QStringLiteral("File"));
        m_preview = preview;
        m_tabs->setCurrentWidget(preview);
    }
    void closeFile() {
        if (m_preview) m_tabs->removeTab(m_tabs->indexOf(m_preview));
        if (m_preview) m_preview->hide();
        m_preview = nullptr;
    }
    bool fileShown() const { return m_preview && m_tabs->currentWidget() == m_preview; }
    QTabWidget *tabs() const { return m_tabs; }

    // Only what changed is rebuilt: this arrives at nearly every step, under someone who is reading.
    void show(const QJsonObject &side) {
        const bool wasEmpty = !hasSide();
        const QJsonArray changes = side.value("changes").toArray(), media = side.value("media").toArray(),
                         activity = side.value("activity").toArray();
        if (changes != m_changesData) {
            m_changesData = changes;
            const QString selected = m_files->currentItem() ? m_files->currentItem()->toolTip() : QString();
            const int scrolled = m_files->verticalScrollBar()->value();
            m_files->blockSignals(true);
            m_files->clear();
            for (const QJsonValue &v : changes) {
                const QJsonObject file = v.toObject();
                const QString path = file.value("path").toString();
                auto *item = new QListWidgetItem(QStringLiteral("%1   +%2 −%3").arg(path)
                                                     .arg(file.value("ins").toInt()).arg(file.value("del").toInt()), m_files);
                item->setToolTip(path);
                item->setData(Qt::UserRole, file.value("diff").toString());
                if (path == selected) m_files->setCurrentItem(item);
            }
            if (!m_files->currentItem() && m_files->count()) m_files->setCurrentRow(0);
            m_files->verticalScrollBar()->setValue(scrolled);
            m_files->blockSignals(false);
            showDiff();
        }
        if (media != m_mediaData) {
            m_mediaData = media;
            m_media->clear();
            for (const QJsonValue &v : media) {
                const QJsonObject one = v.toObject();
                const QString path = one.value("path").toString();
                auto *item = new QListWidgetItem(one.value("name").toString() + QLatin1Char('\n') + one.value("by").toString(), m_media);
                item->setData(Qt::UserRole, path);
                item->setToolTip(path);
                QImageReader reader(path);
                if (const QSize size = reader.size(); size.isValid()) {
                    reader.setScaledSize(size.scaled(m_media->iconSize() * 2, Qt::KeepAspectRatio));
                    item->setIcon(QIcon(QPixmap::fromImage(reader.read())));
                }
            }
        }
        if (activity != m_activityData) {
            // What is only new is added at the end, so a selection stays.
            bool grew = activity.size() >= m_activityData.size();
            for (qsizetype i = 0; grew && i < m_activityData.size(); ++i) grew = activity[i] == m_activityData[i];
            const qsizetype from = grew ? m_activityData.size() : 0;
            m_activityData = activity;
            QScrollBar *bar = m_activity->verticalScrollBar();
            const int scrolled = bar->value();
            const bool following = scrolled >= bar->maximum();
            if (!grew) m_activity->clear();
            for (qsizetype i = from; i < activity.size(); ++i) m_activity->append(activity[i].toString().simplified());
            bar->setValue(following ? bar->maximum() : scrolled);
        }

        const int counts[] = {m_files->count(), m_media->count(), int(m_activityData.size())};
        const char *names[] = {"Changes", "Media", "Trace"};
        const int tab[] = {0, 1, 3};
        for (int i = 0; i < 3; ++i)
            // No "(0)": six tabs have little room as it is.
            m_tabs->setTabText(tab[i], counts[i] ? QStringLiteral("%1 (%2)").arg(QLatin1String(names[i])).arg(counts[i])
                                                 : QString::fromLatin1(names[i]));
        // The first thing there is to see comes up by itself.
        // Not from under someone reading a file or the conversation.
        const bool reading = m_tabs->currentWidget() == m_talk || shellShown() || (m_preview && m_tabs->currentWidget() == m_preview);
        for (int i = 0; wasEmpty && !reading && i < 3; ++i) {
            if (counts[i]) { m_tabs->setCurrentIndex(tab[i]); break; }
        }
    }

    void showDiff() {
        const QListWidgetItem *item = m_files->currentItem();
        const QString html = item ? m_render(item->data(Qt::UserRole).toString()) : QString();
        if (html == m_shown) return; // setting it again would jump to the top
        m_shown = html;
        m_diff->setHtml(html);
    }

private:
    bool hasSide() const { return m_files->count() + m_media->count() + m_activityData.size() > 0; }

    ChatActivity *m_talk = nullptr; // what was asked and answered
    MakeShell m_makeShell;
    QWidget *m_shellHost = nullptr;
    QWidget *m_shell = nullptr;
    DiffHtml m_render;
    QJsonArray m_changesData, m_mediaData, m_activityData;
    QString m_shown;
    QWidget *m_preview = nullptr; // the File tab, while it is open
    QTabWidget *m_tabs = nullptr;
    QListWidget *m_files = nullptr, *m_media = nullptr;
    QTextEdit *m_activity = nullptr;
    QTextBrowser *m_diff = nullptr;
};
