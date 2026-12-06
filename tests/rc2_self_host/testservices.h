#pragma once

#include <QString>
#include <QStringList>

namespace TestServices {
void reset();
void respond(const QString& address, const QString& uuid, const QString& name,
             const QString& advertisedLocal = {}, int currentApp = 0);
void pauseReplyFrom(const QString& address);
bool replyIsPaused();
void resumeReply();
QStringList queries();
QStringList pairingTargets();
}
