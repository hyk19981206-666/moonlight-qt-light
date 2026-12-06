#include "streaming/video/streamcontrolbarwindow.h"
#include "streaming/video/streamviewportgeometry.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <rhi/qrhi.h>

#include <algorithm>
#include <memory>

namespace {

bool colorClose(const QColor& a, const QColor& b, int tol = 12)
{
    return qAbs(a.red() - b.red()) <= tol &&
           qAbs(a.green() - b.green()) <= tol &&
           qAbs(a.blue() - b.blue()) <= tol;
}

int maxColorDiff(const QColor& a, const QColor& b)
{
    return qMax(qAbs(a.red() - b.red()),
                qMax(qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())));
}

QImage cropLogicalRect(const QImage& img, qreal dpr, const QRectF& logicalRect)
{
    const QRect pxRect(qRound(logicalRect.x() * dpr),
                       qRound(logicalRect.y() * dpr),
                       qRound(logicalRect.width() * dpr),
                       qRound(logicalRect.height() * dpr));
    return img.copy(pxRect.intersected(img.rect()));
}

QColor sampleLogical(const QImage& img, qreal dpr, qreal lx, qreal ly)
{
    const int px = qBound(0, qRound(lx * dpr), img.width() - 1);
    const int py = qBound(0, qRound(ly * dpr), img.height() - 1);
    return img.pixelColor(px, py);
}

bool hasPixelMatching(const QImage& img, qreal dpr, const QRectF& logicalRect, const QColor& target, int tol = 14)
{
    const QRect sub = QRect(qRound(logicalRect.x() * dpr),
                            qRound(logicalRect.y() * dpr),
                            qRound(logicalRect.width() * dpr),
                            qRound(logicalRect.height() * dpr)).intersected(img.rect());
    for (int y = sub.top(); y <= sub.bottom(); ++y) {
        for (int x = sub.left(); x <= sub.right(); ++x) {
            if (colorClose(img.pixelColor(x, y), target, tol)) {
                return true;
            }
        }
    }
    return false;
}

QString artifactPath(const QString& name)
{
    const QString dir = QStringLiteral(MOONLIGHT_ARTIFACT_DIR);
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + name;
}

class OffscreenQmlScene
{
public:
    OffscreenQmlScene(const QUrl& qmlUrl, int logicalW, int logicalH, qreal dpr)
        : m_dpr(dpr), m_logicalSize(logicalW, logicalH)
    {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        m_renderControl = std::make_unique<QQuickRenderControl>();
        m_window = std::make_unique<QQuickWindow>(m_renderControl.get());
        m_window->setGeometry(0, 0, logicalW, logicalH);

        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui"));

        m_component = std::make_unique<QQmlComponent>(m_engine.get(), qmlUrl);
        if (m_component->isError()) {
            qWarning() << "QML errors:" << m_component->errors();
            return;
        }
        QObject* obj = m_component->create();
        m_rootItem = qobject_cast<QQuickItem*>(obj);
        if (!m_rootItem) {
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
        m_ready = true;
    }

    ~OffscreenQmlScene()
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
    QQuickWindow* window() const { return m_window.get(); }
    qreal dpr() const { return m_dpr; }

    QImage renderFrame()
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

    void sendMouseMove(const QPointF& pos)
    {
        QMouseEvent ev(QEvent::MouseMove, pos, pos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &ev);
    }

    void sendMouseClick(const QPointF& pos)
    {
        QMouseEvent press(QEvent::MouseButtonPress, pos, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, pos, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_window.get(), &release);
    }

    void settleAndRender(int totalMs = 180)
    {
        const int steps = qMax(2, totalMs / 30);
        for (int i = 0; i < steps; ++i) {
            QCoreApplication::processEvents();
            QTest::qWait(30);
            renderFrame();
        }
    }

private:
    qreal m_dpr = 2.0;
    QSize m_logicalSize;
    std::unique_ptr<QQuickRenderControl> m_renderControl;
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QQmlComponent> m_component;
    QQuickItem* m_rootItem = nullptr;
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiRenderBuffer> m_dsBuffer;
    std::unique_ptr<QRhiTextureRenderTarget> m_rt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_rpDesc;
    bool m_ready = false;
};

class ObservedBar : public StreamControlBarWindow
{
public:
    QImage pixels;
    int paintCount = 0;

    QRect buttonRect(int index) const
    {
        const int w = width();
        const int h = height();
        constexpr int kCloseW = 44;
        constexpr int kWinBtnW = 42;
        constexpr int kControlCenterW = 92;
        constexpr int kMicW = 34;
        constexpr int kBtnH = 28;
        const int btnY = (h - kBtnH) / 2;

        int rightEdge = w;
        const QRect closeRect(rightEdge - kCloseW, 0, kCloseW, h);
        rightEdge -= kCloseW;
        const QRect maxRect(rightEdge - kWinBtnW, 0, kWinBtnW, h);
        rightEdge -= kWinBtnW;
        const QRect minRect(rightEdge - kWinBtnW, 0, kWinBtnW, h);
        rightEdge -= kWinBtnW + 12;
        const QRect ccRect(rightEdge - kControlCenterW, btnY, kControlCenterW, kBtnH);
        rightEdge -= kControlCenterW + 6;
        const QRect micRect(rightEdge - kMicW, btnY, kMicW, kBtnH);

        switch (index) {
        case 0: return micRect;
        case 1: return ccRect;
        case 2: return minRect;
        case 3: return maxRect;
        case 4: return closeRect;
        default: return {};
        }
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        StreamControlBarWindow::paintEvent(event);
        QPoint offset;
        auto* device = redirected(&offset);
        if (device != nullptr && device->devType() == QInternal::Image) {
            pixels = static_cast<const QImage*>(device)->copy();
            ++paintCount;
        }
    }
};

} // namespace

class ChromeVisualsTest : public QObject
{
    Q_OBJECT

private:
    QQuickItem* findButtonMouseArea(QQuickItem* btn)
    {
        if (!btn) {
            return nullptr;
        }
        const auto children = btn->findChildren<QQuickItem*>();
        for (QQuickItem* child : children) {
            if (child && child->acceptedMouseButtons() != Qt::NoButton &&
                qFuzzyCompare(child->width(), btn->width()) &&
                qFuzzyCompare(child->height(), btn->height())) {
                return child;
            }
        }
        return nullptr;
    }

    QQuickItem* findChildWithHeight(QQuickItem* root, qreal h)
    {
        if (!root) {
            return nullptr;
        }
        if (qAbs(root->height() - h) < 0.5 && root->width() > 300) {
            return root;
        }
        const auto children = root->childItems();
        for (QQuickItem* c : children) {
            if (QQuickItem* found = findChildWithHeight(c, h)) {
                return found;
            }
        }
        return nullptr;
    }

private slots:
    void deviceCoverTopRoundedCornersAndSeam()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString customImgPath = tempDir.filePath(QStringLiteral("cover_vivid.png"));
        {
            QImage vivid(600, 240, QImage::Format_ARGB32);
            vivid.fill(QColor(0xE0, 0x3A, 0x7A)); // Vivid magenta-pink to catch any corner leak.
            QVERIFY(vivid.save(customImgPath));
        }

        const qreal dpr = qGuiApp->devicePixelRatio();
        OffscreenQmlScene scene(
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuDeviceDetailPane.qml")),
            760, 560, dpr);
        QVERIFY(scene.isReady());
        QQuickItem* root = scene.rootItem();
        QVERIFY(root != nullptr);
        qInfo() << "QML UuDeviceDetailPane D3D11 RHI DPR:" << dpr;

        scene.settleAndRender(90);
        QQuickItem* coverArea = findChildWithHeight(root, 240.0);
        QVERIFY(coverArea != nullptr);

        const QColor contentBg(0xF7, 0xFB, 0xFE);
        const QColor cardWhite(0xFF, 0xFF, 0xFF);
        const QColor dividerGray(0xE5, 0xE5, 0xE5);

        struct StateCase {
            const char* name;
            bool online;
            const char* connState;
            QString coverUrl;
        };
        const StateCase cases[] = {
            {"online_gradient", true, "disconnected", QString()},
            {"custom_image", true, "disconnected", QUrl::fromLocalFile(customImgPath).toString()},
            {"connected_blur", true, "connected", QString()},
            {"offline_cover", false, "disconnected", QString()},
        };

        for (const auto& sc : cases) {
            root->setProperty("online", sc.online);
            root->setProperty("connectionState", QString::fromLatin1(sc.connState));
            root->setProperty("coverSource", sc.coverUrl.isEmpty() ? QVariant(QUrl()) : QVariant(QUrl(sc.coverUrl)));
            scene.settleAndRender(90);
            const QImage frame = scene.renderFrame();
            QVERIFY(!frame.isNull());

            const QPointF coverOrigin = coverArea->mapToScene(QPointF(0, 0));
            const qreal cw = coverArea->width();
            const qreal ch = coverArea->height();
            QVERIFY(cw > 400.0);
            QCOMPARE(ch, 240.0);

            const QImage cardSnap = cropLogicalRect(frame, dpr, QRectF(coverOrigin.x() - 4, coverOrigin.y() - 4, cw + 8, ch + 60));
            cardSnap.save(artifactPath(QStringLiteral("cover_%1.png").arg(QString::fromLatin1(sc.name))));

            // 1. Top-left and top-right extreme corners (inside the 8 dp corner cutout) must reveal bgContent (#F7FBFE), NOT cover color.
            const QColor tlCorner = sampleLogical(frame, dpr, coverOrigin.x() + 0.5, coverOrigin.y() + 0.5);
            const QColor trCorner = sampleLogical(frame, dpr, coverOrigin.x() + cw - 1.5, coverOrigin.y() + 0.5);
            QVERIFY2(colorClose(tlCorner, contentBg, 10),
                     qPrintable(QStringLiteral("%1 top-left leaked: %2").arg(sc.name, tlCorner.name())));
            QVERIFY2(colorClose(trCorner, contentBg, 10),
                     qPrintable(QStringLiteral("%1 top-right leaked: %2").arg(sc.name, trCorner.name())));

            // 2. Inside the rounded corner (x=14, y=14) and top-right (cw-15, 14) must show active cover pixels (distinct from bgContent and cardWhite).
            const QColor tlInside = sampleLogical(frame, dpr, coverOrigin.x() + 14.0, coverOrigin.y() + 14.0);
            const QColor trInside = sampleLogical(frame, dpr, coverOrigin.x() + cw - 15.0, coverOrigin.y() + 14.0);
            QVERIFY2(maxColorDiff(tlInside, contentBg) > 20 && maxColorDiff(tlInside, cardWhite) > 20,
                     qPrintable(QStringLiteral("%1 tlInside missing cover: %2").arg(sc.name, tlInside.name())));
            QVERIFY2(maxColorDiff(trInside, contentBg) > 20 && maxColorDiff(trInside, cardWhite) > 20,
                     qPrintable(QStringLiteral("%1 trInside missing cover: %2").arg(sc.name, trInside.name())));

            if (QByteArray(sc.name) == "custom_image") {
                const QColor vivid(0xE0, 0x3A, 0x7A);
                QVERIFY2(colorClose(tlInside, vivid, 12),
                         qPrintable(QStringLiteral("custom_image tlInside expected vivid, got %1").arg(tlInside.name())));
                QVERIFY2(colorClose(trInside, vivid, 12),
                         qPrintable(QStringLiteral("custom_image trInside expected vivid, got %1").arg(trInside.name())));
            }

            // 3. Bottom seam of cover (y = ch - 1.5, both far-left x=2.5 and far-right x=cw-3.5) must stay square & flush with divider!
            const QColor blSeam = sampleLogical(frame, dpr, coverOrigin.x() + 2.5, coverOrigin.y() + ch - 1.5);
            const QColor brSeam = sampleLogical(frame, dpr, coverOrigin.x() + cw - 3.5, coverOrigin.y() + ch - 1.5);
            QVERIFY2(maxColorDiff(blSeam, contentBg) > 18 && maxColorDiff(blSeam, cardWhite) > 18,
                     qPrintable(QStringLiteral("%1 bottom-left seam rounded/leaked: %2").arg(sc.name, blSeam.name())));
            QVERIFY2(maxColorDiff(brSeam, contentBg) > 18 && maxColorDiff(brSeam, cardWhite) > 18,
                     qPrintable(QStringLiteral("%1 bottom-right seam rounded/leaked: %2").arg(sc.name, brSeam.name())));

            // 4. Divider line right below cover (y = ch) and white action bar below (y = ch + 18), plus rounded bottom card corners.
            QVERIFY2(hasPixelMatching(frame, dpr, QRectF(coverOrigin.x() + cw * 0.5, coverOrigin.y() + ch - 0.5, 1.0, 2.0), dividerGray, 14),
                     qPrintable(QStringLiteral("%1 divider line (#E5E5E5) not found below cover").arg(sc.name)));

            const QColor actionBarFill = sampleLogical(frame, dpr, coverOrigin.x() + 20.0, coverOrigin.y() + ch + 18.0);
            QVERIFY2(colorClose(actionBarFill, cardWhite, 8),
                     qPrintable(QStringLiteral("%1 actionBar bg unexpected: %2").arg(sc.name, actionBarFill.name())));

            const QColor cardBottomLeftOutside = sampleLogical(frame, dpr, coverOrigin.x() + 0.5, coverOrigin.y() + ch + 54.0);
            QVERIFY2(colorClose(cardBottomLeftOutside, contentBg, 10),
                     qPrintable(QStringLiteral("%1 card bottom-left corner unexpected: %2").arg(sc.name, cardBottomLeftOutside.name())));
        }
    }

    void mainTitleBarThreeButtonsCursorAndHover()
    {
        const qreal dpr = qGuiApp->devicePixelRatio();
        OffscreenQmlScene scene(
            QUrl::fromLocalFile(QStringLiteral(MOONLIGHT_APP_SRC_DIR "/gui/uu/UuTitleBar.qml")),
            920, 48, dpr);
        QVERIFY(scene.isReady());
        QQuickItem* root = scene.rootItem();
        QVERIFY(root != nullptr);

        scene.settleAndRender(90);

        QQuickItem* menuBtn = root->property("menuButtonItem").value<QQuickItem*>();
        QVERIFY(menuBtn != nullptr);

        QQuickItem* rightControls = menuBtn->parentItem();
        QVERIFY(rightControls != nullptr);
        QList<QQuickItem*> buttons;
        const auto siblings = rightControls->childItems();
        for (QQuickItem* item : siblings) {
            if (item && qAbs(item->width() - 36.0) < 0.5 && qAbs(item->height() - 32.0) < 0.5) {
                buttons.append(item);
            }
        }
        std::sort(buttons.begin(), buttons.end(), [](QQuickItem* a, QQuickItem* b) {
            return a->mapToScene(QPointF(0, 0)).x() < b->mapToScene(QPointF(0, 0)).x();
        });
        QCOMPARE(buttons.size(), 3);
        QCOMPARE(buttons[0], menuBtn);

        QQuickItem* minBtn = buttons[1];
        QQuickItem* closeBtn = buttons[2];

        // Idle baseline screenshot
        scene.sendMouseMove(QPointF(400, 24));
        scene.settleAndRender(180);
        const QImage idleImg = scene.renderFrame();
        idleImg.save(artifactPath(QStringLiteral("main_titlebar_idle.png")));

        const QColor idleBg(0xF7, 0xFB, 0xFE);
        const QColor hoverGray(0xF1, 0xF5, 0xF9);
        const QColor closeRed(0xE8, 0x11, 0x23);
        const QColor whiteColor(0xFF, 0xFF, 0xFF);

        QSignalSpy menuSpy(root, SIGNAL(menuClicked()));
        QSignalSpy minSpy(root, SIGNAL(minimizeClicked()));
        QSignalSpy closeSpy(root, SIGNAL(closeClicked()));

        struct BtnCase {
            const char* name;
            QQuickItem* item;
            bool isClose;
            QSignalSpy* spy;
        };
        const BtnCase cases[] = {
            {"menu", menuBtn, false, &menuSpy},
            {"minimize", minBtn, false, &minSpy},
            {"close", closeBtn, true, &closeSpy},
        };

        for (const auto& bc : cases) {
            QQuickItem* ma = findButtonMouseArea(bc.item);
            QVERIFY2(ma != nullptr, bc.name);
            QCOMPARE(ma->cursor().shape(), Qt::ArrowCursor);

            const QPointF topLeft = bc.item->mapToScene(QPointF(0, 0));
            const QPointF center(topLeft.x() + bc.item->width() * 0.5,
                                 topLeft.y() + bc.item->height() * 0.5);
            const qreal bgSampleX = topLeft.x() + 4.0;
            const qreal bgSampleY = topLeft.y() + 4.0;

            QVERIFY2(colorClose(sampleLogical(idleImg, dpr, bgSampleX, bgSampleY), idleBg, 8), bc.name);

            scene.sendMouseMove(center);
            scene.settleAndRender(180); // Allow 120ms ColorAnimation to complete.
            const QImage hoverImg = scene.renderFrame();
            hoverImg.save(artifactPath(QStringLiteral("main_titlebar_hover_%1.png").arg(QString::fromLatin1(bc.name))));

            const QColor hoveredBg = sampleLogical(hoverImg, dpr, bgSampleX, bgSampleY);
            if (bc.isClose) {
                QVERIFY2(colorClose(hoveredBg, closeRed, 14),
                         qPrintable(QStringLiteral("close hover bg expected #E81123, got %1").arg(hoveredBg.name())));
                const QRectF iconBox(topLeft.x() + 10.0, topLeft.y() + 8.0, 16.0, 16.0);
                QVERIFY2(hasPixelMatching(hoverImg, dpr, iconBox, whiteColor, 20),
                         "Close icon did not turn white on hover");
            } else {
                QVERIFY2(colorClose(hoveredBg, hoverGray, 10),
                         qPrintable(QStringLiteral("%1 hover bg expected #F1F5F9, got %2").arg(bc.name, hoveredBg.name())));
                QVERIFY(maxColorDiff(hoveredBg, idleBg) >= 5);
            }

            scene.sendMouseClick(center);
            QTRY_COMPARE(bc.spy->count(), 1);

            scene.sendMouseMove(QPointF(400, 24));
            scene.settleAndRender(180);
            const QImage afterLeaveImg = scene.renderFrame();
            const QColor restoredBg = sampleLogical(afterLeaveImg, dpr, bgSampleX, bgSampleY);
            QVERIFY2(colorClose(restoredBg, idleBg, 8),
                     qPrintable(QStringLiteral("%1 leave bg did not restore: %2").arg(bc.name, restoredBg.name())));
        }
    }

    void streamControlBarFiveButtonsCursorHoverAndActiveStates()
    {
        ObservedBar bar;
        const QRect parentRect(0, 0, 1280, 720);
        bar.setHostName(QStringLiteral("Host-RC2"));
        bar.setDisplayTarget(QStringLiteral("2560x1440 · 60fps"));
        bar.setStreamWindowState(false, false);

        int micClicks = 0;
        int ccClicks = 0;
        int minClicks = 0;
        int maxClicks = 0;
        int closeClicks = 0;
        bar.setMicToggleCallback([&]() { ++micClicks; });
        bar.setControlCenterCallback([&](const QPoint&) { ++ccClicks; });
        bar.setMinimizeCallback([&]() { ++minClicks; });
        bar.setMaximizeToggleCallback([&]() { ++maxClicks; });
        bar.setCloseCallback([&]() { ++closeClicks; });

        bar.showBar(parentRect);
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QTRY_VERIFY(bar.paintCount >= 1);
        QVERIFY(!bar.pixels.isNull());
        const qreal dpr = bar.devicePixelRatio();
        qInfo() << "StreamControlBar DPR:" << dpr << "raster size:" << bar.pixels.size();

        const QImage idleImg = bar.pixels.copy();
        idleImg.save(artifactPath(QStringLiteral("stream_bar_idle.png")));
        QCOMPARE(bar.cursor().shape(), Qt::ArrowCursor);

        const QColor barWhite(0xFF, 0xFF, 0xFF);
        const QColor hoverGray(0xF1, 0xF5, 0xF9);
        const QColor closeRed(0xE8, 0x11, 0x23);
        const QColor whiteColor(0xFF, 0xFF, 0xFF);
        const QColor themeBlue(0x3B, 0x7E, 0xEF);

        struct StreamBtn {
            const char* name;
            int index;
            bool isClose;
            int* clickCount;
        };
        const StreamBtn btns[] = {
            {"mic", 0, false, &micClicks},
            {"control_center", 1, false, &ccClicks},
            {"minimize", 2, false, &minClicks},
            {"maximize", 3, false, &maxClicks},
            {"close", 4, true, &closeClicks},
        };

        for (const auto& b : btns) {
            const QRect r = bar.buttonRect(b.index);
            QVERIFY(!r.isEmpty());
            const QPoint center = r.center();
            const qreal bgSampleX = r.left() + 4.0;
            const qreal bgSampleY = r.top() + 4.0;

            QVERIFY2(colorClose(sampleLogical(idleImg, dpr, bgSampleX, bgSampleY), barWhite, 6), b.name);

            const int prevPaintCount = bar.paintCount;
            QTest::mouseMove(&bar, center);
            QTRY_VERIFY(bar.paintCount > prevPaintCount);
            QCOMPARE(bar.cursor().shape(), Qt::ArrowCursor);

            const QImage hoverImg = bar.pixels.copy();
            hoverImg.save(artifactPath(QStringLiteral("stream_bar_hover_%1.png").arg(QString::fromLatin1(b.name))));

            const QColor hoveredBg = sampleLogical(hoverImg, dpr, bgSampleX, bgSampleY);
            if (b.isClose) {
                QVERIFY2(colorClose(hoveredBg, closeRed, 10),
                         qPrintable(QStringLiteral("stream close hover expected #E81123, got %1").arg(hoveredBg.name())));
                const QRectF iconBox(r.center().x() - 8.0, r.center().y() - 8.0, 16.0, 16.0);
                // Allow anti-aliased light-pink-white pixels on DPR=1 (bg is #E81123 where G=17, B=35).
                QVERIFY2(hasPixelMatching(hoverImg, dpr, iconBox, whiteColor, 85),
                         "Stream close icon did not turn white on hover");
            } else {
                QVERIFY2(colorClose(hoveredBg, hoverGray, 8),
                         qPrintable(QStringLiteral("stream %1 hover expected #F1F5F9, got %2").arg(b.name, hoveredBg.name())));
                QVERIFY(maxColorDiff(hoveredBg, barWhite) >= 6);
            }

            QTest::mouseClick(&bar, Qt::LeftButton, Qt::NoModifier, center);
            QTRY_COMPARE(*b.clickCount, 1);

            const int beforeLeavePaint = bar.paintCount;
            QEvent leaveEv(QEvent::Leave);
            QCoreApplication::sendEvent(&bar, &leaveEv);
            QTRY_VERIFY(bar.paintCount > beforeLeavePaint);
            QCOMPARE(bar.cursor().shape(), Qt::ArrowCursor);

            const QColor restoredBg = sampleLogical(bar.pixels, dpr, bgSampleX, bgSampleY);
            QVERIFY2(colorClose(restoredBg, barWhite, 6),
                     qPrintable(QStringLiteral("stream %1 leave did not restore: %2").arg(b.name, restoredBg.name())));
        }

        // Verify active states (mic active + control center open):
        const int beforeActivatePaint = bar.paintCount;
        bar.setMicrophoneActive(true);
        bar.setMenuOpenState(true);
        QTRY_VERIFY(bar.paintCount > beforeActivatePaint);

        const QImage activeIdleImg = bar.pixels.copy();
        activeIdleImg.save(artifactPath(QStringLiteral("stream_bar_active_idle.png")));

        const QRect micRect = bar.buttonRect(0);
        const QRect ccRect = bar.buttonRect(1);
        QVERIFY2(hasPixelMatching(activeIdleImg, dpr, QRectF(micRect), themeBlue, 20),
                 "Active mic must display theme blue accent");
        QVERIFY2(hasPixelMatching(activeIdleImg, dpr, QRectF(ccRect), themeBlue, 20),
                 "Open control center must display theme blue accent");

        // Hover active mic
        {
            const int p0 = bar.paintCount;
            QTest::mouseMove(&bar, micRect.center());
            QTRY_VERIFY(bar.paintCount > p0);
            QCOMPARE(bar.cursor().shape(), Qt::ArrowCursor);
            const QImage img = bar.pixels.copy();
            img.save(artifactPath(QStringLiteral("stream_bar_active_hover_mic.png")));

            const QColor idlePx = sampleLogical(activeIdleImg, dpr, micRect.left() + 4.0, micRect.top() + 4.0);
            const QColor hoverPx = sampleLogical(img, dpr, micRect.left() + 4.0, micRect.top() + 4.0);
            QVERIFY2(colorClose(idlePx, barWhite, 6), qPrintable(idlePx.name()));
            QVERIFY2(colorClose(hoverPx, hoverGray, 8), qPrintable(hoverPx.name()));
            QVERIFY(maxColorDiff(hoverPx, idlePx) >= 6);
        }

        // Hover active control center
        {
            const int p0 = bar.paintCount;
            QTest::mouseMove(&bar, ccRect.center());
            QTRY_VERIFY(bar.paintCount > p0);
            QCOMPARE(bar.cursor().shape(), Qt::ArrowCursor);
            const QImage img = bar.pixels.copy();
            img.save(artifactPath(QStringLiteral("stream_bar_active_hover_cc.png")));

            const QColor idlePx = sampleLogical(activeIdleImg, dpr, ccRect.left() + 4.0, ccRect.top() + 4.0);
            const QColor hoverPx = sampleLogical(img, dpr, ccRect.left() + 4.0, ccRect.top() + 4.0);
            QVERIFY2(colorClose(idlePx, barWhite, 6), qPrintable(idlePx.name()));
            QVERIFY2(colorClose(hoverPx, hoverGray, 8), qPrintable(hoverPx.name()));
            QVERIFY(maxColorDiff(hoverPx, idlePx) >= 6);
        }
    }
};

int main(int argc, char* argv[])
{
    // Strictly keep this test offscreen so no foreground desktop window is spawned.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "rhi");
    qputenv("QSG_RHI_BACKEND", "d3d11");
    if (qEnvironmentVariableIsEmpty("QT_SCALE_FACTOR")) {
        qputenv("QT_SCALE_FACTOR", "2");
    }

    QGuiApplication app(argc, argv);
    ChromeVisualsTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
