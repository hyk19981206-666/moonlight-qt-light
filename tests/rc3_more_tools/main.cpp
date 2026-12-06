#include "devicetoolbarorderstore.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>
#include <QtTest>
#include <rhi/qrhi.h>

#include <memory>

namespace {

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

QStringList variantToStringList(const QVariant& value)
{
    QStringList out;
    if (value.typeId() == QMetaType::QStringList) {
        return value.toStringList();
    }
    const QVariantList list = value.toList();
    out.reserve(list.size());
    for (const QVariant& item : list) {
        out.append(item.toString());
    }
    return out;
}

// ==================== Offscreen D3D11 RHI Scene ====================

class OffscreenMoreToolsScene
{
public:
    OffscreenMoreToolsScene(DeviceToolbarOrderStore* store, int logicalW, int logicalH, qreal dpr = 2.0)
        : m_dpr(dpr)
    {
        initScene(logicalW, logicalH, dpr, store, QUrl(), QByteArray());
    }

    OffscreenMoreToolsScene(const QUrl& qmlUrl, int logicalW, int logicalH, qreal dpr = 2.0)
        : m_dpr(dpr)
    {
        initScene(logicalW, logicalH, dpr, nullptr, qmlUrl, QByteArray());
    }

    ~OffscreenMoreToolsScene()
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

private:
    void initScene(int logicalW, int logicalH, qreal dpr,
                   DeviceToolbarOrderStore* store,
                   const QUrl& qmlUrl,
                   const QByteArray& inlineQml)
    {
        Q_UNUSED(inlineQml);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        m_renderControl = std::make_unique<QQuickRenderControl>();
        m_window = std::make_unique<QQuickWindow>(m_renderControl.get());
        m_window->resize(logicalW, logicalH);
        m_window->setColor(QColor(QStringLiteral("#F7FBFE")));

        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));
        if (store) {
            m_engine->rootContext()->setContextProperty(QStringLiteral("testOrderStore"), store);
        }

        const QByteArray qmlData = R"QML(
import QtQuick
import QtQuick.Controls
import "theme"
import "uu"

Item {
    id: hostRoot
    property alias dialog: moreDialog
    property var triggeredIds: []
    property var savedOrders: []

    function buildToolsModel() {
        var catalog = testOrderStore.orderedCatalog()
        var out = []
        for (var i = 0; i < catalog.length; ++i) {
            var entry = catalog[i]
            out.push({
                id: entry.id,
                label: entry.label,
                icon: entry.icon,
                enabled: entry.id !== "wake_on_lan"
            })
        }
        return out
    }

    // 模拟 UU 主窗口浅色底板，使半透明暗幕和白卡投影更真实
    Rectangle {
        anchors.fill: parent
        color: UuTheme.bgContent

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 240
            color: UuTheme.bgSidebar

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: UuTheme.borderDivider
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 48
            color: UuTheme.bgCard

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: UuTheme.borderDivider
            }
        }
    }

    UuMoreToolsDialog {
        id: moreDialog
        toolsModel: hostRoot.buildToolsModel()

        onToolTriggered: function(toolId) {
            var next = hostRoot.triggeredIds.slice()
            next.push(toolId)
            hostRoot.triggeredIds = next
        }

        onOrderSaved: function(newOrder) {
            var next = hostRoot.savedOrders.slice()
            next.push(newOrder)
            hostRoot.savedOrders = next
            testOrderStore.saveOrder(newOrder)
            moreDialog.toolsModel = hostRoot.buildToolsModel()
        }
    }

    Connections {
        target: testOrderStore
        function onOrderChanged() {
            moreDialog.toolsModel = hostRoot.buildToolsModel()
        }
    }
}
)QML";

        if (qmlUrl.isValid()) {
            m_component = std::make_unique<QQmlComponent>(m_engine.get(), qmlUrl);
        } else {
            m_component = std::make_unique<QQmlComponent>(m_engine.get());
            const QUrl baseUrl = QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/rc3_more_tools_host.qml"));
            m_component->setData(qmlData, baseUrl);
        }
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

        QResizeEvent resizeEv(QSize(logicalW, logicalH), QSize());
        QCoreApplication::sendEvent(m_window.get(), &resizeEv);
        m_ready = true;
    }

public:

    bool isReady() const { return m_ready; }
    QQuickItem* rootItem() const { return m_rootItem; }
    QQuickWindow* window() const { return m_window.get(); }
    qreal dpr() const { return m_dpr; }

    static QQuickItem* findVisualItemRecursive(QQuickItem* parent, const QString& objectName)
    {
        if (!parent) {
            return nullptr;
        }
        if (parent->objectName() == objectName) {
            return parent;
        }
        const QList<QQuickItem*> children = parent->childItems();
        for (QQuickItem* child : children) {
            if (QQuickItem* found = findVisualItemRecursive(child, objectName)) {
                return found;
            }
        }
        return nullptr;
    }

    QQuickItem* findChildItem(const QString& objectName) const
    {
        if (!m_window) {
            return nullptr;
        }
        if (QQuickItem* found = findVisualItemRecursive(m_window->contentItem(), objectName)) {
            return found;
        }
        return m_window->findChild<QQuickItem*>(objectName);
    }

    void sendMouseClick(const QPointF& scenePos)
    {
        QMouseEvent press(QEvent::MouseButtonPress, scenePos, scenePos, scenePos,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &press);
        QCoreApplication::processEvents();
        renderOnce();

        QMouseEvent release(QEvent::MouseButtonRelease, scenePos, scenePos, scenePos,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &release);
        QCoreApplication::processEvents();
        renderOnce();
    }

    void sendMouseDrag(const QPointF& startPos, const QPointF& endPos, int steps = 12)
    {
        QMouseEvent press(QEvent::MouseButtonPress, startPos, startPos, startPos,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &press);
        QCoreApplication::processEvents();
        renderOnce();

        for (int i = 1; i <= steps; ++i) {
            const qreal t = qreal(i) / qreal(steps);
            const QPointF p(startPos.x() + (endPos.x() - startPos.x()) * t,
                            startPos.y() + (endPos.y() - startPos.y()) * t);
            QMouseEvent move(QEvent::MouseMove, p, p, p,
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(m_window.get(), &move);
            QCoreApplication::processEvents();
            QTest::qWait(15);
            renderOnce();
        }

        QMouseEvent release(QEvent::MouseButtonRelease, endPos, endPos, endPos,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &release);
        QCoreApplication::processEvents();
        renderOnce();
    }

    QImage renderStableFrames(int frames = 8)
    {
        QImage out;
        for (int i = 0; i < frames; ++i) {
            QCoreApplication::processEvents();
            QTest::qWait(35);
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

class Rc3MoreToolsTest : public QObject
{
    Q_OBJECT

private slots:
    void testStoreDefaultOrderAndCatalog()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString iniPath = tempDir.filePath(QStringLiteral("toolbar_default.ini"));

        DeviceToolbarOrderStore store(iniPath);
        const QStringList expectedDefault = {
            QStringLiteral("file_transfer"),
            QStringLiteral("diagnostics"),
            QStringLiteral("select_address"),
            QStringLiteral("display_target"),
            QStringLiteral("wake_on_lan"),
            QStringLiteral("restart_host"),
            QStringLiteral("shutdown_host"),
        };

        QCOMPARE(DeviceToolbarOrderStore::settingsKey(), QStringLiteral("Ui/deviceToolbarOrder"));
        QCOMPARE(DeviceToolbarOrderStore::defaultOrder(), expectedDefault);
        QCOMPARE(store.order(), expectedDefault);
        QCOMPARE(store.toolbarItems(), expectedDefault.mid(0, 4));
        QVERIFY(!QFileInfo::exists(iniPath));
        QVERIFY(store.toolMetadata(QStringLiteral("stream_settings")).isEmpty());

        const QVariantList catalog = store.defaultCatalog();
        QCOMPARE(catalog.size(), 7);

        struct ExpectedMeta { const char* id; const char* label; const char* icon; };
        const ExpectedMeta expectedMeta[7] = {
            { "file_transfer",   "文件传输", "file-transfer" },
            { "diagnostics",     "连接诊断", "diagnostics" },
            { "select_address",  "地址选择", "network-signal" },
            { "display_target",  "显示目标", "display" },
            { "wake_on_lan",     "远程开机", "wake-power" },
            { "restart_host",    "重启",     "restart" },
            { "shutdown_host",   "关机",     "shutdown" },
        };
        for (int i = 0; i < 7; ++i) {
            const QVariantMap item = catalog.at(i).toMap();
            QCOMPARE(item.value(QStringLiteral("id")).toString(), QString::fromUtf8(expectedMeta[i].id));
            QCOMPARE(item.value(QStringLiteral("label")).toString(), QString::fromUtf8(expectedMeta[i].label));
            QCOMPARE(item.value(QStringLiteral("icon")).toString(), QString::fromUtf8(expectedMeta[i].icon));
        }
    }

    void testStorePersistenceAndReload()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString iniPath = tempDir.filePath(QStringLiteral("toolbar_persist.ini"));

        const QStringList customOrder = {
            QStringLiteral("restart_host"),
            QStringLiteral("file_transfer"),
            QStringLiteral("shutdown_host"),
            QStringLiteral("diagnostics"),
            QStringLiteral("select_address"),
            QStringLiteral("display_target"),
            QStringLiteral("wake_on_lan"),
        };

        {
            DeviceToolbarOrderStore store(iniPath);
            QSignalSpy changedSpy(&store, &DeviceToolbarOrderStore::orderChanged);

            QVERIFY(store.saveOrder(customOrder));
            QCOMPARE(changedSpy.count(), 1);
            QCOMPARE(store.order(), customOrder);
            QCOMPARE(store.toolbarItems(), customOrder.mid(0, 4));

            // 重复写入相同顺序不应多余触发 orderChanged
            QVERIFY(store.saveOrder(customOrder));
            QCOMPARE(changedSpy.count(), 1);
        }

        // 重新构造实例验证持久化恢复
        {
            DeviceToolbarOrderStore reloaded(iniPath);
            QCOMPARE(reloaded.order(), customOrder);
            QCOMPARE(reloaded.toolbarItems(), customOrder.mid(0, 4));

            QSettings raw(iniPath, QSettings::IniFormat);
            QCOMPARE(raw.value(DeviceToolbarOrderStore::settingsKey()).toStringList(), customOrder);
        }

        // 同时验证 organization/application 注入构造路径（并清理注册表键不留垃圾）
        const QString testOrg = QStringLiteral("MoonlightRc3TestOrg");
        const QString testApp = QStringLiteral("Rc3MoreToolsOrderStoreTest");
        {
            QSettings cleanup(testOrg, testApp);
            cleanup.remove(DeviceToolbarOrderStore::settingsKey());
            cleanup.sync();
        }
        {
            DeviceToolbarOrderStore orgStore(testOrg, testApp);
            QCOMPARE(orgStore.order(), DeviceToolbarOrderStore::defaultOrder());
            QVERIFY(orgStore.saveOrder(customOrder));
        }
        {
            DeviceToolbarOrderStore orgReloaded(testOrg, testApp);
            QCOMPARE(orgReloaded.order(), customOrder);
            QSettings cleanup(testOrg, testApp);
            cleanup.remove(DeviceToolbarOrderStore::settingsKey());
            cleanup.sync();
        }
    }

    void testStoreSanitizesCorruptedIni()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString iniPath = tempDir.filePath(QStringLiteral("toolbar_corrupt.ini"));

        // 写入含非法 ID、重复 ID、空白与缺失项的脏列表
        {
            QSettings raw(iniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(),
                         QStringList{
                             QStringLiteral("unknown_mode"),
                             QStringLiteral("  shutdown_host  "),
                             QStringLiteral("diagnostics"),
                             QStringLiteral("diagnostics"),
                             QStringLiteral(""),
                             QStringLiteral("terminal_fake"),
                             QStringLiteral("restart_host")
                         });
            raw.sync();
        }

        const QStringList expectedSanitized = {
            QStringLiteral("shutdown_host"),
            QStringLiteral("diagnostics"),
            QStringLiteral("restart_host"),
            QStringLiteral("file_transfer"),
            QStringLiteral("select_address"),
            QStringLiteral("display_target"),
            QStringLiteral("wake_on_lan"),
        };

        DeviceToolbarOrderStore store(iniPath);
        QCOMPARE(store.order(), expectedSanitized);
        QCOMPARE(store.toolbarItems(), expectedSanitized.mid(0, 4));
        {
            QSettings persisted(iniPath, QSettings::IniFormat);
            QCOMPARE(persisted.value(DeviceToolbarOrderStore::settingsKey()).toStringList(), expectedSanitized);
        }

        // 测试全非法值回退默认 7 项并自动清洗落盘
        const QString invalidIniPath = tempDir.filePath(QStringLiteral("toolbar_all_invalid.ini"));
        {
            QSettings raw(invalidIniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(), QStringList{ QStringLiteral("foo"), QStringLiteral("bar") });
            raw.sync();
        }
        DeviceToolbarOrderStore fallbackStore(invalidIniPath);
        QCOMPARE(fallbackStore.order(), DeviceToolbarOrderStore::defaultOrder());
        {
            QSettings persisted(invalidIniPath, QSettings::IniFormat);
            QCOMPARE(persisted.value(DeviceToolbarOrderStore::settingsKey()).toStringList(), DeviceToolbarOrderStore::defaultOrder());
        }

        // 测试逗号拼接字符串也能正常净化
        const QString csvIniPath = tempDir.filePath(QStringLiteral("toolbar_csv.ini"));
        {
            QSettings raw(csvIniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(), QStringLiteral("wake_on_lan, bogus, file_transfer"));
            raw.sync();
        }
        DeviceToolbarOrderStore csvStore(csvIniPath);
        QCOMPARE(csvStore.order().at(0), QStringLiteral("wake_on_lan"));
        QCOMPARE(csvStore.order().at(1), QStringLiteral("file_transfer"));
        QCOMPARE(csvStore.order().size(), 7);
    }

    void testStoreLegacyMigrationAndWriteBackPolicy()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QStringList expectedDefault = {
            QStringLiteral("file_transfer"),
            QStringLiteral("diagnostics"),
            QStringLiteral("select_address"),
            QStringLiteral("display_target"),
            QStringLiteral("wake_on_lan"),
            QStringLiteral("restart_host"),
            QStringLiteral("shutdown_host"),
        };

        // 1. 老 8 项正序（含尾部 stream_settings）首次加载自动清洗并落盘，二次加载稳定且不再重写
        const QString forwardIniPath = tempDir.filePath(QStringLiteral("legacy_forward_8.ini"));
        {
            QSettings raw(forwardIniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(),
                         QStringList{
                             QStringLiteral("file_transfer"),
                             QStringLiteral("diagnostics"),
                             QStringLiteral("select_address"),
                             QStringLiteral("display_target"),
                             QStringLiteral("wake_on_lan"),
                             QStringLiteral("restart_host"),
                             QStringLiteral("shutdown_host"),
                             QStringLiteral("stream_settings"),
                         });
            raw.sync();
        }
        {
            DeviceToolbarOrderStore firstLoad(forwardIniPath);
            QCOMPARE(firstLoad.order(), expectedDefault);
            QVERIFY(!firstLoad.order().contains(QStringLiteral("stream_settings")));

            QSettings disk(forwardIniPath, QSettings::IniFormat);
            QCOMPARE(disk.value(DeviceToolbarOrderStore::settingsKey()).toStringList(), expectedDefault);
        }
        // 在已清洗的干净 INI 尾部追加注释标记，验证二次加载不无谓重写入盘
        {
            QFile f(forwardIniPath);
            QVERIFY(f.open(QIODevice::Append | QIODevice::Text));
            f.write("\n; clean_sentinel_keep\n");
            f.close();
        }
        {
            DeviceToolbarOrderStore secondLoad(forwardIniPath);
            QCOMPARE(secondLoad.order(), expectedDefault);

            QFile f(forwardIniPath);
            QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
            const QByteArray bytes = f.readAll();
            QVERIFY2(bytes.contains("; clean_sentinel_keep"),
                     "Clean config should not be rewritten unnecessarily on reload");
        }

        // 2. 老 8 项反序（含头部/中部残余 stream_settings 与脏项）保留其余合法项相对顺序并落盘
        const QString reverseIniPath = tempDir.filePath(QStringLiteral("legacy_reverse_dirty.ini"));
        {
            QSettings raw(reverseIniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(),
                         QStringList{
                             QStringLiteral("stream_settings"),
                             QStringLiteral("shutdown_host"),
                             QStringLiteral("restart_host"),
                             QStringLiteral("unknown_legacy"),
                             QStringLiteral("wake_on_lan"),
                             QStringLiteral("display_target"),
                             QStringLiteral("select_address"),
                             QStringLiteral("diagnostics"),
                             QStringLiteral("diagnostics"),
                             QStringLiteral("file_transfer"),
                         });
            raw.sync();
        }
        const QStringList expectedReversed7 = {
            QStringLiteral("shutdown_host"),
            QStringLiteral("restart_host"),
            QStringLiteral("wake_on_lan"),
            QStringLiteral("display_target"),
            QStringLiteral("select_address"),
            QStringLiteral("diagnostics"),
            QStringLiteral("file_transfer"),
        };
        {
            DeviceToolbarOrderStore firstLoad(reverseIniPath);
            QCOMPARE(firstLoad.order(), expectedReversed7);

            QSettings disk(reverseIniPath, QSettings::IniFormat);
            QCOMPARE(disk.value(DeviceToolbarOrderStore::settingsKey()).toStringList(), expectedReversed7);
        }
        {
            DeviceToolbarOrderStore secondLoad(reverseIniPath);
            QCOMPARE(secondLoad.order(), expectedReversed7);
        }

        // 3. 只读脏 INI：内存归一化为 7 项，只读文件不被破坏，saveOrder 不谎报成功
        const QString roIniPath = tempDir.filePath(QStringLiteral("readonly_dirty.ini"));
        const QStringList dirtyEight = {
            QStringLiteral("restart_host"),
            QStringLiteral("stream_settings"),
            QStringLiteral("file_transfer"),
        };
        {
            QSettings raw(roIniPath, QSettings::IniFormat);
            raw.setValue(DeviceToolbarOrderStore::settingsKey(), dirtyEight);
            raw.sync();
        }
        QFile roFile(roIniPath);
        QVERIFY(roFile.open(QIODevice::ReadOnly));
        const QByteArray originalRoBytes = roFile.readAll();
        roFile.close();
        QVERIFY(QFile::setPermissions(roIniPath, QFileDevice::ReadOwner | QFileDevice::ReadUser | QFileDevice::ReadGroup | QFileDevice::ReadOther));

        {
            DeviceToolbarOrderStore roStore(roIniPath);
            QCOMPARE(roStore.order(),
                     (QStringList{
                         QStringLiteral("restart_host"),
                         QStringLiteral("file_transfer"),
                         QStringLiteral("diagnostics"),
                         QStringLiteral("select_address"),
                         QStringLiteral("display_target"),
                         QStringLiteral("wake_on_lan"),
                         QStringLiteral("shutdown_host"),
                     }));
            QSignalSpy roSpy(&roStore, &DeviceToolbarOrderStore::orderChanged);
            QVERIFY(!roStore.saveOrder(expectedDefault));
            QCOMPARE(roSpy.count(), 0);
            QVERIFY(roStore.order() != expectedDefault);

            QFile verifyRo(roIniPath);
            QVERIFY(verifyRo.open(QIODevice::ReadOnly));
            QCOMPARE(verifyRo.readAll(), originalRoBytes);
        }

        // 恢复写权限便于 QTemporaryDir 清理
        QVERIFY(QFile::setPermissions(roIniPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadUser | QFileDevice::WriteUser));
    }

    void testStoreResetToDefault()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString iniPath = tempDir.filePath(QStringLiteral("toolbar_reset.ini"));

        DeviceToolbarOrderStore store(iniPath);
        QVERIFY(store.saveOrder(QStringList{ QStringLiteral("shutdown_host"), QStringLiteral("restart_host") }));
        QCOMPARE(store.order().at(0), QStringLiteral("shutdown_host"));

        QSignalSpy changedSpy(&store, &DeviceToolbarOrderStore::orderChanged);
        store.resetToDefault();
        QCOMPARE(changedSpy.count(), 1);
        QCOMPARE(store.order(), DeviceToolbarOrderStore::defaultOrder());
        QCOMPARE(store.toolbarItems(), DeviceToolbarOrderStore::defaultOrder().mid(0, 4));

        DeviceToolbarOrderStore reopened(iniPath);
        QCOMPARE(reopened.order(), DeviceToolbarOrderStore::defaultOrder());
    }

    void testMoreToolsDialogDragSortCancelSaveAndScreenshots()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString iniPath = tempDir.filePath(QStringLiteral("dialog_order.ini"));

        DeviceToolbarOrderStore store(iniPath);
        OffscreenMoreToolsScene scene(&store, 920, 680, 2.0);
        QVERIFY2(scene.isReady(), "Offscreen D3D11 RHI scene failed to initialize");

        QObject* dialogObj = scene.rootItem()->property("dialog").value<QObject*>();
        QVERIFY(dialogObj);
        QVERIFY(QMetaObject::invokeMethod(dialogObj, "open"));

        // ==================== 1. 普通态验证与截图 ====================
        QImage normalImg = scene.renderStableFrames(8);
        QVERIFY(!normalImg.isNull());
        QCOMPARE(normalImg.size(), QSize(1840, 1360));

        QQuickItem* card = scene.findChildItem(QStringLiteral("moreToolsCard"));
        QQuickItem* editBtn = scene.findChildItem(QStringLiteral("editOrderButton"));
        QQuickItem* closeBtn = scene.findChildItem(QStringLiteral("closeDialogButton"));
        QQuickItem* saveBtn = scene.findChildItem(QStringLiteral("saveOrderButton"));
        QQuickItem* cancelBtn = scene.findChildItem(QStringLiteral("cancelOrderButton"));
        QQuickItem* footer = scene.findChildItem(QStringLiteral("moreToolsFooter"));
        QVERIFY(card && editBtn && closeBtn && saveBtn && cancelBtn && footer);

        const QRectF cardRect = itemSceneRect(card);
        QCOMPARE(qRound(cardRect.width()), 496);
        QCOMPARE(qRound(cardRect.height()), 600);

        QVERIFY(!dialogObj->property("editing").toBool());
        QVERIFY(editBtn->isVisible());
        QVERIFY(closeBtn->isVisible());
        QVERIFY(!saveBtn->isVisible());
        QVERIFY(!cancelBtn->isVisible());

        // 校验前 4 行 #F0F5F8 浅蓝灰底 + 第 5 行起 #FFFFFF 白底 + footer #F7FBFC 浅底
        QQuickItem* row0Surface = scene.findChildItem(QStringLiteral("toolRowSurface_file_transfer"));
        QQuickItem* row3Surface = scene.findChildItem(QStringLiteral("toolRowSurface_display_target"));
        QQuickItem* row4Surface = scene.findChildItem(QStringLiteral("toolRowSurface_wake_on_lan"));
        QQuickItem* row5Surface = scene.findChildItem(QStringLiteral("toolRowSurface_restart_host"));
        QVERIFY(row0Surface && row3Surface && row4Surface && row5Surface);

        QCOMPARE(qRound(row0Surface->width()), 448);
        QCOMPARE(qRound(row0Surface->height()), 56);

        QVERIFY2(countPixelsMatching(normalImg, scene.dpr(), itemSceneRect(row0Surface).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#F0F5F8")), 8) > 15000,
                 "Row 0 (slot 0) should render #F0F5F8 active toolbar row fill");
        QVERIFY2(countPixelsMatching(normalImg, scene.dpr(), itemSceneRect(row3Surface).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#F0F5F8")), 8) > 15000,
                 "Row 3 (slot 3) should render #F0F5F8 active toolbar row fill");
        QVERIFY2(countPixelsMatching(normalImg, scene.dpr(), itemSceneRect(row4Surface).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#FFFFFF")), 8) > 15000,
                 "Row 4 (slot 4) should render #FFFFFF secondary row fill");
        QVERIFY2(countPixelsMatching(normalImg, scene.dpr(), itemSceneRect(footer).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#F7FBFC")), 8) > 10000,
                 "Footer should render #F7FBFC background");

        // 点击禁用项「远程开机」不应触发 toolTriggered，也不关闭弹窗
        scene.sendMouseClick(itemSceneRect(row4Surface).center());
        QCOMPARE(variantToStringList(scene.rootItem()->property("triggeredIds")).size(), 0);
        QVERIFY(dialogObj->property("opened").toBool());

        QVERIFY(normalImg.save(evidencePath(QStringLiteral("rc3_05_normal.png"))));

        // ==================== 2. 点击「调整顺序」进入编辑态与截图 ====================
        scene.sendMouseClick(itemSceneRect(editBtn).center());
        QImage sortImg = scene.renderStableFrames(8);
        QVERIFY(!sortImg.isNull());

        QVERIFY(dialogObj->property("editing").toBool());
        QVERIFY(!dialogObj->property("hasOrderChanges").toBool());
        QVERIFY(!editBtn->isVisible());
        QVERIFY(!closeBtn->isVisible());
        QVERIFY(saveBtn->isVisible());
        QVERIFY(cancelBtn->isVisible());

        // 未产生顺序变更时，「保存」按钮必须呈禁用灰 #C8CFD6（且无主蓝 #3A7BFB）
        const QRectF saveBtnRect = itemSceneRect(saveBtn).adjusted(4, 4, -4, -4);
        const int disabledGrayPx = countPixelsMatching(sortImg, scene.dpr(), saveBtnRect, QColor(QStringLiteral("#C8CFD6")), 10);
        const int disabledBluePx = countPixelsMatching(sortImg, scene.dpr(), saveBtnRect, QColor(QStringLiteral("#3A7BFB")), 16);
        QVERIFY2(disabledGrayPx > 4000, qPrintable(QString("Expected disabled gray save button, grayPx=%1").arg(disabledGrayPx)));
        QCOMPARE(disabledBluePx, 0);

        QVERIFY(sortImg.save(evidencePath(QStringLiteral("rc3_05_sort.png"))));

        // ==================== 3. 真实鼠标拖动第 1 项至第 2 项位置 ====================
        QQuickItem* rowFile = scene.findChildItem(QStringLiteral("toolRow_file_transfer"));
        QQuickItem* rowDiag = scene.findChildItem(QStringLiteral("toolRow_diagnostics"));
        QVERIFY(rowFile && rowDiag);

        const QPointF startDrag = itemSceneRect(rowFile).center();
        const QPointF endDrag = itemSceneRect(rowDiag).center() + QPointF(0, 8);
        scene.sendMouseDrag(startDrag, endDrag, 14);

        QImage sortChangedImg = scene.renderStableFrames(10);
        QVERIFY(!sortChangedImg.isNull());

        const QStringList orderAfterDrag = variantToStringList(dialogObj->property("currentWorkingOrder"));
        QCOMPARE(orderAfterDrag.at(0), QStringLiteral("diagnostics"));
        QCOMPARE(orderAfterDrag.at(1), QStringLiteral("file_transfer"));
        QVERIFY(dialogObj->property("hasOrderChanges").toBool());

        // 产生变更后，「保存」按钮必须变为主蓝 #3A7BFB
        const int activeBluePx = countPixelsMatching(sortChangedImg, scene.dpr(), saveBtnRect, QColor(QStringLiteral("#3A7BFB")), 16);
        QVERIFY2(activeBluePx > 4000, qPrintable(QString("Expected active blue save button, bluePx=%1").arg(activeBluePx)));

        QVERIFY(sortChangedImg.save(evidencePath(QStringLiteral("rc3_05_sort_changed.png"))));

        // ==================== 4. 点击「取消」验证恢复原序且不持久化 ====================
        scene.sendMouseClick(itemSceneRect(cancelBtn).center());
        scene.renderStableFrames(8);

        QVERIFY(!dialogObj->property("editing").toBool());
        QCOMPARE(variantToStringList(dialogObj->property("currentWorkingOrder")), DeviceToolbarOrderStore::defaultOrder());
        QCOMPARE(scene.rootItem()->property("savedOrders").toList().size(), 0);
        QCOMPARE(store.order(), DeviceToolbarOrderStore::defaultOrder());

        // ==================== 5. 再进编辑态，拖动禁用项(远程开机)进前 4 项并点「保存」 ====================
        scene.sendMouseClick(itemSceneRect(editBtn).center());
        scene.renderStableFrames(6);
        QVERIFY(dialogObj->property("editing").toBool());

        QQuickItem* rowWol = scene.findChildItem(QStringLiteral("toolRow_wake_on_lan"));
        QQuickItem* rowDisplay = scene.findChildItem(QStringLiteral("toolRow_display_target"));
        QVERIFY(rowWol && rowDisplay);

        // 将第 5 行禁用项「远程开机」向上拖到第 4 行「显示目标」槽位
        const QPointF wolStart = itemSceneRect(rowWol).center();
        const QPointF wolTarget = itemSceneRect(rowDisplay).center() - QPointF(0, 8);
        scene.sendMouseDrag(wolStart, wolTarget, 14);

        QImage wolMovedImg = scene.renderStableFrames(10);
        const QStringList orderAfterWolDrag = variantToStringList(dialogObj->property("currentWorkingOrder"));
        QCOMPARE(orderAfterWolDrag.at(3), QStringLiteral("wake_on_lan"));
        QCOMPARE(orderAfterWolDrag.at(4), QStringLiteral("display_target"));
        QVERIFY(dialogObj->property("hasOrderChanges").toBool());

        // 验证前 4 项浅蓝灰底色已实时随槽位刷新：wake_on_lan 变 #F0F5F8，display_target 变 #FFFFFF
        QVERIFY2(countPixelsMatching(wolMovedImg, scene.dpr(), itemSceneRect(row4Surface).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#F0F5F8")), 8) > 15000,
                 "Moved disabled item wake_on_lan at slot 3 should now render #F0F5F8");
        QVERIFY2(countPixelsMatching(wolMovedImg, scene.dpr(), itemSceneRect(row3Surface).adjusted(6, 6, -6, -6),
                                     QColor(QStringLiteral("#FFFFFF")), 8) > 15000,
                 "Demoted display_target at slot 4 should now render #FFFFFF");

        // 点击「保存」并验证 orderSaved 信号、store 内存与持久化 INI 均已更新
        scene.sendMouseClick(itemSceneRect(saveBtn).center());
        scene.renderStableFrames(8);

        QVERIFY(!dialogObj->property("editing").toBool());
        QCOMPARE(scene.rootItem()->property("savedOrders").toList().size(), 1);
        QCOMPARE(store.order(), orderAfterWolDrag);
        QCOMPARE(store.toolbarItems(),
                 (QStringList{ QStringLiteral("file_transfer"),
                               QStringLiteral("diagnostics"),
                               QStringLiteral("select_address"),
                               QStringLiteral("wake_on_lan") }));

        DeviceToolbarOrderStore persistedCheck(iniPath);
        QCOMPARE(persistedCheck.order(), orderAfterWolDrag);
        QCOMPARE(persistedCheck.toolbarItems(), store.toolbarItems());

        // ==================== 6. 普通态点击启用行验证发射 toolTriggered 并关闭 ====================
        // 保存后宿主更新了 toolsModel 触发 Repeater 重建，重新定位当前可见行
        QQuickItem* rowDiagAfterSave = scene.findChildItem(QStringLiteral("toolRow_diagnostics"));
        QVERIFY(rowDiagAfterSave);
        scene.sendMouseClick(itemSceneRect(rowDiagAfterSave).center());
        scene.renderStableFrames(6);
        QCOMPARE(variantToStringList(scene.rootItem()->property("triggeredIds")),
                 QStringList{ QStringLiteral("diagnostics") });
        QVERIFY(!dialogObj->property("opened").toBool());
    }

    void testDetailPaneFallbackOnlineOfflineAndSignalCleanup()
    {
        OffscreenMoreToolsScene scene(
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuDeviceDetailPane.qml")),
            760, 560, 2.0);
        QVERIFY2(scene.isReady(), "Failed to load UuDeviceDetailPane.qml offscreen");

        QQuickItem* root = scene.rootItem();
        QVERIFY(root != nullptr);

        // 1. 废弃信号 devicePreferencesClicked 已彻底移除
        QCOMPARE(root->metaObject()->indexOfSignal("devicePreferencesClicked()"), -1);

        QQuickItem* actionBar = scene.findChildItem(QStringLiteral("actionBar"));
        QQuickItem* moreToolsBtn = scene.findChildItem(QStringLiteral("moreToolsButton"));
        QVERIFY(actionBar && moreToolsBtn);
        QCOMPARE(actionBar->height(), 54.0);
        QCOMPARE(moreToolsBtn->width(), 52.0);
        QCOMPARE(moreToolsBtn->height(), 54.0);

        const QStringList validIds = DeviceToolbarOrderStore::defaultOrder();
        QSignalSpy toolSpy(root, SIGNAL(toolActionClicked(QString)));
        QSignalSpy diagSpy(root, SIGNAL(diagnosticsClicked()));
        QSignalSpy wakeSpy(root, SIGNAL(wakeClicked()));

        // 2. 在线无注入回退列表：仅 4 个合法项，无 stream_settings
        root->setProperty("online", true);
        root->setProperty("paired", true);
        root->setProperty("supportsWakeOnLan", true);
        scene.renderStableFrames(4);

        const QVariantList onlineTools = root->property("effectiveToolbarTools").toList();
        QCOMPARE(onlineTools.size(), 4);
        QStringList onlineIds;
        for (const QVariant& itemVar : onlineTools) {
            const QString id = itemVar.toMap().value(QStringLiteral("id")).toString();
            QVERIFY(validIds.contains(id));
            QVERIFY(id != QStringLiteral("stream_settings"));
            onlineIds.append(id);
        }
        QCOMPARE(onlineIds,
                 (QStringList{
                     QStringLiteral("diagnostics"),
                     QStringLiteral("select_address"),
                     QStringLiteral("display_target"),
                     QStringLiteral("file_transfer"),
                 }));
        QVERIFY(scene.findChildItem(QStringLiteral("toolbarSlot_stream_settings")) == nullptr);
        QVERIFY(scene.findChildItem(QStringLiteral("toolbarSlot_wake_on_lan")) == nullptr);
        QQuickItem* fileSlot = scene.findChildItem(QStringLiteral("toolbarSlot_file_transfer"));
        QQuickItem* diagSlot = scene.findChildItem(QStringLiteral("toolbarSlot_diagnostics"));
        QVERIFY(fileSlot && diagSlot);

        scene.sendMouseClick(itemSceneRect(fileSlot).center());
        QCOMPARE(toolSpy.count(), 1);
        QCOMPARE(toolSpy.at(0).at(0).toString(), QStringLiteral("file_transfer"));

        scene.sendMouseClick(itemSceneRect(diagSlot).center());
        QCOMPARE(toolSpy.count(), 2);
        QCOMPARE(toolSpy.at(1).at(0).toString(), QStringLiteral("diagnostics"));
        QCOMPARE(diagSpy.count(), 1);

        // 3. 离线 + 支持 WOL：第 4 项回退为远程唤醒 wake_on_lan，无 stream_settings
        root->setProperty("online", false);
        root->setProperty("supportsWakeOnLan", true);
        scene.renderStableFrames(4);

        const QVariantList offlineWolTools = root->property("effectiveToolbarTools").toList();
        QCOMPARE(offlineWolTools.size(), 4);
        QCOMPARE(offlineWolTools.at(3).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("wake_on_lan"));
        QCOMPARE(offlineWolTools.at(3).toMap().value(QStringLiteral("enabled")).toBool(), true);
        QCOMPARE(offlineWolTools.at(0).toMap().value(QStringLiteral("enabled")).toBool(), false);
        QVERIFY(scene.findChildItem(QStringLiteral("toolbarSlot_stream_settings")) == nullptr);

        QQuickItem* wolSlot = scene.findChildItem(QStringLiteral("toolbarSlot_wake_on_lan"));
        QQuickItem* offlineDiagSlot = scene.findChildItem(QStringLiteral("toolbarSlot_diagnostics"));
        QVERIFY(wolSlot && offlineDiagSlot);

        // 离线时 diagnostics 禁用，点击不触发
        const int beforeDisabledCount = toolSpy.count();
        scene.sendMouseClick(itemSceneRect(offlineDiagSlot).center());
        QCOMPARE(toolSpy.count(), beforeDisabledCount);

        scene.sendMouseClick(itemSceneRect(wolSlot).center());
        QCOMPARE(toolSpy.count(), beforeDisabledCount + 1);
        QCOMPARE(toolSpy.at(beforeDisabledCount).at(0).toString(), QStringLiteral("wake_on_lan"));
        QCOMPARE(wakeSpy.count(), 1);

        // 4. 离线 + 不支持 WOL：无 wake_on_lan 也无 stream_settings，file_transfer 呈禁用态
        root->setProperty("supportsWakeOnLan", false);
        scene.renderStableFrames(4);

        const QVariantList offlineNoWolTools = root->property("effectiveToolbarTools").toList();
        QCOMPARE(offlineNoWolTools.size(), 4);
        QCOMPARE(offlineNoWolTools.at(3).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("file_transfer"));
        QCOMPARE(offlineNoWolTools.at(3).toMap().value(QStringLiteral("enabled")).toBool(), false);
        QVERIFY(scene.findChildItem(QStringLiteral("toolbarSlot_wake_on_lan")) == nullptr);
        QVERIFY(scene.findChildItem(QStringLiteral("toolbarSlot_stream_settings")) == nullptr);

        // 5. UuPreviewShell.qml 可无错加载且左侧主导航「设置」仍可用
        OffscreenMoreToolsScene previewScene(
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuPreviewShell.qml")),
            920, 680, 1.0);
        QVERIFY2(previewScene.isReady(), "UuPreviewShell.qml failed to load after removing devicePreferencesClicked");
        QQuickItem* previewRoot = previewScene.rootItem();
        QVERIFY(previewRoot != nullptr);
        QCOMPARE(previewRoot->property("previewState").toString(), QStringLiteral("01_settings"));
    }
};

} // namespace

int main(int argc, char* argv[])
{
    // 强制离屏 D3D11 RHI 与 200% DPI，严禁弹出前台 GUI 窗口
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");
    qputenv("QT_SCALE_FACTOR", "2");

    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"));
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/consola.ttf"));
    app.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));

    Rc3MoreToolsTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
