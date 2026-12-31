#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <functional>

class QAbstractScrollArea;
class QEvent;
class QKeyEvent;
class QTimer;
class QWidget;

// Chrome/Windows-style middle-click vertical autoscroll controller as in the Pluminate IDE.
// Keep the two copies alike.
class AutoscrollController : public QObject {
    Q_OBJECT
public:
    AutoscrollController(QWidget *container, QWidget *viewport, std::function<bool()> isDark,
                         std::function<void(int)> scrollSteps, QObject *parent = nullptr);
    ~AutoscrollController() override;

    bool isActive() const { return m_active; }
    QWidget *viewport() const { return m_viewport; }
    QWidget *keyWidget() const { return m_keyWidget; }
    void setFollowGlobalCursor(bool follow) { m_followGlobalCursor = follow; }
    void start(const QPoint &viewportPos);
    void stop();

    // Attaches event filters to `keyWidget` (e.g. QTreeView) and `viewport` so any middle-click starts autoscroll.
    void attachSimpleMiddleClick(QWidget *keyWidget);

    // One-line helper for any QAbstractScrollArea (QPlainTextEdit, QTextEdit, QTreeView, QTreeWidget, QScrollArea, ...).
    static AutoscrollController *attachScrollArea(QAbstractScrollArea *area, std::function<bool()> isDark = {});
    static bool isNaturalScrollEnabled();

    bool handleViewportEvent(QEvent *event);
    bool handleKeyPress(const QKeyEvent *event);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void tick();
    void updateCursor();

    QPointer<QWidget> m_container;
    QPointer<QWidget> m_viewport;
    QPointer<QWidget> m_keyWidget;
    QPointer<QWidget> m_originWidget;
    QTimer *m_timer = nullptr;
    std::function<bool()> m_isDark;
    std::function<void(int)> m_scrollSteps;

    bool m_active = false;
    bool m_natural = false;
    bool m_followGlobalCursor = true;
    bool m_prevMouseTracking = false;
    bool m_pendingMiddlePress = false;
    QPoint m_originPos;
    QPoint m_mousePos;
    QPoint m_lastGlobalPos;
    double m_accum = 0.0;
};
