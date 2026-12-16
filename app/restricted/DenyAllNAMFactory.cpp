#include "restricted/DenyAllNAMFactory.h"

#include "restricted/DenyAllNetworkAccessManager.h"

DenyAllNAMFactory::DenyAllNAMFactory(const QString& pluginLabel,
                                     std::shared_ptr<QmlSandbox::RefusalBudget> budget)
    : m_pluginLabel(pluginLabel)
    , m_budget(std::move(budget))
{
}

QNetworkAccessManager* DenyAllNAMFactory::create(QObject* parent)
{
    return new DenyAllNetworkAccessManager(parent, m_pluginLabel, m_budget);
}
