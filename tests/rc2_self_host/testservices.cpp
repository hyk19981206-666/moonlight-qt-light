#include "testservices.h"
#include "backend/nvpairingmanager.h"
#include "backend/boxartmanager.h"
#include "settings/compatfetcher.h"
#include "streaming/session.h"

#include <QMutex>
#include <QWaitCondition>
#include <QXmlStreamReader>
#include <QtEndian>

namespace {
QMutex mutex;
QWaitCondition releaseReply;
QHash<QString, QString> replies;
QStringList requests;
QStringList pairs;
QString pausedAddress;
bool paused = false;

NvApp desktop()
{
    NvApp app;
    app.name = QStringLiteral("Desktop");
    app.id = 42;
    return app;
}
}

void TestServices::reset()
{
    QMutexLocker lock(&mutex);
    replies.clear();
    requests.clear();
    pairs.clear();
    pausedAddress.clear();
    paused = false;
    releaseReply.wakeAll();
}

void TestServices::respond(const QString& address, const QString& uuid, const QString& name,
                           const QString& advertisedLocal, int currentApp)
{
    QMutexLocker lock(&mutex);
    replies[address] = QStringLiteral("<root><uniqueid>%1</uniqueid><hostname>%2</hostname>"
                                      "<LocalIP>%3</LocalIP><currentgame>%4</currentgame>"
                                      "<PairStatus>1</PairStatus><state>SUNSHINE_SERVER_FREE</state>"
                                      "<appversion>7.1.0.0</appversion><mac>01:02:03:04:05:06</mac>"
                                      "</root>").arg(uuid, name, advertisedLocal).arg(currentApp);
}

void TestServices::pauseReplyFrom(const QString& address)
{
    QMutexLocker lock(&mutex);
    pausedAddress = address;
}

bool TestServices::replyIsPaused()
{
    QMutexLocker lock(&mutex);
    return paused;
}

void TestServices::resumeReply()
{
    QMutexLocker lock(&mutex);
    pausedAddress.clear();
    releaseReply.wakeAll();
}

QStringList TestServices::queries()
{
    QMutexLocker lock(&mutex);
    return requests;
}

QStringList TestServices::pairingTargets()
{
    QMutexLocker lock(&mutex);
    return pairs;
}

// Link-time replacements for transport, rendering, and preferences. The host
// manager, mDNS resolver, item models and desktop launch controller are real.
NvHTTP::NvHTTP(NvAddress address, uint16_t port, QSslCertificate cert, bool trueUid,
               QNetworkAccessManager* nam, QString uuid)
    : m_Nam(nam), m_ServerCert(std::move(cert)), m_UseTrueUid(trueUid), m_Uuid(std::move(uuid))
{
    setAddress(address);
    setHttpsPort(port ? port : DEFAULT_HTTPS_PORT);
}

NvHTTP::NvHTTP(NvComputer* computer, QNetworkAccessManager* nam)
    : NvHTTP(computer->activeAddress, computer->activeHttpsPort, computer->serverCert,
             false, nam, computer->uuid) {}

void NvHTTP::setAddress(NvAddress address) { m_Address = std::move(address); }
void NvHTTP::setHttpsPort(uint16_t port) { m_BaseUrlHttps.setPort(port); }
void NvHTTP::setTrueUid(bool useTrueUid) { m_UseTrueUid = useTrueUid; }
void NvHTTP::setHostUuid(QString uuid) { m_Uuid = std::move(uuid); }
void NvHTTP::setServerCert(QSslCertificate cert) { m_ServerCert = std::move(cert); }
uint16_t NvHTTP::httpPort() { return m_Address.port(); }
uint16_t NvHTTP::httpsPort() { return m_BaseUrlHttps.port(); }
NvAddress NvHTTP::address() { return m_Address; }
QSslCertificate NvHTTP::serverCert() { return m_ServerCert; }

QString NvHTTP::getServerInfo(NvLogLevel, bool)
{
    QMutexLocker lock(&mutex);
    const auto address = m_Address.address();
    requests.append(address);
    if (pausedAddress == address) {
        paused = true;
        while (pausedAddress == address && releaseReply.wait(&mutex, 5000)) {}
        paused = false;
    }
    const auto reply = replies.value(address);
    if (reply.isEmpty()) {
        throw QtNetworkReplyException(QNetworkReply::HostNotFoundError, QStringLiteral("No test response"));
    }
    return reply;
}

QString NvHTTP::getPairedServerInfo(NvLogLevel level, int) { return getServerInfo(level); }
QVector<NvApp> NvHTTP::getAppList(bool) { return {desktop()}; }
QVariantList NvHTTP::getDisplays() { return {}; }
void NvHTTP::quitApp() {}
QVector<NvDisplayMode> NvHTTP::getDisplayModeList(QString) { return {}; }
bool NvHTTP::supportsPhysicalDisplayMode(const QString&) { return false; }
bool NvHTTP::isServerBusy(const QString& info) { return getCurrentGame(info) != 0; }
int NvHTTP::getCurrentGame(QString info) { return getXmlString(info, QStringLiteral("currentgame")).toInt(); }

QString NvHTTP::getXmlString(QString xml, QString tagName)
{
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && reader.name() == tagName) {
            return reader.readElementText();
        }
    }
    return {};
}

NvPairingManager::NvPairingManager(NvComputer* computer)
    : m_Http(computer), m_Cert(nullptr), m_PrivateKey(nullptr), m_Computer(computer) {}
NvPairingManager::~NvPairingManager() = default;
NvPairingManager::PairState NvPairingManager::pair(QString, QString, QSslCertificate& certificate,
                                                 DesktopRequest* desktopRequest)
{
    QMutexLocker lock(&mutex);
    pairs.append(m_Computer->uuid);
    certificate = QSslCertificate::fromPath(QStringLiteral(":/rc2/server.pem")).value(0);
    if (desktopRequest) {
        desktopRequest->pairName = QStringLiteral("Fixture Client");
    }
    return PAIRED;
}

CompatFetcher::CompatFetcher(QObject* parent) : QObject(parent), m_Nam(nullptr) {}
void CompatFetcher::start() {}
void CompatFetcher::handleCompatInfoFetched(QNetworkReply*) {}
bool CompatFetcher::isGfeVersionSupported(QString) { return true; }

StreamingPreferences::StreamingPreferences(QQmlEngine*)
{
    enableMdns = false;
    detectNetworkBlocking = false;
}
StreamingPreferences* StreamingPreferences::get(QQmlEngine*)
{
    static StreamingPreferences prefs(nullptr);
    return &prefs;
}
int StreamingPreferences::getDefaultBitrate(int, int, int, bool) { return 0; }
void StreamingPreferences::save() {}
void StreamingPreferences::setGamepadUiNavigationEnabled(bool value) { enableGamepadUiNavigation = value; }
int StreamingPreferences::recommendedBitrateKbps() const { return 0; }
void StreamingPreferences::setVideoCodecConfig(VideoCodecConfig) {}
StreamingPreferences::BackgroundSource StreamingPreferences::backgroundSource() const { return m_BackgroundSource; }
void StreamingPreferences::setBackgroundSource(BackgroundSource value) { m_BackgroundSource = value; }
QString StreamingPreferences::backgroundImageApi() const { return m_BackgroundImageApi; }
void StreamingPreferences::setBackgroundImageApi(const QString& value) { m_BackgroundImageApi = value; }
QString StreamingPreferences::backgroundImageLocalPath() const { return m_BackgroundImageLocalPath; }
void StreamingPreferences::setBackgroundImageLocalPath(const QString& value) { m_BackgroundImageLocalPath = value; }
int StreamingPreferences::backgroundOverlayOpacity() const { return m_BackgroundOverlayOpacity; }
void StreamingPreferences::setBackgroundOverlayOpacity(int value) { m_BackgroundOverlayOpacity = value; }
bool StreamingPreferences::backgroundSetupCompleted() const { return m_BackgroundSetupCompleted; }
void StreamingPreferences::setBackgroundSetupCompleted(bool value) { m_BackgroundSetupCompleted = value; }
void StreamingPreferences::resetBackgroundConfiguration() {}
bool StreamingPreferences::retranslate() { return true; }
void StreamingPreferences::setUsbForwardingBoundDevices(const QStringList& value) { m_UsbForwardingBoundDevices = value; }
void StreamingPreferences::setMouseMode(MouseMode value) { mouseMode = value; }
bool StreamingPreferences::pyrowaveAvailable() const { return false; }
bool StreamingPreferences::pyrowaveForcedByEnvironment() const { return false; }
bool StreamingPreferences::pyrowaveColorOverridesCompatible() const { return false; }

BoxArtManager::BoxArtManager(QObject* parent) : QObject(parent) {}
void BoxArtManager::deleteBoxArt(NvComputer*) {}
QUrl BoxArtManager::loadBoxArt(NvComputer*, NvApp&) { return {}; }
void BoxArtManager::handleBoxArtLoadComplete(NvComputer*, NvApp, QUrl) {}

Overlay::OverlayManager::OverlayManager() = default;
Overlay::OverlayManager::~OverlayManager() = default;
QPointer<Session> Session::s_StartingOrActiveSession;

Session::Session(NvComputer* computer, NvApp& app, StreamingPreferences*, QString, std::optional<bool>)
    : m_Computer(computer), m_HostUuid(computer->uuid), m_App(app) {}
Session::~Session() = default;
QString Session::hostUuid() const { return m_HostUuid; }
bool Session::initialize(QQuickWindow*) { return m_RevalidateDesktopHost && m_RevalidateDesktopHost(*m_DesktopComputer); }
void Session::start() {}
void Session::interrupt() {}
void Session::requestDisconnect() {}
void Session::raiseStreamingWindow() {}
Session* Session::createDesktopSession(std::unique_ptr<NvComputer> computer, NvApp app, const QString&,
                                       std::optional<bool>, std::function<bool(NvComputer&)> revalidateHost)
{
    auto* session = new Session(computer.get(), app);
    session->m_DesktopComputer = std::move(computer);
    session->m_RevalidateDesktopHost = std::move(revalidateHost);
    return session;
}

int LiFindExternalAddressIP4(const char*, unsigned short, unsigned int* wan)
{
    *wan = qToBigEndian(QHostAddress(QStringLiteral("203.0.113.42")).toIPv4Address());
    return 0;
}
unsigned int LiTestClientConnectivity(const char*, unsigned short, unsigned int) { return 0; }
void LiStringifyPortFlags(unsigned int, const char*, char* buffer, int size)
{
    if (size > 0) {
        *buffer = '\0';
    }
}
