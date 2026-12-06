#pragma once

#include <QSettings>
#include <QString>

#include <memory>

namespace UploadCompanion {

struct CompanionHostConfig
{
    bool enabled = true;
    quint16 port = 48021;
    quint16 wanPort = 0;

    bool operator==(const CompanionHostConfig& other) const
    {
        return enabled == other.enabled &&
               port == other.port &&
               wanPort == other.wanPort;
    }

    bool operator!=(const CompanionHostConfig& other) const
    {
        return !(*this == other);
    }

    quint16 effectivePort(bool isWan = false) const;
};

class CompanionHostSettings
{
public:
    static constexpr quint16 kDefaultPort = 48021;
    static constexpr quint16 kMinPort = 1;
    static constexpr quint16 kMaxPort = 65535;
    static constexpr const char* kGroupPrefix = "FileTransferCompanion";

    // Uses the application's default QSettings store.
    CompanionHostSettings();

    // Uses an isolated INI file (intended for unit tests and sandboxed fixtures).
    explicit CompanionHostSettings(const QString& iniFilePath);

    // Uses a caller-owned QSettings instance without taking ownership.
    explicit CompanionHostSettings(QSettings* externalSettings);

    ~CompanionHostSettings();

    CompanionHostSettings(const CompanionHostSettings&) = delete;
    CompanionHostSettings& operator=(const CompanionHostSettings&) = delete;

    static bool isValidPort(qint64 port);
    static quint16 sanitizePort(const QVariant& value, quint16 fallback);
    static QString encodeHostUuid(const QString& hostUuid);
    static QString keyPrefixForHost(const QString& hostUuid);

    CompanionHostConfig load(const QString& hostUuid) const;
    bool save(const QString& hostUuid, const CompanionHostConfig& config);
    bool remove(const QString& hostUuid);
    bool hasEntry(const QString& hostUuid) const;

private:
    QSettings* settings() const;

    std::unique_ptr<QSettings> m_OwnedSettings;
    QSettings* m_ExternalSettings = nullptr;
};

} // namespace UploadCompanion
