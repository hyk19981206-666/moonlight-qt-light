#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

class QSettings;

class DeviceToolbarOrderStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList order READ order NOTIFY orderChanged)
    Q_PROPERTY(QStringList toolbarItems READ toolbarItems NOTIFY orderChanged)

public:
    static constexpr int kToolbarSlotCount = 4;

    struct ToolDescriptor {
        QString id;
        QString label;
        QString icon;
    };

    explicit DeviceToolbarOrderStore(QObject* parent = nullptr);
    explicit DeviceToolbarOrderStore(const QString& settingsFilePath, QObject* parent = nullptr);
    DeviceToolbarOrderStore(const QString& organization, const QString& application, QObject* parent = nullptr);
    ~DeviceToolbarOrderStore() override = default;

    static QString settingsKey();
    static QStringList defaultOrder();
    static QStringList normalizeOrder(const QStringList& rawOrder);

    QStringList order() const;
    QStringList toolbarItems() const;

    Q_INVOKABLE bool saveOrder(const QStringList& newOrder);
    Q_INVOKABLE void resetToDefault();
    Q_INVOKABLE QVariantList defaultCatalog() const;
    Q_INVOKABLE QVariantList orderedCatalog() const;
    Q_INVOKABLE QVariantMap toolMetadata(const QString& toolId) const;
    Q_INVOKABLE void reload();

signals:
    void orderChanged();

private:
    enum class StorageMode {
        DefaultAppSettings,
        IniFile,
        OrgAndApp
    };

    std::unique_ptr<QSettings> createSettings() const;
    void loadFromSettings(bool emitIfChanged);

    StorageMode m_storageMode = StorageMode::DefaultAppSettings;
    QString m_settingsFilePath;
    QString m_organization;
    QString m_application;
    QStringList m_order;
};
