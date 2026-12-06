#include "streaming/video/overlaymenupanel.h"

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QtTest>

#include <vector>

class Rc3MenuNoShortcutsTest : public QObject
{
    Q_OBJECT

private:
    static void verifyRowsHaveNoShortcutsAndNoElide(
        const std::vector<OverlayMenuPanel::CascadeRow>& rows,
        const QFont& labelFont,
        int contentWidth,
        bool isPrimary,
        const QString& scopeName)
    {
        const QFontMetrics lfm(labelFont);
        for (const auto& row : rows) {
            QVERIFY2(row.shortcut.isEmpty(),
                     qPrintable(QStringLiteral("%1 row '%2' still has shortcut '%3'")
                                    .arg(scopeName, row.id, row.shortcut)));
            QVERIFY2(!row.label.contains(QStringLiteral("Ctrl+Alt+Shift"), Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("%1 row '%2' label contains Ctrl+Alt+Shift: %3")
                                    .arg(scopeName, row.id, row.label)));
            QVERIFY2(!row.sublabel.contains(QStringLiteral("Ctrl+Alt+Shift"), Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("%1 row '%2' sublabel contains Ctrl+Alt+Shift: %3")
                                    .arg(scopeName, row.id, row.sublabel)));

            if (row.kind == OverlayMenuPanel::RowKind::Divider ||
                row.kind == OverlayMenuPanel::RowKind::GroupHeader ||
                row.kind == OverlayMenuPanel::RowKind::BitrateSlider ||
                row.label.isEmpty()) {
                continue;
            }

            int availW = 0;
            if (isPrimary) {
                const int textLeft = row.iconName.isEmpty() ? 14 : 38;
                const int rightLimit = (row.kind == OverlayMenuPanel::RowKind::SubmenuTrigger)
                                           ? (contentWidth - 30)
                                           : (contentWidth - 12);
                availW = qMax(20, rightLimit - textLeft);
            } else {
                const int leftX = row.iconName.isEmpty() ? 12 : 34;
                int rightLimit = contentWidth - 12;
                if (row.checkKind != OverlayMenuPanel::CheckKind::None) {
                    rightLimit -= 18;
                }
                if (!row.timingBadge.isEmpty() &&
                    row.kind == OverlayMenuPanel::RowKind::ReconnectTrigger) {
                    // ReconnectTrigger badge reserves badge width + 6 dp gap
                    QFont badgeFont;
                    badgeFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
                    badgeFont.setPixelSize(10);
                    const QFontMetrics bfm(badgeFont);
                    rightLimit -= (bfm.horizontalAdvance(row.timingBadge) + 10 + 6);
                }
                availW = qMax(24, rightLimit - leftX);
            }

            const QString elided = lfm.elidedText(row.label, Qt::ElideRight, availW);
            QVERIFY2(elided == row.label && !elided.contains(QChar(0x2026)),
                     qPrintable(QStringLiteral("%1 row '%2' label '%3' elided to '%4' (availW=%5, textW=%6)")
                                    .arg(scopeName, row.id, row.label, elided)
                                    .arg(availW)
                                    .arg(lfm.horizontalAdvance(row.label))));
            QVERIFY2(lfm.horizontalAdvance(row.label) <= availW,
                     qPrintable(QStringLiteral("%1 row '%2' label '%3' width %4 exceeds availW %5")
                                    .arg(scopeName, row.id, row.label)
                                    .arg(lfm.horizontalAdvance(row.label))
                                    .arg(availW)));
        }
    }

    static QImage renderPrimaryDpr2(OverlayMenuPanel& panel)
    {
        constexpr qreal kDpr = 2.0;
        const QSize logicalSize = panel.size();
        QImage img(logicalSize * kDpr, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(kDpr);
        img.fill(Qt::transparent);
        QPainter p(&img);
        panel.paintOverlay(p);
        return img;
    }

    static QImage renderSubmenuDpr2(OverlayMenuPanel& panel)
    {
        constexpr qreal kDpr = 2.0;
        const QSize logicalSize = panel.secondaryWindow()->size();
        QImage img(logicalSize * kDpr, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(kDpr);
        img.fill(Qt::transparent);
        QPainter p(&img);
        panel.paintSubmenuOverlay(p);
        return img;
    }

private slots:
    void primaryMenuHasNoShortcutsExactExitLabelsAndNoElide()
    {
        OverlayMenuPanel panel;

        for (const bool fullscreen : { false, true }) {
            OverlayMenuPanel::SessionMenuState st;
            st.isFullscreen = fullscreen;
            panel.updateSessionMenuState(st);

            verifyRowsHaveNoShortcutsAndNoElide(
                panel.m_PrimaryRows,
                panel.m_LabelFont,
                CascadeMenuLayout::kPrimaryWidthDp,
                true,
                fullscreen ? QStringLiteral("primary(fullscreen)") : QStringLiteral("primary(windowed)"));

            auto findLabel = [&](const QString& id) -> QString {
                for (const auto& r : panel.m_PrimaryRows) {
                    if (r.id == id) {
                        return r.label;
                    }
                }
                return {};
            };

            QCOMPARE(findLabel(QStringLiteral("toggle_fullscreen")),
                     fullscreen ? QStringLiteral("退出全屏") : QStringLiteral("全屏"));
            QCOMPARE(findLabel(QStringLiteral("quit_disconnect")),
                     QStringLiteral("断开连接（保留远程应用）"));
            QCOMPARE(findLabel(QStringLiteral("quit_and_exit")),
                     QStringLiteral("退出远程应用并断开"));
        }
    }

    void allSevenSubmenusHaveNoShortcutsAndNoElide()
    {
        OverlayMenuPanel panel;

        const QStringList submenus = {
            QStringLiteral("display"),
            QStringLiteral("quality"),
            QStringLiteral("window"),
            QStringLiteral("sound"),
            QStringLiteral("peripherals"),
            QStringLiteral("tools"),
            QStringLiteral("more"),
        };

        // Exercise all conditional row branches (Sunshine cursor, gamepads, USB, PyroWave, etc.)
        for (const bool sunshine : { false, true }) {
            for (const bool absoluteMouse : { true, false }) {
                for (const bool pyrowave : { false, true }) {
                    OverlayMenuPanel::SessionMenuState st;
                    st.isFullscreen = sunshine;
                    st.pyrowaveActive = pyrowave;
                    st.pyrowaveAvailable = pyrowave;
                    st.sunshineAbrActive = sunshine;
                    panel.updateSessionMenuState(st);
                    panel.updateMouseState(absoluteMouse, true, sunshine, true);
                    panel.setGamepadHints(true, GamepadUiStyleXbox, false, QStringLiteral("LB+RB+Start+Back"));
                    panel.updateRemoteUsbState(
                        true,
                        OverlayMenuPanel::RemoteUsbState::Available,
                        { { QStringLiteral("usb-1"), QStringLiteral("Xbox 无线控制器"), QStringLiteral("045E:02FE"), true } },
                        {},
                        {});

                    for (const QString& subId : submenus) {
                        const auto rows = panel.buildSubmenuRows(subId);
                        QVERIFY2(!rows.empty(), qPrintable(QStringLiteral("Empty submenu: %1").arg(subId)));
                        verifyRowsHaveNoShortcutsAndNoElide(
                            rows,
                            panel.m_LabelFont,
                            CascadeMenuLayout::kSubmenuWidthDp,
                            false,
                            QStringLiteral("submenu(%1)").arg(subId));
                    }
                }
            }
        }
    }

    void paintBranchesIgnoreShortcutAndSaveDpr2Screenshot()
    {
        OverlayMenuPanel panel;
        OverlayMenuPanel::SessionMenuState st;
        st.isFullscreen = false;
        panel.updateSessionMenuState(st);
        panel.updateMouseState(true, true, true, true);
        panel.setGamepadHints(true, GamepadUiStyleXbox, false, QStringLiteral("LB+RB+Start+Back"));

        panel.showAtAnchorPoint(0, 0, 1920, 1080, QPoint(40, 40), false, false);
        panel.openSubmenu(QStringLiteral("peripherals"));
        QVERIFY(panel.m_Visible);
        QVERIFY(panel.secondaryWindow() && panel.secondaryWindow()->isVisible());

        const QImage cleanPrimary = renderPrimaryDpr2(panel);
        const QImage cleanSubmenu = renderSubmenuDpr2(panel);

        // Verify DPR=2 physical resolution matches 2x logical window size
        QCOMPARE(cleanPrimary.devicePixelRatio(), 2.0);
        QCOMPARE(cleanSubmenu.devicePixelRatio(), 2.0);
        QCOMPARE(cleanPrimary.size(), panel.size() * 2);
        QCOMPARE(cleanSubmenu.size(), panel.secondaryWindow()->size() * 2);

        // Even if someone injects a shortcut string directly into CascadeRow,
        // paintOverlay() and paintSubmenuOverlay() must render zero shortcut pixels.
        for (auto& r : panel.m_PrimaryRows) {
            if (r.kind == OverlayMenuPanel::RowKind::Action) {
                r.shortcut = QStringLiteral("Ctrl+Alt+Shift+Q");
            }
        }
        for (auto& r : panel.m_SubmenuRows) {
            if (r.kind == OverlayMenuPanel::RowKind::Action ||
                r.kind == OverlayMenuPanel::RowKind::LocalAction) {
                r.shortcut = QStringLiteral("Ctrl+Alt+Shift+M");
            }
        }
        const QImage injectedPrimary = renderPrimaryDpr2(panel);
        const QImage injectedSubmenu = renderSubmenuDpr2(panel);
        QCOMPARE(injectedPrimary, cleanPrimary);
        QCOMPARE(injectedSubmenu, cleanSubmenu);

        // Re-restore clean state & verify ReconnectTrigger timingBadge still renders in display submenu
        panel.rebuildPrimaryRows();
        panel.openSubmenu(QStringLiteral("display"));
        const QImage displaySubmenu = renderSubmenuDpr2(panel);
        bool hasAccentPixelInReconnectBadge = false;
        const int reconnectTop = panel.rowTopOffset(panel.m_SubmenuRows, static_cast<int>(panel.m_SubmenuRows.size()) - 1)
                                 + OverlayMenuPanel::kShadowMargin;
        for (int y = reconnectTop * 2; y < (reconnectTop + 32) * 2; ++y) {
            for (int x = (CascadeMenuLayout::kSubmenuWidthDp - 70) * 2;
                 x < (CascadeMenuLayout::kSubmenuWidthDp - 12) * 2; ++x) {
                const QColor c = displaySubmenu.pixelColor(x, y);
                // ReconnectTrigger badge uses kBannerBg/kBadgeNextBg (#F0F5F8) + kTextSecondary (#5A6068)
                if (c.red() < 0x90 && c.green() < 0x90 && c.blue() < 0x90 && c.alpha() > 200) {
                    hasAccentPixelInReconnectBadge = true;
                    break;
                }
            }
            if (hasAccentPixelInReconnectBadge) {
                break;
            }
        }
        QVERIFY2(hasAccentPixelInReconnectBadge,
                 "RowKind::ReconnectTrigger timingBadge ('断开重连') must still be rendered");

        // Switch to peripherals submenu for final composite DPR=2 screenshot
        panel.openSubmenu(QStringLiteral("peripherals"));
        const QImage finalPrimary = renderPrimaryDpr2(panel);
        const QImage finalSubmenu = renderSubmenuDpr2(panel);

        const QRect primaryRect = panel.m_LastLayout.primaryRect;
        const QRect submenuRect = panel.m_LastLayout.submenuRect;
        const QRect combined = primaryRect.united(submenuRect);
        constexpr int kCanvasPad = 24;
        const QSize canvasLogical(combined.width() + kCanvasPad * 2,
                                  combined.height() + kCanvasPad * 2);

        QImage canvas(canvasLogical * 2, QImage::Format_ARGB32_Premultiplied);
        canvas.setDevicePixelRatio(2.0);
        canvas.fill(QColor(0x1E, 0x24, 0x30));

        {
            QPainter cp(&canvas);
            const QPoint primaryTopLeft = (primaryRect.topLeft() - combined.topLeft())
                                          + QPoint(kCanvasPad - OverlayMenuPanel::kShadowMargin,
                                                   kCanvasPad - OverlayMenuPanel::kShadowMargin);
            const QPoint submenuTopLeft = (submenuRect.topLeft() - combined.topLeft())
                                          + QPoint(kCanvasPad - OverlayMenuPanel::kShadowMargin,
                                                   kCanvasPad - OverlayMenuPanel::kShadowMargin);
            cp.drawImage(primaryTopLeft, finalPrimary);
            cp.drawImage(submenuTopLeft, finalSubmenu);
        }

        const QString screenshotDir = QStringLiteral(MOONLIGHT_RC3_SCREENSHOT_DIR);
        QVERIFY(QDir().mkpath(screenshotDir));
        const QString evidencePath = screenshotDir + QStringLiteral("/rc3_01_menu.png");
        QVERIFY2(canvas.save(evidencePath), qPrintable(QStringLiteral("Failed to save %1").arg(evidencePath)));

        panel.closeMenuImmediately();
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    const int msyhId = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    const int msyhBdId = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"));
    const int consolaId = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/consola.ttf"));
    if (msyhId < 0) {
        qWarning("Failed to load C:/Windows/Fonts/msyh.ttc (id=%d)", msyhId);
    }
    Q_UNUSED(msyhBdId);
    Q_UNUSED(consolaId);
    Rc3MenuNoShortcutsTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "main.moc"
