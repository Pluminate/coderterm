#pragma once
#include <QAbstractItemView>
#include <QComboBox>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

// A dropdown that looks the same on every platform: rounded field, drawn chevron, padded list.
class ComboBox : public QComboBox {
public:
    explicit ComboBox(bool dark, QWidget *parent = nullptr) : QComboBox(parent), m_dark(dark) {
        // Without a styled delegate the platform draws the list and ignores the style sheet.
        setItemDelegate(new QStyledItemDelegate(this));
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(32);
        setDark(dark);
    }

    void setDark(bool dark) {
        m_dark = dark;
        const QString field = dark ? "#0f1012" : "#f8fafc", text = dark ? "#f1f5f9" : "#0f172a",
                      edge = dark ? "#334155" : "#cbd5e1", accent = dark ? "#38bdf8" : "#0284c7",
                      list = dark ? "#202124" : "#ffffff", picked = dark ? "#2e436e" : "#dbeafe";
        setStyleSheet(QStringLiteral(
            "QComboBox { background: %1; color: %2; border: 1px solid %3; border-radius: 7px; padding: 4px 30px 4px 12px; font-size: 13px; }"
            "QComboBox:hover, QComboBox:focus, QComboBox:on { border-color: %4; }"
            "QComboBox::drop-down { border: none; width: 0; }"
            "QComboBox QAbstractItemView { background: %5; color: %2; border: 1px solid %3; border-radius: 7px; padding: 4px; outline: 0; }"
            "QComboBox QAbstractItemView::item { min-height: 28px; padding: 0 8px; border-radius: 5px; }"
            "QComboBox QAbstractItemView::item:selected { background: %6; color: %2; }")
            .arg(field, text, edge, accent, list, picked));
    }

    void setExtraPopupWidth(int extra) { m_extraPopupWidth = extra; }

    // The list is as wide as its longest entry, however narrow the closed field is.
    void showPopup() override {
        view()->ensurePolished();
        const QFontMetrics metrics(view()->font());
        int widest = 0;
        for (int i = 0; i < count(); ++i) widest = qMax(widest, metrics.horizontalAdvance(itemText(i)));
        view()->setTextElideMode(Qt::ElideNone);
        // Room for the item and list padding, the borders and a scroll bar.
        view()->setMinimumWidth(qMax(width(), widest + 56 + m_extraPopupWidth));
        QComboBox::showPopup();
    }

protected:
    void paintEvent(QPaintEvent *e) override {
        QComboBox::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(m_dark ? "#94a3b8" : "#475569"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF c(width() - 17.0, height() / 2.0);
        QPainterPath chevron(c + QPointF(-4, -2));
        chevron.lineTo(c + QPointF(0, 2));
        chevron.lineTo(c + QPointF(4, -2));
        p.drawPath(chevron);
    }

private:
    bool m_dark;
    int m_extraPopupWidth = 0;
};
