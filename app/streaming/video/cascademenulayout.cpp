#include "cascademenulayout.h"

#include <algorithm>

namespace CascadeMenuLayout {

namespace {

QRect sanitizeBounds(const QRect& rawBounds, const QPoint& fallbackAnchor, const QSize& fallbackSize)
{
    if (rawBounds.isValid() && rawBounds.width() > 0 && rawBounds.height() > 0) {
        return rawBounds;
    }
    const int w = qMax(fallbackSize.width() * 2 + 64, 640);
    const int h = qMax(fallbackSize.height() + 64, 480);
    return QRect(fallbackAnchor.x(), fallbackAnchor.y(), w, h);
}

int clampCoordinate(int value, int minVal, int maxVal)
{
    if (maxVal < minVal) {
        return minVal;
    }
    return qBound(minVal, value, maxVal);
}

QPolygon buildHoverBridge(const QRect& primaryRect,
                          int activeRowTopInPrimary,
                          int activeRowHeight,
                          const QRect& submenuRect,
                          bool submenuOnLeft)
{
    if (!primaryRect.isValid() || !submenuRect.isValid()) {
        return {};
    }

    const int rowTop = clampCoordinate(primaryRect.top() + activeRowTopInPrimary,
                                       primaryRect.top(),
                                       primaryRect.bottom());
    const int rowBottom = clampCoordinate(rowTop + qMax(1, activeRowHeight) - 1,
                                          rowTop,
                                          primaryRect.bottom());

    // Build a generous convex trapezoid connecting the active row's outer edge
    // to the submenu's facing edge, expanded slightly vertically for natural diagonal movement.
    const int padY = 8;
    const int srcTop = qMax(primaryRect.top(), rowTop - padY);
    const int srcBottom = qMin(primaryRect.bottom(), rowBottom + padY);

    QPolygon poly;
    if (!submenuOnLeft) {
        const int srcX = primaryRect.right();
        const int dstX = submenuRect.left();
        poly << QPoint(srcX, srcTop)
             << QPoint(dstX, submenuRect.top())
             << QPoint(dstX, submenuRect.bottom())
             << QPoint(srcX, srcBottom);
    } else {
        const int srcX = primaryRect.left();
        const int dstX = submenuRect.right();
        poly << QPoint(dstX, submenuRect.top())
             << QPoint(srcX, srcTop)
             << QPoint(srcX, srcBottom)
             << QPoint(dstX, submenuRect.bottom());
    }
    return poly;
}

} // namespace

Result compute(const Input& input)
{
    Result out;
    const QRect bounds = sanitizeBounds(input.boundsRect, input.anchorLogical, input.primaryContentSize);
    const int margin = qMax(0, input.edgeMargin);
    const int gap = qMax(0, input.panelGap);

    const int usableLeft = bounds.left() + margin;
    const int usableTop = bounds.top() + margin;
    const int usableRight = bounds.right() - margin;
    const int usableBottom = bounds.bottom() - margin;
    const int usableWidth = qMax(1, usableRight - usableLeft + 1);
    const int usableHeight = qMax(1, usableBottom - usableTop + 1);

    // 1. Primary panel sizing & clamping.
    const int primaryDesiredW = qMax(1, input.primaryContentSize.width());
    const int primaryDesiredH = qMax(1, input.primaryContentSize.height());
    out.primaryContentHeight = primaryDesiredH;

    const int primaryMaxAllowedH = qMin(usableHeight, qMax(1, input.primaryMaxHeight));
    const int primaryW = qMin(primaryDesiredW, usableWidth);
    const int primaryH = qMin(primaryDesiredH, primaryMaxAllowedH);
    out.primaryScrollable = (primaryDesiredH > primaryH);

    const int primaryX = clampCoordinate(input.anchorLogical.x(),
                                         usableLeft,
                                         usableRight - primaryW + 1);
    const int primaryY = clampCoordinate(input.anchorLogical.y(),
                                         usableTop,
                                         usableBottom - primaryH + 1);
    out.primaryRect = QRect(primaryX, primaryY, primaryW, primaryH);

    // 2. Optional secondary cascade panel positioning (flip left/right + clamp vertically).
    if (!input.hasSubmenu || input.submenuContentSize.width() <= 0 ||
        input.submenuContentSize.height() <= 0) {
        return out;
    }

    out.hasSubmenu = true;
    const int subDesiredW = qMax(1, input.submenuContentSize.width());
    const int subDesiredH = qMax(1, input.submenuContentSize.height());
    out.submenuContentHeight = subDesiredH;

    const int subMaxAllowedH = qMin(usableHeight, qMax(1, input.submenuMaxHeight));
    const int subW = qMin(subDesiredW, usableWidth);
    const int subH = qMin(subDesiredH, subMaxAllowedH);
    out.submenuScrollable = (subDesiredH > subH);

    const int rightCandidateX = out.primaryRect.right() + 1 + gap;
    const int leftCandidateX = out.primaryRect.left() - gap - subW;

    const int availableRightSpace = usableRight - rightCandidateX + 1;
    const int availableLeftSpace = (out.primaryRect.left() - gap) - usableLeft;

    const bool fitsRight = (rightCandidateX + subW - 1) <= usableRight;
    const bool fitsLeft = leftCandidateX >= usableLeft;

    int subX = rightCandidateX;
    if (input.preferSubmenuRight) {
        if (fitsRight) {
            out.submenuOnLeft = false;
            subX = rightCandidateX;
        } else if (fitsLeft) {
            out.submenuOnLeft = true;
            subX = leftCandidateX;
        } else if (availableLeftSpace > availableRightSpace) {
            out.submenuOnLeft = true;
            subX = clampCoordinate(leftCandidateX, usableLeft, usableRight - subW + 1);
        } else {
            out.submenuOnLeft = false;
            subX = clampCoordinate(rightCandidateX, usableLeft, usableRight - subW + 1);
        }
    } else {
        if (fitsLeft) {
            out.submenuOnLeft = true;
            subX = leftCandidateX;
        } else if (fitsRight) {
            out.submenuOnLeft = false;
            subX = rightCandidateX;
        } else if (availableRightSpace > availableLeftSpace) {
            out.submenuOnLeft = false;
            subX = clampCoordinate(rightCandidateX, usableLeft, usableRight - subW + 1);
        } else {
            out.submenuOnLeft = true;
            subX = clampCoordinate(leftCandidateX, usableLeft, usableRight - subW + 1);
        }
    }

    // Align submenu top with triggering row, clamped cleanly inside usable vertical bounds.
    const int desiredSubY = out.primaryRect.top() + qMax(0, input.activeParentRowTopInPrimary) - 6;
    const int subY = clampCoordinate(desiredSubY, usableTop, usableBottom - subH + 1);
    out.submenuRect = QRect(subX, subY, subW, subH);

    out.hoverBridgePolygon = buildHoverBridge(out.primaryRect,
                                              input.activeParentRowTopInPrimary,
                                              input.activeParentRowHeight,
                                              out.submenuRect,
                                              out.submenuOnLeft);
    return out;
}

bool isPointInHoverBridge(const QPoint& globalPos, const Result& layout, int gapTolerancePx)
{
    if (!layout.hasSubmenu || !layout.primaryRect.isValid() || !layout.submenuRect.isValid()) {
        return false;
    }

    if (layout.hoverBridgePolygon.containsPoint(globalPos, Qt::OddEvenFill)) {
        return true;
    }

    // Also accept points directly inside the narrow rectangular gap between the two panels.
    const int minX = qMin(layout.primaryRect.right(), layout.submenuRect.right());
    const int maxX = qMax(layout.primaryRect.left(), layout.submenuRect.left());
    const int gapLeft = qMin(minX, maxX) - gapTolerancePx;
    const int gapRight = qMax(minX, maxX) + gapTolerancePx;
    const int gapTop = qMin(layout.primaryRect.top(), layout.submenuRect.top());
    const int gapBottom = qMax(layout.primaryRect.bottom(), layout.submenuRect.bottom());
    return globalPos.x() >= gapLeft && globalPos.x() <= gapRight &&
           globalPos.y() >= gapTop && globalPos.y() <= gapBottom;
}

} // namespace CascadeMenuLayout
