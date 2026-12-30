// Check boxes that can be told apart: empty with a border, or filled with a tick. On Windows the dark theme
// painted an unchecked one as a solid block of the accent colour.
#pragma once

#include <QPainter>
#include <QProxyStyle>
#include <QStyleOption>

class CheckStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget = nullptr) const override {
        if (element != PE_IndicatorCheckBox && element != PE_IndicatorItemViewItemCheck)
            return QProxyStyle::drawPrimitive(element, option, painter, widget);
        const bool on = option->state & State_On, partly = option->state & State_NoChange;
        const QColor accent(0x25, 0x63, 0xeb);
        const QRectF box = QRectF(option->rect).adjusted(1.5, 1.5, -1.5, -1.5);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (!(option->state & State_Enabled)) painter->setOpacity(0.45);
        const bool lit = on || partly || (option->state & State_MouseOver);
        painter->setPen(QPen(lit ? accent : QColor(0x8b, 0x91, 0x9c), 1.4));
        painter->setBrush(on || partly ? QBrush(accent) : QBrush(Qt::NoBrush));
        painter->drawRoundedRect(box, 3, 3);
        if (on || partly) {
            painter->setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const auto at = [&box](qreal x, qreal y) { return QPointF(box.left() + x * box.width(), box.top() + y * box.height()); };
            if (partly) painter->drawLine(at(0.25, 0.5), at(0.75, 0.5));
            else painter->drawPolyline(QPolygonF{at(0.22, 0.52), at(0.42, 0.72), at(0.78, 0.30)});
        }
        painter->restore();
    }
};
