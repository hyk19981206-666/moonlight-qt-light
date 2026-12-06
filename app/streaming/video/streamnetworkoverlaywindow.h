#pragma once

#include "overlayrasterwindow.h"
#include "overlaywindowpolicy.h"
#include "streamnetworkmetrics.h"

#include <QFont>
#include <QRect>
#include <atomic>

/**
 * StreamNetworkOverlayWindow - Compact click-through network status overlay
 * anchored to the bottom-right corner of the streaming video area.
 *
 * Reference dimensions: 96x136 dp (expands minimally if text needs more width),
 * dark translucent rounded surface, compact monospace white lines, strictly
 * WS_EX_TRANSPARENT | WS_EX_NOACTIVATE on Windows so mouse clicks pass straight
 * through to the streaming session. Coexists independently with Moonlight's
 * native Ctrl+Alt+Shift+S detailed performance overlay.
 */
class StreamNetworkOverlayWindow : public OverlayRasterWindow
{
    Q_OBJECT

public:
    explicit StreamNetworkOverlayWindow(QWindow* parent = nullptr,
                                        OverlayWindowMode windowMode = OverlayWindowMode::Detached);
    ~StreamNetworkOverlayWindow() override;

    void setMetricsDisplay(const StreamNetworkMetrics::FormattedDisplay& display);
    void showOverlay(const QRect& videoLogicalRect);
    void repositionTo(const QRect& videoLogicalRect);
    void hideOverlay();

    bool isOverlayVisible() const { return m_OverlayVisible.load(std::memory_order_acquire); }
    bool needsEventProcessing() const;

protected:
    void paintOverlay(QPainter& painter) override;

private:
    void requestOverlayPaint();
    QSize computeOverlaySize() const;
    QRect computeOverlayRect(const QRect& videoLogicalRect) const;

    OverlayWindowMode m_WindowMode;
    std::atomic_bool m_OverlayVisible { false };
    uint64_t m_RequestedPaintVersion = 0;
    uint64_t m_PaintedVersion = 0;
    QRect m_VideoLogicalRect;
    StreamNetworkMetrics::FormattedDisplay m_Display;
    QFont m_MonoFont;
};
