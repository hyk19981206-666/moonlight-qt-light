#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QResizeEvent>
#include <QSignalSpy>
#include <QVariantList>
#include <QVariantMap>
#include <QtTest>
#include <rhi/qrhi.h>

#include <memory>

namespace {

// ==================== Mock Singletons ====================

class MockSdlGamepadKeyNavigation : public QObject
{
    Q_OBJECT
public:
    int suspendCount = 0;
    int resumeCount = 0;

    Q_INVOKABLE void suspendUiNavMode() { ++suspendCount; }
    Q_INVOKABLE void resumeUiNavMode() { ++resumeCount; }
    Q_INVOKABLE bool gamepadUiNavigationEnabled() const { return false; }
    Q_INVOKABLE int getConnectedGamepads() const { return 0; }
};

class MockSystemProperties : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasBrowser MEMBER hasBrowser CONSTANT)
    Q_PROPERTY(bool isDarwin MEMBER isDarwin CONSTANT)
    Q_PROPERTY(bool isLinux MEMBER isLinux CONSTANT)
    Q_PROPERTY(QString friendlyNativeArchName MEMBER friendlyNativeArchName CONSTANT)
public:
    bool hasBrowser = true;
    bool isDarwin = false;
    bool isLinux = false;
    QString friendlyNativeArchName = QStringLiteral("x64");
};

class MockStreamingPreferences : public QObject
{
    Q_OBJECT
public:
    enum BackgroundSource {
        BGS_PHOTOGRAPHY,
        BGS_ANIME,
        BGS_API,
        BGS_LOCAL,
        BGS_NONE,
    };
    Q_ENUM(BackgroundSource)
};

class MockUsbForwardingBackend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
public:
    MockUsbForwardingBackend()
    {
        QVariantMap d1;
        d1["busId"] = QStringLiteral("1-4");
        d1["persistedGuid"] = QStringLiteral("{11111111-2222-3333-4444-555555555555}");
        d1["description"] = QStringLiteral("Logitech G Pro Wireless Receiver");
        d1["vidPid"] = QStringLiteral("046d:c539");
        d1["isConnected"] = true;
        d1["isSupported"] = true;
        d1["isBound"] = false;
        d1["isAttached"] = false;

        QVariantMap d2;
        d2["busId"] = QStringLiteral("2-1");
        d2["persistedGuid"] = QStringLiteral("{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}");
        d2["description"] = QStringLiteral("Xbox Wireless Controller Adapter");
        d2["vidPid"] = QStringLiteral("045e:02fe");
        d2["isConnected"] = true;
        d2["isSupported"] = true;
        d2["isBound"] = true;
        d2["isAttached"] = false;

        m_devices << d1 << d2;
    }

    QVariantList devices() const { return m_devices; }
    bool busy() const { return m_busy; }
    QString error() const { return m_error; }

    Q_INVOKABLE void refresh() {}
    Q_INVOKABLE void bind(const QString& busId)
    {
        emit operationFinished(true, QStringLiteral("Shared %1").arg(busId));
    }
    Q_INVOKABLE void unbind(const QString& busId, const QString&)
    {
        emit operationFinished(true, QStringLiteral("Stopped sharing %1").arg(busId));
    }

signals:
    void devicesChanged();
    void busyChanged();
    void errorChanged();
    void operationFinished(bool success, const QString& message);

private:
    QVariantList m_devices;
    bool m_busy = false;
    QString m_error;
};

// ==================== Pixel Helpers ====================

bool colorClose(const QColor& a, const QColor& b, int tol = 14)
{
    return qAbs(a.red() - b.red()) <= tol &&
           qAbs(a.green() - b.green()) <= tol &&
           qAbs(a.blue() - b.blue()) <= tol;
}

int countPixelsMatching(const QImage& img, qreal dpr, const QRectF& logicalRect, const QColor& target, int tol = 14)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    int count = 0;
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            if (colorClose(img.pixelColor(x, y), target, tol)) {
                ++count;
            }
        }
    }
    return count;
}

int countDarkPixels(const QImage& img, qreal dpr, const QRectF& logicalRect, int maxLuma = 95)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    int count = 0;
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            const int luma = (c.red() * 299 + c.green() * 587 + c.blue() * 114) / 1000;
            if (luma <= maxLuma) {
                ++count;
            }
        }
    }
    return count;
}

QRectF itemSceneRect(QQuickItem* item)
{
    if (!item) {
        return {};
    }
    const QPointF topLeft = item->mapToScene(QPointF(0, 0));
    return QRectF(topLeft.x(), topLeft.y(), item->width(), item->height());
}

QString evidencePath(const QString& filename)
{
    const QString dir = QStringLiteral(MOONLIGHT_EVIDENCE_DIR);
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + filename;
}

// ==================== Offscreen D3D11 RHI Scene ====================

class OffscreenDialogScene
{
public:
    OffscreenDialogScene(const QByteArray& qmlData, int logicalW, int logicalH, qreal dpr = 2.0)
        : m_dpr(dpr)
    {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        m_renderControl = std::make_unique<QQuickRenderControl>();
        m_window = std::make_unique<QQuickWindow>(m_renderControl.get());
        m_window->resize(logicalW, logicalH);
        m_window->setColor(QColor(QStringLiteral("#F7FBFE")));

        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));

        m_component = std::make_unique<QQmlComponent>(m_engine.get());
        const QUrl baseUrl = QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/rc3_test_host.qml"));
        m_component->setData(qmlData, baseUrl);
        if (m_component->isError()) {
            qWarning() << "QML load error:" << m_component->errors();
            return;
        }

        QObject* obj = m_component->create();
        m_rootItem = qobject_cast<QQuickItem*>(obj);
        if (!m_rootItem) {
            qWarning() << "Root is not QQuickItem";
            delete obj;
            return;
        }
        m_rootItem->setParentItem(m_window->contentItem());
        m_rootItem->setSize(QSizeF(logicalW, logicalH));

        if (!m_renderControl->initialize()) {
            qWarning() << "QQuickRenderControl::initialize() failed";
            return;
        }
        QRhi* rhi = m_renderControl->rhi();
        if (!rhi) {
            qWarning() << "No QRhi on QQuickRenderControl";
            return;
        }

        const QSize pixelSize(qRound(logicalW * dpr), qRound(logicalH * dpr));
        m_texture.reset(rhi->newTexture(QRhiTexture::RGBA8, pixelSize, 1,
                                        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!m_texture->create()) {
            return;
        }
        m_dsBuffer.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixelSize, 1));
        if (!m_dsBuffer->create()) {
            return;
        }
        m_rt.reset(rhi->newTextureRenderTarget({ m_texture.get(), m_dsBuffer.get() }));
        m_rpDesc.reset(m_rt->newCompatibleRenderPassDescriptor());
        m_rt->setRenderPassDescriptor(m_rpDesc.get());
        if (!m_rt->create()) {
            return;
        }

        QQuickRenderTarget qrt = QQuickRenderTarget::fromRhiRenderTarget(m_rt.get());
        qrt.setDevicePixelRatio(dpr);
        m_window->setRenderTarget(qrt);
        // 触发一次 QResizeEvent，确保 QtQuick.Controls 的 Overlay.overlay 与窗口尺寸同步
        QResizeEvent resizeEv(QSize(logicalW, logicalH), QSize());
        QCoreApplication::sendEvent(m_window.get(), &resizeEv);
        m_ready = true;
    }

    ~OffscreenDialogScene()
    {
        if (m_renderControl) {
            m_renderControl->invalidate();
        }
        m_rt.reset();
        m_rpDesc.reset();
        m_dsBuffer.reset();
        m_texture.reset();
        m_rootItem = nullptr;
        m_component.reset();
        m_window.reset();
        m_engine.reset();
        m_renderControl.reset();
    }

    bool isReady() const { return m_ready; }
    QQuickItem* rootItem() const { return m_rootItem; }
    qreal dpr() const { return m_dpr; }

    QImage renderStableFrames(int frames = 6)
    {
        QImage out;
        for (int i = 0; i < frames; ++i) {
            QCoreApplication::processEvents();
            QTest::qWait(40);
            out = renderOnce();
        }
        return out;
    }

private:
    QImage renderOnce()
    {
        if (!m_ready) {
            return {};
        }
        QRhi* rhi = m_renderControl->rhi();
        m_renderControl->polishItems();
        m_renderControl->beginFrame();
        m_renderControl->sync();
        m_renderControl->render();

        QRhiReadbackResult rb;
        bool completed = false;
        rb.completed = [&completed]() { completed = true; };
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(m_texture.get()), &rb);
        m_renderControl->commandBuffer()->resourceUpdate(batch);
        m_renderControl->endFrame();
        if (!completed) {
            rhi->finish();
        }
        if (rb.data.isEmpty() || !rb.pixelSize.isValid()) {
            return {};
        }
        QImage img(reinterpret_cast<const uchar*>(rb.data.constData()),
                   rb.pixelSize.width(), rb.pixelSize.height(),
                   QImage::Format_RGBA8888_Premultiplied);
        QImage out = img.copy();
        if (rhi->isYUpInFramebuffer()) {
            out = out.flipped(Qt::Vertical);
        }
        out.setDevicePixelRatio(m_dpr);
        return out;
    }

    qreal m_dpr = 2.0;
    bool m_ready = false;
    std::unique_ptr<QQuickRenderControl> m_renderControl;
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QQmlComponent> m_component;
    QQuickItem* m_rootItem = nullptr;
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiRenderBuffer> m_dsBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> m_rt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_rpDesc;
};

// ==================== Test Suite ====================

class Rc3LightDialogsTest : public QObject
{
    Q_OBJECT

private:
    QMap<QString, QImage> m_captured;

    void assertLightCardNoLegacyDark(const QImage& img, qreal dpr, const QRectF& cardRect, const char* label)
    {
        QVERIFY2(cardRect.width() > 200 && cardRect.height() > 100, label);
        const int whitePixels = countPixelsMatching(img, dpr, cardRect, QColor("#FFFFFF"), 10);
        // 精确检查旧暗黑底色 #171A20 (RGB 23,26,32)，容差 2 排除 #191A1C (25,26,28) 正文字体
        const int legacyDarkExact = countPixelsMatching(img, dpr, cardRect, QColor("#171A20"), 2);
        const int legacyCyanPixels = countPixelsMatching(img, dpr, cardRect, QColor("#39C5BB"), 14);
        const int totalCardPixels = qMax(1, qRound(cardRect.width() * dpr) * qRound(cardRect.height() * dpr));
        const double whiteRatio = double(whitePixels) / double(totalCardPixels);
        const double darkExactRatio = double(legacyDarkExact) / double(totalCardPixels);
        QVERIFY2(whiteRatio >= 0.40,
                 qPrintable(QString("%1: expected white card ratio >= 0.40, got %2 (white=%3 / total=%4)")
                                .arg(label).arg(whiteRatio, 0, 'f', 3).arg(whitePixels).arg(totalCardPixels)));
        QVERIFY2(darkExactRatio < 0.002,
                 qPrintable(QString("%1: unexpected legacy dark #171A20 ratio=%2 (%3 px)")
                                .arg(label).arg(darkExactRatio, 0, 'f', 5).arg(legacyDarkExact)));
        QCOMPARE(legacyCyanPixels, 0);

        // 卡片四角内缩 10 dp 背景区采样必须为高亮度浅色（白底或浅底页脚），彻底排除暗黑壳
        const QPointF corners[4] = {
            { cardRect.left() + 10.0, cardRect.top() + 10.0 },
            { cardRect.right() - 10.0, cardRect.top() + 10.0 },
            { cardRect.left() + 10.0, cardRect.bottom() - 10.0 },
            { cardRect.right() - 10.0, cardRect.bottom() - 10.0 }
        };
        for (const QPointF& pt : corners) {
            const int px = qBound(0, qRound(pt.x() * dpr), img.width() - 1);
            const int py = qBound(0, qRound(pt.y() * dpr), img.height() - 1);
            const QColor c = img.pixelColor(px, py);
            const int luma = (c.red() * 299 + c.green() * 587 + c.blue() * 114) / 1000;
            QVERIFY2(luma >= 235,
                     qPrintable(QString("%1: corner (%2,%3) not light, got %4 (luma=%5)")
                                    .arg(label).arg(pt.x()).arg(pt.y()).arg(c.name()).arg(luma)));
        }
    }

private slots:
    void initTestCase()
    {
        qmlRegisterSingletonType<MockSdlGamepadKeyNavigation>(
            "SdlGamepadKeyNavigation", 1, 0, "SdlGamepadKeyNavigation",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockSdlGamepadKeyNavigation(); });
        qmlRegisterSingletonType<MockSystemProperties>(
            "SystemProperties", 1, 0, "SystemProperties",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockSystemProperties(); });
        qmlRegisterSingletonType<MockStreamingPreferences>(
            "StreamingPreferences", 1, 0, "StreamingPreferences",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockStreamingPreferences(); });
        qmlRegisterSingletonType<MockUsbForwardingBackend>(
            "UsbForwardingBackend", 1, 0, "UsbForwardingBackend",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockUsbForwardingBackend(); });
    }

    void test_selectAddressDialogAndDropdown()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "."

Item {
    id: host
    width: 820
    height: 560

    property alias dlg: selectDlg
    property var selectedPayload: null

    SelectAddressDialog {
        id: selectDlg
        promptText: "选择连接“工作站主机”时使用的 IP 地址："
        addresses: [
            { address: "", port: 0, display: "自动选择（推荐）", type: "Auto", isActive: false, isAuto: true, isTested: true },
            { address: "10.200.0.20", port: 47989, display: "10.200.0.20:47989", type: "Local", isActive: true, isAuto: false, isTested: true },
            { address: "203.0.113.45", port: 47989, display: "203.0.113.45:47989", type: "Remote", isActive: false, isAuto: false, isTested: false }
        ]
        onAddressSelected: function(addr) { host.selectedPayload = addr }
    }

    function openDialog() { selectDlg.open() }
    function dialogObj() { return selectDlg }
    function dialogBg() { return selectDlg.background }
    function acceptDialog() { selectDlg.accept() }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 560, 2.0);
        QVERIFY(scene.isReady());

        QMetaObject::invokeMethod(scene.rootItem(), "openDialog");
        QImage closedComboImg = scene.renderStableFrames(6);
        QVERIFY(!closedComboImg.isNull());

        QVariant bgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogBg", Q_RETURN_ARG(QVariant, bgVar));
        QQuickItem* bgItem = qobject_cast<QQuickItem*>(bgVar.value<QObject*>());
        QVERIFY(bgItem);
        const QRectF cardRect = itemSceneRect(bgItem);
        assertLightCardNoLegacyDark(closedComboImg, scene.dpr(), cardRect, "SelectAddressDialog");

        // 收起态 AutoResizingComboBox：白底 + 高对比深色文字（根治黑底黑字）
        QVariant dlgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogObj", Q_RETURN_ARG(QVariant, dlgVar));
        QObject* dlgObj = dlgVar.value<QObject*>();
        QVERIFY(dlgObj);
        QQuickItem* comboItem = dlgObj->findChild<QQuickItem*>(QStringLiteral("addressCombo"));
        QVERIFY(comboItem);
        const QRectF comboRect = itemSceneRect(comboItem);
        QVERIFY(countPixelsMatching(closedComboImg, scene.dpr(), comboRect, QColor("#FFFFFF"), 12) > 500);
        QVERIFY(countDarkPixels(closedComboImg, scene.dpr(), comboRect, 110) > 80);

        // 页脚浅底 + 主蓝确认按钮 #3A7BFB
        const int footerBluePixels = countPixelsMatching(closedComboImg, scene.dpr(), cardRect, QColor("#3A7BFB"), 16);
        QVERIFY2(footerBluePixels > 400, qPrintable(QString("SelectAddressDialog primary blue pixels=%1").arg(footerBluePixels)));

        // 展开下拉框并断言：白底弹层 + 选中项浅蓝底 #EBF2FA + 左侧 3 dp 蓝竖条 #3B7EEF
        QObject* comboPopupObj = comboItem->property("popup").value<QObject*>();
        QVERIFY(comboPopupObj);
        QMetaObject::invokeMethod(comboPopupObj, "open");
        QImage openComboImg = scene.renderStableFrames(6);
        QVERIFY(!openComboImg.isNull());
        QVERIFY(openComboImg.save(evidencePath(QStringLiteral("rc3_02_select_address_dropdown.png"))));
        m_captured[QStringLiteral("select_address")] = openComboImg;

        QQuickItem* popupContent = qobject_cast<QQuickItem*>(comboPopupObj->property("contentItem").value<QObject*>());
        QVERIFY(popupContent);
        const QRectF popupRect = itemSceneRect(popupContent);
        QVERIFY(countPixelsMatching(openComboImg, scene.dpr(), popupRect, QColor("#FFFFFF"), 12) > 400);
        QVERIFY(countPixelsMatching(openComboImg, scene.dpr(), popupRect, QColor("#EBF2FA"), 14) > 300);

        // 只检查弹层最左侧 14 dp 区域，验证选中项左侧 3 dp × 16 dp 主蓝竖条 #3B7EEF
        const QRectF leftStripRect(popupRect.x(), popupRect.y(), 14.0, popupRect.height());
        const int leftBarBluePixels = countPixelsMatching(openComboImg, scene.dpr(), leftStripRect, QColor("#3B7EEF"), 18);
        QVERIFY2(leftBarBluePixels >= 60, qPrintable(QString("Dropdown left blue bar pixels=%1").arg(leftBarBluePixels)));

        // 确认 addressSelected 信号 API 完整保留
        QMetaObject::invokeMethod(scene.rootItem(), "acceptDialog");
        QCoreApplication::processEvents();
        const QVariantMap payload = scene.rootItem()->property("selectedPayload").toMap();
        QCOMPARE(payload.value("address").toString(), QStringLiteral("10.200.0.20"));
    }

    void test_navigableMessageAndErrorDialogs()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "."

Item {
    width: 820
    height: 520

    ErrorMessageDialog {
        id: errDlg
        title: "硬件解码检测"
        text: "未检测到可用的硬件视频解码器，当前配置可能严重影响串流性能。"
        helpText: "点击“帮助”按钮查看排查指南。"
    }

    NavigableMessageDialog {
        id: msgDlg
        title: "连接状态提示"
        standardButtons: Dialog.Yes | Dialog.No
        text: "是否立即断开当前会话并切换至低延迟模式？"
    }

    function openErr() { errDlg.open() }
    function closeErr() { errDlg.close() }
    function errBg() { return errDlg.background }

    function openMsgWithIcon(src) {
        msgDlg.imageSrc = src
        msgDlg.open()
    }
    function closeMsg() { msgDlg.close() }
    function msgBg() { return msgDlg.background }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 520, 2.0);
        QVERIFY(scene.isReady());

        // 1) ErrorMessageDialog: 错误红图标 #D9434E + 蓝底主按钮 #3A7BFB + 无暗黑底
        QMetaObject::invokeMethod(scene.rootItem(), "openErr");
        QImage errImg = scene.renderStableFrames(4);
        QVariant errBgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "errBg", Q_RETURN_ARG(QVariant, errBgVar));
        QQuickItem* errBg = qobject_cast<QQuickItem*>(errBgVar.value<QObject*>());
        QVERIFY(errBg);
        const QRectF errRect = itemSceneRect(errBg);
        QVERIFY(errImg.save(evidencePath(QStringLiteral("rc3_02_error_message_dialog.png"))));
        m_captured[QStringLiteral("error_dialog")] = errImg;
        assertLightCardNoLegacyDark(errImg, scene.dpr(), errRect, "ErrorMessageDialog");
        QVERIFY2(countPixelsMatching(errImg, scene.dpr(), errRect, QColor("#D9434E"), 22) > 150,
                 "ErrorMessageDialog icon must be tinted #D9434E (not invisible white-on-white)");
        QVERIFY(countPixelsMatching(errImg, scene.dpr(), errRect, QColor("#3A7BFB"), 16) > 350);
        QVERIFY(countDarkPixels(errImg, scene.dpr(), errRect, 110) > 200);
        QMetaObject::invokeMethod(scene.rootItem(), "closeErr");
        scene.renderStableFrames(2);

        // 2) Warning 图标 -> #E69B24
        QMetaObject::invokeMethod(scene.rootItem(), "openMsgWithIcon",
                                  Q_ARG(QVariant, QStringLiteral("qrc:/res/baseline-warning-24px.svg")));
        QImage warnImg = scene.renderStableFrames(4);
        QVariant msgBgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "msgBg", Q_RETURN_ARG(QVariant, msgBgVar));
        QQuickItem* msgBg = qobject_cast<QQuickItem*>(msgBgVar.value<QObject*>());
        QVERIFY(msgBg);
        const QRectF msgRect = itemSceneRect(msgBg);
        assertLightCardNoLegacyDark(warnImg, scene.dpr(), msgRect, "WarningMessageDialog");
        QVERIFY2(countPixelsMatching(warnImg, scene.dpr(), msgRect, QColor("#E69B24"), 24) > 150,
                 "Warning icon must be tinted #E69B24");
        QMetaObject::invokeMethod(scene.rootItem(), "closeMsg");
        scene.renderStableFrames(2);

        // 3) Success 图标 -> #16A34A
        QMetaObject::invokeMethod(scene.rootItem(), "openMsgWithIcon",
                                  Q_ARG(QVariant, QStringLiteral("qrc:/res/baseline-check_circle_outline-24px.svg")));
        QImage okImg = scene.renderStableFrames(4);
        QVERIFY2(countPixelsMatching(okImg, scene.dpr(), msgRect, QColor("#16A34A"), 24) > 150,
                 "Success icon must be tinted #16A34A");
        QMetaObject::invokeMethod(scene.rootItem(), "closeMsg");
        scene.renderStableFrames(2);

        // 4) Help 图标 -> #3B7EEF
        QMetaObject::invokeMethod(scene.rootItem(), "openMsgWithIcon",
                                  Q_ARG(QVariant, QStringLiteral("qrc:/res/baseline-help_outline-24px.svg")));
        QImage helpImg = scene.renderStableFrames(4);
        const QRectF iconSideRect(msgRect.x(), msgRect.y() + 50, 90, msgRect.height() - 100);
        QVERIFY2(countPixelsMatching(helpImg, scene.dpr(), iconSideRect, QColor("#3B7EEF"), 22) > 150,
                 "Help icon must be tinted #3B7EEF");
    }

    void test_backgroundSourceDialog()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import StreamingPreferences 1.0
import "."

Item {
    id: host
    width: 820
    height: 620

    property int chosenSource: -1

    BackgroundSourceDialog {
        id: bgDlg
        currentSource: StreamingPreferences.BGS_API
        onSourceChosen: function(src) { host.chosenSource = src }
    }

    function openDialog() { bgDlg.open() }
    function dialogBg() { return bgDlg.background }
    function choiceCount() { return bgDlg.choices.length }
    function pickLocal() { bgDlg.chooseSource(StreamingPreferences.BGS_LOCAL) }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 620, 2.0);
        QVERIFY(scene.isReady());

        QVariant cntVar;
        QMetaObject::invokeMethod(scene.rootItem(), "choiceCount", Q_RETURN_ARG(QVariant, cntVar));
        QCOMPARE(cntVar.toInt(), 5);

        QMetaObject::invokeMethod(scene.rootItem(), "openDialog");
        QImage img = scene.renderStableFrames(4);
        QVariant bgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogBg", Q_RETURN_ARG(QVariant, bgVar));
        QQuickItem* bgItem = qobject_cast<QQuickItem*>(bgVar.value<QObject*>());
        QVERIFY(bgItem);
        const QRectF cardRect = itemSceneRect(bgItem);
        assertLightCardNoLegacyDark(img, scene.dpr(), cardRect, "BackgroundSourceDialog");
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#EBF2FA"), 14) > 300);
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#3B7EEF"), 18) > 120);
        QVERIFY(countDarkPixels(img, scene.dpr(), cardRect, 110) > 250);
        QVERIFY(img.save(evidencePath(QStringLiteral("rc3_02_background_source_dialog.png"))));
        m_captured[QStringLiteral("bg_source")] = img;

        QMetaObject::invokeMethod(scene.rootItem(), "pickLocal");
        QCoreApplication::processEvents();
        QCOMPARE(scene.rootItem()->property("chosenSource").toInt(), int(MockStreamingPreferences::BGS_LOCAL));
    }

    void test_closeActionDialog()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "."

Item {
    width: 820
    height: 520

    CloseActionDialog {
        id: closeDlg
    }

    function openDialog() { closeDlg.openWithFocus(null) }
    function dialogBg() { return closeDlg.background }
    function dialogObj() { return closeDlg }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 520, 2.0);
        QVERIFY(scene.isReady());

        QMetaObject::invokeMethod(scene.rootItem(), "openDialog");
        QImage img = scene.renderStableFrames(4);

        QVariant dlgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogObj", Q_RETURN_ARG(QVariant, dlgVar));
        QObject* dlgObj = dlgVar.value<QObject*>();
        QVERIFY(dlgObj);
        QObject* remember = dlgObj->findChild<QObject*>(QStringLiteral("rememberCloseAction"));
        QObject* cancel = dlgObj->findChild<QObject*>(QStringLiteral("cancelCloseButton"));
        QObject* minimize = dlgObj->findChild<QObject*>(QStringLiteral("minimizeCloseButton"));
        QObject* exitBtn = dlgObj->findChild<QObject*>(QStringLiteral("exitCloseButton"));
        QVERIFY(remember && cancel && minimize && exitBtn);

        QCOMPARE(remember->property("checked").toBool(), false);
        QMetaObject::invokeMethod(remember, "commitPointerToggle");
        QCOMPARE(remember->property("checked").toBool(), true);
        img = scene.renderStableFrames(3);

        QVariant bgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogBg", Q_RETURN_ARG(QVariant, bgVar));
        QQuickItem* bgItem = qobject_cast<QQuickItem*>(bgVar.value<QObject*>());
        QVERIFY(bgItem);
        const QRectF cardRect = itemSceneRect(bgItem);
        assertLightCardNoLegacyDark(img, scene.dpr(), cardRect, "CloseActionDialog");
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#3A7BFB"), 16) > 400);
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#F7FBFC"), 12) > 400);
        QVERIFY(img.save(evidencePath(QStringLiteral("rc3_02_close_action_dialog.png"))));
        m_captured[QStringLiteral("close_action")] = img;
    }

    void test_usbForwardingBindDialog()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "settings"

Item {
    width: 820
    height: 600

    UsbForwardingBindDialog {
        id: usbDlg
    }

    function openDialog() { usbDlg.open() }
    function dialogBg() { return usbDlg.background }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 600, 2.0);
        QVERIFY(scene.isReady());

        QMetaObject::invokeMethod(scene.rootItem(), "openDialog");
        QImage img = scene.renderStableFrames(4);

        QVariant bgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogBg", Q_RETURN_ARG(QVariant, bgVar));
        QQuickItem* bgItem = qobject_cast<QQuickItem*>(bgVar.value<QObject*>());
        QVERIFY(bgItem);
        const QRectF cardRect = itemSceneRect(bgItem);
        assertLightCardNoLegacyDark(img, scene.dpr(), cardRect, "UsbForwardingBindDialog");
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#FEF2F2"), 12) > 500);
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#3A7BFB"), 16) > 300);
        QVERIFY(countDarkPixels(img, scene.dpr(), cardRect, 110) > 250);
        QVERIFY(img.save(evidencePath(QStringLiteral("rc3_02_usb_forwarding_dialog.png"))));
        m_captured[QStringLiteral("usb_dialog")] = img;
    }

    void test_gamepadKeyboard()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "."

Item {
    width: 820
    height: 540

    TextField {
        id: sourceField
        text: "192.168.1."
    }

    GamepadKeyboard {
        id: oskDlg
    }

    function openDialog() { oskDlg.openFor(sourceField) }
    function dialogBg() { return oskDlg.background }
    function typeAndConfirm() {
        oskDlg.commitKey("5")
        oskDlg.commitKey("9")
        oskDlg.backspace()
        oskDlg.commitKey("0")
        oskDlg.applyAndClose()
    }
    function fieldText() { return sourceField.text }
}
)QML";

        OffscreenDialogScene scene(qml, 820, 540, 2.0);
        QVERIFY(scene.isReady());

        QMetaObject::invokeMethod(scene.rootItem(), "openDialog");
        QImage img = scene.renderStableFrames(4);

        QVariant bgVar;
        QMetaObject::invokeMethod(scene.rootItem(), "dialogBg", Q_RETURN_ARG(QVariant, bgVar));
        QQuickItem* bgItem = qobject_cast<QQuickItem*>(bgVar.value<QObject*>());
        QVERIFY(bgItem);
        const QRectF cardRect = itemSceneRect(bgItem);
        assertLightCardNoLegacyDark(img, scene.dpr(), cardRect, "GamepadKeyboard");
        QVERIFY(countPixelsMatching(img, scene.dpr(), cardRect, QColor("#3A7BFB"), 16) > 400);
        QVERIFY(countDarkPixels(img, scene.dpr(), cardRect, 110) > 200);
        QVERIFY(img.save(evidencePath(QStringLiteral("rc3_02_gamepad_keyboard.png"))));
        m_captured[QStringLiteral("osk")] = img;

        QMetaObject::invokeMethod(scene.rootItem(), "typeAndConfirm");
        QCoreApplication::processEvents();
        QVariant txtVar;
        QMetaObject::invokeMethod(scene.rootItem(), "fieldText", Q_RETURN_ARG(QVariant, txtVar));
        QCOMPARE(txtVar.toString(), QStringLiteral("192.168.1.50"));
    }

    void test_uuChoiceRowDropdown()
    {
        const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
import "theme"
import "uu"

Item {
    width: 640
    height: 360

    Rectangle {
        anchors.fill: parent
        color: "#F7FBFE"
    }

    UuChoiceRow {
        id: choiceRow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 36
        title: "关闭窗口时"
        subtitle: "选择点击窗口关闭按钮时的默认行为"
        iconSource: UuTheme.iconUrl("settings")
        options: [
            { label: "每次询问", value: 0 },
            { label: "隐藏至托盘栏", value: 1 },
            { label: "退出主程序", value: 2 }
        ]
        currentIndex: 1
    }

    function openDropdown() {
        // 找到内部 comboButton 的 MouseArea 或 Popup
        function findPopup(obj) {
            if (!obj) return null
            if (obj.toString().indexOf("Popup") !== -1 && typeof obj.open === "function") return obj
            var kids = obj.children || []
            for (var i = 0; i < kids.length; i++) {
                var r = findPopup(kids[i])
                if (r) return r
            }
            var dataKids = obj.data || []
            for (var j = 0; j < dataKids.length; j++) {
                var r2 = findPopup(dataKids[j])
                if (r2) return r2
            }
            return null
        }
        var p = findPopup(choiceRow)
        if (p) p.open()
        return p ? p.contentItem : null
    }
}
)QML";

        OffscreenDialogScene scene(qml, 640, 360, 2.0);
        QVERIFY(scene.isReady());

        QVariant popupVar;
        QMetaObject::invokeMethod(scene.rootItem(), "openDropdown", Q_RETURN_ARG(QVariant, popupVar));
        QQuickItem* popupContent = qobject_cast<QQuickItem*>(popupVar.value<QObject*>());
        QVERIFY(popupContent);

        QImage img = scene.renderStableFrames(4);
        const QRectF popupRect = itemSceneRect(popupContent);
        QVERIFY(countPixelsMatching(img, scene.dpr(), popupRect, QColor("#FFFFFF"), 12) > 300);
        const int popupTotalPx = qMax(1, qRound(popupRect.width() * scene.dpr()) * qRound(popupRect.height() * scene.dpr()));
        QVERIFY(double(countPixelsMatching(img, scene.dpr(), popupRect, QColor("#171A20"), 6)) / popupTotalPx < 0.01);
        QVERIFY(countPixelsMatching(img, scene.dpr(), popupRect, QColor("#EBF2FA"), 14) > 200);

        const QRectF leftStrip(popupRect.x(), popupRect.y(), 14.0, popupRect.height());
        const int leftBarBlue = countPixelsMatching(img, scene.dpr(), leftStrip, QColor("#3B7EEF"), 18);
        QVERIFY2(leftBarBlue >= 50, qPrintable(QString("UuChoiceRow left blue bar pixels=%1").arg(leftBarBlue)));
        QVERIFY(img.save(evidencePath(QStringLiteral("rc3_02_uu_choice_row_dropdown.png"))));
        m_captured[QStringLiteral("choice_row")] = img;
    }

    void cleanupTestCase()
    {
        // 生成 2x2 拼图总览图，便于快速肉眼核验主要浅色弹窗与下拉控件
        const QStringList keys = {
            QStringLiteral("select_address"),
            QStringLiteral("error_dialog"),
            QStringLiteral("close_action"),
            QStringLiteral("usb_dialog")
        };
        if (m_captured.contains(keys[0]) && m_captured.contains(keys[1]) &&
            m_captured.contains(keys[2]) && m_captured.contains(keys[3])) {
            const int cellW = 820;
            const int cellH = 560;
            QImage canvas(cellW * 2, cellH * 2, QImage::Format_ARGB32);
            canvas.fill(QColor("#E8EEF3"));
            QPainter p(&canvas);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            for (int i = 0; i < 4; ++i) {
                const QImage src = m_captured.value(keys[i]);
                const int gx = (i % 2) * cellW;
                const int gy = (i / 2) * cellH;
                p.drawImage(QRect(gx + 8, gy + 8, cellW - 16, cellH - 16), src);
            }
            p.end();
            canvas.save(evidencePath(QStringLiteral("rc3_02_dialogs_overview.png")));
        }
    }
};

} // namespace

int main(int argc, char* argv[])
{
    // 硬设离屏 D3D11 RHI 与 200% DPI 缩放，严禁弹出前台 GUI 窗口
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");
    qputenv("QT_SCALE_FACTOR", "2");

    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // 为 offscreen 平台显式加载 Windows 中英文字体，避免出现缺字方框
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/consola.ttf"));
    app.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));

    Rc3LightDialogsTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
