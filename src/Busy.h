// A button that is at work: it keeps its size, turns a spinner where its words were, and takes no clicks.
#pragma once

#include <QAbstractButton>
#include <QPainter>
#include <QTimer>

namespace Busy {

class Spinner : public QWidget {
public:
    Spinner(QWidget *button, const QColor &colour) : QWidget(button), m_colour(colour) {
        setObjectName(QStringLiteral("spinner"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *turn = new QTimer(this);
        connect(turn, &QTimer::timeout, this, [this] {
            setGeometry(parentWidget()->rect());
            m_angle = (m_angle + 12) % 360;
            update();
        });
        turn->start(30);
        setGeometry(button->rect());
        show();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(m_colour, 2, Qt::SolidLine, Qt::RoundCap));
        const qreal side = std::min(14, height() - 8);
        painter.drawArc(QRectF((width() - side) / 2, (height() - side) / 2, side, side), -m_angle * 16, 270 * 16);
    }

private:
    QColor m_colour;
    int m_angle = 0;
};

inline void set(QAbstractButton *button, bool busy, const QColor &colour = QColor(0x3b, 0x82, 0xf6)) {
    auto *spinner = button->findChild<QWidget *>(QStringLiteral("spinner"), Qt::FindDirectChildrenOnly);
    if (busy == bool(spinner)) return;
    if (busy) {
        new Spinner(button, colour);
        button->setStyleSheet(QStringLiteral("color: transparent;")); // the words still give it its width
    } else {
        delete spinner;
        button->setStyleSheet(QString());
    }
}

} // namespace Busy
