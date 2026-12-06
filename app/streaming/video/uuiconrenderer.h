#pragma once

#include <QColor>
#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <QRect>
#include <QString>
#include <QSvgRenderer>
#include <QtMath>

namespace UuIconRenderer {

// Renders a bundled SVG resource (e.g. ":/res/uu/icons/display.svg" or ":/res/moonlight.svg")
// cleanly at the painter's device pixel ratio, optionally tinting monochrome line icons.
inline void drawSvgIcon(QPainter& painter,
                        const QString& resourcePath,
                        const QRect& logicalRect,
                        const QColor& tintColor = QColor())
{
    if (resourcePath.isEmpty() || !logicalRect.isValid() ||
        logicalRect.width() <= 0 || logicalRect.height() <= 0) {
        return;
    }

    const qreal dpr = qMax<qreal>(1.0, painter.device() ? painter.device()->devicePixelRatioF() : 1.0);
    const int pxW = qMax(1, qRound(logicalRect.width() * dpr));
    const int pxH = qMax(1, qRound(logicalRect.height() * dpr));

    const QString cacheKey = QStringLiteral("%1|%2x%3|%4")
                                 .arg(resourcePath)
                                 .arg(pxW)
                                 .arg(pxH)
                                 .arg(tintColor.isValid() ? tintColor.name(QColor::HexArgb) : QStringLiteral("raw"));

    static QHash<QString, QPixmap> s_Cache;
    auto it = s_Cache.constFind(cacheKey);
    if (it == s_Cache.cend()) {
        QSvgRenderer renderer(resourcePath);
        if (!renderer.isValid()) {
            return;
        }
        QPixmap pm(pxW, pxH);
        pm.fill(Qt::transparent);
        {
            QPainter pmPainter(&pm);
            pmPainter.setRenderHint(QPainter::Antialiasing, true);
            pmPainter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            renderer.render(&pmPainter, QRectF(0, 0, pxW, pxH));
            if (tintColor.isValid()) {
                pmPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
                pmPainter.fillRect(pm.rect(), tintColor);
            }
        }
        pm.setDevicePixelRatio(dpr);
        if (s_Cache.size() > 512) {
            s_Cache.clear();
        }
        it = s_Cache.insert(cacheKey, pm);
    }

    painter.drawPixmap(logicalRect.topLeft(), it.value());
}

inline QString uuIconPath(const QString& iconName)
{
    if (iconName.isEmpty()) {
        return {};
    }
    if (iconName.startsWith(QStringLiteral(":/"))) {
        return iconName;
    }
    return QStringLiteral(":/res/uu/icons/%1.svg").arg(iconName);
}

} // namespace UuIconRenderer
