#include "overlaymenupanel.h"
#include "uuiconrenderer.h"

#include <QCoreApplication>
#include <QCursor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainterPath>
#include <QScreen>
#include <QtMath>
#include <algorithm>
#include <memory>

namespace {

constexpr qint64 kPointerGracePeriodMs = 300;
constexpr int kPointerCheckIntervalMs = 160;
constexpr int kBitrateCommitDelayMs = 420;
constexpr int kHoverSwitchDelayMs = 90;

// Modern light desktop palette tokens
const QColor kPanelBg(0xFF, 0xFF, 0xFF, 248);
const QColor kPanelBorder(0xE6, 0xE7, 0xE9);
const QColor kDivider(0xE5, 0xE5, 0xE5);
const QColor kTextPrimary(0x19, 0x1A, 0x1C);
const QColor kTextSecondary(0x5A, 0x60, 0x68);
const QColor kTextMuted(0x8A, 0x90, 0x99);
const QColor kTextDisabled(0xB2, 0xB7, 0xBF);
const QColor kAccent(0x3B, 0x7E, 0xEF);
const QColor kAccentHover(0x2F, 0x6F, 0xE0);
const QColor kDanger(0xC9, 0x4A, 0x52);
const QColor kDangerHoverBg(0xFD, 0xEC, 0xEC);
const QColor kHoverBg(0xE4, 0xE9, 0xEC);
const QColor kSelectedBg(0xEB, 0xF2, 0xFA);
const QColor kBannerBg(0xF0, 0xF5, 0xF8);
const QColor kBadgeInstantBg(0xF1, 0xF5, 0xF9);
const QColor kBadgeBitrateBg(0xE0, 0xF0, 0xFF);
const QColor kBadgeNextBg(0xF0, 0xF5, 0xF8);
const QColor kBadgeRejectBg(0xFD, 0xEC, 0xEC);
const QColor kSliderTrackBg(0xE4, 0xE9, 0xEC);

// Piecewise-linear bitrate scale (Kbps)
constexpr int kBitrateMinKbps = StreamRuntime::kMinRuntimeBitrateKbps;
constexpr int kBitrateMaxKbps = StreamRuntime::kMaxRuntimeBitrateKbps;
struct BitrateSegment {
    int maxKbps;
    int stepKbps;
};
constexpr BitrateSegment kBitrateSegments[] = {
    { 5000, 500 },
    { 20000, 1000 },
    { 50000, 2000 },
    { 100000, 5000 },
    { 200000, 10000 },
    { 400000, 50000 },
    { 800000, 100000 },
};

constexpr int bitrateSliderMaximum()
{
    int pos = 0;
    int segMin = kBitrateMinKbps;
    for (const auto& seg : kBitrateSegments) {
        pos += (seg.maxKbps - segMin) / seg.stepKbps;
        segMin = seg.maxKbps;
    }
    return pos;
}
constexpr int kBitrateSliderMax = bitrateSliderMaximum();

double bitrateToSliderPosition(int bitrateKbps)
{
    const int bitrate = qBound(kBitrateMinKbps, bitrateKbps, kBitrateMaxKbps);
    double pos = 0.0;
    int segMin = kBitrateMinKbps;
    for (const auto& seg : kBitrateSegments) {
        if (bitrate <= seg.maxKbps) {
            return pos + (bitrate - segMin) / double(seg.stepKbps);
        }
        pos += (seg.maxKbps - segMin) / double(seg.stepKbps);
        segMin = seg.maxKbps;
    }
    return pos;
}

int sliderPositionToBitrate(double sliderPos)
{
    const int pos = qBound(0, qRound(sliderPos), kBitrateSliderMax);
    int segStart = 0;
    int segMin = kBitrateMinKbps;
    for (const auto& seg : kBitrateSegments) {
        const int segSteps = (seg.maxKbps - segMin) / seg.stepKbps;
        if (pos <= segStart + segSteps) {
            return segMin + (pos - segStart) * seg.stepKbps;
        }
        segStart += segSteps;
        segMin = seg.maxKbps;
    }
    return kBitrateMaxKbps;
}

void drawRoundedPanelCard(QPainter& p, const QRect& contentRect, int radius)
{
    // Soft multi-pass shadow
    p.setPen(Qt::NoPen);
    for (int i = 3; i >= 1; --i) {
        const int alpha = (i == 1) ? 26 : (i == 2 ? 14 : 7);
        p.setBrush(QColor(0x19, 0x1A, 0x1C, alpha));
        p.drawRoundedRect(QRectF(contentRect).adjusted(-i + 1, i, i - 1, i + 2),
                          radius + i * 0.5, radius + i * 0.5);
    }

    // White rounded surface + crisp 1px border
    p.setBrush(kPanelBg);
    p.setPen(QPen(kPanelBorder, 1.0));
    p.drawRoundedRect(QRectF(contentRect).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

void drawScrollbar(QPainter& p, const QRect& viewport, int scrollY, int contentHeight)
{
    if (contentHeight <= viewport.height() || viewport.height() <= 8) {
        return;
    }
    const qreal visibleRatio = static_cast<qreal>(viewport.height()) / contentHeight;
    const int thumbH = qMax(24, qRound(viewport.height() * visibleRatio));
    const int maxScroll = qMax(1, contentHeight - viewport.height());
    const int trackTravel = qMax(1, viewport.height() - thumbH);
    const int thumbY = viewport.top() + qRound((static_cast<qreal>(scrollY) / maxScroll) * trackTravel);

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x8A, 0x90, 0x99, 120));
    p.drawRoundedRect(QRectF(viewport.right() - 5, thumbY, 3, thumbH), 1.5, 1.5);
}

} // namespace

// ============================================================================
// Secondary cascade submenu window (owned by OverlayMenuPanel)
// ============================================================================

class OverlayMenuPanel::SubmenuWindow final : public OverlayRasterWindow
{
public:
    SubmenuWindow(OverlayMenuPanel* owner, QWindow* parent, OverlayWindowMode mode)
        : OverlayRasterWindow(parent, mode), m_Owner(owner)
    {
        setFlags(OverlayWindowPolicy::flags(mode));
        QSurfaceFormat fmt;
        fmt.setAlphaBufferSize(8);
        setFormat(fmt);
    }

    void forceRepaint()
    {
        if (isExposed()) {
            update(QRect(0, 0, width(), height()));
            QEvent ev(QEvent::UpdateRequest);
            QCoreApplication::sendEvent(this, &ev);
        }
    }

protected:
    void paintOverlay(QPainter& painter) override
    {
        if (m_Owner) {
            m_Owner->paintSubmenuOverlay(painter);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (m_Owner) {
            m_Owner->handleSubmenuMouseMove(event);
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (m_Owner) {
            m_Owner->handleSubmenuMousePress(event);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (m_Owner) {
            m_Owner->handleSubmenuMouseRelease(event);
        }
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (m_Owner) {
            m_Owner->handleSubmenuWheel(event);
        }
    }

    bool event(QEvent* ev) override
    {
        if (ev->type() == QEvent::Leave && m_Owner) {
            m_Owner->handleSubmenuLeave();
        }
        return OverlayRasterWindow::event(ev);
    }

private:
    OverlayMenuPanel* m_Owner = nullptr;
};

// ============================================================================
// OverlayMenuPanel lifecycle & state updates
// ============================================================================

OverlayMenuPanel::OverlayMenuPanel(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode),
      m_WindowMode(windowMode)
{
    Q_ASSERT(m_WindowMode != OverlayWindowMode::WaylandSubsurface || parent != nullptr);
    setFlags(OverlayWindowPolicy::flags(m_WindowMode));

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    m_SubmenuWindow = new SubmenuWindow(this, parent, windowMode);

    m_LabelFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_LabelFont.setPixelSize(13);
    m_LabelFont.setWeight(QFont::Normal);

    m_SublabelFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_SublabelFont.setPixelSize(11);

    m_DetailFont.setFamily(QStringLiteral("Consolas"));
    m_DetailFont.setPixelSize(11);

    m_HeaderFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_HeaderFont.setPixelSize(11);
    m_HeaderFont.setWeight(QFont::Medium);

    m_BadgeFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_BadgeFont.setPixelSize(10);

    m_OpacityAnim = new QPropertyAnimation(this, "opacity", this);

    m_LeaveTimer.setSingleShot(true);
    connect(&m_LeaveTimer, &QTimer::timeout, this, [this]() {
        if (!m_Visible || !m_CloseWhenPointerOutside) {
            return;
        }
        if (OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)) {
            closeMenu();
            return;
        }
        if (!containsGlobalPoint(QCursor::pos())) {
            closeMenu();
        } else {
            schedulePointerOutsideCheck();
        }
    });

    m_HoverSwitchTimer.setSingleShot(true);
    connect(&m_HoverSwitchTimer, &QTimer::timeout, this, [this]() {
        if (!m_Visible || m_PendingHoverSubmenuId.isEmpty()) {
            return;
        }
        if (m_ActiveSubmenuId != m_PendingHoverSubmenuId) {
            openSubmenu(m_PendingHoverSubmenuId);
        }
    });

    m_BitrateCommitTimer.setSingleShot(true);
    connect(&m_BitrateCommitTimer, &QTimer::timeout, this, [this]() {
        commitBitrateNow();
    });

    rebuildPrimaryRows();
}

OverlayMenuPanel::~OverlayMenuPanel()
{
    closeMenuImmediately();
    delete m_SubmenuWindow;
    m_SubmenuWindow = nullptr;
}

QWindow* OverlayMenuPanel::secondaryWindow() const
{
    return m_SubmenuWindow;
}

bool OverlayMenuPanel::containsGlobalPoint(const QPoint& globalPoint) const
{
    if (!m_Visible) {
        return false;
    }
    const QRect primaryContent = m_LastLayout.primaryRect.isValid()
                                     ? m_LastLayout.primaryRect
                                     : geometry().adjusted(kShadowMargin, kShadowMargin,
                                                           -kShadowMargin, -kShadowMargin);
    if (primaryContent.contains(globalPoint)) {
        return true;
    }
    if (m_SubmenuWindow && m_SubmenuWindow->isVisible() && m_LastLayout.hasSubmenu) {
        if (m_LastLayout.submenuRect.contains(globalPoint)) {
            return true;
        }
        if (CascadeMenuLayout::isPointInHoverBridge(globalPoint, m_LastLayout)) {
            return true;
        }
    }
    return false;
}

QString OverlayMenuPanel::formatBitrateKbps(int kbps)
{
    if (kbps < 1000) {
        return QStringLiteral("%1 Kbps").arg(kbps);
    }
    if (kbps % 1000 == 0) {
        return QStringLiteral("%1 Mbps").arg(kbps / 1000);
    }
    return QStringLiteral("%1 Mbps").arg(kbps / 1000.0, 0, 'f', 1);
}

void OverlayMenuPanel::forceRepaintPrimary()
{
    if (isExposed()) {
        update(QRect(0, 0, width(), height()));
        QEvent ev(QEvent::UpdateRequest);
        QCoreApplication::sendEvent(this, &ev);
    }
}

void OverlayMenuPanel::forceRepaintSubmenu()
{
    if (m_SubmenuWindow && m_SubmenuWindow->isVisible()) {
        m_SubmenuWindow->forceRepaint();
    }
}

void OverlayMenuPanel::forceRepaintBoth()
{
    forceRepaintPrimary();
    forceRepaintSubmenu();
}

void OverlayMenuPanel::updateSessionMenuState(const SessionMenuState& state)
{
    m_SessionState = state;
    rebuildPrimaryRows();
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        relayoutPanels();
        forceRepaintBoth();
    }
}

void OverlayMenuPanel::updateMicrophoneState(bool enabled)
{
    m_MicEnabled = enabled;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateBitrateState(int bitrateKbps,
                                          StreamRuntime::BitrateApplyStatus status,
                                          const QString& statusText)
{
    const int clamped = qBound(kBitrateMinKbps, bitrateKbps > 0 ? bitrateKbps : 20000, kBitrateMaxKbps);
    if (!m_SliderDragging) {
        m_BitrateKbps = clamped;
        m_CommittedBitrateKbps = clamped;
    }
    m_BitrateStatus = status;
    m_BitrateStatusText = statusText;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateReconnectPrompt(bool hasPendingChanges,
                                             bool confirmExpanded,
                                             const QString& summaryText)
{
    const bool heightChanged = (m_HasPendingReconnectChanges != hasPendingChanges) ||
                               (m_ReconnectConfirmExpanded != confirmExpanded);
    m_HasPendingReconnectChanges = hasPendingChanges;
    m_ReconnectConfirmExpanded = confirmExpanded;
    m_ReconnectSummaryText = summaryText;
    if (m_Visible) {
        if (heightChanged) {
            relayoutPanels();
        }
        forceRepaintBoth();
    }
}

void OverlayMenuPanel::updateMenuPositionState(MenuAction activePlacementAction)
{
    m_ActivePlacementAction = activePlacementAction;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateGamepadMouseState(bool enabled)
{
    m_GamepadMouseEnabled = enabled;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateMouseState(bool absolute, bool localCursor,
                                        bool sunshineHost, bool captured)
{
    m_AbsoluteMouse = absolute;
    m_LocalCursor = localCursor;
    m_SunshineCursorShortcut = sunshineHost;
    m_MouseCaptured = captured;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateFileMappingState(FileMappingState state, const QString& detail)
{
    m_FileMappingState = state;
    m_FileMappingDetail = detail;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::updateRemoteUsbState(bool available,
                                            RemoteUsbState state,
                                            std::vector<RemoteUsbDevice> devices,
                                            const QString& activeDeviceId,
                                            const QString& detail)
{
    m_RemoteUsbAvailable = available;
    m_RemoteUsbState = state;
    m_RemoteUsbDevices = std::move(devices);
    m_RemoteUsbActiveDeviceId = activeDeviceId;
    m_RemoteUsbDetail = detail;
    rebuildActiveSubmenuRows();
    if (m_Visible) {
        relayoutPanels();
        forceRepaintSubmenu();
    }
}

void OverlayMenuPanel::setGamepadHints(bool has, GamepadUiStyle style, bool swapFaceButtons,
                                       const QString& quitComboGlyphs)
{
    if (m_HasGamepads != has || m_GamepadUiStyle != style ||
        m_SwapFaceButtons != swapFaceButtons || m_QuitComboGlyphs != quitComboGlyphs) {
        m_HasGamepads = has;
        m_GamepadUiStyle = style;
        m_SwapFaceButtons = swapFaceButtons;
        m_QuitComboGlyphs = quitComboGlyphs;
        rebuildPrimaryRows();
        rebuildActiveSubmenuRows();
        if (m_Visible) {
            relayoutPanels();
            forceRepaintBoth();
        }
    }
}

// ============================================================================
// Menu construction (2-level cascade stream menu contract)
// ============================================================================

void OverlayMenuPanel::rebuildPrimaryRows()
{
    m_PrimaryRows.clear();

    auto addSub = [&](const QString& id, const QString& icon, const QString& label) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::SubmenuTrigger;
        r.iconName = icon;
        r.label = label;
        r.submenuId = id;
        r.rowHeight = CascadeMenuLayout::kRowHeightDp;
        m_PrimaryRows.push_back(std::move(r));
    };

    auto addDiv = [&](const QString& id) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::Divider;
        r.rowHeight = 9;
        m_PrimaryRows.push_back(std::move(r));
    };

    addSub(QStringLiteral("display"), QStringLiteral("display"), QStringLiteral("显示"));
    addSub(QStringLiteral("quality"), QStringLiteral("quality"), QStringLiteral("画质"));
    addSub(QStringLiteral("window"), QStringLiteral("window-mode"), QStringLiteral("窗口"));
    addSub(QStringLiteral("sound"), QStringLiteral("sound-on"), QStringLiteral("声音"));
    addSub(QStringLiteral("peripherals"), QStringLiteral("gamepad"), QStringLiteral("外设"));
    addSub(QStringLiteral("tools"), QStringLiteral("tools-cube"), QStringLiteral("工具"));
    addSub(QStringLiteral("more"), QStringLiteral("more-grid"), QStringLiteral("更多"));

    addDiv(QStringLiteral("divider_fullscreen"));

    {
        CascadeRow r;
        r.id = QStringLiteral("toggle_fullscreen");
        r.kind = RowKind::Action;
        r.menuAction = MenuAction::ToggleFullScreen;
        r.iconName = m_SessionState.isFullscreen ? QStringLiteral("fullscreen-exit")
                                                 : QStringLiteral("fullscreen-enter");
        r.label = m_SessionState.isFullscreen ? QStringLiteral("退出全屏") : QStringLiteral("全屏");
        r.rowHeight = CascadeMenuLayout::kRowHeightDp;
        m_PrimaryRows.push_back(std::move(r));
    }

    addDiv(QStringLiteral("divider_exit"));

    {
        CascadeRow r;
        r.id = QStringLiteral("quit_disconnect");
        r.kind = RowKind::Action;
        r.menuAction = MenuAction::Quit;
        r.iconName = QStringLiteral("exit-remote");
        r.label = QStringLiteral("断开连接（保留远程应用）");
        r.danger = true;
        r.rowHeight = CascadeMenuLayout::kRowHeightDp;
        m_PrimaryRows.push_back(std::move(r));
    }

    {
        CascadeRow r;
        r.id = QStringLiteral("quit_and_exit");
        r.kind = RowKind::Action;
        r.menuAction = MenuAction::QuitAndExit;
        r.iconName = QStringLiteral("exit-remote");
        r.label = QStringLiteral("退出远程应用并断开");
        r.danger = true;
        r.rowHeight = CascadeMenuLayout::kRowHeightDp;
        m_PrimaryRows.push_back(std::move(r));
    }
}

std::vector<OverlayMenuPanel::CascadeRow> OverlayMenuPanel::buildSubmenuRows(const QString& submenuId) const
{
    std::vector<CascadeRow> rows;

    auto addHeader = [&](const QString& id, const QString& label, const QString& badge = {},
                         const QString& timingKey = {}) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::GroupHeader;
        r.label = label;
        r.timingBadge = badge;
        r.timingKey = timingKey;
        r.enabled = false;
        r.rowHeight = 26;
        rows.push_back(std::move(r));
    };

    auto addDiv = [&](const QString& id) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::Divider;
        r.enabled = false;
        r.rowHeight = 9;
        rows.push_back(std::move(r));
    };

    auto addAction = [&](const QString& id, MenuAction act, const QString& icon,
                         const QString& label, const QString& shortcut,
                         CheckKind ck, bool checked, bool enabled = true,
                         const QString& sublabel = {}, const QString& badge = {},
                         const QString& timingKey = QStringLiteral("instant"),
                         const QString& payload = {}) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::Action;
        r.menuAction = act;
        r.iconName = icon;
        r.label = label;
        r.sublabel = sublabel;
        r.shortcut = shortcut;
        r.checkKind = ck;
        r.checked = checked;
        r.enabled = enabled;
        r.timingBadge = badge;
        r.timingKey = timingKey;
        r.payload = payload;
        r.rowHeight = sublabel.isEmpty() ? CascadeMenuLayout::kRowHeightDp : 46;
        rows.push_back(std::move(r));
    };

    auto addLocal = [&](const QString& id, LocalAction act, const QString& icon,
                        const QString& label, const QString& shortcut,
                        CheckKind ck, bool checked, const QString& sublabel = {}) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::LocalAction;
        r.localAction = act;
        r.iconName = icon;
        r.label = label;
        r.sublabel = sublabel;
        r.shortcut = shortcut;
        r.checkKind = ck;
        r.checked = checked;
        r.timingBadge = QStringLiteral("本地即时");
        r.timingKey = QStringLiteral("instant");
        r.rowHeight = sublabel.isEmpty() ? CascadeMenuLayout::kRowHeightDp : 46;
        rows.push_back(std::move(r));
    };

    auto addPref = [&](const QString& id, const QString& key, const QVariant& val,
                       const QString& icon, const QString& label,
                       CheckKind ck, bool checked) {
        CascadeRow r;
        r.id = id;
        r.kind = RowKind::Preference;
        r.preferenceKey = key;
        r.preferenceValue = val;
        r.iconName = icon;
        r.label = label;
        r.checkKind = ck;
        r.checked = checked;
        r.timingBadge = QStringLiteral("下次生效");
        r.timingKey = QStringLiteral("next_session");
        r.rowHeight = CascadeMenuLayout::kRowHeightDp;
        rows.push_back(std::move(r));
    };

    if (submenuId == QStringLiteral("display")) {
        addHeader(QStringLiteral("display_target_header"), QStringLiteral("显示目标"),
                  QStringLiteral("下次生效"), QStringLiteral("next_session"));
        addPref(QStringLiteral("display_target_host"), QStringLiteral("selectedDisplayTarget"), QString(),
                QStringLiteral("display"), QStringLiteral("跟随主机默认显示"),
                CheckKind::Radio, m_SessionState.selectedDisplayTarget.isEmpty());
        addPref(QStringLiteral("display_target_vdd"), QStringLiteral("selectedDisplayTarget"),
                QStringLiteral("vdd"), QStringLiteral("display"), QStringLiteral("虚拟显示器 (VDD)"),
                CheckKind::Radio, m_SessionState.selectedDisplayTarget == QStringLiteral("vdd"));
        addPref(QStringLiteral("display_target_physical_1"), QStringLiteral("selectedDisplayTarget"),
                QStringLiteral("physical:0"), QStringLiteral("switch-screen"), QStringLiteral("物理显示器 1"),
                CheckKind::Radio, m_SessionState.selectedDisplayTarget == QStringLiteral("physical:0"));

        addDiv(QStringLiteral("display_div_1"));
        addHeader(QStringLiteral("display_res_header"), QStringLiteral("串流分辨率与缩放"),
                  QStringLiteral("下次生效"), QStringLiteral("next_session"));
        addPref(QStringLiteral("display_res_1080p"), QStringLiteral("resolution"),
                QStringLiteral("1920x1080"), QString(), QStringLiteral("1920 × 1080"),
                CheckKind::Radio, m_SessionState.activeResolution == QStringLiteral("1920x1080"));
        addPref(QStringLiteral("display_res_1440p"), QStringLiteral("resolution"),
                QStringLiteral("2560x1440"), QString(), QStringLiteral("2560 × 1440"),
                CheckKind::Radio, m_SessionState.activeResolution == QStringLiteral("2560x1440"));
        addPref(QStringLiteral("display_res_2160p"), QStringLiteral("resolution"),
                QStringLiteral("3840x2160"), QString(), QStringLiteral("3840 × 2160"),
                CheckKind::Radio, m_SessionState.activeResolution == QStringLiteral("3840x2160"));
        addPref(QStringLiteral("display_ignore_aspect"), QStringLiteral("ignoreAspectRatio"),
                !m_SessionState.ignoreAspectRatio, QString(), QStringLiteral("拉伸铺满画面（忽略宽高比）"),
                CheckKind::Check, m_SessionState.ignoreAspectRatio);

        addDiv(QStringLiteral("display_div_2"));
        {
            CascadeRow r;
            r.id = QStringLiteral("display_reconnect");
            r.kind = RowKind::ReconnectTrigger;
            r.iconName = QStringLiteral("refresh");
            r.label = QStringLiteral("按新配置立即重连");
            r.timingBadge = QStringLiteral("断开重连");
            r.timingKey = QStringLiteral("next_session");
            r.rowHeight = CascadeMenuLayout::kRowHeightDp;
            rows.push_back(std::move(r));
        }
    } else if (submenuId == QStringLiteral("quality")) {
        const QString statusBadge = !m_BitrateStatusText.isEmpty()
                                        ? m_BitrateStatusText
                                        : (m_SessionState.sunshineAbrActive
                                               ? QStringLiteral("ABR协同")
                                               : QStringLiteral("实时调节"));
        const QString headerTiming = (m_BitrateStatus == StreamRuntime::BitrateApplyStatus::RejectedFallback)
                                         ? QStringLiteral("rejected")
                                         : QStringLiteral("runtime_bitrate");
        addHeader(QStringLiteral("quality_bitrate_header"),
                  m_SessionState.pyrowaveActive ? QStringLiteral("实时码率（PyroWave 档）")
                                                : QStringLiteral("实时码率（传统档）"),
                  statusBadge, headerTiming);
        {
            CascadeRow slider;
            slider.id = QStringLiteral("quality_bitrate_slider");
            slider.kind = RowKind::BitrateSlider;
            slider.menuAction = MenuAction::SetBitrate;
            slider.label = QStringLiteral("自定义目标码率");
            slider.sublabel = QStringLiteral("拖动或滚轮微调，发送 HTTPS /bitrate 由主机确认");
            slider.rowHeight = 68;
            rows.push_back(std::move(slider));
        }

        if (m_SessionState.pyrowaveActive) {
            // Isolated PyroWave bitrate presets (0D §3)
            const std::pair<const char*, int> pwPresets[] = {
                { "PyroWave 125 Mbps", 125000 },
                { "PyroWave 220 Mbps", 220000 },
                { "PyroWave 290 Mbps", 290000 },
                { "PyroWave 300 Mbps", 300000 },
            };
            for (const auto& [lbl, kbps] : pwPresets) {
                addAction(QStringLiteral("quality_pw_%1").arg(kbps), MenuAction::SetBitrate,
                          QString(), QString::fromUtf8(lbl), QString(), CheckKind::Radio,
                          m_BitrateKbps == kbps, true, QString(), QStringLiteral("热切"),
                          QStringLiteral("runtime_bitrate"), QString::number(kbps));
            }
        } else {
            const std::pair<const char*, int> convPresets[] = {
                { "流畅 8 Mbps", 8000 },
                { "高清 20 Mbps", 20000 },
                { "超清 40 Mbps", 40000 },
                { "高码率 80 Mbps", 80000 },
            };
            for (const auto& [lbl, kbps] : convPresets) {
                addAction(QStringLiteral("quality_br_%1").arg(kbps), MenuAction::SetBitrate,
                          QString(), QString::fromUtf8(lbl), QString(), CheckKind::Radio,
                          m_BitrateKbps == kbps, true, QString(), QStringLiteral("热切"),
                          QStringLiteral("runtime_bitrate"), QString::number(kbps));
            }
        }

        addDiv(QStringLiteral("quality_div_1"));
        addHeader(QStringLiteral("quality_next_header"), QStringLiteral("帧率、编码与色彩"),
                  QStringLiteral("下次生效"), QStringLiteral("next_session"));
        addPref(QStringLiteral("quality_fps_60"), QStringLiteral("fps"), 60,
                QString(), QStringLiteral("帧率 60 FPS"), CheckKind::Radio, m_SessionState.activeFps == 60);
        addPref(QStringLiteral("quality_fps_120"), QStringLiteral("fps"), 120,
                QString(), QStringLiteral("帧率 120 FPS"), CheckKind::Radio, m_SessionState.activeFps == 120);
        addPref(QStringLiteral("quality_fps_144"), QStringLiteral("fps"), 144,
                QString(), QStringLiteral("帧率 144 FPS"), CheckKind::Radio, m_SessionState.activeFps == 144);
        addPref(QStringLiteral("quality_codec_auto"), QStringLiteral("videoCodecConfig"),
                QStringLiteral("VCC_AUTO"), QString(), QStringLiteral("编码器：自动"),
                CheckKind::Radio, m_SessionState.activeVideoCodec == QStringLiteral("VCC_AUTO"));
        addPref(QStringLiteral("quality_codec_hevc"), QStringLiteral("videoCodecConfig"),
                QStringLiteral("VCC_FORCE_HEVC"), QString(), QStringLiteral("编码器：HEVC (H.265)"),
                CheckKind::Radio, m_SessionState.activeVideoCodec == QStringLiteral("VCC_FORCE_HEVC"));
        addPref(QStringLiteral("quality_codec_av1"), QStringLiteral("videoCodecConfig"),
                QStringLiteral("VCC_FORCE_AV1"), QString(), QStringLiteral("编码器：AV1"),
                CheckKind::Radio, m_SessionState.activeVideoCodec == QStringLiteral("VCC_FORCE_AV1"));
        if (m_SessionState.pyrowaveAvailable) {
            addPref(QStringLiteral("quality_codec_pw"), QStringLiteral("videoCodecConfig"),
                    QStringLiteral("VCC_FORCE_PYROWAVE"), QString(), QStringLiteral("编码器：PyroWave"),
                    CheckKind::Radio, m_SessionState.activeVideoCodec == QStringLiteral("VCC_FORCE_PYROWAVE"));
        }
        addPref(QStringLiteral("quality_hdr"), QStringLiteral("enableHdr"),
                !m_SessionState.enableHdr, QString(), QStringLiteral("启用 HDR"),
                CheckKind::Check, m_SessionState.enableHdr);
        addPref(QStringLiteral("quality_yuv444"), QStringLiteral("enableYUV444"),
                !m_SessionState.enableYuv444, QString(), QStringLiteral("启用 YUV 4:4:4 色彩"),
                CheckKind::Check, m_SessionState.enableYuv444);
    } else if (submenuId == QStringLiteral("window")) {
        addHeader(QStringLiteral("window_runtime_header"), QStringLiteral("窗口即时控制"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addAction(QStringLiteral("window_toggle_fullscreen"), MenuAction::ToggleFullScreen,
                  m_SessionState.isFullscreen ? QStringLiteral("fullscreen-exit")
                                              : QStringLiteral("fullscreen-enter"),
                  QStringLiteral("切换全屏 / 窗口"), QString(),
                  CheckKind::Check, m_SessionState.isFullscreen);
        addAction(QStringLiteral("window_minimize"), MenuAction::ToggleMinimize,
                  QStringLiteral("window-minimize"), QStringLiteral("最小化串流窗口"),
                  QString(), CheckKind::None, false);
        addAction(QStringLiteral("window_pointer_lock"), MenuAction::TogglePointerRegionLock,
                  QStringLiteral("window-mode"), QStringLiteral("锁定指针在视频区域"),
                  QString(), CheckKind::Check,
                  m_SessionState.pointerRegionLocked);

        addDiv(QStringLiteral("window_div_1"));
        addHeader(QStringLiteral("window_pref_header"), QStringLiteral("默认窗口模式"),
                  QStringLiteral("下次生效"), QStringLiteral("next_session"));
        addPref(QStringLiteral("window_mode_borderless"), QStringLiteral("windowMode"),
                QStringLiteral("WM_FULLSCREEN_DESKTOP"), QString(), QStringLiteral("无边框全屏"),
                CheckKind::Radio, m_SessionState.activeWindowMode == QStringLiteral("WM_FULLSCREEN_DESKTOP"));
        addPref(QStringLiteral("window_mode_exclusive"), QStringLiteral("windowMode"),
                QStringLiteral("WM_FULLSCREEN"), QString(), QStringLiteral("独占全屏"),
                CheckKind::Radio, m_SessionState.activeWindowMode == QStringLiteral("WM_FULLSCREEN"));
        addPref(QStringLiteral("window_mode_windowed"), QStringLiteral("windowMode"),
                QStringLiteral("WM_WINDOWED"), QString(), QStringLiteral("窗口模式"),
                CheckKind::Radio, m_SessionState.activeWindowMode == QStringLiteral("WM_WINDOWED"));
    } else if (submenuId == QStringLiteral("sound")) {
        addHeader(QStringLiteral("sound_mic_header"), QStringLiteral("实时音频与麦克风"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addAction(QStringLiteral("sound_mic_toggle"), MenuAction::ToggleMicrophone,
                  m_MicEnabled ? QStringLiteral("mic-on") : QStringLiteral("mic-muted"),
                  QStringLiteral("开启麦克风透传"), QString(), CheckKind::Check, m_MicEnabled, true,
                  QStringLiteral("若连接时未协商主机麦克风端口，需开启设置后重连"));
        addLocal(QStringLiteral("sound_local_mute"), LocalAction::ToggleLocalAudioMute,
                 m_SessionState.localAudioMuted ? QStringLiteral("sound-muted")
                                                : QStringLiteral("sound-on"),
                 QStringLiteral("本地静音"), QString(), CheckKind::Check,
                 m_SessionState.localAudioMuted);

        addDiv(QStringLiteral("sound_div_1"));
        addHeader(QStringLiteral("sound_output_header"), QStringLiteral("声道与静音策略"),
                  QStringLiteral("下次生效"), QStringLiteral("next_session"));
        addPref(QStringLiteral("sound_stereo"), QStringLiteral("audioConfig"),
                QStringLiteral("AC_STEREO"), QStringLiteral("sound-on"), QStringLiteral("立体声 (Stereo)"),
                CheckKind::Radio, m_SessionState.activeAudioConfig == QStringLiteral("AC_STEREO"));
        addPref(QStringLiteral("sound_51"), QStringLiteral("audioConfig"),
                QStringLiteral("AC_51_SURROUND"), QString(), QStringLiteral("5.1 环绕声"),
                CheckKind::Radio, m_SessionState.activeAudioConfig == QStringLiteral("AC_51_SURROUND"));
        addPref(QStringLiteral("sound_71"), QStringLiteral("audioConfig"),
                QStringLiteral("AC_71_SURROUND"), QString(), QStringLiteral("7.1 环绕声"),
                CheckKind::Radio, m_SessionState.activeAudioConfig == QStringLiteral("AC_71_SURROUND"));
        addPref(QStringLiteral("sound_play_on_host"), QStringLiteral("playAudioOnHost"),
                !m_SessionState.playAudioOnHost, QString(), QStringLiteral("在远程主机端同时播放声音"),
                CheckKind::Check, m_SessionState.playAudioOnHost);
        addPref(QStringLiteral("sound_mute_focus_loss"), QStringLiteral("muteOnFocusLoss"),
                !m_SessionState.muteOnFocusLoss, QStringLiteral("sound-muted"), QStringLiteral("窗口失焦时静音"),
                CheckKind::Check, m_SessionState.muteOnFocusLoss);
    } else if (submenuId == QStringLiteral("peripherals")) {
        addHeader(QStringLiteral("periph_kb_header"), QStringLiteral("键盘与捕获"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addAction(QStringLiteral("periph_ungrab_input"), MenuAction::UngrabInput,
                  QStringLiteral("keyboard"), QStringLiteral("释放 / 恢复输入捕获"),
                  QString(), CheckKind::Check, !m_MouseCaptured);
        addLocal(QStringLiteral("periph_sys_keys"), LocalAction::ToggleSystemKeysCapture,
                 QStringLiteral("keyboard"), QStringLiteral("捕获系统快捷键"),
                 QString(), CheckKind::Check,
                 m_SessionState.systemKeysCaptured);

        addDiv(QStringLiteral("periph_div_1"));
        addHeader(QStringLiteral("periph_mouse_header"), QStringLiteral("鼠标与光标"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addAction(QStringLiteral("periph_mouse_mode"), MenuAction::ToggleMouseMode,
                  QStringLiteral("mouse"),
                  m_AbsoluteMouse ? QStringLiteral("鼠标模式：绝对（点此切相对）")
                                  : QStringLiteral("鼠标模式：相对（点此切绝对）"),
                  QString(), CheckKind::Check, !m_AbsoluteMouse);
        addAction(QStringLiteral("periph_cursor_hide"), MenuAction::ToggleCursorHide,
                  QString(), QStringLiteral("绝对模式隐藏本地光标"),
                  QString(), CheckKind::Check,
                  m_AbsoluteMouse && !m_LocalCursor, m_AbsoluteMouse);
        if (m_SunshineCursorShortcut) {
            addAction(QStringLiteral("periph_host_cursor"), MenuAction::ToggleHostCursor,
                      QString(), QStringLiteral("切换主机端光标（Sunshine）"),
                      QString(), CheckKind::None, false);
        }

        if (m_HasGamepads || m_RemoteUsbAvailable) {
            addDiv(QStringLiteral("periph_div_2"));
            addHeader(QStringLiteral("periph_gamepad_usb_header"), QStringLiteral("手柄与 USB 转发"),
                      QStringLiteral("本地即时"), QStringLiteral("instant"));
            if (m_HasGamepads) {
                addAction(QStringLiteral("periph_gamepad_mouse"), MenuAction::ToggleGamepadMouse,
                          QStringLiteral("gamepad"), QStringLiteral("手柄模拟鼠标"),
                          QString(), CheckKind::Check, m_GamepadMouseEnabled);
            }
            if (m_RemoteUsbAvailable) {
                const bool usbBusy = (m_RemoteUsbState == RemoteUsbState::Opening ||
                                      m_RemoteUsbState == RemoteUsbState::Stopping);
                const bool usbHasActive = !m_RemoteUsbActiveDeviceId.isEmpty() &&
                                          (m_RemoteUsbState == RemoteUsbState::Open ||
                                           m_RemoteUsbState == RemoteUsbState::Opening ||
                                           m_RemoteUsbState == RemoteUsbState::Stopping);
                for (const auto& dev : m_RemoteUsbDevices) {
                    CascadeRow r;
                    r.id = QStringLiteral("usb_dev_") + dev.id;
                    r.kind = RowKind::UsbDevice;
                    r.menuAction = MenuAction::SelectRemoteUsbDevice;
                    r.iconName = QStringLiteral("tools-cube");
                    r.label = dev.label;
                    r.sublabel = dev.detail;
                    r.payload = dev.id;
                    r.checkKind = CheckKind::Check;
                    r.checked = (dev.id == m_RemoteUsbActiveDeviceId && usbHasActive);
                    r.enabled = dev.supported && !usbBusy && !usbHasActive;
                    r.rowHeight = dev.detail.isEmpty() ? CascadeMenuLayout::kRowHeightDp : 44;
                    rows.push_back(std::move(r));
                }
                if (m_RemoteUsbDevices.empty()) {
                    CascadeRow info;
                    info.id = QStringLiteral("usb_empty_hint");
                    info.kind = RowKind::GroupHeader;
                    info.label = m_RemoteUsbDetail.isEmpty()
                                     ? QStringLiteral("暂无可共享 USB 设备")
                                     : m_RemoteUsbDetail;
                    info.enabled = false;
                    info.rowHeight = 28;
                    rows.push_back(std::move(info));
                }
                if (usbHasActive) {
                    CascadeRow rel;
                    rel.id = QStringLiteral("periph_usb_release");
                    rel.kind = RowKind::UsbRelease;
                    rel.menuAction = MenuAction::ReleaseRemoteUsbDevice;
                    rel.iconName = QStringLiteral("tools-cube");
                    rel.label = QStringLiteral("释放远程 USB 设备");
                    rel.enabled = (m_RemoteUsbState != RemoteUsbState::Stopping);
                    rel.rowHeight = CascadeMenuLayout::kRowHeightDp;
                    rows.push_back(std::move(rel));
                }
            }
        }
    } else if (submenuId == QStringLiteral("tools")) {
        addHeader(QStringLiteral("tools_header"), QStringLiteral("会话实用工具"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addAction(QStringLiteral("tools_paste_text"), MenuAction::PasteText,
                  QStringLiteral("clipboard"), QStringLiteral("发送剪贴板文本"),
                  QString(), CheckKind::None, false, true,
                  QStringLiteral("将本地剪贴板纯文本发送至远程主机"));
        const QString fmSub = m_FileMappingDetail.isEmpty()
                                  ? QStringLiteral("探测并挂载主机共享目录")
                                  : QStringLiteral("状态：%1").arg(m_FileMappingDetail);
        addAction(QStringLiteral("tools_host_files"), MenuAction::ShowHostFiles,
                  QStringLiteral("folder"), QStringLiteral("主机共享文件"), QString(),
                  CheckKind::Check, m_FileMappingState == FileMappingState::Open, true, fmSub);
    } else if (submenuId == QStringLiteral("more")) {
        addHeader(QStringLiteral("more_stats_header"), QStringLiteral("统计与诊断"),
                  QStringLiteral("本地即时"), QStringLiteral("instant"));
        addLocal(QStringLiteral("more_compact_network"), LocalAction::ToggleCompactNetworkOverlay,
                 QStringLiteral("network-signal"), QStringLiteral("显示网络状态"), QString(),
                 CheckKind::Check, m_SessionState.compactNetworkOverlayVisible);
        addAction(QStringLiteral("more_stats_overlay"), MenuAction::ToggleStatsOverlay,
                  QStringLiteral("diagnostics"), QStringLiteral("显示详细性能统计"),
                  QString(), CheckKind::Check,
                  m_SessionState.detailedStatsOverlayVisible);

        addDiv(QStringLiteral("more_div_1"));
        addHeader(QStringLiteral("more_placement_header"), QStringLiteral("全屏入口位置（即时持久化）"),
                  QString(), QString());
        addAction(QStringLiteral("more_place_button"), MenuAction::SetMenuPlacementButton,
                  QStringLiteral("control-center"), QStringLiteral("左上悬浮球（默认）"), QString(),
                  CheckKind::Radio, m_ActivePlacementAction == MenuAction::SetMenuPlacementButton);
        addAction(QStringLiteral("more_place_top"), MenuAction::SetMenuPlacementTop,
                  QString(), QStringLiteral("顶部边缘触发"), QString(),
                  CheckKind::Radio, m_ActivePlacementAction == MenuAction::SetMenuPlacementTop);
        addAction(QStringLiteral("more_place_right"), MenuAction::SetMenuPlacementRight,
                  QString(), QStringLiteral("右侧边缘触发"), QString(),
                  CheckKind::Radio, m_ActivePlacementAction == MenuAction::SetMenuPlacementRight);
        addAction(QStringLiteral("more_place_left"), MenuAction::SetMenuPlacementLeft,
                  QString(), QStringLiteral("左侧边缘触发"), QString(),
                  CheckKind::Radio, m_ActivePlacementAction == MenuAction::SetMenuPlacementLeft);
        addAction(QStringLiteral("more_place_disabled"), MenuAction::SetMenuPlacementDisabled,
                  QString(), QStringLiteral("隐藏悬浮球"), QString(),
                  CheckKind::Radio, m_ActivePlacementAction == MenuAction::SetMenuPlacementDisabled,
                  true, QStringLiteral("隐藏后仍可通过快捷键或控制中心呼出"));
    }

    return rows;
}

void OverlayMenuPanel::rebuildActiveSubmenuRows()
{
    if (m_ActiveSubmenuId.isEmpty()) {
        m_SubmenuRows.clear();
        return;
    }
    m_SubmenuRows = buildSubmenuRows(m_ActiveSubmenuId);
    const int contentH = totalRowsHeight(m_SubmenuRows);
    const int maxScroll = qMax(0, contentH - qMax(1, m_LastLayout.submenuRect.height() - kPanelVertPadding * 2));
    m_SubmenuScrollY = qBound(0, m_SubmenuScrollY, maxScroll);
}

int OverlayMenuPanel::totalRowsHeight(const std::vector<CascadeRow>& rows) const
{
    int h = 0;
    for (const auto& r : rows) {
        h += r.rowHeight;
    }
    return h;
}

int OverlayMenuPanel::primaryBannerHeight() const
{
    if (!m_HasPendingReconnectChanges && !m_ReconnectConfirmExpanded) {
        return 0;
    }
    return m_ReconnectConfirmExpanded ? 68 : 44;
}

int OverlayMenuPanel::rowTopOffset(const std::vector<CascadeRow>& rows, int index) const
{
    int y = kPanelVertPadding;
    for (int i = 0; i < index && i < static_cast<int>(rows.size()); ++i) {
        y += rows[i].rowHeight;
    }
    return y;
}

QRect OverlayMenuPanel::resolveScreenBounds(const QPoint& referencePoint) const
{
    if (OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)) {
        return QRect(m_ParentX, m_ParentY, m_ParentW, m_ParentH);
    }

    QScreen* scr = QGuiApplication::screenAt(referencePoint);
    if (!scr && m_ParentW > 0 && m_ParentH > 0) {
        scr = QGuiApplication::screenAt(QPoint(m_ParentX + m_ParentW / 2, m_ParentY + m_ParentH / 2));
    }
    if (!scr) {
        scr = QGuiApplication::primaryScreen();
    }
    if (!scr) {
        return QRect(m_ParentX, m_ParentY, qMax(640, m_ParentW), qMax(480, m_ParentH));
    }
    return m_FullscreenBounds ? scr->geometry() : scr->availableGeometry();
}

void OverlayMenuPanel::relayoutPanels()
{
    CascadeMenuLayout::Input input;
    input.anchorLogical = m_AnchorLogical;
    input.boundsRect = resolveScreenBounds(m_AnchorLogical);

    const int primaryContentH = totalRowsHeight(m_PrimaryRows) + kPanelVertPadding * 2 + primaryBannerHeight();
    input.primaryContentSize = QSize(CascadeMenuLayout::kPrimaryWidthDp, primaryContentH);

    const bool hasSub = !m_ActiveSubmenuId.isEmpty() && !m_SubmenuRows.empty();
    input.hasSubmenu = hasSub;
    if (hasSub) {
        const int subContentH = totalRowsHeight(m_SubmenuRows) + kPanelVertPadding * 2;
        input.submenuContentSize = QSize(CascadeMenuLayout::kSubmenuWidthDp, subContentH);

        int parentRowIdx = 0;
        for (int i = 0; i < static_cast<int>(m_PrimaryRows.size()); ++i) {
            if (m_PrimaryRows[i].submenuId == m_ActiveSubmenuId) {
                parentRowIdx = i;
                break;
            }
        }
        input.activeParentRowTopInPrimary = qMax(0, rowTopOffset(m_PrimaryRows, parentRowIdx) - m_PrimaryScrollY);
        input.activeParentRowHeight = CascadeMenuLayout::kRowHeightDp;
    }

    m_LastLayout = CascadeMenuLayout::compute(input);

    // Clamp scroll offsets against computed viewport heights.
    const int primaryViewH = qMax(1, m_LastLayout.primaryRect.height() - kPanelVertPadding * 2 - primaryBannerHeight());
    m_PrimaryScrollY = qBound(0, m_PrimaryScrollY, qMax(0, totalRowsHeight(m_PrimaryRows) - primaryViewH));

    const QRect primaryWinRect = m_LastLayout.primaryRect.adjusted(
        -kShadowMargin, -kShadowMargin, kShadowMargin, kShadowMargin);
    if (geometry() != primaryWinRect) {
        setGeometry(primaryWinRect);
    }

    if (m_SubmenuWindow) {
        if (m_LastLayout.hasSubmenu && m_Visible) {
            const int subViewH = qMax(1, m_LastLayout.submenuRect.height() - kPanelVertPadding * 2);
            m_SubmenuScrollY = qBound(0, m_SubmenuScrollY, qMax(0, totalRowsHeight(m_SubmenuRows) - subViewH));

            const QRect subWinRect = m_LastLayout.submenuRect.adjusted(
                -kShadowMargin, -kShadowMargin, kShadowMargin, kShadowMargin);
            if (!OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)) {
                if (QScreen* s = QGuiApplication::screenAt(m_LastLayout.submenuRect.center())) {
                    if (m_SubmenuWindow->screen() != s) {
                        m_SubmenuWindow->setScreen(s);
                    }
                }
            }
            if (m_SubmenuWindow->geometry() != subWinRect) {
                m_SubmenuWindow->setGeometry(subWinRect);
            }
            if (!m_SubmenuWindow->isVisible()) {
                m_SubmenuWindow->setOpacity(1.0);
                m_SubmenuWindow->show();
            }
            m_SubmenuWindow->raise();
        } else if (m_SubmenuWindow->isVisible()) {
            m_SubmenuWindow->hide();
        }
    }
}

void OverlayMenuPanel::openSubmenu(const QString& submenuId)
{
    m_HoverSwitchTimer.stop();
    m_PendingHoverSubmenuId.clear();
    if (submenuId.isEmpty()) {
        closeSubmenu();
        return;
    }
    const bool changed = (m_ActiveSubmenuId != submenuId);
    m_ActiveSubmenuId = submenuId;
    m_SubmenuHoveredIndex = -1;
    if (changed) {
        m_SubmenuScrollY = 0;
    }
    rebuildActiveSubmenuRows();
    relayoutPanels();
    forceRepaintBoth();
}

void OverlayMenuPanel::closeSubmenu()
{
    m_HoverSwitchTimer.stop();
    m_PendingHoverSubmenuId.clear();
    m_ActiveSubmenuId.clear();
    m_SubmenuRows.clear();
    m_SubmenuHoveredIndex = -1;
    m_SubmenuScrollY = 0;
    m_GamepadInSubmenu = false;
    if (m_SubmenuWindow && m_SubmenuWindow->isVisible()) {
        m_SubmenuWindow->hide();
    }
    m_LastLayout.hasSubmenu = false;
    m_LastLayout.submenuRect = QRect();
    forceRepaintPrimary();
}

void OverlayMenuPanel::showAtRightEdge(int parentX, int parentY, int parentW, int parentH,
                                       std::optional<QPoint> pointerGlobalPosition,
                                       bool closeWhenPointerOutside)
{
    const int anchorX = parentX + parentW - CascadeMenuLayout::kPrimaryWidthDp - 8;
    const int anchorY = pointerGlobalPosition ? (pointerGlobalPosition->y() - 24)
                                              : (parentY + qMax(8, (parentH - 380) / 2));
    showAtAnchorPoint(parentX, parentY, parentW, parentH, QPoint(anchorX, anchorY),
                      closeWhenPointerOutside, m_SessionState.isFullscreen);
}

void OverlayMenuPanel::showAtLeftEdge(int parentX, int parentY, int parentW, int parentH,
                                      std::optional<QPoint> pointerGlobalPosition,
                                      bool closeWhenPointerOutside)
{
    const int anchorX = parentX + 8;
    const int anchorY = pointerGlobalPosition ? (pointerGlobalPosition->y() - 24)
                                              : (parentY + qMax(8, (parentH - 380) / 2));
    showAtAnchorPoint(parentX, parentY, parentW, parentH, QPoint(anchorX, anchorY),
                      closeWhenPointerOutside, m_SessionState.isFullscreen);
}

void OverlayMenuPanel::showAtTopEdge(int parentX, int parentY, int parentW, int parentH,
                                     std::optional<QPoint> pointerGlobalPosition,
                                     bool closeWhenPointerOutside)
{
    const int anchorX = pointerGlobalPosition
                            ? (pointerGlobalPosition->x() - CascadeMenuLayout::kPrimaryWidthDp / 2)
                            : (parentX + (parentW - CascadeMenuLayout::kPrimaryWidthDp) / 2);
    const int anchorY = parentY + 8;
    showAtAnchorPoint(parentX, parentY, parentW, parentH, QPoint(anchorX, anchorY),
                      closeWhenPointerOutside, m_SessionState.isFullscreen);
}

void OverlayMenuPanel::showAtCursor(int parentX, int parentY, int parentW, int parentH,
                                    const QPoint& cursorPosition, bool pointerTriggered)
{
    showAtAnchorPoint(parentX, parentY, parentW, parentH, cursorPosition,
                      pointerTriggered, m_SessionState.isFullscreen);
}

void OverlayMenuPanel::showAtAnchorPoint(int parentX, int parentY, int parentW, int parentH,
                                         const QPoint& anchorTopLeft, bool closeWhenPointerOutside,
                                         bool fullscreenBounds)
{
    m_ParentX = parentX;
    m_ParentY = parentY;
    m_ParentW = parentW;
    m_ParentH = parentH;
    m_AnchorLogical = anchorTopLeft;
    m_CloseWhenPointerOutside = closeWhenPointerOutside;
    m_FullscreenBounds = fullscreenBounds || m_SessionState.isFullscreen;
    showInternal();
}

void OverlayMenuPanel::showInternal()
{
    m_OpacityAnim->stop();
    m_LeaveTimer.stop();
    m_HoverSwitchTimer.stop();
    m_PendingHoverSubmenuId.clear();

    m_Closing = false;
    m_Visible = true;
    m_PrimaryHoveredIndex = -1;
    m_SubmenuHoveredIndex = -1;
    m_HoveredBannerButton = BannerButton::None;
    m_PrimaryScrollY = 0;
    m_SubmenuScrollY = 0;
    m_ActiveSubmenuId.clear();
    m_SubmenuRows.clear();
    m_GamepadInSubmenu = false;

    const Qt::WindowFlags interactiveFlags = OverlayWindowPolicy::flags(m_WindowMode, false);
    if (flags() != interactiveFlags) {
        setFlags(interactiveFlags);
    }
    if (m_SubmenuWindow && m_SubmenuWindow->flags() != interactiveFlags) {
        m_SubmenuWindow->setFlags(interactiveFlags);
    }

    if (!OverlayWindowPolicy::usesParentCoordinates(m_WindowMode)) {
        QScreen* targetScreen = QGuiApplication::screenAt(m_AnchorLogical);
        if (!targetScreen) {
            targetScreen = QGuiApplication::screenAt(QPoint(m_ParentX + m_ParentW / 2,
                                                            m_ParentY + m_ParentH / 2));
        }
        if (!targetScreen) {
            targetScreen = QGuiApplication::primaryScreen();
        }
        if (targetScreen && screen() != targetScreen) {
            setScreen(targetScreen);
        }
    }

    rebuildPrimaryRows();
    relayoutPanels();

    setOpacity(1.0);
    show();
    raise();
    forceRepaintPrimary();
    m_ShowTimer.start();

    if (m_CloseWhenPointerOutside) {
        schedulePointerOutsideCheck();
    }
}

void OverlayMenuPanel::beginInteraction()
{
    m_CloseWhenPointerOutside = false;
    m_LeaveTimer.stop();
}

void OverlayMenuPanel::schedulePointerOutsideCheck()
{
    if (!m_Visible || !m_CloseWhenPointerOutside) {
        return;
    }
    const qint64 elapsed = m_ShowTimer.elapsed();
    const int delay = (elapsed < kPointerGracePeriodMs)
                          ? static_cast<int>(kPointerGracePeriodMs - elapsed)
                          : kPointerCheckIntervalMs;
    m_LeaveTimer.start(qMax(40, delay));
}

void OverlayMenuPanel::dismissOnOutsideClick(const QPoint& parentPosition)
{
    if (m_Visible && !containsGlobalPoint(parentPosition)) {
        closeMenu();
    }
}

void OverlayMenuPanel::dismissOnOutsidePointerMove(const QPoint& parentPosition)
{
    if (!m_Visible || !m_CloseWhenPointerOutside || m_ShowTimer.elapsed() < kPointerGracePeriodMs) {
        return;
    }
    if (!containsGlobalPoint(parentPosition)) {
        closeMenu();
    }
}

void OverlayMenuPanel::closeMenu()
{
    m_LeaveTimer.stop();
    m_HoverSwitchTimer.stop();
    m_PendingHoverSubmenuId.clear();
    if (!m_Visible || m_Closing) {
        return;
    }

    if (m_BitrateCommitTimer.isActive()) {
        commitBitrateNow();
    }

    m_Visible = false;
    m_Closing = true;
    m_PrimaryHoveredIndex = -1;
    m_SubmenuHoveredIndex = -1;
    m_HoveredBannerButton = BannerButton::None;
    m_ReconnectConfirmExpanded = false;
    m_WheelAccum = 0.0;

    if (m_SliderDragging) {
        m_SliderDragging = false;
        if (m_SubmenuWindow) {
            m_SubmenuWindow->setMouseGrabEnabled(false);
        }
    }
    m_SliderPressedZone = SliderZone::None;
    m_SliderHotZone = SliderZone::None;

    if (m_SubmenuWindow) {
        m_SubmenuWindow->hide();
    }
    m_ActiveSubmenuId.clear();
    m_SubmenuRows.clear();

    m_OpacityAnim->stop();

    const Qt::WindowFlags passthroughFlags = OverlayWindowPolicy::flags(m_WindowMode, true);
    if (flags() != passthroughFlags) {
        setFlags(passthroughFlags);
    }
    if (m_ImmediateDismissCallback) {
        m_ImmediateDismissCallback();
    }

    m_OpacityAnim->setDuration(110);
    m_OpacityAnim->setStartValue(opacity());
    m_OpacityAnim->setEndValue(0.0);
    m_OpacityAnim->setEasingCurve(QEasingCurve::OutQuad);

    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(m_OpacityAnim, &QPropertyAnimation::finished, this, [this, conn]() {
        disconnect(*conn);
        m_Closing = false;
        hide();
        setOpacity(1.0);
        if (m_CloseCallback) {
            m_CloseCallback();
        }
    });
    m_OpacityAnim->start();
}

void OverlayMenuPanel::closeMenuImmediately()
{
    m_LeaveTimer.stop();
    m_HoverSwitchTimer.stop();
    m_PendingHoverSubmenuId.clear();
    m_OpacityAnim->stop();

    if (m_BitrateCommitTimer.isActive()) {
        m_BitrateCommitTimer.stop();
    }
    if (m_SliderDragging) {
        m_SliderDragging = false;
        if (m_SubmenuWindow) {
            m_SubmenuWindow->setMouseGrabEnabled(false);
        }
    }
    m_SliderPressedZone = SliderZone::None;
    m_SliderHotZone = SliderZone::None;
    m_PrimaryHoveredIndex = -1;
    m_SubmenuHoveredIndex = -1;
    m_HoveredBannerButton = BannerButton::None;
    m_ReconnectConfirmExpanded = false;
    m_WheelAccum = 0.0;

    const bool wasActive = m_Visible || m_Closing;
    m_Visible = false;
    m_Closing = false;
    m_ActiveSubmenuId.clear();
    m_SubmenuRows.clear();

    if (m_SubmenuWindow) {
        m_SubmenuWindow->hide();
    }
    hide();
    setOpacity(1.0);

    const Qt::WindowFlags interactiveFlags = OverlayWindowPolicy::flags(m_WindowMode, false);
    if (flags() != interactiveFlags) {
        setFlags(interactiveFlags);
    }
    if (m_SubmenuWindow && m_SubmenuWindow->flags() != interactiveFlags) {
        m_SubmenuWindow->setFlags(interactiveFlags);
    }

    if (wasActive && m_CloseCallback) {
        m_CloseCallback();
    }
}

// ============================================================================
// Hit testing & row dispatch
// ============================================================================

int OverlayMenuPanel::rowAtPoint(const std::vector<CascadeRow>& rows, int scrollY, int contentWidth,
                                 int contentTopPadding, int viewportHeight,
                                 const QPoint& localPos) const
{
    const int lx = localPos.x() - kShadowMargin;
    const int ly = localPos.y() - kShadowMargin;
    if (lx < 0 || lx >= contentWidth || ly < contentTopPadding ||
        ly >= contentTopPadding + viewportHeight) {
        return -1;
    }

    const int contentY = (ly - contentTopPadding) + scrollY;
    int y = 0;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const int h = rows[i].rowHeight;
        if (contentY >= y && contentY < y + h) {
            return i;
        }
        y += h;
    }
    return -1;
}

OverlayMenuPanel::BannerButton OverlayMenuPanel::bannerButtonAt(const QPoint& localPos) const
{
    const int bannerH = primaryBannerHeight();
    if (bannerH <= 0) {
        return BannerButton::None;
    }
    const int cw = width() - 2 * kShadowMargin;
    const int ch = height() - 2 * kShadowMargin;
    const int lx = localPos.x() - kShadowMargin;
    const int ly = localPos.y() - kShadowMargin;
    const QRect bannerRect(0, ch - bannerH, cw, bannerH);
    if (!bannerRect.contains(lx, ly)) {
        return BannerButton::None;
    }

    if (!m_ReconnectConfirmExpanded) {
        const QRect btnRect(bannerRect.right() - 74, bannerRect.top() + (bannerH - 24) / 2, 64, 24);
        return btnRect.contains(lx, ly) ? BannerButton::Primary : BannerButton::None;
    }

    const int btnY = bannerRect.bottom() - 30;
    const QRect cancelRect(bannerRect.right() - 56, btnY, 48, 24);
    const QRect confirmRect(cancelRect.left() - 78, btnY, 72, 24);
    if (confirmRect.contains(lx, ly)) {
        return BannerButton::Primary;
    }
    if (cancelRect.contains(lx, ly)) {
        return BannerButton::Secondary;
    }
    return BannerButton::None;
}

void OverlayMenuPanel::activatePrimaryRow(int index)
{
    if (index < 0 || index >= static_cast<int>(m_PrimaryRows.size())) {
        return;
    }
    const CascadeRow row = m_PrimaryRows[index];
    if (!row.enabled || row.kind == RowKind::Divider || row.kind == RowKind::GroupHeader) {
        return;
    }

    beginInteraction();
    if (row.kind == RowKind::SubmenuTrigger) {
        if (m_ActiveSubmenuId == row.submenuId) {
            closeSubmenu();
        } else {
            openSubmenu(row.submenuId);
        }
        return;
    }

    if (row.kind == RowKind::Action && row.menuAction != MenuAction::MenuActionMax) {
        closeMenu();
        if (m_ActionCallback) {
            m_ActionCallback(row.menuAction);
        }
    }
}

void OverlayMenuPanel::activateSubmenuRow(int index)
{
    if (index < 0 || index >= static_cast<int>(m_SubmenuRows.size())) {
        return;
    }
    const CascadeRow row = m_SubmenuRows[index];
    if (!row.enabled || row.kind == RowKind::Divider || row.kind == RowKind::GroupHeader ||
        row.kind == RowKind::BitrateSlider) {
        return;
    }

    beginInteraction();

    if (row.kind == RowKind::Preference) {
        if (m_PreferenceChangeCallback) {
            m_PreferenceChangeCallback(row.preferenceKey, row.preferenceValue, row.label);
        }
        return;
    }

    if (row.kind == RowKind::ReconnectTrigger) {
        m_ReconnectConfirmExpanded = true;
        relayoutPanels();
        forceRepaintBoth();
        return;
    }

    if (row.kind == RowKind::LocalAction) {
        if (m_LocalActionCallback) {
            m_LocalActionCallback(row.localAction);
        }
        return;
    }

    if (row.kind == RowKind::UsbDevice) {
        if (m_RemoteUsbDeviceCallback) {
            m_RemoteUsbDeviceCallback(row.payload);
        }
        return;
    }

    if (row.kind == RowKind::UsbRelease) {
        if (m_RemoteUsbReleaseCallback) {
            m_RemoteUsbReleaseCallback();
        }
        return;
    }

    if (row.kind == RowKind::Action) {
        if (row.menuAction == MenuAction::SetBitrate) {
            bool ok = false;
            const int kbps = row.payload.toInt(&ok);
            if (ok && kbps > 0) {
                m_BitrateCommitTimer.stop();
                m_BitrateKbps = qBound(kBitrateMinKbps, kbps, kBitrateMaxKbps);
                m_CommittedBitrateKbps = m_BitrateKbps;
                m_BitrateStatus = StreamRuntime::BitrateApplyStatus::PendingHostConfirm;
                m_BitrateStatusText = QStringLiteral("已请求·等待主机确认");
                rebuildActiveSubmenuRows();
                forceRepaintSubmenu();
                if (m_BitrateChangeCallback) {
                    m_BitrateChangeCallback(m_BitrateKbps);
                }
            }
            return;
        }

        // Keep menu open for live toggles & placement radio buttons so users can inspect updated state.
        const bool keepOpen =
            row.menuAction == MenuAction::ToggleMicrophone ||
            row.menuAction == MenuAction::ToggleGamepadMouse ||
            row.menuAction == MenuAction::ToggleStatsOverlay ||
            row.menuAction == MenuAction::TogglePointerRegionLock ||
            row.menuAction == MenuAction::ToggleMouseMode ||
            row.menuAction == MenuAction::ToggleCursorHide ||
            row.menuAction == MenuAction::ToggleHostCursor ||
            row.menuAction == MenuAction::SetMenuPlacementButton ||
            row.menuAction == MenuAction::SetMenuPlacementTop ||
            row.menuAction == MenuAction::SetMenuPlacementRight ||
            row.menuAction == MenuAction::SetMenuPlacementLeft ||
            row.menuAction == MenuAction::SetMenuPlacementDisabled;

        if (!keepOpen) {
            closeMenu();
        }
        if (m_ActionCallback) {
            m_ActionCallback(row.menuAction);
        }
    }
}

// ============================================================================
// Bitrate slider helpers (inside quality submenu)
// ============================================================================

OverlayMenuPanel::SliderRowRects OverlayMenuPanel::sliderRowRects(int contentWidth, int itemY) const
{
    SliderRowRects r;
    constexpr int kSidePad = 12;
    constexpr int kBtnSize = 22;
    const int barY = itemY + 26;

    r.value = QRect(contentWidth - 110, itemY + 4, 98, 18);
    r.minus = QRect(kSidePad, barY, kBtnSize, kBtnSize);
    r.plus = QRect(contentWidth - kSidePad - kBtnSize, barY, kBtnSize, kBtnSize);
    r.track = QRect(r.minus.right() + 8, barY, r.plus.left() - r.minus.right() - 16, kBtnSize);
    return r;
}

OverlayMenuPanel::SliderZone OverlayMenuPanel::sliderZoneAt(const QPoint& localPos, int rowIdx) const
{
    if (!m_SubmenuWindow || rowIdx < 0 || rowIdx >= static_cast<int>(m_SubmenuRows.size()) ||
        m_SubmenuRows[rowIdx].kind != RowKind::BitrateSlider) {
        return SliderZone::None;
    }
    const int cw = m_SubmenuWindow->width() - 2 * kShadowMargin;
    const int itemY = rowTopOffset(m_SubmenuRows, rowIdx) - m_SubmenuScrollY;
    const SliderRowRects rects = sliderRowRects(cw, itemY);
    const QPoint pt(localPos.x() - kShadowMargin, localPos.y() - kShadowMargin);

    if (rects.minus.contains(pt)) return SliderZone::Minus;
    if (rects.plus.contains(pt)) return SliderZone::Plus;
    if (rects.track.adjusted(-4, 0, 4, 0).contains(pt)) return SliderZone::Track;
    return SliderZone::None;
}

double OverlayMenuPanel::bitrateFraction() const
{
    return bitrateToSliderPosition(m_BitrateKbps) / double(kBitrateSliderMax);
}

void OverlayMenuPanel::setBitrateFromFraction(double fraction)
{
    const double clamped = qBound(0.0, fraction, 1.0);
    setBitrateKbps(sliderPositionToBitrate(clamped * kBitrateSliderMax));
}

void OverlayMenuPanel::setBitrateKbps(int bitrateKbps)
{
    const int clamped = qBound(kBitrateMinKbps, bitrateKbps, kBitrateMaxKbps);
    if (clamped == m_BitrateKbps) {
        return;
    }
    m_BitrateKbps = clamped;
    m_BitrateStatus = StreamRuntime::BitrateApplyStatus::PendingHostConfirm;
    m_BitrateStatusText = QStringLiteral("待提交…");
    rebuildActiveSubmenuRows();
    forceRepaintSubmenu();
    m_BitrateCommitTimer.start(kBitrateCommitDelayMs);
}

void OverlayMenuPanel::adjustBitrateStep(int direction, int multiplier)
{
    const double curPos = bitrateToSliderPosition(m_BitrateKbps);
    const double nextPos = curPos + static_cast<double>(direction * qMax(1, multiplier));
    setBitrateKbps(sliderPositionToBitrate(nextPos));
}

void OverlayMenuPanel::commitBitrateNow()
{
    m_BitrateCommitTimer.stop();
    if (m_BitrateKbps == m_CommittedBitrateKbps &&
        m_BitrateStatus == StreamRuntime::BitrateApplyStatus::Applied) {
        return;
    }
    m_CommittedBitrateKbps = m_BitrateKbps;
    m_BitrateStatus = StreamRuntime::BitrateApplyStatus::PendingHostConfirm;
    m_BitrateStatusText = QStringLiteral("已请求·等待主机确认");
    rebuildActiveSubmenuRows();
    forceRepaintSubmenu();
    if (m_BitrateChangeCallback) {
        m_BitrateChangeCallback(m_BitrateKbps);
    }
}

// ============================================================================
// Painting: primary panel & secondary cascade submenu
// ============================================================================

void OverlayMenuPanel::paintOverlay(QPainter& p)
{
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int w = width();
    const int h = height();
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(0, 0, w, h, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    const QRect contentRect(kShadowMargin, kShadowMargin, w - 2 * kShadowMargin, h - 2 * kShadowMargin);
    if (!contentRect.isValid()) {
        return;
    }

    drawRoundedPanelCard(p, contentRect, CascadeMenuLayout::kMenuRadiusDp);

    p.save();
    QPainterPath clipPath;
    clipPath.addRoundedRect(QRectF(contentRect).adjusted(1, 1, -1, -1),
                            CascadeMenuLayout::kMenuRadiusDp - 1,
                            CascadeMenuLayout::kMenuRadiusDp - 1);
    p.setClipPath(clipPath);
    p.translate(contentRect.topLeft());

    const int cw = contentRect.width();
    const int ch = contentRect.height();
    const int bannerH = primaryBannerHeight();
    const int listViewH = qMax(1, ch - kPanelVertPadding * 2 - bannerH);
    const QRect listClipRect(0, kPanelVertPadding, cw, listViewH);

    p.save();
    p.setClipRect(listClipRect);

    int y = kPanelVertPadding - m_PrimaryScrollY;
    for (int i = 0; i < static_cast<int>(m_PrimaryRows.size()); ++i) {
        const CascadeRow& row = m_PrimaryRows[i];
        const QRect rowRect(0, y, cw, row.rowHeight);
        y += row.rowHeight;

        if (rowRect.bottom() < listClipRect.top() || rowRect.top() > listClipRect.bottom()) {
            continue;
        }

        if (row.kind == RowKind::Divider) {
            p.fillRect(QRect(10, rowRect.center().y(), cw - 20, 1), kDivider);
            continue;
        }

        const bool isSelectedSub = (row.kind == RowKind::SubmenuTrigger &&
                                    !row.submenuId.isEmpty() &&
                                    row.submenuId == m_ActiveSubmenuId);
        const bool isHovered = (i == m_PrimaryHoveredIndex);

        const QRect itemBox = rowRect.adjusted(4, 1, -4, -1);
        if (row.danger && isHovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(kDangerHoverBg);
            p.drawRoundedRect(itemBox, 4, 4);
        } else if (isSelectedSub) {
            p.setPen(Qt::NoPen);
            p.setBrush(kSelectedBg);
            p.drawRoundedRect(itemBox, 4, 4);
        } else if (isHovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(kHoverBg);
            p.drawRoundedRect(itemBox, 4, 4);
        }

        const QColor fgColor = row.danger ? kDanger : (isSelectedSub ? kAccent : kTextPrimary);
        int textLeft = 14;
        if (!row.iconName.isEmpty()) {
            UuIconRenderer::drawSvgIcon(
                p,
                UuIconRenderer::uuIconPath(row.iconName),
                QRect(14, rowRect.top() + (rowRect.height() - 16) / 2, 16, 16),
                fgColor);
            textLeft = 38;
        }

        int rightLimit = cw - 12;
        if (row.kind == RowKind::SubmenuTrigger) {
            UuIconRenderer::drawSvgIcon(
                p,
                UuIconRenderer::uuIconPath(QStringLiteral("chevron-right")),
                QRect(cw - 26, rowRect.top() + (rowRect.height() - 14) / 2, 14, 14),
                isSelectedSub ? kAccent : kTextMuted);
            rightLimit = cw - 30;
        }

        p.setFont(m_LabelFont);
        p.setPen(fgColor);
        const QFontMetrics lfm(m_LabelFont);
        const int availW = qMax(20, rightLimit - textLeft);
        p.drawText(QRect(textLeft, rowRect.top(), availW, rowRect.height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   lfm.elidedText(row.label, Qt::ElideRight, availW));
    }

    drawScrollbar(p, listClipRect, m_PrimaryScrollY, totalRowsHeight(m_PrimaryRows));
    p.restore();

    // Embedded non-hot-swap reconnect confirmation banner (never blocks SDL loop)
    if (bannerH > 0) {
        const QRect bannerRect(0, ch - bannerH, cw, bannerH);
        p.fillRect(bannerRect, kBannerBg);
        p.fillRect(QRect(0, bannerRect.top(), cw, 1), kDivider);

        if (!m_ReconnectConfirmExpanded) {
            const QRect btnRect(bannerRect.right() - 74, bannerRect.top() + (bannerH - 24) / 2, 64, 24);
            p.setPen(Qt::NoPen);
            p.setBrush(m_HoveredBannerButton == BannerButton::Primary ? kAccentHover : kAccent);
            p.drawRoundedRect(btnRect, 4, 4);

            p.setFont(m_SublabelFont);
            p.setPen(Qt::white);
            p.drawText(btnRect, Qt::AlignCenter, QStringLiteral("立即重连"));

            p.setPen(kTextSecondary);
            const QString msg = m_ReconnectSummaryText.isEmpty()
                                    ? QStringLiteral("已保存，下次连接生效")
                                    : m_ReconnectSummaryText;
            const QFontMetrics sfm(m_SublabelFont);
            const int msgW = qMax(20, btnRect.left() - 18);
            p.drawText(QRect(10, bannerRect.top(), msgW, bannerH),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       sfm.elidedText(msg, Qt::ElideRight, msgW));
        } else {
            p.setFont(m_HeaderFont);
            p.setPen(kTextPrimary);
            p.drawText(QRect(10, bannerRect.top() + 7, cw - 20, 18),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       QStringLiteral("断开当前串流并按新设置重连？"));

            const int btnY = bannerRect.bottom() - 30;
            const QRect cancelRect(bannerRect.right() - 56, btnY, 48, 24);
            const QRect confirmRect(cancelRect.left() - 78, btnY, 72, 24);

            p.setPen(Qt::NoPen);
            p.setBrush(m_HoveredBannerButton == BannerButton::Primary ? kAccentHover : kAccent);
            p.drawRoundedRect(confirmRect, 4, 4);
            p.setFont(m_SublabelFont);
            p.setPen(Qt::white);
            p.drawText(confirmRect, Qt::AlignCenter, QStringLiteral("确认重连"));

            p.setPen(QPen(kPanelBorder, 1.0));
            p.setBrush(m_HoveredBannerButton == BannerButton::Secondary ? kHoverBg : Qt::white);
            p.drawRoundedRect(QRectF(cancelRect).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
            p.setPen(kTextSecondary);
            p.drawText(cancelRect, Qt::AlignCenter, QStringLiteral("取消"));
        }
    }

    p.restore();
}

void OverlayMenuPanel::paintSubmenuOverlay(QPainter& p)
{
    if (!m_SubmenuWindow) {
        return;
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int w = m_SubmenuWindow->width();
    const int h = m_SubmenuWindow->height();
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(0, 0, w, h, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    const QRect contentRect(kShadowMargin, kShadowMargin, w - 2 * kShadowMargin, h - 2 * kShadowMargin);
    if (!contentRect.isValid()) {
        return;
    }

    drawRoundedPanelCard(p, contentRect, CascadeMenuLayout::kMenuRadiusDp);

    p.save();
    QPainterPath clipPath;
    clipPath.addRoundedRect(QRectF(contentRect).adjusted(1, 1, -1, -1),
                            CascadeMenuLayout::kMenuRadiusDp - 1,
                            CascadeMenuLayout::kMenuRadiusDp - 1);
    p.setClipPath(clipPath);
    p.translate(contentRect.topLeft());

    const int cw = contentRect.width();
    const int ch = contentRect.height();
    const int viewH = qMax(1, ch - kPanelVertPadding * 2);
    const QRect listClipRect(0, kPanelVertPadding, cw, viewH);
    p.setClipRect(listClipRect);

    auto drawBadge = [&](int rightX, int centerY, const QString& text, const QString& timingKey) -> int {
        if (text.isEmpty()) {
            return rightX;
        }
        p.setFont(m_BadgeFont);
        const QFontMetrics bfm(m_BadgeFont);
        const int bw = bfm.horizontalAdvance(text) + 10;
        const int bh = 18;
        const QRect br(rightX - bw, centerY - bh / 2, bw, bh);

        QColor bg = kBadgeInstantBg;
        QColor fg = kTextMuted;
        if (timingKey == QStringLiteral("runtime_bitrate")) {
            bg = kBadgeBitrateBg;
            fg = kAccent;
        } else if (timingKey == QStringLiteral("next_session")) {
            bg = kBadgeNextBg;
            fg = kTextSecondary;
        } else if (timingKey == QStringLiteral("rejected")) {
            bg = kBadgeRejectBg;
            fg = kDanger;
        }

        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(br, 4, 4);
        p.setPen(fg);
        p.drawText(br, Qt::AlignCenter, text);
        return br.left() - 6;
    };

    int y = kPanelVertPadding - m_SubmenuScrollY;
    for (int i = 0; i < static_cast<int>(m_SubmenuRows.size()); ++i) {
        const CascadeRow& row = m_SubmenuRows[i];
        const QRect rowRect(0, y, cw, row.rowHeight);
        y += row.rowHeight;

        if (rowRect.bottom() < listClipRect.top() || rowRect.top() > listClipRect.bottom()) {
            continue;
        }

        if (row.kind == RowKind::Divider) {
            p.fillRect(QRect(10, rowRect.center().y(), cw - 20, 1), kDivider);
            continue;
        }

        if (row.kind == RowKind::GroupHeader) {
            int rightLimit = cw - 12;
            if (!row.timingBadge.isEmpty()) {
                rightLimit = drawBadge(rightLimit, rowRect.center().y(), row.timingBadge, row.timingKey);
            }
            p.setFont(m_HeaderFont);
            p.setPen(kTextMuted);
            const QFontMetrics hfm(m_HeaderFont);
            p.drawText(QRect(12, rowRect.top(), qMax(20, rightLimit - 12), rowRect.height()),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       hfm.elidedText(row.label, Qt::ElideRight, qMax(20, rightLimit - 12)));
            continue;
        }

        if (row.kind == RowKind::BitrateSlider) {
            const SliderRowRects sr = sliderRowRects(cw, rowRect.top());
            p.setFont(m_HeaderFont);
            p.setPen(kTextPrimary);
            p.drawText(QRect(12, rowRect.top() + 4, cw - 124, 18),
                       Qt::AlignVCenter | Qt::AlignLeft, row.label);

            p.setFont(m_DetailFont);
            p.setPen(m_BitrateStatus == StreamRuntime::BitrateApplyStatus::RejectedFallback
                         ? kDanger
                         : kAccent);
            p.drawText(sr.value, Qt::AlignVCenter | Qt::AlignRight, formatBitrateKbps(m_BitrateKbps));

            // Minus / Plus buttons
            auto paintStepBtn = [&](const QRect& r, const QString& sym, SliderZone z) {
                p.setPen(QPen(kPanelBorder, 1.0));
                p.setBrush((m_SliderHotZone == z || m_SliderPressedZone == z) ? kHoverBg : Qt::white);
                p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
                p.setFont(m_LabelFont);
                p.setPen(kTextPrimary);
                p.drawText(r, Qt::AlignCenter, sym);
            };
            paintStepBtn(sr.minus, QStringLiteral("−"), SliderZone::Minus);
            paintStepBtn(sr.plus, QStringLiteral("+"), SliderZone::Plus);

            // Track + filled progress + thumb
            const int trackCy = sr.track.center().y();
            const QRect trackBar(sr.track.left(), trackCy - 2, sr.track.width(), 4);
            p.setPen(Qt::NoPen);
            p.setBrush(kSliderTrackBg);
            p.drawRoundedRect(trackBar, 2, 2);

            const double frac = bitrateFraction();
            const int fillW = qRound(trackBar.width() * frac);
            if (fillW > 0) {
                p.setBrush(kAccent);
                p.drawRoundedRect(QRect(trackBar.left(), trackBar.top(), fillW, trackBar.height()), 2, 2);
            }

            const int thumbX = trackBar.left() + fillW;
            p.setBrush(Qt::white);
            p.setPen(QPen(kAccent, 2.0));
            p.drawEllipse(QPoint(thumbX, trackCy), 6, 6);

            if (!row.sublabel.isEmpty()) {
                p.setFont(m_BadgeFont);
                p.setPen(kTextMuted);
                const QFontMetrics bfm(m_BadgeFont);
                p.drawText(QRect(12, rowRect.bottom() - 17, cw - 24, 15),
                           Qt::AlignVCenter | Qt::AlignLeft,
                           bfm.elidedText(row.sublabel, Qt::ElideRight, cw - 24));
            }
            continue;
        }

        // Standard selectable row
        const bool isHovered = (i == m_SubmenuHoveredIndex && row.enabled);
        const QRect itemBox = rowRect.adjusted(4, 1, -4, -1);
        if (isHovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(kHoverBg);
            p.drawRoundedRect(itemBox, 4, 4);
        }

        const QColor fg = !row.enabled
                              ? kTextDisabled
                              : (row.kind == RowKind::ReconnectTrigger ? kAccent : kTextPrimary);

        int leftX = 12;
        if (!row.iconName.isEmpty()) {
            UuIconRenderer::drawSvgIcon(
                p,
                UuIconRenderer::uuIconPath(row.iconName),
                QRect(leftX, rowRect.top() + (rowRect.height() - 16) / 2, 16, 16),
                !row.enabled ? kTextDisabled : (row.checked ? kAccent : kTextSecondary));
            leftX += 22;
        }

        int rightLimit = cw - 12;

        // Right-side check / black radio dot (aligned with 05-13 screenshots)
        if (row.checkKind != CheckKind::None) {
            const int markCenterY = rowRect.top() + (row.sublabel.isEmpty() ? rowRect.height() / 2 : 16);
            if (row.checked) {
                if (row.checkKind == CheckKind::Radio) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(kTextPrimary);
                    p.drawEllipse(QPoint(rightLimit - 5, markCenterY), 3, 3);
                } else {
                    UuIconRenderer::drawSvgIcon(
                        p,
                        UuIconRenderer::uuIconPath(QStringLiteral("check")),
                        QRect(rightLimit - 14, markCenterY - 7, 14, 14),
                        kAccent);
                }
            }
            rightLimit -= 18;
        }

        if (!row.timingBadge.isEmpty() && row.kind == RowKind::ReconnectTrigger) {
            rightLimit = drawBadge(rightLimit, rowRect.center().y(), row.timingBadge, row.timingKey);
        }

        const int textAvailW = qMax(24, rightLimit - leftX);
        p.setFont(m_LabelFont);
        p.setPen(fg);
        const QFontMetrics lfm(m_LabelFont);
        if (row.sublabel.isEmpty()) {
            p.drawText(QRect(leftX, rowRect.top(), textAvailW, rowRect.height()),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       lfm.elidedText(row.label, Qt::ElideRight, textAvailW));
        } else {
            p.drawText(QRect(leftX, rowRect.top() + 5, textAvailW, 18),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       lfm.elidedText(row.label, Qt::ElideRight, textAvailW));
            p.setFont(m_SublabelFont);
            p.setPen(kTextMuted);
            const QFontMetrics sfm(m_SublabelFont);
            p.drawText(QRect(leftX, rowRect.top() + 24, cw - leftX - 12, 16),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       sfm.elidedText(row.sublabel, Qt::ElideRight, cw - leftX - 12));
        }
    }

    drawScrollbar(p, listClipRect, m_SubmenuScrollY, totalRowsHeight(m_SubmenuRows));
    p.restore();
}

// ============================================================================
// Pointer & wheel interaction (primary panel + submenu + hover bridge)
// ============================================================================

void OverlayMenuPanel::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_Visible) {
        return;
    }
    m_LeaveTimer.stop();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif

    const BannerButton bBtn = bannerButtonAt(localPos);
    const int cw = width() - 2 * kShadowMargin;
    const int viewH = qMax(1, height() - 2 * kShadowMargin - kPanelVertPadding * 2 - primaryBannerHeight());
    const int idx = (bBtn == BannerButton::None)
                        ? rowAtPoint(m_PrimaryRows, m_PrimaryScrollY, cw, kPanelVertPadding, viewH, localPos)
                        : -1;

    bool dirty = false;
    if (bBtn != m_HoveredBannerButton) {
        m_HoveredBannerButton = bBtn;
        dirty = true;
    }
    if (idx != m_PrimaryHoveredIndex) {
        m_PrimaryHoveredIndex = idx;
        dirty = true;

        if (idx >= 0 && idx < static_cast<int>(m_PrimaryRows.size()) &&
            m_PrimaryRows[idx].kind == RowKind::SubmenuTrigger) {
            const QString targetSub = m_PrimaryRows[idx].submenuId;
            if (targetSub != m_ActiveSubmenuId) {
                m_PendingHoverSubmenuId = targetSub;
                m_HoverSwitchTimer.start(m_ActiveSubmenuId.isEmpty() ? 45 : kHoverSwitchDelayMs);
            } else {
                m_HoverSwitchTimer.stop();
            }
        } else {
            m_HoverSwitchTimer.stop();
            m_PendingHoverSubmenuId.clear();
        }
    }

    if (dirty) {
        forceRepaintPrimary();
    }
    event->accept();
}

void OverlayMenuPanel::mousePressEvent(QMouseEvent* event)
{
    if (!m_Visible || event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }
    beginInteraction();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif

    const BannerButton bBtn = bannerButtonAt(localPos);
    if (bBtn != BannerButton::None) {
        if (!m_ReconnectConfirmExpanded && bBtn == BannerButton::Primary) {
            m_ReconnectConfirmExpanded = true;
            relayoutPanels();
            forceRepaintPrimary();
        } else if (m_ReconnectConfirmExpanded && bBtn == BannerButton::Primary) {
            m_ReconnectConfirmExpanded = false;
            closeMenu();
            if (m_ReconnectCallback) {
                m_ReconnectCallback(true);
            }
        } else if (m_ReconnectConfirmExpanded && bBtn == BannerButton::Secondary) {
            m_ReconnectConfirmExpanded = false;
            relayoutPanels();
            forceRepaintPrimary();
            if (m_ReconnectCallback) {
                m_ReconnectCallback(false);
            }
        }
        event->accept();
        return;
    }

    const int cw = width() - 2 * kShadowMargin;
    const int viewH = qMax(1, height() - 2 * kShadowMargin - kPanelVertPadding * 2 - primaryBannerHeight());
    const int idx = rowAtPoint(m_PrimaryRows, m_PrimaryScrollY, cw, kPanelVertPadding, viewH, localPos);
    if (idx >= 0) {
        activatePrimaryRow(idx);
    }
    event->accept();
}

void OverlayMenuPanel::mouseReleaseEvent(QMouseEvent* event)
{
    event->accept();
}

void OverlayMenuPanel::wheelEvent(QWheelEvent* event)
{
    if (!m_Visible) {
        return;
    }
    const int delta = event->angleDelta().y();
    if (delta != 0) {
        const int viewH = qMax(1, height() - 2 * kShadowMargin - kPanelVertPadding * 2 - primaryBannerHeight());
        const int maxScroll = qMax(0, totalRowsHeight(m_PrimaryRows) - viewH);
        const int next = qBound(0, m_PrimaryScrollY - (delta > 0 ? 32 : -32), maxScroll);
        if (next != m_PrimaryScrollY) {
            m_PrimaryScrollY = next;
            forceRepaintPrimary();
        }
    }
    event->accept();
}

bool OverlayMenuPanel::event(QEvent* ev)
{
    if (ev->type() == QEvent::Enter) {
        m_LeaveTimer.stop();
    } else if (ev->type() == QEvent::Leave) {
        m_HoverSwitchTimer.stop();
        if (m_PrimaryHoveredIndex != -1 || m_HoveredBannerButton != BannerButton::None) {
            m_PrimaryHoveredIndex = -1;
            m_HoveredBannerButton = BannerButton::None;
            forceRepaintPrimary();
        }
        if (m_Visible && m_CloseWhenPointerOutside) {
            schedulePointerOutsideCheck();
        }
    }
    return OverlayRasterWindow::event(ev);
}

void OverlayMenuPanel::handleSubmenuMouseMove(QMouseEvent* event)
{
    if (!m_Visible || !m_SubmenuWindow) {
        return;
    }
    m_LeaveTimer.stop();
    m_HoverSwitchTimer.stop();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif

    const int cw = m_SubmenuWindow->width() - 2 * kShadowMargin;
    const int viewH = qMax(1, m_SubmenuWindow->height() - 2 * kShadowMargin - kPanelVertPadding * 2);

    if (m_SliderDragging) {
        for (int i = 0; i < static_cast<int>(m_SubmenuRows.size()); ++i) {
            if (m_SubmenuRows[i].kind == RowKind::BitrateSlider) {
                const SliderRowRects sr = sliderRowRects(cw, rowTopOffset(m_SubmenuRows, i) - m_SubmenuScrollY);
                const double frac = (localPos.x() - kShadowMargin - sr.track.left()) /
                                    double(qMax(1, sr.track.width()));
                setBitrateFromFraction(frac);
                break;
            }
        }
        event->accept();
        return;
    }

    const int idx = rowAtPoint(m_SubmenuRows, m_SubmenuScrollY, cw, kPanelVertPadding, viewH, localPos);
    const SliderZone hotZone = (idx >= 0) ? sliderZoneAt(localPos, idx) : SliderZone::None;
    if (idx != m_SubmenuHoveredIndex || hotZone != m_SliderHotZone) {
        m_SubmenuHoveredIndex = idx;
        m_SliderHotZone = hotZone;
        forceRepaintSubmenu();
    }
    event->accept();
}

void OverlayMenuPanel::handleSubmenuMousePress(QMouseEvent* event)
{
    if (!m_Visible || !m_SubmenuWindow || event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }
    beginInteraction();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif

    const int cw = m_SubmenuWindow->width() - 2 * kShadowMargin;
    const int viewH = qMax(1, m_SubmenuWindow->height() - 2 * kShadowMargin - kPanelVertPadding * 2);
    const int idx = rowAtPoint(m_SubmenuRows, m_SubmenuScrollY, cw, kPanelVertPadding, viewH, localPos);
    if (idx < 0 || idx >= static_cast<int>(m_SubmenuRows.size())) {
        event->accept();
        return;
    }

    if (m_SubmenuRows[idx].kind == RowKind::BitrateSlider) {
        const SliderZone zone = sliderZoneAt(localPos, idx);
        m_SliderPressedZone = zone;
        if (zone == SliderZone::Minus) {
            adjustBitrateStep(-1, 1);
        } else if (zone == SliderZone::Plus) {
            adjustBitrateStep(1, 1);
        } else if (zone == SliderZone::Track) {
            const SliderRowRects sr = sliderRowRects(cw, rowTopOffset(m_SubmenuRows, idx) - m_SubmenuScrollY);
            const double frac = (localPos.x() - kShadowMargin - sr.track.left()) /
                                double(qMax(1, sr.track.width()));
            setBitrateFromFraction(frac);
            m_SliderDragging = true;
            m_SubmenuWindow->setMouseGrabEnabled(true);
        }
        event->accept();
        return;
    }

    activateSubmenuRow(idx);
    event->accept();
}

void OverlayMenuPanel::handleSubmenuMouseRelease(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        if (m_SliderDragging) {
            m_SliderDragging = false;
            if (m_SubmenuWindow) {
                m_SubmenuWindow->setMouseGrabEnabled(false);
            }
            commitBitrateNow();
        }
        if (m_SliderPressedZone != SliderZone::None) {
            m_SliderPressedZone = SliderZone::None;
            forceRepaintSubmenu();
        }
    }
    event->accept();
}

void OverlayMenuPanel::handleSubmenuWheel(QWheelEvent* event)
{
    if (!m_Visible || !m_SubmenuWindow) {
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint localPos = event->position().toPoint();
#else
    const QPoint localPos = event->pos();
#endif
    const int cw = m_SubmenuWindow->width() - 2 * kShadowMargin;
    const int viewH = qMax(1, m_SubmenuWindow->height() - 2 * kShadowMargin - kPanelVertPadding * 2);
    const int idx = rowAtPoint(m_SubmenuRows, m_SubmenuScrollY, cw, kPanelVertPadding, viewH, localPos);
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        return;
    }

    // Wheel directly over the bitrate slider adjusts bitrate; otherwise scrolls submenu.
    if (idx >= 0 && idx < static_cast<int>(m_SubmenuRows.size()) &&
        m_SubmenuRows[idx].kind == RowKind::BitrateSlider) {
        m_WheelAccum += delta / 120.0;
        const int steps = static_cast<int>(m_WheelAccum);
        if (steps != 0) {
            m_WheelAccum -= steps;
            adjustBitrateStep(steps > 0 ? 1 : -1, qAbs(steps));
        }
        event->accept();
        return;
    }

    const int maxScroll = qMax(0, totalRowsHeight(m_SubmenuRows) - viewH);
    const int next = qBound(0, m_SubmenuScrollY - (delta > 0 ? 32 : -32), maxScroll);
    if (next != m_SubmenuScrollY) {
        m_SubmenuScrollY = next;
        forceRepaintSubmenu();
    }
    event->accept();
}

void OverlayMenuPanel::handleSubmenuLeave()
{
    if (m_SubmenuHoveredIndex != -1 || m_SliderHotZone != SliderZone::None) {
        m_SubmenuHoveredIndex = -1;
        m_SliderHotZone = SliderZone::None;
        forceRepaintSubmenu();
    }
    if (m_Visible && m_CloseWhenPointerOutside) {
        schedulePointerOutsideCheck();
    }
}

// ============================================================================
// Gamepad & keyboard navigation
// ============================================================================

void OverlayMenuPanel::gamepadMoveUp()
{
    if (!m_Visible) return;
    beginInteraction();
    auto stepPrev = [](const std::vector<CascadeRow>& rows, int& idx) {
        if (rows.empty()) return;
        const int n = static_cast<int>(rows.size());
        int cur = (idx < 0) ? n : idx;
        for (int tries = 0; tries < n; ++tries) {
            cur = (cur - 1 + n) % n;
            const auto k = rows[cur].kind;
            if (rows[cur].enabled && k != RowKind::Divider && k != RowKind::GroupHeader) {
                idx = cur;
                return;
            }
        }
    };

    if (m_GamepadInSubmenu && !m_SubmenuRows.empty()) {
        stepPrev(m_SubmenuRows, m_SubmenuHoveredIndex);
        forceRepaintSubmenu();
    } else {
        stepPrev(m_PrimaryRows, m_PrimaryHoveredIndex);
        forceRepaintPrimary();
    }
}

void OverlayMenuPanel::gamepadMoveDown()
{
    if (!m_Visible) return;
    beginInteraction();
    auto stepNext = [](const std::vector<CascadeRow>& rows, int& idx) {
        if (rows.empty()) return;
        const int n = static_cast<int>(rows.size());
        int cur = idx;
        for (int tries = 0; tries < n; ++tries) {
            cur = (cur + 1) % n;
            const auto k = rows[cur].kind;
            if (rows[cur].enabled && k != RowKind::Divider && k != RowKind::GroupHeader) {
                idx = cur;
                return;
            }
        }
    };

    if (m_GamepadInSubmenu && !m_SubmenuRows.empty()) {
        stepNext(m_SubmenuRows, m_SubmenuHoveredIndex);
        forceRepaintSubmenu();
    } else {
        stepNext(m_PrimaryRows, m_PrimaryHoveredIndex);
        forceRepaintPrimary();
    }
}

void OverlayMenuPanel::gamepadSelect()
{
    if (!m_Visible) return;
    beginInteraction();
    if (m_GamepadInSubmenu && m_SubmenuHoveredIndex >= 0 &&
        m_SubmenuHoveredIndex < static_cast<int>(m_SubmenuRows.size())) {
        if (m_SubmenuRows[m_SubmenuHoveredIndex].kind == RowKind::BitrateSlider) {
            commitBitrateNow();
        } else {
            activateSubmenuRow(m_SubmenuHoveredIndex);
        }
        return;
    }

    if (m_PrimaryHoveredIndex >= 0 && m_PrimaryHoveredIndex < static_cast<int>(m_PrimaryRows.size())) {
        if (m_PrimaryRows[m_PrimaryHoveredIndex].kind == RowKind::SubmenuTrigger) {
            openSubmenu(m_PrimaryRows[m_PrimaryHoveredIndex].submenuId);
            m_GamepadInSubmenu = true;
            m_SubmenuHoveredIndex = -1;
            gamepadMoveDown();
        } else {
            activatePrimaryRow(m_PrimaryHoveredIndex);
        }
    }
}

void OverlayMenuPanel::gamepadBack()
{
    if (!m_Visible) return;
    beginInteraction();
    if (m_ReconnectConfirmExpanded) {
        m_ReconnectConfirmExpanded = false;
        relayoutPanels();
        forceRepaintPrimary();
        return;
    }
    if (!m_ActiveSubmenuId.isEmpty()) {
        closeSubmenu();
    } else {
        closeMenu();
    }
}

void OverlayMenuPanel::gamepadAdjustSlider(int direction)
{
    if (!m_Visible || direction == 0) return;
    if (!m_GamepadInSubmenu || m_SubmenuHoveredIndex < 0 ||
        m_SubmenuHoveredIndex >= static_cast<int>(m_SubmenuRows.size()) ||
        m_SubmenuRows[m_SubmenuHoveredIndex].kind != RowKind::BitrateSlider) {
        return;
    }

    if (m_SliderAdjustClock.isValid() && m_SliderAdjustClock.elapsed() < 350) {
        m_SliderAdjustStreak = qMin(m_SliderAdjustStreak + 1, 20);
    } else {
        m_SliderAdjustStreak = 0;
    }
    m_SliderAdjustClock.restart();
    const int mult = (m_SliderAdjustStreak >= 10) ? 4 : (m_SliderAdjustStreak >= 4 ? 2 : 1);
    adjustBitrateStep(direction > 0 ? 1 : -1, mult);
}
