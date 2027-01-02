#pragma once

#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPropertyAnimation>
#include <QString>
#include <QTimer>
#include <QWidget>

namespace Toast {

inline void show(QWidget *anchor, const QString &message, bool dark = true, int durationMs = 1600) {
    if (!anchor || message.isEmpty()) return;
    QWidget *host = anchor->window();
    if (!host) host = anchor;

    auto *label = host->findChild<QLabel *>(QStringLiteral("codertermToast"), Qt::FindDirectChildrenOnly);
    if (!label) {
        label = new QLabel(host);
        label->setObjectName(QStringLiteral("codertermToast"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        label->setAlignment(Qt::AlignCenter);

        auto *effect = new QGraphicsOpacityEffect(label);
        effect->setOpacity(1.0);
        label->setGraphicsEffect(effect);

        auto *anim = new QPropertyAnimation(effect, "opacity", label);
        anim->setObjectName(QStringLiteral("codertermToastAnim"));
        anim->setDuration(220);
        anim->setStartValue(1.0);
        anim->setEndValue(0.0);
        QObject::connect(anim, &QPropertyAnimation::finished, label, [label, effect] {
            if (effect->opacity() <= 0.01) label->hide();
        });

        auto *timer = new QTimer(label);
        timer->setObjectName(QStringLiteral("codertermToastTimer"));
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, anim, [anim] { anim->start(); });
    }

    if (auto *anim = label->findChild<QPropertyAnimation *>(QStringLiteral("codertermToastAnim"), Qt::FindDirectChildrenOnly)) {
        anim->stop();
    }
    if (auto *effect = qobject_cast<QGraphicsOpacityEffect *>(label->graphicsEffect())) {
        effect->setOpacity(1.0);
    }

    label->setStyleSheet(dark
        ? QStringLiteral(
            "QLabel#codertermToast {"
            "  background: rgba(24, 28, 38, 238);"
            "  color: #f1f5f9;"
            "  border: 1px solid #334155;"
            "  border-radius: 14px;"
            "  padding: 6px 14px;"
            "  font-size: 12px;"
            "  font-weight: 500;"
            "}")
        : QStringLiteral(
            "QLabel#codertermToast {"
            "  background: rgba(255, 255, 255, 245);"
            "  color: #0f172a;"
            "  border: 1px solid #cbd5e1;"
            "  border-radius: 14px;"
            "  padding: 6px 14px;"
            "  font-size: 12px;"
            "  font-weight: 500;"
            "}"));

    label->setText(QStringLiteral("✓  %1").arg(message));
    label->adjustSize();
    const int x = qMax(12, (host->width() - label->width()) / 2);
    const int y = qMax(12, host->height() - label->height() - 28);
    label->move(x, y);
    label->raise();
    label->show();

    if (auto *timer = label->findChild<QTimer *>(QStringLiteral("codertermToastTimer"), Qt::FindDirectChildrenOnly)) {
        timer->start(durationMs);
    }
}

} // namespace Toast
