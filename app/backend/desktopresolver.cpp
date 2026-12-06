#include "desktopresolver.h"

#include <QStringList>
#include <algorithm>

namespace {
template<typename Matches>
DesktopResolver::Result findUnique(const QVector<NvApp>& apps, Matches matches)
{
    using Status = DesktopResolver::Status;
    const NvApp* candidate = nullptr;
    for (const auto& app : apps) {
        if (app.id <= 0 || !matches(app)) {
            continue;
        }
        if (candidate) {
            return {Status::Ambiguous, {}};
        }
        candidate = &app;
    }
    if (!candidate) {
        return {Status::NotFound, {}};
    }
    if (std::count_if(apps.cbegin(), apps.cend(), [candidate](const NvApp& app) {
            return app.id == candidate->id;
        }) != 1) {
        return {Status::Ambiguous, {}};
    }
    return {Status::Found, *candidate};
}
}

QString DesktopResolver::normalizeName(const QString& name)
{
    return name.normalized(QString::NormalizationForm_KC).trimmed().toCaseFolded();
}

DesktopResolver::Result DesktopResolver::resolveSelection(const QString& hostUuid,
                                                          const Selection& selection,
                                                          const QVector<NvApp>& apps)
{
    if (hostUuid.isEmpty() || hostUuid != selection.hostUuid) {
        return {Status::NotFound, {}};
    }
    const QString name = normalizeName(selection.appName);
    if (selection.appId <= 0 && name.isEmpty()) {
        return {Status::NotFound, {}};
    }
    return findUnique(apps, [&](const NvApp& app) {
        if (selection.appId > 0 && app.id != selection.appId) {
            return false;
        }
        // A null title means this is a new, explicit ID selection. On disk even
        // an empty title is bound to the ID and checked for reuse or rename.
        return selection.appName.isNull() || normalizeName(app.name) == name;
    });
}

DesktopResolver::Result DesktopResolver::resolve(const QString& hostUuid, const Selection& selection,
                                                 const std::optional<QVector<NvApp>>& latestApps)
{
    if (!latestApps) {
        return {Status::FetchFailed, {}};
    }
    if (latestApps->isEmpty()) {
        return {Status::EmptyAppList, {}};
    }
    if (selection.appId <= 0 || !selection.appName.isNull()) {
        const auto custom = resolveSelection(hostUuid, selection, *latestApps);
        if (custom.status != Status::NotFound) {
            return custom;
        }
    }
    static const QStringList aliases = {
        QStringLiteral("desktop"), QStringLiteral("\u684c\u9762"),
        QStringLiteral("\u684c\u9762\u6a21\u5f0f"), QStringLiteral("remote desktop"),
        QStringLiteral("\u8fdc\u7a0b\u684c\u9762")
    };
    // A known ID with a conflicting title needs explicit confirmation even
    // if the new title is an alias.
    const int conflictingId = selection.hostUuid == hostUuid && !selection.appName.isNull() ? selection.appId : 0;
    return findUnique(*latestApps, [conflictingId](const NvApp& app) {
        return app.id != conflictingId && aliases.contains(normalizeName(app.name));
    });
}
