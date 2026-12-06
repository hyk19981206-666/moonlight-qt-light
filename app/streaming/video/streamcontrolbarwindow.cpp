#include "streamcontrolbarwindow.h"
#include "streamviewportgeometry.h"
#include "uuiconrenderer.h"

#include <QColor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QStyleHints>
#include <QSurfaceFormat>

#ifdef Q_OS_WIN32
#include <windows.h>
#include <commctrl.h>
#endif

namespace OverlayWindowPolicy {

void attachNativeOwner(QWindow* overlayWindow, void* nativeOwnerWindow)
{
#ifdef Q_OS_WIN32
    if (!overlayWindow || !nativeOwnerWindow) {
        return;
    }
    const WId wid = overlayWindow->winId();
    if (!wid) {
        return;
    }
    HWND overlayHwnd = reinterpret_cast<HWND>(wid);
    HWND ownerHwnd = reinterpret_cast<HWND>(nativeOwnerWindow);
    if (!overlayHwnd || !ownerHwnd || !IsWindow(ownerHwnd)) {
        return;
    }

    if (GetWindow(overlayHwnd, GW_OWNER) != ownerHwnd) {
        SetWindowLongPtrW(overlayHwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(ownerHwnd));
    }
    // Once owned by the streaming HWND, remove WS_EX_TOPMOST so Alt+Tab never
    // leaves a floating topmost ghost above other applications. Windows keeps
    // owned windows strictly above their owner automatically.
    const LONG_PTR exStyle = GetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOPMOST) != 0) {
        SetWindowPos(overlayHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
#else
    Q_UNUSED(overlayWindow)
    Q_UNUSED(nativeOwnerWindow)
#endif
}

void detachNativeOwner(QWindow* overlayWindow)
{
#ifdef Q_OS_WIN32
    if (!overlayWindow) {
        return;
    }
    const WId wid = overlayWindow->winId();
    if (!wid) {
        return;
    }
    HWND overlayHwnd = reinterpret_cast<HWND>(wid);
    if (overlayHwnd && IsWindow(overlayHwnd)) {
        SetWindowLongPtrW(overlayHwnd, GWLP_HWNDPARENT, 0);
    }
#else
    Q_UNUSED(overlayWindow)
#endif
}

void applyClickThroughStyle(QWindow* overlayWindow)
{
#ifdef Q_OS_WIN32
    if (!overlayWindow) {
        return;
    }
    const WId wid = overlayWindow->winId();
    if (!wid) {
        return;
    }
    HWND hwnd = reinterpret_cast<HWND>(wid);
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR desired = exStyle | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    if (desired != exStyle) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, desired);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
#else
    Q_UNUSED(overlayWindow)
#endif
}

} // namespace OverlayWindowPolicy

#ifdef Q_OS_WIN32
struct StreamControlBarWindow::NativeEventMonitor
{
    using SetWindowSubclassFn = BOOL (WINAPI *)(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR);
    using RemoveWindowSubclassFn = BOOL (WINAPI *)(HWND, SUBCLASSPROC, UINT_PTR);
    using DefSubclassProcFn = LRESULT (WINAPI *)(HWND, UINT, WPARAM, LPARAM);

    struct SubclassApis {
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

    explicit NativeEventMonitor(StreamControlBarWindow* owner) : owner(owner) {}
    ~NativeEventMonitor() { detach(); }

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
        if (message == WM_NCHITTEST && monitor && monitor->owner->m_RoundTopCorners) {
            if (HWND ownerHwnd = GetWindow(hwnd, GW_OWNER)) {
                const LRESULT ownerHit = SendMessageW(ownerHwnd, WM_NCHITTEST, wParam, lParam);
                if (ownerHit >= HTLEFT && ownerHit <= HTBOTTOMRIGHT) {
                    // Let the SDL frame handle its existing resize band under the bar.
                    return HTTRANSPARENT;
                }
            }
        }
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

    static constexpr UINT_PTR kSubclassId = 0x4D4C4342; // "MLCB"
    StreamControlBarWindow* owner;
    HWND hwnd = nullptr;
};
#endif

StreamControlBarWindow::StreamControlBarWindow(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode), m_WindowMode(windowMode)
{
    setFlags(OverlayWindowPolicy::flags(m_WindowMode));
    setCursor(Qt::ArrowCursor);

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    m_TitleFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_TitleFont.setPixelSize(13);
    m_TitleFont.setWeight(QFont::Medium);

    m_MetaFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_MetaFont.setPixelSize(12);

    m_MonoFont.setFamily(QStringLiteral("Consolas"));
    m_MonoFont.setPixelSize(12);

    m_ButtonFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_ButtonFont.setPixelSize(12);
    m_ButtonFont.setWeight(QFont::Normal);

    m_SessionTimer.start();
}

StreamControlBarWindow::~StreamControlBarWindow()
{
#ifdef Q_OS_WIN32
    m_NativeEventMonitor.reset();
#endif
}

void StreamControlBarWindow::setHostName(const QString& hostName)
{
    if (m_HostName != hostName) {
        m_HostName = hostName;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setDisplayTarget(const QString& displayTarget)
{
    if (m_DisplayTarget != displayTarget) {
        m_DisplayTarget = displayTarget;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setMicrophoneActive(bool active)
{
    if (m_MicActive != active) {
        m_MicActive = active;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setStreamWindowState(bool maximized, bool fullscreen)
{
    const bool roundTopCorners = !maximized && !fullscreen;
    if (m_Maximized != maximized || m_RoundTopCorners != roundTopCorners) {
        m_Maximized = maximized;
        m_RoundTopCorners = roundTopCorners;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setMenuOpenState(bool open)
{
    if (m_MenuOpen != open) {
        m_MenuOpen = open;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setNetworkSignalColor(const QColor& color)
{
    if (color.isValid() && m_NetworkSignalColor != color) {
        m_NetworkSignalColor = color;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setConnectionElapsedMs(uint64_t elapsedMs)
{
    m_HasExternalElapsed = true;
    m_ExternalElapsedMs = elapsedMs;
    const qint64 sec = static_cast<qint64>(elapsedMs / 1000ULL);
    if (sec != m_LastDisplayedSecond) {
        m_LastDisplayedSecond = sec;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::resetConnectionTimer()
{
    m_SessionTimer.restart();
    m_HasExternalElapsed = false;
    m_ExternalElapsedMs = 0;
    m_LastDisplayedSecond = -1;
    requestBarUpdate();
}

void StreamControlBarWindow::refreshDurationDisplay()
{
    if (!isBarVisible() || m_HasExternalElapsed) {
        return;
    }
    const qint64 sec = m_SessionTimer.elapsed() / 1000;
    if (sec != m_LastDisplayedSecond) {
        m_LastDisplayedSecond = sec;
        requestBarUpdate();
    }
}

void StreamControlBarWindow::setEventWakeCallback(EventWakeCallback cb)
{
    std::lock_guard<std::mutex> lock(m_EventWakeCallbackMutex);
    m_EventWakeCallback = std::move(cb);
}

bool StreamControlBarWindow::needsEventProcessing() const
{
    if (!m_BarVisible.load(std::memory_order_acquire)) {
        return false;
    }
    const bool paintPending = isVisible() && windowState() != Qt::WindowMinimized &&
                              m_RequestedPaintVersion != m_PaintedVersion;
#ifdef Q_OS_WIN32
    return paintPending || m_PressedZone != ButtonZone::None || !m_NativeEventMonitor ||
           !m_NativeEventMonitor->isAttached() || m_EventWakeState.isPending();
#else
    Q_UNUSED(paintPending)
    return true;
#endif
}

void StreamControlBarWindow::beginEventProcessing()
{
    m_EventWakeState.take();
}

void StreamControlBarWindow::requestEventProcessing()
{
    if (!m_BarVisible.load(std::memory_order_acquire)) {
        return;
    }
    if (m_EventWakeState.request()) {
        std::lock_guard<std::mutex> lock(m_EventWakeCallbackMutex);
        if (m_BarVisible.load(std::memory_order_acquire) && m_EventWakeCallback) {
            m_EventWakeCallback();
        }
    }
}

void StreamControlBarWindow::requestBarUpdate()
{
    if (!isBarVisible()) {
        return;
    }
    ++m_RequestedPaintVersion;
    requestEventProcessing();
    QPaintDeviceWindow::update();
}

#ifdef Q_OS_WIN32
void StreamControlBarWindow::ensureNativeEventMonitor()
{
    if (!m_NativeEventMonitor) {
        m_NativeEventMonitor = std::make_unique<NativeEventMonitor>(this);
    }
    m_NativeEventMonitor->attach(reinterpret_cast<HWND>(winId()));
}

void StreamControlBarWindow::detachNativeEventMonitor()
{
    if (m_NativeEventMonitor) {
        m_NativeEventMonitor->detach();
    }
}
#endif

void StreamControlBarWindow::repositionTo(const QRect& parentLogicalRect)
{
    m_ParentGeometry = parentLogicalRect;
    const QRect barRect = StreamViewportGeometry::topControlBarLogicalRect(parentLogicalRect);
    if (barRect.isValid() && barRect != geometry()) {
        setGeometry(barRect);
    }
    if (isBarVisible()) {
        requestBarUpdate();
    }
}

void StreamControlBarWindow::showBar(const QRect& parentLogicalRect)
{
    repositionTo(parentLogicalRect);
    m_BarVisible.store(true, std::memory_order_release);
    if (!isVisible()) {
#ifdef Q_OS_WIN32
        if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
            const auto exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (!(exStyle & WS_EX_NOACTIVATE)) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
            }
        }
#endif
        // WindowDoesNotAcceptFocus / WS_EX_NOACTIVATE still permit pointer
        // interaction with the buttons. Owned Windows chrome needs no raise.
        show();
#ifdef Q_OS_WIN32
        ensureNativeEventMonitor();
#else
        raise();
#endif
    }
    requestBarUpdate();
}

void StreamControlBarWindow::hideBar()
{
    m_HoveredZone = ButtonZone::None;
    m_PressedZone = ButtonZone::None;
    m_CaptionPressPending = false;
    m_BarVisible.store(false, std::memory_order_release);
#ifdef Q_OS_WIN32
    detachNativeEventMonitor();
#endif
    m_EventWakeState.clear();
    hide();
}

StreamControlBarWindow::LayoutRects StreamControlBarWindow::computeButtonRects() const
{
    LayoutRects rects;
    const int w = width();
    const int h = height();
    if (w <= 0 || h <= 0) {
        return rects;
    }

    constexpr int kCloseW = 44;
    constexpr int kWinBtnW = 42;
    constexpr int kControlCenterW = 92;
    constexpr int kMicW = 34;
    constexpr int kBtnH = 28;
    const int btnY = (h - kBtnH) / 2;

    int rightEdge = w;
    rects.close = QRect(rightEdge - kCloseW, 0, kCloseW, h);
    rightEdge -= kCloseW;
    rects.maximizeRestore = QRect(rightEdge - kWinBtnW, 0, kWinBtnW, h);
    rightEdge -= kWinBtnW;
    rects.minimize = QRect(rightEdge - kWinBtnW, 0, kWinBtnW, h);
    rightEdge -= kWinBtnW;

    rects.divider = QRect(rightEdge - 6, (h - 16) / 2, 1, 16);
    rightEdge -= 12;

    rects.controlCenter = QRect(rightEdge - kControlCenterW, btnY, kControlCenterW, kBtnH);
    rightEdge -= kControlCenterW + 6;

    rects.mic = QRect(rightEdge - kMicW, btnY, kMicW, kBtnH);
    return rects;
}

StreamControlBarWindow::ButtonZone StreamControlBarWindow::zoneAt(const QPoint& localPos) const
{
    const LayoutRects rects = computeButtonRects();
    if (rects.close.contains(localPos)) return ButtonZone::Close;
    if (rects.maximizeRestore.contains(localPos)) return ButtonZone::MaximizeRestore;
    if (rects.minimize.contains(localPos)) return ButtonZone::Minimize;
    if (rects.controlCenter.contains(localPos)) return ButtonZone::ControlCenter;
    if (rects.mic.contains(localPos)) return ButtonZone::Mic;
    return ButtonZone::None;
}

QPoint StreamControlBarWindow::controlCenterMenuAnchorLogical() const
{
    const LayoutRects rects = computeButtonRects();
    const int menuX = position().x() + rects.controlCenter.right() - StreamViewportGeometry::kMenuWidthDp + 1;
    const int menuY = position().y() + height() + 4;
    return QPoint(menuX, menuY);
}

QString StreamControlBarWindow::formattedElapsed() const
{
    const uint64_t totalSec = m_HasExternalElapsed
                                  ? (m_ExternalElapsedMs / 1000ULL)
                                  : static_cast<uint64_t>(qMax<qint64>(0, m_SessionTimer.elapsed() / 1000));
    const uint64_t hours = totalSec / 3600ULL;
    const uint64_t mins = (totalSec % 3600ULL) / 60ULL;
    const uint64_t secs = totalSec % 60ULL;
    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

void StreamControlBarWindow::paintOverlay(QPainter& p)
{
    const uint64_t paintVersion = m_RequestedPaintVersion;
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int w = width();
    const int h = height();

    // Clean light minimalist bar aligned with 04_stream_connected.png & UuStreamTitleBar.qml.
    p.fillRect(0, 0, w, h, QColor(0xFF, 0xFF, 0xFF));
    p.setPen(QPen(QColor(0xE5, 0xE5, 0xE5), 1.0));
    p.drawLine(0, h - 1, w, h - 1);

    const LayoutRects rects = computeButtonRects();
    const int leftLimit = qMax(12, rects.mic.left() - 12);

    int cursorX = 12;

    // 1. Moonlight Logo (:/res/moonlight.svg)
    const QRect logoRect(cursorX, (h - 20) / 2, 20, 20);
    UuIconRenderer::drawSvgIcon(p, QStringLiteral(":/res/moonlight.svg"), logoRect);
    cursorX += 20 + 8;

    // 2. Host name
    p.setFont(m_TitleFont);
    p.setPen(QColor(0x19, 0x1A, 0x1C));
    const QString hostLabel = m_HostName.isEmpty() ? QStringLiteral("Moonlight") : m_HostName;
    const QFontMetrics titleFm(m_TitleFont);
    const int hostAvail = qMax(0, qMin(200, leftLimit - cursorX));
    const int hostW = qMin(titleFm.horizontalAdvance(hostLabel), hostAvail);
    if (hostW > 0) {
        p.drawText(QRect(cursorX, 0, hostW + 4, h), Qt::AlignVCenter | Qt::AlignLeft,
                   titleFm.elidedText(hostLabel, Qt::ElideRight, hostW));
        cursorX += hostW + 10;
    }

    // 3. Display target pill chip (display.svg + label)
    if (!m_DisplayTarget.isEmpty() && (leftLimit - cursorX) > 64) {
        const QFontMetrics metaFm(m_MetaFont);
        const int maxTextW = qMin(220, leftLimit - cursorX - 38);
        const QString elidedDisplay = metaFm.elidedText(m_DisplayTarget, Qt::ElideRight, qMax(24, maxTextW));
        const int textW = metaFm.horizontalAdvance(elidedDisplay);
        const int chipW = qMin(leftLimit - cursorX, 10 + 16 + 6 + textW + 10);
        const QRect chipRect(cursorX, (h - 26) / 2, chipW, 26);

        p.setPen(QPen(QColor(0xE5, 0xE5, 0xE5), 1.0));
        p.setBrush(QColor(0xF0, 0xF5, 0xF8));
        p.drawRoundedRect(QRectF(chipRect).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

        UuIconRenderer::drawSvgIcon(p,
                                    UuIconRenderer::uuIconPath(QStringLiteral("display")),
                                    QRect(chipRect.left() + 8, chipRect.top() + 5, 16, 16),
                                    QColor(0x5A, 0x60, 0x68));

        p.setFont(m_MetaFont);
        p.setPen(QColor(0x19, 0x1A, 0x1C));
        p.drawText(QRect(chipRect.left() + 28, chipRect.top(), chipRect.width() - 36, chipRect.height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   elidedDisplay);
        cursorX += chipW + 10;
    }

    // 4. Signal icon + monotonic connection duration
    if ((leftLimit - cursorX) > 84) {
        UuIconRenderer::drawSvgIcon(p,
                                    UuIconRenderer::uuIconPath(QStringLiteral("network-signal")),
                                    QRect(cursorX, (h - 16) / 2, 16, 16),
                                    m_NetworkSignalColor);
        cursorX += 20;

        p.setFont(m_MonoFont);
        p.setPen(QColor(0x5A, 0x60, 0x68));
        p.drawText(QRect(cursorX, 0, leftLimit - cursorX, h),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   formattedElapsed());
    }

    // Helper for right-side buttons
    auto paintButtonBg = [&](const QRect& r, ButtonZone zone, bool isClose, bool isActive, bool hasBorder) {
        Q_UNUSED(isActive)
        QColor bg = Qt::transparent;
        if (isClose) {
            if (m_PressedZone == zone) bg = QColor(0xC5, 0x0F, 0x1F);
            else if (m_HoveredZone == zone) bg = QColor(0xE8, 0x11, 0x23);
        } else if (m_PressedZone == zone) {
            bg = QColor(0xE6, 0xEC, 0xF2);
        } else if (m_HoveredZone == zone) {
            bg = QColor(0xF1, 0xF5, 0xF9);
        }

        if (bg != Qt::transparent || hasBorder) {
            p.setBrush(bg);
            p.setPen(hasBorder ? QPen(QColor(0x3B, 0x7E, 0xEF), 1.0) : Qt::NoPen);
            if (isClose || zone == ButtonZone::Minimize || zone == ButtonZone::MaximizeRestore) {
                p.drawRect(r);
            } else {
                p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
            }
        }
    };

    // 5. Mic toggle button (mic-on.svg / mic-muted.svg)
    paintButtonBg(rects.mic, ButtonZone::Mic, false, m_MicActive, m_MicActive);
    const QColor micColor = m_MicActive ? QColor(0x3B, 0x7E, 0xEF) : QColor(0x5A, 0x60, 0x68);
    UuIconRenderer::drawSvgIcon(p,
                                UuIconRenderer::uuIconPath(m_MicActive ? QStringLiteral("mic-on")
                                                                       : QStringLiteral("mic-muted")),
                                QRect(rects.mic.center().x() - 9, rects.mic.center().y() - 9, 18, 18),
                                micColor);

    // 6. Control Center button (control-center.svg + "控制中心")
    paintButtonBg(rects.controlCenter, ButtonZone::ControlCenter, false, m_MenuOpen, m_MenuOpen);
    const QColor ccColor = m_MenuOpen ? QColor(0x3B, 0x7E, 0xEF) : QColor(0x19, 0x1A, 0x1C);
    UuIconRenderer::drawSvgIcon(p,
                                UuIconRenderer::uuIconPath(QStringLiteral("control-center")),
                                QRect(rects.controlCenter.left() + 10, rects.controlCenter.top() + 6, 16, 16),
                                ccColor);
    QFont ccFont = m_ButtonFont;
    ccFont.setWeight(m_MenuOpen ? QFont::Medium : QFont::Normal);
    p.setFont(ccFont);
    p.setPen(ccColor);
    p.drawText(QRect(rects.controlCenter.left() + 30, rects.controlCenter.top(),
                     rects.controlCenter.width() - 36, rects.controlCenter.height()),
               Qt::AlignVCenter | Qt::AlignLeft,
               QStringLiteral("控制中心"));

    // 7. Vertical divider
    p.fillRect(rects.divider, QColor(0xE5, 0xE5, 0xE5));

    // 8. Minimize / Maximize-Restore / Close SVG icons
    paintButtonBg(rects.minimize, ButtonZone::Minimize, false, false, false);
    UuIconRenderer::drawSvgIcon(p,
                                UuIconRenderer::uuIconPath(QStringLiteral("window-minimize")),
                                QRect(rects.minimize.center().x() - 8, rects.minimize.center().y() - 8, 16, 16),
                                QColor(0x19, 0x1A, 0x1C));

    paintButtonBg(rects.maximizeRestore, ButtonZone::MaximizeRestore, false, false, false);
    UuIconRenderer::drawSvgIcon(p,
                                UuIconRenderer::uuIconPath(m_Maximized ? QStringLiteral("window-restore")
                                                                       : QStringLiteral("window-maximize")),
                                QRect(rects.maximizeRestore.center().x() - 8,
                                      rects.maximizeRestore.center().y() - 8, 16, 16),
                                QColor(0x19, 0x1A, 0x1C));

    paintButtonBg(rects.close, ButtonZone::Close, true, false, false);
    const bool closeHot = (m_HoveredZone == ButtonZone::Close || m_PressedZone == ButtonZone::Close);
    UuIconRenderer::drawSvgIcon(p,
                                UuIconRenderer::uuIconPath(QStringLiteral("window-close")),
                                QRect(rects.close.center().x() - 8, rects.close.center().y() - 8, 16, 16),
                                closeHot ? QColor(0xFF, 0xFF, 0xFF) : QColor(0x19, 0x1A, 0x1C));

    if (m_RoundTopCorners) {
        constexpr qreal radiusDp = 8.0;
        QPainterPath barRect;
        barRect.addRect(QRectF(0, 0, w, h));
        QPainterPath rounded;
        // Extend the rounded rectangle below the bar so its bottom edge stays square.
        rounded.addRoundedRect(QRectF(0, 0, w, h + radiusDp), radiusDp, radiusDp);
        p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
        p.fillPath(barRect.subtracted(rounded), Qt::black);
    }
    m_PaintedVersion = paintVersion;
}

void StreamControlBarWindow::mouseMoveEvent(QMouseEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
    const QPoint globalPos = event->globalPosition().toPoint();
#else
    const QPoint localPos = event->pos();
    const QPoint globalPos = event->globalPos();
#endif
    if (m_CaptionPressPending && (event->buttons() & Qt::LeftButton) &&
        (globalPos - m_CaptionPressGlobalPos).manhattanLength() >= QGuiApplication::styleHints()->startDragDistance()) {
        m_CaptionPressPending = false;
        if (m_DragMoveCallback) {
            m_DragMoveCallback();
        }
        event->accept();
        return;
    }
    const ButtonZone nextZone = zoneAt(localPos);
    if (nextZone != m_HoveredZone) {
        m_HoveredZone = nextZone;
        setCursor(Qt::ArrowCursor);
        requestBarUpdate();
    }
    event->accept();
}

void StreamControlBarWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
    const QPoint globalPos = event->globalPosition().toPoint();
#else
    const QPoint localPos = event->pos();
    const QPoint globalPos = event->globalPos();
#endif
    const ButtonZone zone = zoneAt(localPos);
    m_CaptionPressPending = zone == ButtonZone::None;
    if (zone == ButtonZone::None) {
        // Keep the first click available for Qt's double-click detection.
        m_CaptionPressGlobalPos = globalPos;
        event->accept();
        return;
    }

    m_PressedZone = zone;
    requestBarUpdate();
    event->accept();
}

void StreamControlBarWindow::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }

    m_CaptionPressPending = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif
    const ButtonZone releasedZone = zoneAt(localPos);
    const ButtonZone pressedZone = m_PressedZone;
    m_PressedZone = ButtonZone::None;
    requestBarUpdate();

    if (pressedZone != ButtonZone::None && pressedZone == releasedZone) {
        switch (pressedZone) {
        case ButtonZone::Mic:
            if (m_MicToggleCallback) m_MicToggleCallback();
            break;
        case ButtonZone::ControlCenter:
            if (m_ControlCenterCallback) m_ControlCenterCallback(controlCenterMenuAnchorLogical());
            break;
        case ButtonZone::Minimize:
            if (m_MinimizeCallback) m_MinimizeCallback();
            break;
        case ButtonZone::MaximizeRestore:
            if (m_MaximizeToggleCallback) m_MaximizeToggleCallback();
            break;
        case ButtonZone::Close:
            if (m_CloseCallback) m_CloseCallback();
            break;
        case ButtonZone::None:
            break;
        }
    }
    event->accept();
}

void StreamControlBarWindow::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QPoint localPos = event->position().toPoint();
#else
        const QPoint localPos = event->pos();
#endif
        if (zoneAt(localPos) == ButtonZone::None && m_MaximizeToggleCallback) {
            m_CaptionPressPending = false;
            m_MaximizeToggleCallback();
        }
    }
    event->accept();
}

bool StreamControlBarWindow::event(QEvent* event)
{
    if (event->type() == QEvent::UngrabMouse) {
        m_CaptionPressPending = false;
    }
    if (event->type() == QEvent::Leave) {
        if (m_HoveredZone != ButtonZone::None) {
            m_HoveredZone = ButtonZone::None;
            setCursor(Qt::ArrowCursor);
            requestBarUpdate();
        }
    }
    return OverlayRasterWindow::event(event);
}
