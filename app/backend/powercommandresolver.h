#pragma once

#include "nvapp.h"

#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

class PowerCommandResolver
{
public:
    enum class PowerAction {
        Restart = 0,
        Shutdown = 1
    };

    struct Binding {
        QString hostUuid;
        int appId = 0;
        // 保存绑定时观察到的应用标题，用于防改名/复用 ID 误触发。
        QString appName;

        bool isConfiguredFor(const QString& targetHostUuid) const;
    };

    enum class Status {
        Found,
        NotConfigured,
        Ambiguous,
        InvalidBinding,
        FetchFailed
    };

    struct Result {
        Status status = Status::NotConfigured;
        NvApp app;
        QVector<NvApp> candidates;
    };

    static QString normalizeName(const QString& name);
    static QStringList aliases(PowerAction action);
    static QString recommendedCommand(PowerAction action);

    static QString settingsKey(const QString& hostUuid, PowerAction action, bool isAppId);
    static Binding loadBinding(const QSettings& settings, const QString& hostUuid, PowerAction action);
    static bool saveBinding(QSettings& settings, const QString& hostUuid, PowerAction action,
                            int appId, const QString& appName);
    static bool clearBinding(QSettings& settings, const QString& hostUuid, PowerAction action);

    static Result resolve(const QString& hostUuid, PowerAction action, const Binding& binding,
                          const std::optional<QVector<NvApp>>& latestApps);
};
