#pragma once
#include <QAction>
#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QFileInfo>
#include <QImageReader>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QTimer>
#include <QtMath>
#include <QStyledItemDelegate>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>
#include <QScrollBar>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>
#include <utility>

#include "ChatActivity.h"

// What the session has to browse beside its conversation: the files it changed, the media it shared
// and what its agents did. The program sends it all as one "side" message.
class ChatPane : public QWidget {
    struct LineText;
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
        m_edge = new Edge(this);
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

        // One line per step. A click opens a line in full, as text to select from; a second closes it.
        // Drag, Shift+click or Cmd+click select whole lines; Cmd+C or the menu copies.
        m_activity = new QListWidget();
        m_activity->setObjectName(QStringLiteral("paneTrace"));
        m_activity->setTextElideMode(Qt::ElideRight);
        m_activity->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_activity->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_activity->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_activity->setResizeMode(QListView::Adjust); // an open line wraps to the pane's width
        m_lines = new LineText(m_activity);
        m_lines->close = [this] { expand(nullptr); };
        m_activity->setItemDelegate(m_lines);
        QObject::connect(m_activity, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            if (!(QGuiApplication::keyboardModifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) expand(item);
        });
        m_activity->setContextMenuPolicy(Qt::ActionsContextMenu);
        auto *copyAction = new QAction(QStringLiteral("Copy"), m_activity);
        QObject::connect(copyAction, &QAction::triggered, this, [this] { copyTrace(); });
        m_activity->addAction(copyAction);

        m_tabs->addTab(changes, QStringLiteral("Changes"));
        m_tabs->addTab(m_media, QStringLiteral("Media"));
        m_tabs->addTab(m_talk, QStringLiteral("Activity"));
        m_tabs->addTab(m_activity, QStringLiteral("Trace"));
        QObject::connect(m_tabs, &QTabWidget::currentChanged, this, [this] { startTerminal(); });
    }

    QListWidget *trace() const { return m_activity; }
    void expand(QListWidgetItem *item) { // one line open at a time; null closes it
        if (QListWidgetItem *open = m_activity->itemFromIndex(m_lines->open)) {
            m_lines->open = QPersistentModelIndex();
            m_activity->closePersistentEditor(open);
        }
        if (item) {
            m_lines->open = m_activity->indexFromItem(item);
            m_activity->openPersistentEditor(item);
        }
        m_activity->doItemsLayout();
    }
    void selectTrace() { m_activity->selectAll(); }
    void copyTrace() const { // the selected lines, whole even where the list cuts them short
        QStringList lines;
        for (int i = 0; i < m_activity->count(); ++i)
            if (m_activity->item(i)->isSelected()) lines << m_activity->item(i)->toolTip();
        if (!lines.isEmpty()) QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    }

    // The pane's left edge can be dragged: `resize` gets the width asked for, `done` says the drag ended.
    std::function<void(int width)> resize;
    std::function<void()> done;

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
            for (qsizetype i = from; i < activity.size(); ++i) {
                auto *item = new QListWidgetItem(activity[i].toString().simplified(), m_activity);
                item->setToolTip(activity[i].toString());
            }
            if (following) m_activity->scrollToBottom();
            else bar->setValue(scrolled);
        }

        const int counts[] = {m_files->count(), m_media->count(), int(m_activity->count())};
        const int tab[] = {0, 1, 3}; // Changes, Media, Trace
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

protected:
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        m_edge->setGeometry(0, 0, 6, height());
        m_edge->raise();
    }

private:
    // An open line: all of it, wrapped, as read-only text in the list.
    struct LineText : QStyledItemDelegate {
        using QStyledItemDelegate::QStyledItemDelegate;
        QPersistentModelIndex open;
        std::function<void()> close;

        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            QSize size = QStyledItemDelegate::sizeHint(option, index);
            const auto *list = qobject_cast<const QListWidget *>(parent());
            if (index != open || !list) return size;
            QTextDocument text;
            text.setDefaultFont(option.font);
            QTextOption wrap;
            wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            text.setDefaultTextOption(wrap);
            text.setPlainText(index.data(Qt::ToolTipRole).toString());
            text.setTextWidth(list->viewport()->width() - 14); // the editor's padding
            size.setWidth(list->viewport()->width());
            size.setHeight(qMax(size.height(), qCeil(text.size().height()) + 6));
            return size;
        }
        QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override {
            auto *text = new QPlainTextEdit(parent);
            text->setReadOnly(true);
            text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            text->setFrameShape(QFrame::NoFrame);
            text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            text->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            text->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(text, &QWidget::customContextMenuRequested, text, [text](const QPoint &at) {
                QMenu menu(text);
                menu.addAction(QStringLiteral("Copy"), text, [text] { // the selection, or else the line
                    if (text->textCursor().hasSelection()) text->copy();
                    else QGuiApplication::clipboard()->setText(text->toPlainText());
                });
                menu.exec(text->viewport()->mapToGlobal(at));
            });
            text->viewport()->installEventFilter(const_cast<LineText *>(this));
            return text;
        }
        bool eventFilter(QObject *watched, QEvent *event) override {
            // A click that selected nothing closes the line again.
            if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
                auto *text = qobject_cast<QPlainTextEdit *>(watched->parent());
                if (text && !text->textCursor().hasSelection() && close)
                    QTimer::singleShot(0, this, close); // not from inside the editor's own event
                if (text) return false;
            }
            return QStyledItemDelegate::eventFilter(watched, event);
        }
        void setEditorData(QWidget *editor, const QModelIndex &index) const override {
            auto *text = static_cast<QPlainTextEdit *>(editor);
            const QString line = index.data(Qt::ToolTipRole).toString();
            if (text->toPlainText() != line) text->setPlainText(line);
        }
        void setModelData(QWidget *, QAbstractItemModel *, const QModelIndex &) const override {}
        void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option, const QModelIndex &) const override {
            const auto *list = qobject_cast<const QListWidget *>(parent());
            QRect rect = option.rect;
            // A row can be laid out wider than the list, and the text would then not wrap.
            if (list) rect.setWidth(qMin(rect.width(), list->viewport()->width() - rect.x()));
            editor->setGeometry(rect);
        }
    };

    struct Edge : QWidget {
        explicit Edge(ChatPane *p) : QWidget(p), pane(p) { setCursor(Qt::SplitHCursor); }
        void mouseMoveEvent(QMouseEvent *e) override {
            if (!(e->buttons() & Qt::LeftButton) || !pane->resize) return;
            const int right = pane->mapToGlobal(QPoint(pane->width(), 0)).x();
            pane->resize(right - qRound(e->globalPosition().x()));
        }
        void mousePressEvent(QMouseEvent *) override {} // or the drag would not be ours
        void mouseReleaseEvent(QMouseEvent *) override { if (pane->done) pane->done(); }
        ChatPane *pane;
    };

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
    QListWidget *m_activity = nullptr;
    LineText *m_lines = nullptr;
    QWidget *m_edge = nullptr;
    QTextBrowser *m_diff = nullptr;
};
