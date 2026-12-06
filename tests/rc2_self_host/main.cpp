#include "testservices.h"
#include "gui/computermodel.h"
#include "gui/appmodel.h"
#include "gui/desktoplaunchbackend.h"
#include "gui/desktoplaunchcontroller.h"

#include <QAbstractItemModelTester>
#include <QFile>
#include <QHostInfo>
#include <QJSEngine>
#include <QMutex>
#include <QNetworkInterface>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

namespace {
const QString selfUuid = QStringLiteral("994c3c7f-5395-496e-baa3-6d648829dc23");
const QString remoteUuid = QStringLiteral("c487a439-2de9-4b91-afb9-e40c36ac8489");
const QString wlan = QStringLiteral("192.168.100.10");
const QString zeroTier = QStringLiteral("10.200.0.10");
const QString remoteIp = QStringLiteral("10.200.0.20");
const QString sharedWan = QStringLiteral("203.0.113.42");
const QString tempV6 = QStringLiteral("2001:db8:4825:dcc1:ad35:4a63:753b:905d");
const QString linkV6 = QStringLiteral("fe80::12");

QSslCertificate certificate()
{
    return QSslCertificate::fromPath(QStringLiteral(":/rc2/server.pem")).value(0);
}

LocalHostAddresses fixtureAddresses()
{
    LocalHostAddresses addresses;
    addresses.add(QHostAddress(wlan), 19, QStringLiteral("wlan6"));
    addresses.add(QHostAddress(zeroTier), 27, QStringLiteral("zerotier"));
    addresses.add(QHostAddress(tempV6), 19, QStringLiteral("wlan6"));
    addresses.add(QHostAddress(linkV6), 19, QStringLiteral("wlan6"));
    // Both hosts report the same WAN. Even if that address is assigned locally,
    // it must not identify the other UUID when read from the WAN field.
    addresses.add(QHostAddress(sharedWan), 30, QStringLiteral("wan"));
    return addresses;
}

void writeHost(QSettings& settings, int row, const QString& uuid, const QString& name,
               const QString& local, const QString& ipv6 = {}, bool apps = true)
{
    settings.setArrayIndex(row);
    settings.setValue("uuid", uuid);
    settings.setValue("hostname", name);
    settings.setValue("customname", true);
    settings.setValue("localaddress", local);
    settings.setValue("ipv6address", ipv6);
    settings.setValue("remoteaddress", sharedWan);
    settings.setValue("remoteport", 48001);
    settings.setValue("mac", QByteArray::fromHex("010203040506"));
    settings.setValue("srvcert", certificate().toPem());
    if (apps) {
        settings.beginWriteArray("apps", 1);
        settings.setArrayIndex(0);
        settings.setValue("id", 42);
        settings.setValue("name", "Desktop");
        settings.setValue("directlaunch", true);
        settings.endArray();
    }
}

void writeTable(QSettings& settings, const QString& table, bool apps = true)
{
    settings.beginWriteArray(table, 2);
    writeHost(settings, 0, selfUuid, QStringLiteral("DemoHost"), wlan, tempV6, apps);
    writeHost(settings, 1, remoteUuid, QStringLiteral("demohost"), remoteIp, {}, apps);
    settings.endArray();
    settings.setValue(QStringLiteral("Pairnames/") + remoteUuid, QStringLiteral("Remote Client"));
    settings.sync();
}

}

class SelfHostTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void addressSnapshot_data();
    void addressSnapshot();
    void liveInterfaceSnapshot();
    void restoreSharedWan_data();
    void restoreSharedWan();
    void legacyLocalIpRequiresIdentity();
    void manualLiteralsAndHostname();
    void mixedMdnsAddresses();
    void lateMdnsReplyAtCommit();
    void lateWanReplyKeepsRemote();
    void latePollReplyAndSpoofedLocalIp();
    void rowOrderPublishesWithModel();
    void refreshAndInvalidateSelection();

private:
    void setAddresses(LocalHostAddresses addresses);
    std::unique_ptr<ComputerManager> makeManager();
    void resolveDiscovery(ComputerManager& manager, const QList<QHostAddress>& addresses);
    QTemporaryDir m_SettingsDir;
    QMutex m_AddressesLock;
    LocalHostAddresses m_Addresses;
};

void SelfHostTest::resolveDiscovery(ComputerManager& manager, const QList<QHostAddress>& addresses)
{
    QMdnsEngine::Service service;
    service.setHostname("demohost.local.");
    service.setPort(DEFAULT_HTTP_PORT);
    MdnsPendingComputer* pending = new MdnsPendingComputer({}, service);
    manager.m_PendingResolution.append(pending);
    for (const auto& address : addresses) {
        QVERIFY(QMetaObject::invokeMethod(pending, "handleResolvedAddress", Q_ARG(QHostAddress, address)));
    }
    QObject::connect(pending, &MdnsPendingComputer::resolvedHost, &manager,
                     &ComputerManager::handleMdnsServiceResolved);
    QVERIFY(QMetaObject::invokeMethod(pending, "handleResolvedTimeout"));
}

void SelfHostTest::initTestCase()
{
    QVERIFY(m_SettingsDir.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("Moonlight-RC2-SelfHost-Test"));
    QCoreApplication::setApplicationName(QStringLiteral("HostFixture"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_SettingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_SettingsDir.path());
    QVERIFY(!certificate().isNull());
    QVERIFY(QSettings().fileName().startsWith(m_SettingsDir.path()));
}

void SelfHostTest::init()
{
    QSettings settings;
    settings.clear();
    settings.sync();
    TestServices::reset();
    setAddresses(fixtureAddresses());
}

void SelfHostTest::setAddresses(LocalHostAddresses addresses)
{
    QMutexLocker lock(&m_AddressesLock);
    m_Addresses = std::move(addresses);
}

std::unique_ptr<ComputerManager> SelfHostTest::makeManager()
{
    return std::unique_ptr<ComputerManager>(new ComputerManager(StreamingPreferences::get(), [this] {
        QMutexLocker lock(&m_AddressesLock);
        return m_Addresses;
    }));
}

void SelfHostTest::addressSnapshot_data()
{
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("local");
    QTest::newRow("wlan") << wlan << true;
    QTest::newRow("zerotier") << zeroTier << true;
    QTest::newRow("same-subnet-remote") << remoteIp << false;
    QTest::newRow("ipv4-loopback") << QStringLiteral("127.0.0.1") << true;
    QTest::newRow("entire-loopback-net") << QStringLiteral("127.23.5.90") << true;
    QTest::newRow("ipv6-loopback") << QStringLiteral("::1") << true;
    QTest::newRow("localhost") << QStringLiteral("localhost") << true;
    QTest::newRow("absolute-localhost") << QStringLiteral("LocalHost.") << true;
    QTest::newRow("mapped-ipv4") << QStringLiteral("::ffff:192.168.100.10") << true;
    QTest::newRow("compatible-is-not-mapped") << QStringLiteral("::192.168.100.10") << false;
    QTest::newRow("temporary-ipv6") << tempV6 << true;
    QTest::newRow("scoped-by-index") << QStringLiteral("fe80::12%19") << true;
    QTest::newRow("scoped-by-name") << QStringLiteral("fe80::12%wlan6") << true;
    QTest::newRow("other-scope") << QStringLiteral("fe80::12%27") << false;
    QTest::newRow("no-scope") << linkV6 << false;
    QTest::newRow("multicast") << QStringLiteral("ff02::1%19") << false;
    QTest::newRow("unspecified") << QStringLiteral("0.0.0.0") << false;
}

void SelfHostTest::addressSnapshot()
{
    QFETCH(QString, address);
    QFETCH(bool, local);
    auto snapshot = fixtureAddresses();
    snapshot.add(QHostAddress(QStringLiteral("ff02::1")), 19, QStringLiteral("wlan6"));
    snapshot.add(QHostAddress(QHostAddress::AnyIPv4), 19, QStringLiteral("wlan6"));
    QCOMPARE(snapshot.contains(address), local);
}

void SelfHostTest::liveInterfaceSnapshot()
{
    const auto snapshot = LocalHostAddresses::snapshot();
    int checked = 0;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!iface.flags().testFlag(QNetworkInterface::IsUp)) {
            continue;
        }
        for (const auto& entry : iface.addressEntries()) {
            auto ip = entry.ip();
            if (ip.isNull() || ip.isMulticast() || ip == QHostAddress::AnyIPv4 ||
                    ip == QHostAddress::AnyIPv6 || ip == QHostAddress::Broadcast || ip == entry.broadcast()) {
                continue;
            }
            if (ip.isInSubnet(QHostAddress(QStringLiteral("fe80::")), 10)) {
                ip.setScopeId(QString::number(iface.index()));
            }
            QVERIFY(snapshot.contains(ip.toString()));
            ++checked;
        }
    }
    QVERIFY(checked > 0);
    qInfo() << "Matched active interface entries:" << checked;
}

void SelfHostTest::restoreSharedWan_data()
{
    QTest::addColumn<QString>("table");
    QTest::newRow("primary-hosts") << QStringLiteral("hosts");
    QTest::newRow("portable-hostsbackup") << QStringLiteral("hostsbackup");
    QTest::newRow("hosts_backup-with-primary-cached-apps") << QStringLiteral("hosts_backup");
}

void SelfHostTest::restoreSharedWan()
{
    QFETCH(QString, table);
    QSettings settings;
    if (table == QStringLiteral("hosts_backup")) {
        writeTable(settings, QStringLiteral("hosts"));
    }
    writeTable(settings, table, table != QStringLiteral("hosts_backup"));
    {
        auto manager = makeManager();
        ComputerModel computers;
        QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
        computers.initialize(manager.get());
        QCOMPARE(computers.rowCount({}), 1);
        QCOMPARE(computers.indexOfHostUuid(selfUuid), -1);
        QCOMPARE(computers.indexOfHostUuid(remoteUuid), 0);
        QVERIFY(!manager->visitDesktopHost(selfUuid, [](NvComputer&) { QFAIL("Hidden UUID reached visitor"); }));
        QVERIFY(manager->visitDesktopHost(remoteUuid, [&](NvComputer& remote) {
            QCOMPARE(remote.name, QStringLiteral("demohost"));
            QCOMPARE(remote.localAddress.address(), remoteIp);
            QCOMPARE(remote.remoteAddress.address(), sharedWan);
            QCOMPARE(remote.remoteAddress.port(), 48001);
            QCOMPARE(remote.serverCert, certificate());
            QCOMPARE(remote.macAddress, QByteArray::fromHex("010203040506"));
            QCOMPARE(remote.appList.size(), 1);
            QCOMPARE(remote.appList.first().id, 42);
            QVERIFY(remote.appList.first().directLaunch);
        }));
        auto* hidden = manager->m_KnownHosts.value(selfUuid);
        QVERIFY(hidden);
        QCOMPARE(hidden->remoteAddress.address(), sharedWan);
        QSignalSpy changes(&computers, &ComputerModel::dataChanged);
        manager->clientSideAttributeUpdated(hidden);
        QCOMPARE(changes.size(), 0);
        AppModel apps;
        apps.initialize(manager.get(), 0, false);
        QCOMPARE(apps.rowCount({}), 1);
        QCOMPARE(apps.data(apps.index(0, 0), AppModel::AppIdRole).toInt(), 42);
        QVERIFY(!apps.initializeForHost(manager.get(), selfUuid, false));
        QCOMPARE(apps.rowCount({}), 0);
        QCOMPARE(NvComputer::getPairname(remoteUuid), QStringLiteral("Remote Client"));
    }
    // A remembered UUID stays hidden after a reboot with a different interface set.
    setAddresses({});
    auto restarted = makeManager();
    QVERIFY(!restarted->getComputerByUuid(selfUuid));
    QCOMPARE(restarted->getComputers().size(), 1);
    QCOMPARE(restarted->getComputerByUuid(remoteUuid)->serverCert, certificate());
    QCOMPARE(restarted->getComputerByUuid(remoteUuid)->appList.size(), 1);
}

void SelfHostTest::legacyLocalIpRequiresIdentity()
{
    const QString ownV4Only = QStringLiteral("192.168.100.31");
    const QString sameAdapter = QStringLiteral("192.168.100.32");
    const QString macConfirmedUuid = QStringLiteral("mac-confirmed");
    auto snapshot = fixtureAddresses();
    snapshot.add(QHostAddress(ownV4Only), 19, QStringLiteral("wlan6"));
    snapshot.add(QHostAddress(sameAdapter), 19, QStringLiteral("wlan6"), QByteArray::fromHex("010203040506"));
    setAddresses(snapshot);
    QSettings settings;
    settings.beginWriteArray("hosts", 3);
    writeHost(settings, 0, selfUuid, QStringLiteral("DemoHost"), ownV4Only);
    writeHost(settings, 1, remoteUuid, QStringLiteral("demohost"), ownV4Only);
    settings.setValue("remoteaddress", remoteIp);
    writeHost(settings, 2, macConfirmedUuid, QStringLiteral("IPv4 only"), sameAdapter);
    settings.endArray();
    settings.sync();
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    QCOMPARE(computers.rowCount({}), 2);
    QVERIFY(!manager->getComputerByUuid(macConfirmedUuid));
    QVERIFY(manager->getComputerByUuid(remoteUuid));
    TestServices::respond(ownV4Only, selfUuid, QStringLiteral("DemoHost"));
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"), ownV4Only);
    manager->startPolling();
    QTRY_COMPARE(computers.rowCount({}), 1);
    QTRY_VERIFY(computers.getComputerInfo(0).value("online").toBool());
    QCOMPARE(computers.getComputerInfo(0).value("id").toString(), remoteUuid);
    QCOMPARE(manager->getComputerByUuid(remoteUuid)->serverCert, certificate());
    QVERIFY(TestServices::queries().contains(ownV4Only));
    QVERIFY(TestServices::queries().contains(remoteIp));
    manager->stopPollingAsync();
}

void SelfHostTest::manualLiteralsAndHostname()
{
    auto local = fixtureAddresses();
    const QString hostname = QHostInfo::localHostName();
    QVERIFY(!hostname.isEmpty());
    const auto resolved = QHostInfo::fromName(hostname).addresses();
    QVERIFY(!resolved.isEmpty());
    for (const auto& address : resolved) {
        bool numericScope;
        const int index = address.scopeId().toInt(&numericScope);
        local.add(address, numericScope ? index : 19, address.scopeId());
    }
    setAddresses(local);
    auto manager = makeManager();
    QSignalSpy added(manager.get(), &ComputerManager::computerAddCompleted);
    const QStringList blocked = {wlan, zeroTier, QStringLiteral("127.0.0.1"), QStringLiteral("::1"),
        QStringLiteral("localhost"), QStringLiteral("::ffff:192.168.100.10"), tempV6,
        QStringLiteral("fe80::12%19"), hostname};
    for (const auto& input : blocked) {
        manager->addNewHostManually(input);
        QTRY_VERIFY_WITH_TIMEOUT(!added.isEmpty(), 2000);
        QCOMPARE(added.takeFirst().first().toBool(), false);
    }
    QCOMPARE(TestServices::queries().size(), 0);
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"), wlan);
    manager->addNewHostManually(remoteIp);
    QTRY_COMPARE_WITH_TIMEOUT(added.size(), 1, 4000);
    QCOMPARE(added.first().first().toBool(), true);
    QCOMPARE(manager->getComputers().size(), 1);
    QCOMPARE(manager->getComputerByUuid(remoteUuid)->activeAddress.address(), remoteIp);
    QCOMPARE(manager->getComputerByUuid(remoteUuid)->localAddress.address(), wlan);
    manager->refreshLocalAddresses();
    QVERIFY(manager->getComputerByUuid(remoteUuid));
    manager.reset();
    auto restarted = makeManager();
    QVERIFY(restarted->getComputerByUuid(remoteUuid));
}

void SelfHostTest::mixedMdnsAddresses()
{
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"), wlan);
    resolveDiscovery(*manager, {QHostAddress(wlan), QHostAddress(QStringLiteral("::ffff:10.200.0.10")),
                                QHostAddress(tempV6), QHostAddress(QStringLiteral("fe80::12%19")),
                                QHostAddress(remoteIp)});
    QTRY_COMPARE(computers.rowCount({}), 1);
    QCOMPARE(TestServices::queries(), QStringList{remoteIp});
    QCOMPARE(computers.getComputerInfo(0).value("id").toString(), remoteUuid);
    const QString otherScope = QStringLiteral("fe80::12%27");
    TestServices::respond(otherScope, QStringLiteral("other-scope"), QStringLiteral("IPv6 peer"));
    resolveDiscovery(*manager, {QHostAddress(QStringLiteral("fe80::12%19")), QHostAddress(otherScope)});
    QTRY_COMPARE(computers.rowCount({}), 2);
    QCOMPARE(TestServices::queries().last(), otherScope);
}

void SelfHostTest::lateMdnsReplyAtCommit()
{
    const QString late = QStringLiteral("192.168.100.66");
    const QString alternate = QStringLiteral("192.168.100.67");
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    TestServices::respond(late, selfUuid, QStringLiteral("DemoHost"));
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"));
    resolveDiscovery(*manager, {QHostAddress(late), QHostAddress(remoteIp)});
    QVERIFY(manager->m_HostTasks.waitForDone(3000));
    // The reply has been queued on the owner thread but has not been applied.
    QVERIFY(!manager->m_KnownHosts.contains(selfUuid));
    auto switched = fixtureAddresses();
    switched.add(QHostAddress(late), 19, QStringLiteral("wlan6"));
    setAddresses(switched);
    QTRY_VERIFY(manager->m_KnownHosts.contains(selfUuid));
    QTRY_COMPARE(computers.rowCount({}), 1);
    QCOMPARE(computers.getComputerInfo(0).value("id").toString(), remoteUuid);
    QVERIFY(!manager->getComputerByUuid(selfUuid));

    setAddresses(fixtureAddresses());
    TestServices::respond(alternate, selfUuid, QStringLiteral("DemoHost"));
    QSignalSpy added(manager.get(), &ComputerManager::computerAddCompleted);
    manager->addNewHostManually(alternate);
    QTRY_COMPARE(added.size(), 1);
    QCOMPARE(added.first().first().toBool(), false);
    QCOMPARE(computers.rowCount({}), 1);
}

void SelfHostTest::lateWanReplyKeepsRemote()
{
    LocalHostAddresses before;
    before.add(QHostAddress(wlan), 19, QStringLiteral("wlan6"));
    setAddresses(before);
    QSettings settings;
    writeTable(settings, QStringLiteral("hosts"));
    auto manager = makeManager();
    QSignalSpy added(manager.get(), &ComputerManager::computerAddCompleted);
    TestServices::respond(sharedWan, remoteUuid, QStringLiteral("demohost"), wlan);
    manager->addNewHostManually(QStringLiteral("::ffff:203.0.113.42"));
    QVERIFY(manager->m_HostTasks.waitForDone(3000));
    QVERIFY(!TestServices::queries().isEmpty());
    setAddresses(fixtureAddresses());
    QTRY_COMPARE(added.size(), 1);
    QCOMPARE(added.first().first().toBool(), false);
    QCOMPARE(manager->getComputers().size(), 1);
    const auto* remote = manager->getComputerByUuid(remoteUuid);
    QVERIFY(remote);
    QCOMPARE(remote->localAddress.address(), remoteIp);
    QCOMPARE(remote->serverCert, certificate());
}

void SelfHostTest::latePollReplyAndSpoofedLocalIp()
{
    const QString oldAddress = QStringLiteral("192.168.100.66");
    QSettings settings;
    settings.beginWriteArray("hosts", 2);
    writeHost(settings, 0, selfUuid, QStringLiteral("DemoHost"), oldAddress);
    settings.setValue("directaddresses", QStringList());
    writeHost(settings, 1, remoteUuid, QStringLiteral("demohost"), remoteIp);
    settings.endArray();
    settings.sync();
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    TestServices::respond(oldAddress, selfUuid, QStringLiteral("DemoHost"));
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"), wlan, 42);
    TestServices::pauseReplyFrom(oldAddress);
    manager->startPolling();
    QTRY_VERIFY(TestServices::replyIsPaused());
    auto switched = fixtureAddresses();
    switched.add(QHostAddress(oldAddress), 19, QStringLiteral("wlan6"));
    setAddresses(switched);
    TestServices::resumeReply();
    QTRY_COMPARE(computers.rowCount({}), 1);
    QTRY_COMPARE(computers.getComputerInfo(0).value("online").toBool(), true);
    QCOMPARE(computers.getComputerInfo(0).value("id").toString(), remoteUuid);
    const auto* remote = manager->getComputerByUuid(remoteUuid);
    {
        QReadLocker lock(&remote->lock);
        QCOMPARE(remote->localAddress.address(), wlan);
        QCOMPARE(remote->activeAddress.address(), remoteIp);
    }
    QVERIFY(!TestServices::queries().contains(sharedWan));
    manager->stopPollingAsync();
}

void SelfHostTest::rowOrderPublishesWithModel()
{
    setAddresses({});
    QSettings settings;
    writeTable(settings, QStringLiteral("hosts"));
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    QCOMPARE(computers.indexOfHostUuid(selfUuid), 0);
    auto* self = manager->getComputerByUuid(selfUuid);
    {
        // A worker may write a name before its state-change event reaches the UI.
        QWriteLocker lock(&self->lock);
        self->name = QStringLiteral("zzz");
    }
    QCOMPARE(manager->getComputers().at(0)->uuid, selfUuid);
    manager->clientSideAttributeUpdated(self);
    QCOMPARE(computers.indexOfHostUuid(selfUuid), 1);
    QCOMPARE(manager->getComputers().at(0)->uuid, remoteUuid);
}

void SelfHostTest::refreshAndInvalidateSelection()
{
    setAddresses({});
    QSettings settings;
    writeTable(settings, QStringLiteral("hosts"));
    auto manager = makeManager();
    ComputerModel computers;
    QAbstractItemModelTester tester(&computers, QAbstractItemModelTester::FailureReportingMode::QtTest);
    computers.initialize(manager.get());
    QCOMPARE(computers.rowCount({}), 2);
    const auto savedIndex = computers.indexOfHostUuid(selfUuid);
    QVERIFY(savedIndex >= 0);

    AppModel selectedApps;
    QAbstractItemModelTester appTester(&selectedApps, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QVERIFY(selectedApps.initializeForHost(manager.get(), selfUuid, false));
    QCOMPARE(selectedApps.rowCount({}), 1);
    QSignalSpy lost(&selectedApps, &AppModel::computerLost);
    QSignalSpy pairing(&computers, &ComputerModel::pairingCompleted);
    auto* self = manager->getComputerByUuid(selfUuid);
    self->activeAddress = NvAddress(wlan, DEFAULT_HTTP_PORT);
    self->activeHttpsPort = DEFAULT_HTTPS_PORT;
    manager->m_HostTasks.setMaxThreadCount(1);
    const auto unpause = std::make_shared<QSemaphore>();
    manager->m_HostTasks.start([unpause] { unpause->tryAcquire(1, 5000); });
    computers.pairComputer(savedIndex, QStringLiteral("1234"));

    QJSEngine engine;
    QFile qml(QStringLiteral(":/rc2/UuMainWorkspace.qml"));
    QVERIFY(qml.open(QIODevice::ReadOnly));
    const auto source = QString::fromUtf8(qml.readAll());
    auto evalFunctions = [&](const QString& start, const QString& end) {
        const auto first = source.indexOf(start);
        const auto last = source.indexOf(end, first);
        QVERIFY(first >= 0 && last > first);
        const auto result = engine.evaluate(source.mid(first, last - first));
        QVERIFY2(!result.isError(), qPrintable(result.toString()));
    };
    evalFunctions("function findDeviceById", "function openSettings");
    evalFunctions("function rebuildDevices", "function launchDesktopForDevice");
    engine.globalObject().setProperty("computerModel", engine.newQObject(&computers));
    QJSEngine::setObjectOwnership(&computers, QJSEngine::CppOwnership);
    QVERIFY(!engine.evaluate("var devicesList = []; var selectedDeviceId = ''; var launchController = null;"
                             "function activeSessionUuid() { return ''; }").isError());
    engine.globalObject().setProperty("selectedDeviceId", selfUuid);
    const auto rebuild = [&] {
        const auto result = engine.evaluate("rebuildDevices(); selectedDeviceId");
        return result.toString();
    };
    QCOMPARE(rebuild(), selfUuid);

    setAddresses(fixtureAddresses());
    // Let the production timer observe the interface change, with no polling enabled.
    QTRY_COMPARE_WITH_TIMEOUT(computers.rowCount({}), 1, 3500);
    unpause->release();
    QTRY_COMPARE(pairing.size(), 1);
    QVERIFY(!pairing.first().first().toString().isEmpty());
    QVERIFY(TestServices::pairingTargets().isEmpty());
    QCOMPARE(lost.size(), 1);
    QCOMPARE(selectedApps.rowCount({}), 0);
    QVERIFY(!selectedApps.createSessionForApp(0));
    QCOMPARE(rebuild(), remoteUuid);

    const int hiddenIndex = computers.indexOfHostUuid(selfUuid);
    const int remoteIndex = computers.indexOfHostUuid(remoteUuid);
    QCOMPARE(hiddenIndex, -1);
    QCOMPARE(remoteIndex, 0);
    for (const int invalid : {-1, 1, std::numeric_limits<int>::max()}) {
        QVERIFY(computers.getComputerInfo(invalid).isEmpty());
        QVERIFY(computers.getConnectionAddressesForComputer(invalid).isEmpty());
        QVERIFY(!computers.setActiveAddressForComputer(invalid, remoteIp, DEFAULT_HTTP_PORT));
        QVERIFY(!computers.resetToAutomaticAddressForComputer(invalid));
        computers.testConnectionForComputer(invalid);
        computers.wakeComputer(invalid);
        computers.renameComputer(invalid, QStringLiteral("wrong"));
        computers.deleteComputer(invalid);
        QVERIFY(!computers.createSessionForCurrentGame(invalid));
        AppModel invalidApps;
        invalidApps.initialize(manager.get(), invalid, false);
        QCOMPARE(invalidApps.rowCount({}), 0);
        QVERIFY(!invalidApps.createSessionForApp(invalid));
    }
    computers.pairComputer(hiddenIndex, QStringLiteral("1234"));
    QCOMPARE(pairing.size(), 2);
    TestServices::respond(remoteIp, remoteUuid, QStringLiteral("demohost"), wlan, 42);
    QSignalSpy added(manager.get(), &ComputerManager::computerAddCompleted);
    manager->addNewHostManually(remoteIp);
    QTRY_COMPARE(added.size(), 1);
    QCOMPARE(added.first().first().toBool(), true);
    computers.pairComputer(remoteIndex, QStringLiteral("1234"));
    QTRY_COMPARE(pairing.size(), 3);
    QCOMPARE(TestServices::pairingTargets(), QStringList{remoteUuid});
    QVERIFY(!pairing.last().first().isValid());

    AppModel remoteApps;
    remoteApps.initialize(manager.get(), remoteIndex, false);
    QCOMPARE(remoteApps.rowCount({}), 1);
    QVERIFY(!remoteApps.createSessionForApp(-1));
    QVERIFY(!remoteApps.createSessionForApp(1));
    remoteApps.setAppHidden(-1, true);
    remoteApps.setAppDirectLaunch(1, true);
    std::unique_ptr<Session> appSession(remoteApps.createSessionForApp(0));
    QVERIFY(appSession);
    QCOMPARE(appSession->hostUuid(), remoteUuid);
    std::unique_ptr<Session> running(computers.createSessionForCurrentGame(remoteIndex));
    QVERIFY(running);
    QCOMPARE(running->hostUuid(), remoteUuid);
    std::unique_ptr<DesktopLaunchController> launcher(createDesktopLaunchController(manager.get(), nullptr));
    QSignalSpy failed(launcher.get(), &DesktopLaunchController::failed);
    QSignalSpy ready(launcher.get(), &DesktopLaunchController::sessionReady);
    launcher->launchDesktopForHost(selfUuid);
    QCOMPARE(failed.size(), 1);
    QCOMPARE(failed.first().at(0).toString(), selfUuid);
    QCOMPARE(failed.first().at(2).value<DesktopLaunchController::Error>(), DesktopLaunchController::HostRemoved);
    launcher->launchDesktopForHost(remoteUuid);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().at(0).toString(), remoteUuid);
    QPointer<Session> prepared = qobject_cast<Session*>(ready.first().at(2).value<QObject*>());
    QVERIFY(prepared);
    QCOMPARE(prepared->hostUuid(), remoteUuid);
    QVERIFY(prepared->initialize(nullptr));

    auto switched = fixtureAddresses();
    switched.add(QHostAddress(remoteIp), 27, QStringLiteral("zerotier"));
    setAddresses(switched);
    manager->refreshLocalAddresses();
    QCOMPARE(computers.rowCount({}), 0);
    QCOMPARE(remoteApps.rowCount({}), 0);
    QCOMPARE(rebuild(), QString());
    QVERIFY(!prepared->initialize(nullptr));
    QTRY_COMPARE(failed.size(), 2);
    QTRY_VERIFY(prepared.isNull());
}

QTEST_GUILESS_MAIN(SelfHostTest)
#include "main.moc"
