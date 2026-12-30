// Shift and the wheel scroll sideways, as they do everywhere else. Qt only does that for Alt on Windows and
// Linux; macOS turns the wheel itself.
#pragma once

#include <QAbstractScrollArea>
#include <QScrollBar>
#include <QWheelEvent>

class ShiftWheel : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Wheel) return false;
        const auto *wheel = static_cast<QWheelEvent *>(event);
        if (!(wheel->modifiers() & Qt::ShiftModifier)) return false;
        for (auto *widget = qobject_cast<QWidget *>(object); widget; widget = widget->parentWidget()) {
            auto *area = qobject_cast<QAbstractScrollArea *>(widget);
            if (!area || area->horizontalScrollBar()->maximum() <= 0) continue;
            QScrollBar *bar = area->horizontalScrollBar();
            const int by = wheel->pixelDelta().isNull() ? wheel->angleDelta().y() * 3 * bar->singleStep() / 120 : wheel->pixelDelta().y();
            bar->setValue(bar->value() - by);
            return true;
        }
        return false;
    }
};
