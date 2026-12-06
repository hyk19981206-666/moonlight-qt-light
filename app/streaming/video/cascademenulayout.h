#pragma once

#include <QPoint>
#include <QPolygon>
#include <QRect>
#include <QSize>
#include <QtGlobal>

namespace CascadeMenuLayout {

// Logical dp constants for the 2-level cascade stream menu and light desktop theme.
inline constexpr int kPrimaryWidthDp = 256;
inline constexpr int kSubmenuWidthDp = 284;
inline constexpr int kRowHeightDp = 32;
inline constexpr int kMenuRadiusDp = 8;
inline constexpr int kPanelGapDp = 6;
inline constexpr int kEdgeMarginDp = 4;
inline constexpr int kPrimaryMaxHeightDp = 480;
inline constexpr int kSubmenuMaxHeightDp = 460;

struct Input {
    // Desired top-left logical position for the primary panel.
    QPoint anchorLogical;
    // Target screen clamping bounds in Qt global logical coordinates:
    // - Windowed mode: screen->availableGeometry() (respects taskbar)
    // - Fullscreen mode: screen->geometry() (full display)
    // May contain negative coordinates on multi-monitor setups (e.g. left/top secondary screen).
    QRect boundsRect;

    // Unclipped content sizes (without outer shadow margin).
    QSize primaryContentSize { kPrimaryWidthDp, 360 };
    bool hasSubmenu = false;
    QSize submenuContentSize { kSubmenuWidthDp, 320 };

    // Y offset and height of the triggering row inside the primary panel (logical dp).
    int activeParentRowTopInPrimary = 6;
    int activeParentRowHeight = kRowHeightDp;

    // Placement tuning.
    bool preferSubmenuRight = true;
    int panelGap = kPanelGapDp;
    int edgeMargin = kEdgeMarginDp;
    int primaryMaxHeight = kPrimaryMaxHeightDp;
    int submenuMaxHeight = kSubmenuMaxHeightDp;
};

struct Result {
    // Content rects (excluding any outer drop-shadow window margin) in Qt logical coordinates.
    QRect primaryRect;
    QRect submenuRect;

    bool hasSubmenu = false;
    bool submenuOnLeft = false;
    bool primaryScrollable = false;
    bool submenuScrollable = false;

    int primaryContentHeight = 0;
    int submenuContentHeight = 0;

    // Safe mouse-transition corridor from the active primary row to the submenu panel
    // so diagonal pointer travel across the gap does not prematurely dismiss/switch.
    QPolygon hoverBridgePolygon;
};

// Computes anti-clipping global logical rects for the primary and optional secondary
// cascade menu panels within boundsRect.
Result compute(const Input& input);

// Returns true if globalPos lies inside the safe hover corridor between the primary
// triggering row and the open submenu panel (including the inter-panel gap).
bool isPointInHoverBridge(const QPoint& globalPos, const Result& layout, int gapTolerancePx = 4);

} // namespace CascadeMenuLayout
