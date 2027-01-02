#pragma once
#include <QApplication>
#include <QFontInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <algorithm>
#include <QAction>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QFileInfo>
#include <QImageReader>
#include <QMenu>
#include <QStandardPaths>
#include <QToolTip>
#include <QFile>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QTimer>
#include <QtMath>
#include <QStyledItemDelegate>
#include "DiffCounts.h"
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
#include "ChatLayoutOptions.h"

// The pictures and films of a session, in as many columns as the pane has room for.
class MediaGrid : public QListWidget {
public:
    MediaGrid() {
        setViewMode(IconMode);
        setMovement(Static);
        setResizeMode(Adjust);
        setUniformItemSizes(true);
        setTextElideMode(Qt::ElideMiddle);
        setVerticalScrollMode(ScrollPerPixel);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setItemDelegate(new Marks(this));
        saveTo = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    }

    QString saveTo; // where the download button puts its copy

    void add(const QString &path, const QString &name, const QString &by) {
        auto *item = new QListWidgetItem(QIcon(tile(path)), name, this);
        item->setData(Qt::UserRole, path);
        item->setData(Qt::UserRole + 1, by);
        item->setToolTip((by == QLatin1String("you") ? QStringLiteral("You sent") : QStringLiteral("From %1").arg(by))
                         + QLatin1Char('\n') + path);
    }

    // The download button, in the corner of an item's picture.
    QRect downloadButton(const QListWidgetItem *item) const {
        const QRect cell = visualItemRect(item);
        const int left = cell.x() + (cell.width() - iconSize().width()) / 2;
        return QRect(left + iconSize().width() - 30, cell.y() + iconSize().height() - 26, 24, 24);
    }

    // A copy under the same name, never over a file that is there already.
    QString download(const QString &path) const {
        const QFileInfo from(path);
        const QDir folder(saveTo);
        QString to = folder.filePath(from.fileName());
        for (int n = 2; QFileInfo::exists(to); ++n)
            to = folder.filePath(QStringLiteral("%1 (%2).%3").arg(from.completeBaseName()).arg(n).arg(from.suffix()));
        return QFile::copy(path, to) ? to : QString();
    }

    // One size for every tile.
    static QPixmap tile(const QString &path) {
        QPixmap canvas(400, 300);
        canvas.fill(QColor(127, 127, 127, 30));
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::Antialiasing);
        QImageReader reader(path);
        reader.setAutoTransform(true);
        if (const QSize size = reader.size(); size.isValid()) {
            reader.setScaledSize(size.width() > 400 || size.height() > 300 ? size.scaled(400, 300, Qt::KeepAspectRatio) : size);
            const QImage image = reader.read();
            painter.drawImage((400 - image.width()) / 2, (300 - image.height()) / 2, image);
        } else { // a film, or a picture that cannot be read
            QFont font = painter.font();
            font.setPixelSize(48);
            painter.setFont(font);
            painter.setPen(QColor(127, 127, 127));
            painter.drawText(canvas.rect(), Qt::AlignCenter, QFileInfo(path).suffix().toUpper());
        }
        return canvas;
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        // A scroll bar's width is left free, so that its coming and going does not reflow the tiles.
        const int room = width() - 2 * frameWidth() - style()->pixelMetric(QStyle::PM_ScrollBarExtent) - 2;
        const int cell = room / std::max(1, room / 150);
        setIconSize(QSize(cell - 12, (cell - 12) * 3 / 4));
        setGridSize(QSize(cell, iconSize().height() + fontMetrics().height() + 18));
        QListWidget::resizeEvent(event);
    }
    // A press on the download button is not one on the picture, which would open it.
    void mousePressEvent(QMouseEvent *e) override {
        if (!onButton(e->position().toPoint())) QListWidget::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        const QListWidgetItem *item = onButton(e->position().toPoint());
        if (!item || e->button() != Qt::LeftButton) return QListWidget::mouseReleaseEvent(e);
        const QString to = download(item->data(Qt::UserRole).toString());
        QToolTip::showText(e->globalPosition().toPoint(),
                           to.isEmpty() ? QStringLiteral("Could not save it") : QStringLiteral("Saved to %1").arg(to), this);
    }

private:
    const QListWidgetItem *onButton(const QPoint &at) const {
        const QListWidgetItem *item = itemAt(at);
        return item && downloadButton(item).contains(at) ? item : nullptr;
    }

    // Which way each went, and the button. Drawn over the picture, so they stay small however large it is.
    struct Marks : QStyledItemDelegate {
        explicit Marks(MediaGrid *grid) : QStyledItemDelegate(grid), grid(grid) {}
        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            QStyledItemDelegate::paint(painter, option, index);
            const QString by = index.data(Qt::UserRole + 1).toString();
            const bool sent = by == QLatin1String("you");
            const QRect button = grid->downloadButton(grid->itemFromIndex(index));
            // Which way it went, as an arrow alone: up and blue from you, down and green to you.
            const QRect way(button.right() + 6 - grid->iconSize().width() + 6, button.bottom() + 4 - grid->iconSize().height() + 6, 18, 18);
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(sent ? QColor(37, 99, 235) : QColor(21, 128, 61));
            painter->drawEllipse(way);
            painter->setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF at = QRectF(way).center();
            const qreal tip = sent ? -4.5 : 4.5;
            painter->drawLine(at + QPointF(0, -tip), at + QPointF(0, tip));
            painter->drawPolyline(QPolygonF{at + QPointF(-3.5, tip * 0.25), at + QPointF(0, tip), at + QPointF(3.5, tip * 0.25)});
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(0, 0, 0, 170));
            painter->drawEllipse(button);
            painter->setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF c = QRectF(button).center();
            painter->drawLine(c + QPointF(0, -6), c + QPointF(0, 2));
            painter->drawPolyline(QPolygonF{c + QPointF(-3.5, -1.5), c + QPointF(0, 2), c + QPointF(3.5, -1.5)});
            painter->drawLine(c + QPointF(-5, 6), c + QPointF(5, 6));
            painter->restore();
        }
        MediaGrid *grid;
    };
};

// What the session has to browse beside its conversation: the files it changed, the media it shared
// and what its agents did. The program sends it all as one "side" message.
class ChatPane : public QWidget {
    struct LineText;
public:
    using DiffHtml = std::function<QString(const QString &)>;

    ChatPane(DiffHtml render, QWidget *parent = nullptr, ChatLayoutOptions options = {})
        : QWidget(parent), m_render(std::move(render)), m_options(options) {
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
        m_files->setItemDelegate(new FileRow(m_files));
        m_files->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // a long path loses its middle instead
        m_diff = new QTextBrowser(changes);
        m_diff->setObjectName(QStringLiteral("diff"));
        m_diff->setLineWrapMode(QTextEdit::NoWrap);
        changes->setStretchFactor(1, 3);
        QObject::connect(m_files, &QListWidget::currentItemChanged, this, [this] { showDiff(); });
        QObject::connect(m_files, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            if (!item || m_options.allowFilePreviewTab || !openFile) return;
            const QString path = item->toolTip();
            if (!path.isEmpty()) openFile(path);
        });
        // A file's path is copied from its row: right-click, or Cmd+C (Ctrl+C).
        m_files->setContextMenuPolicy(Qt::ActionsContextMenu);
        auto *copyPath = new QAction(QStringLiteral("Copy"), m_files);
        QObject::connect(copyPath, &QAction::triggered, this, [this] { copyFile(m_files); });
        m_files->addAction(copyPath);

        m_media = new MediaGrid();
        m_media->setObjectName(QStringLiteral("paneMedia"));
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
            if (QGuiApplication::keyboardModifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) return;
            if (!m_options.allowFilePreviewTab && openFile) {
                if (const QString path = stepFilePath(item); !path.isEmpty()) {
                    openFile(path);
                    return;
                }
            }
            expand(item);
        });
        m_activity->setContextMenuPolicy(Qt::ActionsContextMenu);
        auto *openAction = new QAction(QStringLiteral("Open"), m_activity);
        QObject::connect(openAction, &QAction::triggered, this, [this] { openStep(m_activity->currentItem()); });
        m_activity->addAction(openAction);
        m_lines->openStep = [this] { openStep(m_activity->itemFromIndex(m_lines->open)); };
        auto *copyAction = new QAction(QStringLiteral("Copy"), m_activity);
        QObject::connect(copyAction, &QAction::triggered, this, [this] { copyTrace(); });
        m_activity->addAction(copyAction);

        m_tabs->addTab(changes, QStringLiteral("Changes"));
        m_tabs->addTab(m_media, QStringLiteral("Media"));
        m_tabs->addTab(m_talk, QStringLiteral("Activity"));
        // The list, under a line that says how many steps and in which order.
        m_tracePage = new QWidget();
        auto *traceLayout = new QVBoxLayout(m_tracePage);
        traceLayout->setContentsMargins(0, 2, 0, 0);
        traceLayout->setSpacing(2);
        auto *bar = new QHBoxLayout();
        bar->setContentsMargins(8, 0, 2, 0);
        m_traceCount = new QLabel(m_tracePage);
        m_traceCount->setObjectName(QStringLiteral("traceCount"));
        m_traceOrder = new QToolButton(m_tracePage);
        m_traceOrder->setObjectName(QStringLiteral("traceOrder"));
        m_traceOrder->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_traceOrder->setIconSize(QSize(12, 12));
        m_traceOrder->setCursor(Qt::PointingHandCursor);
        m_traceOrder->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(m_traceCount, 1);
        bar->addWidget(m_traceOrder);
        traceLayout->addLayout(bar);
        traceLayout->addWidget(m_activity, 1);
        QObject::connect(m_traceOrder, &QToolButton::clicked, this, [this] { setNewestFirst(!newestFirst()); });
        showOrder();
        m_tabs->addTab(m_tracePage, QStringLiteral("Trace"));
        QObject::connect(m_tabs, &QTabWidget::currentChanged, this, [this] { startTerminal(); });
    }

    const ChatLayoutOptions &layoutOptions() const { return m_options; }
    void setLayoutOptions(const ChatLayoutOptions &options) {
        if (m_options == options) return;
        m_options = options;
        syncTerminalTab();
        if (!m_options.allowFilePreviewTab && m_preview) closeFile();
    }

    QListWidget *files() const { return m_files; }
    QListWidget *trace() const { return m_activity; }
    static bool &newestFirst() { // one choice for every chat while CoderTerm runs
        static bool newest = true;
        return newest;
    }
    static QIcon orderArrowIcon(bool down) {
        const QByteArray svg = down
            ? QByteArrayLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='#8b919c' stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'><path d='M8 3.5V12.5M4 8.5L8 12.5L12 8.5'/></svg>")
            : QByteArrayLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='#8b919c' stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'><path d='M8 12.5V3.5M4 7.5L8 3.5L12 7.5'/></svg>");
        QSvgRenderer renderer(svg);
        QPixmap pixmap(36, 36);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        renderer.render(&painter);
        return QIcon(pixmap);
    }
    void showOrder() {
        m_traceOrder->setIcon(orderArrowIcon(newestFirst()));
        m_traceOrder->setText(newestFirst() ? QStringLiteral("Newest first") : QStringLiteral("Oldest first"));
        m_traceOrder->setToolTip(newestFirst() ? QStringLiteral("Show the oldest first") : QStringLiteral("Show the newest first"));
        const qsizetype n = m_activity->count();
        m_traceCount->setText(n == 1 ? QStringLiteral("1 step") : QStringLiteral("%1 steps").arg(n));
    }
    void setNewestFirst(bool newest) {
        expand(nullptr);
        newestFirst() = newest;
        QList<QListWidgetItem *> items;
        while (m_activity->count()) items.prepend(m_activity->takeItem(m_activity->count() - 1));
        std::reverse(items.begin(), items.end());
        for (QListWidgetItem *item : std::as_const(items)) m_activity->addItem(item);
        m_activity->scrollToTop();
        if (!newest) m_activity->scrollToBottom();
        showOrder();
    }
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
    std::function<void(const QString &)> openFile; // a file a step or changed-file row names
    static QString stepFilePath(const QListWidgetItem *item) {
        if (!item) return {};
        const QString line = item->toolTip();
        for (const char *verb : {"Read ", "Edit ", "Write "}) {
            if (!line.startsWith(QLatin1String(verb))) continue;
            QString path = line.mid(int(qstrlen(verb))).trimmed();
            if (path.startsWith(QStringLiteral("~/"))) path.replace(0, 1, QDir::homePath());
            return path;
        }
        return {};
    }
    // "Open" on a step: the file it worked on, or else the whole of its line.
    void openStep(QListWidgetItem *item) {
        if (!item) return;
        if (openFile) {
            if (const QString path = stepFilePath(item); !path.isEmpty()) return openFile(path);
        }
        if (m_activity->indexFromItem(item) != m_lines->open) expand(item);
    }
    // Copies the path of the changed file picked, when `focus` is that list.
    bool copyFile(const QWidget *focus) const {
        if (focus != m_files) return false;
        if (const QListWidgetItem *item = m_files->currentItem()) QGuiApplication::clipboard()->setText(item->toolTip());
        return true;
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
    bool hasContent() const {
        if (!m_options.showRightPane) return false;
        const bool hasPreview = m_options.allowFilePreviewTab && m_preview && m_tabs->indexOf(m_preview) >= 0;
        const bool hasShell = m_options.allowTerminalTab && m_shellHost && m_tabs->indexOf(m_shellHost) >= 0;
        return hasPreview || hasShell || hasSide() || m_talk->count() > 0;
    }

    // A shell of the reader's own, in a tab that starts it when first looked at.
    using MakeShell = std::function<QWidget *(QWidget *parent)>;
    void setShell(MakeShell make) {
        m_makeShell = std::move(make);
        syncTerminalTab();
    }
    QWidget *shell() const { return m_shell; }
    bool shellShown() const {
        return m_options.allowTerminalTab && m_shellHost && m_tabs->indexOf(m_shellHost) >= 0
               && m_tabs->currentWidget() == m_shellHost;
    }
    void startTerminal(bool focus = true) {
        if (!m_options.allowTerminalTab || !m_makeShell || !shellShown() || isHidden()) return;
        if (!m_shell && (m_shell = m_makeShell(m_shellHost))) {
            m_shellHost->layout()->addWidget(m_shell);
            // "exit" ends it; the next visit starts another.
            QObject::connect(m_shell, &QObject::destroyed, this, [this] { m_shell = nullptr; });
        }
        if (focus && m_shell) m_shell->setFocus();
    }
    ChatActivity *conversation() const { return m_talk; }

    // A file looked at from the conversation gets a tab of its own, after the three the session fills.
    void showFile(QWidget *preview) {
        if (!m_options.allowFilePreviewTab || !preview) return;
        if (m_tabs->indexOf(preview) < 0) m_tabs->addTab(preview, QStringLiteral("File"));
        m_preview = preview;
        m_tabs->setCurrentWidget(preview);
    }
    void closeFile() {
        if (m_preview) {
            if (const int idx = m_tabs->indexOf(m_preview); idx >= 0) m_tabs->removeTab(idx);
            m_preview->hide();
        }
        m_preview = nullptr;
    }
    bool fileShown() const {
        return m_options.allowFilePreviewTab && m_preview && m_tabs->indexOf(m_preview) >= 0
               && m_tabs->currentWidget() == m_preview;
    }
    QTabWidget *tabs() const { return m_tabs; }
    // Just wide enough for every enabled tab's name.
    int tabsWidth() const {
        if (!m_options.showRightPane || m_tabs->count() == 0) return 0;
        const QMargins around = layout()->contentsMargins();
        return m_tabs->tabBar()->sizeHint().width() + around.left() + around.right() + 2;
    }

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
                item->setData(FileRow::Added, file.value("ins").toInt());
                item->setData(FileRow::Removed, file.value("del").toInt());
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
                const QString by = one.value("by").toString();
                m_media->add(path, one.value("name").toString(), by);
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
            // At the end the new steps arrive at, the list keeps up with them.
            const bool following = newestFirst() ? scrolled <= bar->minimum() : scrolled >= bar->maximum();
            if (!grew) m_activity->clear();
            for (qsizetype i = from; i < activity.size(); ++i) {
                auto *item = new QListWidgetItem(activity[i].toString().simplified());
                item->setToolTip(activity[i].toString());
                m_activity->insertItem(newestFirst() ? 0 : m_activity->count(), item);
            }
            if (!following) bar->setValue(newestFirst() && grew ? scrolled + int(activity.size() - from) : scrolled);
            else if (newestFirst()) m_activity->scrollToTop();
            else m_activity->scrollToBottom();
            showOrder();
        }

        const int counts[] = {m_files->count(), m_media->count(), int(m_activity->count())};
        const int tab[] = {0, 1, 3}; // Changes, Media, Trace
        // Not from under someone reading a file or the conversation.
        const bool reading = m_tabs->currentWidget() == m_talk || shellShown() || fileShown();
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
    // A changed file: its path, then its counts in their colours.
    struct FileRow : QStyledItemDelegate {
        using QStyledItemDelegate::QStyledItemDelegate;
        enum { Added = Qt::UserRole + 1, Removed };
        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            return {0, QStyledItemDelegate::sizeHint(option, index).height()}; // as wide as the list
        }
        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            QStyleOptionViewItem row = option;
            initStyleOption(&row, index);
            const QString path = index.data(Qt::ToolTipRole).toString();
            row.text.clear();
            QStyle *style = row.widget ? row.widget->style() : QApplication::style();
            style->drawControl(QStyle::CE_ItemViewItem, &row, painter, row.widget);
            painter->save();
            painter->setFont(row.font);
            const bool picked = row.state & QStyle::State_Selected;
            DiffCounts::paint(*painter, row.rect.adjusted(6, 0, -6, 0), path, index.data(Added).toInt(), index.data(Removed).toInt(),
                              row.palette.color(picked ? QPalette::HighlightedText : QPalette::Text));
            painter->restore();
        }
    };

    // An open line: all of it, wrapped, as read-only text in the list.
    struct LineText : QStyledItemDelegate {
        using QStyledItemDelegate::QStyledItemDelegate;
        QPersistentModelIndex open;
        std::function<void()> close, openStep;

        // A step: what was done as a coloured tag, then what it was done to.
        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            QStyleOptionViewItem row = option;
            initStyleOption(&row, index);
            row.text.clear();
            const QWidget *widget = row.widget;
            (widget ? widget->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &row, painter, widget);
            if (index == open) return; // the editor is over it
            static const struct { const char *verb, *tag, *color; } kinds[] = {
                {"Search the web for", "Web", "#2dd4bf"}, {"Run", "Run", "#f59e0b"},    {"Edit", "Edit", "#22c55e"},
                {"Write", "Write", "#22c55e"},           {"Read", "Read", "#3b82f6"},  {"Search", "Find", "#a78bfa"},
                {"List", "List", "#a78bfa"},             {"Fetch", "Fetch", "#2dd4bf"}};
            QString line = index.data().toString(), tag;
            QColor color;
            for (const auto &kind : kinds) {
                const QString verb = QLatin1String(kind.verb) + QLatin1Char(' ');
                if (!line.startsWith(verb)) continue;
                line.remove(0, verb.size());
                tag = QLatin1String(kind.tag);
                color = QColor(QLatin1String(kind.color));
                break;
            }
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            const QColor text = option.palette.color(QPalette::Text);
            QColor faint = text;
            faint.setAlpha(22);
            painter->fillRect(QRect(option.rect.left() + 8, option.rect.bottom(), option.rect.width() - 16, 1), faint);
            QRect area = option.rect.adjusted(8, 0, -8, 0);
            QFont small = QApplication::font();
            small.setPixelSize(qMax(9, QFontInfo(option.font).pixelSize() - 1));
            small.setWeight(QFont::DemiBold);
            const int tagWidth = QFontMetrics(small).horizontalAdvance(QStringLiteral("Write")) + 14;
            if (!tag.isEmpty()) {
                const QRect pill(area.left(), area.center().y() - 8, tagWidth, 18);
                QColor back = color;
                back.setAlpha(38);
                painter->setPen(Qt::NoPen);
                painter->setBrush(back);
                painter->drawRoundedRect(pill, 5, 5);
                painter->setFont(small);
                painter->setPen(color.darker(text.lightness() > 128 ? 100 : 135));
                painter->drawText(pill, Qt::AlignCenter, tag);
            }
            area.setLeft(area.left() + tagWidth + 8);
            QColor ink = text;
            if (tag.isEmpty()) ink.setAlpha(150); // a note on the run, not a step of it
            painter->setFont(option.font);
            painter->setPen(ink);
            // A path says most at its end, a command at its start.
            const bool path = tag == QLatin1String("Read") || tag == QLatin1String("Edit") || tag == QLatin1String("Write");
            painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                              QFontMetrics(option.font).elidedText(line, path ? Qt::ElideLeft : Qt::ElideRight, area.width()));
            painter->restore();
        }
        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            QSize size = QStyledItemDelegate::sizeHint(option, index);
            size.setHeight(qMax(30, QFontMetrics(option.font).height() + 14));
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
            QObject::connect(text, &QWidget::customContextMenuRequested, text, [this, text](const QPoint &at) {
                QMenu menu(text);
                menu.addAction(QStringLiteral("Open"), text, [this] {
                    if (openStep) openStep();
                });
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

    void syncTerminalTab() {
        if (m_options.allowTerminalTab && m_makeShell) {
            if (!m_shellHost) {
                m_shellHost = new QWidget(this);
                m_shellHost->setObjectName(QStringLiteral("paneTerminal"));
                (new QVBoxLayout(m_shellHost))->setContentsMargins(0, 4, 0, 0);
            }
            if (m_tabs->indexOf(m_shellHost) < 0) {
                const int afterTrace = m_tabs->indexOf(m_tracePage);
                m_tabs->insertTab(afterTrace >= 0 ? afterTrace + 1 : m_tabs->count(), m_shellHost, QStringLiteral("Terminal"));
            }
        } else if (m_shellHost) {
            if (const int idx = m_tabs->indexOf(m_shellHost); idx >= 0) m_tabs->removeTab(idx);
            m_shellHost->hide();
        }
    }

    bool hasSide() const { return m_files->count() + m_media->count() + m_activityData.size() > 0; }

    ChatLayoutOptions m_options;
    ChatActivity *m_talk = nullptr; // what was asked and answered
    MakeShell m_makeShell;
    QWidget *m_shellHost = nullptr;
    QWidget *m_shell = nullptr;
    DiffHtml m_render;
    QJsonArray m_changesData, m_mediaData, m_activityData;
    QString m_shown;
    QWidget *m_preview = nullptr; // the File tab, while it is open
    QTabWidget *m_tabs = nullptr;
    QListWidget *m_files = nullptr;
    MediaGrid *m_media = nullptr;
    QListWidget *m_activity = nullptr;
    LineText *m_lines = nullptr;
    QWidget *m_tracePage = nullptr;
    QLabel *m_traceCount = nullptr;
    QToolButton *m_traceOrder = nullptr;
    QWidget *m_edge = nullptr;
    QTextBrowser *m_diff = nullptr;
};
