#include "streamnetworkoverlaywindow.h"

#include <QColor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPen>
#include <QScreen>
#include <QSurfaceFormat>

namespace {
inline constexpr int kMinOverlayWidthDp = 96;
inline constexpr int kMinOverlayHeightDp = 136;
inline constexpr int kOverlayMarginDp = 12;
inline constexpr int kPaddingX = 8;
inline constexpr int kPaddingY = 8;
inline constexpr int kLineSpacing = 3;
} // namespace

StreamNetworkOverlayWindow::StreamNetworkOverlayWindow(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode), m_WindowMode(windowMode)
{
    Q_ASSERT(m_WindowMode != OverlayWindowMode::WaylandSubsurface || parent != nullptr);
    setFlags(OverlayWindowPolicy::flags(m_WindowMode, /*transparentForInput=*/true));

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    m_MonoFont.setFamily(QStringLiteral("Consolas"));
    m_MonoFont.setPixelSize(11);
    m_MonoFont.setWeight(QFont::Normal);

    // Initialize with em-dash fallbacks so no blank flash occurs before first sample.
    m_Display = StreamNetworkMetrics::formatSnapshot({});
}

StreamNetworkOverlayWindow::~StreamNetworkOverlayWindow()
{
    hideOverlay();
}

QSize StreamNetworkOverlayWindow::computeOverlaySize() const
{
    const QFontMetrics fm(m_MonoFont);
    const QStringList lines = m_Display.lines();
    int maxLineW = 0;
    for (const QString& line : lines) {
        maxLineW = qMax(maxLineW, fm.horizontalAdvance(line));
    }
    const int lineH = qMax(14, fm.height());
    const int contentW = maxLineW + kPaddingX * 2;
    const int contentH = lines.size() * lineH + qMax(0, lines.size() - 1) * kLineSpacing + kPaddingY * 2;
    return QSize(qMax(kMinOverlayWidthDp, contentW), qMax(kMinOverlayHeightDp, contentH));
}

QRect StreamNetworkOverlayWindow::computeOverlayRect(const QRect& videoLogicalRect) const
{
    if (!videoLogicalRect.isValid() || videoLogicalRect.width() <= 0 || videoLogicalRect.height() <= 0) {
        return {};
    }
    const QSize sz = computeOverlaySize();
    const int x = qMax(videoLogicalRect.left() + 4,
                       videoLogicalRect.right() - sz.width() - kOverlayMarginDp + 1);
    const int y = qMax(videoLogicalRect.top() + 4,
                       videoLogicalRect.bottom() - sz.height() - kOverlayMarginDp + 1);
    return QRect(x, y, qMin(sz.width(), videoLogicalRect.width()),
                 qMin(sz.height(), videoLogicalRect.height()));
}

void StreamNetworkOverlayWindow::setMetricsDisplay(const StreamNetworkMetrics::FormattedDisplay& display)
{
    if (m_Display == display) {
        return;
    }
    m_Display = display;
    if (isOverlayVisible()) {
        const QRect nextRect = computeOverlayRect(m_VideoLogicalRect);
        if (nextRect.isValid() && nextRect != geometry()) {
            setGeometry(nextRect);
        }
        requestOverlayPaint();
    }
}

void StreamNetworkOverlayWindow::requestOverlayPaint()
{
    ++m_RequestedPaintVersion;
    QPaintDeviceWindow::update();
}

bool StreamNetworkOverlayWindow::needsEventProcessing() const
{
    return isOverlayVisible() && isVisible() && windowState() != Qt::WindowMinimized &&
           m_RequestedPaintVersion != m_PaintedVersion;
}

void StreamNetworkOverlayWindow::repositionTo(const QRect& videoLogicalRect)
{
    m_VideoLogicalRect = videoLogicalRect;
    const QRect targetRect = computeOverlayRect(videoLogicalRect);
    if (!targetRect.isValid()) {
        return;
    }
    if (!OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)) {
        if (QScreen* s = QGuiApplication::screenAt(targetRect.center())) {
            if (screen() != s) {
                setScreen(s);
            }
        }
    }
    if (targetRect != geometry()) {
        setGeometry(targetRect);
        if (isOverlayVisible()) {
            requestOverlayPaint();
        }
    }
}

void StreamNetworkOverlayWindow::showOverlay(const QRect& videoLogicalRect)
{
    repositionTo(videoLogicalRect);
    const bool showing = !isOverlayVisible() || !isVisible();
    m_OverlayVisible.store(true, std::memory_order_release);
    if (!isVisible()) {
        // Apply WS_EX_NOACTIVATE/TRANSPARENT before the first Windows show.
        OverlayWindowPolicy::applyClickThroughStyle(this);
        show();
#ifndef Q_OS_WIN32
        raise();
#endif
    }
    if (showing) {
        requestOverlayPaint();
    }
}

void StreamNetworkOverlayWindow::hideOverlay()
{
    m_OverlayVisible.store(false, std::memory_order_release);
    if (isVisible()) {
        hide();
    }
}

void StreamNetworkOverlayWindow::paintOverlay(QPainter& p)
{
    if (!p.isActive()) {
        return;
    }
    const auto version = m_RequestedPaintVersion;
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int w = width();
    const int h = height();

    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(0, 0, w, h, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    // Dark translucent rounded card matching 27_stream_network_overlay.png & UuNetworkOverlayCard.qml
    p.setBrush(QColor(0x1B, 0x1F, 0x26, 184));
    p.setPen(QPen(QColor(0xFF, 0xFF, 0xFF, 36), 1.0));
    p.drawRoundedRect(QRectF(0.5, 0.5, w - 1.0, h - 1.0), 4.0, 4.0);

    p.setFont(m_MonoFont);
    p.setPen(QColor(0xFF, 0xFF, 0xFF, 240));
    const QFontMetrics fm(m_MonoFont);
    const int lineH = qMax(14, fm.height());
    const QStringList lines = m_Display.lines();
    int y = kPaddingY;
    for (const QString& line : lines) {
        p.drawText(QRect(kPaddingX, y, w - kPaddingX * 2, lineH),
                   Qt::AlignVCenter | Qt::AlignLeft, line);
        y += lineH + kLineSpacing;
    }
    m_PaintedVersion = version;
}
