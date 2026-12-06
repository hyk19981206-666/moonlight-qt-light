#include "devicetoolbarorderstore.h"

#include <QDebug>
#include <QSet>
#include <QSettings>
#include <QVector>

namespace {

const QVector<DeviceToolbarOrderStore::ToolDescriptor>& catalogDescriptors()
{
    static const QVector<DeviceToolbarOrderStore::ToolDescriptor> kCatalog = {
        { QStringLiteral("file_transfer"),   QStringLiteral("文件传输"), QStringLiteral("file-transfer") },
        { QStringLiteral("diagnostics"),     QStringLiteral("连接诊断"), QStringLiteral("diagnostics") },
        { QStringLiteral("select_address"),  QStringLiteral("地址选择"), QStringLiteral("network-signal") },
        { QStringLiteral("display_target"),  QStringLiteral("显示目标"), QStringLiteral("display") },
        { QStringLiteral("wake_on_lan"),     QStringLiteral("远程开机"), QStringLiteral("wake-power") },
        { QStringLiteral("restart_host"),    QStringLiteral("重启"),     QStringLiteral("restart") },
        { QStringLiteral("shutdown_host"),   QStringLiteral("关机"),     QStringLiteral("shutdown") },
    };
    return kCatalog;
}

QVariantMap descriptorToVariantMap(const DeviceToolbarOrderStore::ToolDescriptor& desc)
{
    QVariantMap item;
    item.insert(QStringLiteral("id"), desc.id);
    item.insert(QStringLiteral("label"), desc.label);
    item.insert(QStringLiteral("icon"), desc.icon);
    return item;
}

} // namespace

DeviceToolbarOrderStore::DeviceToolbarOrderStore(QObject* parent)
    : QObject(parent)
    , m_storageMode(StorageMode::DefaultAppSettings)
{
    loadFromSettings(false);
}

DeviceToolbarOrderStore::DeviceToolbarOrderStore(const QString& settingsFilePath, QObject* parent)
    : QObject(parent)
    , m_storageMode(StorageMode::IniFile)
    , m_settingsFilePath(settingsFilePath)
{
    loadFromSettings(false);
}

DeviceToolbarOrderStore::DeviceToolbarOrderStore(const QString& organization,
                                                 const QString& application,
                                                 QObject* parent)
    : QObject(parent)
    , m_storageMode(StorageMode::OrgAndApp)
    , m_organization(organization)
    , m_application(application)
{
    loadFromSettings(false);
}

QString DeviceToolbarOrderStore::settingsKey()
{
    return QStringLiteral("Ui/deviceToolbarOrder");
}

QStringList DeviceToolbarOrderStore::defaultOrder()
{
    QStringList ids;
    const auto& catalog = catalogDescriptors();
    ids.reserve(catalog.size());
    for (const auto& desc : catalog) {
        ids.append(desc.id);
    }
    return ids;
}

QStringList DeviceToolbarOrderStore::normalizeOrder(const QStringList& rawOrder)
{
    const QStringList canonical = defaultOrder();
    const QSet<QString> validIds(canonical.cbegin(), canonical.cend());

    QStringList result;
    result.reserve(canonical.size());
    QSet<QString> seen;

    for (const QString& rawEntry : rawOrder) {
        const QString id = rawEntry.trimmed();
        if (id.isEmpty() || !validIds.contains(id) || seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        result.append(id);
    }

    for (const QString& id : canonical) {
        if (!seen.contains(id)) {
            seen.insert(id);
            result.append(id);
        }
    }

    return result;
}

QStringList DeviceToolbarOrderStore::order() const
{
    return m_order;
}

QStringList DeviceToolbarOrderStore::toolbarItems() const
{
    return m_order.mid(0, kToolbarSlotCount);
}

bool DeviceToolbarOrderStore::saveOrder(const QStringList& newOrder)
{
    const QStringList normalized = normalizeOrder(newOrder);
    std::unique_ptr<QSettings> settings = createSettings();
    settings->setValue(settingsKey(), normalized);
    settings->sync();
    if (settings->status() != QSettings::NoError) {
        return false;
    }

    if (m_order != normalized) {
        m_order = normalized;
        emit orderChanged();
    }
    return true;
}

void DeviceToolbarOrderStore::resetToDefault()
{
    saveOrder(defaultOrder());
}

QVariantList DeviceToolbarOrderStore::defaultCatalog() const
{
    QVariantList list;
    const auto& catalog = catalogDescriptors();
    list.reserve(catalog.size());
    for (const auto& desc : catalog) {
        list.append(descriptorToVariantMap(desc));
    }
    return list;
}

QVariantList DeviceToolbarOrderStore::orderedCatalog() const
{
    QVariantList list;
    list.reserve(m_order.size());
    for (const QString& id : m_order) {
        const QVariantMap meta = toolMetadata(id);
        if (!meta.isEmpty()) {
            list.append(meta);
        }
    }
    return list;
}

QVariantMap DeviceToolbarOrderStore::toolMetadata(const QString& toolId) const
{
    const QString trimmed = toolId.trimmed();
    for (const auto& desc : catalogDescriptors()) {
        if (desc.id == trimmed) {
            return descriptorToVariantMap(desc);
        }
    }
    return {};
}

void DeviceToolbarOrderStore::reload()
{
    loadFromSettings(true);
}

std::unique_ptr<QSettings> DeviceToolbarOrderStore::createSettings() const
{
    switch (m_storageMode) {
    case StorageMode::IniFile:
        return std::make_unique<QSettings>(m_settingsFilePath, QSettings::IniFormat);
    case StorageMode::OrgAndApp:
        return std::make_unique<QSettings>(m_organization, m_application);
    case StorageMode::DefaultAppSettings:
    default:
        return std::make_unique<QSettings>();
    }
}

void DeviceToolbarOrderStore::loadFromSettings(bool emitIfChanged)
{
    std::unique_ptr<QSettings> settings = createSettings();
    const QVariant stored = settings->value(settingsKey());
    const bool hasStoredEntry = settings->contains(settingsKey()) || stored.isValid();
    QStringList rawOrder;
    if (stored.isValid()) {
        if (stored.typeId() == QMetaType::QStringList) {
            rawOrder = stored.toStringList();
        } else if (stored.typeId() == QMetaType::QVariantList) {
            const QVariantList list = stored.toList();
            for (const QVariant& item : list) {
                rawOrder.append(item.toString());
            }
        } else {
            const QString single = stored.toString();
            if (single.contains(QLatin1Char(','))) {
                rawOrder = single.split(QLatin1Char(','), Qt::SkipEmptyParts);
            } else if (!single.isEmpty()) {
                rawOrder.append(single);
            }
        }
    }

    const QStringList normalized = normalizeOrder(rawOrder);
    if (settings->status() == QSettings::NoError && hasStoredEntry && rawOrder != normalized) {
        settings->setValue(settingsKey(), normalized);
        settings->sync();
        if (settings->status() != QSettings::NoError) {
            qWarning() << "DeviceToolbarOrderStore: failed to persist sanitized toolbar order, status ="
                       << settings->status();
        }
    }

    if (m_order != normalized) {
        m_order = normalized;
        if (emitIfChanged) {
            emit orderChanged();
        }
    }
}
