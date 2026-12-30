#pragma once

// Stands in for the view-module runtime's LogosQmlBridge, whose header needs
// the protocol library. Only what IntentBridgeAdapter calls, and the real
// destructor's one promise: a router that is still set hears bridgeDestroyed().

#include "LogosIntentRouter.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class LogosQmlBridge : public QObject {
public:
    ~LogosQmlBridge() override
    {
        if (router)
            router->bridgeDestroyed(this);
    }

    void setIntentRouter(LogosIntentRouter* r) { router = r; }
    int deliverIntentRequest(const QString&, const QString&, const QVariantMap&,
                             const QString&) { return 1; }
    void deliverIntentResult(const QString& requestId, const QVariantMap& envelope)
    {
        results.append({requestId, envelope});
    }

    LogosIntentRouter* router = nullptr;
    QList<QPair<QString, QVariantMap>> results;
};
