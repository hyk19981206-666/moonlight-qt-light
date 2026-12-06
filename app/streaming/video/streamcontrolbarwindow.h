#pragma once

#include "overlayeventwakestate.h"
#include "overlayrasterwindow.h"
#include "overlaywindowpolicy.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QRect>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

class StreamControlBarWindow : public OverlayRasterWindow
{
    Q_OBJECT

public:
    using ActionCallback = std::function<void()>;
    using ControlCenterCallback = std::function<void(const QPoint& anchorLogical)>;
    using EventWakeCallback = std::function<void()>;

    explicit StreamControlBarWindow(QWindow* parent = nullptr,
                                    OverlayWindowMode windowMode = OverlayWindowMode::Detached);
    ~StreamControlBarWindow() override;

    void setHostName(const QString& hostName);
    void setDisplayTarget(const QString& displayTarget);
    void setMicrophoneActive(bool active);
    void setStreamWindowState(bool maximized, bool fullscreen);
    void setMenuOpenState(bool open);
    void setNetworkSignalColor(const QColor& color);
    void setConnectionElapsedMs(uint64_t elapsedMs);
    void resetConnectionTimer();
    void refreshDurationDisplay();

    void setMicToggleCallback(ActionCallback cb) { m_MicToggleCallback = std::move(cb); }
    void setControlCenterCallback(ControlCenterCallback cb) { m_ControlCenterCallback = std::move(cb); }
    void setMinimizeCallback(ActionCallback cb) { m_MinimizeCallback = std::move(cb); }
    void setMaximizeToggleCallback(ActionCallback cb) { m_MaximizeToggleCallback = std::move(cb); }
    void setCloseCallback(ActionCallback cb) { m_CloseCallback = std::move(cb); }
    void setDragMoveCallback(ActionCallback cb) { m_DragMoveCallback = std::move(cb); }
    void setEventWakeCallback(EventWakeCallback cb);

    void showBar(const QRect& parentLogicalRect);
    void repositionTo(const QRect& parentLogicalRect);
    void hideBar();

    bool isBarVisible() const { return m_BarVisible.load(std::memory_order_acquire); }
    bool needsEventProcessing() const;
    void beginEventProcessing();

    QPoint controlCenterMenuAnchorLogical() const;

protected:
    void paintOverlay(QPainter& painter) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    bool event(QEvent* event) override;

private:
#ifdef Q_OS_WIN32
    struct NativeEventMonitor;
#endif

    enum class ButtonZone {
        None,
        Mic,
        ControlCenter,
        Minimize,
        MaximizeRestore,
        Close,
    };

    struct LayoutRects {
        QRect mic;
        QRect controlCenter;
        QRect divider;
        QRect minimize;
        QRect maximizeRestore;
        QRect close;
    };

    LayoutRects computeButtonRects() const;
    ButtonZone zoneAt(const QPoint& localPos) const;
    QString formattedElapsed() const;
    void requestEventProcessing();
    void requestBarUpdate();
#ifdef Q_OS_WIN32
    void ensureNativeEventMonitor();
    void detachNativeEventMonitor();
#endif

    OverlayWindowMode m_WindowMode;
    std::atomic_bool m_BarVisible { false };
    QRect m_ParentGeometry;
    QString m_HostName;
    QString m_DisplayTarget;
    bool m_MicActive = false;
    bool m_Maximized = false;
    bool m_RoundTopCorners = false;
    bool m_MenuOpen = false;
    QColor m_NetworkSignalColor { 0x16, 0xE2, 0x94 };
    QElapsedTimer m_SessionTimer;
    bool m_HasExternalElapsed = false;
    uint64_t m_ExternalElapsedMs = 0;
    qint64 m_LastDisplayedSecond = -1;

    ButtonZone m_HoveredZone = ButtonZone::None;
    ButtonZone m_PressedZone = ButtonZone::None;
    QPoint m_CaptionPressGlobalPos;
    bool m_CaptionPressPending = false;

    QFont m_TitleFont;
    QFont m_MetaFont;
    QFont m_MonoFont;
    QFont m_ButtonFont;

    ActionCallback m_MicToggleCallback;
    ControlCenterCallback m_ControlCenterCallback;
    ActionCallback m_MinimizeCallback;
    ActionCallback m_MaximizeToggleCallback;
    ActionCallback m_CloseCallback;
    ActionCallback m_DragMoveCallback;

    EventWakeCallback m_EventWakeCallback;
    mutable std::mutex m_EventWakeCallbackMutex;
    OverlayEventWakeState m_EventWakeState;
    uint64_t m_RequestedPaintVersion = 0;
    uint64_t m_PaintedVersion = 0;
#ifdef Q_OS_WIN32
    std::unique_ptr<NativeEventMonitor> m_NativeEventMonitor;
#endif
};
