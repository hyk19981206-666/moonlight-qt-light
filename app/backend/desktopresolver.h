#pragma once

#include "nvapp.h"

#include <QVector>
#include <optional>

class DesktopResolver
{
public:
    struct Selection {
        QString hostUuid;
        int appId = 0;
        // An ID selection is always saved with the title observed at selection time.
        QString appName;
    };

    enum class Status { Found, NotFound, Ambiguous, EmptyAppList, FetchFailed };
    struct Result {
        Status status;
        NvApp app;
    };

    static Result resolve(const QString& hostUuid, const Selection& selection,
                          const std::optional<QVector<NvApp>>& latestApps);
    static Result resolveSelection(const QString& hostUuid, const Selection& selection,
                                   const QVector<NvApp>& apps);

private:
    static QString normalizeName(const QString& name);
};
