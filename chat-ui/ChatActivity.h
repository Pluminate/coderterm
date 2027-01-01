#pragma once
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFrame>
#include <QMenu>
#include <QHBoxLayout>
#include <QPainter>
#include <QSvgRenderer>
#include <QToolButton>
#include <QLabel>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextDocument>
#include <QVBoxLayout>
#include <functional>

// The conversation at a glance: each thing you asked with the start of what came back. A click on an
// entry shows both in full, or folds them again; its arrow goes to it in the transcript.
class ChatActivity : public QScrollArea {
public:
    struct Turn {
        QString message;
        QString answer; // the reply's last block of text, after its tool calls: usually the conclusion
        QString reply;  // all of it
        bool working = false;
    };
    std::function<void(int)> chosen;

    explicit ChatActivity(QWidget *parent = nullptr) : QScrollArea(parent) {
        setObjectName(QStringLiteral("paneActivity"));
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *body = new QWidget(this);
        body->setObjectName(QStringLiteral("turns"));
        m_layout = new QVBoxLayout(body);
        m_layout->setContentsMargins(0, 6, 0, 6);
        m_layout->setSpacing(6);
        m_layout->addStretch(1);
        setWidget(body);
        connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int max) {
            if (m_following) verticalScrollBar()->setValue(max);
        });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
                [this](int value) { m_following = value >= verticalScrollBar()->maximum(); });
    }

    int count() const { return int(m_cards.size()); }

    void show(const QList<Turn> &turns) {
        while (m_cards.size() > turns.size()) delete m_cards.takeLast();
        for (int i = 0; i < turns.size(); ++i) {
            if (i == m_cards.size()) {
                auto *card = new Card(widget());
                card->open = [this, i] { if (chosen) chosen(i); };
                m_layout->insertWidget(m_layout->count() - 1, card);
                m_cards << card;
            }
            m_cards[i]->show(turns[i]);
        }
    }

private:
    class Card : public QFrame {
    public:
        std::function<void()> open;
        QMenu *menu() {
            auto *menu = new QMenu(this);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            menu->addAction(QStringLiteral("Open"), this, [this] {
                if (open) open();
            });
            menu->addAction(QStringLiteral("Copy"), this, [this] { // what was asked and all that came back
                QApplication::clipboard()->setText(QStringLiteral("%1\n\n%2").arg(m_turn.message.trimmed(), m_turn.reply.trimmed()).trimmed());
            });
            return menu;
        }

        explicit Card(QWidget *parent) : QFrame(parent) {
            setObjectName(QStringLiteral("turn"));
            setCursor(Qt::PointingHandCursor);
            auto *row = new QHBoxLayout(this);
            row->setContentsMargins(10, 8, 6, 8);
            row->setSpacing(6);
            auto *layout = new QVBoxLayout();
            layout->setSpacing(4);
            row->addLayout(layout, 1);
            m_message = label("turnMessage", layout);
            m_reply = label("turnReply", layout);
            layout->addStretch(1);
            // At the side: the chevron at the top, the way to the message halfway down.
            auto *side = new QVBoxLayout();
            side->setSpacing(0);
            row->addLayout(side);
            m_chevron = button("turnChevron", side);
            side->addStretch(1);
            auto *go = button("turnOpen", side);
            go->setIcon(icon("<path d='M3 8h9M8.5 4.5L12 8l-3.5 3.5'/>"));
            go->setToolTip(QStringLiteral("Show in the conversation"));
            side->addStretch(1);
            side->addSpacing(m_chevron->sizeHint().height()); // so that the arrow is in the middle of the card
            connect(m_chevron, &QToolButton::clicked, this, [this] { toggle(); });
            connect(go, &QToolButton::clicked, this, [this] {
                if (open) open();
            });
        }
        void show(const Turn &turn) {
            if (m_shown && turn.message == m_turn.message && turn.reply == m_turn.reply && turn.answer == m_turn.answer
                && turn.working == m_turn.working)
                return;
            if (m_shown && turn.message != m_turn.message) m_open = false; // another conversation's
            m_shown = true;
            m_turn = turn;
            refresh();
        }

    protected:
        void contextMenuEvent(QContextMenuEvent *e) override { menu()->popup(e->globalPos()); }
        void mouseReleaseEvent(QMouseEvent *e) override {
            if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) toggle();
        }

    private:
        void toggle() {
            if (!m_cut) return; // all of it is showing already
            m_open = !m_open;
            refresh();
        }
        // A grey that reads on light and dark alike.
        static QIcon icon(const char *shape) {
            QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='#8b919c' "
                             "stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'>";
            QSvgRenderer renderer(svg + shape + "</svg>");
            QPixmap pixmap(48, 48);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            renderer.render(&painter);
            return QIcon(pixmap);
        }
        QToolButton *button(const char *name, QVBoxLayout *layout) {
            auto *b = new QToolButton(this);
            b->setObjectName(QLatin1String(name));
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            b->setIconSize(QSize(14, 14));
            b->setFixedSize(22, 22);
            layout->addWidget(b);
            return b;
        }
        QLabel *label(const char *name, QVBoxLayout *layout) {
            auto *l = new QLabel(this);
            l->setObjectName(QLatin1String(name));
            l->setTextFormat(Qt::PlainText);
            l->setWordWrap(true);
            l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            layout->addWidget(l);
            return l;
        }
        static QString plain(const QString &markdown) {
            QTextDocument text;
            text.setMarkdown(markdown, QTextDocument::MarkdownNoHTML);
            return text.toPlainText().trimmed();
        }
        // Cut at the end of a sentence when one ends late enough, else between words.
        static QString opening(const QString &text, int most) {
            const QString line = text.simplified();
            if (line.size() <= most) return line;
            const QString head = line.left(most);
            static const QRegularExpression end(QStringLiteral("[.!?](?= )"));
            int cut = 0;
            for (auto it = end.globalMatch(head); it.hasNext();) cut = int(it.next().capturedEnd());
            if (cut >= most / 3) return head.left(cut) + QStringLiteral(" …");
            const int space = int(head.lastIndexOf(QLatin1Char(' ')));
            return head.left(space > most / 2 ? space : most).trimmed() + QStringLiteral("…");
        }
        // A long path has nowhere to wrap; let it break after a slash.
        static QString breakable(QString text) { return text.replace(QLatin1Char('/'), QStringLiteral("/\u200b")); }

        void refresh() {
            const QString message = m_turn.message.trimmed(), whole = plain(m_turn.reply.left(20000));
            QString shortMessage = opening(message, 90), shortReply = opening(plain(m_turn.answer.left(2000)), 140);
            m_cut = shortMessage != message || shortReply != whole;
            if (!m_cut) m_open = false;
            QString reply = m_open ? whole : shortReply;
            if (m_turn.working) reply = reply.isEmpty() ? QStringLiteral("Working…") : reply + QStringLiteral("\nWorking…");
            m_message->setText(breakable(m_open ? message : shortMessage));
            m_reply->setText(breakable(reply));
            m_reply->setVisible(!reply.isEmpty());
            m_chevron->setIcon(icon(m_open ? "<path d='M3.5 10.25L8 5.75l4.5 4.5'/>" : "<path d='M3.5 5.75L8 10.25l4.5-4.5'/>"));
            m_chevron->setToolTip(m_open ? QStringLiteral("Collapse") : QStringLiteral("Expand"));
            m_chevron->setEnabled(m_cut);
            QSizePolicy keep = m_chevron->sizePolicy(); // its place stays when there is nothing to expand
            keep.setRetainSizeWhenHidden(true);
            m_chevron->setSizePolicy(keep);
            m_chevron->setVisible(m_cut);
        }

        Turn m_turn;
        bool m_shown = false, m_open = false, m_cut = false;
        QLabel *m_message = nullptr, *m_reply = nullptr;
        QToolButton *m_chevron = nullptr;
    };

    QVBoxLayout *m_layout = nullptr;
    QList<Card *> m_cards;
    bool m_following = true;
};
