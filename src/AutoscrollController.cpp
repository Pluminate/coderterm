#include "AutoscrollController.h"

#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#ifdef Q_OS_WIN
#include <QSettings>
#endif
#include <QTimer>
#include <QWidget>
#include <cmath>
#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace {

// Chrome/Windows-style middle-click autoscroll origin marker: outer circle, center dot, and up/down arrows.
class AutoscrollOrigin : public QWidget {
public:
    static constexpr int kSize = 29;
    static constexpr int kDeadZone = 12;

    explicit AutoscrollOrigin(QWidget *parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        hide();
    }
    void showAt(const QPoint &center, bool dark) {
        m_dark = dark;
        const int half = kSize / 2;
        setGeometry(center.x() - half, center.y() - half, kSize, kSize);
        show();
        raise();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor fill = m_dark ? QColor(45, 48, 54, 238) : QColor(255, 255, 255, 238);
        const QColor border = m_dark ? QColor(200, 205, 212, 200) : QColor(60, 64, 67, 200);
        const QColor icon = m_dark ? QColor(232, 234, 237) : QColor(32, 33, 36);

        p.setPen(QPen(border, 1.2));
        p.setBrush(fill);
        p.drawEllipse(QRectF(1.5, 1.5, kSize - 3.0, kSize - 3.0));

        p.setPen(Qt::NoPen);
        p.setBrush(icon);
        const double c = kSize / 2.0;
        p.drawEllipse(QPointF(c, c), 2.3, 2.3);
        p.drawPolygon(QPolygonF({{c, 5.0}, {c - 3.8, 9.2}, {c + 3.8, 9.2}}));
        p.drawPolygon(QPolygonF({{c, kSize - 5.0}, {c - 3.8, kSize - 9.2}, {c + 3.8, kSize - 9.2}}));
    }

private:
    bool m_dark = true;
};

QPointer<AutoscrollController> s_active;
QPointer<QObject> s_globalFilter;

class GlobalAutoscrollFilter : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (!s_active) return false;
        const QEvent::Type t = event->type();
        if (t == QEvent::ApplicationDeactivate) {
            s_active->stop();
            return false;
        }
        if (t == QEvent::MouseButtonPress) {
            auto *w = qobject_cast<QWidget *>(watched);
            if (!w) return false;   // Qt delivers to QWidgetWindow before the target QWidget; handle on the QWidget so insideActive/isMid checks work
            if (watched != s_active->viewport()) {
                const bool insideActive = s_active->viewport() && s_active->viewport()->isAncestorOf(w);
                const bool isMid = static_cast<const QMouseEvent *>(event)->button() == Qt::MiddleButton;
                s_active->stop();
                if (insideActive && isMid) return true;
            }
            return false;
        }
        if (t == QEvent::KeyPress && watched != s_active->keyWidget()) {
            const auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier) {
                s_active->stop();
                return true;
            }
        }
        return false;
    }
};

void installGlobalFilter() {
    auto *app = QCoreApplication::instance();
    if (!app) return;
    if (!s_globalFilter) {
        s_globalFilter = new GlobalAutoscrollFilter(app);
    }
    app->removeEventFilter(s_globalFilter);
    app->installEventFilter(s_globalFilter);
}

void removeGlobalFilter() {
    if (auto *app = QCoreApplication::instance(); app && s_globalFilter) {
        app->removeEventFilter(s_globalFilter);
    }
}

}   // namespace

AutoscrollController::AutoscrollController(QWidget *container, QWidget *viewport, std::function<bool()> isDark,
                                           std::function<void(int)> scrollSteps, QObject *parent)
    : QObject(parent),
      m_container(container),
      m_viewport(viewport),
      m_isDark(std::move(isDark)),
      m_scrollSteps(std::move(scrollSteps)) {
    m_originWidget = new AutoscrollOrigin(m_container);
    m_timer = new QTimer(this);
    m_timer->setInterval(16);
    connect(m_timer, &QTimer::timeout, this, &AutoscrollController::tick);
}

AutoscrollController::~AutoscrollController() {
    stop();
}

void AutoscrollController::attachSimpleMiddleClick(QWidget *keyWidget) {
    m_keyWidget = keyWidget;
    if (m_keyWidget) m_keyWidget->installEventFilter(this);
    if (m_viewport) m_viewport->installEventFilter(this);
}

AutoscrollController *AutoscrollController::attachScrollArea(QAbstractScrollArea *area, std::function<bool()> isDark) {
    if (!area || !area->viewport()) return nullptr;
    auto *ac = new AutoscrollController(
        area, area->viewport(), std::move(isDark),
        [area](int steps) {
            if (auto *sb = area->verticalScrollBar()) {
                int step = 24;
                if (qobject_cast<QPlainTextEdit *>(area)) {
                    step = 1;
                } else if (auto *iv = qobject_cast<QAbstractItemView *>(area)) {
                    step = iv->verticalScrollMode() == QAbstractItemView::ScrollPerPixel ? 24 : 1;
                }
                sb->setValue(sb->value() + steps * step);
            }
        },
        area);
    ac->attachSimpleMiddleClick(area);
    return ac;
}

bool AutoscrollController::isNaturalScrollEnabled() {
#ifdef Q_OS_MACOS
    Boolean keyExists = false;
    const Boolean natural = CFPreferencesGetAppBooleanValue(
        CFSTR("com.apple.swipescrolldirection"), kCFPreferencesAnyApplication, &keyExists);
    return keyExists ? bool(natural) : true;
#elif defined(Q_OS_WIN)
    const QSettings touchpad(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad"),
        QSettings::NativeFormat);
    if (touchpad.value(QStringLiteral("ScrollDirection"), 0).toInt() != 0) {
        return true;
    }
    QSettings hid(
        QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\HID"),
        QSettings::NativeFormat);
    for (const QString &dev : hid.childGroups()) {
        hid.beginGroup(dev);
        for (const QString &inst : hid.childGroups()) {
            const QVariant v = hid.value(inst + QStringLiteral("/Device Parameters/FlipFlopWheel"));
            if (v.isValid() && v.toInt() != 0) {
                return true;
            }
        }
        hid.endGroup();
    }
    return false;
#else
    return false;
#endif
}

void AutoscrollController::start(const QPoint &viewportPos) {
    if (m_active || !m_viewport || !m_container) return;
    if (s_active && s_active != this) {
        s_active->stop();
    }
    s_active = this;
    installGlobalFilter();
    m_active = true;
    m_natural = isNaturalScrollEnabled();
    m_originPos = viewportPos;
    m_mousePos = viewportPos;
    m_lastGlobalPos = QCursor::pos();
    m_accum = 0.0;
    m_prevMouseTracking = m_viewport->hasMouseTracking();
    m_viewport->setMouseTracking(true);
    const bool dark = m_isDark ? m_isDark() : (m_container->palette().color(QPalette::Base).lightness() < 128);
    if (m_originWidget) {
        static_cast<AutoscrollOrigin *>(m_originWidget.data())->showAt(m_viewport->mapTo(m_container, viewportPos), dark);
    }
    updateCursor();
    m_timer->start();
}

void AutoscrollController::stop() {
    m_pendingMiddlePress = false;
    if (s_active == this) {
        s_active = nullptr;
        removeGlobalFilter();
    }
    if (!m_active) return;
    m_active = false;
    m_accum = 0.0;
    if (m_timer) m_timer->stop();
    if (m_originWidget) m_originWidget->hide();
    if (m_viewport) {
        m_viewport->setMouseTracking(m_prevMouseTracking);
        m_viewport->unsetCursor();
    }
}

bool AutoscrollController::handleViewportEvent(QEvent *event) {
    if (!m_active) return false;
    const QEvent::Type t = event->type();
    if (t == QEvent::MouseButtonPress) {
        stop();
        return true;
    }
    if (t == QEvent::MouseMove) {
        m_mousePos = static_cast<QMouseEvent *>(event)->position().toPoint();
        m_lastGlobalPos = QCursor::pos();
        updateCursor();
        return true;
    }
    if (t == QEvent::Wheel || t == QEvent::Hide || t == QEvent::FocusOut) {
        stop();
    }
    return false;
}

bool AutoscrollController::handleKeyPress(const QKeyEvent *event) {
    if (m_active && event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier) {
        stop();
        return true;
    }
    return false;
}

bool AutoscrollController::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_viewport) {
        if (handleViewportEvent(event)) return true;
        const QEvent::Type t = event->type();
        if (t == QEvent::MouseButtonPress) {
            const auto *e = static_cast<QMouseEvent *>(event);
            if (e->button() == Qt::MiddleButton) {
                m_pendingMiddlePress = true;
                return true;
            }
        } else if (t == QEvent::MouseButtonRelease) {
            const auto *e = static_cast<QMouseEvent *>(event);
            if (m_pendingMiddlePress && e->button() == Qt::MiddleButton) {
                m_pendingMiddlePress = false;
                start(e->position().toPoint());
                return true;
            }
        } else if (t == QEvent::FocusOut) {
            m_pendingMiddlePress = false;
        }
    } else if (watched == m_keyWidget && event->type() == QEvent::KeyPress) {
        if (handleKeyPress(static_cast<QKeyEvent *>(event))) return true;
    }
    return QObject::eventFilter(watched, event);
}

void AutoscrollController::updateCursor() {
    if (!m_viewport) return;
    const int dy = m_mousePos.y() - m_originPos.y();
    m_viewport->setCursor(std::abs(dy) <= AutoscrollOrigin::kDeadZone ? Qt::SizeAllCursor : Qt::SizeVerCursor);
}

void AutoscrollController::tick() {
    if (!m_active || !m_viewport) return;
    if (m_followGlobalCursor) {
        const QPoint curGlobal = QCursor::pos();
        if (curGlobal != m_lastGlobalPos) {
            m_lastGlobalPos = curGlobal;
            m_mousePos = m_viewport->mapFromGlobal(curGlobal);
            updateCursor();
        }
    }
    const int dy = m_mousePos.y() - m_originPos.y();
    if (std::abs(dy) <= AutoscrollOrigin::kDeadZone) {
        m_accum = 0.0;
        return;
    }
    const int sign = (dy > 0 ? 1 : -1) * (m_natural ? -1 : 1);
    if ((m_accum > 0 && sign < 0) || (m_accum < 0 && sign > 0)) {
        m_accum = 0.0;
    }
    const double dist = std::abs(dy) - AutoscrollOrigin::kDeadZone;
    const double stepsPerTick = sign * (0.04 + (dist / 90.0) + (dist * dist) / 22000.0);
    m_accum += stepsPerTick;
    const int whole = static_cast<int>(m_accum);
    if (whole != 0) {
        m_accum -= double(whole);
        if (m_scrollSteps) m_scrollSteps(whole);
    }
}
