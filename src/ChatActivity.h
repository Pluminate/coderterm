#pragma once
#include <QFrame>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextDocument>
#include <QVBoxLayout>
#include <functional>

// The conversation at a glance: each thing you asked with the start of what came back. "More" shows
// both in full; a click on an entry goes to it in the transcript.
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
                card->clicked = [this, i] { if (chosen) chosen(i); };
                m_layout->insertWidget(m_layout->count() - 1, card);
                m_cards << card;
            }
            m_cards[i]->show(turns[i]);
        }
    }

private:
    class Card : public QFrame {
    public:
        std::function<void()> clicked;

        explicit Card(QWidget *parent) : QFrame(parent) {
            setObjectName(QStringLiteral("turn"));
            setCursor(Qt::PointingHandCursor);
            auto *layout = new QVBoxLayout(this);
            layout->setContentsMargins(10, 8, 10, 8);
            layout->setSpacing(4);
            m_message = label("turnMessage", layout);
            m_reply = label("turnReply", layout);
            m_more = new QPushButton(this);
            m_more->setObjectName(QStringLiteral("turnMore"));
            m_more->setCursor(Qt::PointingHandCursor);
            m_more->setFocusPolicy(Qt::NoFocus);
            layout->addWidget(m_more, 0, Qt::AlignLeft);
            connect(m_more, &QPushButton::clicked, this, [this] {
                m_open = !m_open;
                refresh();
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
        void mouseReleaseEvent(QMouseEvent *e) override {
            if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && clicked) clicked();
        }

    private:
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
            const bool cut = shortMessage != message || shortReply != whole;
            if (!cut) m_open = false;
            QString reply = m_open ? whole : shortReply;
            if (m_turn.working) reply = reply.isEmpty() ? QStringLiteral("Working…") : reply + QStringLiteral("\nWorking…");
            m_message->setText(breakable(m_open ? message : shortMessage));
            m_reply->setText(breakable(reply));
            m_reply->setVisible(!reply.isEmpty());
            m_more->setText(m_open ? QStringLiteral("Less") : QStringLiteral("More"));
            m_more->setVisible(cut);
        }

        Turn m_turn;
        bool m_shown = false, m_open = false;
        QLabel *m_message = nullptr, *m_reply = nullptr;
        QPushButton *m_more = nullptr;
    };

    QVBoxLayout *m_layout = nullptr;
    QList<Card *> m_cards;
    bool m_following = true;
};
