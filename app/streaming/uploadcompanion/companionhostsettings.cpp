#include "companionhostsettings.h"

#include <QUrl>
#include <QVariant>

namespace UploadCompanion {

namespace {

constexpr const char* kKeyEnabled = "enabled";
constexpr const char* kKeyPort = "port";
constexpr const char* kKeyWanPort = "wanPort";

QString buildKey(const QString& prefix, const char* leaf)
{
    return prefix + QLatin1Char('/') + QLatin1String(leaf);
}

} // namespace

quint16 CompanionHostConfig::effectivePort(bool isWan) const
{
    if (isWan && CompanionHostSettings::isValidPort(wanPort)) {
        return wanPort;
    }
    if (CompanionHostSettings::isValidPort(port)) {
        return port;
    }
    return CompanionHostSettings::kDefaultPort;
}

CompanionHostSettings::CompanionHostSettings()
    : m_OwnedSettings(std::make_unique<QSettings>())
{
}

CompanionHostSettings::CompanionHostSettings(const QString& iniFilePath)
    : m_OwnedSettings(std::make_unique<QSettings>(iniFilePath, QSettings::IniFormat))
{
}

CompanionHostSettings::CompanionHostSettings(QSettings* externalSettings)
    : m_ExternalSettings(externalSettings)
{
}

CompanionHostSettings::~CompanionHostSettings() = default;

bool CompanionHostSettings::isValidPort(qint64 port)
{
    return port >= static_cast<qint64>(kMinPort) && port <= static_cast<qint64>(kMaxPort);
}

quint16 CompanionHostSettings::sanitizePort(const QVariant& value, quint16 fallback)
{
    if (!value.isValid() || value.isNull()) {
        return fallback;
    }

    if (value.typeId() == QMetaType::Bool) {
        return fallback;
    }

    if (value.typeId() == QMetaType::QString) {
        const QString text = value.toString().trimmed();
        if (text.isEmpty()) {
            return fallback;
        }
        bool ok = false;
        const qint64 parsed = text.toLongLong(&ok, 10);
        if (!ok || !isValidPort(parsed)) {
            return fallback;
        }
        return static_cast<quint16>(parsed);
    }

    bool ok = false;
    const qint64 parsed = value.toLongLong(&ok);
    if (!ok || !isValidPort(parsed)) {
        return fallback;
    }
    return static_cast<quint16>(parsed);
}

QString CompanionHostSettings::encodeHostUuid(const QString& hostUuid)
{
    if (hostUuid.isEmpty()) {
        return {};
    }
    // Percent-encode everything except RFC 3986 unreserved characters so QSettings
    // group separators ('/', '\') and special INI characters cannot collide or inject keys.
    return QString::fromLatin1(QUrl::toPercentEncoding(hostUuid));
}

QString CompanionHostSettings::keyPrefixForHost(const QString& hostUuid)
{
    const QString encoded = encodeHostUuid(hostUuid);
    if (encoded.isEmpty()) {
        return {};
    }
    return QLatin1String(kGroupPrefix) + QLatin1Char('/') + encoded;
}

QSettings* CompanionHostSettings::settings() const
{
    return m_ExternalSettings != nullptr ? m_ExternalSettings : m_OwnedSettings.get();
}

CompanionHostConfig CompanionHostSettings::load(const QString& hostUuid) const
{
    CompanionHostConfig config;
    const QString prefix = keyPrefixForHost(hostUuid);
    QSettings* store = settings();
    if (prefix.isEmpty() || store == nullptr) {
        return config;
    }

    const QVariant enabledValue = store->value(buildKey(prefix, kKeyEnabled));
    if (enabledValue.isValid() && !enabledValue.isNull()) {
        config.enabled = enabledValue.toBool();
    }

    config.port = sanitizePort(store->value(buildKey(prefix, kKeyPort)), kDefaultPort);
    config.wanPort = sanitizePort(store->value(buildKey(prefix, kKeyWanPort)), 0);
    return config;
}

bool CompanionHostSettings::save(const QString& hostUuid, const CompanionHostConfig& config)
{
    const QString prefix = keyPrefixForHost(hostUuid);
    QSettings* store = settings();
    if (prefix.isEmpty() || store == nullptr) {
        return false;
    }

    const quint16 safePort = isValidPort(config.port) ? config.port : kDefaultPort;
    const quint16 safeWanPort = isValidPort(config.wanPort) ? config.wanPort : 0;

    store->setValue(buildKey(prefix, kKeyEnabled), config.enabled);
    store->setValue(buildKey(prefix, kKeyPort), static_cast<int>(safePort));
    if (safeWanPort != 0) {
        store->setValue(buildKey(prefix, kKeyWanPort), static_cast<int>(safeWanPort));
    } else {
        store->remove(buildKey(prefix, kKeyWanPort));
    }
    store->sync();
    return store->status() == QSettings::NoError;
}

bool CompanionHostSettings::remove(const QString& hostUuid)
{
    const QString prefix = keyPrefixForHost(hostUuid);
    QSettings* store = settings();
    if (prefix.isEmpty() || store == nullptr) {
        return false;
    }

    store->remove(prefix);
    store->sync();
    return store->status() == QSettings::NoError;
}

bool CompanionHostSettings::hasEntry(const QString& hostUuid) const
{
    const QString prefix = keyPrefixForHost(hostUuid);
    QSettings* store = settings();
    if (prefix.isEmpty() || store == nullptr) {
        return false;
    }

    return store->contains(buildKey(prefix, kKeyEnabled)) ||
           store->contains(buildKey(prefix, kKeyPort)) ||
           store->contains(buildKey(prefix, kKeyWanPort));
}

} // namespace UploadCompanion
