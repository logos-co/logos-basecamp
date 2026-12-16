#include "restricted/DenyAllNetworkAccessManager.h"

#include "restricted/DenyAllReply.h"

DenyAllNetworkAccessManager::DenyAllNetworkAccessManager(QObject* parent,
                                                         const QString& pluginLabel,
                                                         std::shared_ptr<QmlSandbox::RefusalBudget> budget)
    : QNetworkAccessManager(parent)
    , m_pluginLabel(pluginLabel)
    , m_budget(std::move(budget))
{
}

QNetworkReply* DenyAllNetworkAccessManager::createRequest(Operation op,
                                                          const QNetworkRequest& request,
                                                          QIODevice* outgoingData)
{
    Q_UNUSED(outgoingData);
    return new DenyAllReply(request, op, this, m_pluginLabel, m_budget);
}
