#include "gui/windowswindowchrome.h"
#include "streaming/video/streamcontrolbarwindow.h"
#include "streaming/video/streamviewportgeometry.h"

#include <QScreen>
#include <QtTest>

#ifdef Q_OS_WIN32
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

namespace {

int cornerPreference(WId id)
{
    DWM_WINDOW_CORNER_PREFERENCE preference = DWMWCP_DEFAULT;
    const HRESULT result = DwmGetWindowAttribute(reinterpret_cast<HWND>(id),
        DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
    return SUCCEEDED(result) ? static_cast<int>(preference) : -1;
}

class ResizeOwner : public QWindow
{
protected:
    bool nativeEvent(const QByteArray&, void* message, qintptr* result) override
    {
        const auto* msg = static_cast<MSG*>(message);
        if (msg->message == WM_NCHITTEST) {
            POINT point = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
            if (ScreenToClient(msg->hwnd, &point) && point.y >= 0 && point.y < 6) {
                *result = HTTOP;
                return true;
            }
        }
        return false;
    }
};

class ObservedBar : public StreamControlBarWindow
{
public:
    QImage pixels;

protected:
    void paintEvent(QPaintEvent* event) override
    {
        StreamControlBarWindow::paintEvent(event);
        QPoint offset;
        auto* device = redirected(&offset);
        if (device != nullptr && device->devType() == QInternal::Image) {
            pixels = static_cast<const QImage*>(device)->copy();
        }
    }
};

int topLeftAlpha(const QImage& image)
{
    return image.isNull() ? -1 : image.pixelColor(0, 0).alpha();
}

int topRightAlpha(const QImage& image)
{
    return image.isNull() ? -1 : image.pixelColor(image.width() - 1, 0).alpha();
}

}
#endif

class WindowCornersTest : public QObject
{
    Q_OBJECT

private slots:
    void mainWindowTracksStateAndRecreatedHwnd()
    {
#ifdef Q_OS_WIN32
        QWindow window;
        QQuickItem titleBar;
        titleBar.setWidth(640);
        titleBar.setHeight(40);
        WindowsWindowChrome chrome;
        chrome.setWindow(&window);
        chrome.setTitleBar(&titleBar);
        window.resize(640, 360);
        chrome.activate();
        window.show();
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_ROUND));

        chrome.toggleMaximized();
        QTRY_VERIFY(chrome.isMaximized());
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_DONOTROUND));
        chrome.toggleMaximized();
        QTRY_VERIFY(!chrome.isMaximized());
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_ROUND));

        window.showFullScreen();
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_DONOTROUND));
        window.showNormal();
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_ROUND));

        const WId oldHwnd = window.winId();
        window.destroy();
        window.show();
        QVERIFY(window.winId() != oldHwnd);
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_ROUND));
        window.showMaximized();
        QTRY_COMPARE(cornerPreference(window.winId()), int(DWMWCP_DONOTROUND));
#else
        QSKIP("Requires Windows 11 DWM");
#endif
    }

    void nativeStreamOwnerAndTopBar()
    {
#ifdef Q_OS_WIN32
        using namespace StreamViewportGeometry;
        ResizeOwner owner;
        owner.setFlags(Qt::Window | Qt::FramelessWindowHint);
        const QRect ownerRect(QGuiApplication::primaryScreen()->availableGeometry().topLeft() +
                                  QPoint(50, 50), QSize(640, 360));
        owner.setGeometry(ownerRect);
        owner.show();
        WindowsWindowChrome::applyCornerPreference(owner.winId(), false);
        QCOMPARE(cornerPreference(owner.winId()), int(DWMWCP_ROUND));

        ObservedBar bar;
        bar.setStreamWindowState(false, false);
        bar.showBar(ownerRect);
        OverlayWindowPolicy::attachNativeOwner(&bar, reinterpret_cast<void*>(owner.winId()));
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QCOMPARE(bar.geometry(), topControlBarLogicalRect(ownerRect));
        QTRY_COMPARE(topLeftAlpha(bar.pixels), 0);
        QCOMPARE(topRightAlpha(bar.pixels), 0);
        QCOMPARE(bar.pixels.pixelColor(0, bar.pixels.height() - 2).alpha(), 255);
        QCOMPARE(bar.pixels.pixelColor(bar.pixels.width() - 1, bar.pixels.height() - 2).alpha(), 255);
        QCOMPARE(bar.pixels.pixelColor(bar.pixels.width() / 2, 0).alpha(), 255);
        qInfo() << "DPR" << bar.devicePixelRatio() << "bar raster" << bar.pixels.size();
        QCOMPARE(bar.pixels.height(), qRound(kWindowControlBarHeightDp * bar.devicePixelRatio()));

        HWND barHwnd = reinterpret_cast<HWND>(bar.winId());
        QCOMPARE(GetWindow(barHwnd, GW_OWNER), reinterpret_cast<HWND>(owner.winId()));
        RECT barRect;
        QVERIFY(GetWindowRect(barHwnd, &barRect));
        const LONG x = (barRect.left + barRect.right) / 2;
        QCOMPARE(SendMessageW(barHwnd, WM_NCHITTEST, 0, MAKELPARAM(x, barRect.top + 2)), LRESULT(HTTRANSPARENT));
        QCOMPARE(SendMessageW(barHwnd, WM_NCHITTEST, 0, MAKELPARAM(x, barRect.top + 12)), LRESULT(HTCLIENT));

        // Change the owner state while keeping the bar geometry fixed to prove
        // that the production state transition itself repaints both corners.
        owner.showMaximized();
        QTRY_VERIFY(IsZoomed(reinterpret_cast<HWND>(owner.winId())));
        WindowsWindowChrome::applyCornerPreference(owner.winId(), false);
        QCOMPARE(cornerPreference(owner.winId()), int(DWMWCP_DONOTROUND));
        bar.setStreamWindowState(true, false);
        QTRY_COMPARE(topLeftAlpha(bar.pixels), 255);
        QCOMPARE(topRightAlpha(bar.pixels), 255);

        owner.showNormal();
        QTRY_VERIFY(!IsZoomed(reinterpret_cast<HWND>(owner.winId())));
        WindowsWindowChrome::applyCornerPreference(owner.winId(), false);
        QCOMPARE(cornerPreference(owner.winId()), int(DWMWCP_ROUND));
        bar.setStreamWindowState(false, false);
        QTRY_COMPARE(topLeftAlpha(bar.pixels), 0);
        QCOMPARE(topRightAlpha(bar.pixels), 0);
        QCOMPARE(bar.geometry(), topControlBarLogicalRect(ownerRect));

        owner.showFullScreen();
        WindowsWindowChrome::applyCornerPreference(owner.winId(), true);
        QCOMPARE(cornerPreference(owner.winId()), int(DWMWCP_DONOTROUND));
        bar.setStreamWindowState(false, true);
        QTRY_COMPARE(topLeftAlpha(bar.pixels), 255);
        QCOMPARE(topRightAlpha(bar.pixels), 255);
        ViewportInput input;
        input.clientWidth = 1920;
        input.clientHeight = 1080;
        input.streamWidth = 1920;
        input.streamHeight = 1080;
        input.topControlBarEnabled = true;
        input.dpiScale = bar.devicePixelRatio();
        input.presentationMode = StreamPresentationMode::FullscreenDesktop;
        QCOMPARE(compute(input).topControlBarHeight, 0);
        input.presentationMode = StreamPresentationMode::Windowed;
        QCOMPARE(compute(input).topControlBarHeight, bar.pixels.height());
        const auto layout = compute(input);
        const auto mapped = mapClientPointer(layout.videoRect.left(), layout.videoRect.top(), layout);
        QVERIFY(mapped.inVideoRect);
        QCOMPARE(mapped.remoteX, 0);
        QCOMPARE(mapped.remoteY, 0);
#else
        QSKIP("Requires Windows 11 DWM");
#endif
    }
};

QTEST_MAIN(WindowCornersTest)
#include "main.moc"
