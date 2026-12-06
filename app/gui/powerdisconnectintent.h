#pragma once

#include <QHash>
#include <QMutex>
#include <QString>

#include <functional>
#include <optional>

class QObject;

namespace PowerDisconnectIntent {

enum class DisconnectReason { Normal, PowerAction };

struct DisconnectRequest {
    QString hostUuid;
    quint64 generation;
    DisconnectReason reason;
};

// The callback runs on the GUI thread. True means the target session, including
// any start/reconnect worker and deferred cleanup, has released the connection.
using Completion = std::function<void(bool disconnected)>;
using SessionDisconnectHandler =
        std::function<void(QObject* session, const DisconnectRequest&, Completion)>;

struct HostState {
    quint64 generation = 0;
    bool blocked = false;
    bool powerInProgress = false;
};

namespace Detail {
struct Registry {
    QMutex mutex;
    QHash<QString, HostState> hosts;
};

inline Registry& registry()
{
    static Registry registry;
    return registry;
}
}

inline HostState state(const QString& hostUuid)
{
    auto& registry = Detail::registry();
    QMutexLocker lock(&registry.mutex);
    return registry.hosts.value(hostUuid);
}

// Capture the generation when the session or work is created. Checking only
// the current blocked bit would allow stale work after a new explicit launch.
inline bool allowsAutomaticConnection(const QString& hostUuid, quint64 generation)
{
    const auto current = state(hostUuid);
    return !hostUuid.isEmpty() && !current.blocked && current.generation == generation;
}

inline std::optional<DisconnectRequest> publish(const QString& hostUuid)
{
    if (hostUuid.isEmpty()) {
        return std::nullopt;
    }
    auto& registry = Detail::registry();
    QMutexLocker lock(&registry.mutex);
    auto& current = registry.hosts[hostUuid];
    if (current.powerInProgress) {
        return std::nullopt;
    }
    current.blocked = true;
    current.powerInProgress = true;
    return DisconnectRequest{hostUuid, ++current.generation, DisconnectReason::PowerAction};
}

// Dispatch success, failure and cancellation all leave the fence in place.
inline void finish(const DisconnectRequest& request)
{
    auto& registry = Detail::registry();
    QMutexLocker lock(&registry.mutex);
    auto it = registry.hosts.find(request.hostUuid);
    if (request.reason == DisconnectReason::PowerAction && it != registry.hosts.end() &&
            it->generation == request.generation) {
        it->powerInProgress = false;
    }
}

// Only the explicit Connect Desktop entry point can release a finished fence.
inline std::optional<quint64> beginExplicitConnection(const QString& hostUuid)
{
    if (hostUuid.isEmpty()) {
        return std::nullopt;
    }
    auto& registry = Detail::registry();
    QMutexLocker lock(&registry.mutex);
    auto it = registry.hosts.find(hostUuid);
    if (it == registry.hosts.end()) {
        return quint64(0);
    }
    if (it->powerInProgress) {
        return std::nullopt;
    }
    if (it->blocked) {
        it->blocked = false;
        ++it->generation;
    }
    return it->generation;
}

} // namespace PowerDisconnectIntent
