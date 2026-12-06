#include "overlaymenubutton.h"
#include "streamviewportgeometry.h"
#include "uuiconrenderer.h"

#include <QGuiApplication>
#include <QScreen>
#include <QPainterPath>
#include <QStyleHints>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QInputDevice>
#endif

#ifdef Q_OS_DARWIN
#include "overlayeventmonitor_mac.h"
#endif

#ifdef HAVE_LINUX_DISPLAY_EVENT_MONITOR
#include "overlayeventmonitor_linux.h"
#endif

#ifdef Q_OS_WIN32
#include <windows.h>
#include <commctrl.h>
#endif

namespace {
QPoint interactionPosition(QMouseEvent* event, const QWindow* window, OverlayWindowMode windowMode)
{
    if (OverlayWindowPolicy::usesParentCoordinates(windowMode)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return window->position() + event->position().toPoint();
#else
        return window->position() + event->pos();
#endif
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->globalPosition().toPoint();
#else
    return event->globalPos();
#endif
}

bool mouseEventComesFromTouch(QMouseEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->pointingDevice() &&
           event->pointingDevice()->type() == QInputDevice::DeviceType::TouchScreen;
#else
    return event->source() != Qt::MouseEventNotSynthesized;
#endif
}
}

#ifdef Q_OS_WIN32
struct OverlayMenuButton::NativeEventMonitor
{
    using SetWindowSubclassFn = BOOL (WINAPI *)(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR);
    using RemoveWindowSubclassFn = BOOL (WINAPI *)(HWND, SUBCLASSPROC, UINT_PTR);
    using DefSubclassProcFn = LRESULT (WINAPI *)(HWND, UINT, WPARAM, LPARAM);

    struct SubclassApis
    {
        SubclassApis()
        {
            module = LoadLibraryW(L"comctl32.dll");
            if (!module) {
                return;
            }
            setWindowSubclass = reinterpret_cast<SetWindowSubclassFn>(
                    GetProcAddress(module, "SetWindowSubclass"));
            removeWindowSubclass = reinterpret_cast<RemoveWindowSubclassFn>(
                    GetProcAddress(module, "RemoveWindowSubclass"));
            defSubclassProc = reinterpret_cast<DefSubclassProcFn>(
                    GetProcAddress(module, "DefSubclassProc"));
        }

        bool available() const
        {
            return setWindowSubclass && removeWindowSubclass && defSubclassProc;
        }

        HMODULE module = nullptr;
        SetWindowSubclassFn setWindowSubclass = nullptr;
        RemoveWindowSubclassFn removeWindowSubclass = nullptr;
        DefSubclassProcFn defSubclassProc = nullptr;
    };

    explicit NativeEventMonitor(OverlayMenuButton* owner) : owner(owner) {}

    ~NativeEventMonitor()
    {
        detach();
    }

    static SubclassApis& apis()
    {
        static SubclassApis value;
        return value;
    }

    static bool shouldWakeForMessage(UINT message)
    {
        if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
                (message >= 0x0241 && message <= 0x0253)) {
            return true;
        }

        switch (message) {
        case WM_MOUSEHOVER:
        case WM_MOUSELEAVE:
        case WM_NCMOUSEMOVE:
        case WM_NCMOUSEHOVER:
        case WM_NCMOUSELEAVE:
        case WM_CAPTURECHANGED:
        case WM_TOUCH:
        case WM_GESTURE:
        case WM_GESTURENOTIFY:
        case WM_PAINT:
        case WM_SHOWWINDOW:
        case WM_WINDOWPOSCHANGED:
        case WM_DPICHANGED:
            return true;
        default:
            return false;
        }
    }

    static LRESULT CALLBACK subclassProc(HWND hwnd, UINT message,
                                         WPARAM wParam, LPARAM lParam,
                                         UINT_PTR, DWORD_PTR refData)
    {
        auto* monitor = reinterpret_cast<NativeEventMonitor*>(refData);
        if (monitor && monitor->owner && shouldWakeForMessage(message)) {
            monitor->owner->requestEventProcessing();
        }

        if (message == WM_NCDESTROY && monitor) {
            monitor->hwnd = nullptr;
        }

        return apis().defSubclassProc(hwnd, message, wParam, lParam);
    }

    bool attach(HWND newHwnd)
    {
        if (hwnd == newHwnd && hwnd != nullptr) {
            return true;
        }

        detach();
        if (!newHwnd || !apis().available()) {
            return false;
        }

        if (!apis().setWindowSubclass(newHwnd, subclassProc, kSubclassId,
                                      reinterpret_cast<DWORD_PTR>(this))) {
            return false;
        }

        hwnd = newHwnd;
        return true;
    }

    void detach()
    {
        if (hwnd && apis().available()) {
            apis().removeWindowSubclass(hwnd, subclassProc, kSubclassId);
        }
        hwnd = nullptr;
    }

    bool isAttached() const { return hwnd != nullptr; }

    static constexpr UINT_PTR kSubclassId = 0x4D4C4F42; // "MLOB"
    OverlayMenuButton* owner;
    HWND hwnd = nullptr;
};
#endif

OverlayMenuButton::OverlayMenuButton(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode), m_Hovered(false), m_ButtonVisible(false),
      m_Dragging(false), m_InputSource(InputSource::None), m_TouchPointId(-1),
      m_NormalizedPosition(m_PositionStore.load()), m_WindowMode(windowMode)
{
    Q_ASSERT(m_WindowMode != OverlayWindowMode::WaylandSubsurface || parent != nullptr);
    setFlags(OverlayWindowPolicy::flags(m_WindowMode));

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    setOpacity(0.35);
}

OverlayMenuButton::~OverlayMenuButton()
{
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    m_NativeEventMonitor.reset();
#endif
}

void OverlayMenuButton::setEventWakeCallback(EventWakeCallback cb)
{
    std::lock_guard<std::mutex> lock(m_EventWakeCallbackMutex);
    m_EventWakeCallback = std::move(cb);
}

bool OverlayMenuButton::needsEventProcessing() const
{
    if (!m_ButtonVisible.load(std::memory_order_acquire)) {
        return false;
    }

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    // Keep pumping throughout a gesture even if the native monitor misses the
    // next motion/release. Only an idle button can rely on native wakeups.
    // If native monitoring is unavailable, retain continuous processing.
    return m_InputSource != InputSource::None || !m_NativeEventMonitor ||
           !m_NativeEventMonitor->isAttached() || m_EventWakeState.isPending();
#else
    return true;
#endif
}

void OverlayMenuButton::beginEventProcessing()
{
    m_EventWakeState.take();
}

void OverlayMenuButton::finishEventProcessing()
{
#ifdef HAVE_LINUX_DISPLAY_EVENT_MONITOR
    if (m_NativeEventMonitor) {
        m_NativeEventMonitor->finishEventProcessing();
    }
#endif
}

void OverlayMenuButton::requestEventProcessing()
{
    if (!m_ButtonVisible.load(std::memory_order_acquire)) {
        return;
    }

    if (m_EventWakeState.request()) {
        std::lock_guard<std::mutex> lock(m_EventWakeCallbackMutex);
        if (m_ButtonVisible.load(std::memory_order_acquire) && m_EventWakeCallback) {
            m_EventWakeCallback();
        }
    }
}

void OverlayMenuButton::requestButtonUpdate()
{
    requestEventProcessing();
    requestUpdate();
}

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
void OverlayMenuButton::ensureNativeEventMonitor()
{
    if (!m_NativeEventMonitor) {
#if defined(Q_OS_WIN32)
        m_NativeEventMonitor = std::make_unique<NativeEventMonitor>(this);
#elif defined(Q_OS_DARWIN)
        m_NativeEventMonitor = std::make_unique<MacOverlayEventMonitor>([this]() {
            requestEventProcessing();
        });
#elif defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
        m_NativeEventMonitor = std::make_unique<LinuxDisplayEventMonitor>([this]() {
            requestEventProcessing();
        });
#endif
    }

#ifdef Q_OS_WIN32
    const auto nativeWindow = reinterpret_cast<HWND>(winId());
#elif defined(Q_OS_DARWIN)
    void* nativeWindow = reinterpret_cast<void*>(winId());
#elif defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    const auto nativeWindow = static_cast<std::uintptr_t>(winId());
#endif
    if (!m_NativeEventMonitor->attach(nativeWindow)) {
        qWarning("Failed to monitor native overlay button events; using continuous Qt event processing");
    }
}

void OverlayMenuButton::detachNativeEventMonitor()
{
    if (m_NativeEventMonitor) {
        m_NativeEventMonitor->detach();
    }
}
#endif

void OverlayMenuButton::setFullscreenEdgeMode(bool enabled)
{
    if (m_FullscreenEdgeMode == enabled) {
        return;
    }
    m_FullscreenEdgeMode = enabled;
    m_Expanded = false;
    if (m_ParentGeometry.isValid()) {
        repositionTo(m_ParentGeometry.x(), m_ParentGeometry.y(),
                     m_ParentGeometry.width(), m_ParentGeometry.height());
    }
}

void OverlayMenuButton::setExpanded(bool expanded)
{
    if (!m_FullscreenEdgeMode) {
        return;
    }
    const bool effective = expanded || m_MenuOpen;
    if (m_Expanded == effective) {
        return;
    }
    m_Expanded = effective;
    setOpacity(m_Expanded ? 0.94 : 0.72);
    if (m_ParentGeometry.isValid()) {
        const QRect targetRect = StreamViewportGeometry::floatingBallLogicalRect(
            m_ParentGeometry, m_Expanded);
        if (targetRect.isValid() && targetRect != geometry()) {
            setGeometry(targetRect);
        }
    }
    requestButtonUpdate();
}

void OverlayMenuButton::setMenuOpenState(bool open)
{
    if (m_MenuOpen == open) {
        return;
    }
    m_MenuOpen = open;
    if (m_FullscreenEdgeMode) {
        setExpanded(m_MenuOpen || m_Hovered);
    }
    requestButtonUpdate();
}

void OverlayMenuButton::repositionTo(int parentX, int parentY, int parentW, int parentH)
{
    const QRect newParentGeometry(parentX, parentY, parentW, parentH);
    const QRect previousParentGeometry = m_ParentGeometry;
    const QPoint previousPosition = position();
    m_ParentGeometry = newParentGeometry;

    if (m_FullscreenEdgeMode) {
        const QRect edgeRect = StreamViewportGeometry::floatingBallLogicalRect(
            m_ParentGeometry, m_Expanded);
        if (edgeRect.isValid()) {
            setGeometry(edgeRect);
        }
        setOpacity(m_Expanded ? 0.92 : 0.65);
        if (m_ButtonVisible.load(std::memory_order_acquire)) {
            requestEventProcessing();
        }
        return;
    }

    QPoint newPosition;
    if (m_InputSource != InputSource::None) {
        const QPoint parentTranslation = previousParentGeometry.isValid()
                ? m_ParentGeometry.topLeft() - previousParentGeometry.topLeft()
                : QPoint();
        newPosition = OverlayButtonPlacement::clamp(
                previousPosition + parentTranslation,
                m_ParentGeometry,
                QSize(kButtonSize, kButtonSize),
                kMargin);
        // Keep the active drag origin aligned with any parent movement or
        // resize so the next pointer event cannot jump back to stale bounds.
        m_WindowPositionAtPress += newPosition - previousPosition;
    }
    else if (m_NormalizedPosition) {
        newPosition = OverlayButtonPlacement::resolve(
                *m_NormalizedPosition,
                m_ParentGeometry,
                QSize(kButtonSize, kButtonSize),
                kMargin);
    }
    else {
        newPosition = OverlayButtonPlacement::defaultPosition(
                m_ParentGeometry, QSize(kButtonSize, kButtonSize), kMargin);
    }

    setGeometry(QRect(clampToParent(newPosition), QSize(kButtonSize, kButtonSize)));
    if (m_ButtonVisible.load(std::memory_order_acquire)) {
        requestEventProcessing();
    }
}

void OverlayMenuButton::showButton(int parentX, int parentY, int parentW, int parentH)
{
    repositionTo(parentX, parentY, parentW, parentH);
    m_ButtonVisible.store(true, std::memory_order_release);
    show();
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    ensureNativeEventMonitor();
#endif
    raise();
    requestButtonUpdate();
}

void OverlayMenuButton::hideButton()
{
    cancelInteraction();
    m_ButtonVisible.store(false, std::memory_order_release);
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    detachNativeEventMonitor();
#endif
    m_EventWakeState.clear();
    unsetCursor();
    hide();
}

bool OverlayMenuButton::handleExternalMousePress(const QPoint& globalPosition)
{
    if (!m_ButtonVisible.load(std::memory_order_acquire) || !geometry().contains(globalPosition)) {
        return false;
    }

    if (m_InputSource == InputSource::None) {
        beginInteraction(InputSource::Mouse, globalPosition);
    }
    return m_InputSource == InputSource::Mouse;
}

bool OverlayMenuButton::handleExternalMouseMove(const QPoint& globalPosition, bool leftButtonDown)
{
    if (m_InputSource != InputSource::Mouse) {
        return false;
    }

    if (leftButtonDown) {
        updateInteraction(globalPosition);
    } else {
        cancelInteraction();
    }
    return true;
}

bool OverlayMenuButton::handleExternalMouseRelease(const QPoint& globalPosition)
{
    if (m_InputSource != InputSource::Mouse) {
        return false;
    }

    finishInteraction(globalPosition);
    return true;
}

bool OverlayMenuButton::handleExternalTouchPress(qint64 touchId, const QPoint& globalPosition)
{
    if (!m_ButtonVisible.load(std::memory_order_acquire) || !geometry().contains(globalPosition) ||
        m_InputSource != InputSource::None) {
        return false;
    }

    m_ExternalTouchId = touchId;
    beginInteraction(InputSource::Touch, globalPosition);
    return true;
}

bool OverlayMenuButton::handleExternalTouchMove(qint64 touchId, const QPoint& globalPosition)
{
    if (m_InputSource != InputSource::Touch || m_ExternalTouchId != touchId) {
        return false;
    }

    updateInteraction(globalPosition);
    return true;
}

bool OverlayMenuButton::handleExternalTouchRelease(qint64 touchId, const QPoint& globalPosition)
{
    if (m_InputSource != InputSource::Touch || m_ExternalTouchId != touchId) {
        return false;
    }

    finishInteraction(globalPosition);
    return true;
}

QPoint OverlayMenuButton::clampToParent(const QPoint& position) const
{
    return OverlayButtonPlacement::clamp(
            position, m_ParentGeometry, QSize(kButtonSize, kButtonSize), kMargin);
}

void OverlayMenuButton::beginInteraction(InputSource source, const QPoint& globalPosition)
{
    if (m_InputSource != InputSource::None) {
        return;
    }

    m_InputSource = source;
    m_Dragging = false;
    m_PressGlobalPosition = globalPosition;
    m_WindowPositionAtPress = position();
}

void OverlayMenuButton::updateInteraction(const QPoint& globalPosition)
{
    if (m_InputSource == InputSource::None) {
        return;
    }

    if (m_FullscreenEdgeMode) {
        // Fullscreen edge floating ball stays pinned to the top-left edge.
        return;
    }

    const QPoint delta = globalPosition - m_PressGlobalPosition;
    if (!m_Dragging &&
            delta.manhattanLength() >= QGuiApplication::styleHints()->startDragDistance()) {
        m_Dragging = true;
        setCursor(Qt::ClosedHandCursor);
    }

    if (m_Dragging) {
        const QPoint targetPosition = clampToParent(m_WindowPositionAtPress + delta);
        if (targetPosition != position()) {
            setPosition(targetPosition);
        }
    }
}

void OverlayMenuButton::finishInteraction(const QPoint& globalPosition)
{
    if (m_InputSource == InputSource::None) {
        return;
    }

    const InputSource source = m_InputSource;
    const bool dragged = m_Dragging;
    const bool activate = !m_Dragging && geometry().contains(globalPosition);

    if (dragged && m_ParentGeometry.isValid()) {
        m_NormalizedPosition = OverlayButtonPlacement::normalize(
                position(), m_ParentGeometry, QSize(kButtonSize, kButtonSize), kMargin);
        if (!m_PositionStore.save(*m_NormalizedPosition)) {
            qWarning("Failed to save the device-local overlay button position");
        }
    }

    cancelInteraction();

    if (activate && m_ClickCallback) {
        if (m_FullscreenEdgeMode && m_ParentGeometry.isValid()) {
            // Anchor fullscreen menu at (52, 4) dp relative to the stream screen.
            m_ClickCallback(StreamViewportGeometry::floatingMenuAnchorLogical(m_ParentGeometry),
                            false);
        } else {
            // Touch input has no reliable QCursor position, so it must not use
            // mouse-hover auto-close checks after opening the menu.
            m_ClickCallback(globalPosition, source == InputSource::Mouse);
        }
    }
}

void OverlayMenuButton::cancelInteraction()
{
    const bool wasTouch = m_InputSource == InputSource::Touch;
    m_InputSource = InputSource::None;
    m_TouchPointId = -1;
    m_ExternalTouchId = -1;
    m_Dragging = false;

    if (wasTouch) {
        // Touch input has no hover state after the finger is released.
        m_Hovered = false;
        setOpacity(0.35);
        requestButtonUpdate();
    }

    if (m_Hovered) {
        setCursor(Qt::OpenHandCursor);
    }
    else {
        unsetCursor();
    }
}

void OverlayMenuButton::drawCrescentMoon(QPainter& p, qreal cx, qreal cy, qreal radius)
{
    // Crescent moon: full circle minus an offset circle
    QPainterPath moonPath;
    moonPath.addEllipse(QPointF(cx, cy), radius, radius);

    QPainterPath cutout;
    cutout.addEllipse(QPointF(cx + radius * 0.5, cy - radius * 0.25), radius * 0.78, radius * 0.82);

    QPainterPath crescent = moonPath.subtracted(cutout);

    // Soft golden glow
    QColor moonColor = m_Hovered ? QColor(255, 235, 140) : QColor(230, 215, 150);
    p.fillPath(crescent, moonColor);
}

void OverlayMenuButton::paintOverlay(QPainter& p)
{
    p.setRenderHint(QPainter::Antialiasing);

    int w = width();
    int h = height();

    // Clear to transparent
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(0, 0, w, h, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    if (m_FullscreenEdgeMode) {
        if (!m_Expanded) {
            // Collapsed 12x44 dp left-edge translucent pill flush with screen edge.
            QPainterPath pill;
            pill.addRoundedRect(QRectF(-6.0, 1.0, w + 5.0, h - 2.0), 6.0, 6.0);
            p.fillPath(pill, QColor(0xFF, 0xFF, 0xFF, 224));
            p.setPen(QPen(QColor(0xD5, 0xD9, 0xDF, 210), 1.0));
            p.drawPath(pill);

            // Centered vertical accent grip indicator (3x20 dp).
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x3B, 0x7E, 0xEF, 220));
            p.drawRoundedRect(QRectF((w - 3.0) / 2.0 + 1.0, (h - 20.0) / 2.0, 3.0, 20.0), 1.5, 1.5);
        } else {
            // Expanded 44x44 dp rounded white control-center floating ball.
            QPainterPath card;
            card.addRoundedRect(QRectF(1.0, 1.0, w - 2.0, h - 2.0), 12.0, 12.0);
            const QColor fill = m_MenuOpen ? QColor(0xDE, 0xEF, 0xFF, 246)
                                           : QColor(0xFF, 0xFF, 0xFF, 244);
            const QColor border = m_MenuOpen ? QColor(0x3B, 0x7E, 0xEF, 240)
                                             : QColor(0xD5, 0xD9, 0xDF, 230);
            p.fillPath(card, fill);
            p.setPen(QPen(border, 1.0));
            p.drawPath(card);

            const QColor iconColor = m_MenuOpen ? QColor(0x3B, 0x7E, 0xEF)
                                                : QColor(0x19, 0x1A, 0x1C);
            UuIconRenderer::drawSvgIcon(
                p,
                UuIconRenderer::uuIconPath(QStringLiteral("control-center")),
                QRect((w - 20) / 2, (h - 20) / 2, 20, 20),
                iconColor);
        }
        return;
    }

    qreal cx = w / 2.0;
    qreal cy = h / 2.0;
    qreal bgRadius = qMin(w, h) / 2.0 - 1.0;

    // Circular dark background
    QPainterPath bgCircle;
    bgCircle.addEllipse(QPointF(cx, cy), bgRadius, bgRadius);

    QColor bgColor = m_Hovered ? QColor(35, 40, 75, 230) : QColor(20, 24, 50, 200);
    p.fillPath(bgCircle, bgColor);

    // Subtle border
    QColor borderColor = m_Hovered ? QColor(120, 150, 230, 150) : QColor(70, 85, 150, 80);
    p.setPen(QPen(borderColor, 1.0));
    p.drawPath(bgCircle);

    // Draw crescent moon centered in the background
    qreal moonR = bgRadius * 0.55;
    drawCrescentMoon(p, cx, cy, moonR);
}

void OverlayMenuButton::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_InputSource == InputSource::None) {
        beginInteraction(mouseEventComesFromTouch(event) ? InputSource::Touch : InputSource::Mouse,
                         interactionPosition(event, this, m_WindowMode));
        event->accept();
    }
}

void OverlayMenuButton::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_Hovered) {
        m_Hovered = true;
        if (m_FullscreenEdgeMode) {
            setExpanded(true);
        } else {
            setOpacity(0.95);
            requestButtonUpdate();
        }
    }

    if (m_InputSource == InputSource::None) {
        setCursor(m_FullscreenEdgeMode ? Qt::PointingHandCursor : Qt::OpenHandCursor);
        return;
    }

    if (!(event->buttons() & Qt::LeftButton)) {
        // A cancelled touch sequence may not produce a synthesized mouse
        // release. Clear the state as soon as the button mask says it ended.
        cancelInteraction();
        return;
    }

    updateInteraction(interactionPosition(event, this, m_WindowMode));
    event->accept();
}

void OverlayMenuButton::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_InputSource == InputSource::None) {
        return;
    }

    finishInteraction(interactionPosition(event, this, m_WindowMode));
    event->accept();
}

void OverlayMenuButton::touchEvent(QTouchEvent* event)
{
    if (event->type() == QEvent::TouchCancel) {
        cancelInteraction();
        event->accept();
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const auto points = event->points();
    if (points.isEmpty()) {
        if (event->type() == QEvent::TouchEnd && m_InputSource == InputSource::Touch) {
            cancelInteraction();
        }
        event->accept();
        return;
    }

    if (event->type() == QEvent::TouchBegin && m_InputSource == InputSource::None) {
        m_TouchPointId = points.first().id();
        const QPoint position = OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)
                                    ? this->position() + points.first().position().toPoint()
                                    : points.first().globalPosition().toPoint();
        beginInteraction(InputSource::Touch, position);
    }

    bool foundTrackedPoint = false;
    for (const auto& point : points) {
        if (point.id() != m_TouchPointId) {
            continue;
        }

        foundTrackedPoint = true;
        const QPoint globalPosition = OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)
                                          ? position() + point.position().toPoint()
                                          : point.globalPosition().toPoint();
        if (point.state() == QEventPoint::Released) {
            finishInteraction(globalPosition);
        }
        else if (event->type() == QEvent::TouchUpdate) {
            updateInteraction(globalPosition);
        }
        else if (event->type() == QEvent::TouchEnd) {
            finishInteraction(globalPosition);
        }
        break;
    }
    if (event->type() == QEvent::TouchEnd &&
            !foundTrackedPoint && m_InputSource == InputSource::Touch) {
        cancelInteraction();
    }
#else
    const auto points = event->touchPoints();
    if (points.isEmpty()) {
        if (event->type() == QEvent::TouchEnd && m_InputSource == InputSource::Touch) {
            cancelInteraction();
        }
        event->accept();
        return;
    }

    if (event->type() == QEvent::TouchBegin && m_InputSource == InputSource::None) {
        m_TouchPointId = points.first().id();
        const QPoint position = OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)
                                    ? this->position() + points.first().pos().toPoint()
                                    : points.first().screenPos().toPoint();
        beginInteraction(InputSource::Touch, position);
    }

    bool foundTrackedPoint = false;
    for (const auto& point : points) {
        if (point.id() != m_TouchPointId) {
            continue;
        }

        foundTrackedPoint = true;
        const QPoint globalPosition = OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)
                                          ? position() + point.pos().toPoint()
                                          : point.screenPos().toPoint();
        if (point.state() == Qt::TouchPointReleased) {
            finishInteraction(globalPosition);
        }
        else if (event->type() == QEvent::TouchUpdate) {
            updateInteraction(globalPosition);
        }
        else if (event->type() == QEvent::TouchEnd) {
            finishInteraction(globalPosition);
        }
        break;
    }
    if (event->type() == QEvent::TouchEnd &&
            !foundTrackedPoint && m_InputSource == InputSource::Touch) {
        cancelInteraction();
    }
#endif

    // Accepting the native touch sequence prevents Qt from also synthesizing
    // a duplicate mouse interaction for the same finger.
    event->accept();
}

bool OverlayMenuButton::event(QEvent* ev)
{
    if (ev->type() == QEvent::Enter && m_FullscreenEdgeMode) {
        m_Hovered = true;
        setExpanded(true);
    }
    else if (ev->type() == QEvent::Leave) {
        m_Hovered = false;
        if (m_FullscreenEdgeMode) {
            if (m_InputSource == InputSource::None && !m_MenuOpen) {
                setExpanded(false);
            }
        } else {
            setOpacity(0.35);
            requestButtonUpdate();
        }
    }
    else if (ev->type() == QEvent::UngrabMouse && m_InputSource == InputSource::Mouse) {
        cancelInteraction();
    }
    return QRasterWindow::event(ev);
}
