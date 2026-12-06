#include "backend/desktopresolver.h"
#include "gui/desktoplaunchcontroller.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>

namespace {
using Status = DesktopResolver::Status;
using Controller = DesktopLaunchController;

NvApp app(int id, const QString& name)
{
    NvApp result;
    result.id = id;
    result.name = name;
    return result;
}

const QString HostA = QStringLiteral("uuid-a");
const QString HostB = QStringLiteral("uuid-b");
const NvApp Desktop = app(7, QStringLiteral("Desktop"));
const NvApp Game = app(42, QStringLiteral("Desktop Game"));

auto resolve(QVector<NvApp> apps, const DesktopResolver::Selection& choice = {})
{
    return DesktopResolver::resolve(HostA, choice, apps);
}

class FakeBackend final : public DesktopLaunchBackend
{
public:
    struct Row {
        QString uuid;
        QString name;
        Host status;
    };
    struct PendingPair {
        QString uuid;
        quint64 instance;
        std::function<void(Failure)> complete;
    };
    struct PendingFetch {
        QString uuid;
        quint64 instance;
        std::function<void(Catalogue)> complete;
    };
    struct Launch {
        QString uuid;
        quint64 instance;
        int id;
        QString displayName;
        std::optional<bool> useVdd;
        int runningAppId;
    };

    std::optional<Host> host(const QString& uuid) override
    {
        for (const auto& row : rows) {
            if (row.uuid == uuid) {
                return row.status;
            }
        }
        return std::nullopt;
    }
    void setDiscovering(bool enabled) override { discovering = enabled; }
    QString generatePin() override { return QStringLiteral("0379"); }
    void pair(const QString& uuid, quint64 instance, const QString&,
              std::function<void(Failure)> complete) override
    {
        pairs.append({uuid, instance, std::move(complete)});
    }
    void fetch(const QString& uuid, quint64 instance, std::function<void(Catalogue)> complete) override
    {
        fetches.append({uuid, instance, std::move(complete)});
    }
    void cancelWork() override { ++cancellations; }
    QString localSessionHostUuid() override { return localUuid; }
    void foregroundSession(const QString& uuid) override { foregrounds.append(uuid); }
    QObject* createSession(const QString& uuid, quint64 instance, const NvApp& result,
                           const QString& displayName, std::optional<bool> useVdd, int runningAppId) override
    {
        launches.append({uuid, instance, result.id, displayName, useVdd, runningAppId});
        session = new QObject;
        return session;
    }
    void invalidatePreparedSession(QObject*) override { ++invalidations; }

    void respond(int index, QVector<NvApp> apps, bool busy = false, int runningAppId = 0)
    {
        auto complete = std::move(fetches[index].complete);
        complete({{}, std::move(apps), busy, runningAppId});
    }
    void pairResult(int index, Failure failure = {})
    {
        auto complete = std::move(pairs[index].complete);
        complete(std::move(failure));
    }

    QVector<Row> rows{{HostA, QStringLiteral("Same name"), {Host::Online, 1, true, true, true}},
                      {HostB, QStringLiteral("Same name"), {Host::Online, 2, true, true, false}}};
    QVector<PendingPair> pairs;
    QVector<PendingFetch> fetches;
    QVector<Launch> launches;
    QStringList foregrounds;
    QString localUuid;
    QPointer<QObject> session;
    bool discovering = false;
    int cancellations = 0;
    int invalidations = 0;
};

struct Harness {
    explicit Harness(int timeoutMs = 120000)
        : settings(dir.filePath(QStringLiteral("desktop.ini")), QSettings::IniFormat),
          controller(&backend, &settings, nullptr, timeoutMs)
    {
        Q_ASSERT(dir.isValid());
    }
    QTemporaryDir dir;
    QSettings settings;
    FakeBackend backend;
    Controller controller;
};

Controller::Error lastError(const QSignalSpy& failed)
{
    return failed.constLast().at(2).value<Controller::Error>();
}
}

class DesktopLaunchTest : public QObject
{
    Q_OBJECT
private slots:
    void queuedAutomaticReconnectChecksPowerGenerationAtExecution()
    {
        Harness h;
        const QString oldGeneration = h.controller.automaticReconnectGeneration(HostA);
        const QString otherGeneration = h.controller.automaticReconnectGeneration(HostB);
        QVERIFY(h.controller.canReconnectAutomatically(HostA, oldGeneration));
        QMetaObject::invokeMethod(&h.controller, [&] {
            h.controller.launchAutomaticReconnect(HostA, oldGeneration, QString(), QVariant());
        }, Qt::QueuedConnection);

        const auto intent = PowerDisconnectIntent::publish(HostA);
        QVERIFY(intent);
        QCOMPARE(h.controller.automaticReconnectGeneration(HostA), QString());
        QVERIFY(!h.controller.canReconnectAutomatically(HostA, oldGeneration));
        QVERIFY(h.controller.canReconnectAutomatically(HostB, otherGeneration));
        PowerDisconnectIntent::finish(*intent);

        // Release the latch before the queued call runs. The old generation
        // must stay invalid even when the new request is ready to launch.
        h.controller.launchDesktopForHost(HostA);
        QCOMPARE(h.backend.fetches.size(), 1);
        QSignalSpy coalesced(&h.controller, &Controller::requestCoalesced);
        QCoreApplication::sendPostedEvents(&h.controller, QEvent::MetaCall);
        QCOMPARE(coalesced.count(), 0);
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.backend.launches.size(), 1);
        QCOMPARE(h.backend.launches.first().uuid, HostA);
        QVERIFY(!h.controller.canReconnectAutomatically(HostA, oldGeneration));
    }

    void powerInvalidatesPreparedSessionBeforeSessionReady()
    {
        Harness h;
        QSignalSpy ready(&h.controller, &Controller::sessionReady);
        std::optional<PowerDisconnectIntent::DisconnectRequest> intent;
        bool confirmed = false;
        connect(&h.controller, &Controller::requestChanged, &h.controller, [&] {
            if (h.controller.state() == Controller::Starting) {
                intent = PowerDisconnectIntent::publish(HostA);
                QVERIFY(intent);
                h.controller.preparePowerDisconnect(*intent, [&](bool disconnected) { confirmed = disconnected; });
            }
        });

        h.controller.launchDesktopForHost(HostA);
        const auto token = h.controller.requestToken();
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.controller.state(), Controller::Idle);
        QCOMPARE(h.backend.invalidations, 1);
        QVERIFY(confirmed);
        QVERIFY(!h.controller.canStartPreparedSession(HostA, token));
        QCOMPARE(ready.count(), 0);
        PowerDisconnectIntent::finish(*intent);
        QVERIFY(PowerDisconnectIntent::beginExplicitConnection(HostA));
    }

    void powerOnOtherHostPreservesPendingDesktopWork()
    {
        Harness h;
        h.controller.launchDesktopForHost(HostB);
        const auto token = h.controller.requestToken();
        const auto generation = h.controller.automaticReconnectGeneration(HostB);

        const auto intent = PowerDisconnectIntent::publish(HostA);
        QVERIFY(intent);
        bool confirmed = false;
        h.controller.preparePowerDisconnect(*intent, [&](bool disconnected) { confirmed = disconnected; });
        QVERIFY(confirmed);
        QCOMPARE(h.controller.state(), Controller::Refreshing);
        QCOMPARE(h.controller.requestToken(), token);
        QVERIFY(h.controller.canReconnectAutomatically(HostB, generation));
        h.backend.respond(0, {Desktop}, true, Desktop.id);
        QCOMPARE(h.backend.launches.size(), 1);
        QCOMPARE(h.backend.launches.first().uuid, HostB);
        QCOMPARE(h.backend.launches.first().runningAppId, Desktop.id);
        PowerDisconnectIntent::finish(*intent);
        QVERIFY(PowerDisconnectIntent::beginExplicitConnection(HostA));
    }

    void englishExact()
    {
        const auto match = resolve({Game, app(5, QStringLiteral("  dEsKToP\t"))});
        QCOMPARE(match.status, Status::Found);
        QCOMPARE(match.app.id, 5);
        QCOMPARE(resolve({app(2, QStringLiteral("Remote Desktop"))}).app.id, 2);
    }

    void chineseExact()
    {
        for (const auto& title : {QStringLiteral("\u684c\u9762"), QStringLiteral("\u684c\u9762\u6a21\u5f0f"),
                                  QStringLiteral("\u8fdc\u7a0b\u684c\u9762")}) {
            QCOMPARE(resolve({app(15, title)}).app.id, 15);
            QCOMPARE(resolve({app(15, title + QStringLiteral(" Pro"))}).status, Status::NotFound);
        }
    }

    void unicodeNfkc()
    {
        const auto match = resolve({app(14, QStringLiteral("\u3000\uff24\uff45\uff53\uff4b\uff54\uff4f\uff50\u3000"))});
        QCOMPARE(match.status, Status::Found);
        QCOMPARE(match.app.id, 14);
    }

    void explicitChoiceByUuidIdAndName()
    {
        const auto custom = app(19, QStringLiteral("Workstation"));
        QCOMPARE(resolve({Desktop, custom}, {HostA, 19, QStringLiteral("Workstation")}).app.id, 19);
        QCOMPARE(resolve({Desktop, custom}, {HostA, 0, QStringLiteral(" workstation ")}).app.id, 19);
        QCOMPARE(resolve({Desktop, custom}, {HostB, 19, QStringLiteral("Workstation")}).app.id, 7);
        QCOMPARE(resolve({Desktop, custom}, {HostA, 19, {}}).app.id, 7);
    }

    void ambiguousAliasesAndNames()
    {
        const auto second = app(8, QStringLiteral("\u684c\u9762"));
        QCOMPARE(resolve({Desktop, second}).status, Status::Ambiguous);
        QCOMPARE(resolve({second, Desktop}).status, Status::Ambiguous);
        QCOMPARE(resolve({Desktop, app(8, QStringLiteral("desktop"))},
                         {HostA, 0, QStringLiteral("Desktop")}).status, Status::Ambiguous);
        QCOMPARE(resolve({Desktop, second}, {HostA, 7, QStringLiteral("Desktop")}).app.id, 7);
        QCOMPARE(resolve({Desktop, app(7, Game.name)}).status, Status::Ambiguous);
    }

    void staleOrRecycledId()
    {
        const DesktopResolver::Selection old{HostA, 42, QStringLiteral("My Desktop")};
        QCOMPARE(resolve({Desktop}, old).app.id, 7);
        QCOMPARE(resolve({Game, Desktop}, old).app.id, 7);
        QCOMPARE(resolve({Game}, old).status, Status::NotFound);
        QCOMPARE(resolve({app(42, QStringLiteral("Desktop"))}, old).status, Status::NotFound);
    }

    void noGuessFromSingleGameOrFlags()
    {
        auto game = Game;
        game.directLaunch = true;
        game.hdrSupported = true;
        QCOMPARE(resolve({game}).status, Status::NotFound);
        QCOMPARE(resolve({game, Desktop}).app.id, 7);
    }

    void emptyAndFetchFailed()
    {
        QCOMPARE(resolve({}).status, Status::EmptyAppList);
        QCOMPARE(DesktopResolver::resolve(HostA, {}, std::nullopt).status, Status::FetchFailed);
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {});
        QCOMPARE(lastError(errors), Controller::EmptyAppList);
        h.controller.refresh(h.controller.requestToken());
        h.backend.fetches[1].complete({{Controller::FetchFailed, QStringLiteral("HTTP 503")}, {}});
        QCOMPARE(lastError(errors), Controller::FetchFailed);
        QCOMPARE(errors.constLast().at(3).toString(), QStringLiteral("HTTP 503"));
        QVERIFY(h.backend.launches.isEmpty());
    }

    void reorderAndSameNameAfterDiscovery()
    {
        Harness h;
        h.backend.rows[0].status.availability = FakeBackend::Host::Unknown;
        h.controller.launchDesktopForHost(HostA);
        const auto token = h.controller.requestToken();
        QCOMPARE(h.controller.state(), Controller::Discovering);
        QVERIFY(h.backend.discovering);
        std::reverse(h.backend.rows.begin(), h.backend.rows.end());
        h.backend.rows[1].status.availability = FakeBackend::Host::Online;
        emit h.backend.hostsChanged();
        QCOMPARE(h.backend.fetches.size(), 1);
        QCOMPARE(h.backend.fetches[0].uuid, HostA);
        QCOMPARE(h.backend.fetches[0].instance, 1u);
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.controller.requestToken(), token);
        QCOMPARE(h.backend.launches[0].uuid, HostA);
        QVERIFY(!h.backend.discovering);
    }

    void removalAndReplacementRejectOldReply()
    {
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.controller.launchDesktopForHost(HostA);
        const auto token = h.controller.requestToken();
        h.backend.rows.removeAt(0);
        emit h.backend.hostsChanged();
        QCOMPARE(lastError(errors), Controller::HostRemoved);
        h.backend.rows.append({HostA, QStringLiteral("Same name"), {FakeBackend::Host::Online, 3, true, true, true}});
        h.controller.launchDesktopForHost(HostA);
        QVERIFY(h.controller.requestToken() > token);
        h.backend.respond(0, {Desktop});
        QVERIFY(h.backend.launches.isEmpty());
        h.backend.respond(1, {app(9, QStringLiteral("Desktop"))});
        QCOMPARE(h.backend.launches.size(), 1);
        QCOMPARE(h.backend.launches[0].id, 9);
        QCOMPARE(h.backend.launches[0].instance, 3u);
    }

    void removalInvalidatesUnstartedSession()
    {
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.controller.state(), Controller::Starting);
        h.backend.rows.removeAt(0);
        emit h.backend.hostsChanged();
        QCOMPARE(lastError(errors), Controller::HostRemoved);
        QCOMPARE(h.backend.invalidations, 1);
        QCOMPARE(h.controller.state(), Controller::Idle);
        h.controller.launchDesktopForHost(HostB);
        h.backend.respond(1, {Desktop});
        QCOMPARE(h.backend.launches.constLast().uuid, HostB);
    }

    void pairingIsBoundToRequestAndUuid()
    {
        Harness h;
        QSignalSpy pins(&h.controller, &Controller::pairingPin);
        h.backend.rows[0].status.paired = false;
        h.backend.rows[1].status.paired = false;
        h.controller.launchDesktopForHost(HostA);
        h.controller.launchDesktopForHost(HostB);
        QCOMPARE(pins.size(), 2);
        QCOMPARE(pins.constLast().at(0).toString(), HostB);
        QCOMPARE(pins.constLast().at(2).toString(), QStringLiteral("0379"));
        h.backend.pairResult(0);
        QCOMPARE(h.controller.state(), Controller::Pairing);
        QVERIFY(h.backend.fetches.isEmpty());
        h.backend.pairResult(1);
        QCOMPARE(h.backend.fetches.size(), 1);
        QCOMPARE(h.backend.fetches[0].uuid, HostB);
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.backend.launches[0].uuid, HostB);
    }

    void doubleClickAndSessionLifecycle()
    {
        Harness h;
        QSignalSpy duplicate(&h.controller, &Controller::requestCoalesced);
        QVERIFY(QMetaObject::invokeMethod(&h.controller, "launchDesktopForHost", Q_ARG(QString, HostA)));
        const auto token = h.controller.requestToken();
        h.controller.launchDesktopForHost(HostA);
        QCOMPARE(h.backend.fetches.size(), 1);
        h.backend.respond(0, {Desktop});
        h.controller.launchDesktopForHost(HostA);
        QCOMPARE(h.controller.state(), Controller::Starting);
        emit h.backend.sessionInitializing(h.backend.session);
        emit h.backend.sessionConnected(h.backend.session);
        h.controller.launchDesktopForHost(HostA);
        QCOMPARE(h.controller.state(), Controller::Streaming);
        QCOMPARE(h.controller.requestToken(), token);
        QCOMPARE(h.backend.launches.size(), 1);
        QCOMPARE(h.backend.foregrounds, QStringList({HostA, HostA, HostA}));
        QCOMPARE(duplicate.size(), 3);
        emit h.backend.sessionEnded(h.backend.session);
        QCOMPARE(h.controller.state(), Controller::Idle);
        h.controller.launchDesktopForHost(HostA);
        QVERIFY(h.controller.requestToken() > token);
        QCOMPARE(h.backend.fetches.size(), 2);
    }

    void existingLocalSession()
    {
        Harness h;
        h.backend.localUuid = HostA;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.controller.launchDesktopForHost(HostA);
        QCOMPARE(h.backend.foregrounds, QStringList({HostA}));
        h.controller.launchDesktopForHost(HostB);
        QCOMPARE(lastError(errors), Controller::LocalSessionBusy);
        QVERIFY(h.backend.fetches.isEmpty());
        h.backend.localUuid.clear();
        h.controller.launchDesktopForHost(HostB);
        h.backend.localUuid = HostA;
        h.backend.respond(0, {Desktop});
        QCOMPARE(lastError(errors), Controller::LocalSessionBusy);
        QVERIFY(h.backend.launches.isEmpty());
    }

    void busyMatchingDesktopResumes()
    {
        Harness h;
        QSignalSpy sessions(&h.controller, &Controller::sessionReady);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {Game, Desktop}, true, Desktop.id);
        QCOMPARE(sessions.size(), 1);
        QVERIFY(sessions[0].at(4).toBool());
        QCOMPARE(h.backend.launches.size(), 1);
        QCOMPARE(h.backend.launches[0].runningAppId, Desktop.id);
    }

    void busyOtherGameOrUnknownDoesNotLaunch()
    {
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        for (const auto id : {Game.id, 0}) {
            h.controller.launchDesktopForHost(HostA);
            h.backend.respond(h.backend.fetches.size() - 1, {Desktop, Game}, true, id);
            QCOMPARE(lastError(errors), Controller::HostBusy);
            QCOMPARE(h.controller.state(), Controller::Idle);
        }
        QVERIFY(h.backend.launches.isEmpty());
    }

    void hostRefusesResume()
    {
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {Desktop}, true, Desktop.id);
        emit h.backend.sessionInitializing(h.backend.session);
        emit h.backend.sessionHostBusy(h.backend.session, QStringLiteral("Host refused resume"));
        QCOMPARE(lastError(errors), Controller::HostBusy);
        QCOMPARE(h.backend.launches.size(), 1);
        emit h.backend.sessionEnded(h.backend.session);
        QCOMPARE(h.controller.state(), Controller::Idle);
    }

    void offlineReportsWakeCapability()
    {
        Harness h;
        QSignalSpy offline(&h.controller, &Controller::hostOffline);
        h.backend.rows[0].status.availability = FakeBackend::Host::Offline;
        h.controller.launchDesktopForHost(HostA);
        h.backend.rows[1].status.availability = FakeBackend::Host::Offline;
        h.controller.launchDesktopForHost(HostB);
        QCOMPARE(offline.size(), 2);
        QVERIFY(offline[0].at(2).toBool());
        QVERIFY(!offline[1].at(2).toBool());
        QVERIFY(h.backend.pairs.isEmpty());
        QVERIFY(h.backend.fetches.isEmpty());
    }

    void cancelAndTimeoutAllowImmediateRetry()
    {
        Harness h(100);
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.backend.rows[0].status.paired = false;
        h.controller.launchDesktopForHost(HostA);
        const auto first = h.controller.requestToken();
        h.controller.cancel(first);
        QCOMPARE(lastError(errors), Controller::Cancelled);
        QCOMPARE(h.controller.state(), Controller::Idle);
        h.controller.launchDesktopForHost(HostA);
        const auto second = h.controller.requestToken();
        QVERIFY(second > first);
        h.controller.cancel(first);
        h.backend.pairResult(0);
        QCOMPARE(h.controller.state(), Controller::Pairing);
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 2, 2000);
        QCOMPARE(lastError(errors), Controller::TimedOut);
        QCOMPARE(h.controller.state(), Controller::Idle);
        h.backend.rows[0].status.paired = true;
        h.controller.launchDesktopForHost(HostA);
        h.backend.pairResult(1);
        QCOMPARE(h.backend.fetches.size(), 1);
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.backend.launches.size(), 1);
        QVERIFY(h.controller.requestToken() > second);
    }

    void pairingCertificateMismatch()
    {
        Harness h;
        QSignalSpy errors(&h.controller, &Controller::failed);
        h.backend.rows[0].status.paired = false;
        h.controller.launchDesktopForHost(HostA);
        h.backend.pairResult(0, {Controller::CertificateMismatch, QStringLiteral("Pinned certificate changed")});
        QCOMPARE(lastError(errors), Controller::CertificateMismatch);
        QCOMPARE(h.controller.state(), Controller::Idle);
        QVERIFY(h.backend.fetches.isEmpty());
    }

    void manualIdUsesFreshDirectoryAndPersistsByUuid()
    {
        Harness h;
        QSignalSpy required(&h.controller, &Controller::selectionRequired);
        QSignalSpy saved(&h.controller, &Controller::selectionSaved);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {Game});
        QCOMPARE(required.constLast().at(2).value<Controller::Error>(), Controller::DesktopNotFound);
        QCOMPARE(required.constLast().at(3).toList().size(), 1);
        const auto token = h.controller.requestToken();
        h.controller.specifyDesktop(token, Game.id, Game.name);
        h.backend.respond(1, {app(Game.id, QStringLiteral("Reused ID"))});
        QCOMPARE(required.constLast().at(2).value<Controller::Error>(), Controller::InvalidSelection);
        QVERIFY(saved.isEmpty());
        h.controller.specifyDesktop(h.controller.requestToken(), Game.id, QString());
        h.backend.respond(2, {Game});
        QCOMPARE(saved.size(), 1);
        QSettings disk(h.settings.fileName(), QSettings::IniFormat);
        QCOMPARE(disk.value(QStringLiteral("DesktopLaunch/uuid-a/customDesktopAppId")).toInt(), Game.id);
        QCOMPARE(disk.value(QStringLiteral("DesktopLaunch/uuid-a/customDesktopAppName")).toString(), Game.name);
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostB);
        h.backend.respond(3, {Game, Desktop});
        QCOMPARE(h.backend.launches.constLast().id, Desktop.id);
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(4, {Game, Desktop});
        QCOMPARE(h.backend.launches.constLast().id, Game.id);
    }

    void manualNameSurvivesIdChange()
    {
        Harness h;
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(0, {Game});
        h.controller.specifyDesktop(h.controller.requestToken(), 0, QStringLiteral(" desktop game "));
        h.backend.respond(1, {Game});
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(2, {Desktop, app(88, Game.name)});
        QCOMPARE(h.backend.launches.constLast().id, 88);
    }

    void displayOptionsArePreserved()
    {
        Harness h;
        const QString monitor = QStringLiteral("physical-monitor-id");
        h.controller.launchDesktopForHost(HostA, monitor, QVariant(true));
        h.backend.respond(0, {Desktop});
        QCOMPARE(h.backend.launches[0].displayName, monitor);
        QVERIFY(h.backend.launches[0].useVdd.value());
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostA, monitor);
        h.backend.respond(1, {Desktop});
        QCOMPARE(h.backend.launches[1].displayName, monitor);
        QVERIFY(!h.backend.launches[1].useVdd.value());
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostA, QStringLiteral("vdd"));
        h.backend.respond(2, {Desktop});
        QVERIFY(h.backend.launches[2].displayName.isEmpty());
        QVERIFY(h.backend.launches[2].useVdd.value());
        emit h.backend.sessionEnded(h.backend.session);
        h.controller.launchDesktopForHost(HostA);
        h.backend.respond(3, {Desktop});
        QVERIFY(!h.backend.launches[3].useVdd.has_value());
    }
};

QTEST_GUILESS_MAIN(DesktopLaunchTest)
#include "main.moc"
