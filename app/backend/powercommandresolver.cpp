#include "powercommandresolver.h"

#include <QUrl>
#include <algorithm>

namespace {

bool hasUniqueAppId(const QVector<NvApp>& apps, int appId)
{
    return std::count_if(apps.cbegin(), apps.cend(), [appId](const NvApp& app) {
        return app.id == appId;
    }) == 1;
}

QString actionKeyField(PowerCommandResolver::PowerAction action, bool isAppId)
{
    if (action == PowerCommandResolver::PowerAction::Restart) {
        return isAppId ? QStringLiteral("restartAppId") : QStringLiteral("restartAppName");
    }
    return isAppId ? QStringLiteral("shutdownAppId") : QStringLiteral("shutdownAppName");
}

} // namespace

bool PowerCommandResolver::Binding::isConfiguredFor(const QString& targetHostUuid) const
{
    if (targetHostUuid.isEmpty() || hostUuid != targetHostUuid) {
        return false;
    }
    return appId > 0 || !PowerCommandResolver::normalizeName(appName).isEmpty();
}

QString PowerCommandResolver::normalizeName(const QString& name)
{
    return name.normalized(QString::NormalizationForm_KC).trimmed().toCaseFolded();
}

QStringList PowerCommandResolver::aliases(PowerAction action)
{
    if (action == PowerAction::Restart) {
        static const QStringList kRestartAliases = {
            QStringLiteral("\u91cd\u542f"),                 // 重启
            QStringLiteral("\u91cd\u542f\u7535\u8111"),     // 重启电脑
            QStringLiteral("\u91cd\u65b0\u542f\u52a8"),     // 重新启动
            QStringLiteral("restart"),
            QStringLiteral("reboot"),
            QStringLiteral("restart pc"),
            QStringLiteral("reboot pc"),
            QStringLiteral("system restart")
        };
        return kRestartAliases;
    }

    static const QStringList kShutdownAliases = {
        QStringLiteral("\u5173\u673a"),                     // 关机
        QStringLiteral("\u5173\u95ed\u7535\u8111"),         // 关闭电脑
        QStringLiteral("\u7535\u8111\u5173\u673a"),         // 电脑关机
        QStringLiteral("shutdown"),
        QStringLiteral("power off"),
        QStringLiteral("poweroff"),
        QStringLiteral("shutdown pc"),
        QStringLiteral("turn off"),
        QStringLiteral("turn off pc")
    };
    return kShutdownAliases;
}

QString PowerCommandResolver::recommendedCommand(PowerAction action)
{
    return action == PowerAction::Restart
            ? QStringLiteral("cmd /c shutdown /r /t 0")
            : QStringLiteral("cmd /c shutdown /s /t 0");
}

QString PowerCommandResolver::settingsKey(const QString& hostUuid, PowerAction action, bool isAppId)
{
    return QStringLiteral("PowerCommand/%1/%2")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(hostUuid)),
                 actionKeyField(action, isAppId));
}

PowerCommandResolver::Binding PowerCommandResolver::loadBinding(const QSettings& settings,
                                                                const QString& hostUuid,
                                                                PowerAction action)
{
    Binding binding;
    if (hostUuid.isEmpty()) {
        return binding;
    }

    const QString idKey = settingsKey(hostUuid, action, true);
    const QString nameKey = settingsKey(hostUuid, action, false);
    const bool hasId = settings.contains(idKey);
    const bool hasName = settings.contains(nameKey);
    if (!hasId && !hasName) {
        return binding;
    }

    binding.hostUuid = hostUuid;
    binding.appId = hasId ? settings.value(idKey, 0).toInt() : 0;
    if (hasName) {
        binding.appName = settings.value(nameKey, QStringLiteral("")).toString();
        if (binding.appName.isNull()) {
            binding.appName = QStringLiteral("");
        }
    }
    return binding;
}

bool PowerCommandResolver::saveBinding(QSettings& settings, const QString& hostUuid,
                                       PowerAction action, int appId, const QString& appName)
{
    if (hostUuid.isEmpty()) {
        return false;
    }

    const QString trimmedName = appName.trimmed();
    if (appId <= 0 && trimmedName.isEmpty()) {
        return clearBinding(settings, hostUuid, action);
    }

    settings.setValue(settingsKey(hostUuid, action, true), appId > 0 ? appId : 0);
    settings.setValue(settingsKey(hostUuid, action, false), appName.isNull() ? QStringLiteral("") : appName);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool PowerCommandResolver::clearBinding(QSettings& settings, const QString& hostUuid, PowerAction action)
{
    if (hostUuid.isEmpty()) {
        return false;
    }

    settings.remove(settingsKey(hostUuid, action, true));
    settings.remove(settingsKey(hostUuid, action, false));
    settings.sync();
    return settings.status() == QSettings::NoError;
}

PowerCommandResolver::Result PowerCommandResolver::resolve(const QString& hostUuid,
                                                           PowerAction action,
                                                           const Binding& binding,
                                                           const std::optional<QVector<NvApp>>& latestApps)
{
    if (!latestApps.has_value()) {
        return {Status::FetchFailed, {}, {}};
    }

    const QVector<NvApp>& apps = *latestApps;
    if (hostUuid.isEmpty()) {
        return {Status::NotConfigured, {}, apps};
    }

    // 1. 优先查当前 UUID 的用户显式绑定
    if (binding.isConfiguredFor(hostUuid)) {
        const QString expectedNormalizedName = normalizeName(binding.appName);

        if (binding.appId > 0) {
            QVector<NvApp> idMatches;
            for (const auto& app : apps) {
                if (app.id == binding.appId) {
                    idMatches.append(app);
                }
            }
            if (idMatches.isEmpty()) {
                return {Status::InvalidBinding, {}, apps};
            }
            if (idMatches.size() > 1) {
                return {Status::Ambiguous, {}, idMatches};
            }

            const NvApp& candidate = idMatches.first();
            // 必须同时核验绑定时记录的标题与最新标题一致，防止主机修改/复用 ID 误触发无关应用。
            if (binding.appName.isNull() || normalizeName(candidate.name) != expectedNormalizedName) {
                return {Status::InvalidBinding, {}, apps};
            }
            return {Status::Found, candidate, {candidate}};
        }

        // 仅按名称绑定（appId <= 0）
        QVector<NvApp> nameMatches;
        for (const auto& app : apps) {
            if (app.id > 0 && normalizeName(app.name) == expectedNormalizedName) {
                nameMatches.append(app);
            }
        }
        if (nameMatches.isEmpty()) {
            return {Status::InvalidBinding, {}, apps};
        }
        if (nameMatches.size() > 1 || !hasUniqueAppId(apps, nameMatches.first().id)) {
            return {Status::Ambiguous, {}, nameMatches};
        }
        return {Status::Found, nameMatches.first(), nameMatches};
    }

    // 2. 未配置绑定时，按规范化标题匹配专属别名表
    const QStringList actionAliases = aliases(action);
    QVector<NvApp> aliasMatches;
    for (const auto& app : apps) {
        if (app.id > 0 && actionAliases.contains(normalizeName(app.name))) {
            aliasMatches.append(app);
        }
    }

    if (aliasMatches.isEmpty()) {
        return {Status::NotConfigured, {}, apps};
    }
    if (aliasMatches.size() > 1 || !hasUniqueAppId(apps, aliasMatches.first().id)) {
        return {Status::Ambiguous, {}, aliasMatches};
    }
    return {Status::Found, aliasMatches.first(), aliasMatches};
}
