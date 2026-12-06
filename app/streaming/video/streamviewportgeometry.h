#pragma once

#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QtGlobal>

namespace StreamViewportGeometry {

// Logical dimensions for the windowed control bar, fullscreen floating ball, and cascade menu.
inline constexpr int kWindowControlBarHeightDp = 40;
inline constexpr int kFloatingBallCollapsedWidthDp = 12;
inline constexpr int kFloatingBallCollapsedHeightDp = 44;
inline constexpr int kFloatingBallExpandedSizeDp = 44;
inline constexpr int kFloatingBallTopOffsetDp = 4;
inline constexpr int kFloatingMenuAnchorXDp = 52;
inline constexpr int kFloatingMenuAnchorYDp = 4;
inline constexpr int kMenuWidthDp = 256;
inline constexpr int kMenuRowHeightDp = 32;

enum class StreamPresentationMode {
    Windowed,
    FullscreenDesktop,
    FullscreenExclusive,
};

struct ViewportInput {
    int clientWidth = 0;
    int clientHeight = 0;
    int streamWidth = 0;
    int streamHeight = 0;
    qreal dpiScale = 1.0;
    StreamPresentationMode presentationMode = StreamPresentationMode::Windowed;
    bool topControlBarEnabled = false;
    bool ignoreAspectRatio = false;
    // True when clientWidth/clientHeight and pointer coordinates are in physical
    // pixels (Windows SDL); false when coordinates are already in logical dp
    // (macOS / Qt Wayland surface coordinates).
    bool coordinatesArePhysicalPx = true;
};

struct ViewportLayout {
    QRect clientRect;
    int topControlBarHeight = 0;
    QRect topControlBarRect;
    QRect availableVideoRect;
    QRect videoRect;
    QRect leftLetterboxRect;
    QRect rightLetterboxRect;
    QRect topLetterboxRect;
    QRect bottomLetterboxRect;
    QRect floatingBallCollapsedRect;
    QRect floatingBallExpandedRect;
    QPoint floatingMenuAnchor;

    bool hasTopControlBar() const { return topControlBarHeight > 0 && topControlBarRect.isValid(); }
    bool hasFloatingBall() const { return floatingBallCollapsedRect.isValid(); }
};

struct NormalizedDeviceRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct MappedPointer {
    int remoteX = 0;
    int remoteY = 0;
    int referenceWidth = 0;
    int referenceHeight = 0;
    bool inVideoRect = false;
    bool inTopControlBar = false;
    bool inFloatingBall = false;
};

qreal sanitizeDpiScale(qreal dpiScale);
int dpToCoordUnits(int dp, qreal dpiScale, bool coordinatesArePhysicalPx = true);

bool isFullscreenMode(StreamPresentationMode mode);

// Computes the exact top control bar height in client coordinate units.
// Fullscreen modes (both desktop and exclusive) always return 0.
int topControlBarHeight(StreamPresentationMode mode,
                        bool topControlBarEnabled,
                        qreal dpiScale,
                        int clientHeight,
                        bool coordinatesArePhysicalPx = true);

// Single source of truth for video destination rect, letterbox rects,
// top control bar rect, and fullscreen floating-ball geometry.
ViewportLayout compute(const ViewportInput& input);

// Convenience overload when the caller already has an explicit top inset in
// the same coordinate unit as clientWidth/clientHeight (e.g. renderer params).
ViewportLayout computeWithExplicitTopInset(int clientWidth,
                                           int clientHeight,
                                           int streamWidth,
                                           int streamHeight,
                                           int explicitTopInset,
                                           bool ignoreAspectRatio);

// Converts a top-down pixel video rectangle into D3D11 normalized device
// coordinates (NDC: x in [-1, 1] left-to-right, y in [-1, 1] bottom-to-top).
NormalizedDeviceRect videoRectToD3D11Ndc(const QRect& videoRect,
                                         int surfaceWidth,
                                         int surfaceHeight);

// Maps a client-space pointer coordinate against the computed ViewportLayout.
MappedPointer mapClientPointer(int clientX,
                               int clientY,
                               const ViewportLayout& layout,
                               bool floatingBallExpanded = false);

// Inverse mapping from normalized remote coordinates [0, 1] x [0, 1] back to
// client-space coordinates inside videoRect.
QPointF mapNormalizedRemoteToClient(qreal normX, qreal normY, const QRect& videoRect);

// Logical (Qt dp) helper geometry derived from parent window logical rect.
QRect topControlBarLogicalRect(const QRect& parentLogicalRect);
QRect floatingBallLogicalRect(const QRect& parentLogicalRect, bool expanded);
QPoint floatingMenuAnchorLogical(const QRect& parentLogicalRect);

} // namespace StreamViewportGeometry
