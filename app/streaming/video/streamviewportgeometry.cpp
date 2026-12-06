#include "streamviewportgeometry.h"

#include <QtMath>

#include <algorithm>
#include <cmath>

namespace StreamViewportGeometry {

namespace {

QRect fitStreamToContainer(int streamWidth,
                           int streamHeight,
                           const QRect& container,
                           bool ignoreAspectRatio)
{
    if (!container.isValid() || container.width() <= 0 || container.height() <= 0) {
        return {};
    }

    if (ignoreAspectRatio || streamWidth <= 0 || streamHeight <= 0) {
        return container;
    }

    // Match StreamUtils::scaleSourceToDestinationSurface rounding semantics so
    // video renderers and absolute pointer mapping agree to the exact pixel.
    const int dstH = static_cast<int>(std::ceil(
        static_cast<float>(container.width()) * static_cast<float>(streamHeight) /
        static_cast<float>(streamWidth)));
    const int dstW = static_cast<int>(std::ceil(
        static_cast<float>(container.height()) * static_cast<float>(streamWidth) /
        static_cast<float>(streamHeight)));

    QRect result = container;
    if (dstH > container.height()) {
        const int clampedW = qBound(1, dstW, container.width());
        result.setX(container.x() + (container.width() - clampedW) / 2);
        result.setWidth(clampedW);
    } else {
        const int clampedH = qBound(1, dstH, container.height());
        result.setY(container.y() + (container.height() - clampedH) / 2);
        result.setHeight(clampedH);
    }
    return result;
}

void populateLetterboxRects(ViewportLayout& layout)
{
    const QRect& avail = layout.availableVideoRect;
    const QRect& video = layout.videoRect;
    if (!avail.isValid() || !video.isValid()) {
        return;
    }

    const int leftW = video.x() - avail.x();
    if (leftW > 0) {
        layout.leftLetterboxRect = QRect(avail.x(), avail.y(), leftW, avail.height());
    }

    const int rightX = video.x() + video.width();
    const int rightW = (avail.x() + avail.width()) - rightX;
    if (rightW > 0) {
        layout.rightLetterboxRect = QRect(rightX, avail.y(), rightW, avail.height());
    }

    const int topH = video.y() - avail.y();
    if (topH > 0) {
        layout.topLetterboxRect = QRect(avail.x(), avail.y(), avail.width(), topH);
    }

    const int bottomY = video.y() + video.height();
    const int bottomH = (avail.y() + avail.height()) - bottomY;
    if (bottomH > 0) {
        layout.bottomLetterboxRect = QRect(avail.x(), bottomY, avail.width(), bottomH);
    }
}

bool rectContainsInclusiveEdge(const QRect& rect, int x, int y)
{
    if (!rect.isValid() || rect.width() <= 0 || rect.height() <= 0) {
        return false;
    }
    // Inclusive on right/bottom boundary matches SdlInputHandler::isMouseInVideoRegion.
    return x >= rect.x() && x <= rect.x() + rect.width() &&
           y >= rect.y() && y <= rect.y() + rect.height();
}

} // namespace

qreal sanitizeDpiScale(qreal dpiScale)
{
    if (!qIsFinite(dpiScale) || dpiScale <= 0.0) {
        return 1.0;
    }
    return dpiScale;
}

int dpToCoordUnits(int dp, qreal dpiScale, bool coordinatesArePhysicalPx)
{
    if (dp <= 0) {
        return 0;
    }
    const qreal scale = coordinatesArePhysicalPx ? sanitizeDpiScale(dpiScale) : 1.0;
    return qMax(1, qRound(static_cast<qreal>(dp) * scale));
}

bool isFullscreenMode(StreamPresentationMode mode)
{
    return mode == StreamPresentationMode::FullscreenDesktop ||
           mode == StreamPresentationMode::FullscreenExclusive;
}

int topControlBarHeight(StreamPresentationMode mode,
                        bool topControlBarEnabled,
                        qreal dpiScale,
                        int clientHeight,
                        bool coordinatesArePhysicalPx)
{
    if (isFullscreenMode(mode) || !topControlBarEnabled || clientHeight <= 1) {
        return 0;
    }

    const int desired = dpToCoordUnits(kWindowControlBarHeightDp, dpiScale, coordinatesArePhysicalPx);
    // Always preserve at least 1 coordinate unit for the video sub-rectangle.
    return qBound(0, desired, clientHeight - 1);
}

ViewportLayout compute(const ViewportInput& input)
{
    ViewportLayout layout;
    if (input.clientWidth <= 0 || input.clientHeight <= 0) {
        return layout;
    }

    layout.clientRect = QRect(0, 0, input.clientWidth, input.clientHeight);
    layout.topControlBarHeight = topControlBarHeight(
        input.presentationMode,
        input.topControlBarEnabled,
        input.dpiScale,
        input.clientHeight,
        input.coordinatesArePhysicalPx);

    if (layout.topControlBarHeight > 0) {
        layout.topControlBarRect = QRect(0, 0, input.clientWidth, layout.topControlBarHeight);
    }

    layout.availableVideoRect = QRect(0,
                                      layout.topControlBarHeight,
                                      input.clientWidth,
                                      input.clientHeight - layout.topControlBarHeight);
    layout.videoRect = fitStreamToContainer(input.streamWidth,
                                            input.streamHeight,
                                            layout.availableVideoRect,
                                            input.ignoreAspectRatio);
    populateLetterboxRects(layout);

    if (isFullscreenMode(input.presentationMode)) {
        const int ballTop = dpToCoordUnits(kFloatingBallTopOffsetDp,
                                           input.dpiScale,
                                           input.coordinatesArePhysicalPx);
        const int collapsedW = dpToCoordUnits(kFloatingBallCollapsedWidthDp,
                                              input.dpiScale,
                                              input.coordinatesArePhysicalPx);
        const int collapsedH = dpToCoordUnits(kFloatingBallCollapsedHeightDp,
                                              input.dpiScale,
                                              input.coordinatesArePhysicalPx);
        const int expandedS = dpToCoordUnits(kFloatingBallExpandedSizeDp,
                                             input.dpiScale,
                                             input.coordinatesArePhysicalPx);
        const int anchorX = dpToCoordUnits(kFloatingMenuAnchorXDp,
                                           input.dpiScale,
                                           input.coordinatesArePhysicalPx);
        const int anchorY = dpToCoordUnits(kFloatingMenuAnchorYDp,
                                           input.dpiScale,
                                           input.coordinatesArePhysicalPx);

        layout.floatingBallCollapsedRect = QRect(0,
                                                 qMin(ballTop, qMax(0, input.clientHeight - collapsedH)),
                                                 qMin(collapsedW, input.clientWidth),
                                                 qMin(collapsedH, input.clientHeight));
        layout.floatingBallExpandedRect = QRect(0,
                                                qMin(ballTop, qMax(0, input.clientHeight - expandedS)),
                                                qMin(expandedS, input.clientWidth),
                                                qMin(expandedS, input.clientHeight));
        layout.floatingMenuAnchor = QPoint(qMin(anchorX, input.clientWidth - 1),
                                           qMin(anchorY, input.clientHeight - 1));
    }

    return layout;
}

ViewportLayout computeWithExplicitTopInset(int clientWidth,
                                           int clientHeight,
                                           int streamWidth,
                                           int streamHeight,
                                           int explicitTopInset,
                                           bool ignoreAspectRatio)
{
    ViewportLayout layout;
    if (clientWidth <= 0 || clientHeight <= 0) {
        return layout;
    }

    layout.clientRect = QRect(0, 0, clientWidth, clientHeight);
    layout.topControlBarHeight = qBound(0, explicitTopInset, qMax(0, clientHeight - 1));
    if (layout.topControlBarHeight > 0) {
        layout.topControlBarRect = QRect(0, 0, clientWidth, layout.topControlBarHeight);
    }

    layout.availableVideoRect = QRect(0,
                                      layout.topControlBarHeight,
                                      clientWidth,
                                      clientHeight - layout.topControlBarHeight);
    layout.videoRect = fitStreamToContainer(streamWidth,
                                            streamHeight,
                                            layout.availableVideoRect,
                                            ignoreAspectRatio);
    populateLetterboxRects(layout);
    return layout;
}

NormalizedDeviceRect videoRectToD3D11Ndc(const QRect& videoRect,
                                         int surfaceWidth,
                                         int surfaceHeight)
{
    NormalizedDeviceRect ndc;
    if (!videoRect.isValid() || surfaceWidth <= 0 || surfaceHeight <= 0) {
        return ndc;
    }

    // D3D11 clip/NDC space has y=+1 at top and y=-1 at bottom.
    // Convert top-down pixel rect to bottom-up y before scaling to [-1, 1].
    const float halfW = static_cast<float>(surfaceWidth) / 2.0f;
    const float halfH = static_cast<float>(surfaceHeight) / 2.0f;
    const int bottomUpY = surfaceHeight - (videoRect.y() + videoRect.height());

    ndc.x = (static_cast<float>(videoRect.x()) / halfW) - 1.0f;
    ndc.y = (static_cast<float>(bottomUpY) / halfH) - 1.0f;
    ndc.w = static_cast<float>(videoRect.width()) / halfW;
    ndc.h = static_cast<float>(videoRect.height()) / halfH;
    return ndc;
}

MappedPointer mapClientPointer(int clientX,
                               int clientY,
                               const ViewportLayout& layout,
                               bool floatingBallExpanded)
{
    MappedPointer mapped;

    if (layout.hasTopControlBar() && layout.topControlBarRect.contains(clientX, clientY)) {
        mapped.inTopControlBar = true;
    }

    const QRect& ballRect = floatingBallExpanded ? layout.floatingBallExpandedRect
                                                 : layout.floatingBallCollapsedRect;
    if (ballRect.isValid() && ballRect.contains(clientX, clientY)) {
        mapped.inFloatingBall = true;
    }

    if (layout.videoRect.isValid() && layout.videoRect.width() > 0 && layout.videoRect.height() > 0) {
        mapped.referenceWidth = layout.videoRect.width();
        mapped.referenceHeight = layout.videoRect.height();
        mapped.remoteX = qBound(0, clientX - layout.videoRect.x(), layout.videoRect.width());
        mapped.remoteY = qBound(0, clientY - layout.videoRect.y(), layout.videoRect.height());

        // Top control bar always owns its non-video strip; video region is strictly below it.
        if (!mapped.inTopControlBar &&
            rectContainsInclusiveEdge(layout.videoRect, clientX, clientY)) {
            mapped.inVideoRect = true;
        }
    }

    return mapped;
}

QPointF mapNormalizedRemoteToClient(qreal normX, qreal normY, const QRect& videoRect)
{
    if (!videoRect.isValid() || videoRect.width() <= 0 || videoRect.height() <= 0) {
        return {};
    }

    const qreal clampedX = qBound<qreal>(0.0, normX, 1.0);
    const qreal clampedY = qBound<qreal>(0.0, normY, 1.0);
    return QPointF(videoRect.x() + clampedX * videoRect.width(),
                   videoRect.y() + clampedY * videoRect.height());
}

QRect topControlBarLogicalRect(const QRect& parentLogicalRect)
{
    if (!parentLogicalRect.isValid() || parentLogicalRect.width() <= 0 ||
        parentLogicalRect.height() <= 0) {
        return {};
    }

    const int h = qMin(kWindowControlBarHeightDp, parentLogicalRect.height());
    return QRect(parentLogicalRect.x(), parentLogicalRect.y(), parentLogicalRect.width(), h);
}

QRect floatingBallLogicalRect(const QRect& parentLogicalRect, bool expanded)
{
    if (!parentLogicalRect.isValid() || parentLogicalRect.width() <= 0 ||
        parentLogicalRect.height() <= 0) {
        return {};
    }

    const int w = expanded ? kFloatingBallExpandedSizeDp : kFloatingBallCollapsedWidthDp;
    const int h = expanded ? kFloatingBallExpandedSizeDp : kFloatingBallCollapsedHeightDp;
    const int y = parentLogicalRect.y() +
                  qMin(kFloatingBallTopOffsetDp, qMax(0, parentLogicalRect.height() - h));
    return QRect(parentLogicalRect.x(),
                 y,
                 qMin(w, parentLogicalRect.width()),
                 qMin(h, parentLogicalRect.height()));
}

QPoint floatingMenuAnchorLogical(const QRect& parentLogicalRect)
{
    if (!parentLogicalRect.isValid()) {
        return {};
    }
    return QPoint(parentLogicalRect.x() + kFloatingMenuAnchorXDp,
                  parentLogicalRect.y() + kFloatingMenuAnchorYDp);
}

} // namespace StreamViewportGeometry
